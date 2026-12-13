# Codelab: a sensor that wakes a hard real-time loop, on QNX 8.0

**You will run and take apart:** a fake sensor at `/dev/imu0` that ticks
every 2 ms and wakes a control loop by pulse. You will measure the loop's
wake-up delay, break it on purpose with a CPU hog, fix it with priorities,
watch a supervisor learn about a crash from the kernel itself, and then
change a small client of your own and see what QNX allows and refuses.

**You need:** QNX SDP 8.0, an x86_64 QEMU target made with `mkqnximage`
(see [../docs/qemu-setup.md](../docs/qemu-setup.md)), and about 75 minutes.
All code is in this repository; each step points to the exact function.
Below, `$IP` is your target's address (`cd ~/steady-vm && mkqnximage
--getip`), and commands marked "on the target" run in an `ssh root@$IP`
session.

**You will learn:** resource managers, timer pulses, `MsgDeliverEvent` with
registered events, fixed-priority channels, priority inheritance, the 63/64
priority boundary, CPU runmasks, `name_attach` death notices, and
`procmgr_ability`. In Step 8 you run and change a 100-line client of your
own that subscribes to the sensor and measures its own wake-up delay.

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
timer_settime(tid, TIMER_ABSTIME, &its, NULL);   /* armed at a known instant */
```

The pulse carries priority 101, so the thread that receives it runs at 101
while it handles the tick. That is the same thread that serves `read()` and
`devctl()`: one dispatch loop, no locks.

Each sample is stamped with the instant it was **due**, not the instant
imu-sim got to run, so a late sensor counts against every deadline
downstream. `on_tick` works out which sample is due from the clock itself
rather than by counting pulses (see Pitfalls for why).

**Try it:** `make qnx`, deploy, start everything with
`sh /data/steady/run-demo.sh`, then on the target run `cat /dev/imu0`.
You should see 20 lines a second, sample number, due time in ns, and two
gyro rates in °/s:

```
270300 1385190261684  +145.42   -35.62 deg/s
270325 1385240261684   +55.94  -133.48 deg/s
270350 1385290261684  -172.81   -40.32 deg/s
```

(Every 25th sample, so 50 ms apart: the due times step by exactly
50 000 000 ns.)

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

With registered events there is one more rule: **the client registers the
event first**, naming the only server allowed to deliver it:

```c
SIGEV_PULSE_INIT(&sub.ev, self, prio, STEADY_PULSE_SAMPLE, 0);
MsgRegisterEvent(&sub.ev, imu_fd);          /* only /dev/imu0 may send this */
devctl(imu_fd, DCMD_STEADY_IMU_SUBSCRIBE, &sub, sizeof sub, NULL);
```

Client side: `qnx/steady-ctl/steady_ctl.c` → `main`. Server side:
`imu_sim.c` → `io_devctl` stores it and `on_tick` delivers it. Only the
server you registered the event with can deliver it, and only that event:
another process holding your channel's details cannot make your loop run
at a priority you never chose. (You will remove the registration in Step 8
and watch the kernel refuse the delivery.) imu-sim also caps
non-root subscribers at two between them (it asks the kernel who is calling
with `ConnectClientInfoExt`), so the AI cannot use up the slots the loop
needs.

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
it stays at 100 whoever wakes it. The `devctl` to servo-sim (priority 99) is
served **at 100**. That is priority inheritance: while servo-sim works on
the loop's command, a thread at 99 or below cannot get in its way.

Why 100 and not 60? On QNX any process may ask for priorities 1–63; 64 and
above need the `PROCMGR_AID_PRIORITY` ability, which the AI has given up.
So the sensor (101), the loop (100), the servo (99) and the supervisor (70)
all sit where nothing unprivileged can reach. The loop also pins itself to
the last CPU (`ThreadCtl(_NTO_TCTL_RUNMASK, ...)`), and the AI, supervisor
and telemetry are each pinned to one of the others (`qnx/lib/steady_qnx.c`
→ `steady_keep_off_cpu`; see Pitfalls for why not "every CPU but one").

**Check it** (on the target): `pidin -P steady-ctl` should show `100f` and,
between samples, `RECEIVE`; `pidin -p steady-ctl rmasks` shows runmask
`0x00000008` on a 4-CPU VM, and `pidin -p steady-ai rmasks` shows
`0x00000001`.

The loop's body is in the portable `core/ctl.c` → `steady_ctl_step`. It
does not allocate, print or wait, and you can unit-test it on Linux
(`make test`).

## Step 5: measure, don't guess (5 min)

Each cycle, `steady-ctl` writes the wake-up delay (sample due → loop
running), its compute time (`ClockCycles()`), and sample due → servo-command
time into a lock-free ring. With everything running:

```bash
/data/steady/bin/steady-tap -s
```

Write down p50, p99 and max. That is your baseline. On our QEMU VM (nested
inside WSL2, with the host quiet) it looked like this:

```
last 4000 cycles (8.0 s): deadline met 4000, missed 0, samples skipped 0
  wake-up delay  p50    220 us  p99    360 us  max   1324 us
  sample->servo  p50    240 us  p99    440 us  max   1529 us
  compute max 296 us (budget 300 us); all-time cycles 31277, misses 3
  sensor (imu-sim) lateness, last 2 s: max 677 us, 0 samples over 1 ms
  servo side (servo-sim's own count): late commands 1, watchdog trips 0
```

If your numbers are much worse, look at the host first: a VM shares its
CPUs, and a busy laptop (a game, a video call, a browser with many tabs)
shows up here as late cycles.

## Step 6: break it, then fix it with priorities (10 min)

On the target:

```bash
B=/data/steady/bin
$B/steady-cmd reset
$B/steady-hog -p 40 -t 10 -c loop     # 10 s: the loop's own CPU 100% busy, the others 90%, at priority 40
$B/steady-tap -s                      # the last 8 s, all under the hog
$B/steady-cmd prio 30                 # demote the loop below the hog
$B/steady-cmd reset
$B/steady-hog -p 40 -t 10 -c loop; $B/steady-cmd status
$B/steady-cmd prio 100
```

With the loop at 100, the hog hardly touches it (a busy vCPU never halts, so
the wake-up can even be a little faster). Ours, under the hog:

```
last 4000 cycles (8.0 s): deadline met 4000, missed 0, samples skipped 0
  wake-up delay  p50    180 us  p99    340 us  max   1354 us
  sample->servo  p50    200 us  p99    360 us  max   1373 us
  compute max 275 us (budget 300 us); all-time cycles 36286, misses 3
```

On a busier host you may see a few misses even at 100; they come with
whole-VM stalls, when the loop's compute time jumps to the better part of a
millisecond, which nothing inside the guest can do to a priority-100 thread.

With the loop demoted, the hog owns its CPU and the loop simply stops
running. You should see `steady-cmd status` report thousands of missed
samples, `watchdog trips` up by one (servo-sim centred the spoon after 50 ms of
silence) and the Steady spill count climbing like an ordinary spoon's. Same
code, same load: only the priority changed. With the dashboard open
(`python3 host/bridge/bridge.py --target $IP`), you can watch it happen.

## Step 7: an AI you do not have to trust (10 min)

`qnx/steady-ai/steady_ai.c` → `drop_privileges`:

```c
procmgr_ability(0, PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT |
                   PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_EOL);
```

This denies every ability, in both domains, and locks the denial. The
process opens what it needs *before* this line and never gets anything
afterwards. Run `/data/steady/bin/steady-ai -t`: it drops to its own uid
(1101, which has no login) and tries four things. You should see:

```
steady-ai (uid 1101): open(/dev/servo0) refused: Permission denied
steady-ai (uid 1101): resize of /steady_pred refused: Invalid argument
steady-ai (uid 1101): raise to priority 64 refused: Operation not permitted (loop runs at 100)
steady-ai (uid 1101): write access to /steady_cmd refused: Permission denied
```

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

That is why the second refusal above is `Invalid argument`: the AI may
write into its slot, but not change its size.

Then the supervisor (`qnx/steady-guard/steady_guard.c`). It
`name_attach`es "steady-guard". Each process it watches `name_open`s it, says
hello and keeps the connection. When the process dies, even by `kill -9`,
the kernel sends the guard `_PULSE_CODE_DISCONNECT`. No heartbeat, no
timeout. The guard also publishes the pids it launched in `/steady_guard`
(root-owned, read-only to everyone else), and `steady-cmd pid ai` reads them
there. It must not ask the AI's own slot: the AI writes that and could name
any process, and the answer is fed to `kill -9` as root.

When the AI dies, the guard first clears its pid in `/steady_guard`; the
loop uses the AI's slot only while the slot's pid matches that one, so from
its next cycle it ignores the slot and the WFLC takes over.

On the target:

```bash
p=$(/data/steady/bin/steady-cmd pid ai) && kill -9 $p    # loop falls back to WFLC
p=$(/data/steady/bin/steady-cmd pid ctl) && kill -9 $p   # new loop within about 10 ms, or the watchdog centres the spoon
/data/steady/bin/steady-cmd ai invert                    # an AI that is plausible and the wrong way
/data/steady/bin/steady-cmd status                       # reason 13: "AI disagrees with WFLC"
/data/steady/bin/steady-cmd ai normal
sh /data/steady/tests/kill-test.sh 10
```

The `invert` fault is the hard case: the AI's numbers are fresh, in range
and smooth, just the opposite of what it really predicts. No check on the
AI's output alone can catch that. The loop compares it with the WFLC in the
same cycle (`core/ctl.c`, step 3c) and drops it within about 14 ms.

(Never write `kill -9 $(...)` with a command that can print 0: `kill -9 0`
kills your own shell's whole process group. `steady-cmd pid` prints nothing
and fails if the guard reports no such process.)

## Step 8: your own real-time client (15 min)

Now a client of your own. [`wake.c`](wake.c) is about 100 lines: it opens
`/dev/imu0`, maps the sample ring read-only, registers a pulse, subscribes,
and then does nothing but `MsgReceive` and measure how long after each
sample's due time it got to run. `make qnx` builds it with everything else
and `target/deploy.sh` copies it to the target. To build it by hand after a
change:

```bash
source ~/qnx800/qnxsdp-env.sh
qcc -Vgcc_ntox86_64 -std=gnu11 -O2 -Wall -D_QNX_SOURCE -I. codelab/wake.c -o build/wake
scp build/wake root@$IP:/data/steady/bin/
ssh -t root@$IP /data/steady/bin/wake 50     # -t: a terminal, so each line shows at once
```

You should see a line a second, like ours:

```
wake: priority 50, woken by /dev/imu0 every 2 ms
wake-up delay: mean  287 us, max  1425 us, over 1 ms:   2 of 500
wake-up delay: mean  243 us, max   645 us, over 1 ms:   0 of 500
```

Then experiment:

- Start `steady-hog -p 60 -t 4` beside it: a hog *above* your priority,
  90% busy on every CPU. Ours went from this to that, and back when the hog
  ended (Steady's own loop, at 100, did not notice):

  ```
  wake-up delay: mean  242 us, max   511 us, over 1 ms:   0 of 500
  wake-up delay: mean 1247 us, max  2010 us, over 1 ms: 294 of 500
  ```

  Run `wake 62` instead, and the same hog at 60 cannot touch you:
  `mean 153 us, max 476 us, over 1 ms: 0 of 500`.
- Try it as a normal user: `on -u 1101:1101 /data/steady/bin/wake 80`. You
  get `priority 80: Operation not permitted`, and even the pulse cannot
  lift you: in a second ssh session, `pidin -P wake` shows the thread at 63.
  That ceiling is why Steady's control chain lives at 70–101.
- **Change one line:** delete the `MsgRegisterEvent` call in `wake.c`,
  rebuild and run it. It subscribes as before, then never wakes. The kernel
  refused to deliver an event that was never registered, and imu-sim says
  so in `/data/steady/log/imu-sim.log`:
  `imu-sim: MsgDeliverEvent: Permission denied (subscriber dropped)`.
- **Change another:** set `sub.decimation` to 25 and the priority to 10,
  and run it beside `cat /dev/imu0`: both now read the same ring at the same
  rate, one as a device file, one by pulse.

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
  the AI's uid could not even enter the folder, so the AI exited at once in
  a crash loop. Fix in `target/deploy.sh`: `chmod 755` the staging folder and
  `chown -R 0:0` on the target. `steady-guard` now prints *why* a child
  failed to start.
- **A test that was too strict.** The kill test expected the watchdog to
  trip every time the loop was killed. On QNX the supervisor often restarts
  the loop in under 50 ms, before the watchdog is needed. Both outcomes are
  safe; the test now accepts either.
- **Priority 60 was not out of reach.** The first version ran the loop at
  60 and the AI at 20, which looked safe, but any process may raise itself
  to 63. A misbehaving AI could have climbed above its own loop. Everything
  in the control chain now runs at 70–101, and `steady-ai -t` checks that 64 is
  refused.
- **A timestamp that hid the sensor's own lateness.** Samples were first
  stamped when imu-sim got to run, so a late imu-sim never counted against
  a deadline. Stamping the due instant by *counting* timer pulses was worse:
  the count drifted ahead of the clock and every sample looked 17 ms late.
  The fix is to take the sample number from the clock itself, and to follow
  the timer's earliest firing (timers fire on the 1 ms OS tick, and a VM's
  tick can step by a whole tick).
- **"Every CPU but the loop's" was refused.** QNX 8.0 accepts a runmask
  only if it names one CPU, every CPU, or a scheduling cluster defined at
  boot. Our first version asked for CPUs 0–2 and got `EINVAL`, which two of
  the three callers ignored, so for a day the helpers ran everywhere while
  the docs said otherwise. Fix: pin each helper to one CPU of its own, and
  check the runmasks in `target/tests/isolation-test.sh`.
- **A late tick read as an early one.** imu-sim tolerated a firing up to
  half a millisecond early (the tick's phase can move). A firing 1.5 ms
  *late* then looked like an early firing for the next sample: the right
  sample was skipped, and the grid's phase crept earlier each time. Fix:
  each firing makes the next sample owed, however late, and the phase stays
  within one tick of the armed grid (`imu_sim.c` → `on_tick`).
- **A referee that was right, but too slow.** Scoring each forecast against
  what really happened is the honest test, but the truth arrives about
  0.1 s late, plus averaging. An AI that turned against the tremor kept the
  servo for 0.37 s and nearly doubled the shake. Fix: a same-cycle
  cross-check against the WFLC (`core/ctl.c`, step 3c; test
  `test_turncoat`).
- **A slot written by two processes.** The guard used to mark the AI's slot
  "revoked" when the AI died, while a restarted AI could already be writing
  it: two writers break a seqlock. Now only the AI writes the slot, and the
  guard withdraws the AI by clearing the pid it publishes.

## What next

- Open the System Profiler on a `tracelogger` capture. Steady's user events
  (cycle start/end, source switch, AI inference) appear next to the kernel's.
- Replace `imu-sim`'s timer with `InterruptAttachEvent()` on a real IMU's
  data-ready line. Nothing else in the system changes.
