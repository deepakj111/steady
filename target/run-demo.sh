#!/bin/sh
# Start Steady on the QNX 8.0 target. Run as root.
#   sh /data/steady/run-demo.sh
# Start order follows the data flow: sensor (priority 101), servo (99), then
# the supervisor (70), which starts steady-ctl (root, 100, pinned to the last
# CPU) and steady-ai (its own uid 1101, no login, priority 20). The control
# chain sits above 63, the most an unprivileged process can ask for.
# Telemetry last. Logs: /data/steady/log/.
# SPDX-License-Identifier: Apache-2.0

D=${STEADY_DIR:-/data/steady}
BIN=$D/bin
LOG=$D/log
mkdir -p $LOG $D/faults $D/rec

if [ "$(id -u)" != "0" ]; then
    echo "run-demo: run as root (the servo and the settings are root-only)" >&2
    exit 1
fi
if [ -e /dev/imu0 ] || [ -e /dev/servo0 ]; then
    echo "run-demo: already running; use stop-demo.sh first" >&2
    exit 1
fi
rm -f /dev/shmem/steady_*

$BIN/imu-sim -d $D/clips >$LOG/imu-sim.log 2>&1 &
waitfor /dev/imu0 5 || { cat $LOG/imu-sim.log; exit 1; }
$BIN/servo-sim >$LOG/servo-sim.log 2>&1 &
waitfor /dev/servo0 5 || { cat $LOG/servo-sim.log; exit 1; }
$BIN/steady-guard -b $BIN >$LOG/steady-guard.log 2>&1 &
sleep 1
$BIN/steady-tap >$LOG/steady-tap.log 2>&1 &
sleep 1

echo "Steady is running. Processes (name, pid, priority/policy, state):"
pidin -F "%50N %10a %5p %J" | grep -E "imu-sim|servo-sim|steady-" || pidin | grep -E "imu-sim|servo-sim|steady-"
echo
ls -l /dev/imu0 /dev/servo0
echo
echo "Telemetry: TCP port 7400. Settings: $BIN/steady-cmd. Stop: sh $D/stop-demo.sh"
