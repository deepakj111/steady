#!/bin/sh
# Isolation checks on the target (root). Each line must say PASS.
# SPDX-License-Identifier: Apache-2.0
D=${STEADY_DIR:-/data/steady}
B=$D/bin
ok=0; bad=0
check() { if [ "$1" = 0 ]; then echo "PASS  $2"; ok=$((ok+1)); else echo "FAIL  $2"; bad=$((bad+1)); fi; }

AI=1101   # STEADY_AI_UID: the AI's own uid, with no login
ls -l /dev/servo0
ls -l /dev/shmem/steady_pred
# 1. the AI, after dropping to its uid and denying its abilities, cannot open
#    the servo, resize the slot it writes (sealed by steady-ctl), raise itself
#    to priority 64 or above (the control chain runs at 70..101), or write the
#    settings
$B/steady-ai -t; check $? "steady-ai cannot open the servo, resize its slot, outrank the loop or change settings"
# 2. from a shell, the same uid still cannot change settings
on -u $AI:$AI $B/steady-cmd mode none >/dev/null 2>&1; r=$?
[ $r -ne 0 ]; check $? "uid $AI cannot change settings (steady-cmd exit $r)"
# 3. the running AI really is uid 1101 (pidin's "user" view lists uid/gid)
ai=$($B/steady-cmd pid ai)
pidin -p "$ai" user
pidin -p "$ai" user | tail -n +2 | grep -q " $AI "; check $? "running steady-ai (pid $ai) has uid $AI"
# 4. the whole control chain runs above 63, the highest priority an
#    unprivileged process may take on this system: nothing the AI (or any
#    other non-root process) does can preempt it
top() { pidin -P "$1" | awk 'NR>1 {x=$4; sub(/[a-z]+$/,"",x); if (x+0>m) m=x+0} END {print m+0}'; }
for p in imu-sim steady-ctl servo-sim steady-guard; do
    pr=$(top $p)
    [ "$pr" -gt 63 ]; check $? "$p runs at priority $pr, above any unprivileged process"
done
pr=$(top steady-ai)
[ "$pr" -le 63 ]; check $? "steady-ai runs at priority $pr, below the control chain"
# 5. even a pulse cannot lift a non-root thread past 63: wake (the codelab's
#    client) asks /dev/imu0 for pulses at 80 as uid 1101; the kernel caps it
on -u $AI:$AI $B/wake 80 >/dev/null 2>&1 & w=$!
sleep 2; pr=$(top wake); kill $w 2>/dev/null; wait $w 2>/dev/null
[ "$pr" -gt 10 ] && [ "$pr" -le 63 ]; check $? "uid $AI asking for pulses at 80 runs at $pr: lifted by the pulse, capped at 63"
# 6. the loop owns its CPU: the AI, the supervisor and telemetry are pinned
#    to other CPUs (runmasks share no bit with the loop's)
mask() { pidin -p "$1" rmasks | awk '/Runmask/ {print $3; exit}'; }
lm=$(mask steady-ctl)
for p in steady-ai steady-guard steady-tap; do
    m=$(mask $p)
    [ -n "$m" ] && [ $((m & lm)) -eq 0 ]; check $? "$p runs on CPUs $m, never the loop's ($lm)"
done
echo "$ok passed, $bad failed"
[ $bad -eq 0 ]
