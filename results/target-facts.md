# Facts measured on the QNX 8.0 target

Real runs only (docs/qemu-setup.md, step 5). Every number in the README's
"Real-time behaviour" section comes from here. Raw outputs:
[kill-test.txt](kill-test.txt), [timing-summary.txt](timing-summary.txt),
[timing.md](timing.md), [timing.png](timing.png).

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
| model | `synthetic-v1`, id 0x92a9406a |

## Isolation (`tests/isolation-test.sh`): 3 of 3 passed

The first check covers two attempts: opening the servo, and resizing the
AI's own slot. The second was added after an attack on the target as uid
1001 (`ftruncate` of `/steady_pred` to 0 bytes) crashed steady-ctl. Since
the slot is sealed with `shm_ctl(SHMCTL_SEAL)`, the same attack returns
`Invalid argument` and the loop keeps running.

| check | result |
|---|---|
| steady-ai cannot open /dev/servo0 | `open(/dev/servo0) refused: Permission denied` |
| steady-ai cannot resize its slot (sealed) | `resize of /steady_pred refused: Invalid argument` |
| uid 1001 cannot change settings | `steady-cmd: cannot open /steady_cmd for writing: Permission denied` |
| running steady-ai has uid 1001 | `pidin user`: uid, euid, suid, gid all 1001 (`user1` on the stock image) |

## Fault tests (`tests/kill-test.sh 10`, SIGKILL)

| check | result |
|---|---|
| AI killed: back with a new pid within 1 s | 10 / 10 |
| AI killed: loop deadline misses added | 0 in 9 rounds, 1 in round 10 (see note) |
| loop killed: back with a new pid within 1 s | 10 / 10 |
| loop killed: spoon never held a stale command | 10 / 10: watchdog centred it in 7, new loop commanding within 50 ms in 3 |

Note: a recording of every cycle across the whole 10-round run (20 686
cycles) found 4 cycles that sent the servo command late (2.0 to 2.4 ms after
the sample, deadline 2 ms) and one skipped sample. A separate run of six AI
kills alone added no misses. The late cycles are rare and small; they are
reported, not explained. The VM runs nested inside WSL2, so host
scheduling noise is a candidate.

## Timing (`tests/timing-runs.sh`, then `host/analysis/timing_report.py`)

Wake-up delay = sample stamp → steady-ctl running. Deadline = servo command
sent within 2 ms of the sample. Times in µs. "AI in charge" = share of cycles
where the AI's prediction was used.

| run | cycles | missed | skipped samples | wake p50 | wake p99 | wake p99.9 | wake max | compute max | sample→servo p99 | sample→servo max | AI in charge |
|---|---|---|---|---|---|---|---|---|---|---|---|
| A idle, 60 s | 30 008 | 0 | 0 | 13.7 | 189.8 | 425.6 | 945.6 | 388.1 | 344.2 | 1 627.0 | 100% |
| B CPU hog at 40 on all 4 CPUs | 14 992 | 0 | 0 | 10.2 | 49.0 | 172.4 | 702.5 | 839.7 | 100.3 | 954.0 | 100% |
| C hog + AI hogging its CPU | 14 999 | 0 | 0 | 9.9 | 30.3 | 87.5 | 703.7 | 440.5 | 53.9 | 792.0 | 100% |
| D loop demoted to 30, hog at 40 | 3 027 | 2 | 1 971 | 43.1 | 1 252.3 | 1 383.6 | 1 698.0 | 484.0 | 1 291.0 | 5 324.2 | 100% |

- Under a 90% CPU hog on every CPU (B), the loop at priority 60 missed nothing.
- In D the same hog starves the demoted loop: in 10 s it ran 3 027 cycles
  instead of about 5 000 and skipped 1 971 samples. Priority is what keeps
  the loop on time, not spare CPU.
- Compute time includes anything that stops the vCPU while the loop is
  computing (the hypervisor included), so its max is noisy in a VM; the
  end-to-end sample→servo time is the number that matters.

## AI on the target

| item | value |
|---|---|
| inference time max (telemetry `ai_infer_max_us`) | 371 µs |
| tremor removed, synthetic strong-tremor clip, hobby servo (`steady-cmd status`) | 93–94% in timing runs A–D (0.2–1 min each); spills with Steady 0 in each, versus 80–435 without |
