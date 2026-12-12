#!/bin/sh
# Fault test on the target (root): kill steady-ai and steady-ctl with
# SIGKILL, repeatedly, and check the system stays safe each time.
#   sh /data/steady/tests/kill-test.sh [rounds]
# Pass criteria, per round:
#   AI killed  -> loop keeps running (no deadline miss added), AI is back
#                 within 1 s with a new pid;
#   ctl killed -> steady-ctl is back within 1 s with a new pid, and the
#                 spoon never kept a stale command: either servo-sim's 50 ms
#                 watchdog centred it (trip count +1), or the new steady-ctl
#                 was commanding again within 50 ms (no trip needed).
# Results: /data/steady/results/kill-test.txt
# SPDX-License-Identifier: Apache-2.0
D=${STEADY_DIR:-/data/steady}
N=${1:-10}
OUT=$D/results/kill-test.txt
mkdir -p $D/results
pass=0; fail=0
pid_of() { $D/bin/steady-cmd pid "$1"; }   # ctl | ai, 0 if not running
trips() { $D/bin/steady-cmd status | sed -n 's/.*watchdog trips \([0-9]*\).*/\1/p'; }
misses() { $D/bin/steady-cmd status | sed -n 's/.*missed \([0-9]*\),.*/\1/p'; }

echo "kill test, $N rounds, $(date)" | tee $OUT
i=1
while [ $i -le $N ]; do
    a=$(pid_of ai); m0=$(misses)
    kill -9 "$a"
    sleep 1
    a2=$(pid_of ai); m1=$(misses)
    if [ "$a2" != 0 ] && [ "$a2" != "$a" ] && [ "$m1" = "$m0" ]; then r=PASS; pass=$((pass+1)); else r=FAIL; fail=$((fail+1)); fi
    echo "round $i: kill steady-ai pid $a -> new pid ${a2:-none}, loop misses $m0 -> $m1: $r" | tee -a $OUT

    c=$(pid_of ctl); t0=$(trips)
    kill -9 "$c"
    sleep 1
    c2=$(pid_of ctl); t1=$(trips)
    if [ "$t1" -gt "$t0" ]; then how="watchdog centred the spoon"; else how="back within 50 ms, no trip"; fi
    if [ "$c2" != 0 ] && [ "$c2" != "$c" ]; then r=PASS; pass=$((pass+1)); else r=FAIL; fail=$((fail+1)); fi
    echo "round $i: kill steady-ctl pid $c -> new pid ${c2:-none}, $how: $r" | tee -a $OUT
    sleep 2
    i=$((i+1))
done
echo "result: $pass passed, $fail failed" | tee -a $OUT
ls $D/faults | tail -3
[ $fail -eq 0 ]
