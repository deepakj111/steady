# Steady architecture

## Processes

Priorities 1–63 are open to any process on QNX; 64 and above need the
`PROCMGR_AID_PRIORITY` ability. The whole control chain therefore runs above
63, where nothing unprivileged (the AI included) can reach it.

| process | priority, policy, CPU | user | role | if it dies |
|---|---|---|---|---|
| `imu-sim` | 101 FIFO | root | `/dev/imu0`; 2 ms timer; plays the clip as a gyro (1 sample late, bias, noise); stamps each sample with the instant it was due; writes `/steady_imu` and the world truth `/steady_truth`; `MsgDeliverEvent` to subscribers | the loop gets no samples: after 100 ms it reports it, and servo-sim's 10 ms watchdog tick centres the spoon |
| `steady-ctl` | 100 FIFO, fixed-priority private channel, **pinned to the last CPU** | root | the control loop | servo-sim's watchdog centres the spoon within 50 ms; steady-guard reaps and restarts the loop within its next 10 ms tick |
| `servo-sim` | 99 FIFO (100 while serving the loop) | root | `/dev/servo0` (0600); actuator, world, watchdog, soup test, scoring | no actuation; the demo stops (on hardware, the servo's own failsafe) |
| `steady-guard` | 70 FIFO, pinned to CPU 1 | root | starts the loop and the AI, hears about deaths, restarts them | nothing restarts any more; the control path is unaffected |
| `steady-ai` | 20 RR, pinned to CPU 0 | 1101 (its own uid, no login), no abilities; at most 64 MB, 4 threads, 4 processes, 32 files | neural predictor; writes `/steady_pred` | the guard clears the AI's pid in `/steady_guard`, so the loop ignores the slot from its next cycle and the WFLC takes over; restarted after 200 ms, context rebuilt from the 2 s sensor history |
| `steady-tap` | 10 RR, pinned to CPU 2 | root | read-only telemetry on TCP 7400; fault capture; recording | dashboard goes blank; nothing else notices |
| `steady-cmd` | (tool) | root only | writes `/steady_cmd` (0644) | — |
| `steady-hog` | 40 FIFO (any value up to 63) | root | the priority demo: one thread 100% busy on the loop's own CPU (`-c loop`), one 90% busy on each other CPU; exits by itself | — |

CPUs as on the 4-CPU QEMU target: the loop takes the last CPU and each
helper gets one of the others (`steady_keep_off_cpu` in
`qnx/lib/steady_qnx.c`). QNX 8.0 accepts a runmask only if it names one CPU,
every CPU, or a scheduling cluster defined at boot, so "every CPU except the
loop's" fails with `EINVAL` on a default image; pinning each helper to a CPU
of its own works everywhere. imu-sim and servo-sim may run on any CPU.

## One control cycle (2 ms)

```
imu-sim (101)   timer pulse → sample k, stamped with when it was due → ring → MsgDeliverEvent ─┐
steady-ctl (100) MsgReceive ◄─────────────────────────────────────────────────────────────────┘
                read gyro[k] (ring), AI slot (seqlock copy, never waits), actuator schedule
                steady_ctl_step():
                  front end: leaky integrator (0.2 Hz) → mean of 4 (125 Hz) → 1.5 Hz high-pass
                  WFLC update and referee step (125 Hz, trust.c)
                  horizon = to next servo latch + half a frame + servo lag at the tremor frequency
                  on a latch: offer both forecasts for that latch's target instant to the referee
                  cross-check: is the AI far from a WFLC that has a good record? (same cycle)
                  choose: AI if valid, fresh, in range, not frozen, close enough to the WFLC
                          AND measured better than it; then the do-no-harm gate
                  command = −gain × predicted tremor at the horizon; clamp ±15°, slew 600°/s
                devctl(/dev/servo0) → servo-sim runs at 100 (priority inheritance) and stores it
                log the cycle (wake-up delay, compute, sample→servo) → /steady_log
servo-sim (99)  on sample k+1: step the world to k with the newest command computed from a
                sample no later than k (the loop's next command can arrive first: it outranks
                the step pulse in servo-sim's queue)
```

The budget for the loop's own work is 300 µs (`STEADY_CTL_BUDGET_NS`). The
deadline is that the command is sent within 2 ms of the instant the sample
was **due** on imu-sim's 2 ms grid, so a late sensor counts against it too.
(Timers fire on the OS tick, 1 ms here, never before the instant they were
armed for, and in a VM the tick's phase can move; imu-sim's grid follows the
timer's earliest firing over the last 0.5–1 s, kept within one tick of the
armed grid, the way a driver locks onto an IMU's own clock. Each firing
makes the next sample owed, however late, unless a whole period has passed
since it was due: then the samples in between are skipped, not made up, and
the loop counts each as a miss.) The servo then latches on its own
frame grid: every 10 samples for the hobby servo, every 2 for the digital
one.

Whenever the loop stops cancelling (the gate closes, cancelling is switched
off, or the sensor fails), its command returns to level at 60°/s rather than
in one step: at most 0.25 s from ±15°. A hand-over between the AI and the
classic filter is not ramped; both are cancelling.

## Shared memory (`/dev/shmem`)

Every object is created by a root process with `O_EXCL`; a reader refuses
any object not owned by root, so a non-root process cannot plant a fake one
before the system starts.

| object | writer | readers | protection |
|---|---|---|---|
| `/steady_imu` | imu-sim | ctl, ai, servo | ring of 1024 + atomic write index |
| `/steady_truth` | imu-sim | servo-sim only (mode 0600) | ring + atomic index |
| `/steady_world` | servo-sim | ctl (actuator schedule), tap, cmd | seqlock |
| `/steady_pred` | steady-ai only (group 1101 may write) | ctl, tap | created by steady-ctl, owned by root, mode 0664, size sealed with `shm_ctl(SHMCTL_SEAL)` so the AI cannot shrink it under the loop; seqlock with a single writer; the loop uses it only while its `pid` matches the AI pid the guard publishes; every field validated by the reader |
| `/steady_log` | steady-ctl | tap, cmd | ring of 4096 + atomic index |
| `/steady_events` | everyone (atomic ticket) | tap | per-entry sequence |
| `/steady_cmd` | steady-cmd (root) | everyone | atomics; mode 0644 |
| `/steady_guard` | steady-guard (root) | ctl, steady-cmd, tap | atomics; mode 0644; the pids of the processes it launched, so "which pid is the AI?" is never answered by the AI. On an AI death the guard clears that pid first |

No reader ever spins or waits on a writer. A seqlock read that collides with
a write simply returns "no new data this cycle". For the AI's slot the loop
then keeps the last consistent copy, which ages like any other and goes
stale if the AI never finishes its write.

## The predictors

- **WFLC** (weighted-frequency Fourier linear combiner, `core/wflc.c`): an
  adaptive single-harmonic Fourier model, the classic tremor filter from the
  research literature. Its frequency update is power-normalised and clamped
  to 3–13 Hz. Its forecast is corrected by the exact complex response of the
  front end, so its phase is right at any horizon.
- **AI** (`core/ai_model.c`, trained by `host/train/train.py`): an MLP
  48→64→64→8 shared by both axes. Its input is the last 384 ms of the
  decimated angle, normalised by window mean and spread. Its output is the
  *true* tremor 5, 10, … 40 ms after its base sample. About 7.8 k weights,
  float32, no allocation. The Python and C versions agree to 1e-3°
  (`tests/test_parity.py`).
- **Referee** (`core/trust.c`): an 81-tap linear-phase band-pass (2–14 Hz)
  of the measured angle. Linear phase means it delays the signal without
  distorting it. Each time the servo latches a command, the loop offers the
  referee what both predictors said the tremor would be at that command's
  own target instant (the actuator-aware horizon, plus the AI's age). The
  offer waits until the filtered truth reaches that instant and is scored
  there, so a predictor is judged exactly at the horizon it is used at.
  Errors are mean squares averaged over about 0.5 s. A predictor counts only
  after 0.5 s of scored forecasts; the AI takes over below 0.9× the WFLC's
  error and keeps control below 1.1×; 64 ms without an AI forecast resets
  its record.
- **Cross-check** (`core/ctl.c`, step 3c): the referee can score a forecast
  only once its target instant has passed and the band-pass has caught up,
  so an AI that turns against the tremor would keep the servo for about
  0.37 s. So every cycle the loop also compares the AI's forecast with the
  WFLC's for the same instant. While the WFLC has a good record (warm, and
  good enough to act on alone), a right AI cannot be far from it: if their
  disagreement (about 20 ms average) exceeds 3 times the WFLC's own power
  (about 100 ms average), the AI is out at once, for at least 256 ms, by
  which time the referee has scored it. An inverted AI scores about 4; a
  good one well under 1. Tested by `test_turncoat`: out within 14 ms.
- **Do-no-harm gate**: the referee also knows the tremor band's own power,
  which is the error of doing nothing. Cancelling starts when the chosen
  predictor's error drops below 50% of it and stops above 70%, and it only
  starts on a tremor above 0.1° rms (stops below 0.05°).

This is inspired by the Simplex pattern from safety-critical control (L.
Sha, "Using simplicity to control complexity", *IEEE Software* 18(4), 2001),
where a complex, high-performance controller runs beside a simple, verified
one and a decision module switches to the simple one whenever the complex
one cannot be shown to be safe. Here the switch is driven by measured
prediction error rather than a verified safety envelope, and the simple
side is the classic filter and, in the end, doing nothing.

The referee and the gate score the *prediction* against the measured hand
motion, not what the bowl actually did. They cannot see a delay they do not
know about, or a servo that does not do what it was told (a wide deadband,
a slower lag): see Limits in the README. A device should measure the
result, with a bowl IMU or servo position feedback, and stand down on it.

## Look-ahead (`core/ctl.c`)

For a servo that latches every F samples and then follows with a first-order
lag τ (sampled at T = 2 ms, with a = e^(−T/τ)):

    horizon = (k_latch − k) + (F − 1)/2 + atan2(a·sin ωT, 1 − a·cos ωT)/(ωT)   [samples]
    gain    = |1 − a·e^(−jωT)| / (1 − a), limited to 1.3

ω is the WFLC's tracked frequency. The tests check the residual against the
2·sin(π·f·δ) law for an unplanned constant delay δ of 8–40 ms
(`tests/test_core.c`, `test_delay_formula`): measured and formula agree to
within 0.002, and the test fails beyond 0.01.

## Things that are deliberately *not* in the loop

Heap allocation, `printf`, files, sockets, sending to the AI, and waiting on
anything except the sensor pulse (with a 100 ms timeout, so a silent sensor
is reported, not waited on forever). The loop's only outbound call is a
`devctl` to a server that runs at its priority.
