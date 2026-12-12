#!/bin/sh
# Isolation checks on the target (root). Each line must say PASS.
# SPDX-License-Identifier: Apache-2.0
D=${STEADY_DIR:-/data/steady}
B=$D/bin
ok=0; bad=0
check() { if [ "$1" = 0 ]; then echo "PASS  $2"; ok=$((ok+1)); else echo "FAIL  $2"; bad=$((bad+1)); fi; }

ls -l /dev/servo0
ls -l /dev/shmem/steady_pred
# 1. the AI, after dropping to uid 1001 and denying its abilities, cannot open
#    the servo, and cannot resize the slot it writes (sealed by steady-ctl)
$B/steady-ai -t; check $? "steady-ai cannot open /dev/servo0 or resize its slot"
# 2. a non-root user cannot change settings
on -u 1001:1001 $B/steady-cmd mode none >/dev/null 2>&1; r=$?
[ $r -ne 0 ]; check $? "uid 1001 cannot change settings (steady-cmd exit $r)"
# 3. the running AI really is uid 1001 (pidin's "user" view lists uid/gid)
ai=$($B/steady-cmd pid ai)
pidin -p "$ai" user
pidin -p "$ai" user | tail -n +2 | grep -q " 1001 "; check $? "running steady-ai (pid $ai) has uid 1001"
# 4. and it runs below the loop
pidin -p "$ai"
echo "$ok passed, $bad failed"
[ $bad -eq 0 ]
