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
| date | 2026-12-12 |
| QNX version (`uname -a` on the target) | `QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64` |
| SDP | QNX SDP 8.0 (`com.qnx.qnx800/8.0.0.00141`, Software Center auto-patch on), non-commercial licence |
| compiler (`qcc -V`) | gcc 12.2.0, `gcc_ntox86_64`; also builds clean for `gcc_ntoaarch64le` |
| target | x86_64 QEMU image from `mkqnximage --type=qemu --cpu=4 --ram=1G` |
| host CPU, OS | AMD Ryzen 5 5600H (6 cores / 12 threads), Ubuntu 24.04 on WSL2 (Windows), QEMU 8.2.2 |
| KVM on? vCPUs, RAM | yes (`--enable-kvm --cpu host`, nested under WSL2's Hyper-V), 4 vCPUs, 1 GB |
| tick (`imu-sim` start-up line) | 1 000 000 ns; sample period 2 000 000 ns (500 Hz) |
| priorities (`pidin`) | imu-sim 101f, steady-ctl 100f (pinned to CPU 3), servo-sim 99f (100 while serving the loop), steady-guard 70f, steady-ai 20r, steady-tap 10r |
| model | `synthetic-v1`, id 0x92a9406a |

## Isolation (`tests/isolation-test.sh`): 8 of 8 passed

| check | result |
|---|---|
| the AI (`steady-ai -t`, uid 1101, every ability denied) opens `/dev/servo0` | `refused: Permission denied` |
| ...resizes its own slot `/steady_pred` (sealed by steady-ctl) | `refused: Invalid argument` |
| ...raises itself to priority 64 | `refused: Operation not permitted` |
| ...opens the settings `/steady_cmd` for writing | `refused: Permission denied` |
| uid 1101 runs `steady-cmd mode none` from a shell | exit 1 |
| the running AI's credentials (`pidin user`) | uid, gid, euid, egid, suid, sgid all 1101; group list 1101 only |
| imu-sim, steady-ctl, servo-sim, steady-guard above 63 | 101, 100, 100 (inherited from the loop), 70 |
| steady-ai below the safety chain | 20 |

Also checked by hand: a non-root process that subscribes to `/dev/imu0`
with a pulse of priority 80 (`on -u 1101:1101 wake 80`, the codelab's
program) is refused priority 80, and the kernel caps the pulse too: the
receiving thread runs at 63, not 80.

## Fault tests (`tests/kill-test.sh 10`, SIGKILL)

| check | result |
|---|---|
| AI killed: back with a new pid within 1 s, loop kept cycling | 10 / 10 (530–540 cycles in the second after each kill) |
| AI killed: deadline misses in the second after each kill | 8 in 5 351 cycles; calm baseline measured first: 0 in 10 026 |
| loop killed: back with a new pid within 1 s | 10 / 10 |
| loop killed: spoon never held a stale command | 10 / 10: watchdog centred it in 7, new loop commanding within 50 ms in 3 |

Killing and restarting a process costs the loop about one late cycle on
this VM, even with the AI, the supervisor and telemetry kept off the loop's
CPU (keeping them off made no measurable difference). Fault capture to disk
is not the cause: the same test with steady-tap stopped gave the same
count. Earlier 20-round runs the same day gave 30 misses in 10 695 cycles
(calm: 3 in 20 028), and, while the host was busy, 572 in 10 900 (calm: 36
in 20 005). The calm baseline itself swings with host load; every run
passed 40 / 40.

## Timing (`tests/timing-runs.sh`, then `host/analysis/timing_report.py`)

Wake-up delay = the instant the sample was **due** on imu-sim's 2 ms grid →
steady-ctl running, so imu-sim's own lateness is included. Deadline = servo
command sent within 2 ms of that instant. Times in µs. "Tremor removed" is
over the whole run (`steady-cmd status`, since the reset at its start).

Final run, 14:03 (recordings in `target-rec/`):

| run | cycles | missed | skipped samples | wake p50 | wake p99 | wake p99.9 | wake max | compute max | sample→servo p99 | sample→servo max | AI in charge | tremor removed | spills, ordinary → Steady |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| A idle, 60 s | 30 019 | 2 | 2 | 205 | 417 | 844 | 2 693 | 352 | 459 | 2 944 | 100% | 93% | 462 → 0 |
| B hog at 40: loop's CPU 100%, others 90%, 30 s | 14 921 | 13 | 94 | 180 | 1 251 | 1 806 | 3 410 | 565 | 1 279 | 3 458 | 89% | 79% | 230 → 3 |
| C hog + the AI wasting 75% of a CPU, 30 s | 14 919 | 8 | 73 | 167 | 516 | 1 384 | 6 772 | 5 490 | 541 | 7 030 | 99% | 88% | 240 → 2 |
| D loop lowered to 30 below the hog, 10 s | 22 | 0 | 4 999 | — | — | — | — | — | — | — | — | 0% | 71 → 73 |

Repeat run four minutes earlier (13:59, same control code; summary only):

| run | cycles | missed | skipped samples | wake p50 | wake p99 | sample→servo max |
|---|---|---|---|---|---|---|
| A | 30 012 | 1 | 9 | 122 | 1 098 | 5 036 |
| B | 15 012 | 0 | 11 | 67 | 392 | 1 876 |
| C | 15 004 | 1 | 1 | 109 | 291 | 3 217 |
| D | 13 | 0 | 5 000 | — | — | — |

- With the loop at 100, the hog on its own CPU changes nothing for it: in
  QNX the loop preempts the hog at once. The misses that remain (2–13 per
  run) come with whole-VM stalls: in those cycles the loop's own compute
  time, normally under 100 µs (p99.9), stretches to milliseconds, which
  only the hypervisor can do to a thread at the top priority on its own
  CPU.
- In B the AI (priority 20, kept off the loop's CPU) is starved by the hog
  on the other CPUs; the referee then prefers the WFLC (11% of cycles), so
  less tremor is removed, but nothing is late because of it.
- In D the same hog takes the loop's CPU completely: 4 999 of 5 000 samples
  skipped in 10 s. servo-sim's 50 ms watchdog centred the spoon (1 trip),
  and Steady spilled as often as an ordinary spoon. Priority, not spare
  CPU, is what keeps the loop running.
- Under load the VM's vCPUs never idle, so wake-ups are often faster than
  on an idle system (no halt and wake of the vCPU).

How the timestamps work: timers fire on the 1 ms OS tick, and in this VM the
tick's phase can step by a whole tick now and then. imu-sim therefore takes
each sample's number from the clock and follows the timer's earliest firing
over the last 0.5–1 s; a sample whose time passed while it could not run is
skipped and counted as a miss by the loop. (A first version counted timer
pulses instead; the count drifted ahead of the clock and every sample looked
17 ms late. It is in the codelab's pitfalls.)

## Host pauses

During a 10-minute soak the whole VM was frozen for about 18 minutes (its
clock fell 18 minutes behind the host's: the laptop or WSL paused). On
resume the loop counted about 8 000 skipped samples and the watchdog
tripped once. That soak is not used anywhere; the soak's recording also
filled the 63 MB `/data` partition, which is why steady-tap now keeps only
the newest 32 fault captures and stops a recording, with an event, when a
write fails.

## AI on the target

| item | value |
|---|---|
| inference time, wall clock, max over all the runs above (telemetry `ai_infer_max_us`) | 3 841 µs, including time preempted by the hog in runs B and C; the AI runs every 8 ms |
| tremor removed, synthetic strong-tremor clip, hobby servo | 93% idle (run A), 0 spills against 462 for an ordinary spoon |
