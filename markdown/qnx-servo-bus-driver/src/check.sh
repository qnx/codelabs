#!/bin/sh
# check.sh - the codelab's checker. Runs on the host (macOS or Linux), no QNX needed.
#
#   ./check.sh            everything below
#   ./check.sh unit       protocol unit tests
#   ./check.sh exercise   your sts_checksum() from checksum_exercise.c (step 5)
#   ./check.sh bus        stsctl against the emulator (steps 4 and 7)
#   ./check.sh faults     corrupted, noisy and silent servos (step 7)
#
# Each check prints PASS or FAIL; the exit status is the number of failures.
# SPDX-License-Identifier: Apache-2.0
set -u
cd "$(dirname "$0")"
PY=${PYTHON:-python3}
FAILS=0
EMU_PID=""
LOG=build/check
mkdir -p "$LOG"

pass() { echo "PASS $1"; }
fail() { echo "FAIL $1"; FAILS=$((FAILS + 1)); }

free_port() { "$PY" -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()'; }

start_emu() { # args passed to sts_emu.py
    PORT=$(free_port)
    "$PY" sts_emu.py --port "$PORT" "$@" > "$LOG/emu.log" 2>&1 &
    EMU_PID=$!
    i=0
    while ! grep -q "listening" "$LOG/emu.log" 2>/dev/null; do
        i=$((i + 1))
        if [ $i -gt 100 ]; then fail "emulator did not start (see $LOG/emu.log)"; return 1; fi
        sleep 0.05
    done
    export STS_BUS="tcp:127.0.0.1:$PORT"
}

stop_emu() { [ -n "$EMU_PID" ] && kill "$EMU_PID" 2>/dev/null; wait "$EMU_PID" 2>/dev/null; EMU_PID=""; }
trap stop_emu EXIT INT TERM

expect() { # name, file, grep-pattern
    if grep -Eq "$3" "$2"; then pass "$1"; else fail "$1"; echo "      wanted /$3/ in:"; sed 's/^/      | /' "$2"; fi
}

build() {
    if ! make -s "$@" > "$LOG/build.log" 2>&1; then
        fail "build ($*)"; sed 's/^/      | /' "$LOG/build.log"; return 1
    fi
}

check_unit() {
    build all || return
    if ./build/host/test_sts > "$LOG/unit.txt"; then pass "protocol unit tests (8 cases)"; else fail "protocol unit tests"; cat "$LOG/unit.txt"; fi
}

check_exercise() {
    build -B exercise || return   # -B: always rebuild from your current file
    if ./build/host/test_sts-ex > "$LOG/ex.txt"; then
        pass "your sts_checksum() passes the unit tests"
    else
        fail "your sts_checksum() (unit tests below)"; grep FAIL "$LOG/ex.txt" | sed 's/^/      | /'
        return
    fi
    start_emu || return
    ./build/host/stsctl-ex hexping 1 > "$LOG/ex_ping.txt" 2>&1
    expect "the emulator accepts your packets" "$LOG/ex_ping.txt" "got: +FF FF 01 02 00 FC"
    stop_emu
}

check_bus() {
    build all || return
    start_emu || return
    C=./build/host/stsctl
    $C hexping 1 > "$LOG/ping.txt" 2>&1
    expect "PING id 1 bytes" "$LOG/ping.txt" "sent: FF FF 01 02 01 FB"
    expect "PING id 1 reply" "$LOG/ping.txt" "got: +FF FF 01 02 00 FC"
    $C scan 8 > "$LOG/scan.txt" 2>&1
    expect "scan finds 6 servos" "$LOG/scan.txt" "^6 servo\(s\) answered"
    $C read 1 > "$LOG/read.txt" 2>&1
    expect "servo 1 starts at 2048" "$LOG/read.txt" "^id=1 pos=2048 "
    $C follow 1 2600 > "$LOG/follow.txt" 2>&1
    expect "servo 1 reaches 2600" "$LOG/follow.txt" "^id=1 reached pos=2600 \(goal 2600\) after 1[0-9] reads"
    $C torque 2 0 > /dev/null 2>&1
    $C move 2 3000 > /dev/null 2>&1
    $C read 2 > "$LOG/torque.txt" 2>&1
    expect "servo 2 does not move with torque off" "$LOG/torque.txt" "^id=2 pos=2048 "
    $C -s read 9 > "$LOG/absent.txt" 2>&1
    expect "absent id 9 times out after 3 attempts" "$LOG/absent.txt" "timeouts=3 retries=2"
    stop_emu
}

check_faults() {
    build all || return
    C=./build/host/stsctl
    start_emu --corrupt-every 3 || return
    $C -s follow 1 2600 > "$LOG/corrupt.txt" 2>&1
    expect "corrupt replies: move still completes" "$LOG/corrupt.txt" "reached pos=2600"
    expect "corrupt replies: errors counted and retried" "$LOG/corrupt.txt" "retries=[1-9][0-9]* chk_errors=[1-9]"
    stop_emu
    start_emu --noise-every 2 || return
    $C -s follow 1 1500 > "$LOG/noise.txt" 2>&1
    expect "line noise: move still completes" "$LOG/noise.txt" "reached pos=1500"
    expect "line noise: parser resynced, no retries needed" "$LOG/noise.txt" "retries=0 chk_errors=0 resync_bytes=[1-9]"
    stop_emu
    start_emu --silent 3 || return
    $C -s read 3 > "$LOG/silent.txt" 2>&1
    expect "silent servo: clean error, not a hang" "$LOG/silent.txt" "(timed out|Operation timed out|Connection timed out)"
    $C scan 8 > "$LOG/silent_scan.txt" 2>&1
    expect "silent servo: scan reports the other 5" "$LOG/silent_scan.txt" "^5 servo\(s\) answered"
    stop_emu
}

case "${1:-all}" in
    unit) check_unit ;;
    exercise) check_exercise ;;
    bus) check_bus ;;
    faults) check_faults ;;
    all) check_unit; check_bus; check_faults ;;
    *) echo "usage: $0 [all|unit|exercise|bus|faults]"; exit 2 ;;
esac
echo "----"
if [ "$FAILS" -eq 0 ]; then echo "ALL CHECKS PASSED"; else echo "$FAILS CHECK(S) FAILED"; fi
exit "$FAILS"
