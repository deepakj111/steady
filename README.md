# Steady

**The control system for a tremor-cancelling spoon, simulated end to end on
QNX 8.0. An AI predicts the tremor; a small real-time loop checks every
prediction, drops a late, crashed or out-of-range AI within one 2 ms cycle
and a merely worse one within half a second, and is the only thing that can
move the servo.**

![The Steady dashboard, fed live by the QNX 8.0 target](docs/img/dashboard-qnx.png)

*Live from the QNX 8.0 target in QEMU, synthetic strong tremor, about 45 s
after a counter reset: the ordinary spoon (orange) spilled 342 times,
Steady (blue) none; 93% of the tremor removed, every 2 ms cycle timed on QNX.*

- **Category:** Robotics & Medical
- **Built for:** QNX SDP 8.0, target **x86_64 QEMU image made with `mkqnximage`**,
  toolchain **`qcc -Vgcc_ntox86_64`** (also builds clean for `aarch64le`)
- **Licence:** Apache-2.0 ([LICENSE](LICENSE)); data credits in [NOTICE](NOTICE)
- **Video:** [youtube.com/watch?v=J3YoTYvtQ4k](https://www.youtube.com/watch?v=J3YoTYvtQ4k) (2:34) · **Codelab:** [codelab/](codelab/) · **Every measured
  number:** [results/target-facts.md](results/target-facts.md) · **Real-data
  evaluation:** [docs/evaluation.md](docs/evaluation.md) · **Hazards:**
  [docs/hazards.md](docs/hazards.md)

## In 30 seconds

- **The problem.** A shaking hand spills the soup before it reaches the
  mouth. Action tremor (worst while the hand is being used), above all
  essential tremor, makes eating hard for millions of people.
- **What Steady does.** A gyroscope in the handle measures the hand 500
  times a second. A two-axis servo tilts the bowl the other way, so the bowl
  stays closer to level while the hand shakes.
- **The hard part.** A servo is always behind (18–36 ms for a cheap hobby
  servo), so the spoon must *predict* the tremor that far ahead. A small
  neural network predicts it better than the classic adaptive filter (the
  WFLC). But an AI can be wrong, late or crash, and this one holds food near
  someone's face.
- **The QNX answer.** Split the system in two. A small loop at priority 100,
  on a CPU the AI may not use, owns the servo and must answer within 2 ms of every
  sample. The AI is an unprivileged process at priority 20 that can only
  *offer* a prediction. The loop checks every offer against the classic
  filter in the same cycle, and against what really happened a moment
  later; it falls back to the filter, or to doing nothing, the moment the
  AI cannot be trusted. QNX enforces the split: the whole control chain runs
  above priority 63, which no unprivileged process can reach; the servo is
  a root-only device; the AI has given up every ability; and the kernel
  reports the instant a process dies.
- **Beyond spoons.** The pattern is general: *a learned model proposes, a
  small real-time loop decides, and the OS keeps them apart.*
  Rehabilitation exoskeletons, hand-held surgical instruments and powered
  prostheses all want an AI in the loop and cannot let it have the last
  word.

**The evidence**

| What was tested | Result |
|---|---|
| Servo command within 2 ms of each sample being due, QNX 8.0 target ([timing](#real-time-behaviour-qnx-80-target)) | on time for **99.8%** of 45 018 samples, idle and with a CPU hog filling the loop's own CPU (71 missed: 17 late, 54 skipped). In a third run the whole VM stalled for 8 s on the laptop; the servo's watchdog levelled the spoon each time the loop fell silent for 50 ms, as designed |
| Same CPU hog, loop lowered below it (priority 30) | the loop starves: 4 999 of about 5 000 samples skipped in 10 s, the servo's watchdog centres the spoon, and it spills like an ordinary spoon (79 spills against 82). Priority, not spare CPU, keeps it on time |
| `kill -9` the AI, 10 times | back with a new pid within 1 s, 10 / 10; the loop kept cycling (540–549 cycles in the second after each kill), with 11 misses in those 5 433 cycles against 11 in 10 032 calm cycles just before |
| `kill -9` the control loop, 10 times | back within 1 s, 10 / 10; each time the new loop was commanding within 50 ms, so the spoon never held a stale command |
| The AI's process tries to open the servo, resize its slot, raise itself to priority 64, or change settings | all refused by the OS (12 of 12 isolation checks, including the CPUs each process may use) |
| An AI that turns against the tremor (test suite) | dropped within 14 ms by a same-cycle cross-check against the classic filter; without it, it kept the servo for 0.37 s |
| Simulation, synthetic strong tremor (an engineering test signal the AI was trained on) | **94%** of the angular tremor removed at the bowl (hobby servo; 93% measured on the QNX target), 96% (digital); spills 469/min → **0** |
| Simulation, 240 wrist recordings of 60 people from a public Parkinson's study ([PADS](#data-and-credits)) | never added more than **0.023°** rms to any recording (with the modelled servo); on the 15 with the most tremor-band motion it removed **39%** on average, acting on 8 and standing down on 7; on people held out from tuning, **6%** |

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

**Prior art.** Hand-held tremor-cancelling spoons exist. A pilot study of
one in 15 people with essential tremor reported 71–76% less tremor at the
spoon across holding, eating and transferring tasks (accelerometer, 11
people, device on vs off; Pathak et al., *Movement Disorders* 29(6):838–842,
2014). That was measured on people with a real device; Steady's simulated
numbers are not comparable. Steady's contribution is not the spoon. It is
the control software: how to put a learned predictor inside such a loop
without having to trust it.

**Why prediction needs real time.** Cancelling tremor means moving the
spoon opposite to the hand *before* the hand gets there, so every
millisecond between sensor and servo has to be predicted away. Prediction
can only cancel a delay it **knows**. If the real delay differs from the
planned one by δ, a tremor of frequency f leaves about 2·sin(π·f·δ) of its
amplitude, whatever the predictor: at 6 Hz, 5 ms of unplanned delay leaves
19% of the tremor, 15 ms leaves 56%, and beyond 28 ms cancelling *adds*
tremor. The AI makes the prediction better; the real-time OS makes the delay
known. With a perfect predictor on the fast servo, the test suite's
measured residual matches this formula to within 0.002 for 8–40 ms of
injected delay. The dashboard's `extra delay` slider shows it live; on the
hobby servo the delay acts in whole 20 ms frames, so 10 ms changes little,
20 ms takes removal from 94% to 40%, and 40 ms makes Steady spill like an
ordinary spoon.

**Why QNX.** The AI is the least trustworthy part, so the system is built
so that it does not have to be trusted:

| The AI can... | ...and the system answers with (QNX mechanism) |
|---|---|
| be slow or late | it never sits on the control path. The loop never sends to it or waits for it; it reads a lock-free slot and checks its age every 2 ms |
| crash | `steady-guard` hears about it from the kernel at once (`_PULSE_CODE_DISCONNECT`), withdraws it (clears the AI's pid, which the loop checks every cycle) and restarts it |
| output garbage | NaN, out-of-range, frozen and stale outputs are rejected in the same cycle; the WFLC filter takes over |
| turn against the tremor | every cycle the loop compares the AI with the WFLC; while the WFLC has a good record, an AI far from it is dropped at once |
| be subtly worse | a referee scores both predictors against what really happened, at the exact horizon each one is used at; the AI leads only while it is measurably better |
| be harmful | a do-no-harm gate stops cancelling when even the best predictor would beat doing nothing by too little. It scores the prediction, assuming the servo does what it is told ([Limits](#limits)) |
| hog the CPU, or raise its priority | it runs at 20 and may climb to 63 at most; the sensor (101), loop (100), servo (99) and supervisor (70) sit above that. The loop has a CPU of its own; the AI is pinned to another and limited to 4 threads and 64 MB |
| try to move the servo | `/dev/servo0` is root-only (0600). The AI runs as its own uid with every ability denied (`procmgr_ability()`). `open()` fails |

This is inspired by the Simplex pattern from safety-critical control (L.
Sha, "Using simplicity to control complexity", *IEEE Software* 18(4), 2001):
a complex, high-performance controller beside a simple one, with a decision
module that falls back to the simple one. Here the simple side is the
classic filter and, in the end, doing nothing. A real device would be a
medical device; what that would take, including the regulation, is in
[docs/hazards.md](docs/hazards.md).

## Architecture

```
 priority 101  imu-sim  ──/dev/imu0 (resource manager)── 2 ms timer pulse; each sample stamped with when it was due
                 │  MsgDeliverEvent() to every subscriber (registered events)
                 ├──────────────────────────────┬────────────────────────┐
 priority 100  steady-ctl (FIFO, fixed-prio chan,│                        │ every 4th sample
               pinned to the last CPU)           │                        ▼
                 │ reads gyro ring + AI slot     │             steady-ai  priority 20, uid 1101,
                 │ front end → WFLC → referee →  │             no abilities, pinned to CPU 0;
                 │ cross-check → choose → command│             MLP 48→64→64→8; writes /steady_pred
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
  ±15° and 600°/s; whenever it stops cancelling it ramps back to level at
  60°/s.
- **Actuator-aware look-ahead.** The loop predicts to the instant the servo
  will actually be at: the next frame latch, plus half a frame, plus the
  servo's own lag at the tracked tremor frequency, computed exactly for a
  cheap hobby servo (20 ms frames) and a fast digital one (4 ms).
- **Two predictors, two checks.** The WFLC (weighted-frequency Fourier
  linear combiner, the classic adaptive tremor filter) always runs and is
  always the fallback. The AI is a small neural network that forecasts the
  true tremor 5–40 ms ahead. The loop compares the two every cycle, and a
  referee (a linear-phase band-pass of the measured motion) scores each
  forecast at the instant it was for, once that instant has passed.

Details: [docs/architecture.md](docs/architecture.md).

## Evidence of QNX use

| QNX 8.0 technology | Where (file → function) | What it does here |
|---|---|---|
| Resource managers (`dispatch`, `iofunc`, `resmgr_attach`) | `qnx/imu-sim/imu_sim.c` → `main`, `io_read`, `io_devctl`, `io_unblock`, `io_close_ocb`; `qnx/servo-sim/servo_sim.c` → `main`, `io_devctl` | `/dev/imu0` and `/dev/servo0` are real devices, used with `open`, `read`, `devctl`, `cat` and `ls -l` |
| `MsgDeliverEvent` + `MsgRegisterEvent` (registered events) | `imu_sim.c` → `on_tick`; clients in `steady_ctl.c`, `servo_sim.c`, `steady_ai.c` → `main` | "data ready" pulse to each subscriber at its own priority; only the server it was registered with may deliver it |
| `ConnectClientInfoExt` | `imu_sim.c` → `io_devctl` | non-root subscribers share two slots, so the AI cannot use up the loop's |
| Pulses, `timer_create` + `timer_settime(TIMER_ABSTIME)`, `pulse_attach`, `message_connect` | `imu_sim.c`, `servo_sim.c` → `main`; `steady_guard.c` → `main` | the 2 ms clock on a known grid, the 10 ms watchdog tick, the guard's 10 ms tick |
| `ChannelCreate(_NTO_CHF_FIXED_PRIORITY \| _NTO_CHF_PRIVATE)`, `MsgReceive`, `TimerTimeout` | `qnx/steady-ctl/steady_ctl.c` → `main` | the loop keeps its own priority whoever wakes it, and reports a silent sensor after 100 ms |
| Priority inheritance through `devctl` | `steady_ctl.c` → `main` (send); `servo_sim.c` → `io_devctl` | servo-sim (99) runs at 100 while it serves the loop |
| `SCHED_FIFO` / `SCHED_RR`, the 63/64 boundary, `ThreadCtl(_NTO_TCTL_RUNMASK)` | `qnx/lib/steady_qnx.c` → `steady_set_prio`, `steady_pin_to_cpu`, `steady_keep_off_cpu` | 101 / 100 / 99 / 70 above anything unprivileged; AI 20, telemetry 10; the loop owns the last CPU and each helper is pinned to another (QNX 8.0 takes a runmask of one CPU, all CPUs or a boot-time cluster) |
| `name_attach`, `name_open`, `_PULSE_CODE_DISCONNECT`, `ConnectDetach` | `qnx/steady-guard/steady_guard.c` → `main`, `on_death`; `steady_qnx.c` → `steady_guard_hello` | the kernel reports a death immediately, even after `kill -9`; no heartbeat. The guard publishes the pids it launched in `/steady_guard`, so "which pid is the AI?" is never answered by the AI |
| `procmgr_ability` (deny all, lock), `setgroups`/`setgid`/`setuid`, `setrlimit` | `qnx/steady-ai/steady_ai.c` → `drop_privileges`; `steady_guard.c` → `launch` | the AI cannot open the servo, change anything, outrank the loop or exhaust the system; `steady-ai -t` proves it |
| `shm_open(O_EXCL)` + owner checks, `shm_ctl(SHMCTL_ANON \| SHMCTL_SEAL)` | `qnx/lib/steady_qnx.c` → `steady_shm_map`, `steady_shm_create_sealed` | nobody can plant a fake shared object before the system starts; the AI may write its slot but never resize it under the loop |
| POSIX shared memory, seqlocks, C11 atomics | `common/steady_shm.h`, `common/steady_sync.h`; all programs | lock-free rings and slots; a reader never blocks a writer |
| `mlockall`, stack pre-faulting | `steady_qnx.c` → `steady_lock_memory` | no page faults inside a cycle |
| `ClockCycles`, `SYSPAGE_ENTRY(qtime)`, `ClockPeriod` | `steady_qnx.c` → `steady_cycles_to_ns`, `steady_tick_ns` | per-cycle compute time in CPU cycles; the OS tick bounds the sensor grid's phase |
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
| strong slow tremor, 5.7° rms | hobby, 20 ms frames | 40% | 66% | 94% | **94%** | 469 → **0** |
| | digital, 4 ms frames | 66% | 69% | 96% | **96%** | 469 → **0** |
| moderate essential-tremor-like, 2.9° | hobby | 26% | 72% | 91% | **91%** | 0 → 0 |
| healthy hand, 0.2° | hobby | 0% | 0% | 28% | 5% | 0 → 0 |

**Real wrist recordings** (PADS, a public Parkinson's smartwatch study; the
AI never saw any of it). The first 60 people give 240 recordings; 68 of
them, from 50 people, have at least 0.3° rms of motion in the 3–12 Hz
tremor band (in the drinking task much of it is voluntary). The gate was
tuned on these people, except the 6 held out. Hobby servo:

| predictor | mean | worst | made >5% worse | ≥1° in the band (15 recordings): mean | spills, total |
|---|---|---|---|---|---|
| WFLC alone | 7% | −44% | 16 / 68 | 27% | 227 → 18 |
| AI alone | 16% | −55% | 13 / 68 | 39% | 227 → 17 |
| WFLC behind Steady's checks and gate (no AI) | 9% | −0.1% | 0 / 68 | 28% | 227 → 21 |
| **Steady** | **15%** | **−0.5%** | **0 / 68** | **39%** | 227 → **16** |
| Steady, 9 recordings of 6 people held out from tuning | 6% | −0.5% | 0 / 9 | | 6 → 6 |

What this shows, honestly (details, per group and per person, in
[docs/evaluation.md](docs/evaluation.md)):

- **Real tremor is much harder than synthetic tremor.** Most recordings hold
  little rhythmic tremor, and there a predictor *adds* motion: cancelling
  blindly makes 13–16 of the 68 recordings more than 5% worse.
- **The checks and the gate stopped the AI making things worse, in this
  simulation.** Steady acts on 21 of the 68 and stands down on the rest.
  Over all 240 recordings it never added more than 0.023° rms; the 6 it made
  more than 5% worse in relative terms all had under 0.2° of band motion. Of
  the 36 healthy-control recordings, it acted briefly on 4, adding at most
  0.011°. All of this assumes the servo does what the model says ([Limits](#limits)).
- **The AI adds real benefit where there is tremor to cancel.** On the 15
  recordings with ≥1° rms in the band, Steady removes 39% on average
  (median 48%) against 28% for the classic filter behind the same gate:
  per person, the AI adds 11 points (95% interval 4 to 19, 11 people). It
  acts on 8 of the 15 and stands down on 7. The best four (84–91%) come
  from three people, and one is a resting recording.
- **Drinking gains little; held-out people gain little.** 49 of the 68 are
  a mimed drinking movement: 4% on average. On the 6 people held out from
  tuning, 6% (9% digital), with none made worse; the AI alone would make 2
  of their 9 recordings worse.
- **Who is in the data.** By recording: 35 Parkinson's, 18 other movement
  disorders, 5 multiple sclerosis, 2 atypical parkinsonism and 8 healthy
  controls. The dataset does not say which, if any, have essential tremor.

### Real-time behaviour (QNX 8.0 target)

Measured on QNX 8.0 in QEMU with KVM (4 vCPUs, 1 GB, on a Ryzen 5 5600H,
nested under WSL2) by `target/tests/timing-runs.sh`. Deadline: the servo
command is sent within 2 ms of the instant the sample was **due** on the
sensor's 2 ms grid. A sample the loop never got to (skipped) counts as a
miss, the same as a late command. Every cycle was recorded:
[results/target-rec/](results/target-rec/), full tables in
[results/target-facts.md](results/target-facts.md).

| run | samples | missed: late + skipped | wake-up p50 / p99 | sample→servo max | tremor removed, spills (ordinary → Steady) |
|---|---|---|---|---|---|
| A idle, 60 s | 30 005 | 30 (9 + 21) | 250 / 1 520 µs | 3.04 ms | 90%, 471 → 0 |
| B CPU hog at priority 40: the loop's own CPU 100%, the others 90%, 30 s | 15 013 | 41 (8 + 33) | 397 / 1 208 µs | 4.11 ms | 86%, 231 → 1 |
| C same hog, and the AI wasting 75% of a CPU, 30 s | 15 005 | 2 546 (486 + 2 060), 2 349 of them in one 8 s stall of the whole VM | 419 / 3 249 µs | 45.3 ms | 66%, 194 → 13 |
| D loop lowered to 30, below the same hog, 10 s | 12 ran | 4 999 skipped | — | — | 0%, 82 → 79 |

Same program, same hog. At priority 100 the loop keeps running: in run B
it met 99.7% of its deadlines with the hog filling its own CPU. At 30 it
does not run at all: the servo's watchdog centres the spoon, and the soup
spills as if Steady were not there.

Run C shows the limits of a laptop VM. For 8 seconds the whole VM barely
ran: the loop's own compute time, normally about 0.1 ms, reached 10 ms,
which nothing inside QNX can do to a priority-100 thread. The loop missed
2 349 samples in those 8 s, the servo's watchdog levelled the spoon 3
times, and 13 spills got through; the other 22 s of the run were clean.
The same three runs an hour earlier, on the same laptop, missed 18, 52 and
77 samples with no watchdog trip; on Dec 12, 2–13 late commands and 2–94
skipped samples per run. Late cycles also come from the 1 ms OS tick that
fires the sensor's timer, which this VM sometimes delivers a tick late for
seconds at a time; that lateness counts against every deadline too
([results/target-facts.md](results/target-facts.md)).

![wake-up delay histogram, runs A to D](results/timing.png)

**Faults** (`target/tests/kill-test.sh 10`, `kill -9`):

- **AI killed:** back with a new pid within 1 s every time; the loop never
  stopped and the WFLC covered the gap: 11 deadline misses in the 5 433
  cycles right after the 10 kills, against 11 in the 10 032 calm cycles
  measured just before (an hour earlier: 0 after the kills, 27 calm).
- **Control loop killed:** back within 1 s every time, and the spoon never
  held a stale command: in all 10 rounds the new loop was commanding again
  within 50 ms, before the servo's watchdog was needed. (On Dec 12 the
  watchdog centred it in 7 of 10 rounds; either way the spoon is safe.)

**Isolation** (`target/tests/isolation-test.sh`, 12 of 12): the AI, as uid
1101 with every ability dropped, is refused the servo (`Permission
denied`), a resize of its slot (`Invalid argument`), priority 64 (`Operation
not permitted`) and the settings (`Permission denied`); the sensor, loop,
servo and supervisor all run above 63; a uid-1101 thread that asks for
pulses at priority 80 is capped by the kernel at 63; and the AI, supervisor
and telemetry each run on a CPU that is not the loop's.

QEMU nested inside WSL2 is not bare metal: the absolute latencies are this
VM's, and host activity shows up as occasional late cycles (see
[results/target-facts.md](results/target-facts.md)).

## Build and run

### 1. Host only (no QNX needed): tests, simulator, dashboard

```bash
python3 -m pip install -r requirements.txt   # numpy, scipy, pytest; torch only to retrain
make test          # 73 C checks (filters, loop, delay law, referee, attacks on it, watchdog) + 9 Python tests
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
mkqnximage --type=qemu --arch=x86_64 --cpu=4 --ram=1G --ssh-ident=$HOME/.ssh/id_ed25519.pub --build
setsid nohup mkqnximage --run=-h > output/run.log 2>&1 < /dev/null &   # boots the VM in the background
IP=$(mkqnximage --getip)
cd - && TARGET=$IP sh target/deploy.sh     # back in the repo: binaries, clips, scripts → /data/steady
ssh root@$IP sh /data/steady/run-demo.sh
python3 host/bridge/bridge.py --target $IP # dashboard at http://127.0.0.1:8080
```

The image is the stock `mkqnximage` QEMU image (no custom snippets); Steady
lives on its `/data` partition. On the target:

```bash
pidin -P steady-ctl                        # priority 100f, state RECEIVE between samples
pidin -p steady-ctl rmasks                 # runmask 0x8: the last of 4 CPUs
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
  deadband. Backlash, resonance, the weight of the food and the servo's
  reaction torque on the hand are not modelled.
- **The checks score the prediction, not the bowl.** They cannot see a servo
  that does not do what it was told, or a delay the loop does not know
  about. On the 68 real recordings: with a 1° servo deadband (0.15°
  modelled), Steady removes 7% on average and makes 2 worse (worst −27%);
  with a servo lag of 40 ms that the loop thinks is 10 ms, 7%; with 40 ms
  of delay it does not know about, it makes 15 worse (worst −51%) and spills
  more than an ordinary spoon (237 against 227). A device must measure its bus and servo
  latency, and should measure the result (a bowl IMU or servo position
  feedback) and stand down on it ([docs/evaluation.md](docs/evaluation.md)).
- **The soup test is tilt-only.** At 5 Hz, 1 mm of tremor motion already
  means about 1 m/s² (≈ 5.7° of equivalent tilt) on the soup, which the test
  ignores. Read "spills" as an angular measure; it counts fast voluntary
  movement too.
- **The motion data is a wrist sensor, not a spoon.** A watch sits above the
  wrist joint, so it misses much of the wrist flexion that dominates
  essential tremor. Tremor is taken as the 3–12 Hz band and voluntary motion
  as the part below 2 Hz; dropping the 2–3 Hz band in between makes the two
  easier to tell apart than in life.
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
docs/         architecture, evaluation, hazards, QEMU setup, video plan   results/  target facts, timing, recordings
```

## Data and credits

Synthetic clips and the shipped model are ours (Apache-2.0). PADS (the
Parkinson's Disease Smartwatch dataset, PhysioNet, CC BY-NC-SA 4.0) is
downloaded by you, used only for non-commercial evaluation, and never
committed; see [NOTICE](NOTICE) for the citations. Thanks to the people who
took part in it.

AI assistance: parts of the code and documentation were drafted with an AI
coding assistant. The team reviewed, tested and is responsible for all of it.
