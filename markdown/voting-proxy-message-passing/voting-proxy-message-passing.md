id: voting-proxy-message-passing
title: Build a 2-of-3 Voting Proxy with QNX Message Passing
summary: Put three replicas of a small service behind a proxy that sends every request to all three, answers as soon as two agree, and keeps answering when one of them dies.
categories: System Programming
tags: intermediate
platforms: QEMU
published: YYYY-MM-DD
featured: false
status: draft
authors: Anshul Bajaj
feedback_link: https://github.com/qnx/codelabs/issues

# Build a 2-of-3 Voting Proxy with QNX Message Passing

## Overview
Duration: 3:00

A service that runs as one process gives a wrong answer when its memory is
corrupted, and no answer at all when it dies or hangs. In this codelab you
put three replicas of a small service behind a proxy. The proxy sends every
request to all three and answers with what two of them agree on. At the
end you kill a replica while a client is busy, and every answer still comes
back right:

```text
#9 replied 8 (replicas 0 and 1 agreed)
replica 1 is out: pid 2416681 was killed by signal 15
#10 replied 9 (replicas 0 and 2 agreed)
```

### What you'll build

![The client, the proxy and three replicas. Inside the proxy, the voter (its main thread) hands each request to three worker threads, and each worker sends it to its own replica. The workers, a timer and the process manager tell the voter what happened with pulses.](voting-proxy-system.svg)

The service is a counter: a request adds an amount to a total, and the reply
is the new total. You build the proxy in four steps, and each one builds and
runs:

1. A replica, and a client that checks every total it gets.
2. A proxy that starts three replicas, sends each request to all three and
   votes.
3. A worker thread for each replica, a deadline for each request, and a reply
   to the client as soon as two replicas agree.
4. Death notices, so that the proxy does not need a request to find out that
   a replica has died.

Then you kill a replica and watch the answers.

### What you'll learn

How our programs use:

* [`name_attach()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/n/name_attach.html) and [`name_open()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/n/name_open.html) to find each
  other by name;
* [`MsgSend()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgsend.html), [`MsgReceive()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreceive.html) and
  [`MsgReply()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreply.html) to send requests and answer them;
* pulses and a timer, to wait for several things at once, a deadline among
  them;
* [`procmgr_event_notify()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/procmgr_event_notify.html), to hear of a process's
  death.

The functions this codelab is about link to their pages in the QNX 8.0
documentation: read them there for what each function does, and for every
case the code here does not need.

### Where this comes from

This is a cut-down version of [Trimaran](https://github.com/Anshul-bajaj17/trimaran), a 2-of-3 voting proxy for
QNX 8.0. Trimaran also brings a replica back by copying the state of a healthy
one into a new one, can hand its replicas over to a proxy that is started
again after a crash (its `-k` option), runs under a security policy, and comes
with a viewer for its demos. This codelab leaves all of that out.

### What you'll need

* A host with QNX SDP 8.0 installed. A non-commercial licence is free: see
  [Get a non-commercial QNX licence](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/).
* A QNX 8.0 x86_64 target that you can log in to as root over ssh. The next
  page builds one with `mkqnximage` and QEMU.
* Some C, threads included.

This codelab was tested with QNX SDP 8.0 on an Ubuntu 24.04 host (under WSL 2),
with a QEMU target built by `mkqnximage` as the next page shows.

---

## Set up your host and target
Duration: 6:00

### The host terminal

Open a terminal on your host. This is your **host terminal**: you build
everything in it. Set up the SDP's environment in it, changing the path if
your SDP is installed somewhere else:

```bash
source ~/qnx800/qnxsdp-env.sh
```

If you don't have an ssh key yet, make one, and press Enter at each question:

```bash
ssh-keygen -t ed25519
```

### The target

Any QNX 8.0 x86_64 target that you can log in to as root over ssh will do.
To make one, build a QEMU virtual machine with [`mkqnximage`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/m/mkqnximage.html).
QEMU and the network bridge the virtual machine uses must be set up first:
the [mkqnximage](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/m/mkqnximage.html) page lists what it needs, and the
[Install QEMU](https://qnx.github.io/codelabs/qsti-qemu-on-wsl/) step of the codelab on running the QSTI on QEMU
shows the commands. (This codelab was tested on a host where all of that had
been done before.)

Open a second terminal. It becomes the virtual machine's console, so leave it
running once the machine is up:

```bash
source ~/qnx800/qnxsdp-env.sh
mkdir -p ~/qnx-vm && cd ~/qnx-vm
mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/.ssh/id_ed25519.pub --run
```

When the console has stopped printing, go back to the host terminal and keep
the machine's address in `VM`:

```bash
export VM=$(cd ~/qnx-vm && mkqnximage --getip)
echo $VM
```

If `echo $VM` prints no address, the host's virtual network (libvirt's
`default` network, on the bridge `virbr0`) is down, as it can be after the
host restarts. Stop the machine with **Ctrl-A** then **X** in its console, and
start the network with `sudo virsh net-start default` (if that says `virbr0`
is already in use, run `sudo ip link delete virbr0` first). Then start the
machine again with `mkqnximage --run` in its console, with the same options
as above:
`mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/.ssh/id_ed25519.pub --run`.
Then run the two lines above again.

Log in once to check. The first time, ssh asks whether to trust the machine's
host key: answer `yes`.

```bash
ssh root@$VM uname -a
```

### A folder for the code

In the host terminal, make a folder for the code and go there:

```bash
mkdir -p ~/voting && cd ~/voting
```

Create `build.sh` in it:

```bash
#!/bin/sh
# SPDX-FileCopyrightText: 2026 Anshul Bajaj
# SPDX-License-Identifier: MIT
#
# build.sh: builds every program in this folder for QNX 8.0 on x86_64 and
# copies them to root's home on the target whose address is in $VM.
set -e
: "${VM:?set VM to the address of your QNX target first}"
progs=
for src in *.c; do
    qcc -Vgcc_ntox86_64 -Wall -Wextra -O2 -o "${src%.c}" "$src"
    progs="$progs ${src%.c}"
done
echo "built:$progs"
# If the copy fails, try again for a few seconds before giving up.
for try in 1 2 3 4 5; do
    if scp -q $progs "root@$VM:" 2>/dev/null; then
        echo "copied to $VM"
        exit 0
    fi
    sleep 1
done
scp -q $progs "root@$VM:"
```

and make it executable:

```bash
chmod +x build.sh
```

`build.sh` compiles each `.c` file in the folder with [`qcc`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/q/qcc.html) for QNX 8.0
on x86_64, and copies the programs to root's home directory on the target,
trying again for a few seconds if the copy fails. Run it after every change
in this codelab.

### Two target terminals

Open two more terminals and log in to the target in each, with the address
that `echo $VM` printed:

```bash
ssh root@<address>
```

We call them **target 1** and **target 2**. You run the programs in them,
from root's home directory, where `build.sh` puts them.

---

## Step 1: a replica and a client
Duration: 10:00

The service keeps a total. A request asks it to add an amount, and the reply
is the new total; an amount of 0 only reads it. The replicas and the client
share the message formats and the names in `vote.h`. In the host terminal,
create it in `~/voting`:

```c
/* SPDX-FileCopyrightText: 2026 Anshul Bajaj
 * SPDX-License-Identifier: MIT
 *
 * vote.h: what the client, the proxy and the replicas agree on.
 */
#ifndef VOTE_H
#define VOTE_H

#include <stdint.h>
#include <sys/iomsg.h>

#define PROXY_NAME   "voting"        /* the name clients open */
#define REPLICA_NAME "voting.%d.r%d" /* the proxy's pid and the slot: "voting.4100.r0" */

/* Our one request. Its type lies above _IO_MAX, clear of the I/O message types. */
#define MSG_ADD (_IO_MAX + 1)

struct add_req {
    uint16_t type;   /* MSG_ADD */
    uint16_t zero;   /* always 0 */
    int32_t amount;  /* added to the total; 0 only reads it */
};

struct add_reply {
    int64_t total;   /* the total after the addition */
};

#endif
```

`MSG_ADD` is the type of our one request. Our servers also receive messages
that are not ours, as you will see in the replica; `MSG_ADD` lies above
`_IO_MAX` so that it is never one of those types.

### The replica

Create `replica.c`:

```c
/* SPDX-FileCopyrightText: 2026 Anshul Bajaj
 * SPDX-License-Identifier: MIT
 *
 * replica.c: one replica of a small counting service.
 *
 *   replica <name> [flip | hang]
 *
 * Attaches <name>, keeps a total, and answers each MSG_ADD with the new
 * total. Two faults can be planted: "flip" flips a bit of the total at the
 * second request, as a memory upset might; "hang" never answers a request,
 * but goes on receiving.
 */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include "vote.h"

int main(int argc, char *argv[])
{
    const char *fault = argc > 2 ? argv[2] : "";
    int64_t total = 0;
    int requests = 0;

    if (argc < 2) {
        fprintf(stderr, "usage: replica <name> [flip | hang]\n");
        return 1;
    }
    signal(SIGINT, SIG_IGN); /* Ctrl-C is for the proxy, which stops its replicas itself */

    name_attach_t *att = name_attach(NULL, argv[1], 0);
    if (att == NULL) {
        fprintf(stderr, "replica: name_attach(%s): %s\n", argv[1], strerror(errno));
        return 1;
    }

    for (;;) {
        union {
            uint16_t type;
            struct _pulse pulse;
            struct add_req add;
        } msg;
        struct _msg_info info;
        rcvid_t rcvid = MsgReceive(att->chid, &msg, sizeof msg, &info);

        if (rcvid == -1) {
            fprintf(stderr, "replica: MsgReceive: %s\n", strerror(errno));
            return 1;
        }
        if (rcvid == 0) { /* a pulse */
            if (msg.pulse.code == _PULSE_CODE_DISCONNECT) {
                ConnectDetach(msg.pulse.scoid); /* a client has gone: let its connection go */
            } else if (msg.pulse.code == _PULSE_CODE_UNBLOCK) {
                MsgError((rcvid_t)msg.pulse.value.sival_long, EINTR); /* a client wants to stop waiting: let it */
            }
            continue;
        }
        if (msg.type == _IO_CONNECT) { /* a client's name_open(): accept it */
            MsgReply(rcvid, EOK, NULL, 0);
            continue;
        }
        if (msg.type != MSG_ADD || info.msglen < (ssize_t)sizeof msg.add) {
            MsgError(rcvid, ENOSYS);
            continue;
        }

        if (strcmp(fault, "hang") == 0) {
            continue; /* never answers */
        }
        requests++;
        if (strcmp(fault, "flip") == 0 && requests == 2) {
            total ^= 4; /* bit 2 of the total flips */
        }
        total += msg.add.amount;

        struct add_reply reply = { total };
        MsgReply(rcvid, EOK, &reply, sizeof reply);
    }
}
```

What it does:

* It attaches the name given on its command line with
  [`name_attach()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/n/name_attach.html), and receives on the channel that comes back
  in `att->chid`.
* Its loop takes the next message with [`MsgReceive()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreceive.html). It
  treats a return value of 0 as a [pulse](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/_pulse.html), and any other value as the
  `rcvid` of a message to answer.
* For a `_PULSE_CODE_DISCONNECT` pulse it lets the client's connection go with
  [`ConnectDetach()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/connectdetach.html). For a `_PULSE_CODE_UNBLOCK` pulse it
  answers the message whose `rcvid` is the pulse's value with `EINTR`, from
  [`MsgError()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgerror.html): that is what lets you stop, with Ctrl-C, a client
  that waits on a replica that does not answer. The example on the
  [`name_attach()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/n/name_attach.html) page receives both pulses, and the
  [`_pulse`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/_pulse.html) page says what the value of `_PULSE_CODE_UNBLOCK` holds.
* It replies `EOK` to an `_IO_CONNECT` message.
* For `MSG_ADD` it adds the amount and answers with
  [`MsgReply()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreply.html). Any other message gets an error from
  [`MsgError()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgerror.html).
* Two faults can be planted from the command line. `flip` flips bit 2 of the
  total at the replica's second request, as a memory upset might; `hang`
  never answers a request, but goes on receiving.
* It ignores `SIGINT`. From step 2 on, Ctrl-C is for the proxy, which stops
  its replicas itself.

### The client

Create `client.c`:

```c
/* SPDX-FileCopyrightText: 2026 Anshul Bajaj
 * SPDX-License-Identifier: MIT
 *
 * client.c: asks a counting service to add 1, again and again, and checks
 * every total it gets back.
 *
 *   client [-n count] [-p pause_ms] [name]      name: "voting" if not given
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include "vote.h"

/* Sends one MSG_ADD. Returns 0 and the new total, or -1 with errno set. */
static int add(int coid, int32_t amount, int64_t *total)
{
    struct add_req req = { MSG_ADD, 0, amount };
    struct add_reply reply;

    if (MsgSend(coid, &req, sizeof req, &reply, sizeof reply) == -1) {
        return -1;
    }
    *total = reply.total;
    return 0;
}

int main(int argc, char *argv[])
{
    int count = 5, pause_ms = 0, wrong = 0, opt;

    while ((opt = getopt(argc, argv, "n:p:")) != -1) {
        switch (opt) {
        case 'n': count = atoi(optarg); break;
        case 'p': pause_ms = atoi(optarg); break;
        default:
            fprintf(stderr, "usage: client [-n count] [-p pause_ms] [name]\n");
            return 1;
        }
    }
    const char *name = optind < argc ? argv[optind] : PROXY_NAME;
    setvbuf(stdout, NULL, _IOLBF, 0);

    int coid = name_open(name, 0);
    if (coid == -1) {
        fprintf(stderr, "client: name_open(%s): %s\n", name, strerror(errno));
        return 1;
    }

    int64_t total;
    if (add(coid, 0, &total) == -1) {
        printf("no answer: %s\n", strerror(errno));
        return 1;
    }
    printf("total starts at %lld\n", (long long)total);

    for (int i = 1; i <= count; i++) {
        int64_t expected = total + 1;

        if (add(coid, 1, &total) == -1) {
            printf("#%d no answer: %s\n", i, strerror(errno));
            return 1;
        }
        if (total != expected) {
            wrong++;
        }
        printf("#%d total %lld %s\n", i, (long long)total, total == expected ? "ok" : "WRONG");
        if (pause_ms > 0) {
            usleep((useconds_t)pause_ms * 1000);
        }
    }
    printf("%d answers, %d wrong\n", count, wrong);
    name_close(coid);
    return 0;
}
```

The client connects to a name with [`name_open()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/n/name_open.html), `"voting"`
unless you give another. `add()` sends one request with
[`MsgSend()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgsend.html) and gets the reply in `reply`. The first request
reads the total. Each one after it adds 1, and the client checks that the
total it gets back is one more than the total before. It prints `ok` or
`WRONG` for each, and counts the wrong ones.

### The QNX calls in this step

* QNX's [`name_attach()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/n/name_attach.html) page says that it puts the name in the
  pathname space under `/dev/name/local`, and that when you pass `NULL` for the
  dispatch structure, as the replica does, it creates the channel too, with
  flags set that bring pulses you have to handle.
* QNX's [`MsgReceive()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreceive.html) page says that it waits for a message or
  a pulse on a channel, and that the thread is RECEIVE-blocked until one
  arrives. It returns a receive ID (`rcvid`) for a message, which you answer
  with it, and 0 for a pulse, which you must not reply to.
* QNX's [`MsgReply()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreply.html) page says that it answers the thread that
  `rcvid` names, whose `MsgSend()` then returns the status you pass. You may
  reply in any order and only once to each message, but every message must
  get its reply in the end, for its sender to go on.
* QNX's [`MsgError()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgerror.html) page says that it unblocks the client's
  `MsgSend()` without passing any data, and that for most errors the
  `MsgSend()` then returns -1 with `errno` set to the error you give.
* QNX's [`ConnectDetach()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/connectdetach.html) page says that it detaches the
  connection that `coid` names.
* QNX's [`_pulse`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/_pulse.html) page says that a pulse is a fixed-size, nonblocking
  message with a small payload: a code and a value. The negative codes are the
  OS's own; for `_PULSE_CODE_UNBLOCK` the value is the `rcvid` of the blocked
  message.
* QNX's [`name_open()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/n/name_open.html) page says that it opens a name to connect
  to the server that registered it, and warns that another process could have
  registered that name first.
* QNX's [`MsgSend()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgsend.html) page says that the sending thread is blocked
  until its reply comes. If a thread of the server is RECEIVE-blocked on the
  channel, the message is passed at once and the sender is REPLY-blocked;
  otherwise the sender is SEND-blocked in a queue until the server receives.

### Build and run

In the host terminal:

```bash
./build.sh
```

In **target 1**, start two replicas by hand, the second with the `flip`
fault:

```bash
./replica voting.r0 &
./replica voting.r1 flip &
```

Still in target 1, run the client against each of them:

```bash
./client -n 3 voting.r0
./client -n 3 voting.r1
```

```text
total starts at 0
#1 total 1 ok
#2 total 2 ok
#3 total 3 ok
3 answers, 0 wrong
total starts at 0
#1 total 5 WRONG
#2 total 6 ok
#3 total 7 ok
3 answers, 1 wrong
```

The replica with the `flip` fault answered 5 where 1 was right, and every
total after that is off by 4 as well; the client sees only the jump, because
it checks each total against the one before. No single replica can tell you
that it is wrong. Stop both replicas:

```bash
kill %1 %2
```

---

## Step 2: a proxy that votes
Duration: 9:00

The proxy attaches the name `"voting"`, so the client of step 1 talks to it
without a change. It starts three replicas, sends each request to all three,
and answers with what two of them agree on.

Create `proxy.c`:

```c
/* SPDX-FileCopyrightText: 2026 Anshul Bajaj
 * SPDX-License-Identifier: MIT
 *
 * proxy.c: a 2-of-3 voting proxy. It starts three replicas of the counting
 * service, sends each request to them one after another, and answers with
 * what two of them agree on.
 *
 *   proxy [-f slot:fault]...        for example: proxy -f 1:flip
 */
#include <errno.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/wait.h>
#include "vote.h"

#define SLOTS     3
#define CODE_QUIT (_PULSE_CODE_MINAVAIL + 0) /* our pulse for Ctrl-C and SIGTERM */

struct slot {
    int id;
    pid_t pid;               /* the replica's process, 0 once it has been collected */
    int coid;                /* our connection to it */
    int in;                  /* 1 while it takes part in the vote */
    int answered;            /* it has answered the current request... */
    struct add_reply answer; /* ...with this */
};

static struct slot slots[SLOTS];

static struct {              /* the request being voted on */
    int active;
    unsigned seq;            /* numbers the requests: #1, #2, ... */
    rcvid_t rcvid;           /* the client that waits for the answer */
    int replied;             /* the client has its answer... */
    struct add_reply answer; /* ...and this is it */
} cur;

static int self;             /* our connection to our own channel, for pulses */
extern char **environ;

static void out(struct slot *s, const char *why)
{
    s->in = 0;
    printf("replica %d is out: %s\n", s->id, why);
}

static int count_in(void)
{
    int n = 0;

    for (int i = 0; i < SLOTS; i++) {
        n += slots[i].in;
    }
    return n;
}

/*
 * Votes on the answers in so far. Replies as soon as two replicas agree,
 * takes out a replica whose answer differs from the reply, and ends the
 * request once every replica still in the vote has answered.
 */
static void vote(void)
{
    char why[64];

    for (int i = 0; i < SLOTS && !cur.replied; i++) {
        for (int j = i + 1; j < SLOTS && !cur.replied; j++) {
            struct slot *a = &slots[i], *b = &slots[j];

            if (a->in && b->in && a->answered && b->answered && a->answer.total == b->answer.total) {
                cur.replied = 1;
                cur.answer = a->answer;
                MsgReply(cur.rcvid, EOK, &cur.answer, sizeof cur.answer);
                printf("#%u replied %lld (replicas %d and %d agreed)\n", cur.seq,
                       (long long)cur.answer.total, a->id, b->id);
            }
        }
    }
    for (int i = 0; i < SLOTS; i++) {
        struct slot *s = &slots[i];

        if (cur.replied && s->in && s->answered && s->answer.total != cur.answer.total) {
            snprintf(why, sizeof why, "it answered %lld", (long long)s->answer.total);
            out(s, why);
        }
    }
    for (int i = 0; i < SLOTS; i++) {
        if (slots[i].in && !slots[i].answered) {
            return; /* still waiting for this one */
        }
    }
    if (!cur.replied) {
        MsgError(cur.rcvid, EIO);
        printf("#%u no answer: no two replicas agree\n", cur.seq);
    }
    cur.active = 0;
}

/* Starts the replica of slot s and connects to it. */
static void start_replica(struct slot *s, char *fault)
{
    char name[48];
    char *args[] = { "./replica", name, fault, NULL };

    snprintf(name, sizeof name, REPLICA_NAME, getpid(), s->id);
    int rc = posix_spawn(&s->pid, args[0], NULL, NULL, args, environ);
    if (rc != 0) {
        fprintf(stderr, "proxy: cannot start %s: %s\n", args[0], strerror(rc));
        return;
    }
    for (int tries = 0; tries < 200; tries++) { /* give it 2 seconds to attach its name */
        s->coid = name_open(name, 0);
        if (s->coid != -1) {
            s->in = 1;
            printf("replica %d is pid %d\n", s->id, s->pid);
            return;
        }
        usleep(10000);
    }
    fprintf(stderr, "proxy: replica %d did not attach %s\n", s->id, name);
}

static void stop_replicas(void)
{
    for (int i = 0; i < SLOTS; i++) {
        if (slots[i].pid > 0) {
            kill(slots[i].pid, SIGTERM);
        }
    }
    for (int i = 0; i < SLOTS; i++) {
        if (slots[i].pid > 0) {
            waitpid(slots[i].pid, NULL, 0);
        }
    }
}

static void on_signal(int signo)
{
    (void)signo;
    MsgSendPulse(self, -1, CODE_QUIT, 0);
}

/* Sends the request to each replica in turn, then votes. */
static void serve(rcvid_t rcvid, const struct add_req *req)
{
    cur.seq++;
    if (count_in() < 2) {
        MsgError(rcvid, EIO);
        printf("#%u refused: fewer than two replicas left\n", cur.seq);
        return;
    }
    cur.active = 1;
    cur.rcvid = rcvid;
    cur.replied = 0;
    for (int i = 0; i < SLOTS; i++) {
        struct slot *s = &slots[i];

        s->answered = 0;
        if (s->in) {
            if (MsgSend(s->coid, req, sizeof *req, &s->answer, sizeof s->answer) == -1) {
                out(s, "a request to it failed");
            } else {
                s->answered = 1;
            }
        }
    }
    vote();
}

int main(int argc, char *argv[])
{
    char *faults[SLOTS] = { NULL, NULL, NULL };
    char fault[16];
    int opt, slot;

    while ((opt = getopt(argc, argv, "f:")) != -1) {
        if (opt == 'f' && sscanf(optarg, "%d:%15s", &slot, fault) == 2 && slot >= 0 && slot < SLOTS) {
            faults[slot] = strdup(fault);
        } else {
            fprintf(stderr, "usage: proxy [-f slot:fault]...\n");
            return 1;
        }
    }
    setvbuf(stdout, NULL, _IOLBF, 0);

    name_attach_t *att = name_attach(NULL, PROXY_NAME, 0);
    if (att == NULL) {
        fprintf(stderr, "proxy: name_attach(%s): %s\n", PROXY_NAME, strerror(errno));
        return 1;
    }
    self = ConnectAttach(0, 0, att->chid, _NTO_SIDE_CHANNEL, 0);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    for (int i = 0; i < SLOTS; i++) {
        slots[i].id = i;
        start_replica(&slots[i], faults[i]);
    }
    printf("proxy: serving \"%s\"\n", PROXY_NAME);

    for (int running = 1; running;) {
        union {
            uint16_t type;
            struct _pulse pulse;
            struct add_req add;
        } msg;
        struct _msg_info info;
        rcvid_t rcvid = MsgReceive(att->chid, &msg, sizeof msg, &info);

        if (rcvid == -1) {
            if (errno == EINTR) {
                continue;
            }
            fprintf(stderr, "proxy: MsgReceive: %s\n", strerror(errno));
            break;
        }
        if (rcvid == 0) { /* a pulse */
            if (msg.pulse.code == CODE_QUIT) {
                running = 0;
            } else if (msg.pulse.code == _PULSE_CODE_DISCONNECT) {
                ConnectDetach(msg.pulse.scoid);
            }
            continue;
        }
        if (msg.type == _IO_CONNECT) {
            MsgReply(rcvid, EOK, NULL, 0);
            continue;
        }
        if (msg.type != MSG_ADD || info.msglen < (ssize_t)sizeof msg.add) {
            MsgError(rcvid, ENOSYS);
            continue;
        }
        serve(rcvid, &msg.add);
    }
    stop_replicas();
    printf("proxy: stopped\n");
    return 0;
}
```

How it works:

* **Starting the replicas.** `start_replica()` runs `./replica` with
  [`posix_spawn()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/posix_spawn.html), naming it `voting.<pid>.r<slot>` with the
  proxy's own pid, and passes it the fault for its slot, if `-f` gave one.
  Then it tries [`name_open()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/n/name_open.html) on that name every 10 ms, for up to
  two seconds, until the replica has attached it. The pid in the names keeps
  the replicas of two proxies apart.
* **Sending and voting.** `serve()` sends the request to each replica in the
  vote with [`MsgSend()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgsend.html), one after another, and then calls
  `vote()`. `vote()` answers the client with [`MsgReply()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreply.html) as soon
  as it finds two replicas that agree, and takes out a replica whose answer
  differs from that reply. When every replica still in the vote has answered
  and no two agree, the client gets `EIO` from [`MsgError()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgerror.html).
* **Pulses to itself.** The proxy connects to its own channel with
  [`ConnectAttach()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/connectattach.html). On `SIGINT` or `SIGTERM` the signal
  handler sends a `CODE_QUIT` pulse over that connection with
  [`MsgSendPulse()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgsendpulse.html); the loop sees it, and the proxy stops
  its replicas, collects them with [`waitpid()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/w/waitpid.html) and exits.
* `vote()` is written so that it can be called before every answer is in. It
  returns while a replica in the vote has yet to answer, and it ends the
  request (`cur.active = 0`) when none has. Step 3 depends on that.

### The QNX calls in this step

* QNX's [`posix_spawn()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/posix_spawn.html) page says that it creates a new child
  process from an executable file.
* QNX's [`ConnectAttach()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/connectattach.html) page says that it connects the
  calling process to a channel, and returns a connection ID that any of its
  threads can send messages or pulses over. It recommends ORing
  `_NTO_SIDE_CHANNEL` into the index, as the proxy does, so that the ID is not
  one of the file descriptors' numbers.
* QNX's [`MsgSendPulse()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgsendpulse.html) page says that it sends a short,
  nonblocking message, a pulse, with an integer value, over a connection. The
  proxy's codes start at `_PULSE_CODE_MINAVAIL`, where the [`_pulse`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/_pulse.html)
  page says the codes for your own pulses begin.
* QNX's [`waitpid()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/w/waitpid.html) page says that it suspends the calling thread
  until status information from a terminated child process is available.

### Build and run

In the host terminal:

```bash
./build.sh
```

In **target 1**, start the proxy:

```bash
./proxy
```

```text
replica 0 is pid 2412569
replica 1 is pid 2412570
replica 2 is pid 2412571
proxy: serving "voting"
```

In **target 2**, run the client:

```bash
./client -n 3
```

Target 2 shows three `ok` totals, and target 1 shows how each request was
decided:

```text
#1 replied 0 (replicas 0 and 1 agreed)
#2 replied 1 (replicas 0 and 1 agreed)
#3 replied 2 (replicas 0 and 1 agreed)
#4 replied 3 (replicas 0 and 1 agreed)
```

Request #1 is the client's first one, which reads the total. Now stop the
proxy with **Ctrl-C** in target 1, and start it again with the `flip` fault
in replica 1:

```bash
./proxy -f 1:flip
```

In target 2:

```bash
./client -n 3
```

```text
total starts at 0
#1 total 1 ok
#2 total 2 ok
#3 total 3 ok
3 answers, 0 wrong
```

and in target 1:

```text
#1 replied 0 (replicas 0 and 1 agreed)
#2 replied 1 (replicas 0 and 2 agreed)
replica 1 is out: it answered 5
#3 replied 2 (replicas 0 and 2 agreed)
#4 replied 3 (replicas 0 and 2 agreed)
```

Replica 1 went wrong at its second request, was outvoted, and is out of the
vote from then on. Its wrong total never reached the client.

This proxy sends to its replicas one after another and waits for each answer
before it sends to the next. A replica that never answered would hold it
there, and the client with it. Stop the proxy with **Ctrl-C**: the next step
fixes that.

---

## Step 3: workers, a deadline and an early reply
Duration: 14:00

Now each replica gets a worker thread that does the sending, and the main
thread, the voter, waits for news from all of them at once. The news comes as
pulses on the proxy's own channel: `CODE_DONE` when a worker is back with an
answer, and `CODE_DEADLINE` from a timer when a request's time is up. The voter
calls `vote()` after every answer, so the client gets its reply as soon as two
replicas agree, and a replica that has not answered by the deadline is out.

This is the path of one request once this step is built, and where each
thread waits:

![One request's path. The client's MsgSend() reaches the voter, which is RECEIVE-blocked in MsgReceive(), and the client is REPLY-blocked until the voter replies. The voter gives the job to the workers. Each worker's MsgSend() reaches its replica, and the worker is REPLY-blocked until the replica's MsgReply(); then it sends the voter a CODE_DONE pulse. The voter, RECEIVE-blocked in MsgReceivePulse(), votes after each pulse and replies to the client when two answers agree.](voting-proxy-request.svg)

Replace `proxy.c` with this version. `out()`, `count_in()`, `vote()`,
`start_replica()`, `stop_replicas()` and `on_signal()` are as they were;
`serve()` is gone.

```c
/* SPDX-FileCopyrightText: 2026 Anshul Bajaj
 * SPDX-License-Identifier: MIT
 *
 * proxy.c: a 2-of-3 voting proxy. It starts three replicas of the counting
 * service and gives each a worker thread that sends it the requests. The
 * voter (the main thread) hears from the workers and from a timer through
 * pulses: it answers the client as soon as two replicas agree, and takes out
 * a replica that answers differently or misses the deadline.
 *
 *   proxy [-t deadline_ms] [-f slot:fault]...      for example: proxy -f 2:hang
 */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/wait.h>
#include "vote.h"

#define SLOTS         3
#define CODE_QUIT     (_PULSE_CODE_MINAVAIL + 0) /* our pulse for Ctrl-C and SIGTERM */
#define CODE_DONE     (_PULSE_CODE_MINAVAIL + 1) /* a worker is back; the value is its slot */
#define CODE_DEADLINE (_PULSE_CODE_MINAVAIL + 2) /* the request timer has fired */

struct slot {
    int id;
    pid_t pid;               /* the replica's process, 0 once it has been collected */
    int coid;                /* our connection to it */
    int in;                  /* 1 while it takes part in the vote */
    int answered;            /* it has answered the current request... */
    struct add_reply answer; /* ...with this */

    /* The worker, and what it shares with the voter under the mutex: */
    pthread_t thread;
    pthread_cond_t wake;     /* signalled when there is a job */
    unsigned job;            /* seq of the request to send */
    struct add_req req;      /* the request itself */
    unsigned done;           /* seq of the last request it sent */
    int err;                 /* 0, or the errno of that send */
    struct add_reply result; /* the answer to that send */
};

static struct slot slots[SLOTS];
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;

static struct {              /* the request being voted on */
    int active;
    unsigned seq;            /* numbers the requests: #1, #2, ... */
    rcvid_t rcvid;           /* the client that waits for the answer */
    int replied;             /* the client has its answer... */
    struct add_reply answer; /* ...and this is it */
    uint64_t deadline;       /* when the replicas must have answered (CLOCK_MONOTONIC, ns) */
} cur;

static int self;             /* our connection to our own channel, for pulses */
static timer_t timer;        /* fires CODE_DEADLINE */
static int deadline_ms = 1000;
extern char **environ;

static void out(struct slot *s, const char *why)
{
    s->in = 0;
    printf("replica %d is out: %s\n", s->id, why);
}

static int count_in(void)
{
    int n = 0;

    for (int i = 0; i < SLOTS; i++) {
        n += slots[i].in;
    }
    return n;
}

/*
 * Votes on the answers in so far. Replies as soon as two replicas agree,
 * takes out a replica whose answer differs from the reply, and ends the
 * request once every replica still in the vote has answered.
 */
static void vote(void)
{
    char why[64];

    for (int i = 0; i < SLOTS && !cur.replied; i++) {
        for (int j = i + 1; j < SLOTS && !cur.replied; j++) {
            struct slot *a = &slots[i], *b = &slots[j];

            if (a->in && b->in && a->answered && b->answered && a->answer.total == b->answer.total) {
                cur.replied = 1;
                cur.answer = a->answer;
                MsgReply(cur.rcvid, EOK, &cur.answer, sizeof cur.answer);
                printf("#%u replied %lld (replicas %d and %d agreed)\n", cur.seq,
                       (long long)cur.answer.total, a->id, b->id);
            }
        }
    }
    for (int i = 0; i < SLOTS; i++) {
        struct slot *s = &slots[i];

        if (cur.replied && s->in && s->answered && s->answer.total != cur.answer.total) {
            snprintf(why, sizeof why, "it answered %lld", (long long)s->answer.total);
            out(s, why);
        }
    }
    for (int i = 0; i < SLOTS; i++) {
        if (slots[i].in && !slots[i].answered) {
            return; /* still waiting for this one */
        }
    }
    if (!cur.replied) {
        MsgError(cur.rcvid, EIO);
        printf("#%u no answer: no two replicas agree\n", cur.seq);
    }
    cur.active = 0;
}

/* Starts the replica of slot s and connects to it. */
static void start_replica(struct slot *s, char *fault)
{
    char name[48];
    char *args[] = { "./replica", name, fault, NULL };

    snprintf(name, sizeof name, REPLICA_NAME, getpid(), s->id);
    int rc = posix_spawn(&s->pid, args[0], NULL, NULL, args, environ);
    if (rc != 0) {
        fprintf(stderr, "proxy: cannot start %s: %s\n", args[0], strerror(rc));
        return;
    }
    for (int tries = 0; tries < 200; tries++) { /* give it 2 seconds to attach its name */
        s->coid = name_open(name, 0);
        if (s->coid != -1) {
            s->in = 1;
            printf("replica %d is pid %d\n", s->id, s->pid);
            return;
        }
        usleep(10000);
    }
    fprintf(stderr, "proxy: replica %d did not attach %s\n", s->id, name);
}

static void stop_replicas(void)
{
    for (int i = 0; i < SLOTS; i++) {
        if (slots[i].pid > 0) {
            kill(slots[i].pid, SIGTERM);
        }
    }
    for (int i = 0; i < SLOTS; i++) {
        if (slots[i].pid > 0) {
            waitpid(slots[i].pid, NULL, 0);
        }
    }
}

static void on_signal(int signo)
{
    (void)signo;
    MsgSendPulse(self, -1, CODE_QUIT, 0);
}

/* A worker: sends each job to its replica and tells the voter with a pulse. */
static void *worker(void *arg)
{
    struct slot *s = arg;
    unsigned sent = 0;

    for (;;) {
        struct add_req req;
        struct add_reply result = { 0 };
        int err = 0;

        pthread_mutex_lock(&mutex);
        while (s->job == sent) {
            pthread_cond_wait(&s->wake, &mutex);
        }
        sent = s->job;
        req = s->req;
        pthread_mutex_unlock(&mutex);

        if (MsgSend(s->coid, &req, sizeof req, &result, sizeof result) == -1) {
            err = errno;
        }

        pthread_mutex_lock(&mutex);
        s->done = sent;
        s->err = err;
        s->result = result;
        pthread_mutex_unlock(&mutex);
        MsgSendPulse(self, -1, CODE_DONE, s->id);
    }
    return NULL;
}

static uint64_t now_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

/* Sets the timer to fire CODE_DEADLINE at the time when. */
static void arm_timer(uint64_t when)
{
    struct itimerspec its = { 0 };

    its.it_value.tv_sec = (time_t)(when / 1000000000u);
    its.it_value.tv_nsec = (long)(when % 1000000000u);
    timer_settime(timer, TIMER_ABSTIME, &its, NULL);
}

/* A new request: hand it to the worker of every replica in the vote. */
static void hand_out(rcvid_t rcvid, const struct add_req *req)
{
    cur.seq++;
    if (count_in() < 2) {
        MsgError(rcvid, EIO);
        printf("#%u refused: fewer than two replicas left\n", cur.seq);
        return;
    }
    cur.active = 1;
    cur.rcvid = rcvid;
    cur.replied = 0;
    cur.deadline = now_ns() + (uint64_t)deadline_ms * 1000000u;
    arm_timer(cur.deadline);

    pthread_mutex_lock(&mutex);
    for (int i = 0; i < SLOTS; i++) {
        struct slot *s = &slots[i];

        s->answered = 0;
        if (s->in) {
            s->req = *req;
            s->job = cur.seq;
            pthread_cond_signal(&s->wake);
        }
    }
    pthread_mutex_unlock(&mutex);
}

/* The worker of slot s is back from its replica. */
static void answer_in(struct slot *s)
{
    pthread_mutex_lock(&mutex);
    unsigned done = s->done;
    int err = s->err;
    struct add_reply result = s->result;
    pthread_mutex_unlock(&mutex);

    if (!cur.active || !s->in || done != cur.seq) {
        return; /* an answer to an earlier request: too late to count */
    }
    if (err != 0) {
        out(s, "a request to it failed");
    } else {
        s->answered = 1;
        s->answer = result;
    }
    vote();
}

/* The deadline has passed: a replica that has not answered is out. */
static void deadline_passed(void)
{
    for (int i = 0; i < SLOTS; i++) {
        if (slots[i].in && !slots[i].answered) {
            out(&slots[i], "it missed the deadline");
        }
    }
    if (!cur.replied) {
        MsgError(cur.rcvid, ETIMEDOUT);
        printf("#%u no answer by the deadline\n", cur.seq);
    }
    cur.active = 0;
}

/* Starts one worker per replica. The workers block every signal: Ctrl-C is for the voter. */
static void start_workers(void)
{
    sigset_t all, old;

    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, &old);
    for (int i = 0; i < SLOTS; i++) {
        pthread_cond_init(&slots[i].wake, NULL);
        if (slots[i].in) {
            pthread_create(&slots[i].thread, NULL, worker, &slots[i]);
        }
    }
    pthread_sigmask(SIG_SETMASK, &old, NULL);
}

int main(int argc, char *argv[])
{
    char *faults[SLOTS] = { NULL, NULL, NULL };
    char fault[16];
    int opt, slot;

    while ((opt = getopt(argc, argv, "t:f:")) != -1) {
        if (opt == 't' && atoi(optarg) > 0) {
            deadline_ms = atoi(optarg);
        } else if (opt == 'f' && sscanf(optarg, "%d:%15s", &slot, fault) == 2 && slot >= 0 && slot < SLOTS) {
            faults[slot] = strdup(fault);
        } else {
            fprintf(stderr, "usage: proxy [-t deadline_ms] [-f slot:fault]...\n");
            return 1;
        }
    }
    setvbuf(stdout, NULL, _IOLBF, 0);

    name_attach_t *att = name_attach(NULL, PROXY_NAME, 0);
    if (att == NULL) {
        fprintf(stderr, "proxy: name_attach(%s): %s\n", PROXY_NAME, strerror(errno));
        return 1;
    }
    self = ConnectAttach(0, 0, att->chid, _NTO_SIDE_CHANNEL, 0);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    for (int i = 0; i < SLOTS; i++) {
        slots[i].id = i;
        start_replica(&slots[i], faults[i]);
    }
    start_workers();

    struct sched_param param;
    struct sigevent ev;
    sched_getparam(0, &param); /* our pulses come at the proxy's own priority */
    SIGEV_PULSE_INIT(&ev, self, param.sched_priority, CODE_DEADLINE, 0);
    timer_create(CLOCK_MONOTONIC, &ev, &timer);

    printf("proxy: serving \"%s\", deadline %d ms\n", PROXY_NAME, deadline_ms);

    for (int running = 1; running;) {
        union {
            uint16_t type;
            struct _pulse pulse;
            struct add_req add;
        } msg;
        struct _msg_info info;
        rcvid_t rcvid;

        if (cur.active) {
            rcvid = MsgReceivePulse(att->chid, &msg, sizeof msg, NULL); /* the next request waits */
        } else {
            rcvid = MsgReceive(att->chid, &msg, sizeof msg, &info);
        }
        if (rcvid == -1) {
            if (errno == EINTR) {
                continue;
            }
            fprintf(stderr, "proxy: receive: %s\n", strerror(errno));
            break;
        }
        if (rcvid == 0) { /* a pulse */
            int value = msg.pulse.value.sival_int;

            switch (msg.pulse.code) {
            case CODE_QUIT:
                running = 0;
                break;
            case CODE_DONE:
                if (value >= 0 && value < SLOTS) {
                    answer_in(&slots[value]);
                }
                break;
            case CODE_DEADLINE:
                if (cur.active && now_ns() >= cur.deadline) {
                    deadline_passed();
                } else if (cur.active) {
                    arm_timer(cur.deadline); /* fired for an earlier request: set it again */
                }
                break;
            case _PULSE_CODE_DISCONNECT:
                ConnectDetach(msg.pulse.scoid);
                break;
            case _PULSE_CODE_UNBLOCK: /* a client wants to stop waiting */
                if (cur.active && !cur.replied && (rcvid_t)msg.pulse.value.sival_long == cur.rcvid) {
                    MsgError(cur.rcvid, EINTR);
                    printf("#%u no answer: the client stopped waiting\n", cur.seq);
                    cur.active = 0; /* answers to it that come later are dropped */
                }
                break;
            }
            continue;
        }
        if (msg.type == _IO_CONNECT) {
            MsgReply(rcvid, EOK, NULL, 0);
            continue;
        }
        if (msg.type != MSG_ADD || info.msglen < (ssize_t)sizeof msg.add) {
            MsgError(rcvid, ENOSYS);
            continue;
        }
        hand_out(rcvid, &msg.add);
    }
    if (cur.active && !cur.replied) {
        MsgError(cur.rcvid, ECANCELED);
    }
    stop_replicas();
    printf("proxy: stopped\n");
    return 0;
}
```

What is new:

* **Workers.** `start_workers()` starts one `worker()` thread for each replica.
  A worker waits on its condition variable for a job, sends it to its replica
  with [`MsgSend()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgsend.html), stores the result under the mutex, and tells the
  voter with [`MsgSendPulse()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgsendpulse.html): code `CODE_DONE`, with its slot
  as the value. The workers block every signal: Ctrl-C is for the voter.
* **Handing out.** `hand_out()` numbers the request, sets its deadline, arms
  the timer, and gives the request to the worker of each replica in the vote.
* **Waiting.** While a request is being voted on, the voter receives with
  [`MsgReceivePulse()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreceivepulse.html), for pulses only, so that it takes the
  next client's request only once this one is over.
* **Answers.** `answer_in()` takes the worker's result under the mutex. An
  answer to an earlier request is too late to count, and is dropped; a failed
  send takes the replica out (`a request to it failed`); anything else is the
  replica's answer, and `vote()` is called.
* **Early reply.** `vote()` has not changed, but it is now called after every
  answer: the client is answered when two replicas agree, and the third answer
  is checked when it comes.
* **The deadline.** In `main()`, the proxy fills a [`sigevent`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/s/sigevent.html) with
  [`SIGEV_PULSE_INIT()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/s/sigevent.html) for a `CODE_DEADLINE` pulse to its own
  channel, and makes a timer from it on `CLOCK_MONOTONIC` with
  [`timer_create()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timer_create.html). `arm_timer()` sets the timer to the request's deadline
  with [`timer_settime()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timer_settime.html) and `TIMER_ABSTIME`. When the pulse
  comes and the deadline has passed, `deadline_passed()` takes out every
  replica that has not answered, and answers the client with `ETIMEDOUT` if it
  has no answer yet. A pulse that comes before the deadline was set for an
  earlier request, and the timer is set again.
* **A client that stops waiting.** For a `_PULSE_CODE_UNBLOCK` pulse whose
  value is the `rcvid` of the client it has not answered yet, the voter
  answers that client with `EINTR` and ends the request; answers to it that
  come later are dropped, and the deadline no longer counts for it. So Ctrl-C
  stops a client at once, even while the proxy waits for hung replicas.
* `-t` sets the deadline in milliseconds; it is 1000 if you don't.

### The QNX calls in this step

* QNX's [`MsgReceivePulse()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreceivepulse.html) page says that it waits for a
  pulse on a channel, and that the thread is RECEIVE-blocked until one
  arrives.
* QNX's [`sigevent`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/s/sigevent.html) page says that the structure describes an
  event, that a `SIGEV_PULSE` event sends a pulse over the connection in
  `sigev_coid`, with the priority and code you choose, and that
  `SIGEV_PULSE_INIT()` fills one in.
* QNX's [`timer_create()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timer_create.html) page says that it creates a timer on
  the clock you give it, and that the timer stays disabled until
  `timer_settime()` arms it.
* QNX's [`timer_settime()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timer_settime.html) page says that it arms the timer
  with the expiry time in `it_value`. With `TIMER_ABSTIME` that time is a date
  on the timer's clock, and if the date has already passed, the expiry notice
  is delivered at once.

### Build and run

In the host terminal:

```bash
./build.sh
```

In **target 1**, start the proxy with replica 2 hung:

```bash
./proxy -f 2:hang
```

In **target 2**:

```bash
./client -n 3
```

Every total is right. The client's first answer comes at once, and then it
waits about a second, the deadline of its first request, for the next one.
Target 1 shows why:

```text
#1 replied 0 (replicas 0 and 1 agreed)
replica 2 is out: it missed the deadline
#2 replied 1 (replicas 0 and 1 agreed)
#3 replied 2 (replicas 0 and 1 agreed)
#4 replied 3 (replicas 0 and 1 agreed)
```

The proxy answered request #1 as soon as replicas 0 and 1 agreed, and then
waited for replica 2 until the deadline, which took it out. From then on two
replicas vote, and they must agree.

With two hung replicas there is no majority. Stop the proxy with **Ctrl-C**
and try it:

```bash
./proxy -f 1:hang -f 2:hang
```

In target 2:

```bash
./client -n 3
```

```text
no answer: Connection timed out
```

```text
replica 1 is out: it missed the deadline
replica 2 is out: it missed the deadline
#1 no answer by the deadline
```

The client got `ETIMEDOUT` when the deadline passed. With one replica left,
there is nothing to compare its answers with, so the proxy refuses later
requests with `EIO`. Stop the proxy with **Ctrl-C**.

---

## Step 4: hear when a replica dies
Duration: 8:00

So far the proxy hears about a replica only through requests: a replica that
dies stays in the vote until a request to it fails. In this step the proxy
asks for a pulse whenever a process dies, and then checks whether it was one
of its replicas. From now on, whichever comes first takes a dead replica out:
the death notice, or a request to it that fails.

Make five additions to `proxy.c`:

1. Below `#include <sys/neutrino.h>`, add:

    ```c
    #include <sys/procmgr.h>
    ```

2. Below the line that defines `CODE_DEADLINE`, add:

    ```c
    #define CODE_DEATH    (_PULSE_CODE_MINAVAIL + 3) /* a process has died */
    ```

3. Just above `int main(int argc, char *argv[])`, add this function, with a
   blank line after it:

    ```c
    /* A process has died. If it was one of our replicas, collect it and take it out. */
    static void reap(void)
    {
        for (int i = 0; i < SLOTS; i++) {
            struct slot *s = &slots[i];
            char why[64];
            int status;

            if (s->pid > 0 && waitpid(s->pid, &status, WNOHANG) == s->pid) {
                if (WIFSIGNALED(status)) {
                    snprintf(why, sizeof why, "pid %d was killed by signal %d", s->pid, WTERMSIG(status));
                } else {
                    snprintf(why, sizeof why, "pid %d exited with status %d", s->pid, WEXITSTATUS(status));
                }
                s->pid = 0;
                if (s->in) {
                    out(s, why);
                    if (cur.active) {
                        vote(); /* it may have been the one the request waited for */
                    }
                } else {
                    printf("replica %d: %s\n", s->id, why);
                }
            }
        }
    }
    ```

4. In `main()`, below the line `timer_create(CLOCK_MONOTONIC, &ev, &timer);`,
   add a blank line and then:

    ```c
        SIGEV_PULSE_INIT(&ev, self, param.sched_priority, CODE_DEATH, 0);
        if (MsgRegisterEvent(&ev, SYSMGR_COID) == -1
            || procmgr_event_notify(PROCMGR_EVENT_PROCESS_DEATH, &ev) == -1) {
            fprintf(stderr, "proxy: cannot ask for death notices: %s\n", strerror(errno));
            stop_replicas();
            return 1;
        }
    ```

5. In the `switch` in `main()`, just above `case _PULSE_CODE_DISCONNECT:`, add:

    ```c
                case CODE_DEATH:
                    reap();
                    break;
    ```

What they do:

* Addition 4 fills the `sigevent` again, this time for a `CODE_DEATH` pulse,
  registers it with [`MsgRegisterEvent()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgregisterevent.html) and
  `SYSMGR_COID`, and passes it to
  [`procmgr_event_notify()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/procmgr_event_notify.html) with
  `PROCMGR_EVENT_PROCESS_DEATH`. The pages of both functions explain these
  steps.
* On every `CODE_DEATH` pulse, `reap()` asks [`waitpid()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/w/waitpid.html) with
  `WNOHANG` about each of the three replicas. The proxy started them with
  `posix_spawn()`, so they are its children and it can collect them. A replica
  that has ended is collected and taken out. If a request was waiting for it,
  `vote()` runs, since that may end the request.
* A pulse for the death of any other process, such as a shell command in a
  target terminal, finds no replica that has ended, and changes nothing.

This is what happens when a replica dies:

![A replica dies. A shell command kills replica 1. The process manager sends the proxy a CODE_DEATH pulse, and the voter's reap() asks waitpid() with WNOHANG about each replica: replica 1 has ended, so it is collected and taken out of the vote. The next request goes to the workers of replicas 0 and 2 only, and the client gets its reply when those two agree. Replica 1 is not started again.](voting-proxy-replica-dies.svg)

### The QNX calls in this step

* QNX's [`MsgRegisterEvent()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgregisterevent.html) page says that it registers
  a `sigevent` with the kernel as a secure event, and replaces it with a
  handle that you can pass to any call that takes an event.
* QNX's [`procmgr_event_notify()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/procmgr_event_notify.html) page says that it
  asks the process manager to notify the caller of system-wide events, among
  them `PROCMGR_EVENT_PROCESS_DEATH` ("a process died"), and that the event
  must first be registered with `MsgRegisterEvent()` and `SYSMGR_COID`.
* QNX's [`waitpid()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/w/waitpid.html) page says that with `WNOHANG` it doesn't wait:
  it returns 0 if the child it asks about has no status available yet.

With the five additions, `proxy.c` is this. If your build fails, compare your
file with it, or replace yours with it:

```c
/* SPDX-FileCopyrightText: 2026 Anshul Bajaj
 * SPDX-License-Identifier: MIT
 *
 * proxy.c: a 2-of-3 voting proxy. It starts three replicas of the counting
 * service and gives each a worker thread that sends it the requests. The
 * voter (the main thread) hears from the workers and from a timer through
 * pulses: it answers the client as soon as two replicas agree, and takes out
 * a replica that answers differently or misses the deadline.
 *
 *   proxy [-t deadline_ms] [-f slot:fault]...      for example: proxy -f 2:hang
 */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <sys/wait.h>
#include "vote.h"

#define SLOTS         3
#define CODE_QUIT     (_PULSE_CODE_MINAVAIL + 0) /* our pulse for Ctrl-C and SIGTERM */
#define CODE_DONE     (_PULSE_CODE_MINAVAIL + 1) /* a worker is back; the value is its slot */
#define CODE_DEADLINE (_PULSE_CODE_MINAVAIL + 2) /* the request timer has fired */
#define CODE_DEATH    (_PULSE_CODE_MINAVAIL + 3) /* a process has died */

struct slot {
    int id;
    pid_t pid;               /* the replica's process, 0 once it has been collected */
    int coid;                /* our connection to it */
    int in;                  /* 1 while it takes part in the vote */
    int answered;            /* it has answered the current request... */
    struct add_reply answer; /* ...with this */

    /* The worker, and what it shares with the voter under the mutex: */
    pthread_t thread;
    pthread_cond_t wake;     /* signalled when there is a job */
    unsigned job;            /* seq of the request to send */
    struct add_req req;      /* the request itself */
    unsigned done;           /* seq of the last request it sent */
    int err;                 /* 0, or the errno of that send */
    struct add_reply result; /* the answer to that send */
};

static struct slot slots[SLOTS];
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;

static struct {              /* the request being voted on */
    int active;
    unsigned seq;            /* numbers the requests: #1, #2, ... */
    rcvid_t rcvid;           /* the client that waits for the answer */
    int replied;             /* the client has its answer... */
    struct add_reply answer; /* ...and this is it */
    uint64_t deadline;       /* when the replicas must have answered (CLOCK_MONOTONIC, ns) */
} cur;

static int self;             /* our connection to our own channel, for pulses */
static timer_t timer;        /* fires CODE_DEADLINE */
static int deadline_ms = 1000;
extern char **environ;

static void out(struct slot *s, const char *why)
{
    s->in = 0;
    printf("replica %d is out: %s\n", s->id, why);
}

static int count_in(void)
{
    int n = 0;

    for (int i = 0; i < SLOTS; i++) {
        n += slots[i].in;
    }
    return n;
}

/*
 * Votes on the answers in so far. Replies as soon as two replicas agree,
 * takes out a replica whose answer differs from the reply, and ends the
 * request once every replica still in the vote has answered.
 */
static void vote(void)
{
    char why[64];

    for (int i = 0; i < SLOTS && !cur.replied; i++) {
        for (int j = i + 1; j < SLOTS && !cur.replied; j++) {
            struct slot *a = &slots[i], *b = &slots[j];

            if (a->in && b->in && a->answered && b->answered && a->answer.total == b->answer.total) {
                cur.replied = 1;
                cur.answer = a->answer;
                MsgReply(cur.rcvid, EOK, &cur.answer, sizeof cur.answer);
                printf("#%u replied %lld (replicas %d and %d agreed)\n", cur.seq,
                       (long long)cur.answer.total, a->id, b->id);
            }
        }
    }
    for (int i = 0; i < SLOTS; i++) {
        struct slot *s = &slots[i];

        if (cur.replied && s->in && s->answered && s->answer.total != cur.answer.total) {
            snprintf(why, sizeof why, "it answered %lld", (long long)s->answer.total);
            out(s, why);
        }
    }
    for (int i = 0; i < SLOTS; i++) {
        if (slots[i].in && !slots[i].answered) {
            return; /* still waiting for this one */
        }
    }
    if (!cur.replied) {
        MsgError(cur.rcvid, EIO);
        printf("#%u no answer: no two replicas agree\n", cur.seq);
    }
    cur.active = 0;
}

/* Starts the replica of slot s and connects to it. */
static void start_replica(struct slot *s, char *fault)
{
    char name[48];
    char *args[] = { "./replica", name, fault, NULL };

    snprintf(name, sizeof name, REPLICA_NAME, getpid(), s->id);
    int rc = posix_spawn(&s->pid, args[0], NULL, NULL, args, environ);
    if (rc != 0) {
        fprintf(stderr, "proxy: cannot start %s: %s\n", args[0], strerror(rc));
        return;
    }
    for (int tries = 0; tries < 200; tries++) { /* give it 2 seconds to attach its name */
        s->coid = name_open(name, 0);
        if (s->coid != -1) {
            s->in = 1;
            printf("replica %d is pid %d\n", s->id, s->pid);
            return;
        }
        usleep(10000);
    }
    fprintf(stderr, "proxy: replica %d did not attach %s\n", s->id, name);
}

static void stop_replicas(void)
{
    for (int i = 0; i < SLOTS; i++) {
        if (slots[i].pid > 0) {
            kill(slots[i].pid, SIGTERM);
        }
    }
    for (int i = 0; i < SLOTS; i++) {
        if (slots[i].pid > 0) {
            waitpid(slots[i].pid, NULL, 0);
        }
    }
}

static void on_signal(int signo)
{
    (void)signo;
    MsgSendPulse(self, -1, CODE_QUIT, 0);
}

/* A worker: sends each job to its replica and tells the voter with a pulse. */
static void *worker(void *arg)
{
    struct slot *s = arg;
    unsigned sent = 0;

    for (;;) {
        struct add_req req;
        struct add_reply result = { 0 };
        int err = 0;

        pthread_mutex_lock(&mutex);
        while (s->job == sent) {
            pthread_cond_wait(&s->wake, &mutex);
        }
        sent = s->job;
        req = s->req;
        pthread_mutex_unlock(&mutex);

        if (MsgSend(s->coid, &req, sizeof req, &result, sizeof result) == -1) {
            err = errno;
        }

        pthread_mutex_lock(&mutex);
        s->done = sent;
        s->err = err;
        s->result = result;
        pthread_mutex_unlock(&mutex);
        MsgSendPulse(self, -1, CODE_DONE, s->id);
    }
    return NULL;
}

static uint64_t now_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

/* Sets the timer to fire CODE_DEADLINE at the time when. */
static void arm_timer(uint64_t when)
{
    struct itimerspec its = { 0 };

    its.it_value.tv_sec = (time_t)(when / 1000000000u);
    its.it_value.tv_nsec = (long)(when % 1000000000u);
    timer_settime(timer, TIMER_ABSTIME, &its, NULL);
}

/* A new request: hand it to the worker of every replica in the vote. */
static void hand_out(rcvid_t rcvid, const struct add_req *req)
{
    cur.seq++;
    if (count_in() < 2) {
        MsgError(rcvid, EIO);
        printf("#%u refused: fewer than two replicas left\n", cur.seq);
        return;
    }
    cur.active = 1;
    cur.rcvid = rcvid;
    cur.replied = 0;
    cur.deadline = now_ns() + (uint64_t)deadline_ms * 1000000u;
    arm_timer(cur.deadline);

    pthread_mutex_lock(&mutex);
    for (int i = 0; i < SLOTS; i++) {
        struct slot *s = &slots[i];

        s->answered = 0;
        if (s->in) {
            s->req = *req;
            s->job = cur.seq;
            pthread_cond_signal(&s->wake);
        }
    }
    pthread_mutex_unlock(&mutex);
}

/* The worker of slot s is back from its replica. */
static void answer_in(struct slot *s)
{
    pthread_mutex_lock(&mutex);
    unsigned done = s->done;
    int err = s->err;
    struct add_reply result = s->result;
    pthread_mutex_unlock(&mutex);

    if (!cur.active || !s->in || done != cur.seq) {
        return; /* an answer to an earlier request: too late to count */
    }
    if (err != 0) {
        out(s, "a request to it failed");
    } else {
        s->answered = 1;
        s->answer = result;
    }
    vote();
}

/* The deadline has passed: a replica that has not answered is out. */
static void deadline_passed(void)
{
    for (int i = 0; i < SLOTS; i++) {
        if (slots[i].in && !slots[i].answered) {
            out(&slots[i], "it missed the deadline");
        }
    }
    if (!cur.replied) {
        MsgError(cur.rcvid, ETIMEDOUT);
        printf("#%u no answer by the deadline\n", cur.seq);
    }
    cur.active = 0;
}

/* Starts one worker per replica. The workers block every signal: Ctrl-C is for the voter. */
static void start_workers(void)
{
    sigset_t all, old;

    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, &old);
    for (int i = 0; i < SLOTS; i++) {
        pthread_cond_init(&slots[i].wake, NULL);
        if (slots[i].in) {
            pthread_create(&slots[i].thread, NULL, worker, &slots[i]);
        }
    }
    pthread_sigmask(SIG_SETMASK, &old, NULL);
}

/* A process has died. If it was one of our replicas, collect it and take it out. */
static void reap(void)
{
    for (int i = 0; i < SLOTS; i++) {
        struct slot *s = &slots[i];
        char why[64];
        int status;

        if (s->pid > 0 && waitpid(s->pid, &status, WNOHANG) == s->pid) {
            if (WIFSIGNALED(status)) {
                snprintf(why, sizeof why, "pid %d was killed by signal %d", s->pid, WTERMSIG(status));
            } else {
                snprintf(why, sizeof why, "pid %d exited with status %d", s->pid, WEXITSTATUS(status));
            }
            s->pid = 0;
            if (s->in) {
                out(s, why);
                if (cur.active) {
                    vote(); /* it may have been the one the request waited for */
                }
            } else {
                printf("replica %d: %s\n", s->id, why);
            }
        }
    }
}

int main(int argc, char *argv[])
{
    char *faults[SLOTS] = { NULL, NULL, NULL };
    char fault[16];
    int opt, slot;

    while ((opt = getopt(argc, argv, "t:f:")) != -1) {
        if (opt == 't' && atoi(optarg) > 0) {
            deadline_ms = atoi(optarg);
        } else if (opt == 'f' && sscanf(optarg, "%d:%15s", &slot, fault) == 2 && slot >= 0 && slot < SLOTS) {
            faults[slot] = strdup(fault);
        } else {
            fprintf(stderr, "usage: proxy [-t deadline_ms] [-f slot:fault]...\n");
            return 1;
        }
    }
    setvbuf(stdout, NULL, _IOLBF, 0);

    name_attach_t *att = name_attach(NULL, PROXY_NAME, 0);
    if (att == NULL) {
        fprintf(stderr, "proxy: name_attach(%s): %s\n", PROXY_NAME, strerror(errno));
        return 1;
    }
    self = ConnectAttach(0, 0, att->chid, _NTO_SIDE_CHANNEL, 0);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    for (int i = 0; i < SLOTS; i++) {
        slots[i].id = i;
        start_replica(&slots[i], faults[i]);
    }
    start_workers();

    struct sched_param param;
    struct sigevent ev;
    sched_getparam(0, &param); /* our pulses come at the proxy's own priority */
    SIGEV_PULSE_INIT(&ev, self, param.sched_priority, CODE_DEADLINE, 0);
    timer_create(CLOCK_MONOTONIC, &ev, &timer);

    SIGEV_PULSE_INIT(&ev, self, param.sched_priority, CODE_DEATH, 0);
    if (MsgRegisterEvent(&ev, SYSMGR_COID) == -1
        || procmgr_event_notify(PROCMGR_EVENT_PROCESS_DEATH, &ev) == -1) {
        fprintf(stderr, "proxy: cannot ask for death notices: %s\n", strerror(errno));
        stop_replicas();
        return 1;
    }

    printf("proxy: serving \"%s\", deadline %d ms\n", PROXY_NAME, deadline_ms);

    for (int running = 1; running;) {
        union {
            uint16_t type;
            struct _pulse pulse;
            struct add_req add;
        } msg;
        struct _msg_info info;
        rcvid_t rcvid;

        if (cur.active) {
            rcvid = MsgReceivePulse(att->chid, &msg, sizeof msg, NULL); /* the next request waits */
        } else {
            rcvid = MsgReceive(att->chid, &msg, sizeof msg, &info);
        }
        if (rcvid == -1) {
            if (errno == EINTR) {
                continue;
            }
            fprintf(stderr, "proxy: receive: %s\n", strerror(errno));
            break;
        }
        if (rcvid == 0) { /* a pulse */
            int value = msg.pulse.value.sival_int;

            switch (msg.pulse.code) {
            case CODE_QUIT:
                running = 0;
                break;
            case CODE_DONE:
                if (value >= 0 && value < SLOTS) {
                    answer_in(&slots[value]);
                }
                break;
            case CODE_DEADLINE:
                if (cur.active && now_ns() >= cur.deadline) {
                    deadline_passed();
                } else if (cur.active) {
                    arm_timer(cur.deadline); /* fired for an earlier request: set it again */
                }
                break;
            case CODE_DEATH:
                reap();
                break;
            case _PULSE_CODE_DISCONNECT:
                ConnectDetach(msg.pulse.scoid);
                break;
            case _PULSE_CODE_UNBLOCK: /* a client wants to stop waiting */
                if (cur.active && !cur.replied && (rcvid_t)msg.pulse.value.sival_long == cur.rcvid) {
                    MsgError(cur.rcvid, EINTR);
                    printf("#%u no answer: the client stopped waiting\n", cur.seq);
                    cur.active = 0; /* answers to it that come later are dropped */
                }
                break;
            }
            continue;
        }
        if (msg.type == _IO_CONNECT) {
            MsgReply(rcvid, EOK, NULL, 0);
            continue;
        }
        if (msg.type != MSG_ADD || info.msglen < (ssize_t)sizeof msg.add) {
            MsgError(rcvid, ENOSYS);
            continue;
        }
        hand_out(rcvid, &msg.add);
    }
    if (cur.active && !cur.replied) {
        MsgError(cur.rcvid, ECANCELED);
    }
    stop_replicas();
    printf("proxy: stopped\n");
    return 0;
}
```

### Build and run

In the host terminal:

```bash
./build.sh
```

In **target 1**:

```bash
./proxy
```

Note the pid of replica 1 in the first lines:

```text
replica 0 is pid 2416680
replica 1 is pid 2416681
replica 2 is pid 2416682
proxy: serving "voting", deadline 1000 ms
```

In **target 2**, start a client that asks for 20 totals, with a pause of
400 ms after each, and kill replica 1 three seconds in. Put replica 1's pid in
place of `2416681`:

```bash
./client -n 20 -p 400 & sleep 3; kill 2416681
```

Target 2 shows 20 totals, each one `ok`:

```text
#19 total 19 ok
#20 total 20 ok
20 answers, 0 wrong
```

and target 1 shows replica 1 taken out between two requests:

```text
#9 replied 8 (replicas 0 and 1 agreed)
replica 1 is out: pid 2416681 was killed by signal 15
#10 replied 9 (replicas 0 and 2 agreed)
```

The pair named on each line is the first two replicas whose answers agreed,
so it can change from one request to the next. If a request reached replica
1's worker before the death notice reached the proxy, the lines say
`replica 1 is out: a request to it failed` first, and
`replica 1: pid 2416681 was killed by signal 15` when the notice comes.
Either way the client never saw the replica go: replicas 0 and 2 went on
agreeing, and every answer was right.

---

## Two replicas, then one, and what's next
Duration: 8:00

### Kill a second replica

Two out of three is the rule, and two replicas are left. Kill replica 2, with
its pid from target 1:

```bash
kill 2416682
```

Target 1 shows it taken out. Now ask for a total:

```bash
./client -n 1
```

```text
no answer: Input/output error
```

```text
#22 refused: fewer than two replicas left
```

With one replica there is nothing to compare its answer with, so the proxy
refuses rather than pass on an answer that nobody checked.

### What you learned

* A server attaches a name with `name_attach()`, and a client finds it with
  `name_open()`.
* A client's `MsgSend()` gets its answer from the server's `MsgReply()` or
  `MsgError()`; the server takes each message with `MsgReceive()` and answers
  it by its `rcvid`.
* A pulse carries a code and a value without blocking its sender. The proxy's
  workers, its timer, its signal handler and the process manager all reach
  the voter as pulses on one channel, so one thread waits for all of them.
* A timer made with `timer_create()` from a `SIGEV_PULSE` `sigevent`, and
  armed with `timer_settime()` and `TIMER_ABSTIME`, gives each request a
  deadline.
* `MsgRegisterEvent()` and `procmgr_event_notify()` bring a pulse when a
  process dies, and `waitpid()` with `WNOHANG` tells which of the proxy's
  children it was.
* A channel made by `name_attach()` brings pulses that your own code didn't
  send, and you handle them: our programs detach a client's connection on
  `_PULSE_CODE_DISCONNECT`, and answer a client that wants to stop waiting on
  `_PULSE_CODE_UNBLOCK`.
* Two answers out of three, taken as soon as they agree, hide one replica
  that answers wrongly, hangs or dies. With fewer than two replicas there is
  nothing to compare, so the proxy refuses.

### Try it yourself

Give the proxy two faults at once: a replica that gives one wrong total, and
one that never answers. Stop the proxy with **Ctrl-C** in target 1, and start
it again with both:

```bash
./proxy -f 1:flip -f 2:hang
```

Before you run the client, work out from `vote()` and `deadline_passed()`
what its first request and its second request will get. Then run it in
target 2, twice:

```bash
./client -n 3
./client -n 3
```

Two replicas are still in the vote, so why does the proxy refuse every
request after the first?

**Hint:** list the replicas still in the vote once request #1's deadline has
passed, and what each of them answers to the next request (`flip` acts at a
replica's second request). Then read what `vote()` does when no two answers
agree: which replica does it take out?

### Clean up

* Stop the proxy with **Ctrl-C** in target 1. It stops its replicas.
* A proxy killed with `SIGKILL` can't stop its replicas. Stop any that are
  left with [`slay`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/s/slay.html): `slay replica`.
* Stop the virtual machine with **Ctrl-A** then **X** in its console, or with
  `mkqnximage --stop` in `~/qnx-vm`.

### What's next

[Trimaran](https://github.com/Anshul-bajaj17/trimaran) goes further, starting from this design:

* Here a replica that is out is only out of the vote: its process goes on
  running until the proxy stops, and the worker of one that missed the
  deadline stays blocked on it. Trimaran stops a replica that is out, starts a
  new one in its place, and copies the state of the two healthy replicas into
  it before it votes again.
* It compares the replicas' states while it copies a state into a new
  replica, and, with its state scrub switched on (`-s`), every so many
  requests, so that a fault in state that no answer has shown yet can be
  found too.
* With `-k` it keeps a record from which a proxy that is started again after
  a crash takes its replicas over.
* It runs under a security policy, and has a viewer that plays its demos in a
  browser.

### Licence

The code in this codelab is © 2026 Anshul Bajaj, under the MIT licence: each
file says so in its first lines.
