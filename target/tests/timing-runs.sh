#!/bin/sh
# Timing runs on the target (root). Each run records every control cycle
# to /data/steady/rec/<run>.csv and prints steady-tap's summary.
#   A  idle system                                       60 s
#   B  CPU hog at priority 40: 100% of the loop's CPU,
#      90% of every other CPU                (loop at 100: no effect expected)
#   C  hog + the AI itself hogging           (fallback to WFLC is fine)
#   D  loop lowered to 30, same hog          (the loop gets no CPU: the
#                                             watchdog centres the spoon and the
#                                             soup spills; restored after)
# Copy the CSVs back and run host/analysis/timing_report.py.
# SPDX-License-Identifier: Apache-2.0
D=${STEADY_DIR:-/data/steady}
B=$D/bin
OUT=$D/results/timing-summary.txt
mkdir -p $D/results
SECS=${SECS:-60}
HOG=${HOG_SECS:-30}

run() {
    name=$1; shift
    $B/steady-cmd reset >/dev/null
    $B/steady-cmd record start "$name" >/dev/null
    "$@"
    $B/steady-cmd record stop >/dev/null
    echo "== run $name" | tee -a $OUT
    $B/steady-tap -s | tee -a $OUT
    $B/steady-cmd status | tee -a $OUT
}

# whatever happens (Ctrl-C included), leave the loop at its priority and the AI normal
trap '$B/steady-cmd prio 100 >/dev/null; $B/steady-cmd ai normal >/dev/null; $B/steady-cmd record stop >/dev/null' EXIT INT TERM

echo "timing runs, $(date), $(uname -a)" | tee $OUT
run A sleep $SECS
run B $B/steady-hog -p 40 -t $HOG -c loop
$B/steady-cmd ai hog >/dev/null
run C $B/steady-hog -p 40 -t $HOG -c loop
$B/steady-cmd ai normal >/dev/null
$B/steady-cmd prio 30 >/dev/null
run D $B/steady-hog -p 40 -t 10 -c loop
$B/steady-cmd prio 100 >/dev/null
echo "done: $OUT and $D/rec/{A,B,C,D}.csv"
