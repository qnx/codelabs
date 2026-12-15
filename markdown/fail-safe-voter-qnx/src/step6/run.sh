#!/bin/sh
# Start the voter as user 1003 and the two clients as user 1001, with their output in /tmp.  usage: run.sh [slow_ms_for_B]
# The voter registers /dev/voter (PATHSPACE) and pulses clients of another user (CONNECTION): see step 3.
cd "$(dirname "$0")" || exit 1
slay -f voter client >/dev/null 2>&1
sleep 0.3
on -u 1003:1003 -A pathspace,allow,nonroot -A connection,allow,nonroot ./voter >/tmp/voter.log 2>&1 </dev/null &
sleep 1
on -u 1001:1001 ./client A >/tmp/clientA.log 2>&1 </dev/null &
on -u 1001:1001 ./client B $1 >/tmp/clientB.log 2>&1 </dev/null &
sleep 1
cat /dev/voter
