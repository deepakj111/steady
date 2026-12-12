# Steady

**A tremor-cancelling spoon whose whole control system runs on QNX 8.0. An AI
predicts the tremor; the real-time OS makes sure a wrong, late or dead AI can
never move the spoon.**

There is no hardware. Steady runs on QNX 8.0 in QEMU. Recorded wrist motion
plays the part of the patient's hand, a simulated two-axis servo plays the
spoon handle, and a "soup test" counts the spills. Recorded hand-tremor
datasets are open, while tremor spoons are expensive. This lets anyone
reproduce the whole system, from sensor to servo, on a laptop.

> Not a medical device. A research and teaching prototype.

- Licence: Apache-2.0 ([LICENSE](LICENSE)); data credits in [NOTICE](NOTICE)
- Built for: **QNX SDP 8.0**, target **x86_64 (QEMU, image made with `mkqnximage`)**,
  toolchain **`qcc -Vgcc_ntox86_64`** (also builds for `aarch64le`)
- Video: ⟨link⟩ · Codelab: [codelab/](codelab/)

---

## Why this needs a real-time OS

Cancelling tremor means moving the spoon opposite to the hand *before* the hand
gets there. Every millisecond between the sensor and the servo has to be
predicted away. Prediction can only cancel a delay it **knows**. If the delay
jitters by δ, a tremor of frequency f leaves a residual of about
2·sin(π·f·δ) of its amplitude, whatever the predictor. At 6 Hz, 5 ms of
unplanned jitter leaves 19% of the tremor; 15 ms leaves 56%. The AI makes
the prediction better, and QNX makes the delay known. You need both. The
`extra delay` slider in the dashboard injects unplanned delay so you can watch
this happen. The test suite checks that the measured residual matches the
formula to within 0.002.

And because the AI is the least trustworthy part, the system is built so it
does not have to be trusted:

| The AI can... | ...and the system answers with (QNX mechanism) |
|---|---|
| be slow or late | It never sits on the control path. The loop never sends to it or waits for it. It reads a lock-free slot and checks its age every 2 ms. |
| crash | `steady-guard` hears about it from the kernel at once (`_PULSE_CODE_DISCONNECT`), revokes the slot and restarts it as uid 1001 |
| output garbage | NaN, out-of-range, frozen and stale outputs are rejected in the same cycle; the WFLC filter takes over |
| be subtly worse | a referee scores the AI against the WFLC on what really happened; the AI leads only while it is measurably better |
| be harmful | a do-no-harm gate stops cancelling when even the best predictor would beat doing nothing by too little |
| hog the CPU | it runs at priority 20; the loop runs at 60, the sensor at 61 |
| try to move the servo | `/dev/servo0` is root-only (0600). The AI runs as uid 1001 and gives up all its abilities with `procmgr_ability()`. `open()` fails. |

## Architecture

```
 priority 61  imu-sim  ──/dev/imu0 (resource manager)── 2 ms timer pulse, patient clip
                 │  MsgDeliverEvent() to every subscriber (registered events)
                 ├─────────────────────────────┬────────────────────────┐
 priority 60  steady-ctl (FIFO, fixed-prio chan)│                        │ every 4th sample
                 │ reads gyro ring + AI slot    │                        ▼
                 │ front end → WFLC → referee → │             steady-ai  priority 20, uid 1001,
                 │ horizon → choose → command   │             no abilities; MLP 48→64→64→8;
                 │ devctl() ───────────────────►│             writes /steady_pred (seqlock)
 priority 59  servo-sim  /dev/servo0 (root 0600): actuator, world, watchdog, soup test
 priority 50  steady-guard  name_attach("steady-guard"); restarts ctl / ai on disconnect pulses
 priority 10  steady-tap  read-only telemetry → TCP 7400 → host bridge → dashboard
```

- **One clock.** The sensor drives everything. Nothing else polls or sleeps
  in a loop.
- **The loop is boring on purpose.** Per cycle it does one `MsgReceive`, two
  shared-memory reads and one `devctl`. No heap, no I/O, bounded loops. Every
  input is range-checked and every output is clamped and slew-limited.
- **Actuator-aware look-ahead.** The loop predicts to the instant the servo
  will actually be at: the next frame latch, plus half a frame, plus the
  servo's own lag at the tracked tremor frequency. These are computed exactly
  for the cheap hobby servo (20 ms frames) and for a fast digital one (4 ms).
- **Two predictors, one referee.** The WFLC (an adaptive Fourier filter)
  always runs and is always the fallback. The AI is a small neural network
  that forecasts the true tremor 5–40 ms ahead. The referee is a
  linear-phase band-pass of the measured motion. It delays the signal without
  distorting it, so it scores both predictors against what really happened.

Details: [docs/architecture.md](docs/architecture.md).

## Evidence of QNX use

| QNX 8.0 technology | Where (file → function) | What it does here |
|---|---|---|
| Resource managers (`dispatch`, `iofunc`, `resmgr_attach`) | `qnx/imu-sim/imu_sim.c` → `main`, `io_read`, `io_devctl`, `io_unblock`, `io_close_ocb`; `qnx/servo-sim/servo_sim.c` → `main`, `io_devctl` | `/dev/imu0` and `/dev/servo0` are real devices, used with `open`, `read`, `devctl`, `cat` and `ls -l` |
| `MsgDeliverEvent` + `MsgRegisterEvent` (QNX 8.0 secure events) | `imu_sim.c` → `on_tick`; clients in `steady_ctl.c`, `servo_sim.c`, `steady_ai.c` → `main` | "data ready" pulse to each subscriber at its own priority; only `/dev/imu0` may deliver it |
| Pulses, `timer_create` with a pulse event, `pulse_attach`, `message_connect` | `imu_sim.c`, `servo_sim.c` → `main`; `steady_guard.c` → `main` | the 2 ms clock, the 10 ms watchdog tick, the guard's 100 ms tick |
| `ChannelCreate(_NTO_CHF_FIXED_PRIORITY \| _NTO_CHF_PRIVATE)`, `MsgReceive` | `qnx/steady-ctl/steady_ctl.c` → `main` | the loop keeps its own priority, whoever wakes it |
| Priority inheritance through `devctl` | `steady_ctl.c` → `main` (send); `servo_sim.c` → `io_devctl` | servo-sim (59) runs at 60 while it serves the loop |
| `SCHED_FIFO` / `SCHED_RR`, `pthread_setschedparam` | `qnx/lib/steady_qnx.c` → `steady_set_prio` | 61 / 60 / 59 / 50 / 20 / 10; `steady-cmd prio` lowers the loop live, for the demo |
| `name_attach`, `name_open`, `_PULSE_CODE_DISCONNECT`, `ConnectDetach` | `qnx/steady-guard/steady_guard.c` → `main`, `on_death`; `steady_qnx.c` → `steady_guard_hello` | the kernel reports a death immediately, even after `kill -9`; no heartbeat or timeout |
| `procmgr_ability` (deny all, lock), `setuid`/`setgid`/`setgroups` | `qnx/steady-ai/steady_ai.c` → `drop_privileges`; `steady_guard.c` → `launch` | the AI cannot open the servo or change anything; `steady-ai -t` proves it |
| POSIX shared memory (`shm_open`, `/dev/shmem`), seqlocks, C11 atomics | `common/steady_shm.h`, `common/steady_sync.h`; all programs | lock-free rings and slots; a reader never blocks a writer |
| `mlockall`, stack pre-faulting | `steady_qnx.c` → `steady_lock_memory` | no page faults inside a cycle |
| `ClockCycles`, `SYSPAGE_ENTRY(qtime)->cycles_per_sec`, `ClockPeriod` | `steady_qnx.c` → `steady_cycles_to_ns`, `steady_tick_ns`; `steady_ctl.c` → `main` | per-cycle compute time in CPU cycles |
| `TraceEvent(_NTO_TRACE_INSERTSUSEREVENT)` | `steady_qnx.c` → `steady_trace`; `steady_ctl.c`, `steady_ai.c` | cycle start/end, source switches and AI inference appear in the System Profiler next to kernel events |
| `qcc`, `mkqnximage`, `pidin`, `slay`, `on -u`, `waitfor` | `qnx/Makefile`, `target/*.sh`, `target/tests/*.sh` | build, image, run, inspect, fault tests |

## Results

### Prediction and cancelling (host simulator, same C code as the target)

The ordinary spoon spills when the soup tilts more than 5.7° away from where
the hand meant it to be, for at least 20 ms. That is 2.5 mm of free-board on
a 25 mm bowl. The tables report "tremor removed" as
1 − rms(residual) / rms(tremor), measured over the last ~4 s of a 20 s run.

**Synthetic tremor** (the three demo clips in `clips/`; the AI was trained on
this generator, so this is the optimistic case):

| actuator | no look-ahead | WFLC | AI | **Steady (auto)** | spills/min: ordinary → Steady |
|---|---|---|---|---|---|
| hobby, 20 ms frame | 26% | 63% | 91% | **91%** | 142 → 0 |
| digital, 4 ms frame | 65% | 66% | 96% | **96%** | 142 → 0 |

**Real patients, never seen in training.** These are 68 PADS wrist recordings
from 50 people with Parkinson's, other movement disorders, and healthy
controls, each with at least 0.3° of tremor. The AI was trained only on
synthetic tremor. Results:

| actuator | predictor | median | mean | worst clip | clips made >5% worse | strong tremor (≥1°, 15 clips): mean | spills/min |
|---|---|---|---|---|---|---|---|
| hobby | WFLC alone | −22% | −21% | −132% | 49 / 68 | 14% | 16.9 → 2.4 |
| hobby | AI alone | −2% | 5% | −71% | 31 / 68 | 33% | 16.9 → 1.7 |
| hobby | **Steady (auto)** | 0% | **12%** | **−5%** | **0 / 68** | **32%** | 16.9 → **1.8** |
| digital | **Steady (auto)** | 0% | **13%** | **−2%** | **0 / 68** | **34%** | 16.9 → **1.8** |

What this shows, honestly:

- Real tremor is much harder than synthetic tremor. Most recordings hold
  little rhythmic tremor, and there a predictor *adds* motion. Cancelling
  everything blindly, as many designs do, makes most people worse.
- The referee and the do-no-harm gate are what make the AI usable. Steady
  keeps the AI's benefit where the tremor is strong: 80–89% on the four
  recordings with the strongest sustained tremor (`006_DrinkGlas`,
  `006_StretchHold`, `060_Relaxed`, `035_HoldWeight`). Everywhere else it
  stands down: no clip got more than 5% worse.
- The gate thresholds trade benefit against harm. Looser thresholds (in
  `core/trust.h`) raise the median on strong tremor from 31% to 47%, but make
  8 of the 59 training and validation clips worse. We chose the cautious setting. A
  patient-specific model would be the next step (see Limits).

Reproduce: `make host && python3 host/data/download_pads.py --subjects 60 &&
python3 host/data/make_clips.py && python3 host/train/eval.py --clips
host/data/pads_clips --min-rms 0.3`.

### Real-time behaviour (QNX 8.0 target)

Measured on QNX 8.0 in QEMU with KVM (4 vCPUs, 1 GB, on a Ryzen 5 5600H
under WSL2) by `target/tests/timing-runs.sh` and `target/tests/kill-test.sh`.
Full tables and the setup: [results/target-facts.md](results/target-facts.md).
Deadline: the servo command is sent within 2 ms of the sample.

| run | cycles | missed deadlines | wake-up p99 | sample→servo max |
|---|---|---|---|---|
| A idle, 60 s | 30 008 | 0 | 190 µs | 1.63 ms |
| B 90% CPU hog on all 4 CPUs (priority 40) | 14 992 | 0 | 49 µs | 0.95 ms |
| C same hog, and the AI hogging its own CPU | 14 999 | 0 | 30 µs | 0.79 ms |
| D loop demoted to 30, below the hog | 3 027 run of ~5 000 | 1 971 samples skipped | 1 252 µs | 5.32 ms |

The same program, the same hog: at priority 60 the loop does not notice it;
at priority 30 it loses 40% of its samples. Priority, not spare CPU, keeps
the loop on time.

![wake-up delay histogram, runs A to D](results/timing.png)

Faults, 10 rounds of `kill -9` each:

- **AI killed:** back with a new pid within 1 s every time; the loop switched
  to WFLC and kept running (one late cycle in one round, 2.4 ms worst; see
  the note in target-facts).
- **Control loop killed:** back within 1 s every time, and the spoon never
  held a stale command: the servo's 50 ms watchdog centred it in 7 rounds,
  and in 3 the new loop was commanding again before the watchdog was needed.
- **Isolation:** the AI runs as uid 1001 with every ability dropped; its
  attempt to open `/dev/servo0` is refused (`Permission denied`), and uid
  1001 cannot change settings.

QEMU nested inside WSL2 is not bare metal, so the absolute latencies are
those of this VM, not of real hardware.

## Build and run

### 1. Host only (no QNX needed): tests, simulator, dashboard

```bash
python3 -m pip install -r requirements.txt   # numpy, scipy, pytest; torch only to retrain
make test          # 60 C checks (filters, loop, delay formula, trust, watchdog) + Python tests
make demo-host     # host simulator + dashboard at http://127.0.0.1:8080
```

The dashboard says **host simulator** in a yellow banner. Its timing numbers
mean nothing; only the QNX target's do.

### 2. QNX 8.0 target in QEMU

Requires the QNX SDP 8.0 (free non-commercial licence from myQNX) on Ubuntu
or WSL2. Step by step, including KVM in WSL2: [docs/qemu-setup.md](docs/qemu-setup.md).

```bash
source ~/qnx800/qnxsdp-env.sh
make qnx                                   # qcc -Vgcc_ntox86_64 → build/qnx-x86_64/bin/
mkdir -p ~/steady-vm && cd ~/steady-vm
mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/.ssh/id_ed25519.pub --build --run=-h
IP=$(mkqnximage --getip)
cd -  && TARGET=$IP sh target/deploy.sh    # binaries, clips and scripts → /data/steady
ssh root@$IP sh /data/steady/run-demo.sh
python3 host/bridge/bridge.py --target $IP # dashboard at http://127.0.0.1:8080
```

On the target:

```bash
pidin -p steady-ctl                        # priority 60f, state RECEIVE between samples
cat /dev/imu0                              # the sensor, as text, 20 lines/s
/data/steady/bin/steady-cmd status
/data/steady/bin/steady-ai -t              # the AI tries to open the servo: refused
sh /data/steady/tests/kill-test.sh 10      # kill -9 the AI and the loop, 10 times each
sh /data/steady/tests/timing-runs.sh       # idle, CPU hog, AI hog, loop demoted
sh /data/steady/tests/isolation-test.sh
```

### 3. Retrain the AI (optional)

```bash
make train         # synthetic tremor → core/model_weights.h (about 30 s on a CPU)
make test          # the parity test checks C and Python give the same numbers
```

## Limits

- **Simulated hardware.** The sensor model has a one-sample delay, bias and
  noise; the servo is a frame-latched first-order lag with a slew limit and a
  deadband. A real spoon adds mechanics (backlash, resonance, the weight of
  the soup) that this does not model.
- **The soup test is tilt-only.** It counts spills from the tilt away from
  the intended angle, measured against the bowl's free-board. It does not
  model acceleration or slosh.
- **The motion data is a wrist sensor, not a spoon.** Tremor is taken from
  the PADS wrist gyroscope: X becomes pitch and Y becomes roll, band-passed
  3–12 Hz. Voluntary motion is the part below 2 Hz.
- **The AI never saw a real patient.** It was trained on synthetic tremor to
  keep the repository free of NC-SA data. Training on real patients, or
  adapting to each user, is the obvious next step.
- **QEMU timing is not hardware timing.** On a Raspberry Pi 4 (`make qnx
  ARCH=aarch64le`) the same tests give hardware numbers.
- Not a medical device; no clinical claims.

## Repository

```
common/       shared-memory layouts, config, seqlock/event helpers (plain C11)
core/         the portable controller: front end, WFLC, AI runtime, referee, actuator, world, soup
qnx/          the eight QNX programs + qcc Makefile        target/  run/stop/deploy + on-target tests
host/sim/     steady-hostsim: the same core at 500 Hz on Linux (simulator, batch eval, sweeps)
host/bridge/  dashboard server (stdlib only)               host/dashboard/  the dashboard (one HTML file)
host/data/    synthetic tremor, PADS download + conversion  host/train/  training, export, evaluation
tests/        C unit + closed-loop tests, Python tests     docs/ codelab/ results/
```

## Data and credits

Synthetic clips and the shipped model are ours (Apache-2.0). PADS
(PhysioNet, CC BY-NC-SA 4.0) is downloaded by you and never committed; see
[NOTICE](NOTICE) for the citations.

AI assistance: parts of the code and documentation were drafted with an AI
coding assistant. The team reviewed, tested and is responsible for all of it.
