# Facts measured on the QNX 8.0 target

Real runs only (docs/qemu-setup.md, step 5). Every target number in the
README comes from here. Raw outputs: [isolation-test.txt](isolation-test.txt),
[kill-test.txt](kill-test.txt), [timing-summary.txt](timing-summary.txt),
[timing.md](timing.md), [timing.png](timing.png), and every recorded control
cycle in [target-rec/](target-rec/) (`timing_report.py` reads them as they
are).

## Setup

| item | value |
|---|---|
| dates | 2026-12-12 (first runs), 2026-12-13 (current build: isolation, timing, kill test) |
| QNX version (`uname -a` on the target) | `QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64` |
| SDP | QNX SDP 8.0 (`com.qnx.qnx800/8.0.0.00141`, Software Center auto-patch on), non-commercial licence |
| compiler (`qcc -V`) | gcc 12.2.0, `gcc_ntox86_64`; also builds clean for `gcc_ntoaarch64le` |
| target | x86_64 QEMU image from `mkqnximage --type=qemu --cpu=4 --ram=1G` |
| host CPU, OS | AMD Ryzen 5 5600H (6 cores / 12 threads), Ubuntu 24.04 on WSL2 (Windows), QEMU 8.2.2 |
| KVM on? vCPUs, RAM | yes (`--enable-kvm --cpu host`, nested under WSL2's Hyper-V), 4 vCPUs, 1 GB |
| tick (`imu-sim` start-up line) | 1 000 000 ns; sample period 2 000 000 ns (500 Hz) |
| priorities (`pidin`) | imu-sim 101f, steady-ctl 100f, servo-sim 99f (100 while serving the loop), steady-guard 70f, steady-ai 20r, steady-tap 10r |
| CPUs (`pidin -p X rmasks`) | steady-ctl 0x8 (CPU 3); steady-ai 0x1, steady-guard 0x2, steady-tap 0x4; imu-sim and servo-sim on any CPU. QNX 8.0 accepts only one CPU, all CPUs or a boot-defined cluster as a runmask, so "every CPU but 3" (0x7) is refused with `EINVAL` |
| AI limits (`pidin -p steady-ai rlimits`) | address space 64 MB, 4 threads, 4 processes, 32 open files, no core file |
| model | `synthetic-v1`, id 0x92a9406a |

## Isolation (`tests/isolation-test.sh`): 12 of 12 passed

Run 2026-12-13 on the final build ([isolation-test.txt](isolation-test.txt)).

| check | result |
|---|---|
| the AI (`steady-ai -t`, uid 1101, every ability denied) opens `/dev/servo0` | `refused: Permission denied` |
| ...resizes its own slot `/steady_pred` (sealed by steady-ctl) | `refused: Invalid argument` |
| ...raises itself to priority 64 | `refused: Operation not permitted` |
| ...opens the settings `/steady_cmd` for writing | `refused: Permission denied` |
| uid 1101 runs `steady-cmd mode none` from a shell | exit 1 |
| the running AI's credentials (`pidin user`) | uid, gid, euid, egid, suid, sgid all 1101; group list 1101 only |
| imu-sim, steady-ctl, servo-sim, steady-guard above 63 (4 checks) | 101, 100, 100 (inherited from the loop), 70 |
| steady-ai below the control chain | 20 |
| uid 1101 subscribes to `/dev/imu0` asking for priority 80 (`on -u 1101:1101 wake 80`, the codelab's program) | its thread runs at 63: the pulse lifts it, the kernel caps it |
| steady-ai, steady-guard, steady-tap share no CPU with the loop (3 checks) | runmasks 0x1, 0x2, 0x4 against the loop's 0x8 |

The last three checks are new. Before them, the AI and telemetry asked for
"every CPU but the loop's", QNX 8.0 refused the mask, and two of the three
callers ignored the error: they ran on every CPU, the loop's included,
while the docs said otherwise.

Also checked on the final build, by hand (`steady-cmd ai F`, then
`steady-cmd status`): wild → reason 5 (out of range), frozen → 6, late → 3
(stale), nan → 4, invert → 13 (AI disagrees with WFLC); normal → the AI
back in charge within 4 s.

## Fault tests (`tests/kill-test.sh 10`, SIGKILL), 2026-12-13

| check | result |
|---|---|
| AI killed: back with a new pid within 1 s, loop kept cycling | 10 / 10 (540–549 cycles in the second after each kill) |
| AI killed: deadline misses in the second after each kill | 11 in 5 433 cycles; calm baseline measured first: 11 in 10 032 |
| loop killed: back with a new pid within 1 s | 10 / 10 |
| loop killed: spoon never held a stale command | 10 / 10: the new loop was commanding within 50 ms every time, so the watchdog was never needed |

Final build, run right after the timing runs below. The calm baseline is
the host: a game was running on the laptop. An hour earlier, on the same
laptop, the same test gave 0 misses after the kills against 27 in 10 009
calm cycles, again 20 / 20. On Dec 12, with a quieter host,
the same test gave 8 misses in 5 351 cycles after the kills against 0 in
10 026 calm ones, and the watchdog centred the spoon in 7 of the 10 loop
kills (a new loop within 50 ms in the other 3). Both are safe outcomes;
which one happens depends on how fast the restart is.

## Timing (`tests/timing-runs.sh`, then `host/analysis/timing_report.py`)

Wake-up delay = the instant the sample was **due** on imu-sim's 2 ms grid →
steady-ctl running, so imu-sim's own lateness is included. Deadline = servo
command sent within 2 ms of that instant; a sample the loop never got to
(skipped) counts as a miss too. Times in µs. "Tremor removed" is over the
whole run (`steady-cmd status`, since the reset at its start).

Final run, 2026-12-13 11:46 target time, final build, laptop on mains, a
game running on it (recordings in `target-rec/`; the isolation test on the
same build: 12 of 12):

| run | samples | late | skipped | wake p50 | wake p99 | wake p99.9 | wake max | compute p99.9 | compute max | sample→servo p99 | sample→servo max | AI in charge | tremor removed | spills, ordinary → Steady |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| A idle, 60 s | 30 005 | 9 | 21 | 250 | 1 520 | 1 680 | 3 014 | 104 | 532 | 1 564 | 3 040 | 99% | 90% | 471 → 0 |
| B hog at 40: loop's CPU 100%, others 90%, 30 s | 15 013 | 8 | 33 | 397 | 1 208 | 1 731 | 4 052 | 102 | 590 | 1 241 | 4 114 | 97% | 86% | 231 → 1 |
| C hog + the AI wasting 75% of a CPU, 30 s | 15 005 | 486 | 2 060 | 419 | 3 249 | 11 306 | 25 136 | 1 078 | 9 968 | 3 813 | 45 278 | 67% | 66% | 194 → 13 |
| D loop lowered to 30 below the hog, 10 s | 12 ran | 0 | 4 999 | — | — | — | — | — | — | — | — | — | 0% | 82 → 79 |

A and B: 71 of 45 018 samples missed (17 late, 54 skipped), 99.8% on time,
no watchdog trip. C: 2 546 missed and 3 watchdog trips, 2 349 of the misses
in one 8-second stretch (8–16 s into the run) in which the loop ran 2 094 of
4 000 cycles and its own compute time reached 9 968 µs; the other 22 s
missed 197. D: the watchdog tripped once.

- **C is a host stall.** The loop's compute time is about 100 µs at
  p99.9 in A and B. Reaching 10 ms means a priority-100 thread, which
  inside the guest only imu-sim (a few µs per sample) can preempt, lost
  its vCPU for that long: only the hypervisor can do that. The watchdog
  did what it is for: every time the loop fell silent for 50 ms the servo
  levelled the spoon. With the AI starved as well, the referee used
  the WFLC 33% of the time.
- **D: priority, not spare CPU.** The same hog takes the loop's CPU
  completely: 4 999 samples skipped in 10 s, the servo's watchdog centred
  the spoon, and Steady spilled as often as an ordinary spoon (79 against
  82).
- **Late ticks.** In this VM the 1 ms OS tick that fires imu-sim's timer is
  sometimes delivered a tick late for seconds at a time: the wake-up delay
  then sits near 1.1 ms instead of 0.2 ms. The grid follows the earliest
  firing, so the extra tick is counted as the sensor's lateness, against
  every deadline. In this run 3–13% of cycles were at that level; an hour
  earlier, 48–68%.

Earlier run the same day, 2026-12-13 11:36 target time, the build before
the histogram change (same control code), same laptop and game:

| run | samples | late | skipped | wake p50 | wake p99 | wake p99.9 | wake max | compute p99.9 | compute max | sample→servo p99 | sample→servo max | AI in charge | tremor removed | spills, ordinary → Steady |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| A idle, 60 s | 30 007 | 11 | 7 | 1 105 | 1 295 | 1 686 | 3 139 | 99 | 604 | 1 349 | 4 212 | 100% | 93% | 470 → 0 |
| B hog at 40: loop's CPU 100%, others 90%, 30 s | 15 002 | 18 | 34 | 1 009 | 1 293 | 1 967 | 3 147 | 135 | 2 010 | 1 324 | 3 713 | 99% | 89% | 229 → 0 |
| C hog + the AI wasting 75% of a CPU, 30 s | 15 005 | 21 | 56 | 284 | 1 296 | 2 017 | 2 898 | 99 | 632 | 1 319 | 3 719 | 90% | 84% | 231 → 0 |
| D loop lowered to 30 below the hog, 10 s | 4 ran | 0 | 5 003 | — | — | — | — | — | — | — | — | — | 0% | 80 → 77 |

A to C: 147 of 60 014 samples missed (50 late, 97 skipped), 99.8% on time,
no watchdog trip; the wake-up p50 sat at 166–215 µs or 1 048–1 124 µs
depending on the tick.

Earlier run, 2026-12-12 14:03, previous build, quieter host ("missed" here
counts late commands only; the recordings were replaced by the run above):

| run | cycles | missed | skipped samples | wake p50 | wake p99 | wake p99.9 | wake max | compute max | sample→servo p99 | sample→servo max | AI in charge | tremor removed | spills, ordinary → Steady |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| A idle, 60 s | 30 019 | 2 | 2 | 205 | 417 | 844 | 2 693 | 352 | 459 | 2 944 | 100% | 93% | 462 → 0 |
| B hog at 40: loop's CPU 100%, others 90%, 30 s | 14 921 | 13 | 94 | 180 | 1 251 | 1 806 | 3 410 | 565 | 1 279 | 3 458 | 89% | 79% | 230 → 3 |
| C hog + the AI wasting 75% of a CPU, 30 s | 14 919 | 8 | 73 | 167 | 516 | 1 384 | 6 772 | 5 490 | 541 | 7 030 | 99% | 88% | 240 → 2 |
| D loop lowered to 30 below the hog, 10 s | 22 | 0 | 4 999 | — | — | — | — | — | — | — | — | 0% | 71 → 73 |

The two days differ mostly in the host: on Dec 12 the tick was rarely late
(wake p50 167–205 µs). On battery power (Dec 13, before the run above)
idle p99 was 2.5–3.6 ms for both the previous and the current build, so
every number here was measured on mains. The spread between these runs is
the honest picture of this setup: QEMU inside WSL2 on a laptop.

How the timestamps work: timers fire on the 1 ms OS tick, and in this VM the
tick's phase can step by a whole tick now and then. imu-sim therefore takes
each sample's number from the clock and follows the timer's earliest firing
over the last 0.5–1 s; a sample whose time passed while it could not run is
skipped and counted as a miss by the loop. (A first version counted timer
pulses instead; the count drifted ahead of the clock and every sample looked
17 ms late. It is in the codelab's pitfalls.)

## Host pauses

During a 10-minute soak on Dec 12 the whole VM was frozen for about 18
minutes (its clock fell 18 minutes behind the host's: the laptop or WSL
paused). On resume the loop counted about 8 000 skipped samples and the
watchdog tripped once. That soak is not used anywhere; its recording also
filled the 63 MB `/data` partition, which is why steady-tap now keeps only
the newest 32 fault captures and stops a recording, with an event, when a
write fails. On Dec 13, with Windows' own maintenance (a malware scan and
an update install) holding the laptop's CPU at 100%, the loop's compute
time reached 10 ms and the watchdog tripped 44 times in a few minutes;
those runs were discarded and measured again.

The VM's network, not QNX, also pauses on this laptop: about every 35 s, the
host stops passing the VM's packets for about 3 s (ping from the host loses
the same 3 s; the telemetry lines carry their QNX timestamps and arrive
late in one burst, none missing). The control loop's timing is unaffected:
it is measured and recorded on the target. The dashboard freezes for those
3 s; the demo video's dashboard shots were each captured between two
of them.

## AI on the target

| item | value |
|---|---|
| inference time, wall clock, max (telemetry `ai_infer_max_us`) | 488 µs over the codelab runs of Dec 13 (idle, then a 10 s hog); 3 841 µs over the Dec 12 timing runs, including time preempted by the hog. The AI runs every 8 ms |
| tremor removed, synthetic strong-tremor clip, hobby servo | 93% idle (run A), 0 spills against 470 for an ordinary spoon |
