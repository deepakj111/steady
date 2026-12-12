# Codelab: a sensor that wakes a hard real-time loop, on QNX 8.0

**You will build:** a fake sensor at `/dev/imu0` that ticks every 2 ms and
wakes a control loop by pulse. Then you will measure the loop's wake-up
delay, break it on purpose with a CPU hog, fix it with priorities, and add a
supervisor that learns about a crash from the kernel itself.

**You need:** QNX SDP 8.0, an x86_64 QEMU target made with `mkqnximage`
(see [../docs/qemu-setup.md](../docs/qemu-setup.md)), and about an hour.
All code is in this repository; each step points to the exact function.

**You will learn:** resource managers, timer pulses, `MsgDeliverEvent` with
QNX 8.0's registered events, fixed-priority channels, priority inheritance,
`name_attach` death notices, and `procmgr_ability`.

---

## Step 1: a clock that is a message (5 min)

On QNX, a timer does not need to be a signal or a thread. It can deliver a
**pulse**, a tiny message that lands in your normal receive loop, at a
priority you choose.

Read `qnx/imu-sim/imu_sim.c` → `main`, the part after `/* the 2 ms clock */`:

```c
int code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_tick, NULL);
int coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
SIGEV_PULSE_INIT(&ev, coid, STEADY_PRIO_IMU, code, 0);
timer_create(CLOCK_MONOTONIC, &ev, &tid);
```

The pulse carries priority 61, so the thread that receives it runs at 61
while it handles the tick. That is the same thread that serves `read()` and
`devctl()`: one dispatch loop, no locks.

**Try it:** `make qnx`, deploy, then on the target run
`/data/steady/bin/imu-sim -d /data/steady/clips &` and `cat /dev/imu0`.
You see 20 lines a second: sample number, timestamp, two gyro rates.

## Step 2: be a device, not a library (10 min)

`resmgr_attach(... "/dev/imu0" ...)` makes the sensor a path in the
namespace. Any program, in any language, uses it with `open()`, `read()` and
`devctl()`, and `ls -l` shows its permissions. Read `io_read`, the readers it
parks until the next line, and `io_unblock`, which lets a parked client be
interrupted.

The same pattern gives `/dev/servo0` in `qnx/servo-sim/servo_sim.c`, with
mode **0600 owned by root**. Permissions on a device path are the first
safety wall: in Step 7, the AI fails the `open()`.

## Step 3: "data ready" without polling (10 min)

A real IMU driver tells clients "new sample" with an event. The client says
which pulse it wants, on which of *its* channels, and at which priority.
The server stores it and fires it with `MsgDeliverEvent()`.

QNX 8.0 adds one rule: **the client registers the event first**, naming the
only server allowed to deliver it:

```c
SIGEV_PULSE_INIT(&sub.ev, self, prio, STEADY_PULSE_SAMPLE, 0);
MsgRegisterEvent(&sub.ev, imu_fd);          /* only /dev/imu0 may send this */
devctl(imu_fd, DCMD_STEADY_IMU_SUBSCRIBE, &sub, sizeof sub, NULL);
```

Client side: `qnx/steady-ctl/steady_ctl.c` → `main`. Server side:
`imu_sim.c` → `io_devctl` stores it and `on_tick` delivers it. An
unregistered event is refused (`EACCES`), so a compromised server cannot
send your loop events you never asked for.

## Step 4: a loop that keeps its own priority (10 min)

```c
int chid = ChannelCreate(_NTO_CHF_FIXED_PRIORITY | _NTO_CHF_PRIVATE);
for (;;) {
    MsgReceive(chid, &pulse, sizeof pulse, NULL);   /* the only wait */
    ... read the sample from shared memory, compute ...
    devctl(servo_fd, DCMD_STEADY_SERVO_CMD, &cmd, sizeof cmd, NULL);
}
```

`_NTO_CHF_FIXED_PRIORITY` means a pulse does not change the loop's priority:
it stays at 60 whoever wakes it. The `devctl` to servo-sim (priority 59) is
served **at 60**. That is priority inheritance, so nothing at 59.5 can delay
the command.

The loop's body is in the portable `core/ctl.c` → `steady_ctl_step`. It
does not allocate, print or wait, and you can unit-test it on Linux
(`make test`).

## Step 5: measure, don't guess (5 min)

Each cycle, `steady-ctl` writes the wake-up delay (sample timestamp → loop
running), its compute time (`ClockCycles()`), and sample → servo-command time
into a lock-free ring. Start everything with `sh /data/steady/run-demo.sh`,
then:

```bash
/data/steady/bin/steady-tap -s
```

Write down p50, p99 and max. That is your baseline.

## Step 6: break it, then fix it with priorities (10 min)

```bash
/data/steady/bin/steady-hog -p 40 -t 15 &      # every CPU 90% busy at priority 40
/data/steady/bin/steady-tap -s                 # loop at 60: deadlines still met
/data/steady/bin/steady-cmd prio 30            # demote the loop below the hog
/data/steady/bin/steady-hog -p 40 -t 10 ; /data/steady/bin/steady-tap -s   # misses appear
/data/steady/bin/steady-cmd prio 60
```

Same code, same load: only the priority changed. With the dashboard open
(`python3 host/bridge/bridge.py --target <ip>`), you can watch the spoon
start spilling.

## Step 7: an AI you do not have to trust (10 min)

`qnx/steady-ai/steady_ai.c` → `drop_privileges`:

```c
procmgr_ability(0, PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT |
                   PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_EOL);
```

This denies every ability, in both domains, and locks the denial. The
process opens what it needs *before* this line and never gets anything
afterwards. Run `/data/steady/bin/steady-ai -t`: it drops to uid 1001 and
tries to open the servo, and the open fails.

Dropping privileges is not the whole story. The AI still *writes* one
thing: its prediction slot in shared memory. If the AI owned that object, it
could `ftruncate` it to zero bytes, and the loop's next read of the mapping
would fault and kill the loop. (We shipped exactly this bug, and found it by
attacking our own system on the target.) QNX has a direct fix, in
`qnx/lib/steady_qnx.c` → `steady_shm_create_sealed`:

```c
shm_ctl(fd, SHMCTL_ANON | SHMCTL_SEAL, 0, size);   /* only the creator may change the layout */
fchown(fd, 0, STEADY_AI_GID);                      /* root owns it, the AI's group may write */
fchmod(fd, 0664);
```

`steady-ai -t` now also tries to grow its slot, and gets `Invalid argument`.

Then the supervisor (`qnx/steady-guard/steady_guard.c`). It
`name_attach`es "steady-guard". Each process it watches `name_open`s it, says
hello and keeps the connection. When the process dies, even by `kill -9`,
the kernel sends the guard `_PULSE_CODE_DISCONNECT`. No heartbeat, no
timeout. The guard also publishes the pids it launched in `/steady_guard`
(root-owned, read-only to everyone else), and `steady-cmd pid ai` reads them
there. It must not ask the AI's own slot: the AI writes that and could name
any process, and the answer is fed to `kill -9` as root.

```bash
kill -9 $(/data/steady/bin/steady-cmd pid ai)   # loop falls back to WFLC this cycle
kill -9 $(/data/steady/bin/steady-cmd pid ctl)  # new loop within 50 ms, or the watchdog centres the spoon
sh /data/steady/tests/kill-test.sh 10
```

## Pitfalls we hit on the real target

Things that worked on paper and broke on QNX 8.0, so you don't have to find
them yourself:

- **Stale pulses at start-up.** `steady-ctl` subscribed to the sensor
  first, then spent 2.5 s on set-up (memory locking, model load) while
  sample pulses queued on its channel. It then handled 150 queued pulses in a
  row, each with no new sample, and logged them all as missed deadlines.
  Fix: subscribe *last*, and skip any pulse whose sample was already handled
  (`qnx/steady-ctl/steady_ctl.c` → `main`).
- **A deploy that locked out the AI.** `mktemp -d` makes a 0700 folder, and
  `tar` copied that mode onto `/data/steady`. Root could run everything, but
  uid 1001 could not even enter the folder, so the AI exited at once in a
  crash loop. Fix in `target/deploy.sh`: `chmod 755` the staging folder and
  `chown -R 0:0` on the target. `steady-guard` now prints *why* a child
  failed to start.
- **A test that was too strict.** The kill test expected the watchdog to
  trip every time the loop was killed. On QNX the supervisor often restarts
  the loop in under 50 ms, before the watchdog is needed. Both outcomes are
  safe; the test now accepts either.

## What next

- Open the System Profiler on a `tracelogger` capture. Steady's user events
  (cycle start/end, source switch, AI inference) appear next to the kernel's.
- Replace `imu-sim`'s timer with `InterruptAttachEvent()` on a real IMU's
  data-ready line. Nothing else in the system changes.
