#!/bin/sh
# Inject one fault.  usage: inject.sh kill|stop|cont|restart|ack [A|B]
cd "$(dirname "$0")" || exit 1
pid_of() { sed -n 's/.*pid \([0-9]*\),.*/\1/p' "/tmp/client$1.log"; }
case "$1" in
kill)    kill -9 "$(pid_of "$2")" ;;                         # the process dies: its open() is closed by the kernel
stop)    kill -STOP "$(pid_of "$2")" ;;                      # the process freezes but stays open: only the deadline can tell
cont)    kill -CONT "$(pid_of "$2")" ;;
restart) on -u 1001:1001 ./client "$2" >"/tmp/client$2.log" 2>&1 </dev/null & sleep 1 ;;
ack)     echo ack >/dev/voter || echo "voter refused the ACK" ;;
*)       echo "usage: inject.sh kill|stop|cont|restart|ack [A|B]"; exit 2 ;;
esac
cat /dev/voter
