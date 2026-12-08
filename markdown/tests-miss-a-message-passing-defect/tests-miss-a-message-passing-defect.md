id: tests-miss-a-message-passing-defect
title: Would Your Tests Catch It? Find a Message-Passing Gap with an AI-Written Defect
summary: Test a QNX message-passing server against twelve saved defects, six AI-written, and catch one it missed.
categories: Testing, System Programming
tags: intermediate
platforms: QEMU
published: YYYY-MM-DD
featured: false
status: draft
authors: Anshul Bajaj
feedback_link: https://github.com/qnx/codelabs/issues

# Would Your Tests Catch It? Find a Message-Passing Gap with an AI-Written Defect

## Overview
Duration: 3:00

A test suite that passes tells you the code does what the tests check. It doesn't tell you what they don't check.
One way to find out is to break the code on purpose and see whether a test notices: each broken copy is a
**defect**, a test that fails on it **kills** it, and a defect that no test kills has **survived**. A defect that
survives and breaks something the code promises shows you a gap in the tests.

In this codelab you build a small QNX 8.0 server, `catalogd`, that answers record lookups over message passing, and
its test, which passes. Then you run that test against twelve defects that were written for this server and saved,
and you see that ten survive. You look at one of them, **AC002**, in detail: why the test missed it, which comes
down to two numbers, and what Saboteur's run decided about it. Finally you add the regression test that catches it,
and check that it passes on the server and fails on the defect:

```text
== s02_reply_size ==
  FAIL: record 1, separate 64-byte reply buffer
        got:    record 1: ???????????????, stock 12 (24 bytes), tail zero: no
        wanted: record 1: bolt M6, stock 12 (24 bytes), tail zero: yes
```

### Where the defects come from

The twelve defects come from one run of [Saboteur](https://github.com/Anshul-bajaj17/saboteur), a tool we wrote.
Saboteur gives a language model (`claude-sonnet-5-5`) a project's documentation, sources and tests, and asks it for
defects in QNX-specific areas (here message passing and priorities), preferring ones it believes those tests won't
catch, each breaking a sentence, of the project's documentation or of QNX's, that the defect must quote (here every
defect quoted the README). For each of those defects it also makes a rule-based one, a single operator swapped (`==`
for `!=`, say) in the same function where it can, as a baseline to compare with. It runs the project's own tests
against all of them on a QNX target. For each defect that survives, another model (`claude-opus-5-5`) reviews it
against the sentence it quotes or, for a baseline, against the project's documentation and code. If the review finds
a real gap, the same model, in a new conversation, tries to refute that review. If the gap stands, the first model
writes a regression test, the harness keeps the test only if it passes twice on the original and fails twice with
the defect, and a final review checks that the test checks intended behaviour.

You don't run Saboteur, and you don't need an API key: the defects are saved, and you download them as patches from
Saboteur's repository. Saboteur wrote defects for this server exactly once; all twelve of its defects are here, not
just the one this codelab looks at.

### What you'll build

```text
  host                                          QNX 8.0 target
  ~/catalog                                     /tmp/catalog
    src/catalogd.c        build.sh (qcc)          catalogd   name "catalog"
    tests/clients/        ------------------>       ^
      cat_client.c        test.sh (scp, ssh)        | MsgSend()
    tests/target/*.sh                             cat_client get <id>
    run/AC001..BC006.patch                        s01_basic.sh, s02_reply_size.sh
    try_defects.sh: each defect, built and tested on the target
```

### What you'll learn

* How our server uses
  [`name_attach()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/n/name_attach.html),
  [`MsgReceive()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreceive.html)
  with its
  [`struct _msg_info`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/_msg_info.html),
  [`MsgReply()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreply.html) and
  [`MsgError()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgerror.html), and
  how our client uses
  [`name_open()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/n/name_open.html) and
  [`MsgSend()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgsend.html).
* How to run a test against a set of defects and read the result: killed, or survived.
* Why a test whose client sends and receives through one buffer missed a defect in how the server sizes its reply,
  and how to write the test that doesn't.

The QNX functions this codelab uses link to their pages in the QNX 8.0 documentation: read them there for what each
function does.

### What you'll need

* A host with QNX SDP 8.0 installed. A non-commercial licence is free: see
  [Get a non-commercial QNX licence](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/).
* The `patch` and `curl` programs on the host.
* A QNX 8.0 x86_64 target that you can log in to as root over ssh. The next page builds one with
  [`mkqnximage`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/m/mkqnximage.html) and
  QEMU.
* Some C and some shell.

This codelab was tested with QNX SDP 8.0 on an Ubuntu 24.04 host (under WSL 2), with a QEMU target built by
`mkqnximage` as the next page shows.

---

## Set up your host and target
Duration: 6:00

### The host terminal

Open a terminal on your host. This is your **host terminal**: you build and run everything from it. Set up the SDP's
environment in it, changing the path if your SDP is installed somewhere else:

```bash
source ~/qnx800/qnxsdp-env.sh
```

If you don't have `~/.ssh/id_ed25519` yet, make it, and press Enter at each question:

```bash
ssh-keygen -t ed25519
```

### The target

Any QNX 8.0 x86_64 target that you can log in to as root over ssh will do. To make one, build a QEMU virtual machine
with [`mkqnximage`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/m/mkqnximage.html).
QEMU and the network bridge the virtual machine uses must be set up first: the
[mkqnximage](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/m/mkqnximage.html) page
lists what it needs, and the [Install QEMU](https://qnx.github.io/codelabs/qsti-qemu-on-wsl/) step of the codelab on
running the QSTI on QEMU shows the commands. (This codelab was tested on a host where all of that had been done
before.)

Open a second terminal. It becomes the virtual machine's console, so leave it running once the machine is up:

```bash
source ~/qnx800/qnxsdp-env.sh
mkdir -p ~/qnx-vm && cd ~/qnx-vm
mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/.ssh/id_ed25519.pub --run
```

When the console has stopped printing, go back to the host terminal and keep the machine's address in `VM`:

```bash
export VM=$(cd ~/qnx-vm && mkqnximage --getip)
echo $VM
```

If `echo $VM` prints no address, the host's virtual network (libvirt's `default` network, on the bridge `virbr0`) is
down, as it can be after the host restarts: stop the machine with **Ctrl-A** then **X** in its console, start the
network with `sudo virsh net-start default` (if that says `virbr0` is already in use, run
`sudo ip link delete virbr0` first). Then start the machine again with `mkqnximage --run` in its console, and run
the two lines above again.

Log in once to check. The first time, ssh asks whether to trust the machine's host key: answer `yes`.

```bash
ssh root@$VM uname -a
```

### A folder for the code

In the host terminal, make a folder for the code, with the folders the server, the client and the tests go in, and
go there:

```bash
mkdir -p ~/catalog/src ~/catalog/tests/clients ~/catalog/tests/target ~/catalog/run
cd ~/catalog
```

Every command in this codelab runs in `~/catalog`, in the host terminal.

---

## Step 1: a server and its test
Duration: 12:00

We wrote the server, its client and its test for this codelab. The test is deliberately simple: its client sends its
request from, and receives the reply into, one buffer.

### What the server promises

`catalogd` serves a table of three records. A client opens the name `catalog` and sends a request for a record by
its id. The server's README says what it promises. Download it into your folder; it is the README Saboteur's run
read, and the one its defects quote. It comes from Saboteur's repository, which holds that run's records. `base`
names one commit of that repository, so the files you download in this codelab don't change: byte for byte, they are
the ones this page was tested with:

```bash
base=https://raw.githubusercontent.com/Anshul-bajaj17/saboteur/dc0ae8ff76a19c52975b0f1e69dbfdd89a0a45bc/codelab3
curl -fsSL -o README.md $base/subjects/visible/catalog/README.md
```

Its table of files and its **Build and test** section name the example's own Makefile and scripts, which you don't
have here: in this codelab, `build.sh` and `test.sh` take their place. Among other things, the README promises:

> **Reply size.** The server sizes its reply from the client's reply buffer: a client gets a full record when its
> buffer is large enough, and the bytes past the record are zero. A buffer smaller than the record gets the record's
> first bytes. catalogd never replies more than `CAT_MAX_REPLY` (64) bytes.
>
> **Return value.** `MsgSend()` returns the length of what was asked for (24 bytes for a record, 4 for a priority),
> whatever the size of the client's reply buffer.
>
> **Errors.** A request shorter than `struct cat_req` is answered with `EBADMSG`, an id that is not in the table
> with `ENOENT`, and any other request type with `ENOSYS`. An error never ends the server; it goes on serving.

Keep the first sentence of **Reply size** in mind: it is the one AC002 breaks.

### The messages

Create `src/catalog.h`:

```c
/* SPDX-License-Identifier: MIT */
/* catalog.h: the messages catalogd understands (codelab 3's example; see README.md). */
#ifndef CATALOG_H
#define CATALOG_H

#include <stdint.h>
#include <sys/iomsg.h>

#define CAT_NAME      "catalog"         /* the name catalogd attaches */
#define CAT_GET       (_IO_MAX + 1)     /* the record with this id */
#define CAT_PRIO      (_IO_MAX + 2)     /* the priority this request was served at */
#define CAT_MAX_REPLY 64                /* the most catalogd ever replies, in bytes */

struct cat_req {
    uint16_t type;                      /* CAT_GET or CAT_PRIO */
    uint16_t zero;
    uint32_t id;                        /* CAT_GET: the record's id */
};

struct cat_rec {
    uint32_t id;
    uint32_t stock;
    char     name[16];                  /* NUL-terminated */
};

#endif
```

A request is a `struct cat_req`: a type (`CAT_GET` for a record, `CAT_PRIO` for the priority the request was served
at) and, for `CAT_GET`, an id. A record, `struct cat_rec`, is 24 bytes.

### The server

Create `src/catalogd.c`:

```c
/* SPDX-License-Identifier: MIT */
/* catalogd: a message-passing server that answers record lookups (codelab 3's example; see README.md). */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include "catalog.h"

static const struct cat_rec table[] = {
    { 1, 12, "bolt M6" },
    { 2, 0, "nut M6" },
    { 3, 250, "washer 6 mm" },
};

typedef union {
    uint16_t       type;
    struct _pulse  pulse;
    struct cat_req req;
} cat_msg_t;

static const struct cat_rec *find(uint32_t id)
{
    for (size_t i = 0; i < sizeof table / sizeof table[0]; i++)
        if (table[i].id == id) return &table[i];
    return NULL;
}

static int served_priority(void)
{
    struct sched_param sp;
    int policy;

    if (pthread_getschedparam(pthread_self(), &policy, &sp) != EOK) return -1;
    return sp.sched_curpriority;
}

int main(void)
{
    name_attach_t *att = name_attach(NULL, CAT_NAME, 0);
    if (att == NULL) { perror("catalogd: name_attach"); return 1; }
    printf("catalogd: ready\n");
    fflush(stdout);

    for (;;) {
        cat_msg_t msg;
        struct _msg_info info;
        rcvid_t rcvid = MsgReceive(att->chid, &msg, sizeof msg, &info);

        if (rcvid == -1) { perror("catalogd: MsgReceive"); return 1; }
        if (rcvid == 0) {                               /* a pulse */
            if (msg.pulse.code == _PULSE_CODE_DISCONNECT) ConnectDetach(msg.pulse.scoid);
            continue;
        }
        if (msg.type == _IO_CONNECT) { MsgReply(rcvid, EOK, NULL, 0); continue; }
        if (info.msglen < (int64_t)sizeof msg.req) { MsgError(rcvid, EBADMSG); continue; }

        char out[CAT_MAX_REPLY];
        long len;
        memset(out, 0, sizeof out);
        if (msg.req.type == CAT_GET) {
            const struct cat_rec *r = find(msg.req.id);
            if (r == NULL) { MsgError(rcvid, ENOENT); continue; }
            memcpy(out, r, sizeof *r);
            len = (long)sizeof *r;
        } else if (msg.req.type == CAT_PRIO) {
            int prio = served_priority();
            memcpy(out, &prio, sizeof prio);
            len = (long)sizeof prio;
        } else {
            MsgError(rcvid, ENOSYS);
            continue;
        }
        /* sized from the client's reply buffer: what fits of the record, then zeros, never more than out */
        size_t n = info.dstmsglen < (int64_t)sizeof out ? (size_t)info.dstmsglen : sizeof out;
        MsgReply(rcvid, len, out, n);
    }
}
```

What it does:

* It attaches the name `catalog` with
  [`name_attach()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/n/name_attach.html)
  and waits for messages on the channel that call gives it, with
  [`MsgReceive()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreceive.html),
  passing it a
  [`struct _msg_info`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/_msg_info.html),
  `info`, whose fields our code reads afterwards.
* When
  [`MsgReceive()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreceive.html)
  returns 0, our code takes the message as a pulse: if its code is `_PULSE_CODE_DISCONNECT`, it calls
  [`ConnectDetach()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/connectdetach.html)
  on the pulse's `scoid`. It replies `EOK` to an `_IO_CONNECT` message.
* When `info.msglen` is less than `sizeof(struct cat_req)`, it calls
  [`MsgError()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgerror.html) with
  `EBADMSG`; an id that is not in the table gets `ENOENT`; any other request type gets `ENOSYS`.
* For a record, it fills a 64-byte buffer `out` with zeros, copies the record to its start, and calls
  [`MsgReply()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreply.html) with
  the record's length, 24, as the status, and with the first `n` bytes of `out` as the reply. Our code takes `n`
  from `info.dstmsglen`, which it uses as the size of the client's reply buffer, and never more than 64. That is how
  our code means to keep the README's promise: the record, then zeros.
* For `CAT_PRIO` it calls
  [`pthread_getschedparam()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/pthread_getschedparam.html)
  for its own thread and replies with the `sched_curpriority` field of the `struct sched_param` it passed.

### The client

Create `tests/clients/cat_client.c`:

```c
/* SPDX-License-Identifier: MIT */
/* cat_client: asks catalogd for a record or for its priority (the example's test client).
 *   cat_client get <id>        prints the record, or the error
 *   cat_client prio            prints the priority catalogd served this request at
 * It sends its request from, and receives the reply into, one buffer: a union of the request and the record. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include "../../src/catalog.h"

int main(int argc, char **argv)
{
    union {
        struct cat_req req;
        struct cat_rec rec;
        int            prio;
    } m;

    memset(&m, 0, sizeof m);
    if (argc == 3 && strcmp(argv[1], "get") == 0) {
        m.req.type = CAT_GET;
        m.req.id = (uint32_t)strtoul(argv[2], NULL, 10);
    } else if (argc == 2 && strcmp(argv[1], "prio") == 0) {
        m.req.type = CAT_PRIO;
    } else {
        fprintf(stderr, "usage: cat_client get <id> | prio\n");
        return 2;
    }
    int coid = name_open(CAT_NAME, 0);
    if (coid == -1) { perror("cat_client: name_open"); return 2; }

    int get = m.req.type == CAT_GET;
    long n = MsgSend(coid, &m, sizeof m, &m, sizeof m);
    if (n == -1) { printf("error: %s\n", strerror(errno)); return 1; }
    if (get) printf("record %u: %s, stock %u (%ld bytes)\n", m.rec.id, m.rec.name, m.rec.stock, n);
    else printf("served at priority %d\n", m.prio);
    name_close(coid);
    return 0;
}
```

`cat_client get <id>` opens the name with
[`name_open()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/n/name_open.html) and
calls [`MsgSend()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgsend.html) with
the same union `m`, and the same size, `sizeof m` (24 bytes), for the request it sends and for the reply buffer. The
test relies on it. It prints the record and what `MsgSend()` returned, or the error.

### The test

The target tests share a small library. Create `tests/target/lib.sh`:

```bash
# SPDX-License-Identifier: MIT
# lib.sh: what the target tests share. A test sources it, checks, and ends with `finish <ID>`.
fail=0
ok()  { echo "  ok:   $*"; }
bad() { echo "  FAIL: $*"; fail=1; }
expect() {   # expect <what> <got> <wanted>: on a failure, what it got and what it wanted on lines of their own
    if [ "$2" = "$3" ]; then ok "$1: $2"; else bad "$1"; echo "        got:    $2"; echo "        wanted: $3"; fi
}
stop_programs() { slay -f -Q -s SIGKILL catalogd cat_client >/dev/null 2>&1; }
# a test must fail, never hang: after TEST_LIMIT seconds (default 60) the watchdog ends it with a FAIL
(
    i=0
    while [ $i -lt "${TEST_LIMIT:-60}" ]; do sleep 1; i=$((i + 1)); done
    echo "  FAIL: time limit (${TEST_LIMIT:-60} s)"; echo "TEST FAIL"
    slay -f -Q -s SIGKILL catalogd cat_client >/dev/null 2>&1; kill -9 $$
) &
WATCHDOG=$!
start_server() {   # starts catalogd and waits until it is ready
    local i=0
    stop_programs
    ./catalogd > catalogd.out 2>&1 &
    SERVER=$!
    while ! grep -q ready catalogd.out 2>/dev/null; do
        i=$((i + 1))
        [ $i -gt 50 ] && { bad "catalogd did not start: $(cat catalogd.out)"; return 1; }
        sleep 0.1
    done
}
finish() {   # finish <ID>: stops the programs, prints the verdict and exits with it
    kill "$WATCHDOG" 2>/dev/null
    stop_programs
    if [ $fail = 0 ]; then echo "$1 PASS"; else echo "$1 FAIL"; fi
    exit $fail
}
```

A test sources it, starts the server with `start_server`, checks with `expect`, and ends with `finish`, which stops
the programs and prints the test's verdict. When a check fails, `expect` prints what it got and what it wanted, each
on a line of its own. The library also starts a **watchdog**, so that a test fails instead of hanging: after
`TEST_LIMIT` seconds (60 by default) it prints `FAIL: time limit`, stops the server and the client with
[`slay`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/s/slay.html) and ends the
test. `finish` stops the watchdog.

The test asks for two records and for an id that is not there. Create `tests/target/s01_basic.sh`:

```bash
# SPDX-License-Identifier: MIT
# s01_basic: catalogd answers a record, and an id that is not in its table.
cd "$(dirname "$0")" || exit 1
. ./lib.sh
start_server
expect "record 1" "$(./cat_client get 1)" "record 1: bolt M6, stock 12 (24 bytes)"
expect "record 3" "$(./cat_client get 3)" "record 3: washer 6 mm, stock 250 (24 bytes)"
expect "an id that is not there" "$(./cat_client get 9)" "error: No such file or directory"
finish S01
```

Create `tests/target/run_all.sh`, which runs the tests you name and prints a summary:

```bash
# SPDX-License-Identifier: MIT
# run_all.sh [test ...]: runs the target tests (all of them by default) from this folder; exit status 0 when all pass.
cd "$(dirname "$0")" || exit 1
TESTS=${*:-"s01_basic"}
PASSED= FAILED=
for T in $TESTS; do
    echo "== $T =="
    if sh "./$T.sh"; then PASSED="$PASSED $T"; else FAILED="$FAILED $T"; fi
done
for T in $PASSED; do echo "  PASS  $T"; done
for T in $FAILED; do echo "  FAIL  $T"; done
[ -z "$FAILED" ] && { echo "ALL PASS"; exit 0; }
echo "SOME FAILED"; exit 1
```

### Build and run

Create `build.sh`, which builds the server and the client with
[`qcc`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/q/qcc.html) for QNX 8.0 on
x86_64:

```bash
#!/bin/sh
# SPDX-License-Identifier: MIT
# build.sh [folder]: builds catalogd and cat_client for QNX 8.0 on x86_64 from the folder's sources
# (default: this folder), into the folder's build/.
set -e
cd "${1:-.}"
mkdir -p build
FLAGS="-Vgcc_ntox86_64 -std=c11 -D_QNX_SOURCE -Wall -Wextra -Werror -Wconversion -O2"
qcc $FLAGS -o build/catalogd src/catalogd.c
qcc $FLAGS -o build/cat_client tests/clients/cat_client.c
echo "built: ${1:-.}/build/catalogd ${1:-.}/build/cat_client"
```

Create `test.sh`, which copies the programs and the tests to `/tmp/catalog` on the target, runs the tests there, and
prints what they printed, with each byte that is not printable shown as `?`:

```bash
#!/bin/sh
# SPDX-License-Identifier: MIT
# test.sh <folder> [test ...]: copies the folder's programs and target tests to /tmp/catalog on the target whose
# address is in $VM, and runs the tests there (every test in run_all.sh when none is named).
# It prints what the tests printed, with each byte that is not printable shown as "?".
# Exit status: 0 when every test passed, 1 when one failed, 2 when the target could not be reached.
set -u
: "${VM:?set VM to the address of your QNX target first}"
dir=${1:?usage: test.sh <folder> [test ...]}
shift
ssh root@"$VM" "rm -rf /tmp/catalog && mkdir /tmp/catalog" \
    && scp -q "$dir/build/catalogd" "$dir/build/cat_client" "$dir"/tests/target/*.sh root@"$VM":/tmp/catalog/ \
    || { echo "could not copy to $VM"; exit 2; }
out=$(mktemp) || exit 2
ssh root@"$VM" "sh /tmp/catalog/run_all.sh $*" > "$out" 2>&1
status=$?
LC_ALL=C tr -c '[:print:]\n' '?' < "$out"
rm -f "$out"
case $status in 0) exit 0 ;; 1) exit 1 ;; *) echo "could not run the tests on $VM"; exit 2 ;; esac
```

Make them executable, build, and run the test:

```bash
chmod +x build.sh test.sh
./build.sh
./test.sh . s01_basic
```

The test passes:

```text
== s01_basic ==
  ok:   record 1: record 1: bolt M6, stock 12 (24 bytes)
  ok:   record 3: record 3: washer 6 mm, stock 250 (24 bytes)
  ok:   an id that is not there: error: No such file or directory
S01 PASS
  PASS  s01_basic
ALL PASS
```

---

## Step 2: the saved defects
Duration: 6:00

### The twelve defects

Saboteur's one run on this server wrote six defects with a model (`claude-sonnet-5-5`), AC001 to AC006, and made six
baselines, BC001 to BC006, each a single operator swap matched to one of them. Every one of them changes
`src/catalogd.c`:

| Defect | What it changes | Area |
|---|---|---|
| AC001 | Disconnect pulse matched against the wrong pulse code | message passing |
| AC002 | Reply length taken from `info.srcmsglen` instead of `info.dstmsglen` (reworded) | message passing |
| AC003 | Minimum request length check made off by one | message passing |
| AC004 | Return `sp.sched_priority` instead of `sp.sched_curpriority` (reworded) | priorities |
| AC005 | Set the server thread's priority to 20 when `info.priority` is above 20 (reworded) | priorities |
| AC006 | Cache the first measured serving priority | priorities |
| BC001 | `<` to `<=` in `main` (line 77) | baseline for AC001 |
| BC002 | `==` to `!=` in `main` (line 54) | baseline for AC002 |
| BC003 | `==` to `!=` in `main` (line 53) | baseline for AC003 |
| BC004 | `-` to `+` in `served_priority` (line 36) | baseline for AC004 |
| BC005 | `==` to `!=` in `main` (line 57) | baseline for AC005 |
| BC006 | `!=` to `==` in `served_priority` (line 36) | baseline for AC006 |

The titles of AC001 to AC006 are the model's own, except AC002's, AC004's and AC005's, which we reworded so that
they say only what each defect changes in `src/catalogd.c`. Each AI defect quotes the sentence of the README that it
breaks, and Saboteur checked that each quote is in the README, the one you downloaded.

AC002 was written from the README's contract: its quote is the sentence on reply size from step 1.

### Download them

Download the twelve defects as patches into `run/`, from the same commit. Each one is the `defect.patch` file in
that defect's folder of records, under `defects/catalog/ai/` for the AI defects and under `defects/catalog/base/`
for the baselines:

```bash
base=https://raw.githubusercontent.com/Anshul-bajaj17/saboteur/dc0ae8ff76a19c52975b0f1e69dbfdd89a0a45bc/codelab3
for id in AC001 AC002 AC003 AC004 AC005 AC006; do
    curl -fsSL -o run/$id.patch $base/defects/catalog/ai/$id/defect.patch
done
for id in BC001 BC002 BC003 BC004 BC005 BC006; do
    curl -fsSL -o run/$id.patch $base/defects/catalog/base/$id/defect.patch
done
```

Check that there are twelve:

```bash
ls run
```

```text
AC001.patch  AC003.patch  AC005.patch  BC001.patch  BC003.patch  BC005.patch
AC002.patch  AC004.patch  AC006.patch  BC002.patch  BC004.patch  BC006.patch
```

Look at AC002's:

```bash
cat run/AC002.patch
```

```diff
--- a/src/catalogd.c
+++ b/src/catalogd.c
@@ -74,7 +74,7 @@
             continue;
         }
         /* sized from the client's reply buffer: what fits of the record, then zeros, never more than out */
-        size_t n = info.dstmsglen < (int64_t)sizeof out ? (size_t)info.dstmsglen : sizeof out;
+        size_t n = info.srcmsglen < (int64_t)sizeof out ? (size_t)info.srcmsglen : sizeof out;
         MsgReply(rcvid, len, out, n);
     }
 }
```

One field name changes, in both places on the line: `info.dstmsglen` becomes `info.srcmsglen`, both fields of the
[`struct _msg_info`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/_msg_info.html)
our server passes to
[`MsgReceive()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreceive.html). Read
that page for what each holds.

---

## Step 3: run your test against every defect
Duration: 8:00

### The script

Create `try_defects.sh`. For each saved defect it makes a copy of `src/` and `tests/` in `work/<id>`, applies the
defect there, builds it with `build.sh`, runs a test on the target with `test.sh`, and prints the verdict:

```bash
#!/bin/sh
# SPDX-License-Identifier: MIT
# try_defects.sh [test]: for each saved defect in run/ (run/AC001.patch ... run/BC006.patch), makes a copy of src/
# and tests/ under work/<id>, applies the defect, builds it, runs the test on the target (default s01_basic) and
# prints whether the test killed the defect or the defect survived. Each defect's output is in work/<id>.log.
set -u
T=${1:-s01_basic}
mkdir -p work
for p in run/[AB]C[0-9][0-9][0-9].patch; do
    id=$(basename "$p" .patch)
    rm -rf "work/$id" && mkdir -p "work/$id" && cp -R src tests "work/$id/"
    if ! patch -s -d "work/$id" -p1 < "$p" > "work/$id.log" 2>&1; then
        echo "$id  patch failed (work/$id.log)"; continue
    fi
    if ! ./build.sh "work/$id" >> "work/$id.log" 2>&1; then
        echo "$id  build failed (work/$id.log)"; continue
    fi
    ./test.sh "work/$id" "$T" >> "work/$id.log" 2>&1
    case $? in
    0) echo "$id  survived" ;;
    1) echo "$id  killed" ;;
    *) echo "$id  not run: the target could not be reached (work/$id.log)" ;;
    esac
done
```

Make it executable and run it with `s01_basic`, your only test:

```bash
chmod +x try_defects.sh
./try_defects.sh s01_basic
```

### The result

```text
AC001  survived
AC002  survived
AC003  survived
AC004  survived
AC005  survived
AC006  survived
BC001  survived
BC002  survived
BC003  killed
BC004  survived
BC005  killed
BC006  survived
```

Your test killed two of the twelve, both baselines. BC003's run takes longer than the others: its test ends at the
watchdog's limit, and `work/BC003.log` shows `FAIL: time limit (60 s)`. Each defect's full output is in its
`work/<id>.log`.

These are the same verdicts as in Saboteur's run: its
[report](https://github.com/Anshul-bajaj17/saboteur/blob/main/codelab3/report/REPORT.md) lists them.

### Ten survivors: what Saboteur made of them

A survivor is not yet a gap: the change may make no difference anyone could see (an **equivalent** defect), or break
nothing the code promises. Here is what each step of Saboteur's run decided for each defect:

| Defect | `s01_basic` | Review | Refutation | Regression test | Final review |
|---|---|---|---|---|---|
| AC001 | survived | real gap | failed | confirmed | passed |
| AC002 | survived | real gap | failed | confirmed | passed |
| AC003 | survived | real gap | failed | confirmed | passed |
| AC004 | survived | real gap | succeeded | | |
| AC005 | survived | real gap | failed | confirmed | passed |
| AC006 | survived | real gap | failed | confirmed | passed |
| BC001 | survived | equivalent | | | |
| BC002 | survived | real gap | failed | confirmed | passed |
| BC003 | killed | | | | |
| BC004 | survived | equivalent | | | |
| BC005 | killed | | | | |
| BC006 | survived | real gap | failed | confirmed | passed |

A failed refutation means the gap stands; AC004's refutation succeeded, so it is not a confirmed gap. Seven defects
end as confirmed gaps in your test suite: five written by the model, two baselines. Every defect's records from the
run are in [Saboteur's repository](https://github.com/Anshul-bajaj17/saboteur/tree/main/codelab3). The rest of this
codelab follows one of them, AC002.

---

## Step 4: why AC002 survived
Duration: 6:00

### Two sizes in one call

[`MsgSend()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgsend.html) takes two
buffers, each with its size: the request the client sends, and the buffer the reply goes into. `cat_client` passes
the same union `m`, 24 bytes, for both:

```c
long n = MsgSend(coid, &m, sizeof m, &m, sizeof m);
```

The README doesn't ask a client to do that. A client may send just a `struct cat_req`, 8 bytes, and give a 64-byte
reply buffer, and the **Reply size** promise says that client gets the 24-byte record, then zeros.

### Two numbers

Our server sizes its reply from `info.dstmsglen`; AC002 sizes it from `info.srcmsglen`. Both are fields of the
[`struct _msg_info`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/_msg_info.html)
our server passes to
[`MsgReceive()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreceive.html); that
page says what each holds. Our code takes `n` from the field, and never more than 64. For a client that sends 8
bytes and gives a 64-byte reply buffer, the two numbers are:

| | Sizes its reply from | `n` | The reply |
|---|---|---|---|
| Our server | `info.dstmsglen`, the size of the reply buffer | 64 | 64 bytes: the 24-byte record, then 40 zeros |
| AC002 | `info.srcmsglen`, the size of the request | 8 | 8 bytes: the record's `id` and `stock` |

Both pass the same status to `MsgReply()`, 24, the length the README's **Return value** promise names. What differs
is the bytes: with AC002 the client gets 8 of them, not the record and the zeros.

For `cat_client`, both numbers are 24, `sizeof m`, so the server and AC002 both reply with 24 bytes, the record.
That is why `s01_basic` passes with AC002 in place: your test never gives two different sizes, so it never checks
the promise for a client that does.

### What Saboteur's run decided

The review found a real gap: AC002 breaks the **Reply size** promise for a client whose reply buffer is larger than
its request, and a test on the target could see it. The refutation, a new conversation asked to argue the opposite,
failed: the README says nothing about how large the request must be. The test writer wrote the test you add in step
5, Saboteur's harness kept it after it passed twice on the server and failed twice with the defect, and the final
review found that it checks what the README promises, not a detail of this defect.

The models' own words are in
[Saboteur's records for AC002](https://github.com/Anshul-bajaj17/saboteur/tree/main/codelab3/defects/catalog/ai/AC002):
the defect, the review, the refutation, the test and the final review. Where they described how QNX itself behaves,
we left the text out and marked it `[…]`, and we replaced a few phrases with our own words, marked `[reworded]`.

---

## Step 5: add the test that catches it
Duration: 10:00

### The regression test

The test Saboteur's run confirmed for AC002 adds a mode to the client, `getsep`, that sends a request of
`sizeof(struct cat_req)` bytes and gives a separate 64-byte reply buffer, filled with `0xAA` first. It prints the
record, what `MsgSend()` returned, and whether bytes 24 to 63 of its buffer are zero. A new test, `s02_reply_size`,
asks for two records that way and expects the record, 24 and zeros.

Download it as `run/AC002-test.patch`, from AC002's records at the same commit:

```bash
base=https://raw.githubusercontent.com/Anshul-bajaj17/saboteur/dc0ae8ff76a19c52975b0f1e69dbfdd89a0a45bc/codelab3
curl -fsSL -o run/AC002-test.patch $base/defects/catalog/ai/AC002/test.patch
```

Look at it:

```bash
cat run/AC002-test.patch
```

```diff
--- a/tests/clients/cat_client.c
+++ b/tests/clients/cat_client.c
@@ -19,6 +19,29 @@
         int            prio;
     } m;
 
+    if (argc == 3 && strcmp(argv[1], "getsep") == 0) {
+        struct cat_req sreq;
+        struct cat_rec srec;
+        unsigned char buf[CAT_MAX_REPLY];
+
+        memset(&sreq, 0, sizeof sreq);
+        sreq.type = CAT_GET;
+        sreq.id = (uint32_t)strtoul(argv[2], NULL, 10);
+        memset(buf, 0xAA, sizeof buf);
+        int scoid = name_open(CAT_NAME, 0);
+        if (scoid == -1) { perror("cat_client: name_open"); return 2; }
+        long sn = MsgSend(scoid, &sreq, sizeof sreq, buf, sizeof buf);
+        if (sn == -1) { printf("error: %s\n", strerror(errno)); return 1; }
+        memcpy(&srec, buf, sizeof srec);
+        srec.name[sizeof srec.name - 1] = 0;
+        int tail_zero = 1;
+        for (size_t i = sizeof srec; i < sizeof buf; i++)
+            if (buf[i] != 0) tail_zero = 0;
+        printf("record %u: %s, stock %u (%ld bytes), tail zero: %s\n", srec.id, srec.name, srec.stock, sn,
+               tail_zero ? "yes" : "no");
+        name_close(scoid);
+        return 0;
+    }
     memset(&m, 0, sizeof m);
     if (argc == 3 && strcmp(argv[1], "get") == 0) {
         m.req.type = CAT_GET;
--- a/tests/target/s02_reply_size.sh
+++ b/tests/target/s02_reply_size.sh
@@ -0,0 +1,9 @@
+# SPDX-License-Identifier: MIT
+# s02_reply_size: the reply is sized from the client's reply buffer, not from its request: a small request with a
+# larger separate reply buffer gets the whole record, then zeros.
+cd "$(dirname "$0")" || exit 1
+. ./lib.sh
+start_server
+expect "record 1, separate 64-byte reply buffer" "$(./cat_client getsep 1)" "record 1: bolt M6, stock 12 (24 bytes), tail zero: yes"
+expect "record 3, separate 64-byte reply buffer" "$(./cat_client getsep 3)" "record 3: washer 6 mm, stock 250 (24 bytes), tail zero: yes"
+finish S02
```

### On the server

Apply it to your copy, build, and run the new test twice:

```bash
patch -p1 < run/AC002-test.patch
./build.sh
./test.sh . s02_reply_size
./test.sh . s02_reply_size
```

It passes both times:

```text
== s02_reply_size ==
  ok:   record 1, separate 64-byte reply buffer: record 1: bolt M6, stock 12 (24 bytes), tail zero: yes
  ok:   record 3, separate 64-byte reply buffer: record 3: washer 6 mm, stock 250 (24 bytes), tail zero: yes
S02 PASS
  PASS  s02_reply_size
ALL PASS
```

### On the defect

`work/AC002` still holds the server with AC002 in it, from step 3. Apply the test there too, build, and run it
twice:

```bash
patch -d work/AC002 -p1 < run/AC002-test.patch
./build.sh work/AC002
./test.sh work/AC002 s02_reply_size
./test.sh work/AC002 s02_reply_size
```

It fails both times:

```text
== s02_reply_size ==
  FAIL: record 1, separate 64-byte reply buffer
        got:    record 1: ???????????????, stock 12 (24 bytes), tail zero: no
        wanted: record 1: bolt M6, stock 12 (24 bytes), tail zero: yes
  FAIL: record 3, separate 64-byte reply buffer
        got:    record 3: ???????????????, stock 250 (24 bytes), tail zero: no
        wanted: record 3: washer 6 mm, stock 250 (24 bytes), tail zero: yes
S02 FAIL
  FAIL  s02_reply_size
SOME FAILED
```

The record's id and stock are right and its name is not (`test.sh` shows each byte it can't print as `?`), and
`tail zero: no` says the bytes after the record are not zero. That is the 8-byte reply of step 4: the record's `id`
and `stock`, not the record and zeros the README promises. Two passes on the server and two failures with the defect
are what Saboteur's harness asked of this test before it kept it, and what your runs show.

---

## Clean up, and what's next
Duration: 2:00

### Clean up

* First, if you like, run every defect against your new test as well: `./try_defects.sh s02_reply_size`. Saboteur's
  run did not do that, so this page shows no result for it.
* Remove the work folders on the host: `rm -rf ~/catalog/work`.
* Stop the virtual machine with **Ctrl-A** then **X** in its console, or with `mkqnximage --stop` in `~/qnx-vm`.

### What's next

* Try a test of your own for a gap your new test leaves, starting from the README's sentence the defect breaks: the
  run's report, `report/REPORT.md` in
  [Saboteur's run](https://github.com/Anshul-bajaj17/saboteur/tree/main/codelab3), quotes the sentence each
  confirmed AI gap breaks. The six other confirmed gaps each have a confirmed regression test there to compare with.
* Use the idea on your own code: write the defect you fear, by hand, and see whether your tests kill it.
* Language models have been used to write defects for testing before; Saboteur's
  [notes on prior art](https://github.com/Anshul-bajaj17/saboteur/blob/main/notes/prior-art.md) list the work it
  builds on.

### Licence

The code in this codelab is © 2026 Anshul Bajaj, under the MIT licence: each source file and script carries an
`SPDX-License-Identifier: MIT` line, and the README and the patches you download are under the same licence. The six
AI defects and AC002's regression test were written by `claude-sonnet-5-5`, and the reviews, refutations and final
reviews in Saboteur's records by `claude-opus-5-5`, in Saboteur's run on this code; the phrases marked `[reworded]`
in those records are ours.
