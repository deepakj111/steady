# Steady

**The control system for a tremor-cancelling spoon, simulated end to end on
QNX 8.0. An AI predicts the tremor; the real-time OS makes sure a wrong,
late or dead AI can never move the spoon.**

![The Steady dashboard, fed live by the QNX 8.0 target](docs/img/dashboard-qnx.png)

*Live from the QNX 8.0 target in QEMU, 40 s after a counter reset. Top left:
the same synthetic tremor applied to an ordinary spoon (orange, 342 spills)
and to Steady (blue, 0). Right: 93% of the tremor removed by the AI
predictor; the timing of every 2 ms control cycle, measured on QNX (16 of
the 40 000 cycles since the loop started were late: the VM runs nested
inside WSL2).*

- **Category:** Robotics & Medical
- **Built for:** QNX SDP 8.0, target **x86_64 QEMU image made with `mkqnximage`**,
  toolchain **`qcc -Vgcc_ntox86_64`** (also builds clean for `aarch64le`)
- **Licence:** Apache-2.0 ([LICENSE](LICENSE)); data credits in [NOTICE](NOTICE)
- **Video:** ⟨link⟩ · **Codelab:** [codelab/](codelab/) · **Every measured
  number:** [results/target-facts.md](results/target-facts.md) · **Hazards:**
  [docs/hazards.md](docs/hazards.md)

## In 30 seconds

- **The problem.** A shaking hand spills the soup before it reaches the
  mouth. Action tremor (worst while the hand is being used), above all
  essential tremor, makes eating hard for millions of people.
- **What Steady does.** A gyroscope in the handle measures the hand 500
  times a second. A two-axis servo tilts the bowl the other way, so the soup
  stays level while the hand shakes.
- **The hard part.** A servo is always behind (18–36 ms for a cheap hobby
  servo), so the spoon must *predict* the tremor that far ahead. A small
  neural network predicts it better than the classic adaptive filter (the
  WFLC). But an AI can be wrong, late or crash, and this one holds food near
  someone's face.
- **The QNX answer.** Split the system in two. A small loop at priority 100,
  on its own CPU core, owns the servo and must answer within 2 ms of every
  sample. The AI is an unprivileged process at priority 20 that can only
  *offer* a prediction; the loop checks every offer and falls back to the
  classic filter in the same cycle if it is missing, late or out of range,
  and within about half a second if it is merely worse. QNX enforces the
  split: the whole safety chain runs above priority 63, which no
  unprivileged process can reach; the servo is a root-only device; the AI
  has given up every ability; and the kernel reports the instant a process
  dies.

**The evidence**

| What was tested | Result |
|---|---|
| Servo command within 2 ms of each sample, QNX 8.0 target ([timing](#real-time-behaviour-qnx-80-target)) | on time in **99.97%** of 44 940 cycles (15 late), idle and with a CPU hog filling the loop's own core |
| Same hog, loop lowered below it (priority 30) | the loop starves: 4 999 of 5 000 samples skipped in 10 s, the servo's watchdog centres the spoon, and it spills like an ordinary spoon (73 spills against 71). Priority, not spare CPU, keeps it on time |
| `kill -9` the AI, 10 times | back within 1 s each time; the loop never stopped (about one late cycle per kill) |
| `kill -9` the control loop, 10 times | the spoon never held a stale command: the watchdog centred it, or a new loop was commanding within 50 ms |
| The AI's process tries to open the servo, resize its slot, raise itself to priority 64, or change settings | all refused by the OS (8 of 8 isolation checks) |
| Simulation, synthetic strong Parkinson-like tremor (an engineering test signal) | **94%** of the angular tremor removed at the bowl (hobby servo), 96% (digital); spills 469/min → **0** |
| Simulation, 240 wrist recordings of 60 people from a public Parkinson's study ([PADS](#data-and-credits)) | never added more than **0.023°** of motion to any recording; on the 15 with strong tremor it removed **40%** on average. Gains on most real recordings are modest |

> **Not a medical device. Not tested on people. Every efficacy number here
> is from simulation.** There is no hardware: recorded or synthetic wrist
> motion plays the hand, a simulated servo plays the spoon handle, and a
> "soup test" counts spills from the tilt. That lets anyone reproduce the
> whole system, sensor to servo, on a laptop.

## Why a real-time OS, and why QNX

**Who it is for.** Essential tremor, the most common adult movement
disorder, affects about 0.9% of people of all ages and 4.6% of those aged 65
and over (Louis & Ferreira, *Movement Disorders* 2010, a meta-analysis of 28
population studies). It is an action tremor: it is worst exactly when the
hand is used, as in eating. Over 8.5 million people had Parkinson's disease
in 2019 ([WHO](https://www.who.int/news-room/fact-sheets/detail/parkinson-disease)).
Its classic rest tremor often quietens during movement, but many people
with Parkinson's also have action tremor.

**Prior art.** Hand-held tremor-cancelling spoons exist: a pilot study of
one in people with essential tremor reported 71–76% less tremor at the spoon
in a holding task (Pathak et al., *Movement Disorders* 29(6), 2014). Steady's
contribution is not the spoon. It is the control software: how to put a
learned predictor inside such a loop without having to trust it.

**Why prediction needs real time.** Cancelling tremor means moving the
spoon opposite to the hand *before* the hand gets there, so every
millisecond between sensor and servo has to be predicted away. Prediction
can only cancel a delay it **knows**. If the real delay differs from the one
predicted for by δ, a tremor of frequency f leaves about 2·sin(π·f·δ) of its
amplitude, whatever the predictor: at 6 Hz, 5 ms of unplanned delay leaves
19% of the tremor and 15 ms leaves 56%. The AI makes the prediction better;
the real-time OS makes the delay known. In the test suite the measured
residual matches this formula to within 0.002 for 8–40 ms of injected delay,
and the `extra delay` slider in the dashboard lets you watch it happen.

**Why QNX.** The AI is the least trustworthy part, so the system is built
so that it does not have to be trusted:

| The AI can... | ...and the system answers with (QNX mechanism) |
|---|---|
| be slow or late | it never sits on the control path. The loop never sends to it or waits for it; it reads a lock-free slot and checks its age every 2 ms |
| crash | `steady-guard` hears about it from the kernel at once (`_PULSE_CODE_DISCONNECT`), withdraws it (clears the AI's pid, which the loop checks every cycle) and restarts it |
| output garbage | NaN, out-of-range, frozen and stale outputs are rejected in the same cycle; the WFLC filter takes over |
| be subtly worse | a referee scores both predictors against what really happened, at the exact horizon each one is used at; the AI leads only while it is measurably better |
| be harmful | a do-no-harm gate stops cancelling when even the best predictor would beat doing nothing by too little |
| hog the CPU, or raise its priority | it runs at 20 and may climb to 63 at most; the sensor (101), loop (100), servo (99) and supervisor (70) sit above that, and the loop has its own core |
| try to move the servo | `/dev/servo0` is root-only (0600). The AI runs as its own uid with every ability denied (`procmgr_ability()`). `open()` fails |

This is the Simplex pattern from safety-critical control (L. Sha, "Using
simplicity to control complexity", *IEEE Software* 18(4), 2001): a complex,
high-performance controller beside a simple, verified one, with a decision
module that falls back to the simple one whenever the complex one cannot be
shown to be safe and better.

**Regulation.** A real tremor-stabilising utensil would be a medical device.
In the US, assistive eating utensils are Class I and generally exempt from
premarket notification (21 CFR 890.5050); in the EU it would likely be
Class I. Its software would still be expected to follow IEC 62304, probably
as safety class A or B. QNX offers safety-certified variants (QNX OS for
Safety, IEC 62304 Class C); this prototype runs standard QNX SDP 8.0, and a
certified OS does not make the device's own software compliant. What
Steady's design does is keep the safety-critical software item small: the
loop is about 1 000 lines of C with no heap and no file or console I/O,
and the AI stays outside that boundary. What a real device would still need
is in [docs/hazards.md](docs/hazards.md).

**Beyond spoons.** The pattern is general: *a learned model proposes, a
small real-time loop decides, and the OS keeps them apart*. Rehabilitation
exoskeletons, hand-held surgical instruments and powered prostheses all want
an AI in the loop and cannot let it have the last word.

## Architecture

```
 priority 101  imu-sim  ──/dev/imu0 (resource manager)── 2 ms timer pulse; each sample stamped with when it was due
                 │  MsgDeliverEvent() to every subscriber (registered events)
                 ├──────────────────────────────┬────────────────────────┐
 priority 100  steady-ctl (FIFO, fixed-prio chan,│                        │ every 4th sample
               pinned to its own CPU)            │                        ▼
                 │ reads gyro ring + AI slot     │             steady-ai  priority 20, uid 1101,
                 │ front end → WFLC → referee →  │             no abilities, off the loop's CPU;
                 │ horizon → choose → command    │             MLP 48→64→64→8; writes /steady_pred
                 │ devctl() ────────────────────►│
 priority 99   servo-sim  /dev/servo0 (root 0600): actuator, world, 50 ms watchdog, soup test
 priority 70   steady-guard  name_attach("steady-guard"); restarts ctl / ai on disconnect pulses
 priority 10   steady-tap  read-only telemetry → TCP 7400 → host bridge → dashboard
```

- **One clock.** The sensor drives everything. Nothing else polls or sleeps
  in a loop.
- **The loop is boring on purpose.** Per cycle it does one `MsgReceive`, two
  shared-memory reads and one `devctl`. No heap, no file or console I/O,
  bounded loops. Every input is range-checked; every output is clamped to
  ±15° and 600°/s; when it stops cancelling it ramps back to zero.
- **Actuator-aware look-ahead.** The loop predicts to the instant the servo
  will actually be at: the next frame latch, plus half a frame, plus the
  servo's own lag at the tracked tremor frequency, computed exactly for a
  cheap hobby servo (20 ms frames) and a fast digital one (4 ms).
- **Two predictors, one referee.** The WFLC (weighted-frequency Fourier
  linear combiner, the classic adaptive tremor filter) always runs and is
  always the fallback. The AI is a small neural network that forecasts the
  true tremor 5–40 ms ahead. The referee is a linear-phase band-pass of the
  measured motion: it delays the signal without distorting it, so it can
  score each forecast exactly at the instant that forecast was for.

Details: [docs/architecture.md](docs/architecture.md).

## Evidence of QNX use

| QNX 8.0 technology | Where (file → function) | What it does here |
|---|---|---|
| Resource managers (`dispatch`, `iofunc`, `resmgr_attach`) | `qnx/imu-sim/imu_sim.c` → `main`, `io_read`, `io_devctl`, `io_unblock`, `io_close_ocb`; `qnx/servo-sim/servo_sim.c` → `main`, `io_devctl` | `/dev/imu0` and `/dev/servo0` are real devices, used with `open`, `read`, `devctl`, `cat` and `ls -l` |
| `MsgDeliverEvent` + `MsgRegisterEvent` (secure events) | `imu_sim.c` → `on_tick`; clients in `steady_ctl.c`, `servo_sim.c`, `steady_ai.c` → `main` | "data ready" pulse to each subscriber at its own priority; only `/dev/imu0` may deliver it |
| `ConnectClientInfoExt` | `imu_sim.c` → `io_devctl` | non-root subscribers share two slots, so the AI cannot use up the loop's |
| Pulses, `timer_create` + `timer_settime(TIMER_ABSTIME)`, `pulse_attach`, `message_connect` | `imu_sim.c`, `servo_sim.c` → `main`; `steady_guard.c` → `main` | the 2 ms clock on a known grid, the 10 ms watchdog tick, the guard's 100 ms tick |
| `ChannelCreate(_NTO_CHF_FIXED_PRIORITY \| _NTO_CHF_PRIVATE)`, `MsgReceive`, `TimerTimeout` | `qnx/steady-ctl/steady_ctl.c` → `main` | the loop keeps its own priority whoever wakes it, and reports a silent sensor after 100 ms |
| Priority inheritance through `devctl` | `steady_ctl.c` → `main` (send); `servo_sim.c` → `io_devctl` | servo-sim (99) runs at 100 while it serves the loop |
| `SCHED_FIFO` / `SCHED_RR`, the 63/64 boundary, `ThreadCtl(_NTO_TCTL_RUNMASK)` | `qnx/lib/steady_qnx.c` → `steady_set_prio`, `steady_pin_to_cpu`, `steady_keep_off_cpu` | 101 / 100 / 99 / 70 above anything unprivileged; AI 20, telemetry 10; the loop owns the last CPU; `steady-cmd prio` lowers it live for the demo |
| `name_attach`, `name_open`, `_PULSE_CODE_DISCONNECT`, `ConnectDetach` | `qnx/steady-guard/steady_guard.c` → `main`, `on_death`; `steady_qnx.c` → `steady_guard_hello` | the kernel reports a death immediately, even after `kill -9`; no heartbeat. The guard publishes the pids it launched in `/steady_guard`, so "which pid is the AI?" is never answered by the AI |
| `procmgr_ability` (deny all, lock), `setgroups`/`setgid`/`setuid` | `qnx/steady-ai/steady_ai.c` → `drop_privileges`; `steady_guard.c` → `launch` | the AI cannot open the servo, change anything or outrank the loop; `steady-ai -t` proves it |
| `shm_open(O_EXCL)` + owner checks, `shm_ctl(SHMCTL_ANON \| SHMCTL_SEAL)` | `qnx/lib/steady_qnx.c` → `steady_shm_map`, `steady_shm_create_sealed` | nobody can plant a fake shared object before the system starts; the AI may write its slot but never resize it under the loop |
| POSIX shared memory, seqlocks, C11 atomics | `common/steady_shm.h`, `common/steady_sync.h`; all programs | lock-free rings and slots; a reader never blocks a writer |
| `mlockall`, stack pre-faulting | `steady_qnx.c` → `steady_lock_memory` | no page faults inside a cycle |
| `ClockCycles`, `SYSPAGE_ENTRY(qtime)`, `ClockPeriod` | `steady_qnx.c` → `steady_cycles_to_ns`, `steady_tick_ns` | per-cycle compute time in CPU cycles |
| `TraceEvent(_NTO_TRACE_INSERTSUSEREVENT)` | `steady_qnx.c` → `steady_trace`; `steady_ctl.c`, `steady_ai.c` | cycle start/end, source switches and AI inference appear in the System Profiler next to kernel events |
| `qcc`, `mkqnximage`, `pidin`, `slay`, `on -u`, `waitfor` | `qnx/Makefile`, `target/*.sh`, `target/tests/*.sh` | build, image, run, inspect, fault tests |

## Results

### Cancelling, in simulation (host simulator, same C code as the target)

**How it is measured.** "Tremor removed" is 1 − rms(residual)/rms(tremor)
of the angular tremor left at the bowl, over one full pass of each recording
after a 3 s warm-up (recordings are never looped). The soup test is an
angular measure too: the soup sits 2.5 mm below the rim, 25 mm from the
bowl's centre, so it spills when the bowl tilts more than 5.7° from where
the hand meant it to be, for at least 20 ms. It models tilt, not
acceleration or slosh.

**Engineering test signals** (synthetic tremor; the AI was trained on this
generator, so this is the optimistic case):

| recording | servo | no look-ahead | WFLC | AI | **Steady** | spills/min: ordinary → Steady |
|---|---|---|---|---|---|---|
| strong Parkinson-like, 5.7° rms | hobby, 20 ms frames | 40% | 66% | 94% | **94%** | 469 → **0** |
| | digital, 4 ms frames | 66% | 69% | 96% | **96%** | 469 → **0** |
| moderate essential-tremor-like, 2.9° | hobby | 26% | 72% | 91% | **91%** | 0 → 0 |
| healthy hand, 0.2° | hobby | 0% | 0% | 28% | 5% | 0 → 0 |

**Real wrist recordings** (PADS, a public Parkinson's smartwatch study; the
AI never saw any of it). The first 60 people give 240 recordings; 68 of
them, from 50 people, have at least 0.3° of tremor: 35 with Parkinson's, 18
other movement disorders, 5 multiple sclerosis, 2 atypical parkinsonism and
8 healthy controls. Hobby servo:

| predictor | mean | worst | made >5% worse | strong tremor (≥1°, 15 recordings): mean | spills, total |
|---|---|---|---|---|---|
| WFLC alone | 7% | −44% | 16 / 68 | 27% | 227 → 18 |
| AI alone | 16% | −55% | 13 / 68 | 39% | 227 → 17 |
| WFLC behind Steady's referee and gate (no AI) | 9% | −0.1% | 0 / 68 | 28% | 227 → 21 |
| **Steady** | **15%** | **0.0%** | **0 / 68** | **40%** | 227 → **16** |

The digital servo is similar (Steady: mean 17%, strong tremor 41%, worst
−0.0%). What this shows, honestly:

- **Real tremor is much harder than synthetic tremor.** Most recordings hold
  little rhythmic tremor, and there a predictor *adds* motion: cancelling
  blindly makes 13–16 of the 68 recordings more than 5% worse.
- **The referee and gate make the AI safe to use.** Steady acts on only 21
  of the 68 recordings and stands down on the rest. Over all 240 recordings
  it never added more than 0.023° of motion; the handful it made more than
  5% worse in relative terms (6 of 240, hobby servo) all had less than 0.2°
  of tremor. It never acted on the 8 healthy controls.
- **The AI adds real benefit where tremor is strong.** On the 15
  strong-tremor recordings Steady removes 40% on average, against 28% for
  the same referee and gate with the classic filter alone; 84–91% on the
  four with the strongest sustained tremor. The gate costs almost nothing
  there: the AI alone removes 39%. On the 19 holding and resting recordings
  Steady removes 43% on average.
- **The drinking task gains little.** 49 of the 68 recordings are a mimed
  drinking movement, where voluntary motion leaks into the tremor band:
  Steady gains 4% on average there and acts on only 4.
- **On held-out people the gains are smaller.** The PADS people are split
  by subject. On the 9 test recordings (6 people) never used to tune
  anything, Steady removes 6% on average (9% digital), acting on 3 of them
  and making none worse; the AI alone would remove 14% but make 2 of the 9
  more than 5% worse. The gate thresholds were tuned on the other 59. (One
  later change, a floor on how small a tremor the gate will start on, was
  made after seeing a test recording with almost no tremor, 0.03°; it
  changes no result with 0.3° or more.)
- **Spills.** 9 of the 68 recordings spill with an ordinary spoon. Steady
  stops all spills on the three worst (146, 53 and 12 → 0) and leaves the
  other six unchanged.

Reproduce: `make host && python3 host/data/download_pads.py --subjects 60 &&
python3 host/data/make_clips.py && python3 host/train/eval.py --clips
host/data/pads_clips --min-rms 0.3` (and `--part test` for the held-out
people). The per-recording results stay on your machine: PADS is CC
BY-NC-SA.

### Real-time behaviour (QNX 8.0 target)

Measured on QNX 8.0 in QEMU with KVM (4 vCPUs, 1 GB, on a Ryzen 5 5600H,
nested under WSL2) by `target/tests/timing-runs.sh`. Deadline: the servo
command is sent within 2 ms of the instant the sample was **due** on the
sensor's 2 ms grid, so a late sensor counts too. Every cycle was recorded:
[results/target-rec/](results/target-rec/), full tables in
[results/target-facts.md](results/target-facts.md).

| run | cycles | missed deadlines | wake-up p50 / p99 | sample→servo max | tremor removed, spills (ordinary → Steady) |
|---|---|---|---|---|---|
| A idle, 60 s | 30 019 | 2 | 205 / 417 µs | 2.94 ms | 93%, 462 → 0 |
| B CPU hog at priority 40: the loop's own core 100%, the others 90% | 14 921 | 13 | 180 / 1 251 µs | 3.46 ms | 79%, 230 → 3 |
| C same hog, and the AI wasting 75% of a CPU | 14 919 | 8 | 167 / 516 µs | 7.03 ms | 88%, 240 → 2 |
| D loop lowered to 30, below the same hog, 10 s | 22 of 5 000 | 4 999 samples skipped | — | — | 0%, 71 → 73 |

Same program, same hog. At priority 100 the loop keeps running and meets
99.9% of its deadlines; the AI, starved at priority 20, was covered by the
classic filter 11% of the time in run B. At 30 the loop does not run at
all: the servo's watchdog centres the spoon, and the soup spills as if
Steady were not there. The runs vary with the host: a repeat four minutes
earlier had 1, 0, 1 missed deadlines in A, B, C
([results/target-facts.md](results/target-facts.md)).

![wake-up delay histogram, runs A to D](results/timing.png)

**Faults** (`target/tests/kill-test.sh 10`, `kill -9`):

- **AI killed:** back with a new pid within 1 s every time; the loop never
  stopped and the WFLC covered the gap. Killing and restarting a process
  does cost the loop something on this VM: 8 deadline misses in the 5 351
  cycles right after the 10 kills, against 0 in 10 026 calm cycles measured
  just before.
- **Control loop killed:** back within 1 s every time, and the spoon never
  held a stale command: the servo's 50 ms watchdog centred it in 7 rounds,
  and in 3 the new loop was commanding again before the watchdog was needed.

**Isolation** (`target/tests/isolation-test.sh`, 8 of 8): the AI, as uid
1101 with every ability dropped, is refused the servo (`Permission
denied`), a resize of its slot (`Invalid argument`), priority 64 (`Operation
not permitted`) and the settings (`Permission denied`); the sensor, loop,
servo and supervisor all run above 63. Even a pulse cannot lift a non-root
thread past 63: the kernel caps it.

QEMU nested inside WSL2 is not bare metal: the absolute latencies are this
VM's, and host activity shows up as occasional late cycles (see
[results/target-facts.md](results/target-facts.md)).

## Build and run

### 1. Host only (no QNX needed): tests, simulator, dashboard

```bash
python3 -m pip install -r requirements.txt   # numpy, scipy, pytest; torch only to retrain
make test          # 67 C checks (filters, loop, delay law, referee, attacks on the referee, watchdog) + Python tests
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
mkdir -p ~/steady-vm && cd ~/steady-vm     # one-time network setup first: docs/qemu-setup.md, step 3
mkqnximage --type=qemu --arch=x86_64 --cpu=4 --ram=1G --ssh-ident=$HOME/.ssh/id_ed25519.pub --noprompt --build
setsid nohup mkqnximage --run=-h > run.log 2>&1 < /dev/null &   # boots the VM in the background
IP=$(mkqnximage --getip)
cd - && TARGET=$IP sh target/deploy.sh     # back in the repo: binaries, clips, scripts → /data/steady
ssh root@$IP sh /data/steady/run-demo.sh
python3 host/bridge/bridge.py --target $IP # dashboard at http://127.0.0.1:8080
```

On the target:

```bash
pidin -P steady-ctl                        # priority 100f, state RECEIVE between samples
cat /dev/imu0                              # the sensor, as text, 20 lines/s
/data/steady/bin/steady-cmd status
uname -a                                   # QNX noname 8.0.0 ... x86pc x86_64
/data/steady/bin/steady-ai -t              # the AI tries four things it must not do: all refused
sh /data/steady/tests/isolation-test.sh
sh /data/steady/tests/kill-test.sh 10      # kill -9 the AI and the loop, 10 times each
sh /data/steady/tests/timing-runs.sh       # idle, CPU hog, AI hog, loop lowered
```

### 3. Retrain the AI (optional)

```bash
make train         # synthetic tremor → core/model_weights.h (about 30 s on a CPU)
make test          # the parity test checks C and Python give the same numbers
```

## Limits

- **Simulated hardware.** The sensor model has a one-sample delay, bias and
  noise; the servo is a frame-latched first-order lag with a slew limit and a
  deadband. The hobby profile's 0.15° deadband is optimistic for a cheap
  servo; with 1°, strong-tremor removal on the real recordings falls from
  40% to 29%. Backlash, resonance, the weight of the food and the servo's
  reaction torque on the hand are not modelled.
- **The soup test is tilt-only.** At 5 Hz, 1 mm of tremor motion already
  means about 1 m/s² (≈ 5.7° of equivalent tilt) on the soup, which the test
  ignores. Read "spills" as an angular measure.
- **The motion data is a wrist sensor, not a spoon.** Tremor is taken from
  the PADS wrist gyroscope: X becomes pitch and Y becomes roll, band-passed
  3–12 Hz; voluntary motion is the part below 2 Hz.
- **The AI never saw a real patient.** It was trained on synthetic tremor to
  keep the repository free of NC-SA data. Training on real patients, or
  adapting to each user, is the obvious next step.
- **QEMU timing is not hardware timing.** The numbers above are from a VM
  nested inside WSL2. The code builds for `aarch64le` (`make qnx
  ARCH=aarch64le`) but has not run on real hardware.
- **Moving to hardware is more than swapping two drivers.** A real spoon
  would read the gyro and drive the servo from a small microcontroller with
  its own hardware watchdog, linked to QNX over a deterministic bus; the
  loop, the AI and the supervisor would stay on QNX. See
  [docs/hazards.md](docs/hazards.md) for what else a device needs.
- Not a medical device; no clinical claims.

## Repository

```
common/       shared-memory layouts, config, seqlock/event helpers (plain C11)
core/         the portable controller: front end, WFLC, AI runtime, referee, actuator, world, soup
qnx/          the eight QNX programs + qcc Makefile        target/  run/stop/deploy + on-target tests
host/sim/     steady-hostsim: the same core at 500 Hz on Linux (simulator, batch eval, sweeps)
host/bridge/  dashboard server (stdlib only)               host/dashboard/  the dashboard (one HTML file)
host/data/    synthetic tremor, PADS download + conversion  host/train/  training, export, evaluation
tests/        C unit + closed-loop tests, Python tests     codelab/  a step-by-step QNX tutorial + wake.c
docs/         architecture, hazards, QEMU setup, video plan  results/  target facts, timing, recordings
```

## Data and credits

Synthetic clips and the shipped model are ours (Apache-2.0). PADS (the
Parkinson's Disease Smartwatch dataset, PhysioNet, CC BY-NC-SA 4.0) is
downloaded by you, used only for non-commercial evaluation, and never
committed; see [NOTICE](NOTICE) for the citations.

AI assistance: parts of the code and documentation were drafted with an AI
coding assistant. The team reviewed, tested and is responsible for all of it.
