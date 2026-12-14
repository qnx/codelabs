#!/bin/sh
# SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
# SPDX-License-Identifier: Apache-2.0
#
# check-codelab-1.sh: checks your /dev/hello resource manager from the first
# codelab, on the Pi.
# It prints PASS or FAIL for each check and leaves nothing running.
#
# Usage, as qnxuser, in the folder with your resource manager:
#     sh check-codelab-1.sh            (checks ./hello)
#     sh check-codelab-1.sh ./hello2   (checks another file)
# It uses sudo to start and stop the resource manager as root.

PROG=${1:-./hello}
DEV=/dev/hello
SUDO=${SUDO:-sudo}
TMP=/tmp/check-codelab-1.$$
pass=0
fail=0
pid=

ok() {
	echo "PASS  $1"
	pass=$((pass + 1))
}

bad() {
	echo "FAIL  $1"
	[ -n "$2" ] && echo "      hint: $2"
	fail=$((fail + 1))
}

finish() {
	if [ -n "$pid" ]; then
		$SUDO kill "$pid" 2>/dev/null
	fi
	rm -f "$TMP"
	echo
	echo "$pass passed, $fail failed"
	[ "$fail" -eq 0 ]
	exit $?
}

if [ -e "$DEV" ]; then
	echo "Something has already registered $DEV. Stop it first:"
	echo "    sudo pidin | grep hello     then     sudo kill <pid>"
	exit 2
fi

# 1. The resource manager exists and can run.
if [ -x "$PROG" ]; then
	ok "$PROG exists and is executable"
else
	bad "$PROG exists and is executable" \
	    "build it with cc -Wall -o hello hello.c"
	finish
fi

# 2. Without root, it cannot claim the name.
"$PROG" >"$TMP" 2>&1 &
p=$!
sleep 1
if kill -0 "$p" 2>/dev/null; then
	kill "$p" 2>/dev/null
	bad "as qnxuser, the resource manager refuses to start" \
	    "it is still running: does it check the result of resmgr_attach()?"
elif [ -e "$DEV" ]; then
	bad "as qnxuser, the resource manager refuses to start" \
	    "$DEV appeared without root: was it started by someone else?"
else
	ok "as qnxuser, the resource manager refuses to start"
fi

# 3. As root, the name appears.
# The log file is created first, so it stays ours when root writes to it.
: >"$TMP"
pid=$($SUDO sh -c "\"$PROG\" >>\"$TMP\" 2>&1 & echo \$!")
i=0
while [ ! -e "$DEV" ] && [ $i -lt 30 ]; do
	sleep 0.1
	i=$((i + 1))
done
if [ -e "$DEV" ]; then
	ok "as root, $DEV appears"
else
	bad "as root, $DEV appears" \
	    "the resource manager printed: $(tail -n 1 "$TMP")"
	finish
fi

# 4. Reading returns text, and cat stops on its own.
out=$( (cat "$DEV" & c=$!; sleep 3; kill $c 2>/dev/null) 2>/dev/null)
if [ -n "$out" ]; then
	ok "cat $DEV prints text and stops"
else
	bad "cat $DEV prints text and stops" \
	    "is io_funcs.read set to your read handler?"
fi

# 5. Writing changes what reading returns.
echo "check-codelab-1" >"$DEV" 2>/dev/null
out=$(cat "$DEV" 2>/dev/null)
if [ "$out" = "check-codelab-1" ]; then
	ok "echo to $DEV changes what cat prints"
else
	bad "echo to $DEV changes what cat prints" \
	    "is io_funcs.write set to your write handler?"
fi

# 6. When the resource manager stops, the name goes with it.
$SUDO kill "$pid" 2>/dev/null
i=0
while [ -e "$DEV" ] && [ $i -lt 30 ]; do
	sleep 0.1
	i=$((i + 1))
done
if [ ! -e "$DEV" ]; then
	ok "after kill, $DEV is gone"
	pid=
else
	bad "after kill, $DEV is gone" "is another copy still running? sudo pidin | grep hello"
fi

finish
