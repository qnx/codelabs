id: qnx-resmgr-telemetry
title: Turn a Real-Time System into Files with a QNX 8.0 Resource Manager
summary: Build a SCHED_FIFO shared-memory producer and a resource manager that exposes live telemetry and a safe control file under /dev, then test it in a QNX 8.0 QEMU image.
categories: Real-Time Systems, System Programming
tags: intermediate
platforms: QEMU, QNX 8.0
published: 2026-12-09
status: published
authors: Vivek Yarra
feedback_link: https://github.com/qnx/codelabs/issues


# Turn a Real-Time System into Files with a QNX 8.0 Resource Manager

## Overview
Duration: 3:00

A real-time control loop is usually the last place you want to add a socket server, a JSON parser or a web stack. Yet operators still need to **see** what the loop is doing and **change** a few parameters safely.

QNX has an old, elegant answer: put the real-time part in one process, and expose it to the world as **files** through a *resource manager* (resmgr). Any tool that can `open()`, `read()` and `write()` -- `cat`, `echo`, a shell script, a Python program, an SSH session -- can then monitor and control the system. This is exactly how [Ballast](https://github.com/vivekyarra/ballast), the project this codelab is distilled from, exposes `/dev/ballast/status` and `/dev/ballast/mode`.

In this codelab you will build a small, self-contained version from scratch:

```text
 telemetry-producer                         telemetry-rm
 (SCHED_FIFO 50, pinned to CPU 1)           (resource manager, normal priority)
 1 kHz: freq + power -> shared memory ====> /dev/telemetry/status   cat   (read-only)
                  ^                         /dev/telemetry/mode     echo  (read/write)
                  +---- mode command -------------+
```

### What you'll learn

* How to run a periodic sampling thread with **SCHED_FIFO**, pin it to a CPU with **`ThreadCtl(_NTO_TCTL_RUNMASK)`** and sleep on **high-resolution timers** with **`procmgr_timer_tolerance()`**
* How to share data between processes with **POSIX shared memory** and a lock-free **sequence lock**
* How a QNX **resource manager** is structured: `dispatch_create`, `resmgr_attach`, `iofunc_func_init`, `iofunc_attr_init`, `io_read`, `io_write`
* The details that make `cat` and `echo` work: **offset handling**, `_IO_SET_READ_NBYTES`, `_RESMGR_PTR`, `_IO_SET_WRITE_NBYTES`, `resmgr_msgget`, `iofunc_read_verify`, `iofunc_write_verify`, and returning `EINVAL` for bad input
* How to build with `qcc` for QNX 8.0, package everything into a **`mkqnximage` QEMU image**, and test over SSH
* How to restrict who may write the control file with **file ownership and permissions**, and what to do next with QNX security policies

### What you'll need

* QNX Software Development Platform (SDP) **8.0** installed on a Linux host or WSL2 (this codelab uses `~/qnx800`), with a [QNX Everywhere non-commercial license](https://www.qnx.com/products/everywhere/)
* `qemu-system-x86_64`, `ssh` and `bash` on the same host
* About 45 minutes and basic C

### Source code
Every file is printed in full below. The same files are in the `src` folder next to this codelab (`telemetry.h`, `producer.c`, `telemetry-rm.c`, `build.sh`, `build_image.sh`), so you can copy them instead of typing.

---

## Prerequisites and QNX 8.0 facts
Duration: 4:00

### Set up the toolchain

```bash
source ~/qnx800/qnxsdp-env.sh
qcc -V 2>&1 | grep gcc_ntox86_64     # the x86_64 target must be listed
```

### Three QNX 8.0 facts you will hit

Read these now; they explain design choices later on.

1. **QNX 8.0 has no adaptive partitioning scheduler (APS).** If you used APS to protect a critical process from a busy one on QNX 7.x, on 8.0 you combine other mechanisms: fixed priorities (**SCHED_FIFO**), **CPU run masks** to give critical threads their own cores, and **SCHED_SPORADIC** budgets to cap best-effort work. This codelab uses FIFO plus a run mask. (Ballast also caps its web gateway with SCHED_SPORADIC.)
2. **`ClockPeriod()` is not supported on QNX 8.0.** On older releases you shortened the system tick to get finer timers. On 8.0 you keep the default tick and ask for **high-resolution timers** with `procmgr_timer_tolerance()`, which sets how much a timer expiry may be delayed (coalesced) for the process. A tolerance of 10 microseconds means "wake me within 10 us of my deadline".
3. **Nested virtualization (QEMU+KVM inside WSL2) breaks the guest clock.** QNX mis-calibrates the TSC and guest time can run several times too fast. The fix is to tell `startup-x86` the real cycle counter frequency with `-f <Hz>`. Also the QEMU disk may appear later than `mkqnximage`'s default 5-second wait, so the boot script must wait longer for `/dev/hd0`. Both fixes are applied by `build_image.sh` (see the image step), exactly as in Ballast's `host/build_image.sh`.

> The microsecond-level latency numbers you will see under nested virtualization measure the *emulator*, not QNX. Treat them as a demonstration of the API, not a benchmark.

---

## Design the shared data
Duration: 3:00

The producer and the resource manager are separate processes. They meet in a POSIX shared memory object named `/telemetry`, which QNX shows as `/dev/shmem/telemetry`.

Why not have the resource manager do the sampling itself? Isolation. The sampling thread must never wait behind a client that is slow to read. A resource manager handles clients in its own thread, at its own priority, on its own core. The only thing connecting the two is memory.

Create a working directory and the shared header:

```bash
mkdir -p ~/telemetry/src && cd ~/telemetry/src
```

**telemetry.h**

```c
/*
 * telemetry.h - layout of the POSIX shared-memory object shared by the
 * producer and the resource manager.
 */
#ifndef TELEMETRY_H
#define TELEMETRY_H

#include <stdint.h>
#include <stdatomic.h>

#define TM_SHM_NAME   "/telemetry"     /* appears as /dev/shmem/telemetry on QNX */
#define TM_RATE_HZ    1000u            /* producer update rate */

#define TM_MODE_BYPASS 0u
#define TM_MODE_ACTIVE 1u

typedef struct {
    uint32_t magic;                    /* TM_MAGIC when the producer is initialised */

    /* Sequence lock: odd while the producer is writing, even when stable. */
    _Atomic uint32_t seq;
    double   t_s;                      /* simulated time, seconds */
    double   freq_hz;                  /* grid frequency */
    double   power_mw;                 /* power at the point of connection */
    uint64_t ticks;                    /* number of samples produced */

    /* Producer-only diagnostics. */
    uint64_t late_ticks;               /* wake-ups later than 500 us */
    double   worst_late_us;            /* worst wake-up lateness seen */

    /* Command mailbox: written by the resource manager, read by the producer. */
    _Atomic uint32_t mode;             /* TM_MODE_* */
} tm_shm_t;

#define TM_MAGIC 0x54454C45u           /* "TELE" */

#endif
```

Key points:

* **One writer, many readers.** The producer owns `seq`, `t_s`, `freq_hz`, `power_mw`, `ticks`. A reader cannot take a mutex without risking *priority inversion*: it could block the FIFO thread. So we use a **sequence lock**: the writer makes `seq` odd, updates the data, then makes `seq` even. A reader copies the data and accepts it only if `seq` was even and unchanged. Readers retry; the writer never waits.
* **`mode` is the reverse channel.** It is a single atomic word written by the resource manager and read by the producer. A single atomic needs no lock.

---

## Write the real-time producer
Duration: 8:00

Create **producer.c**. It does four things: enable high-resolution timers, make the thread real-time, create the shared memory, and loop.

```c
/*
 * producer.c - simulated grid measurement written into shared memory at 1 kHz
 * by a SCHED_FIFO thread pinned to one CPU, on high-resolution timers.
 *
 * Build:  qcc -Vgcc_ntox86_64 -Wall -o telemetry-producer producer.c
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <sys/stat.h>

#include "telemetry.h"

#define RT_PRIO        50              /* SCHED_FIFO priority of the sampling thread */
#define RT_CPU_MASK    0x2u            /* run only on CPU 1 (bit 1) */
#define TIMER_TOL_NS   10000u          /* 10 us timer tolerance */

static tm_shm_t *shm_create(void)
{
    int fd = shm_open(TM_SHM_NAME, O_RDWR | O_CREAT, 0644);
    if (fd == -1) { perror("shm_open"); return NULL; }
    if (ftruncate(fd, sizeof(tm_shm_t)) == -1) { perror("ftruncate"); close(fd); return NULL; }
    tm_shm_t *s = mmap(NULL, sizeof *s, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);                          /* the mapping stays valid */
    if (s == MAP_FAILED) { perror("mmap"); return NULL; }
    memset(s, 0, sizeof *s);
    atomic_store(&s->mode, TM_MODE_ACTIVE);
    s->magic = TM_MAGIC;
    return s;
}

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

/* Publish one sample using the sequence lock (single writer). */
static void publish(tm_shm_t *s, double t, double f, double p)
{
    uint32_t q = atomic_load_explicit(&s->seq, memory_order_relaxed);
    atomic_store_explicit(&s->seq, q + 1, memory_order_release);   /* odd: writing */
    atomic_thread_fence(memory_order_seq_cst);
    s->t_s = t;
    s->freq_hz = f;
    s->power_mw = p;
    s->ticks++;
    atomic_thread_fence(memory_order_seq_cst);
    atomic_store_explicit(&s->seq, q + 2, memory_order_release);   /* even: stable */
}

int main(void)
{
    /* 1. High-resolution timers. QNX 8.0 has no ClockPeriod(); timer
     *    coalescing is controlled per process through the tolerance. */
    _Uint64t tol = TIMER_TOL_NS, old = 0;
    if (procmgr_timer_tolerance(0, &tol, &old) == -1)
        fprintf(stderr, "procmgr_timer_tolerance: %s\n", strerror(errno));
    else
        fprintf(stderr, "timer tolerance %llu ns (was %llu ns)\n",
                (unsigned long long)tol, (unsigned long long)old);

    /* 2. Real-time scheduling for this thread: FIFO, own CPU. */
    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = RT_PRIO;
    int r = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    if (r) fprintf(stderr, "SCHED_FIFO %d refused: %s (run as root)\n", RT_PRIO, strerror(r));
    if (ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)RT_CPU_MASK) == -1)
        fprintf(stderr, "runmask 0x%x refused: %s\n", RT_CPU_MASK, strerror(errno));

    tm_shm_t *s = shm_create();
    if (!s) return 1;

    const double dt = 1.0 / (double)TM_RATE_HZ;
    const double t0 = now_s() + dt;
    uint64_t n = 0;
    fprintf(stderr, "producer: %u Hz, /dev/shmem%s\n", TM_RATE_HZ, TM_SHM_NAME);

    for (;;) {
        /* 3. Sleep until an absolute deadline: no drift accumulates. */
        double due = t0 + (double)n * dt;
        struct timespec ts;
        ts.tv_sec = (time_t)due;
        ts.tv_nsec = (long)((due - (double)ts.tv_sec) * 1e9);
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) { }

        double late_us = (now_s() - due) * 1e6;
        if (late_us > s->worst_late_us) s->worst_late_us = late_us;
        if (late_us > 500.0) s->late_ticks++;

        /* 4. Simulate. In ACTIVE mode a "controller" damps the oscillation. */
        double t = (double)n * dt;
        double damp = atomic_load(&s->mode) == TM_MODE_ACTIVE ? 0.2 : 1.0;
        double osc = sin(2.0 * M_PI * 0.4 * t);
        double f = 60.0 + 0.08 * damp * osc;
        double p = 100.0 + 12.0 * damp * osc;
        publish(s, t, f, p);
        n++;
    }
}
```

### What to notice

* **`procmgr_timer_tolerance(0, &tol, &old)`** is process-wide, so call it before the work starts. The program prints the previous value (`0 ns` on our image) so you can see it took effect. If it fails, check that you run as `root`.
* **`pthread_setschedparam(..., SCHED_FIFO, ...)`** makes the thread run until it blocks or a higher priority thread becomes ready. Priority 50 is above ordinary threads (10) and below QNX system services.
* **`ThreadCtl(_NTO_TCTL_RUNMASK, mask)`** restricts the calling thread to the CPUs in `mask`. Bit 1 (`0x2`) means CPU 1. Other work, such as the resource manager, is free to use the remaining cores.
* **Absolute deadlines.** We compute `due = t0 + n * dt` and sleep with `TIMER_ABSTIME`. If one wake-up is late, the next is *not* pushed later; there is no cumulative drift.
* **The lateness counters** (`late_ticks`, `worst_late_us`) go into shared memory so you can read them from the status file in the testing step.
* **ACTIVE vs BYPASS.** The simulated "controller" damps the oscillation to 20% in ACTIVE mode. This makes the mode file visible: after you write to it, `frequency` swings measurably less.

---

## Write the resource manager
Duration: 10:00

A resource manager is an ordinary process that registers a **path** in the system's path space. When a client calls `open("/dev/telemetry/status")`, the QNX process manager routes it to your process as messages; the `iofunc` library implements the POSIX behaviours (permissions, open counts, `stat`, ...) and you override only what is special -- here, `read` and `write`.

Create **telemetry-rm.c**:

```c
/*
 * telemetry-rm.c - QNX resource manager exposing the shared-memory
 * measurement as files:
 *
 *   /dev/telemetry/status   read : formatted text
 *   /dev/telemetry/mode     read : "ACTIVE" | "BYPASS"
 *                           write: "ACTIVE" | "BYPASS"
 *
 * Build:  qcc -Vgcc_ntox86_64 -Wall -o telemetry-rm telemetry-rm.c
 */
/* Type the OCB argument of the io_* handlers (avoids pointer-type warnings). */
struct _iofunc_ocb;
typedef struct _iofunc_ocb iofunc_ocb_t;
#define RESMGR_OCB_T iofunc_ocb_t

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include "telemetry.h"

static tm_shm_t *S;

enum { N_STATUS, N_MODE, N_COUNT };
static const char *g_names[N_COUNT] = { "status", "mode" };
static iofunc_attr_t g_attr[N_COUNT];
static resmgr_connect_funcs_t g_cf;
static resmgr_io_funcs_t g_iof;

static tm_shm_t *shm_attach(void)
{
    int fd = shm_open(TM_SHM_NAME, O_RDWR, 0);
    if (fd == -1) { perror("shm_open (is telemetry-producer running?)"); return NULL; }
    tm_shm_t *s = mmap(NULL, sizeof *s, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (s == MAP_FAILED) { perror("mmap"); return NULL; }
    return s;
}

/* Take a consistent snapshot using the producer's sequence lock. */
static void snapshot(tm_shm_t *out)
{
    for (;;) {
        uint32_t a = atomic_load_explicit(&S->seq, memory_order_acquire);
        if (a & 1u) continue;
        out->t_s = S->t_s; out->freq_hz = S->freq_hz; out->power_mw = S->power_mw;
        out->ticks = S->ticks; out->late_ticks = S->late_ticks;
        out->worst_late_us = S->worst_late_us;
        atomic_thread_fence(memory_order_seq_cst);
        if (atomic_load_explicit(&S->seq, memory_order_acquire) == a) return;
    }
}

static const char *mode_str(void)
{
    return atomic_load(&S->mode) == TM_MODE_ACTIVE ? "ACTIVE" : "BYPASS";
}

/* Render the text for one file; returns its length. */
static int render(int which, char *buf, int cap)
{
    int n = 0;
    if (which == N_STATUS) {
        tm_shm_t v;
        snapshot(&v);
        n = snprintf(buf, (size_t)cap,
            "mode        %s\n"
            "time        %.3f s\n"
            "frequency   %.4f Hz\n"
            "power       %.2f MW\n"
            "samples     %llu\n"
            "late_ticks  %llu  worst %.1f us\n",
            mode_str(), v.t_s, v.freq_hz, v.power_mw,
            (unsigned long long)v.ticks,
            (unsigned long long)v.late_ticks, v.worst_late_us);
    } else {
        n = snprintf(buf, (size_t)cap, "%s\n", mode_str());
    }
    if (n < 0) n = 0;
    if (n > cap - 1) n = cap - 1;
    return n;
}

static int which_of(iofunc_ocb_t *ocb)
{
    for (int i = 0; i < N_COUNT; i++)
        if (ocb->attr == &g_attr[i]) return i;
    return -1;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, iofunc_ocb_t *ocb)
{
    int status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK) return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;

    char buf[512];
    int len = render(which_of(ocb), buf, (int)sizeof buf);

    off_t off = ocb->offset;
    size_t nbytes = 0;
    if (off < len) {
        nbytes = (size_t)(len - off);
        if (nbytes > msg->i.nbytes) nbytes = msg->i.nbytes;
    }
    ocb->offset += (off_t)nbytes;              /* so the next read returns EOF */
    if (nbytes) ocb->attr->flags |= IOFUNC_ATTR_ATIME;

    _IO_SET_READ_NBYTES(ctp, nbytes);
    return _RESMGR_PTR(ctp, buf + off, nbytes); /* the framework copies it out */
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, iofunc_ocb_t *ocb)
{
    int status = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (status != EOK) return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    if (which_of(ocb) != N_MODE) return EROFS;

    char in[32] = "";
    size_t n = _IO_WRITE_GET_NBYTES(msg);
    size_t take = n < sizeof in - 1 ? n : sizeof in - 1;
    if (resmgr_msgget(ctp, in, take, sizeof(msg->i)) == -1) return errno;
    in[take] = '\0';

    uint32_t m;
    if (!strncasecmp(in, "ACTIVE", 6)) m = TM_MODE_ACTIVE;
    else if (!strncasecmp(in, "BYPASS", 6)) m = TM_MODE_BYPASS;
    else return EINVAL;

    atomic_store(&S->mode, m);
    _IO_SET_WRITE_NBYTES(ctp, n);              /* tell the client everything was consumed */
    ocb->attr->flags |= IOFUNC_ATTR_MTIME | IOFUNC_ATTR_CTIME;
    return EOK;
}

int main(void)
{
    S = shm_attach();
    if (!S) return 1;

    dispatch_t *dpp = dispatch_create();
    if (!dpp) { perror("dispatch_create"); return 1; }

    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max = 1;
    rattr.msg_max_size = 4096;

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &g_cf, _RESMGR_IO_NFUNCS, &g_iof);
    g_iof.read = io_read;
    g_iof.write = io_write;

    for (int i = 0; i < N_COUNT; i++) {
        /* status: read-only for everyone. mode: owner (root) may write. */
        mode_t perms = (i == N_MODE) ? 0644 : 0444;
        iofunc_attr_init(&g_attr[i], S_IFNAM | perms, NULL, NULL);
        if (i == N_MODE && getenv("TM_MODE_GID")) {
            /* Step 7: let one group (in addition to root) write the mode file. */
            g_attr[i].gid = (gid_t)atoi(getenv("TM_MODE_GID"));
            g_attr[i].mode = S_IFNAM | 0664;
        }
        char path[64];
        snprintf(path, sizeof path, "/dev/telemetry/%s", g_names[i]);
        if (resmgr_attach(dpp, &rattr, path, _FTYPE_ANY, 0, &g_cf, &g_iof, &g_attr[i]) == -1) {
            perror(path);
            return 1;
        }
    }
    fprintf(stderr, "telemetry-rm: /dev/telemetry/{status,mode} ready\n");

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        if ((ctp = dispatch_block(ctp)) == NULL) { perror("dispatch_block"); return 1; }
        dispatch_handler(ctp);
    }
}
```

### The skeleton in `main()`

1. `dispatch_create()` makes the dispatch handle, the object that owns the channel and the path registrations.
2. `iofunc_func_init()` fills two function tables -- *connect* functions (open, unlink, ...) and *I/O* functions (read, write, stat, ...) -- with the library defaults.
3. We replace just two entries: `g_iof.read = io_read; g_iof.write = io_write;`.
4. `iofunc_attr_init()` creates one **attribute structure per file**. It holds the mode, owner, size and timestamps. `S_IFNAM` is the "special named" file type used for resource manager entries.
5. `resmgr_attach()` registers `/dev/telemetry/status` and `/dev/telemetry/mode` and ties each to its attribute. `_FTYPE_ANY` means any client may connect.
6. The loop `dispatch_block()` / `dispatch_handler()` receives each message and calls the right handler.

`#define RESMGR_OCB_T iofunc_ocb_t` (before the includes) types the handlers' third argument, so you can assign `io_read` to the table without a cast or a compiler warning.

### `io_read`: make `cat` work

`cat` calls `read()` repeatedly until it returns 0 (end of file). So a read handler must honour the **file offset**:

```c
char buf[512];
int len = render(which_of(ocb), buf, (int)sizeof buf);   /* regenerate the text */

off_t off = ocb->offset;
size_t nbytes = 0;
if (off < len) {
    nbytes = (size_t)(len - off);
    if (nbytes > msg->i.nbytes) nbytes = msg->i.nbytes;   /* never more than asked */
}
ocb->offset += (off_t)nbytes;       /* advance, so the next read returns 0 */
_IO_SET_READ_NBYTES(ctp, nbytes);   /* the byte count the client sees as read()'s result */
return _RESMGR_PTR(ctp, buf + off, nbytes);   /* reply with these bytes */
```

* `iofunc_read_verify()` checks that the file was opened for reading and returns an error otherwise (in our case it would reject a write-only open).
* The **offset lives in the OCB** (open control block), one per `open()`. Two `cat` processes therefore do not disturb each other.
* The text is regenerated on every read, so each `cat` sees a fresh snapshot. Because `offset` is per-open, one `cat` sees a consistent view as long as it reads in one go; the 512-byte buffer is larger than the text.
* If you forget to advance `ocb->offset`, `cat` never sees end of file and prints forever. If you forget `_IO_SET_READ_NBYTES`, the client gets 0 bytes.

### `io_write`: a validated command

```c
if (which_of(ocb) != N_MODE) return EROFS;           /* status is not writable */

char in[32] = "";
size_t n = _IO_WRITE_GET_NBYTES(msg);                /* how many bytes the client sent */
size_t take = n < sizeof in - 1 ? n : sizeof in - 1; /* bounded copy: never trust the client */
if (resmgr_msgget(ctp, in, take, sizeof(msg->i)) == -1) return errno;
in[take] = '\0';

if (!strncasecmp(in, "ACTIVE", 6))      m = TM_MODE_ACTIVE;
else if (!strncasecmp(in, "BYPASS", 6)) m = TM_MODE_BYPASS;
else return EINVAL;                                  /* unknown command */
```

* The write data is **not** in the handler's buffer by default. `resmgr_msgget()` copies it from the client's message, starting after the `io_write_t` header (hence `sizeof(msg->i)`).
* Reject anything you do not recognise with **`EINVAL`**. The client's `write()` fails with errno `EINVAL`, and the shell reports a non-zero exit status.
* `_IO_SET_WRITE_NBYTES(ctp, n)` reports that all `n` bytes were consumed. If you forget it, the C library thinks the write was partial and `echo` keeps retrying.
* `echo ACTIVE > file` sends `"ACTIVE\n"`. We compare only the first six characters, so the newline is accepted.

---

## Build with qcc
Duration: 3:00

Create **build.sh** in `~/telemetry/src`:

```bash
#!/bin/bash
# Cross-compile both programs for QNX 8.0 x86_64.   usage: ./build.sh
set -e
source "${QNX_SDP:-$HOME/qnx800}/qnxsdp-env.sh" >/dev/null
cd "$(dirname "$0")"
mkdir -p build
qcc -Vgcc_ntox86_64 -Wall -Wextra -o build/telemetry-producer producer.c -lm
qcc -Vgcc_ntox86_64 -Wall -Wextra -o build/telemetry-rm telemetry-rm.c
ls -l build
```

```bash
chmod +x build.sh && ./build.sh
```

Expected output is the two binaries, with no warnings:

```text
-rwxr-xr-x 1 you you 14256 ... telemetry-producer
-rwxr-xr-x 1 you you 14720 ... telemetry-rm
```

`-Vgcc_ntox86_64` selects the x86_64 compiler variant. Producer needs `-lm` for `sin()`. Neither program needs `-lrt`: on QNX, shared memory and timers are in `libc`.

> If `qcc` says it cannot find the target variant, you forgot `source ~/qnx800/qnxsdp-env.sh` in this shell.

---

## Build a QNX 8.0 image with mkqnximage
Duration: 6:00

`mkqnximage` builds a bootable QNX image for QEMU. It has two extension points we need, both in `local/snippets/` of the image directory:

* **`system_files.custom`** lists extra files to place on the system partition (mounted at `/system`), one per line as `[attributes] path-in-image=host-path`.
* **`post_start.custom`** is shell script text appended to the end of the boot script.

We also use a third snippet, **`definitions.custom`**, only under nested KVM, to pass `-f <TSC Hz>` to `startup-x86`.

Create **build_image.sh**:

```bash
#!/bin/bash
# Build a bootable QNX 8.0 x86_64 QEMU image that contains the telemetry demo.
#   ./build_image.sh          build image only
#   ./build_image.sh runbg    build, then boot headless (serial log: $VM/output/qemu.out)
#   ./build_image.sh run      build, then boot in the foreground
# ssh -p 2222 root@localhost   reaches the QNX shell (override the port with TM_SSH_PORT).
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
VM="${TM_VM:-$HOME/telemetry-vm}"
SDP="${QNX_SDP:-$HOME/qnx800}"
source "$SDP/qnxsdp-env.sh" >/dev/null

"$HERE/build.sh"
[ -f "$HOME/.ssh/id_ed25519.pub" ] || ssh-keygen -q -t ed25519 -N '' -f "$HOME/.ssh/id_ed25519"
mkdir -p "$VM/local/snippets"; cd "$VM"

# Files copied onto the system partition (/system) of the image.
cat > local/snippets/system_files.custom <<EOT
[perms=755] opt/telemetry/telemetry-producer=$HERE/build/telemetry-producer
[perms=755] opt/telemetry/telemetry-rm=$HERE/build/telemetry-rm
EOT

# Nested KVM (WSL2): QNX mis-calibrates the TSC, so pass the real frequency to startup-x86.
rm -f local/snippets/definitions.custom
if [ "${TM_KVM:-1}" = 1 ] && [ -w /dev/kvm ]; then
  MHZ=$(dmesg 2>/dev/null | sed -n 's/.*tsc: Detected \([0-9.]*\) MHz.*/\1/p' | head -1)
  [ -n "$MHZ" ] || MHZ=$(awk -F: '/cpu MHz/{gsub(/ /,"",$2); print $2; exit}' /proc/cpuinfo)
  HZ=$(awk -v m="$MHZ" 'BEGIN{printf "%d", m*1000000}')
  echo "== KVM: cycle-counter frequency $HZ Hz"
  printf '#undef __EXTRA_STARTUP_OPTIONS__\n#define __EXTRA_STARTUP_OPTIONS__ -f %s,%s\n' "$HZ" "$HZ" > local/snippets/definitions.custom
fi

# Executed at the end of boot: producer first (it creates the shared memory), then the RM.
cat > local/snippets/post_start.custom <<'EOT'
echo "Starting telemetry"
/system/opt/telemetry/telemetry-producer >/tmp/producer.log 2>&1 &
sleep 1
/system/opt/telemetry/telemetry-rm >/tmp/rm.log 2>&1 &
EOT

# mkqnximage waits only ~5 s for /dev/hd0; use a private copy of the tool with a 60 s wait.
TOOLS="$HOME/.cache/telemetry-mkqnximage"
if [ ! -x "$TOOLS/mkqnximage" ]; then
  rm -rf "$TOOLS"; mkdir -p "$TOOLS"
  cp "$SDP/host/common/bin/mkqnximage" "$TOOLS/"
  cp -r "$SDP/host/common/mkqnximage" "$TOOLS/tool_dir"
  sed -i 's|^waitfor /dev/hd0$|waitfor /dev/hd0 60|' "$TOOLS/tool_dir/inputs/startup.sh"
fi

"$TOOLS/mkqnximage" --type=qemu --arch=x86_64 --cpu=4 --ram=1G --hostname=telemetry \
    --ssh-ident="$HOME/.ssh/id_ed25519.pub" --noprompt --force --build

[ "$1" = run ] || [ "$1" = runbg ] || { echo "Image ready: $VM/output"; exit 0; }

KVM=(-cpu max)
[ "${TM_KVM:-1}" = 1 ] && [ -w /dev/kvm ] && KVM=(-enable-kvm -cpu host)
ARGS=(-smp 4 "${KVM[@]}" -m 1G
      -drive file=output/disk-qemu.vmdk,if=ide,id=drv0
      -kernel output/ifs.bin
      -netdev user,id=net0,hostfwd=tcp::${TM_SSH_PORT:-2222}-:22
      -device virtio-net-pci,netdev=net0
      -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0
      -pidfile output/qemu.pid -nographic)
pkill -F output/qemu.pid 2>/dev/null || true
if [ "$1" = runbg ]; then
  rm -f output/qemu.out
  qemu-system-x86_64 "${ARGS[@]}" -serial file:output/qemu.out </dev/null >/dev/null 2>&1 &
  echo "Booting headless. Serial log: $VM/output/qemu.out. SSH: ssh -p 2222 root@localhost"
else
  qemu-system-x86_64 "${ARGS[@]}" -serial mon:stdio
fi
```

### What each part does

1. **`system_files.custom`** installs the binaries at `/system/opt/telemetry/` with mode 755.
2. **`definitions.custom`** (only when `/dev/kvm` is writable) measures the host's real TSC frequency and defines `__EXTRA_STARTUP_OPTIONS__` as `-f <Hz>,<Hz>`. Without this, under nested KVM guest time can run several times too fast, so your "1 kHz" producer would appear to run several times too fast. On bare-metal Linux or with TCG (`TM_KVM=0`) it is not needed.
3. **`post_start.custom`** runs the producer first (it creates the shared memory) and then the resource manager, which fails if the memory does not exist.
4. The **private copy of `mkqnximage`** raises `waitfor /dev/hd0` from the default 5 seconds to 60. Under nested KVM the emulated IDE disk can take longer and boot would otherwise fail to mount `/system`. The SDP itself is left untouched.
5. The **QEMU command** forwards host port 2222 (or `TM_SSH_PORT`) to the guest's SSH port, so you can reach QNX with `ssh -p 2222 root@localhost`.

Run it:

```bash
chmod +x build_image.sh
./build_image.sh runbg
```

`runbg` boots QEMU headless with the serial console in `~/telemetry-vm/output/qemu.out`. Wait about 30 seconds, then:

```bash
tail -3 ~/telemetry-vm/output/qemu.out
# ...
# Startup complete
# QNX telemetry 8.0.0 ... x86pc x86_64
```

> Under WSL2, QEMU must be started from a process that stays alive (for example, keep the terminal open or start it with `setsid`). A QEMU launched from a one-shot `wsl` command exits when that command ends.

---

## Test with cat and echo over SSH
Duration: 5:00

Connect (the image installs your `~/.ssh/id_ed25519.pub` for root):

```bash
ssh -p 2222 -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null root@localhost
```

### 1. The files exist

```bash
ls -l /dev/telemetry
pidin -p telemetry-producer
```

```text
nrw-r--r--  1 root root 0 ... mode
nr--r--r--  1 root root 0 ... status
     pid tid name                         prio STATE
  282643   1 telemetry/telemetry-producer  50f NANOSLEEP
```

`50f` means priority 50, **F**IFO scheduling. The leading `n` in the mode string is the QNX "named special" file type from `S_IFNAM`.

### 2. Read live telemetry

```bash
cat /dev/telemetry/status
```

```text
mode        ACTIVE
time        37.098 s
frequency   59.9853 Hz
power       97.79 MW
samples     37099
late_ticks  2115  worst 18038.2 us
```

Your numbers will differ. Run it again: `time` and `samples` have advanced. Watch it live with `while true; do cat /dev/telemetry/status; sleep 1; done`. `time` should advance about 1.0 per second; if it advances much faster, revisit the TSC fix in the "Build a QNX 8.0 image" step.

### 3. Check the offset handling

```bash
dd if=/dev/telemetry/status bs=4 count=2
```

`dd` reads 4 bytes at a time, so the handler is called with several offsets. You get exactly the first 8 bytes of the text (`mode` plus padding), which shows that offset and `nbytes` clamping are right. Compare with `cat /dev/telemetry/status | head -c 8`.

### 4. Change the mode

```bash
cat /dev/telemetry/mode           # ACTIVE
echo BYPASS > /dev/telemetry/mode
cat /dev/telemetry/mode           # BYPASS
echo bypass > /dev/telemetry/mode # case-insensitive
```

Watch `frequency` in `status` swing about five times wider in BYPASS (about 59.92 to 60.08 Hz) than in ACTIVE (about 59.98 to 60.02 Hz).

### 5. Check validation and read-only files

```bash
echo FOO > /dev/telemetry/mode;    echo "exit=$?"    # EINVAL -> exit=1
echo ACTIVE > /dev/telemetry/status; echo "exit=$?"  # EROFS  -> exit=1
```

The failed `write()` returns -1 with errno `EINVAL` or `EROFS`; the shell reports a non-zero exit status.

---

## Restrict who can write the mode
Duration: 5:00

Right now only `root` can write `mode` because we created it with `0644` and it is owned by `root`. That is already safe, but real systems need a controlled exception: "the operator group may switch mode; everybody else may only observe".

QNX resource managers get this from the `iofunc` library for free. When a client calls `open()`, `iofunc_open_default()` compares the client's uid/gid (supplied by the kernel, not by the client) with the attribute's `uid`, `gid` and `mode`. You only have to set them correctly.

### Demonstrate the default

The image has users `qnxuser` (uid 1000) and `user1` ... `user6`. `on -u uid:gid` runs a command as another user:

```bash
on -u 1004:1004 cat /dev/telemetry/mode                          # allowed: world readable
on -u 1004:1004 sh -c 'echo ACTIVE > /dev/telemetry/mode'        # Permission denied
```

### Option A: change ownership at run time

```bash
chown root:1000 /dev/telemetry/mode      # group 1000 = qnxuser
chmod 664 /dev/telemetry/mode
ls -l /dev/telemetry/mode                # nrw-rw-r--  root qnxuser

on -u 1000:1000 sh -c 'echo BYPASS > /dev/telemetry/mode'   # works
on -u 1004:1004 sh -c 'echo ACTIVE > /dev/telemetry/mode'   # Permission denied
```

`chown` and `chmod` work on resource manager files because `iofunc_func_init()` installs the default handlers for them. The change is held in the attribute structure in RAM, so it is lost when the resource manager restarts.

### Option B: set it in code

That is what this block in `telemetry-rm.c` does:

```c
iofunc_attr_init(&g_attr[i], S_IFNAM | perms, NULL, NULL);
if (i == N_MODE && getenv("TM_MODE_GID")) {
    g_attr[i].gid = (gid_t)atoi(getenv("TM_MODE_GID"));   /* group allowed to write */
    g_attr[i].mode = S_IFNAM | 0664;                       /* owner root, group rw, others r */
}
```

Test it:

```bash
slay telemetry-rm
TM_MODE_GID=1000 /system/opt/telemetry/telemetry-rm </dev/null >/tmp/rm.log 2>&1 &
ls -l /dev/telemetry/mode      # nrw-rw-r--  root qnxuser
```

For a permanent setting, put the same line in `post_start.custom`, for example `TM_MODE_GID=1000 /system/opt/telemetry/telemetry-rm ... &`.

Tighten further by making the file unreadable to others (`chmod 660`) -- `cat` then also fails for them with `Permission denied`.

### Defence in depth: next steps

File permissions answer "who may open the file". For a production system, add:

* **QNX security policies (`secpol`)**: type-based policies that say which *process types* may open `/dev/telemetry/mode` for writing, even if they are root, and which abilities (such as the right to call `procmgr_timer_tolerance` or set FIFO priorities) a process gets. Ballast today restricts its control file with resource-manager permissions (root-only `/dev/ballast/mode`) and drops its gateway's abilities with `procmgr_ability()`; a security policy is the next step beyond that. See the QNX documentation for *Security Policy* and *secpol*; check `mkqnximage --options` for the security option when you build the image.
* **Check the client in the handler**, if you need rules richer than file permissions: `iofunc_client_info_ext()` returns the caller's credentials (effective uid, gid) for each message.
* **Rate-limit or audit writes** to the control file.

---

## Troubleshooting
Duration: 3:00

| Symptom | Likely cause and fix |
|---|---|
| `qcc: command not found` | Run `source ~/qnx800/qnxsdp-env.sh` in the same shell. |
| `error: unknown type name 'iofunc_ocb_t'` | The `RESMGR_OCB_T` forward declaration must come **before** `<sys/iofunc.h>`. Use the file as listed. |
| Compiler warning "incompatible pointer type" on `g_iof.read` | `#define RESMGR_OCB_T iofunc_ocb_t` is missing (see above). |
| `SCHED_FIFO 50 refused: Operation not permitted` | The producer must run as root (or with the right security abilities). |
| `procmgr_timer_tolerance: Operation not permitted` | Same: privilege needed. Run as root, or grant the ability with a security policy. |
| `shm_open (is telemetry-producer running?): No such file or directory` | The resource manager started before the producer. Start the producer first. |
| `/dev/telemetry` does not exist | `cat /tmp/rm.log`. Usually the resource manager exited because the shared memory was missing. |
| `cat /dev/telemetry/status` prints forever | `io_read` does not advance `ocb->offset`, or returns the whole text regardless of `offset`. |
| `cat` prints nothing | `_IO_SET_READ_NBYTES` is missing or `nbytes` is 0 on the first read. |
| `echo ACTIVE > mode` hangs | `_IO_SET_WRITE_NBYTES(ctp, n)` is missing. |
| `echo ... > mode` fails with exit status 1 | You wrote something that is not `ACTIVE` or `BYPASS`. Expected. |
| `Permission denied` on write | The file is owned by `root` and mode `0644`; see the "Restrict who can write the mode" step. |
| Boot hangs or `/system` is missing under WSL2/KVM | The disk wait was too short; confirm the private `mkqnximage` copy at `~/.cache/telemetry-mkqnximage` was used (`waitfor /dev/hd0 60`). Delete the folder and rebuild if in doubt. |
| `time` in status advances faster than real time | Nested KVM TSC problem: check `local/snippets/definitions.custom` contains `-f <Hz>,<Hz>`. |
| `Could not set up host forwarding rule` in QEMU | Port 2222 is taken. Set `TM_SSH_PORT=2290` and reconnect on that port. |
| `late_ticks` is high | Expected under emulation and nested virtualization; see the note in the "Prerequisites" step. Real hardware shows far lower values. |

To stop the VM: `kill $(cat ~/telemetry-vm/output/qemu.pid)`.

---

## Congratulations
Duration: 1:00

You built a complete pattern that is widely used on QNX:

* A **real-time core** (SCHED_FIFO, CPU run mask, high-resolution timers) that does only deterministic work.
* A **non-real-time resource manager** that turns its state into files and its commands into validated writes.
* A **packaged image** you can boot, inspect with `cat`, and control with `echo`.
* A **permission model** that limits who can change the system.

### Where to go next

* Add a new file, such as `/dev/telemetry/limits`, with its own parser. Return `EINVAL` for out-of-range values.
* Make `status` blocking with `iofunc_notify` / `select()`, so clients are woken when the value changes.
* Cap a best-effort process with **SCHED_SPORADIC** (`sched_ss_low_priority`, `sched_ss_init_budget`, `sched_ss_repl_period`) so a flood of clients cannot starve the producer; this is the QNX 8.0 replacement for APS partitions.
* Restrict access with QNX security policies.
* Read the full Ballast application, whose `target/dev/dev.c` is the production version of this resource manager.

### Reference

* QNX documentation: *Writing a Resource Manager*, `iofunc_attr_init()`, `resmgr_attach()`, `resmgr_msgget()`, `procmgr_timer_tolerance()`, `ThreadCtl()`, `mkqnximage`
