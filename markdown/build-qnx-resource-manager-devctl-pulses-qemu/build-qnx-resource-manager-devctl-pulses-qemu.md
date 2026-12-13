id: build-qnx-resource-manager-devctl-pulses-qemu
title: Build a QNX Resource Manager with devctl and Pulses on QNX 8.0 in QEMU
summary: Write a small QNX 8.0 resource manager that publishes /dev/ticker, counts periodic timer pulses, and is controlled with custom devctl() commands, then build it with qcc and run it on the QSTI in QEMU.
categories: Getting Started
tags: intermediate
platforms: QEMU
published: 2026-12-13
featured: false
status: published
authors: Zidan Pratama
feedback_link: https://github.com/qnx/codelabs/issues

# Build a QNX Resource Manager with devctl and Pulses on QNX 8.0 in QEMU

## Introduction
Duration: 2:00

On QNX, drivers and system services are ordinary processes called **resource managers**. A resource manager takes over a pathname such as `/dev/ticker`. Any program can then use it with `open()`, `read()` and `devctl()`, and the microkernel turns those calls into messages.

In this codelab you will build **ticker**, a small resource manager that:

* publishes **`/dev/ticker`**, which returns `count=<n> period_ms=<p>` when you `cat` it
* counts **pulses** from a periodic POSIX timer, received in the same loop that serves clients
* adds **custom `devctl()` commands** to read the count, change the period at run time, and reset the counter
* comes with **tickerctl**, a client that uses those commands

### What you'll learn

* How the dispatch layer (`dispatch_create()`, `dispatch_block()`, `dispatch_handler()`) drives a resource manager
* How to write `io_read` and `io_devctl` handlers safely (length checks, `_IO_INPUT_PAYLOAD`, `_RESMGR_PTR`)
* How to define devctl command codes with `__DIOT`, `__DIOF` and `__DION`
* How to deliver timer events as pulses with `pulse_attach()`, `message_connect()` and `SIGEV_PULSE_INIT`
* How to cross-compile with `qcc` and run on the Quick Start Target Image (QSTI) in QEMU

### What you'll need

* A free non-commercial QNX license and QNX SDP 8.0, installed through the QNX Software Center. See [Get a non-commercial QNX license](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/index.html).
* The QSTI running in QEMU. See [Running the QSTI on QEMU using Ubuntu](https://qnx.github.io/codelabs/setup-qsti-qemu-on-ubuntu/index.html).
* A Linux host with a terminal, plus basic C knowledge.

---

## Set Up Your Environment
Duration: 3:00

1. Source the SDP environment in every terminal where you build. This sets `QNX_HOST` and `QNX_TARGET` and puts `qcc` on your `PATH`:

    ```bash
    source ~/qnx800/qnxsdp-env.sh
    qcc -V 2>&1 | head -5     # lists the available targets, e.g. gcc_ntox86_64
    ```

2. Create a project folder:

    ```bash
    mkdir -p ~/ticker && cd ~/ticker
    ```

3. Boot the QSTI in QEMU and note its IP address. You will copy files to it with `scp` and log in with `ssh`. The examples below use `qnxuser@<target-ip>`.

> aside positive
> The QSTI image for QEMU is `x86_64`, so this codelab builds with `-Vgcc_ntox86_64`. For a Raspberry Pi target, use `-Vgcc_ntoaarch64le` instead.

---

## Define the devctl Interface
Duration: 3:00

A **devctl** is a device-specific command, much like `ioctl()`. Each command code encodes the direction of the data and its size:

| Macro | Data flow |
|---|---|
| `__DION(class, nr)` | no data |
| `__DIOT(class, nr, type)` | client **to** driver |
| `__DIOF(class, nr, type)` | driver **to** (from) client |
| `__DIOTF(class, nr, type)` | both directions |

The server and the client share this header. Create **`ticker.h`**:

```c
/* ticker.h - shared devctl commands for the /dev/ticker resource manager */
#ifndef TICKER_H
#define TICKER_H

#include <stdint.h>
#include <devctl.h>

#define TICKER_PATH "/dev/ticker"

/* __DIOF: data From the driver, __DIOT: data To the driver, __DION: no data */
#define DCMD_TICKER_GET_COUNT   __DIOF(_DCMD_MISC, 0x01, uint64_t)
#define DCMD_TICKER_GET_PERIOD  __DIOF(_DCMD_MISC, 0x02, uint32_t)
#define DCMD_TICKER_SET_PERIOD  __DIOT(_DCMD_MISC, 0x03, uint32_t)
#define DCMD_TICKER_RESET       __DION(_DCMD_MISC, 0x04)

#define TICKER_PERIOD_MIN_MS    10u
#define TICKER_PERIOD_MAX_MS    10000u

#endif
```

---

## Write the Resource Manager Skeleton
Duration: 5:00

Every resource manager follows the same four steps:

1. **`dispatch_create()`** creates a channel and a dispatch handle.
2. **`iofunc_func_init()`** fills the connect and I/O handler tables with POSIX defaults. You then override the handlers you need (`read`, `devctl`).
3. **`iofunc_attr_init()`** initialises the attribute structure for the device: its type, permissions and size.
4. **`resmgr_attach()`** takes over the pathname `/dev/ticker`.

After that, the loop `dispatch_block()` / `dispatch_handler()` waits for a message and calls the right handler.

Look at `main()` in the complete file in the next step. Sections 1 and 4 are exactly this skeleton.

> aside negative
> Taking over a pathname needs the `PROCMGR_AID_PATHSPACE` ability, which root has by default. If `resmgr_attach()` fails with `EPERM`, run the server as root.

---

## Add Pulses from a Periodic Timer
Duration: 5:00

A **pulse** is a tiny, non-blocking message: an 8-bit code plus a 32-bit value. It is how the kernel tells a server that a timer has fired, without signals or extra threads.

To receive pulses in the **same** dispatch loop that serves clients:

* **`pulse_attach(dpp, 0, TICK_PULSE_CODE, tick_handler, NULL)`** tells the dispatch layer to call `tick_handler()` whenever a pulse with this code arrives.
* **`message_connect(dpp, MSG_FLAG_SIDE_CHANNEL)`** creates a connection to our own channel, which the timer uses to deliver pulses.
* **`SIGEV_PULSE_INIT(&ev, coid, SIGEV_PULSE_PRIO_INHERIT, TICK_PULSE_CODE, 0)`** describes the event "send this pulse on that connection".
* **`timer_create(CLOCK_MONOTONIC, &ev, &timer_id)`** and **`timer_settime()`** make the timer periodic.

Now create the complete server, **`ticker.c`**:

```c
/* ticker.c - a QNX 8.0 resource manager that counts periodic timer pulses.
 *
 *   cat /dev/ticker                     -> "count=42 period_ms=500"
 *   devctl(DCMD_TICKER_SET_PERIOD, ...) -> change the period at run time
 */
/* <sys/iofunc.h> must come before <sys/dispatch.h> so RESMGR_OCB_T is iofunc_ocb_t (QNX 8.0) */
#include <sys/iofunc.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>

#include "ticker.h"

#define TICK_PULSE_CODE (_PULSE_CODE_MINAVAIL + 1)

static resmgr_connect_funcs_t connect_funcs;
static resmgr_io_funcs_t      io_funcs;
static iofunc_attr_t          attr;

static uint64_t tick_count;
static uint32_t period_ms = 500;
static timer_t  timer_id;
static char     text[64];

/* Program the periodic timer (one-shot value = interval = period). */
static int arm_timer(uint32_t ms)
{
    struct itimerspec its;
    memset(&its, 0, sizeof its);
    its.it_value.tv_sec     = ms / 1000;
    its.it_value.tv_nsec    = (long)(ms % 1000) * 1000000L;
    its.it_interval         = its.it_value;
    return timer_settime(timer_id, 0, &its, NULL);
}

/* Called by the dispatch layer every time our timer pulse arrives. */
static int tick_handler(message_context_t *ctp, int code, unsigned flags, void *handle)
{
    (void)ctp; (void)code; (void)flags; (void)handle;
    tick_count++;
    return 0;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int status;
    if ((status = iofunc_read_verify(ctp, msg, ocb, NULL)) != EOK) {
        return status;
    }
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) {
        return ENOSYS;
    }
    if (ocb->offset == 0) {         /* new snapshot at the start of each read pass */
        snprintf(text, sizeof text, "count=%llu period_ms=%u\n",
                 (unsigned long long)tick_count, period_ms);
        ocb->attr->nbytes = (off_t)strlen(text);
    }
    size_t nleft  = (size_t)(ocb->attr->nbytes - ocb->offset);
    size_t nbytes = _IO_READ_GET_NBYTES(msg);
    if (nbytes > nleft) {
        nbytes = nleft;
    }
    if (nbytes == 0) {
        _IO_SET_READ_NBYTES(ctp, 0);
        return _RESMGR_NPARTS(0);
    }
    SETIOV(ctp->iov, text + ocb->offset, nbytes);
    _IO_SET_READ_NBYTES(ctp, nbytes);
    ocb->offset += (off_t)nbytes;
    return _RESMGR_NPARTS(1);
}

static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_devctl_default(ctp, msg, ocb);
    if (status != _RESMGR_DEFAULT) {
        return status;              /* a standard DCMD_ALL_* command was handled */
    }
    if (ctp->rcvid == 0) {
        return EINVAL;              /* refuse combine messages */
    }
    void    *data   = _IO_INPUT_PAYLOAD(msg);
    size_t   in_len = (size_t)ctp->size - sizeof(msg->i);
    size_t   nbytes = 0;
    uint32_t ms;

    switch (msg->i.dcmd) {
    case DCMD_TICKER_GET_COUNT:
        memcpy(_IO_OUTPUT_PAYLOAD(msg), &tick_count, sizeof tick_count);
        nbytes = sizeof tick_count;
        break;
    case DCMD_TICKER_GET_PERIOD:
        memcpy(_IO_OUTPUT_PAYLOAD(msg), &period_ms, sizeof period_ms);
        nbytes = sizeof period_ms;
        break;
    case DCMD_TICKER_SET_PERIOD:
        if (in_len < sizeof ms) {
            return EBADMSG;
        }
        memcpy(&ms, data, sizeof ms);
        if (ms < TICKER_PERIOD_MIN_MS || ms > TICKER_PERIOD_MAX_MS) {
            return EINVAL;
        }
        period_ms = ms;
        if (arm_timer(period_ms) == -1) {
            return errno;
        }
        break;
    case DCMD_TICKER_RESET:
        tick_count = 0;
        break;
    default:
        return ENOSYS;
    }
    memset(&msg->o, 0, sizeof msg->o);
    msg->o.nbytes = (uint32_t)nbytes;
    return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o + nbytes);
}

int main(void)
{
    dispatch_t *dpp = dispatch_create();
    if (dpp == NULL) {
        perror("dispatch_create");
        return EXIT_FAILURE;
    }

    /* 1. Resource manager: handlers + attribute + path */
    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max   = 1;
    rattr.msg_max_size = 2048;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.read   = io_read;
    io_funcs.read64 = io_read;
    io_funcs.devctl = io_devctl;
    iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);
    if (resmgr_attach(dpp, &rattr, TICKER_PATH, _FTYPE_ANY, 0,
                      &connect_funcs, &io_funcs, &attr) == -1) {
        perror("resmgr_attach");
        return EXIT_FAILURE;
    }

    /* 2. Pulses: route our pulse code to tick_handler, and get a
     *    connection to our own channel that the timer can deliver on. */
    if (pulse_attach(dpp, 0, TICK_PULSE_CODE, tick_handler, NULL) == -1) {
        perror("pulse_attach");
        return EXIT_FAILURE;
    }
    int coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
    if (coid == -1) {
        perror("message_connect");
        return EXIT_FAILURE;
    }

    /* 3. A periodic timer that delivers TICK_PULSE_CODE */
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, SIGEV_PULSE_PRIO_INHERIT, TICK_PULSE_CODE, 0);
    if (timer_create(CLOCK_MONOTONIC, &ev, &timer_id) == -1 || arm_timer(period_ms) == -1) {
        perror("timer");
        return EXIT_FAILURE;
    }

    /* 4. One loop serves open/read/devctl messages AND pulses */
    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    printf("ticker: serving %s, period %u ms\n", TICKER_PATH, period_ms);
    for (;;) {
        if ((ctp = dispatch_block(ctp)) == NULL) {
            perror("dispatch_block");
            return EXIT_FAILURE;
        }
        dispatch_handler(ctp);
    }
}
```

Points to notice in the handlers:

* `io_read` calls `iofunc_read_verify()` first, takes a fresh snapshot at offset 0, and returns data with `SETIOV` and `_IO_SET_READ_NBYTES`. That way `cat` stops at end-of-file.
* `io_devctl` gives standard `DCMD_ALL_*` commands to `iofunc_devctl_default()`. It refuses combine messages (`ctp->rcvid == 0`) and **checks the input length** before reading `_IO_INPUT_PAYLOAD(msg)`. It also **validates** the requested period (10–10000 ms) and returns errors such as `EINVAL` or `ENOSYS` as plain `errno` values.
* Replies put the data right after the `io_devctl_t` header and are sent with `_RESMGR_PTR()`.

---

## Write the Client
Duration: 3:00

The client sees an ordinary file. `devctl()` sends the command and copies the data back. Create **`tickerctl.c`**:

```c
/* tickerctl.c - client for /dev/ticker using devctl() */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <devctl.h>

#include "ticker.h"

int main(int argc, char **argv)
{
    int fd = open(TICKER_PATH, O_RDWR);
    if (fd == -1) {
        perror("open " TICKER_PATH);
        return EXIT_FAILURE;
    }
    int rc = EOK;
    if (argc >= 3 && strcmp(argv[1], "period") == 0) {
        uint32_t ms = (uint32_t)strtoul(argv[2], NULL, 10);
        rc = devctl(fd, DCMD_TICKER_SET_PERIOD, &ms, sizeof ms, NULL);
    } else if (argc >= 2 && strcmp(argv[1], "reset") == 0) {
        rc = devctl(fd, DCMD_TICKER_RESET, NULL, 0, NULL);
    } else {
        uint64_t count = 0;
        uint32_t ms = 0;
        rc = devctl(fd, DCMD_TICKER_GET_COUNT, &count, sizeof count, NULL);
        if (rc == EOK) {
            rc = devctl(fd, DCMD_TICKER_GET_PERIOD, &ms, sizeof ms, NULL);
        }
        if (rc == EOK) {
            printf("count=%llu period_ms=%u\n", (unsigned long long)count, ms);
        }
    }
    if (rc != EOK) {
        fprintf(stderr, "tickerctl: %s\n", strerror(rc));
    }
    close(fd);
    return rc == EOK ? EXIT_SUCCESS : EXIT_FAILURE;
}
```

---

## Build with qcc
Duration: 2:00

```bash
cd ~/ticker
qcc -Vgcc_ntox86_64 -std=gnu11 -Wall -Wextra -O2 -o ticker    ticker.c
qcc -Vgcc_ntox86_64 -std=gnu11 -Wall -Wextra -O2 -o tickerctl tickerctl.c
file ticker tickerctl     # should report an x86-64 ELF executable for QNX
```

No extra libraries are needed. The resource manager, dispatch, timer and devctl functions are all in `libc`.

---

## Run on the QSTI in QEMU
Duration: 5:00

1. Copy the programs to the target:

    ```bash
    scp ticker tickerctl qnxuser@<target-ip>:/tmp/
    ssh qnxuser@<target-ip>
    ```

2. On the target, start the resource manager in the background as root:

    ```bash
    cd /tmp
    ./ticker &
    ls -l /dev/ticker
    ```

3. Read it like a file, a few times:

    ```bash
    cat /dev/ticker
    sleep 2
    cat /dev/ticker
    ```

    The count goes up by about 2 per second, because the default period is 500 ms.

4. Use the devctl commands:

    ```bash
    ./tickerctl                 # count=... period_ms=500
    ./tickerctl period 100      # speed up
    ./tickerctl reset
    sleep 1; ./tickerctl        # roughly 10 ticks
    ./tickerctl period 5        # rejected: tickerctl: Invalid argument
    ```

5. See how QNX views your server:

    ```bash
    pidin -p ticker             # threads and their state (RECEIVE = waiting for messages)
    slay ticker                 # stop it; /dev/ticker disappears
    ```

> aside positive
> Your resource manager is just a process. If it crashes, only `/dev/ticker` goes away. The kernel and every other service keep running. That is the microkernel advantage.

---

## Troubleshooting
Duration: 2:00

* **`resmgr_attach: Operation not permitted`**: run `ticker` as root. Taking over a path needs `PROCMGR_AID_PATHSPACE`.
* **`tickerctl: Function not implemented` (`ENOSYS`)**: the client and server were built from different versions of `ticker.h`. Rebuild both.
* **`qcc: command not found`**: source `~/qnx800/qnxsdp-env.sh` in this terminal.
* **The count does not increase**: check that `pulse_attach()` and `SIGEV_PULSE_INIT()` use the same pulse code, and that the timer was armed (`timer_settime()` returned 0).

---

## Congratulations
Duration: 1:00

You built a QNX 8.0 resource manager that:

* owns a pathname and answers `read()` and `devctl()`
* handles periodic **timer pulses** in its single dispatch loop
* validates every client request

### Next steps

* Add an `io_write` handler so that `echo 250 > /dev/ticker` sets the period.
* Use `dispatch_create_channel()` and a thread pool (`thread_pool_create()`) to serve many clients at once.
* Drop privileges after `resmgr_attach()` with `procmgr_ability()`.
* Read more in the QNX documentation chapter *Writing a Resource Manager*.
