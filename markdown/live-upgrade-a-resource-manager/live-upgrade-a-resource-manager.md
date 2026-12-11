id: live-upgrade-a-resource-manager
title: Live-Upgrade a QNX Resource Manager Without Closing a Client's File Descriptor
summary: Write a tiny resource manager, then replace it with a new build while a client keeps reading from it, without losing its state.
categories: Drivers & Resource Managers
tags: intermediate
platforms: QEMU
published: 2026-12-12
status: published
authors: codeswithroh
feedback_link: https://github.com/qnx/codelabs/issues


# Live-Upgrade a QNX Resource Manager Without Closing a Client's File Descriptor

## Overview
Duration: 2:00

On most operating systems, replacing a device driver means stopping everything
that uses it. On QNX a driver is a process that owns a name in the pathname
space, and that changes the rules. In this codelab you'll write a tiny
resource manager, `/dev/counter`, and replace it with a new build while a
client keeps reading from it, without losing the count.

You'll learn:

- how two resource managers can register the **same path**, and which one
  new `open()` calls reach (and why `_RESMGR_FLAG_BEFORE` is the wrong tool)
- how to give a resource manager a private message channel with
  `name_attach()` and `message_attach()` on the same dispatch handle
- how to move state between two processes with `MsgSend()` and `MsgRead()`
- why a client that opened the **old** build can keep using its fd

Tested on QNX SDP 8.0 in QEMU (aarch64). The code is from [Baton](https://github.com/codeswithroh/baton), which does this for real drivers with a shadow check, a watch window and rollback.


## Set up
Duration: 2:00

You need QNX SDP 8.0 (free through QNX Everywhere) and a target. Create a
working directory and source the SDP environment:

```sh
source ~/qnx800/qnxsdp-env.sh
mkdir counter && cd counter
```


## A resource manager with state
Duration: 6:00

`counter.c` serves `/dev/counter`. Each open returns the next number.
The number is the state we must not lose.

```c
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>

static resmgr_connect_funcs_t cf;
static resmgr_io_funcs_t      io;
static iofunc_attr_t          attr;
static dispatch_t            *dpp;
static resmgr_attr_t          rattr;
static unsigned               count;      /* the state */
static int                    path_id = -1;

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int st = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (st != EOK)
        return st;
    if (ocb->offset > 0) {                /* one line per open, then EOF */
        MsgReply(ctp->rcvid, 0, NULL, 0);
        return _RESMGR_NOREPLY;
    }
    char line[32];
    int n = snprintf(line, sizeof line, "%u (pid %d)\n", ++count, getpid());
    if ((size_t)n > msg->i.nbytes)
        n = (int)msg->i.nbytes;
    ocb->offset += n;
    MsgReply(ctp->rcvid, n, line, n);
    return _RESMGR_NOREPLY;
}
```

Each open gets one line, then end-of-file, so `cat` stops. The full
program, with `main()`, is [`counter/counter.c`](counter/counter.c); every
snippet here is copied from it.

Run it and read from it twice:

```sh
qcc -Vgcc_ntoaarch64le -Wall -Wextra -Werror counter.c -o counter   # -Vgcc_ntox86_64 for x86_64
# copy it to the target, then on the target as root:
./counter &
cat /dev/counter; cat /dev/counter
```

```
1 (pid 15171622)
2 (pid 15171622)
```


## Two owners of one path
Duration: 4:00

A resource manager attaches a path with `resmgr_attach()`. If two processes
attach the same path, the process manager decides which one an `open()`
reaches. The QNX 8.0 `resmgr_attach()` reference gives the order:
`_RESMGR_FLAG_BEFORE` registrations first in **FIFO** order, then plain
registrations in **LIFO** order, then `_RESMGR_FLAG_AFTER` ones.

`_RESMGR_FLAG_BEFORE` sounds like what a newer build should use, but it is
FIFO: the *oldest* BEFORE registration wins, so a second upgrade would keep
reaching the first build. Plain registrations are LIFO: the newest one wins
every time. Use flags `0`:

```c
static int attach_path(void)
{
    path_id = resmgr_attach(dpp, &rattr, "/dev/counter", _FTYPE_ANY,
                            0, &cf, &io, &attr);
    return path_id < 0 ? -1 : 0;
}
```

If you start a second plain copy and `cat /dev/counter` again, new opens reach the newer
process. Nothing told the first one to stop. **This is the hook that
makes a live upgrade possible.** It's also the trap: the new copy started
from zero. Next, we move the state across.


## A private channel for the handoff
Duration: 5:00

Each build attaches a name, `/dev/name/local/counter.PID`, on the **same
dispatch handle** as the resource manager. Messages to it arrive in the same
receive loop as the client I/O, so the handoff is serialized with
`read()` calls and can't race them.

```c
#define MSG_HANDOFF 0x5B00          /* above _IO_MAX: not an I/O message */
#define MSG_REQUEST 0x5B01          /* "give me your state", new -> old */

typedef struct { uint16_t type, sub; pid_t from; unsigned count; } handoff_t;
typedef struct { uint16_t type, sub; pid_t newpid; } request_t;

static int on_handoff(message_context_t *ctp, int code, unsigned flags, void *h)
{
    (void)code; (void)flags; (void)h;
    handoff_t m;
    MsgRead(ctp->rcvid, &m, sizeof m, 0);
    count = m.count;                     /* take the state */
    int rc = attach_path();              /* then take the path: newest wins */
    MsgReply(ctp->rcvid, rc, NULL, 0);
    printf("pid %d took over from pid %d at %u\n", getpid(), m.from, count);
    return 0;
}
```

In `main()`, attach the name and both message types before the receive loop
starts:

```c
    char me[32];
    snprintf(me, sizeof me, "counter.%d", getpid());
    if (!name_attach(dpp, me, 0)) {
        perror("name_attach");
        return 1;
    }
    if (message_attach(dpp, NULL, MSG_HANDOFF, MSG_HANDOFF, on_handoff, NULL) == -1 ||
        message_attach(dpp, NULL, MSG_REQUEST, MSG_REQUEST, on_request, NULL) == -1) {
        perror("message_attach");
        return 1;
    }
```


## Hand over, then step aside
Duration: 8:00

The **new** build asks the old build for its state with a message. The old
build answers from its own dispatch thread, so no client `read()` can run
between exporting the count and stepping aside:

```c
/* old build, handling "give me your state" from the new build */
static int on_request(message_context_t *ctp, int code, unsigned flags, void *h)
{
    (void)code; (void)flags; (void)h;
    request_t req;
    MsgRead(ctp->rcvid, &req, sizeof req, 0);
    char peer[32];
    snprintf(peer, sizeof peer, "counter.%d", req.newpid);
    int coid = name_open(peer, 0);
    if (coid == -1) {
        MsgError(ctp->rcvid, errno);
        return 0;
    }
    handoff_t m = { MSG_HANDOFF, 0, getpid(), count };
    int rc = MsgSend(coid, &m, sizeof m, NULL, 0);    /* new build attaches */
    name_close(coid);
    if (rc == 0) {
        resmgr_detach(dpp, path_id, _RESMGR_DETACH_PATHNAME);   /* step aside */
        printf("pid %d handed %u to pid %d; serving open fds only\n",
               getpid(), count, req.newpid);
    }
    MsgReply(ctp->rcvid, rc, NULL, 0);
    return 0;
}
```

The new build sends that request from a second thread. Its main thread must
stay free to receive `MSG_HANDOFF`, which the old build sends while the
request is still blocked:

```c
static void *request_state(void *arg)
{
    pid_t old = (pid_t)(intptr_t)arg;
    char peer[32];
    snprintf(peer, sizeof peer, "counter.%d", old);
    int coid = name_open(peer, 0);
    if (coid == -1) {
        fprintf(stderr, "counter: name_open(%s): %s\n", peer, strerror(errno));
        exit(1);
    }
    request_t req = { MSG_REQUEST, 0, getpid() };
    if (MsgSend(coid, &req, sizeof req, NULL, 0) != 0) {
        fprintf(stderr, "counter: takeover from pid %d failed: %s\n",
                old, strerror(errno));
        exit(1);
    }
    name_close(coid);
    return NULL;
}
```

```c
    if (old == 0 && attach_path() == -1) {     /* build 1 owns the path now */
        perror("resmgr_attach");
        return 1;
    }
    if (old != 0) {                            /* build 2 asks for it */
        pthread_t t;
        pthread_create(&t, NULL, request_state, (void *)(intptr_t)old);
    }

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        if (dispatch_block(ctp) == NULL)
            continue;
        dispatch_handler(ctp);
    }
}
```

`_RESMGR_DETACH_PATHNAME` removes only the name. Connections that are
already open stay with the old process, so a client that opened `/dev/counter`
before the handoff still has a valid fd.


## Try it
Duration: 4:00

On the target, as root:

```sh
./counter & B1=$!
cat /dev/counter; cat /dev/counter
exec 3</dev/counter                 # open a connection on build 1, keep it
./counter --takeover $B1 &          # build 2
cat /dev/counter; cat /dev/counter
head -1 <&3                         # read the connection opened on build 1
```

What we got on QNX 8.0 (QEMU, aarch64):

```
1 (pid 15171622)
2 (pid 15171622)
pid 15200295 took over from pid 15171622 at 2
pid 15171622 handed 2 to pid 15200295; serving open fds only
3 (pid 15200295)
4 (pid 15200295)
3 (pid 15171622)
```

New opens reach build 2, and the count carried on from 2. The connection
opened before the handoff still works: build 1 served it. But look at the
last line: it says 3 again. Build 1 kept its own copy of the count, so two
processes now hand out numbers. That is the next problem to solve.


## Where to go from here
Duration: 1:00

You've built the core of a live upgrade. A production version also needs:

- **One owner of the state.** The duplicate 3 above. Build 1 can forward its
  remaining connections to build 2: it `open()`s the path (which now resolves
  to build 2) and relays each message, so only build 2 counts. Priority
  inheritance carries through the hop.
- **Proof before handoff.** Record live requests in build 1 and replay them
  in build 2 before trusting it.
- **A way back.** Keep build 1's state until build 2 has proved itself.

[Baton](../../README.md) does all three on top of exactly these primitives.
