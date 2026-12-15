id: fail-safe-voter-qnx
title: Build a Fail-Safe 2-out-of-2 Voter with QNX Message Passing, Pulses and a Resource Manager
summary: Build a small voter as a QNX resource manager that applies STOP unless two client processes agree on the same frame in time, and see what each fail-safe detail is for by breaking it.
categories: Real-Time & Safety
tags: advanced
platforms: QEMU
published: 2026-12-13
status: published
authors: souparno-nag
feedback_link: https://github.com/qnx/codelabs/issues

# Build a Fail-Safe 2-out-of-2 Voter with QNX Message Passing, Pulses and a Resource Manager

## Overview
Duration: 5:00

A **2-out-of-2 (2oo2) voter** is a common pattern in safety-related systems: two independent channels each decide, and the output may only be "go" when **both agree**. If they disagree, if one is late, or if one dies, the output falls back to the **safe state** and stays there until a person says otherwise. A voter must therefore be *fail-safe*: every kind of doubt has to end in STOP.

In this codelab you build a tiny voter on QNX 8.0 in six steps, about 300 lines of C in total (without comments and blank lines). You will use the QNX features that make this pattern natural: **pulses** and timers for a steady frame clock, a **resource manager** with a custom `devctl()` so clients vote through a file in the path space, `io_close_ocb()` to notice a dead client the instant it dies, and a deadline check on a **vote history indexed by frame number**. At the end you break the system on purpose, with `kill -9` and `SIGSTOP`, and watch it fail safe.

```text
   +----------+   1. frame pulse (every 50 ms)    +-------------------+   1. frame pulse   +----------+
   | client A | <-------------------------------- |       voter       | -----------------> | client B |
   |          | --------------------------------> | resource manager  | <----------------- |          |
   +----------+   2. devctl(VOTE {frame, value})  |    /dev/voter     |  2. devctl(VOTE)   +----------+
                                                  |  + 50 ms timer    |
                                                  +---------+---------+
                                                            |
                          output: GO only if A and B voted GO for the same frame, in time;
                          otherwise STOP, latched until an operator acknowledges it
```

This is a teaching example. The numbers (50 ms frame, 100 ms deadline) are illustrative, and nothing here is a certified safety design. The same pattern is used for the brake voter of *Rakshak*, a Kavach-style train protection demo built on QNX 8.0.

### What you will learn

* How to run a periodic **pulse timer** (`timer_create()` with `SIGEV_PULSE_INIT`) and wait for it with `MsgReceive()`.
* How to write a **resource manager** (`resmgr_attach()`, `iofunc_*`) with a custom `devctl()` command.
* How a server sends **pulses to clients** with `ConnectAttach()` and `MsgSendPulse()`, and why this fails across users without the **`PROCMGR_AID_CONNECTION`** ability.
* How `io_close_ocb()` tells you that a client closed its connection, however it died.
* Why a single "latest vote" slot is wrong, and how a **vote history keyed by frame number** with a **deadline** fixes it.
* How to inject faults (`SIGKILL`, `SIGSTOP`) and read the voter's reaction.

### What you'll need

* A QNX Everywhere (non-commercial) license and **QNX Software Development Platform (SDP) 8.0** on a Linux or Windows host, so that `qcc` works. Source `qnxsdp-env.sh` before building.
* A **QNX 8.0 target you can reach over ssh as root**. We used the x86_64 QEMU image from `mkqnximage`. Any QNX 8.0 target works.
* Basic C, and a first look at QNX message passing (`ChannelCreate()`, `MsgReceive()`) helps but is not required.

### The sources

Every step has a complete, tested program in the `src/stepN/` folder next to this codelab (<https://github.com/qnx/codelabs/tree/main/markdown/fail-safe-voter-qnx/src>); step 6 adds only two scripts and runs the programs of step 5. Each step below shows the code that is *new or changed*, and the folder holds the complete file for that step. Every step was built with `qcc -Vgcc_ntox86_64 -Wall -Wextra -Werror` and run on a QNX 8.0 VM, and the outputs shown here are what the VM printed.

---

## Set up the host and the target
Duration: 5:00

Make a working folder on the host, put the sources in it, and check that the toolchain and the target work.

```bash
source ~/qnx800/qnxsdp-env.sh        # your SDP install path
export TARGET=<ip of your QNX target>
qcc -V                               # lists the compilers; gcc_ntox86_64 is the one for an x86_64 target
ssh root@$TARGET uname -a
```

To build a step and copy it to the target:

```bash
cd src/step1
qcc -Vgcc_ntox86_64 -Wall -Wextra -o voter voter.c
ssh root@$TARGET mkdir -p /tmp/voter
scp voter root@$TARGET:/tmp/voter/
```

(Use `-Vgcc_ntoaarch64le` instead for an AArch64 target such as a Raspberry Pi.)

The voter and its clients will run as **different users** from step 3 on. User ids need no accounts on the target: `on -u 1001:1001 ...` runs a program with that numeric uid and gid.

> **Note:** All commands that run on the target are run as root over ssh in `/tmp/voter`. Stop everything with `slay -f voter client` between experiments.

---

## Step 1: A periodic pulse timer
Duration: 8:00

A voter needs a steady **frame clock**: every 50 ms a new voting frame starts. On QNX the natural tool is a timer that delivers a **pulse**. A pulse is a small, fixed-size message that never blocks its sender. The kernel sends it from the timer, and your loop receives it with `MsgReceive()` like any other message.

Three calls set it up:

1. `ChannelCreate()` makes the channel we receive on.
2. `ConnectAttach()` makes a *connection* to a channel. Here it is our own channel, because a timer needs a connection to deliver the pulse through.
3. `timer_create()` with `SIGEV_PULSE_INIT` and `timer_settime()` start a periodic timer that sends pulse code `PULSE_TICK` on that connection.

```c
/* Step 1: a periodic pulse timer. A pulse is a tiny, non-blocking message: the kernel sends one to our own
 * channel every 50 ms, and the main loop wakes up to handle it. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <time.h>

#define TICK_NS    50000000LL   /* one voting frame every 50 ms */
#define PULSE_TICK (_PULSE_CODE_MINAVAIL + 1)

static void die(const char *what)
{
    fprintf(stderr, "voter: %s: %s\n", what, strerror(errno));
    exit(1);
}

int main(void)
{
    int chid = ChannelCreate(0);                       /* where we receive messages and pulses */
    if (chid == -1) {
        die("ChannelCreate");
    }
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);   /* a connection to our own channel */
    if (coid == -1) {
        die("ConnectAttach");
    }

    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, SIGEV_PULSE_PRIO_INHERIT, PULSE_TICK, 0);
    timer_t timer;
    if (timer_create(CLOCK_MONOTONIC, &ev, &timer) == -1) {
        die("timer_create");
    }
    struct itimerspec its;
    its.it_value.tv_sec = 0;
    its.it_value.tv_nsec = TICK_NS;                    /* first expiry ... */
    its.it_interval = its.it_value;                    /* ... then every TICK_NS */
    if (timer_settime(timer, 0, &its, NULL) == -1) {
        die("timer_settime");
    }

    unsigned frame = 0;
    struct timespec last;
    clock_gettime(CLOCK_MONOTONIC, &last);
    for (;;) {
        struct _pulse pulse;
        int rcvid = MsgReceive(chid, &pulse, sizeof pulse, NULL);   /* blocks until something arrives */
        if (rcvid == -1) {
            if (errno == EINTR) {
                continue;
            }
            die("MsgReceive");
        }
        if (rcvid == 0 && pulse.code == PULSE_TICK) {                /* rcvid 0 means "a pulse" */
            frame++;
            if (frame % 20 == 0) {                                   /* once a second */
                struct timespec now;
                clock_gettime(CLOCK_MONOTONIC, &now);
                double ms = (double)(now.tv_sec - last.tv_sec) * 1e3 + (double)(now.tv_nsec - last.tv_nsec) / 1e6;
                last = now;
                printf("frame %u: 20 frames took %.1f ms\n", frame, ms);
                fflush(stdout);
            }
        }
    }
}
```

Build it, copy it to the target and run it for a few seconds:

```bash
qcc -Vgcc_ntox86_64 -Wall -Wextra -o voter voter.c
scp voter root@$TARGET:/tmp/voter/
ssh root@$TARGET 'cd /tmp/voter && timeout 4 ./voter'
```

You should see one line a second, and 20 frames of 50 ms should take 1000 ms:

```text
frame 20: 20 frames took 1000.6 ms
frame 40: 20 frames took 1000.0 ms
frame 60: 20 frames took 1000.0 ms
```

`MsgReceive()` returns a receive id. For a pulse it is **0**, and the pulse itself is in the buffer. A client message would return a positive id that you must reply to. Remember this: in the next step the same `MsgReceive()` loop will also serve clients.

> **Note:** `SIGEV_PULSE_PRIO_INHERIT` gives the pulse no priority of its own. A receiving thread runs at the priority of the pulse it is handling, so a real-time design passes an explicit pulse priority and decides deliberately where the timer, the voter and the clients sit relative to each other.

---

## Step 2: A resource manager with a custom devctl
Duration: 15:00

Clients should reach the voter in a way that is easy to use, easy to secure and easy to test. A **resource manager** gives you that: the voter registers the path `/dev/voter`, clients `open()` it, and the process manager routes their `open()`, `read()`, `write()` and `devctl()` calls to the voter. File permissions on the path become your access control.

The pieces:

* `dispatch_create()` and `resmgr_attach()` register `/dev/voter`. `iofunc_func_init()` fills in default handlers for everything, and we override only `devctl`, `read` (so `cat /dev/voter` shows the state) and, later, `write` and `close_ocb`.
* The shared header declares a typed command with `__DIOT()` (data sent *to* the server). A client sends a `voter_vote_t`, the server gets it in the message.
* The timer of step 1 now delivers its pulse **to the dispatch handle**: `message_connect()` gives a connection to it, and `pulse_attach()` registers `on_tick()` for a pulse code. One `dispatch_block()` loop now serves both the timer and the clients.

First the shared header, `voter.h`:

```c
/* Shared by the voter and its clients. */
#pragma once
#include <devctl.h>
#include <stdint.h>
#include <sys/neutrino.h>

#define VOTER_PATH  "/dev/voter"
#define NCLIENTS    2                       /* two voters: A and B */
#define TICK_NS     50000000LL              /* one voting frame every 50 ms */
#define PULSE_FRAME (_PULSE_CODE_MINAVAIL + 2)   /* voter -> client: "frame N has started" (the pulse value is N) */

enum { VOTE_GO = 0, VOTE_STOP = 1 };

typedef struct { uint32_t channel; int32_t pid, chid; } voter_hello_t;   /* "I am A (0) or B (1); pulse me on this channel" */
typedef struct { uint32_t frame, value; } voter_vote_t;                  /* "for frame N my vote is GO or STOP" */

#define DCMD_VOTER_HELLO __DIOT(_DCMD_MISC, 0x01, voter_hello_t)
#define DCMD_VOTER_VOTE  __DIOT(_DCMD_MISC, 0x02, voter_vote_t)
```

Then the state of the voter and the `devctl()` handler. Each `open()` of `/dev/voter` has its own **OCB** (open control block). A client says `HELLO` once to claim "A" or "B", and the voter remembers *which OCB is A and which is B*. A vote from any other OCB is refused.

```c
static struct {
    unsigned     frame;
    voter_vote_t latest[NCLIENTS];
    int          have[NCLIENTS];
    void        *bound[NCLIENTS];       /* the open() (the OCB) that said HELLO as A or B */
} V;
```

```c
static int voter_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_devctl_default(ctp, msg, ocb);       /* the standard commands first */
    if (status != _RESMGR_DEFAULT) {
        return status;
    }
    void *data = _DEVCTL_DATA(msg->i);
    switch (msg->i.dcmd) {
    case DCMD_VOTER_HELLO: {
        voter_hello_t h;
        if (msg->i.nbytes < (int)sizeof h) {
            return EINVAL;
        }
        memcpy(&h, data, sizeof h);
        if (h.channel >= NCLIENTS) {
            return EINVAL;
        }
        if (V.bound[h.channel] != NULL && V.bound[h.channel] != ocb) {
            return EBUSY;                                    /* A or B is taken */
        }
        V.bound[h.channel] = ocb;
        break;
    }
    case DCMD_VOTER_VOTE: {
        voter_vote_t v;
        if (msg->i.nbytes < (int)sizeof v) {
            return EINVAL;
        }
        memcpy(&v, data, sizeof v);
        int c = (ocb == V.bound[0]) ? 0 : (ocb == V.bound[1]) ? 1 : -1;
        if (c < 0) {
            return EPERM;                                    /* a vote from someone who did not say HELLO */
        }
        V.latest[c] = v;
        V.have[c] = 1;
        break;
    }
    default:
        return ENOSYS;
    }
    memset(&msg->o, 0, sizeof msg->o);                       /* reply: ret_val 0, no data */
    return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o);
}
```

And the part of `main()` that registers the path and attaches the timer pulse to the dispatch loop:

```c
    dispatch_t *dpp = dispatch_create();
    if (dpp == NULL) {
        die("dispatch_create");
    }
    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max = 1;
    rattr.msg_max_size = 2048;
    resmgr_connect_funcs_t connect_funcs;
    resmgr_io_funcs_t io_funcs;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);   /* defaults for everything ... */
    io_funcs.devctl = voter_devctl;                                                           /* ... then our own handlers */
    io_funcs.read = voter_read;
    iofunc_attr_t attr;
    iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);
    if (resmgr_attach(dpp, &rattr, VOTER_PATH, _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &attr) == -1) {
        die("resmgr_attach");
    }

    /* The timer of step 1, delivering its pulse to the dispatch handle: pulse_attach() registers on_tick() for a pulse code. */
    int coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
    int code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_tick, NULL);
    if (coid == -1 || code == -1) {
        die("pulse_attach");
    }
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, SIGEV_PULSE_PRIO_INHERIT, code, 0);
    timer_t timer;
    struct itimerspec its;
    its.it_value.tv_sec = 0;
    its.it_value.tv_nsec = TICK_NS;
    its.it_interval = its.it_value;
    if (timer_create(CLOCK_MONOTONIC, &ev, &timer) == -1 || timer_settime(timer, 0, &its, NULL) == -1) {
        die("timer");
    }
```

```c
    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        dispatch_context_t *c2 = dispatch_block(ctp);        /* the only place we wait: timer pulses and clients */
        if (c2 == NULL) {
            if (errno == EINTR) {
                continue;
            }
            die("dispatch_block");
        }
        ctp = c2;
        dispatch_handler(ctp);
    }
```

> **Note:** Include `<sys/iofunc.h>` **before** `<sys/dispatch.h>`. The order decides what type `RESMGR_OCB_T` is. With the wrong order your handlers see `ocb` as a `void *`, and the compiler complains about `ocb->offset`.

Build and run it, then look at the path from another shell:

```bash
qcc -Vgcc_ntox86_64 -Wall -Wextra -o voter voter.c
scp voter root@$TARGET:/tmp/voter/
ssh root@$TARGET 'cd /tmp/voter && ./voter &'
ssh root@$TARGET 'ls -l /dev/voter; cat /dev/voter; sleep 1; cat /dev/voter'
```

```text
crw-rw-rw-  1 root root 0,   1 2026-12-13 06:15 /dev/voter
frame=20 A=- B=-
frame=40 A=- B=-
```

`/dev/voter` exists as a character device and the frame counter advances. The `devctl()` interface is exercised from step 3. We also checked its error cases with a small test client: a vote before `HELLO` gives `EPERM`, a second client claiming A gives `EBUSY`, channel 7 gives `EINVAL`, and an unknown command gives `ENOTTY` (QNX maps the `ENOSYS` the handler returns to `ENOTTY` for `devctl()`).

Stop it with `slay -f voter`. The path disappears when the process ends.

---

## Step 3: Two voting clients
Duration: 20:00

Now the clients. Each client has its own channel, says `HELLO` with its pid and channel id, and then loops: wait for the voter's **frame pulse**, decide, and send `DCMD_VOTER_VOTE` for that frame. In this codelab the decision is a fixed rule (GO for 40 frames, then STOP for 40) so that the output is predictable. In a real system each client is an independent computation.

```c
/* One voter (A or B). It waits for the voter's frame pulse, decides, and sends its vote for that frame with devctl.
 * usage: client A|B [slow_ms]     (slow_ms: every third frame this client takes that long before it votes, like a task
 *                                  that is sometimes late; it catches up in between, so it never falls behind for good) */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "voter.h"

/* The decision. Both clients run the same rule here: GO for 40 frames (2 s), then STOP for 40, and so on. */
static uint32_t decide(unsigned frame)
{
    return (frame / 40) % 2 ? VOTE_STOP : VOTE_GO;
}

int main(int argc, char **argv)
{
    if (argc < 2 || (strcmp(argv[1], "A") != 0 && strcmp(argv[1], "B") != 0)) {
        fprintf(stderr, "usage: client A|B [slow_ms]\n");
        return 2;
    }
    uint32_t channel = argv[1][0] == 'B';
    int slow_us = argc > 2 ? atoi(argv[2]) * 1000 : 0;

    int chid = ChannelCreate(0);                              /* our own channel: the voter sends the frame pulses here */
    int fd = open(VOTER_PATH, O_RDWR);
    if (chid == -1 || fd == -1) {
        fprintf(stderr, "client %s: %s\n", argv[1], strerror(errno));
        return 1;
    }
    voter_hello_t hello = { channel, getpid(), chid };       /* "I am A or B, and this is where to reach me" */
    int err = devctl(fd, DCMD_VOTER_HELLO, &hello, sizeof hello, NULL);
    if (err != EOK) {                                         /* devctl() returns the error number itself */
        fprintf(stderr, "client %s: HELLO: %s\n", argv[1], strerror(err));
        return 1;
    }
    printf("client %s: pid %d, listening on channel %d\n", argv[1], getpid(), chid);
    fflush(stdout);

    for (;;) {
        struct _pulse pulse;
        if (MsgReceive(chid, &pulse, sizeof pulse, NULL) == 0 && pulse.code == PULSE_FRAME) {
            unsigned frame = (unsigned)pulse.value.sival_int;
            if (slow_us > 0 && frame % 3 == 0) {
                usleep((useconds_t)slow_us);                  /* a late frame */
            }
            voter_vote_t vote = { frame, decide(frame) };
            err = devctl(fd, DCMD_VOTER_VOTE, &vote, sizeof vote, NULL);
            if (err != EOK) {
                fprintf(stderr, "client %s: VOTE: %s\n", argv[1], strerror(err));
            }
        }
    }
}
```

The voter's state grows: a connection to each client, the output it applies and the reason for it. `set_output()` applies the output and prints a line whenever it changes.

```c
static struct {
    unsigned     frame;
    voter_vote_t latest[NCLIENTS];      /* the latest vote of A and of B, whatever frame it was for */
    int          have[NCLIENTS];
    void        *bound[NCLIENTS];       /* the open() (the OCB) that said HELLO as A or B */
    int          coid[NCLIENTS];        /* our connection to each client's channel, for frame pulses */
    int          warned[NCLIENTS];      /* a pulse to this client failed (reported once) */
    int          applied;               /* what the voter outputs: VOTE_GO or VOTE_STOP */
    const char  *reason;                /* why it is STOP: "-" if it is not */
} V = { .coid = { -1, -1 }, .applied = VOTE_STOP, .reason = "NO_VOTE" };
```

```c
static void set_output(int applied, const char *reason)
{
    if (applied != V.applied || strcmp(reason, V.reason) != 0) {         /* print only when something changes */
        printf("voter: frame %u: applied=%s reason=%s\n", V.frame, applied == VOTE_GO ? "GO" : "STOP", reason);
        fflush(stdout);
    }
    V.applied = applied;
    V.reason = reason;
}
```

On `HELLO` the voter makes a connection back to the client's channel with `ConnectAttach()`, and on every tick it compares the two latest votes and sends the frame pulse with `MsgSendPulse()`. The pulse value is the frame number.

```c
    case DCMD_VOTER_HELLO: {
        voter_hello_t h;
        if (msg->i.nbytes < (int)sizeof h) {
            return EINVAL;
        }
        memcpy(&h, data, sizeof h);
        if (h.channel >= NCLIENTS) {
            return EINVAL;
        }
        if (V.bound[h.channel] != NULL && V.bound[h.channel] != ocb) {
            return EBUSY;                                    /* A or B is taken */
        }
        int coid = ConnectAttach(0, h.pid, h.chid, _NTO_SIDE_CHANNEL, 0);   /* a connection to the client's channel */
        if (coid == -1) {
            return errno;
        }
        V.bound[h.channel] = ocb;
        V.coid[h.channel] = coid;
        break;
    }
```

```c
/* Every frame: compare the two latest votes, then tell the clients that a new frame has started. */
static int on_tick(message_context_t *ctp, int code, unsigned flags, void *handle)
{
    (void)ctp; (void)code; (void)flags; (void)handle;
    if (!V.have[0] || !V.have[1]) {
        set_output(VOTE_STOP, "NO_VOTE");
    } else if (V.latest[0].value != V.latest[1].value) {
        set_output(VOTE_STOP, "MISMATCH");
    } else {
        set_output((int)V.latest[0].value, "-");
    }
    V.frame++;
    for (int c = 0; c < NCLIENTS; c++) {
        if (V.coid[c] != -1 && MsgSendPulse(V.coid[c], SIGEV_PULSE_PRIO_INHERIT, PULSE_FRAME, (int)V.frame) == -1 && !V.warned[c]) {
            V.warned[c] = 1;                                 /* EPERM here means: not the same user, and no CONNECTION ability */
            printf("voter: frame %u: pulse to client %c failed: %s\n", V.frame, 'A' + c, strerror(errno));
            fflush(stdout);
        }
    }
    return 0;
}
```

### The first gotcha: pulses across users need PROCMGR_AID_CONNECTION

Run the voter as an ordinary user, as you should for a safety function that holds no more privilege than it needs. The first problem is that it cannot even register its path:

```text
voter: resmgr_attach: Operation not permitted
```

A resource manager needs the **PATHSPACE** ability (`PROCMGR_AID_PATHSPACE`) to register a path. Grant it with `on -A`, and start a client as a *different* user:

```bash
on -u 1003:1003 -A pathspace,allow,nonroot ./voter &
on -u 1001:1001 ./client A &
```

```text
client A: pid 377315351, listening on channel 1
voter: frame 21: pulse to client A failed: Operation not permitted
frame=70 applied=STOP reason=NO_VOTE lastvote A=0:- B=0:-
```

On our target the client's `HELLO` **succeeded**: `ConnectAttach()` to a channel owned by another user was allowed. The failure is only in the *pulse*: `MsgSendPulse()` returns `EPERM`. The client listens forever and never votes, and the voter, correctly, stays at STOP with `NO_VOTE`. Nothing crashes and no error is printed unless the code checks the return value of `MsgSendPulse()`, which the step 3 code does. With the same user, or as root, you would never see it.

Sending a pulse or a message to a process of **another user** needs the **CONNECTION** ability (`PROCMGR_AID_CONNECTION`). Give it to the sender (here the voter):

```bash
on -u 1003:1003 -A pathspace,allow,nonroot -A connection,allow,nonroot ./voter &
on -u 1001:1001 ./client A &
on -u 1001:1001 ./client B &
```

```text
voter: frame 21: applied=GO reason=-
voter: frame 40: applied=STOP reason=-
frame=80 applied=STOP reason=- lastvote A=80:GO B=80:GO
```

Both clients vote and the voter applies the agreed output: GO for frames 21 to 39, then STOP while both vote STOP. `reason=-` means "no fault".

### The second gotcha: a single "latest vote" slot

This voter keeps **one slot per client**: the latest vote it received, whatever frame it was for. At each tick it compares the two slots. It looks fine, and it is wrong in two ways.

* The slots race with the tick: if A's vote for frame *k+1* lands before B's vote for frame *k* has been looked at, the voter compares votes from **different frames** and reports a mismatch that never happened. With a client that is sometimes late you see such spurious one-frame glitches.
* Worse, a slot that stops being written still looks valid. Freeze B while its last vote is GO, with `SIGSTOP`, and watch the status line once a second. (B's pid is in its "listening" line.)

```bash
while ! grep -q "applied=GO" /dev/voter; do sleep 0.05; done     # wait for a moment when the output is GO
kill -STOP <pid of client B>
for i in 1 2 3 4 5 6 7 8; do sleep 1; cat /dev/voter; done
```

```text
B stopped at:  frame=81 applied=GO reason=- lastvote A=81:GO B=81:GO
frame=101 applied=GO reason=- lastvote A=101:GO B=81:GO
frame=121 applied=STOP reason=MISMATCH lastvote A=121:STOP B=81:GO
frame=141 applied=STOP reason=MISMATCH lastvote A=141:STOP B=81:GO
frame=162 applied=GO reason=- lastvote A=162:GO B=81:GO
frame=182 applied=GO reason=- lastvote A=182:GO B=81:GO
frame=202 applied=STOP reason=MISMATCH lastvote A=202:STOP B=81:GO
frame=222 applied=STOP reason=MISMATCH lastvote A=222:STOP B=81:GO
frame=242 applied=GO reason=- lastvote A=242:GO B=81:GO
```

B has been frozen since frame 81, and its slot still says GO. A keeps voting; whenever A votes GO again (the `applied=GO reason=-` lines above), the stale GO "agrees" with it and the voter applies **GO with `reason=-`, backed by a channel that has been frozen for seconds**. A 2oo2 voter that does this has lost the one thing it is for.

What is missing is the **frame number** in the comparison, and a **deadline** after which a missing vote is a fault. Steps 4 and 5 add both.

---

## Step 4: Detecting a client's death in io_close_ocb
Duration: 10:00

If a client crashes you want to know **now**, not when the deadline expires. In a resource manager that is `io_close_ocb()`. The process manager closes every connection of a process that exits or is killed, and the resource manager is told. So the handler runs whether the client called `close()`, `exit()`, or was killed with `SIGKILL`.

The voter now has a **latched fault**: once something is wrong, the output stays STOP with the reason of the *first* fault until an operator acknowledges it with `echo ack > /dev/voter`. The acknowledgement is refused unless both clients are present.

```c
/* A fault is latched: the output stays STOP, with the reason of the first fault, until someone acknowledges it. */
static void latch(const char *reason)
{
    if (V.latched == NULL) {
        V.latched = reason;
    }
    set_output(VOTE_STOP, V.latched);
}
```

```c
/* io_close_ocb() runs when a client's open() ends for ANY reason: close(), exit() or SIGKILL, because the kernel closes
 * the dead process's connections and the resource manager is told. This is how a dead client is noticed at once. */
static int voter_close_ocb(resmgr_context_t *ctp, void *reserved, RESMGR_OCB_T *ocb)
{
    for (int c = 0; c < NCLIENTS; c++) {
        if (V.bound[c] == ocb) {
            V.bound[c] = NULL;
            V.have[c] = 0;
            if (V.coid[c] != -1) {
                ConnectDetach(V.coid[c]);
                V.coid[c] = -1;
            }
            V.warned[c] = 0;
            latch("CHANNEL_LOST");                           /* STOP now, in this frame */
        }
    }
    return iofunc_close_ocb_default(ctp, reserved, ocb);
}
```

```c
/* echo ack > /dev/voter clears a latched fault, but only when both clients are present again. */
static int voter_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (status != EOK) {
        return status;
    }
    char text[16] = "";
    int nbytes = (int)msg->i.nbytes < (int)sizeof text - 1 ? (int)msg->i.nbytes : (int)sizeof text - 1;
    if (resmgr_msgread(ctp, text, (size_t)nbytes, sizeof msg->i) == -1) {
        return errno;
    }
    if (strncmp(text, "ack", 3) == 0) {
        if (!V.bound[0] || !V.bound[1]) {
            return EBUSY;
        }
        V.latched = NULL;
        V.have[0] = V.have[1] = 0;                           /* wait for fresh votes */
        printf("voter: frame %u: ACK\n", V.frame);
        fflush(stdout);
    }
    _IO_SET_WRITE_NBYTES(ctp, msg->i.nbytes);
    return _RESMGR_NPARTS(0);
}
```

The tick handler checks the latch first, and only then compares the votes:

```c
    if (V.latched != NULL) {
        set_output(VOTE_STOP, V.latched);
    } else if (!V.have[0] || !V.have[1]) {
        set_output(VOTE_STOP, "NO_VOTE");
    } else if (V.latest[0].value != V.latest[1].value) {
        set_output(VOTE_STOP, "MISMATCH");
    } else {
        set_output((int)V.latest[0].value, "-");
    }
```

Register the two new handlers in `main()`:

```c
    io_funcs.write = voter_write;
    io_funcs.close_ocb = voter_close_ocb;
```

Run the voter and both clients as in step 3. Then kill client B with `SIGKILL`, try to acknowledge while B is missing, restart B and acknowledge:

```text
running:        frame=80 applied=STOP reason=- lastvote A=80:GO B=80:GO
kill -9 B (pid 377835545) when:  frame=80 applied=STOP reason=- lastvote A=80:GO B=80:GO
0.3 s later:    frame=86 applied=STOP reason=CHANNEL_LOST lastvote A=86:GO B=80:-
ack while B is missing:
  refused
B restarted:    frame=106 applied=STOP reason=CHANNEL_LOST lastvote A=106:GO B=106:GO
after ack:      frame=126 applied=STOP reason=- lastvote A=126:STOP B=126:STOP
-- voter output:
voter: frame 21: applied=GO reason=-
voter: frame 40: applied=STOP reason=-
voter: frame 80: applied=STOP reason=CHANNEL_LOST
voter: frame 106: ACK
voter: frame 106: applied=STOP reason=NO_VOTE
voter: frame 107: applied=GO reason=-
voter: frame 120: applied=STOP reason=-
```

The voter latched `CHANNEL_LOST` in the **same frame** as the kill (compare the frame number in the "kill -9" line with the `CHANNEL_LOST` line of the voter's own log), and kept STOP when B came back, until the acknowledgement. The refused `ack` is the point of latching: a restarted channel must be recognised by a person before the output may go again.

> **Note:** `io_close_ocb()` only knows about *dead* clients. A client that is alive but **frozen** keeps its connection open. That is what the deadline is for.

---

## Step 5: Deadline checking with a vote history
Duration: 15:00

Two changes turn the slot into a proper voter.

1. **Votes are kept by frame number.** Each client has a small ring `hist[c][frame % HIST]`. The vote stores the frame it is for, so a slot can say *"I hold frame 40"* when the voter wants frame 120.
2. **A frame is judged at its deadline.** A vote for frame *k* is due `DEADLINE_FRAMES` (2, that is 100 ms) after the pulse for frame *k*. When frame *k+2* starts, the voter judges frame *k*: both clients must have voted **for exactly that frame**, and the same way. A missing vote is a `TIMEOUT`, a different vote is a `MISMATCH`, and both latch.

```c
#define HIST            4               /* frames of vote history kept per client */
#define DEADLINE_FRAMES 2               /* a vote is due 2 frames (100 ms) after the pulse for its frame */

typedef struct { unsigned frame; uint32_t value; int valid; } slot_t;

static struct {
    unsigned     frame;                 /* the frame that has just started */
    slot_t       hist[NCLIENTS][HIST];  /* hist[c][k % HIST] holds client c's vote for frame k, if it has arrived */
    unsigned     start[NCLIENTS];       /* the first frame this client is expected to vote for */
    unsigned     last[NCLIENTS];        /* the newest frame it voted for (for the status line) */
    unsigned     late;                  /* votes that arrived after their deadline */
    void        *bound[NCLIENTS];       /* the open() (the OCB) that said HELLO as A or B */
    int          coid[NCLIENTS];        /* our connection to each client's channel, for frame pulses */
    int          warned[NCLIENTS];      /* a pulse to this client failed (reported once) */
    int          applied;               /* what the voter outputs: VOTE_GO or VOTE_STOP */
    const char  *reason;                /* why it is STOP: "-" if it is not */
    const char  *latched;               /* NULL, or the reason of a fault that keeps the output at STOP until an ACK */
} V = { .coid = { -1, -1 }, .applied = VOTE_STOP, .reason = "NO_VOTE" };
```

```c
/* Judge frame k: both clients must have voted for exactly k, and voted the same. Anything else is a fault. */
static void judge(unsigned k)
{
    const slot_t *a = &V.hist[0][k % HIST], *b = &V.hist[1][k % HIST];
    int have_a = a->valid && a->frame == k;              /* the slot may hold an OLD frame: compare the frame number */
    int have_b = b->valid && b->frame == k;
    if (!have_a || !have_b) {
        latch("TIMEOUT");
    } else if (a->value != b->value) {
        latch("MISMATCH");
    } else {
        set_output((int)a->value, "-");
    }
}
```

The `devctl()` handler stores the vote under its frame number. A vote for a frame whose deadline has passed is **counted as late and answered with `ETIMEDOUT`**. A vote for a frame that has not started is a bug and gets `EINVAL`.

```c
        if (v.frame > V.frame) {
            return EINVAL;                                   /* a frame that has not started */
        }
        if (v.frame + DEADLINE_FRAMES <= V.frame) {
            V.late++;                                        /* its frame has been judged already */
            return ETIMEDOUT;
        }
        V.hist[c][v.frame % HIST] = (slot_t){ v.frame, v.value, 1 };
        V.last[c] = v.frame;
```

And the tick handler judges the frame whose deadline has just passed:

```c
/* Every frame: start the next frame (pulse the clients), then judge the frame whose deadline has just passed. */
static int on_tick(message_context_t *ctp, int code, unsigned flags, void *handle)
{
    (void)ctp; (void)code; (void)flags; (void)handle;
    V.frame++;
    for (int c = 0; c < NCLIENTS; c++) {
        if (V.coid[c] != -1 && MsgSendPulse(V.coid[c], SIGEV_PULSE_PRIO_INHERIT, PULSE_FRAME, (int)V.frame) == -1 && !V.warned[c]) {
            V.warned[c] = 1;                                 /* EPERM here means: not the same user, and no CONNECTION ability */
            printf("voter: frame %u: pulse to client %c failed: %s\n", V.frame, 'A' + c, strerror(errno));
            fflush(stdout);
        }
    }
    unsigned k = V.frame - DEADLINE_FRAMES;
    if (V.latched != NULL) {
        set_output(VOTE_STOP, V.latched);
    } else if (!V.bound[0] || !V.bound[1] || V.frame < DEADLINE_FRAMES || k < V.start[0] || k < V.start[1]) {
        set_output(VOTE_STOP, "NO_VOTE");                  /* a client is missing, or has not been pulsed for frame k yet */
    } else {
        judge(k);
    }
    return 0;
}
```

Test three situations with the clients of step 3. Start the voter and the two clients as before, and give client B its optional `slow_ms` argument for the first two:

```bash
on -u 1003:1003 -A pathspace,allow,nonroot -A connection,allow,nonroot ./voter &
on -u 1001:1001 ./client A &
on -u 1001:1001 ./client B 70 &        # B takes 70 ms on every third frame
```

First, with **70 ms**, B is late but inside the 100 ms deadline, so the history copes and nothing latches:

```text
frame=240 applied=STOP reason=- lastvote A=240 B=239 late=0
output lines: 6, MISMATCH: 0, TIMEOUT: 0
voter: frame 23: applied=GO reason=-
voter: frame 42: applied=STOP reason=-
voter: frame 82: applied=GO reason=-
voter: frame 122: applied=STOP reason=-
voter: frame 162: applied=GO reason=-
voter: frame 202: applied=STOP reason=-
```

(With the single slot of step 3, the same client causes the occasional spurious `MISMATCH` described there.) Second, **B takes 120 ms on every third frame**, which is past the deadline. The late votes are answered with `ETIMEDOUT`, counted in `late=`, and the voter latches `TIMEOUT`:

```text
frame=120 applied=STOP reason=TIMEOUT lastvote A=120 B=119 late=33
voter: frame 23: applied=STOP reason=TIMEOUT
-- B's own log:
     33 client B: VOTE: Connection timed out
      1 client B: pid 378310681, listening on channel 1
```

Third, the **frozen client** of step 3. Freeze B (`SIGSTOP`) while the output is GO:

```text
B stopped at:  frame=40 applied=GO reason=- lastvote A=40 B=40 late=0
0.4 s later:   frame=48 applied=STOP reason=TIMEOUT lastvote A=48 B=40 late=0
2 s later:     frame=88 applied=STOP reason=TIMEOUT lastvote A=88 B=40 late=0
-- voter output since the freeze:
voter: frame 42: applied=STOP reason=-
voter: frame 43: applied=STOP reason=TIMEOUT
```

The voter that kept applying GO in step 3 now latches `TIMEOUT`, **two frames** after the first frame B left unanswered. Read it off the output: the `lastvote B=` number is the last frame B voted for, call it *k*. The pulse for frame *k+1* was never answered, so frame *k+1* is judged when frame *k+3* starts, and that is the frame number of the `TIMEOUT` line in the voter's log.

---

## Step 6: Fault injection
Duration: 10:00

You have tested faults by hand. Now make it repeatable. Two small scripts, `run.sh` and `inject.sh`, start the system with the right users and abilities and inject one fault at a time: `kill` (SIGKILL), `stop` (SIGSTOP), `cont`, `restart` and `ack`.

```sh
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
```

```sh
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
```

Copy the **step 5** `voter` and `client` binaries and both scripts into one folder on the target, make the scripts executable, and run:

```bash
./run.sh                      # voter as user 1003, clients A and B as user 1001
./inject.sh kill B            # SIGKILL client B
./inject.sh restart B         # start it again; the voter is still latched
./inject.sh ack               # acknowledge
./inject.sh stop A            # freeze client A
./inject.sh cont A
./inject.sh ack
```

We ran each of four faults five times, at a different point of the 50 ms frame each time, and counted the frames from the frame counter read just before the injection to the frame in which the voter printed the fault:

```text
kill A: reaction CHANNEL_LOST, frames from injection to latch: 0 0 0 0 0 (worst 0)
kill B: reaction CHANNEL_LOST, frames from injection to latch: 0 1 0 0 1 (worst 1)
stop A: reaction TIMEOUT, frames from injection to latch: 3 3 3 4 3 (worst 4)
stop B: reaction TIMEOUT, frames from injection to latch: 3 4 3 3 4 (worst 4)
```

What the numbers say:

| Fault | What notices it | Reaction | Frames from injection to latch (measured) |
|---|---|---|---|
| `kill -9` of A or B | `io_close_ocb()` | `CHANNEL_LOST` | 0 or 1 |
| `SIGSTOP` of A or B | the deadline in `judge()` | `TIMEOUT` | 3 or 4 |

A death is noticed in the frame it happens. A freeze takes the deadline: the first pulse a frozen client does not answer is frame *k*, and the voter judges frame *k* when frame *k+2* starts. The frame counter was read just before the injection, and the injection takes a few milliseconds to land, so *k* is the next frame or the one after, and you read "3 or 4" depending on where in the frame it landed. A vote that is merely late (step 5) is the same case: it latches `TIMEOUT` two frames after the first frame that missed its deadline. We count frames, not milliseconds: these were measured on a QEMU virtual machine, and its timings say nothing about real hardware.

Every fault ends the same way: the output is STOP, the reason is latched, and it only clears when both clients are back and an operator acknowledges it. The tail of the voter log after the runs shows it:

```text
voter: frame 1362: applied=GO reason=-
voter: frame 1385: applied=STOP reason=TIMEOUT
voter: frame 1395: ACK
voter: frame 1396: applied=STOP reason=NO_VOTE
voter: frame 1398: applied=GO reason=-
voter: frame 1402: applied=STOP reason=-
```

---

## Summary
Duration: 2:00

You built a small fail-safe voter and met the details that make it fail safe:

* A **pulse timer** gives the frame clock, and one `dispatch_block()` loop serves both the timer pulse and the clients.
* A **resource manager** with a custom `devctl()` is the voter's interface. File permissions control who can vote, and the OCB identifies *which open* is A or B.
* **`PROCMGR_AID_PATHSPACE`** lets a non-root resource manager register its path, and **`PROCMGR_AID_CONNECTION`** lets it send pulses to clients of another user. The second one fails at `MsgSendPulse()`, not at `ConnectAttach()`, and fails quietly unless you check.
* **`io_close_ocb()`** reports a dead client in the frame it dies in.
* A single "latest vote" slot can hold a dead channel's vote forever. **Votes keyed by frame number, judged at a deadline**, make a missing vote a fault.
* Faults **latch** until a person acknowledges them, and the acknowledgement needs both channels present.

### Where to go from here

* Run the clients as **independent computations** with different inputs, and treat any difference as a `MISMATCH`.
* Add a **heartbeat** to the voter's output so that whoever applies the brake treats a silent voter as STOP too: the voter itself must fail safe.
* Replace the `ack` file write with an authenticated `devctl()` and let only one user send it.
* Move the clients to higher-priority threads than the voter's loop and look at how the deadline reacts to CPU load.

### Troubleshooting

* **`resmgr_attach: Operation not permitted`**: the voter runs as a non-root user without `-A pathspace,allow,nonroot`.
* **A client prints "listening" and nothing happens, the voter says `NO_VOTE` and `pulse to client ... failed: Operation not permitted`**: the voter needs `-A connection,allow,nonroot` to pulse a client of another user.
* **Two voters at once**: a second voter started while the first was running printed no error in our tests, so make sure an earlier one is gone (`slay -f voter`) before you start another.
* **`client: HELLO: Resource busy`**: A or B is already claimed. After a client dies the voter releases its slot in `io_close_ocb()`, but a second client of the same name started while the first still runs gets this.
* **`'RESMGR_OCB_T' ... void`** compile errors: include `<sys/iofunc.h>` before `<sys/dispatch.h>`.
