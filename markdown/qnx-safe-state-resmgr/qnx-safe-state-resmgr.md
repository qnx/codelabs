id: qnx-safe-state-resmgr
title: A safe-state output as a QNX resource manager
summary: Write a small QNX resource manager that serves one output as a file, lets only its owner write it, and forces it off when the owner stops writing.
categories: Porting & Open Source
tags: intermediate
platforms: QEMU
published: 2026-12-15
featured: false
status: published
authors: Aiman Malib
feedback_link: https://github.com/qnx/codelabs/issues

# A safe-state output as a QNX resource manager

## Overview
Duration: 4:00

A PLC output that drives a pump or a valve must go to a known safe state when the program that
drives it stops. In this codelab you write that rule into the operating system's path space: a
QNX resource manager that serves one output as the file `/dev/safeout`.

It does three things, one per step:

1. Serves the output as a file: `cat` reads it, `echo 1 >` turns it on.
2. Lets only its owner open it for writing. Every other user gets `EACCES`, root included.
3. Forces the output off when the owner stops writing for longer than a timeout, and keeps it off
   until the owner writes `reset`.

This is an educational prototype, not for controlling real machinery.

### What you'll learn

- How a QNX resource manager attaches a path and turns `open`, `read` and `write` into messages
- Why a check in the open handler stops root when file mode bits do not
- How a timer pulse in the same dispatch loop turns a missing heartbeat into a safe state

### What you'll need

- The QNX 8.0 Quick Start Target Image (QSTI) in QEMU, as in the
  [official QSTI codelab](https://qnx.github.io/codelabs/setup-qsti-qemu-on-ubuntu/), with an SSH
  session as `qnxuser`.
- This repository on the guest. If you did the first codelab, it is in `~/openplc-qnx` of root;
  otherwise run `apk add git` and `git clone https://github.com/aimanmalib/openplc-qnx.git ~/openplc-qnx`
  in a root shell.
- The QSTI's C compiler, `cc` (QNX clang). It is already on the image.
- About an hour. No PLC and no OpenPLC install are needed.

Open a root shell once with `sudo -i` and run every command there.

This codelab is also in Bahasa Melayu: [Output keadaan selamat sebagai resource manager QNX](https://aimanmalib.github.io/openplc-qnx/codelab/ms/resmgr-safe-state/).

## Get the code and build it
Duration: 5:00

The whole resource manager is one file of under 200 lines, `codelab/src/safe-state/safeout.c`. Copy
it into a work folder under `/tmp`, where `qnxuser` can enter too (later steps run commands as
`qnxuser`):

```sh
mkdir -p /tmp/safe-state
cp ~/openplc-qnx/codelab/src/safe-state/safeout.c /tmp/safe-state/
```

Build it on the guest with warnings as errors:

```sh
cd /tmp/safe-state
cc -Wall -Wextra -Werror -o safeout safeout.c
ls safeout
```

### What you should see

No compiler output, then `safeout`. The next steps read the file part by part, then run it.

## How a resource manager starts
Duration: 7:00

The top of the file holds the whole state of the output in a few variables. There is one output,
so there is no structure to look up: `value` is the output, `tripped` remembers a missed heartbeat,
and `owner` and `timeout_s` come from the command line.

```c
/* SPDX-License-Identifier: GPL-3.0-only
 * safeout: one output as a file, written only by its owner, forced off when its heartbeat stops.
 * Codelab "A safe-state output as a QNX resource manager" (codelab/en/resmgr-safe-state.md).
 * Educational prototype, not for controlling real machinery. */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
struct _iofunc_ocb;
#define RESMGR_OCB_T struct _iofunc_ocb /* handlers get the iofunc OCB, with its offset */
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/neutrino.h>

static int value;                /* the output: 0 = off, the safe state; 1 = on */
static int tripped;              /* 1 after a missed heartbeat, until the owner writes "reset" */
static uid_t owner = (uid_t)-1;  /* -u: the only user who may open it for writing */
static int timeout_s;            /* -t: seconds between writes before the output is forced off */
static timer_t deadline;         /* fires a pulse when no write came in time */
static iofunc_attr_t attr;       /* owner, mode and times of /dev/safeout */

static int io_open(resmgr_context_t *ctp, io_open_t *msg, RESMGR_HANDLE_T *handle, void *extra);
static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb);
static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb);
static int on_deadline(message_context_t *ctp, int code, unsigned flags, void *handle);
static void arm(void);
```

`main()` reads the options, then does what every QNX resource manager does:

- `dispatch_create()` makes a channel, the place where messages to this process arrive.
- `iofunc_func_init()` fills two tables with the default handlers for every message. Three
  entries are replaced: `open`, `read` and `write`.
- `iofunc_attr_init()` describes the file: mode `0644`, owner from `-u`.
- `resmgr_attach()` asks the process manager to send every message for `/dev/safeout` to this
  channel. From here, `open("/dev/safeout")` in any process becomes a message to this one.
- The `for` loop waits for a message (`dispatch_block()`) and calls the matching handler
  (`dispatch_handler()`). One thread serves everything, so the handlers never race.

The heartbeat timer in the middle is for step 6.

```c
int main(int argc, char **argv)
{
    const char *path = "/dev/safeout";
    int opt;
    while ((opt = getopt(argc, argv, "u:t:p:")) != -1)
    {
        if (opt == 'u')
            owner = (uid_t)atoi(optarg);
        else if (opt == 't')
            timeout_s = atoi(optarg);
        else if (opt == 'p')
            path = optarg;
        else
        {
            fprintf(stderr, "usage: safeout [-u owner-uid] [-t heartbeat-seconds] [-p path]\n");
            return 2;
        }
    }

    dispatch_t *dpp = dispatch_create();
    resmgr_connect_funcs_t connect_funcs;
    resmgr_io_funcs_t io_funcs;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
    connect_funcs.open = io_open;
    io_funcs.read = io_read;
    io_funcs.write = io_write;

    iofunc_attr_init(&attr, S_IFNAM | 0644, NULL, NULL);
    if (owner != (uid_t)-1)
        attr.uid = owner;
    if (!dpp || resmgr_attach(dpp, NULL, path, _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &attr) == -1)
    {
        perror("safeout: resmgr_attach");
        return 1;
    }

    if (timeout_s > 0)
    {
        int code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_deadline, NULL);
        int coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
        struct sigevent ev;
        SIGEV_PULSE_INIT(&ev, coid, SIGEV_PULSE_PRIO_INHERIT, code, 0);
        if (code == -1 || coid == -1 || timer_create(CLOCK_MONOTONIC, &ev, &deadline) == -1)
        {
            perror("safeout: heartbeat timer");
            return 1;
        }
        arm();
    }

    printf("safeout: %s ready\n", path);
    fflush(stdout);
    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;)
    {
        if (dispatch_block(ctp) != NULL)
            dispatch_handler(ctp);
    }
}
```

### What you should see

Nothing to run in this step. Note the order: options, tables, attach, loop.

## Read and write the output
Duration: 7:00

`io_read()` answers a read. It prints the output into a small buffer (`1`, or `0 tripped` after a
missed heartbeat) and returns the part after the reader's offset, so `cat` reads it once and stops.
The buffer is `static` because the reply is sent after the handler returns.

```c
static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;

    static char text[32];
    int len = snprintf(text, sizeof text, "%d%s\n", value, tripped ? " tripped" : "");
    size_t off = (size_t)ocb->offset < (size_t)len ? (size_t)ocb->offset : (size_t)len;
    size_t n = (size_t)len - off;
    if (n > msg->i.nbytes)
        n = msg->i.nbytes;
    ocb->offset += (off_t)n;
    _IO_SET_READ_NBYTES(ctp, n);
    return _RESMGR_PTR(ctp, text + off, n);
}
```

`io_write()` takes at most a few bytes with `resmgr_msgget()`, accepts `0`, `1` or `reset`, and
refuses anything else with `EINVAL`. Every accepted write also calls `arm()`, the heartbeat of
step 6. The `tripped` lines are for step 8.

```c
static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;

    char text[8] = "";
    size_t nbytes = _IO_WRITE_GET_NBYTES(msg);
    if (nbytes == 0 || nbytes >= sizeof text)
        return EINVAL;
    if (resmgr_msgget(ctp, text, nbytes, sizeof msg->i) != (ssize_t)nbytes)
        return EIO;

    if (strcmp(text, "reset\n") == 0 || strcmp(text, "reset") == 0)
        tripped = 0;
    else if (text[0] == '0' || text[0] == '1')
    {
        if (tripped && text[0] == '1')
            return EBUSY;
        value = text[0] - '0';
    }
    else
        return EINVAL;

    arm();
    _IO_SET_WRITE_NBYTES(ctp, nbytes);
    return EOK;
}
```

Start it with no options: no owner check and no heartbeat. `$!` keeps its process ID for `kill`, and `waitfor` returns when the path exists.

```sh
cd /tmp/safe-state
./safeout &
safeout_pid=$!
waitfor /dev/safeout
cat /dev/safeout
echo 1 > /dev/safeout
cat /dev/safeout
echo 7 > /dev/safeout || echo "7 refused"
kill "$safeout_pid"
```

### What you should see

`safeout: /dev/safeout ready`, then `0`, then `1` after the write. Writing `7` fails with
`Invalid argument`, the `EINVAL` from `io_write()`. The last line stops the resource manager, and
`/dev/safeout` disappears with it.

## Only the owner may write
Duration: 8:00

File mode bits do not stop root. A PLC output should take commands from one program only, so
`io_open()` checks who is opening the file before the default handler sees it. When the open
asks for write access and `-u` was given, it reads the client's credentials with
`ConnectClientInfo()` and refuses any other user with `EACCES`. Reading stays open to everyone.

```c
static int io_open(resmgr_context_t *ctp, io_open_t *msg, RESMGR_HANDLE_T *handle, void *extra)
{
    (void)handle;
    if ((msg->connect.ioflag & _IO_FLAG_WR) && owner != (uid_t)-1)
    {
        struct _client_info info;
        if (ConnectClientInfo(ctp->info.scoid, &info, 0) == -1)
            return errno;
        if (info.cred.euid != owner)
            return EACCES;
    }
    return iofunc_open_default(ctp, msg, &attr, extra);
}
```

Start it with `qnxuser` as the owner, then try to write as root, as `qnxuser` (`on -u` runs a
command as another user), and read as `qnxuser`:

```sh
cd /tmp/safe-state
./safeout -u "$(id -u qnxuser)" &
safeout_pid=$!
waitfor /dev/safeout
ls -l /dev/safeout
echo 1 > /dev/safeout || echo "root refused"
on -u qnxuser sh -c 'echo 1 > /dev/safeout' && echo "owner wrote 1"
on -u qnxuser cat /dev/safeout
kill "$safeout_pid"
```

### What you should see

`ls -l` shows the file owned by `qnxuser` with mode `rw-r--r--`. The mode bits alone would let root
write. Root's write fails with `Permission denied` (`EACCES`), then `owner wrote 1`, and `qnxuser`
reads `1`.

## Force the safe state when the heartbeat stops
Duration: 7:00

The owner proves it is alive by writing. With `-t`, `main()` creates a timer whose expiry is a
pulse, a small message, sent to the same channel as the file messages (`pulse_attach()`,
`message_connect()`, `SIGEV_PULSE_INIT`, `timer_create()`). `arm()` restarts the timer, and every
accepted write calls it. If no write comes within the timeout, the pulse arrives and
`on_deadline()` turns the output off and sets `tripped`.

```c
static void arm(void)
{
    if (timeout_s <= 0)
        return;
    struct itimerspec its = {.it_value = {.tv_sec = timeout_s}};
    timer_settime(deadline, 0, &its, NULL);
}

static int on_deadline(message_context_t *ctp, int code, unsigned flags, void *handle)
{
    (void)ctp, (void)code, (void)flags, (void)handle;
    if (!tripped)
    {
        value = 0;
        tripped = 1;
        fprintf(stderr, "safeout: no write for %d s, output forced to 0\n", timeout_s);
    }
    return 0;
}
```

The pulse goes through the same `dispatch_block()` loop as `open`, `read` and `write`. There is no
second thread and no lock, and a write that arrives first restarts the timer before the pulse is
due.

### What you should see

Nothing to run in this step. Find the three places that touch the timer: `timer_create()` in
`main()`, `arm()` in `io_write()`, and `on_deadline()`.

## Watch the safe state
Duration: 8:00

Start it with an owner and a two second heartbeat. The writer is a loop that writes `1` every
second as `qnxuser`, like a PLC refreshing its output on every scan. Then kill the writer as if
it had crashed:

```sh
cd /tmp/safe-state
./safeout -u "$(id -u qnxuser)" -t 2 &
safeout_pid=$!
waitfor /dev/safeout
on -u qnxuser sh -c 'while :; do echo 1; sleep 1; done > /dev/safeout' &
writer=$!
sleep 4
cat /dev/safeout
kill -9 "$writer"
sleep 3
cat /dev/safeout
```

### What you should see

`1` while the writer runs. After the kill, `safeout` prints `no write for 2 s, output forced to 0`,
and the file reads `0 tripped`. Nothing had to notice the crash: the missing writes were enough.
Leave `safeout` running for the next step.

## Recover on purpose
Duration: 6:00

After a trip, the output must not come back on by itself when a writer returns. Look at
`io_write()` again: while `tripped` is set, a `1` is refused with `EBUSY`. Writing `0` is still
accepted. Only `reset` clears the trip, and the owner must then keep writing:

```sh
on -u qnxuser sh -c 'echo 1 > /dev/safeout' || echo "1 refused while tripped"
on -u qnxuser sh -c 'echo reset > /dev/safeout; echo 1 > /dev/safeout'
cat /dev/safeout
sleep 3
cat /dev/safeout
```

### What you should see

`Resource busy` and `1 refused while tripped`, then `1` after the reset. Nobody writes after that,
so three seconds later the output reads `0 tripped` again.

## Clean up
Duration: 2:00

```sh
kill "$safeout_pid"
sleep 1
ls /dev/safeout || echo "safeout stopped"
```

### What you should see

`No such file or directory` and `safeout stopped`. The path lived only as long as the process that
attached it.

## How OpenPLC on QNX uses the same parts
Duration: 3:00

The first codelab's `/dev/openplc` is the same kind of resource manager, built into the PLC
runtime as a plugin (`plugins/qnx_resmgr/qnx_resmgr_dev.c`). Its `io_open()` refuses writes to
outputs for root too, and its service thread runs at a fixed priority below the PLC scan. The
port's watchdog (`port/qnx/watchdog/openplc-wd.c`) is a separate process with the same loop: the
runtime sends it one pulse per scan, its own timer sends it a pulse every tick, and when the scan
pulses stop it marks the plant tripped so the outputs are held safe.

The structure of `safeout` follows the safe-output example of the
[QNX-PLC](https://github.com/bartoszmilewski-engineeringsupport/qnx-plc) project (MIT). The code
here is written for this codelab.

## Next steps
Duration: 3:00

- Add a second file, `/dev/safeout/state`, that reads `ok` or `tripped`, using
  `_RESMGR_FLAG_DIR` and a lookup on `msg->connect.path` as in `qnx_resmgr_dev.c`.
- Restrict `reset` to a different user than the writer, so the program that tripped cannot clear
  its own trip.
- Run the full PLC with the first codelab,
  [Run an open-source PLC on QNX 8.0](https://aimanmalib.github.io/openplc-qnx/codelab/en/).
- Read about resource managers in the
  [QNX 8.0 documentation](https://www.qnx.com/developers/docs/8.0/) (Getting Started with QNX
  Neutrino, "Resource Managers").
