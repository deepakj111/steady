#!/bin/sh
# Stop Steady. The supervisor goes first so it does not restart anything.
# SPDX-License-Identifier: Apache-2.0
for p in steady-guard steady-tap steady-hog steady-ctl steady-ai servo-sim imu-sim; do
    slay -f -Q "$p" 2>/dev/null
done
sleep 1
rm -f /dev/shmem/steady_*
echo "Steady stopped."
