# Steady architecture

## Processes

| process | priority, policy | user | role | if it dies |
|---|---|---|---|---|
| `imu-sim` | 61 FIFO | root | `/dev/imu0`; 2 ms timer; plays the clip as a gyro (1 sample late, bias, noise); writes `/steady_imu` and the world truth `/steady_truth`; `MsgDeliverEvent` to subscribers | the loop gets no samples and stops commanding; servo-sim's 10 ms timer sees the silence and centres the spoon |
| `steady-ctl` | 60 FIFO, fixed-priority private channel | root | the control loop | servo-sim's watchdog centres the spoon within 50 ms; steady-guard restarts the loop at once |
| `servo-sim` | 59 FIFO (60 while serving the loop) | root | `/dev/servo0` (0600); actuator, world, watchdog, soup test, scoring | no actuation; the demo stops (on hardware, the servo's own failsafe) |
| `steady-guard` | 50 FIFO | root | starts the loop and the AI, hears about deaths, restarts them | nothing restarts any more; the control path is unaffected |
| `steady-ai` | 20 RR | 1001, no abilities | neural predictor; writes `/steady_pred` | loop falls back to the WFLC in the same 2 ms cycle (slot revoked); restarted after 200 ms, context rebuilt from the 2 s sensor history |
| `steady-tap` | 10 RR | root | read-only telemetry on TCP 7400; fault capture; recording | dashboard goes blank; nothing else notices |
| `steady-cmd` | (tool) | root only | writes `/steady_cmd` (0644) | — |
| `steady-hog` | 40 FIFO, 90% duty | root | CPU load on every core, for the priority demo; exits by itself | — |

## One control cycle (2 ms)

```
imu-sim (61)   timer pulse → sample k → ring → MsgDeliverEvent ─┐
steady-ctl (60) MsgReceive ◄───────────────────────────────────┘
                read gyro[k] (ring), AI slot (seqlock copy, never waits), actuator schedule
                steady_ctl_step():
                  front end: leaky integrator (0.2 Hz) → mean of 4 (125 Hz) → 1.5 Hz high-pass
                  WFLC update (125 Hz) and referee scoring (trust.c)
                  horizon = to next servo latch + half a frame + servo lag at the tremor frequency
                  choose: AI if valid, fresh, in range, not frozen AND measured better than WFLC
                          then the do-no-harm gate
                  command = −gain × predicted tremor at the horizon; clamp ±25°, slew 600°/s
                devctl(/dev/servo0) → servo-sim runs at 60 (priority inheritance) and stores it
                log the cycle (wake-up delay, compute, sample→servo) → /steady_log
servo-sim (59)  on sample k+1: step the world to k with the newest command
```

The budget for the loop's own work is 300 µs (`STEADY_CTL_BUDGET_NS`). The
deadline is that the command is sent within 2 ms of the sample. The servo
then latches on its own frame grid: every 10 samples for the hobby servo,
every 2 for the digital one.

## Shared memory (`/dev/shmem`)

| object | writer | readers | protection |
|---|---|---|---|
| `/steady_imu` | imu-sim | ctl, ai, servo | ring of 1024 + atomic write index |
| `/steady_truth` | imu-sim | servo-sim only (mode 0600) | ring + atomic index |
| `/steady_world` | servo-sim | ctl (actuator schedule), tap, cmd | seqlock |
| `/steady_pred` | steady-ai (group 1001 may write); guard sets `revoked` only after the AI died | ctl, tap | created by steady-ctl, owned by root, mode 0664, size sealed with `shm_ctl(SHMCTL_SEAL)` so the AI cannot shrink it under the loop; seqlock; every field validated by the reader |
| `/steady_log` | steady-ctl | tap, cmd | ring of 4096 + atomic index |
| `/steady_events` | everyone (atomic ticket) | tap | per-entry sequence |
| `/steady_cmd` | steady-cmd (root) | everyone | atomics; mode 0644 |
| `/steady_guard` | steady-guard (root) | steady-cmd, tap | atomics; mode 0644; the pids of the processes it launched, so "which pid is the AI?" is never answered by the AI |

No reader ever spins or waits on a writer. A seqlock read that collides with
a write simply returns "no new data this cycle". For the AI's slot the loop
then keeps the last consistent copy, which ages like any other and goes
stale if the AI never finishes its write.

## The predictors

- **WFLC** (`core/wflc.c`): an adaptive single-harmonic Fourier model with a
  power-normalised frequency update, clamped to 3–13 Hz. Its forecast is
  corrected by the exact complex response of the front end, so its phase is
  right at any horizon.
- **AI** (`core/ai_model.c`, trained by `host/train/train.py`): an MLP
  48→64→64→8 shared by both axes. Its input is the last 384 ms of the
  decimated angle, normalised by window mean and spread. Its output is the
  *true* tremor 5, 10, … 40 ms after its base sample. About 7.8 k weights,
  float32, no allocation. The Python and C versions agree to 1e-3°
  (`tests/test_parity.py`).
- **Referee** (`core/trust.c`): an 81-tap linear-phase band-pass (2–14 Hz)
  of the measured angle. It delays without distorting, so a forecast made 4
  steps ahead can be scored exactly when the filtered truth arrives. The
  errors are mean squares averaged over about half a second. The AI must
  first earn trust (64 scored forecasts). It takes over below 0.9× the
  WFLC's error and keeps control below 1.1×. A gap of 8 missing forecasts
  resets its record.
- **Do-no-harm gate**: the referee also knows the tremor band's own power,
  which is the error of doing nothing. Cancelling starts when the chosen
  predictor's error drops below 50% of it and stops above 70%.

## Look-ahead (`core/ctl.c`)

For a servo that latches every F samples and then follows with a first-order
lag τ (sampled at T = 2 ms, with a = e^(−T/τ)):

    horizon = (k_latch − k) + (F − 1)/2 + atan2(a·sin ωT, 1 − a·cos ωT)/(ωT)   [samples]
    gain    = |1 − a·e^(−jωT)| / (1 − a), limited to 1.3

ω is the WFLC's tracked frequency. The tests check the residual against the
2·sin(π·f·δ) law for injected delays of 8–40 ms (`tests/test_core.c`,
`test_delay_formula`).

## Things that are deliberately *not* in the loop

Heap allocation, `printf`, files, sockets, sending to the AI, and waiting on
anything except the sensor pulse. The loop's only outbound call is a
`devctl` to a server that runs at its priority.
