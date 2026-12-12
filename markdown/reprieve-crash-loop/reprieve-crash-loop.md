id: reprieve-crash-loop
title: Make a QNX resource manager survive its own worst input
summary: Plant a poison request in a QNX resource manager, watch it crash every time the service restarts, then use Reprieve to capture that exact request and refuse it at the door while good requests keep being served.
categories: System Programming, Security
tags: intermediate
platforms: QEMU
published: 2026-12-12
featured: false
status: published
authors: Ridwan Nurudeen
feedback_link: https://github.com/qnx/codelabs/issues

# Make a QNX resource manager survive its own worst input

## Overview
Duration: 4:00

A single bad request can turn a QNX service into a crash loop. The service starts,
receives the request, faults, and its restarter brings it back up, only for the
same request to fault it again. Restarting alone never fixes it: the request is
waiting either way.

This codelab plants exactly that bug in a small resource manager and breaks the loop
with Reprieve, an open supervisor that recovers the request in flight when a QNX service dies and arms a
"door" so that the same request is refused on its next arrival. You will:

1. See what a poison request crash loop looks like when restarting alone.
2. Add one door check to a resource manager, and optionally a ledger slot per worker.
3. Run the supervisor and read, from its own log, the request it captured.
4. Restart and watch the poison be refused while good requests are served.
5. Optionally re-prove the separate radio-demo fixture.

A local case records a request observed in flight; it does not prove causation.
Reprieve can keep the next copy of that request off the service.

### What you'll need

- A QNX Everywhere license.
- QNX SDP 8.0 with the 8.0.5/8.0.6 patchsets and `libintrospection`, installed so
  that `source ${QNX_SDP:-$HOME/qnx800}/qnxsdp-env.sh` puts `qcc` on `PATH`.
- A QEMU guest booted from an image the Reprieve scripts build, reachable over SSH
  at `root@127.0.0.1:2227`.

Run host commands inside WSL Ubuntu-24.04, with QEMU, working `/dev/kvm`, and
`~/.ssh/id_ed25519` plus its public key, from a Reprieve checkout at commit 5097e87
(the codelabs repository is not the source checkout):

```bash
git clone https://github.com/Ridwannurudeen/reprieve-qnx.git
cd reprieve-qnx
git checkout 5097e87
```

## Set up the toolchain and guest
Duration: 10:00

Bootstrap the baseline QEMU image, then cross-build the demonstration library's
dependency (libid3tag, used only by the demo stack, never by the supervisor or the
library you link):

```bash
bash build/build_secpol_image.sh build baseline
bash build/build_secpol_image.sh boot baseline

bash build/fetch_libid3tag.sh
bash build/build_libid3tag.sh
```

The first two commands build and boot the plain baseline guest on port 2227. A few
"Connection timed out during banner exchange" lines while it boots are normal. The last two
leave vulnerable and patched libid3tag under `${REPRIEVE_ID3_DIR:-$HOME/work/id3}`.

## A poison request crash loop, by hand
Duration: 6:00

The example service is `examples/pool_rm.c`, a thread-pool resource manager on the
SDP. It serves `/dev/pool`, one text request per `write()`. Its parser writes
through `strchr()`'s result, so any request line with no `=` is a write through
`NULL`. A request containing the line `boom` therefore raises SIGSEGV.

Build the one file four ways (bare, door-check, door-check plus a ledger slot, and
a fixed parser), plus the one-request client, then copy everything to the guest:

```bash
export REPRIEVE_GUEST_PORT=2227
bash build/build_pool.sh
```

`build/build.sh` (run by the same command) also builds `reprieved` and `reprieve-repro`. The
command ends with two `BUILT and copied to guest` lines.

Start the bare service under a relaunch loop inside the guest, then fire the poison twice.
The first `ssh` asks you to accept the guest's host key. If ssh later reports a changed host key, for example after you rebuild the image, remove the old entry with `ssh-keygen -R "[127.0.0.1]:2227"`.

```bash
ssh -p 2227 root@127.0.0.1

# on the guest
cd /tmp
printf 'go=pool-go\nboom\n' > poison.req
printf 'release=all\n' > good.req
touch pool-go
wait_count() {
  k=0
  while [ "$(grep -c "$1" pool.err)" -lt "$2" ] && [ "$k" -lt 200 ]; do
    sleep 0.05; k=$((k+1))
  done
  [ "$(grep -c "$1" pool.err)" -ge "$2" ] || { echo "Service not ready" >&2; return 1; }
}
stop_svc() {
  touch pool-stop
  slay -f "$SVC" 2>/dev/null
  wait "$LOOP" 2>/dev/null
  k=0; while [ -e /dev/pool ] && [ "$k" -lt 50 ]; do sleep 0.02; k=$((k+1)); done
}
SVC=pool_rm
rm -f pool-stop pool.err pool_exits.log
: > pool.err
( while [ ! -e pool-stop ]; do ./$SVC 2>> pool.err; echo $? >> pool_exits.log; done ) & LOOP=$!
wait_count "pool_rm: ready" 1 || { stop_svc; exit 1; }
./rm_send /dev/pool poison.req     # the sender loses its request; pool_rm dies
wait_count "pool_rm: ready" 2 || { stop_svc; exit 1; }
./rm_send /dev/pool poison.req     # dies again after the restart
wait_count "pool_rm: ready" 3 || { stop_svc; exit 1; }
grep -c '^139$' pool_exits.log     # 2 deaths, same request
```

Each lost request prints `error No such process`, and the exit-status count is the last line:

```text
error No such process
error No such process
2
```

![Terminal output on the guest: two lost requests, then the death count 2](reprieve-crash-loop-1-loop.png)

Every restart feeds the same request into the same bug. The exit-status log independently
counts deaths: however many restarts come, the poison kills the service again.

`wait_count` and `stop_svc` are adapted from the bounded readiness wait and the
teardown in `build/pool_trials.sh` (lines 47 to 68). Stop the bare service:

```bash
stop_svc
```

## Instrument the resource manager
Duration: 8:00

From `include/reprieve.h` you need one call: the door check before the parser. The worker
ledger is optional: `reprieve_register()` once for the slot array, `reprieve_claim()` on each
worker, and the slot's `len` set when a request arrives and cleared before the handler returns.

Add the door check after receiving the request bytes into a buffer and before parsing:

```c
#include "reprieve.h"

/* in each handler that parses a request, once the bytes are in buf */
if (reprieve_door_check(buf, n) != -1) {
    return EBADMSG;
}
```

`reprieve_door_check` returns the matching armed case number, or `-1` to admit it;
`EBADMSG` goes back to the client. A local case records a request observed in flight;
it does not prove causation.

The ledger slot is one `reprieve_slot_t` per worker, owned by the service for its
whole lifetime. `examples/pool_rm.c` under `-DPOOL_LEDGER` shows every step:

```c
static reprieve_slot_t slots[POOL_THREADS];

/* once, after resmgr_attach() and before thread_pool_start() */
if (reprieve_register(slots, POOL_THREADS) == -1) {
    perror("reprieve_register");
    return 1;
}

/* on the worker that will handle requests for this slot */
reprieve_slot_t *my = reprieve_claim(slots, index);

/* receive the request straight into the slot, then set its length */
if (nbytes > POOL_REQUEST_MAX) {
    return EMSGSIZE;
}
ssize_t got = resmgr_msgget(ctp, my->data, nbytes, sizeof(msg->i));
if (got < 0) {
    return errno;
}
my->len = (uint32_t)got;

/* ... parse a copy, never the slot ... */

/* before the handler returns, on every path: the request is answered */
my->len = 0;
```

The parser works on a copy of the slot, which is cleared before the handler returns.
`reprieve_register` binds the array to the process; the kernel stamps the sender.
`reprieve_claim` runs on the worker that will handle that slot, matched by thread id.

The build already produced `pool_rm_door` and `pool_rm_ledger` from this file.
On the WSL host, from the repository root, the link line is below. Use a second WSL
terminal for it; keep the guest shell open for the following steps.

```bash
source "${QNX_SDP:-$HOME/qnx800}/qnxsdp-env.sh"
qcc -Vgcc_ntox86_64 -Wall -Iinclude -DPOOL_DOOR -DPOOL_LEDGER \
    -o pool_rm_ledger examples/pool_rm.c \
    "${REPRIEVE_WORK:-$HOME/work/reprieve-build}/libreprieve.a" -lintrospection
```

`-lintrospection` is required: part of the library queries its own process through the
Introspection API, and the link fails without it.

## Run reprieved and watch it capture the request
Duration: 8:00

Start the supervisor with a spool directory, then the instrumented service under a relaunch loop:

```bash
# back in the original guest shell
cd /tmp
slay -f reprieved 2>/dev/null
slay -f dumper 2>/dev/null
k=0; while [ -e /dev/reprieve/import ] && [ "$k" -lt 50 ]; do sleep 0.02; k=$((k+1)); done
rm -rf /tmp/reprieve-pool
./reprieved /tmp/reprieve-pool > reprieved.out 2>&1 & SUP=$!
k=0
while ! grep -q READY reprieved.out 2>/dev/null && [ "$k" -lt 100 ]; do sleep 0.05; k=$((k+1)); done
grep -q READY reprieved.out || { cat reprieved.out; kill "$SUP"; wait "$SUP"; exit 1; }
cat reprieved.out
```

You should see the supervisor take the dumper slot:

```text
reprieved: holding the dumper slot; spool /tmp/reprieve-pool; next case 0
READY
```

Now run the door variant and fire the poison once:

```bash
# on the guest
SVC=pool_rm_door
rm -f pool-stop pool.err pool_exits.log
: > pool.err
( while [ ! -e pool-stop ]; do ./$SVC 2>> pool.err; echo $? >> pool_exits.log; done ) & LOOP=$!
wait_count "pool_rm: ready" 1 || { stop_svc; kill "$SUP"; wait "$SUP"; exit 1; }
./rm_send /dev/pool poison.req    # the service dies once
wait_count "pool_rm: ready" 2 || { stop_svc; kill "$SUP"; wait "$SUP"; exit 1; }
cat /tmp/reprieve-pool/reprieved.log
```

The lost request prints `error No such process`, then `cat` prints the supervisor's log.
The log looks like this. Process and thread IDs, the faulting worker, addresses, executable
path and digest can differ between runs (the digest is shortened here):

```text
  spool: 0 case(s) re-armed, 0 known executable(s)
  door: pid 1708054 subscribed; executable sha256 5daff3...; 1 of 64 slots used
case 0: pid 1708054 (./pool_rm_door) faulted
  thread 1: state 3 why 1 flags 0x1 signo 11
  thread 2: state 3 why 0 flags 0x1 signo 11
  thread 3: state 3 why 0 flags 0x1 signo 11
  faulting thread 1
  fault rip 0x41f43947a4 = /data/var/tmp/pool_rm_door +0x27a4 (load base 0x41f4392000)
  client pid 1728536 tid 2 REPLY-blocked; read 32 bytes
  io_write header stripped; payload 16 bytes
  RECOVERED via client: 16 bytes -> /tmp/reprieve-pool/case-0.bin
  record case-0.meta: LOCAL, UNPROVEN, armed yes: this machine saw this exact request kill this executable; not re-proved
```

The last line marks the case `LOCAL, UNPROVEN`. *Local*: this machine captured it from its own
fault; it was not imported from another unit. *Unproven*: nothing has re-run the request on a
clean copy of the service, so the case records which request was in flight, not that it caused
the fault. The door still arms on it (`armed yes`), for these exact bytes and this executable
only. With `reprieved -P`, successful reproduction upgrades the case, non-reproduction disarms
it, and an undriven case remains armed and unproven (`docs/PROTECT-YOURS.md`).

![Terminal output: reprieved reports READY, then its log records case 0 and the request recovered via the client](reprieve-crash-loop-2-captured.png)

The first door check subscribed the service to the refusal table (the `door:` line), which binds
the SHA-256 of its mapped executable, read from the process itself. The `case 0` line names the
same process id as the `door:` line.

The supervisor heard the fault and found the faulting thread (`why 1`). Recovery requires
one supported REPLY-blocked sender and an unchanged, readable send buffer. It read
that request, stripped the `io_write` header, wrote `case-0.bin`, and armed the door.
A local case records a request observed in flight; it does not prove causation.

## Restart: the poison is refused, good requests are served
Duration: 5:00

The relaunched `pool_rm_door` is ready. Send the exact same poison and a good request:

```bash
# on the guest
./rm_send /dev/pool poison.req      # refused at the door
./rm_send /dev/pool good.req        # admitted
grep -c '^139$' pool_exits.log      # still one death
```

You should see:

```text
error Bad message
ok 12
1
```

The refused request never reaches the parser: `reprieve_door_check` returns the
armed case, and the handler returns `EBADMSG` ("Bad message"). The good request is
byte-different, so it is admitted and answered. The death count stays at one.

On a busy pool, several clients are waiting on replies, and the client route cannot pick out the
faulting request. The supervisor reads the faulting worker's ledger slot instead. The counted
trial suite in the next section checks that case with `pool_rm_ledger`, four requests in flight
and one queued. In a run of that scenario the supervisor's log held these lines (spool directory shortened):

```text
  service: pid 2715674 registered 4 ledger slot(s); 1 of 64 slots used
case 0: pid 2715674 (./pool_rm_ledger) faulted
  faulting thread 2
  ledger: slot 3, read 16 bytes
  client pid 2760728 tid 2 REPLY-blocked; read 23 bytes
  io_write header stripped; payload 7 bytes
  client route ambiguous: 4 clients REPLY-blocked
  RECOVERED via ledger: 16 bytes -> reprieve-pool/case-0.bin
```

The case file holds the 16 bytes read from the ledger slot, the poison itself.

Stop the service and supervisor before moving on:

```bash
stop_svc
kill "$SUP" 2>/dev/null
wait "$SUP" 2>/dev/null
exit
```

## One command run of the whole scenario
Duration: 3:00

Run the counted trial suite to check the whole scenario end to end:

```bash
REPRIEVE_GUEST_PORT=2227 bash build/run_pool_trials.sh
```

Each check prints `expected`, `got` and `PASS` or `FAIL`; the last line is `== pool: 0 failed`.
Among its scenarios: the bare `pool_rm` dies again on the second send; the door
variant dies once, refuses the poison, and admits two good requests; and the ledger
variant recovers the faulting worker's request even with every worker busy.

![Terminal output of the trial suite: the door variant's checks, all PASS, and the closing line == pool: 0 failed](reprieve-crash-loop-3-trials.png)

## Optional: re-prove the separate radio-demo fixture
Duration: 5:00

A local case arms on what this machine saw in flight and is marked `LOCAL, UNPROVEN`.
This does not re-prove the captured pool case. Reconnect to use the separate radio fixture:

```bash
ssh -p 2227 root@127.0.0.1
# on the guest
cd /tmp
./reprieve-repro radio_rm poison.id3 -runs=3
./reprieve-repro radio_rm good.id3 -runs=3
exit
```

The engine spawns clean copies of `radio_rm` with `{exe_path, arg_dev, "nodoor", NULL}`,
where `arg_dev` selects a private device, sends the radio fixture, and reports a verdict. The first command prints:

```text
verdict FATAL ALONE
crashes 3/3
```

The harmless input `good.id3` gets the honest opposite:

```text
verdict NOT REPRODUCED
crashes 0/3
```

A hung, killed, or unspawnable copy counts `undriven`, with verdict `UNPROVEN`.

## What you learned, and the limits
Duration: 3:00

You broke a poison-request crash loop: capture the in-flight request, refuse it after restart, and keep serving good requests.

The honest scope of this mechanism, straight from the project's hazard notes. In this lesson,
pre-admission checking and per-request deadlines are disabled.

- The door refuses only a request byte-identical to one already recovered, bound to
  the running executable's own hash. A different request that trips the same bug is
  admitted and simply makes its own case. The case is the request, not the bug.
- Without a ledger slot per worker, recovery requires one supported REPLY-blocked
  sender and an unchanged, readable send buffer. With several in flight, only the
  ledger slot gives the faulting worker's request.
- A server without a ledger slot that answers a client before it finishes parsing can have
  the wrong request armed, because the supervisor then takes the one other client in flight.
  With a ledger slot the supervisor reads the slot first.
- A service that has subscribed keeps refusing an armed request while the supervisor is
  down. A service that has not yet subscribed admits every request until it can reach the
  supervisor.
- A local case is `LOCAL, UNPROVEN` by default and arms on the exact bytes seen in flight.
  `docs/PROTECT-YOURS.md` describes the opt-in `reprieved -P` re-proof of local cases.
- `abort()`, a failed `assert()` and any other `SIGABRT` also core, so they are recorded as
  cases too.
- `reprieved` holds the system's single dumper slot, so the stock core dump is consumed by the
  capture and is not left beside the case while it runs. Postmortem core analysis tools are
  complementary; this lesson does not use them.
- This is not a fix for memory deaths, nor, with per-request deadlines disabled here, for
  hangs, and it is not a safety-certified component. It recovers the request and refuses it;
  it does not repair the bug.

## Next steps
Duration: 1:00

- Adopt the door check, and the ledger if your server runs a thread pool, level by level,
  with `docs/PROTECT-YOURS.md`.
- Turn a recovered case into a regression test with `tools/case_to_test.py`, and
  check a fixed build against it with `build/run_case_test_trials.sh`.
- Explore export and import between machines in `docs/BUILD.md`, so one crash can
  protect the rest of a fleet.

This codelab is released under the MIT License (see `LICENSE` in this directory), the
licence of Reprieve's own source; Reprieve's demonstration victim in `victim/` links
libid3tag and is GPL-2.0-or-later.
