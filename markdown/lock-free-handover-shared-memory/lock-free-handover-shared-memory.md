id: lock-free-handover-shared-memory
title: Hand Data from a Slow AI to a Loop on a 1 ms Timer without Locks
summary: Pass plans from a slow producer to a loop driven by a timer pulse through three shared-memory slots, each with a sequence word and a checksum, so that the loop never takes a half-written plan and falls back to a default when its plan runs out.
categories: System Programming
tags: intermediate
platforms: QEMU
published: YYYY-MM-DD
featured: false
status: draft
authors: Anshul Bajaj
feedback_link: https://github.com/qnx/codelabs/issues

# Hand Data from a Slow AI to a Loop on a 1 ms Timer without Locks

## Overview
Duration: 2:00

A control loop that runs every millisecond can't wait for an AI that needs
far longer to make up its mind. It also can't use a plan that the AI is
still writing, and it must know what to do when the AI's last plan is too
old to use. In this codelab you build a handover that gets all three
right, with no lock between the two processes. At the end you kill the
producer in the middle of writing a plan, and the loop goes on with the last
complete one until it runs out, then falls back to its default:

```text
loop: took plan #20
loop: plan #20 has run out: safe default
  slot 0: plan #21, being written
  slot 1: plan #19, complete
  slot 2: plan #20, complete, named in the header
```

### What you'll build

```text
  producer (a stand-in for the AI)            loop (on a 1 ms timer)
  writes plan after plan, a point             at every timer pulse:
  at a time                                    takes the newest complete
        |                                      plan into its own copy,
        |        shared object "/handover"     and acts on it
        |       +-------------------------+          ^
        +-----> | header: newest plan     | ---------+
                | slot 0: seq, sum, plan  |      a CODE_TICK pulse
                | slot 1: seq, sum, plan  |      from a timer set
                | slot 2: seq, sum, plan  |      to 1 ms
                +-------------------------+
```

A plan is 50 points, one for each 20 ms from the time the producer started
it, so it covers one second. The loop acts on the point for the present
time; with no plan, or with a plan that has run out, it acts on its **safe
default**, speed 0.

You build it in three steps, and each one builds and runs. The two programs,
`producer.c` and `loop.c`, are the same in all three: only the header
`handover.h`, which holds the protocol, changes.

1. One shared slot and no protocol: the loop takes plans that are half one
   plan and half the next.
2. A sequence word and a checksum: the loop never takes a half-written
   plan, but with one slot it hardly ever gets a plan at all.
3. Three slots and a header that names the newest complete one: the loop
   never uses a half-written plan, and it stays off its safe default.

Then you kill the producer while it writes, watch the loop, and start the
producer again.

### What you'll learn

How our programs use:

* [`shm_open()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/s/shm_open.html), [`ftruncate()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/f/ftruncate.html) and [`mmap()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/mmap.html)
  to share memory between two processes;
* [`timer_create()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timer_create.html) with a pulse [`sigevent`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/s/sigevent.html), and
  [`MsgReceivePulse()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreceivepulse.html), to run a loop from a 1 ms timer;
* a sequence word, a checksum, and C11 atomics and fences, to hand over data
  that one process writes while the other reads, with no lock;
* the age of the data, to decide when to stop using it.

The QNX functions this codelab uses link to their pages in the QNX 8.0
documentation: read them there for what each function does, and for every
case the code here does not need.

### Where this comes from

This is a cut-down version of the handover in [Foresight](https://github.com/Anshul-bajaj17/foresight), where a
driving AI hands a small reflex to its control loop on QNX 8.0 through three
slots in shared memory. Foresight's slots also carry a release tick, a magic
number and a version, and its loop checks every number it will read before
it switches to a new reflex. Its loop also notices when the AI has stopped
publishing and starts a controlled stop, and its AI is started again when
it dies. This codelab leaves all of that out.

### What you'll need

* A host with QNX SDP 8.0 installed. A non-commercial licence is free: see
  [Get a non-commercial QNX licence](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/).
* A QNX 8.0 x86_64 target that you can log in to as root over ssh. The next
  page builds one with `mkqnximage` and QEMU.
* Some C. The page explains the atomics it uses.

This codelab was tested with QNX SDP 8.0 on an Ubuntu 24.04 host (under WSL 2),
with a QEMU target built by `mkqnximage` as the next page shows. The handover
is written to the C11 memory model, not to one processor's ordering of loads
and stores, and the code builds for aarch64le as well (change
`-Vgcc_ntox86_64` to `-Vgcc_ntoaarch64le` in `build.sh`), but it was run only
on x86_64.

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

If `echo $VM` prints nothing, the machine got no address: the host's network
for it (the `default` network of the [Install QEMU](https://qnx.github.io/codelabs/qsti-qemu-on-wsl/) step, on the
bridge `virbr0`) is down, as it can be after the host restarts. Stop the
machine with **Ctrl-A** then **X** in its console, and start the network with
`sudo virsh net-start default`. Only if that says `virbr0` is already in use,
run `sudo ip link delete virbr0` and then `sudo virsh net-start default`
again. Then start the machine again with `mkqnximage --run` in its console,
and run the two lines above again.

Log in once to check. The first time, ssh asks whether to trust the machine's
host key: answer `yes`.

```bash
ssh root@$VM uname -a
```

### A folder for the code

In the host terminal, make a folder for the code and go there:

```bash
mkdir -p ~/handover && cd ~/handover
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

We call them **target 1** and **target 2**. You run the loop in target 1 and
the producer in target 2, from root's home directory, where `build.sh` puts
them.

---

## Step 1: shared memory and a timer pulse
Duration: 12:00

In this step you write both programs, and a first `handover.h` that has no
protocol at all: one slot, which the producer writes and the loop copies.

### The shared object

In the host terminal, create `handover.h` in `~/handover`:

```c
/* SPDX-FileCopyrightText: 2026 Anshul Bajaj
 * SPDX-License-Identifier: MIT
 *
 * handover.h: the shared object, and how a plan gets from the producer to
 * the loop. Version 1: one slot, and nothing to tell a complete plan from
 * one that is still being written.
 *
 * The slot holds the plan as 64-bit atomic words, and both sides read and
 * write it only through relaxed atomic loads and stores, because the loop
 * reads it while the producer may be writing it.
 */
#ifndef HANDOVER_H
#define HANDOVER_H

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SHM_NAME    "/handover"
#define PLAN_POINTS 50          /* a plan has 50 points, */
#define POINT_NS    20000000LL  /* one for each 20 ms from the time it was made */

struct point {
    int32_t plan;   /* the number of the plan this point belongs to */
    int32_t speed;  /* what the loop acts on */
};

/* A plan, as each process keeps it in its own memory. */
struct plan {
    uint64_t number;   /* 1, 2, 3, ... */
    int64_t made_ns;   /* CLOCK_MONOTONIC when the producer started it */
    struct point point[PLAN_POINTS];
};

#define PLAN_WORDS (sizeof(struct plan) / 8)
_Static_assert(sizeof(struct plan) % 8 == 0, "a plan is a whole number of 64-bit words");
/* The slots are shared between two processes, so their atomics must be lock-free. */
_Static_assert(ATOMIC_LONG_LOCK_FREE == 2 && ATOMIC_LLONG_LOCK_FREE == 2, "64-bit atomics are lock-free");

/* A plan in the shared object: its words. */
struct slot {
    _Atomic uint64_t word[PLAN_WORDS];
};

/* What the producer and the loop share. */
struct shared {
    struct slot slot;
};

/* Copies the slot's words into c, with relaxed atomic loads. */
static inline void copy_words(struct plan *c, const struct slot *s)
{
    uint64_t w[PLAN_WORDS];
    for (size_t i = 0; i < PLAN_WORDS; i++) {
        w[i] = atomic_load_explicit(&s->word[i], memory_order_relaxed);
    }
    memcpy(c, w, sizeof *c);
}

/* ---- the producer's side ---- */

/* The number of the last plan in the object, 0 if none: a producer that is
   started again goes on from it. */
static inline uint64_t ho_last(const struct shared *sh)
{
    return atomic_load_explicit(&sh->slot.word[0], memory_order_relaxed);
}

/* The slot to write the next plan into. */
static inline struct slot *ho_begin(struct shared *sh)
{
    return &sh->slot;
}

/* Copies one field of the producer's plan mine (field points into mine)
   into the same place in slot s, with relaxed atomic stores. */
static inline void ho_write(struct slot *s, const struct plan *mine, const void *field, size_t size)
{
    size_t first = (size_t)((const char *)field - (const char *)mine) / 8;
    for (size_t i = 0; i < size / 8; i++) {
        uint64_t w;
        memcpy(&w, (const char *)field + 8 * i, sizeof w);
        atomic_store_explicit(&s->word[first + i], w, memory_order_relaxed);
    }
}

/* The plan mine, all written into slot s, is complete. */
static inline void ho_publish(struct shared *sh, struct slot *s, const struct plan *mine)
{
    (void)sh;
    (void)s;
    (void)mine;
}

/* ---- the loop's side ---- */

struct reader {
    struct plan copy[2];  /* private: the plan in use, and room for the next one */
    int cur;              /* copy[cur] is the plan in use, if has is 1 */
    int has;
    uint64_t took;        /* plans taken */
    uint64_t refused;     /* copies refused */
};

/* Copies the newest plan into the reader's own memory and makes it the plan
   in use. Returns 1 if it took a plan. */
static inline int ho_take(struct reader *r, const struct shared *sh)
{
    if (ho_last(sh) == 0) {
        return 0; /* nothing written yet */
    }
    int next = !r->cur;
    copy_words(&r->copy[next], &sh->slot);
    r->cur = next;
    r->has = 1;
    r->took++;
    return 1;
}

/* The plan in use, or NULL. */
static inline const struct plan *ho_plan(const struct reader *r)
{
    return r->has ? &r->copy[r->cur] : NULL;
}

/* Prints why copies were refused. */
static inline void ho_report(const struct reader *r)
{
    (void)r;
    printf("  (this version refuses nothing)\n");
}

/* Prints what the shared object holds. */
static inline void ho_show(const struct shared *sh)
{
    printf("  slot: plan #%llu\n", (unsigned long long)ho_last(sh));
}

#endif
```

What is in it:

* A **plan** is a number, the time the producer started it (`made_ns`, read
  from `CLOCK_MONOTONIC`), and 50 points. Point `i` is for the time
  `made_ns + i * 20 ms`.
* Each point carries the number of its plan as well as its speed. Real data
  wouldn't: the tag is there so that the loop can show you when a plan it
  took has points of another plan in it.
* A plan has two forms. Each process keeps its plans as `struct plan`, in
  its own memory. In the shared object a plan is a **slot**: the same bytes
  as 64-bit words of type `_Atomic uint64_t`. The loop reads a slot while the
  producer may be writing it, which C11 calls a data race unless every such
  access is atomic. So both sides touch a slot only with relaxed atomic loads
  and stores (`copy_words()` and `ho_write()`). That makes each word whole,
  but says nothing about the order of the words: that is what steps 2 and 3
  add.
* The second `_Static_assert` asks for 64-bit atomics that are lock-free,
  since the slots are shared between two processes.
* `struct shared` is everything the two processes share: for now, one slot.
* The producer calls `ho_begin()` for the slot to write a plan into,
  `ho_write()` for each field of the plan as it works it out, and
  `ho_publish()` when the plan is complete. The loop calls `ho_take()` at
  every tick to copy the newest plan into its own memory, and `ho_plan()` for
  the plan in use. `ho_last()`, `ho_report()` and `ho_show()` are for
  starting again, the summary and the slots' state.
* In this version `ho_take()` copies the slot at every tick, whatever state
  it is in.

### The producer

Create `producer.c`:

```c
/* SPDX-FileCopyrightText: 2026 Anshul Bajaj
 * SPDX-License-Identifier: MIT
 *
 * producer.c: a stand-in for a slow AI.
 *
 *   producer        make plans, one after another, for ever
 *   producer -r     remove the shared object, and exit
 *
 * Works out each plan in its own memory, and writes it into the shared
 * object a point at a time, with a pause after each point, as an AI that
 * works its plan out piece by piece might. So it is in the middle of
 * writing a plan nearly all the time.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include "handover.h"

static int64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

/* Maps the shared object, making it if there is none. An object of another
   size is an earlier version's: it is replaced by a new one. */
static struct shared *map_shared(void)
{
    struct stat st;
    int fresh = 0;
    int fd = shm_open(SHM_NAME, O_RDWR, 0);

    if (fd != -1 && (fstat(fd, &st) == -1 || st.st_size != (off_t)sizeof(struct shared))) {
        close(fd);
        fd = -1;
    }
    if (fd == -1) {
        shm_unlink(SHM_NAME);
        fd = shm_open(SHM_NAME, O_RDWR | O_CREAT | O_EXCL, 0644);
        if (fd == -1 || ftruncate(fd, sizeof(struct shared)) == -1) {
            return NULL;
        }
        fresh = 1;
    }
    void *p = mmap(NULL, sizeof(struct shared), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) {
        return NULL;
    }
    if (fresh) {
        memset(p, 0, sizeof(struct shared));
    }
    return p;
}

int main(int argc, char *argv[])
{
    if (argc > 1 && strcmp(argv[1], "-r") == 0) {
        if (shm_unlink(SHM_NAME) == -1) {
            fprintf(stderr, "producer: shm_unlink(%s): %s\n", SHM_NAME, strerror(errno));
            return 1;
        }
        printf("producer: removed %s\n", SHM_NAME);
        return 0;
    }

    struct shared *sh = map_shared();
    if (sh == NULL) {
        fprintf(stderr, "producer: cannot map %s: %s\n", SHM_NAME, strerror(errno));
        return 1;
    }

    uint64_t n = ho_last(sh);
    if (n == 0) {
        printf("producer: starting at plan #1\n");
    } else {
        printf("producer: going on from plan #%llu\n", (unsigned long long)n);
    }
    fflush(stdout);

    const struct timespec pause = { 0, 2000000 }; /* 2 ms after each point */
    struct plan mine; /* the plan being made, in the producer's own memory */
    for (;;) {
        n++;
        struct slot *s = ho_begin(sh);
        mine.number = n;
        mine.made_ns = now_ns();
        ho_write(s, &mine, &mine.number, sizeof mine.number);
        ho_write(s, &mine, &mine.made_ns, sizeof mine.made_ns);
        for (int i = 0; i < PLAN_POINTS; i++) {
            mine.point[i].plan = (int32_t)n;
            mine.point[i].speed = 400 + (int32_t)(n % 10) * 10 + i; /* the AI's work goes here */
            ho_write(s, &mine, &mine.point[i], sizeof mine.point[i]);
            nanosleep(&pause, NULL);
        }
        ho_publish(sh, s, &mine);
    }
}
```

What it does:

* `map_shared()` opens the shared object `/handover` with
  [`shm_open()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/s/shm_open.html). If there is none, or the one there has another
  size (an earlier step's), it removes it with [`shm_unlink()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/s/shm_unlink.html),
  makes a new one with `O_CREAT | O_EXCL`, sets its size with
  [`ftruncate()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/f/ftruncate.html), and clears it. It maps the object with
  [`mmap()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/mmap.html) for reading and writing.
* It goes on from the number of the last plan in the object, which is 0 in a
  new one.
* For each plan it calls `ho_begin()`, sets the number and the time in its
  own plan `mine` and copies them into the slot with `ho_write()`, then does
  the same for the points one by one, with a pause of 2 ms after each from
  [`nanosleep()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/n/nanosleep.html), and calls `ho_publish()`. The pauses stand for
  the AI's work: the producer is in the middle of writing a plan nearly all
  the time, which is the hard case for the loop.
* `producer -r` removes the shared object and exits.

### The loop

Create `loop.c`:

```c
/* SPDX-FileCopyrightText: 2026 Anshul Bajaj
 * SPDX-License-Identifier: MIT
 *
 * loop.c: the 1 kHz loop.
 *
 *   loop
 *
 * Maps the shared object for reading. Then, at every pulse of a timer set
 * to every millisecond, it takes the newest plan into its own copy, if
 * there is one, and acts on the point of that plan for the present time.
 * With no plan, or a plan that has run out, it acts on its safe default,
 * speed 0. Prints a line when something changes. Ctrl-C stops it.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/stat.h>
#include "handover.h"

#define LOOP_PRIORITY 30
#define CODE_TICK (_PULSE_CODE_MINAVAIL + 0)
#define CODE_QUIT (_PULSE_CODE_MINAVAIL + 1)

static int self;                /* our connection to our own channel */
static volatile int32_t output; /* stands for what the loop drives */

static void on_signal(int signo)
{
    (void)signo;
    MsgSendPulse(self, LOOP_PRIORITY, CODE_QUIT, 0);
}

static int64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

/* 1 if some of p's points belong to another plan; *other is that plan's
   number. Real data carries no such tags: they are here so that you can
   see what the loop would otherwise use without knowing. */
static int mixed(const struct plan *p, int32_t *other)
{
    for (int i = 0; i < PLAN_POINTS; i++) {
        if (p->point[i].plan != (int32_t)p->number) {
            *other = p->point[i].plan;
            return 1;
        }
    }
    return 0;
}

/* Maps the shared object for reading, once the producer has made it. */
static const struct shared *map_shared(void)
{
    const struct timespec ten_ms = { 0, 10000000 };
    for (int tries = 0;; tries++) {
        int fd = shm_open(SHM_NAME, O_RDONLY, 0);
        if (fd != -1) {
            struct stat st;
            if (fstat(fd, &st) == 0 && st.st_size == (off_t)sizeof(struct shared)) {
                void *p = mmap(NULL, sizeof(struct shared), PROT_READ, MAP_SHARED, fd, 0);
                close(fd);
                return p == MAP_FAILED ? NULL : p;
            }
            close(fd);
        }
        if (tries == 0) {
            printf("loop: waiting for the producer\n");
            fflush(stdout);
        }
        nanosleep(&ten_ms, NULL);
    }
}

int main(void)
{
    const struct shared *sh = map_shared();
    if (sh == NULL) {
        fprintf(stderr, "loop: cannot map %s: %s\n", SHM_NAME, strerror(errno));
        return 1;
    }

    struct sched_param param = { .sched_priority = LOOP_PRIORITY };
    int err = pthread_setschedparam(pthread_self(), SCHED_FIFO, &param);
    if (err != 0) {
        fprintf(stderr, "loop: pthread_setschedparam: %s\n", strerror(err));
        return 1;
    }

    int chid = ChannelCreate(0);
    self = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (chid == -1 || self == -1) {
        fprintf(stderr, "loop: channel: %s\n", strerror(errno));
        return 1;
    }

    /* A timer that sends us a CODE_TICK pulse every millisecond. */
    struct sigevent ev;
    timer_t timer;
    SIGEV_PULSE_INIT(&ev, self, LOOP_PRIORITY, CODE_TICK, 0);
    struct itimerspec every_ms = { .it_value = { 0, 1000000 }, .it_interval = { 0, 1000000 } };
    if (timer_create(CLOCK_MONOTONIC, &ev, &timer) == -1 ||
        timer_settime(timer, 0, &every_ms, NULL) == -1) {
        fprintf(stderr, "loop: timer: %s\n", strerror(errno));
        return 1;
    }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    static struct reader r;   /* the loop's own copies */
    uint64_t used_mixed = 0;  /* plans taken whose points were not all their own */
    uint64_t shown = 0;       /* the last plan a line was printed for */
    int on_default = 1;
    printf("loop: no plan yet: safe default\n");
    fflush(stdout);

    for (;;) {
        struct _pulse pulse;
        if (MsgReceivePulse(chid, &pulse, sizeof pulse, NULL) == -1) {
            if (errno == EINTR) {
                continue;
            }
            fprintf(stderr, "loop: MsgReceivePulse: %s\n", strerror(errno));
            return 1;
        }
        if (pulse.code == CODE_QUIT) {
            break;
        }
        if (pulse.code != CODE_TICK) {
            continue;
        }

        /* 1. Take the newest plan, if there is one. */
        int took = ho_take(&r, sh);
        const struct plan *p = ho_plan(&r);

        /* 2. Act on the point for now, or on the safe default. */
        int64_t i = p ? (now_ns() - p->made_ns) / POINT_NS : PLAN_POINTS;
        if (i < 0) {
            i = 0;
        }
        if (p != NULL && i < PLAN_POINTS) {
            output = p->point[i].speed;
            if (on_default) {
                printf("loop: plan #%llu taken: leaving the safe default\n", (unsigned long long)p->number);
                on_default = 0;
                shown = p->number;
            }
        } else {
            output = 0; /* the safe default */
            if (!on_default) {
                printf("loop: plan #%llu has run out: safe default\n", (unsigned long long)p->number);
                ho_show(sh);
                on_default = 1;
            }
        }

        /* 3. Say what was taken: every tenth plan, and every plan with
              points of another plan in it. */
        int32_t other = 0;
        if (took && mixed(p, &other)) {
            used_mixed++;
            if (p->number != shown) {
                printf("loop: took plan #%llu with points of plan #%d in it\n",
                       (unsigned long long)p->number, other);
                shown = p->number;
            }
        } else if (took && p->number % 10 == 0 && p->number != shown) {
            printf("loop: took plan #%llu\n", (unsigned long long)p->number);
            shown = p->number;
        }
    }

    timer_delete(timer);
    printf("loop: stopped; took %llu plans, %llu of them mixed with another plan; refused %llu copies\n",
           (unsigned long long)r.took, (unsigned long long)used_mixed, (unsigned long long)r.refused);
    ho_report(&r);
    return 0;
}
```

How it works:

* **The shared object.** `map_shared()` waits until the producer has made
  the object, with the size `handover.h` gives, and maps it for reading only
  (`PROT_READ`). The loop never writes to it.
* **The priority.** The loop asks for priority 30 and `SCHED_FIFO` with
  [`pthread_setschedparam()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/pthread_setschedparam.html). The producer keeps the
  priority it starts with.
* **The timer.** The loop makes a channel with
  [`ChannelCreate()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/channelcreate.html) and a connection to it with
  [`ConnectAttach()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/connectattach.html). It fills a [`sigevent`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/s/sigevent.html) with
  [`SIGEV_PULSE_INIT()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/s/sigevent.html) for a `CODE_TICK` [pulse](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/_pulse.html) on that
  connection, makes a timer on `CLOCK_MONOTONIC` from it with
  [`timer_create()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timer_create.html), and sets the timer with
  [`timer_settime()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timer_settime.html) to a first expiry 1 ms away and an
  interval of 1 ms.
* **The tick.** The loop receives with
  [`MsgReceivePulse()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreceivepulse.html). At each `CODE_TICK` pulse it
  calls `ho_take()`, works out which point of the plan in use is for the
  present time from [`clock_gettime()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/clock_gettime.html), and puts that
  point's speed in `output`. With no plan, or past the plan's 50th point, it
  puts 0 there: the safe default. `output` stands for whatever a real loop
  would drive.
* **What it prints.** A line when it leaves the safe default or goes back to
  it (with the slots, from `ho_show()`), a line for every tenth plan it
  takes, and a line for the first copy of each plan that has points of
  another plan in it. Nothing is printed at the other ticks.
* **Stopping.** On `SIGINT` or `SIGTERM` the signal handler sends a
  `CODE_QUIT` pulse with [`MsgSendPulse()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgsendpulse.html); the loop sees it,
  deletes the timer with [`timer_delete()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timer_delete.html), and prints a
  summary: the plans it took, how many of them had points of another plan in
  them, and the copies it refused.

### Build and run

In the host terminal:

```bash
./build.sh
```

In **target 1**, start the loop:

```bash
./loop
```

```text
loop: waiting for the producer
```

In **target 2**, start the producer:

```bash
./producer
```

```text
producer: starting at plan #1
```

Target 1 fills with lines like these:

```text
loop: no plan yet: safe default
loop: plan #1 taken: leaving the safe default
loop: took plan #2 with points of plan #1 in it
loop: took plan #3 with points of plan #2 in it
loop: took plan #4 with points of plan #3 in it
```

After a few seconds, stop the producer with **Ctrl-C** in target 2, and then
the loop with **Ctrl-C** in target 1. The loop's summary looks like this,
with counts from your run in place of `T` and `M`:

```text
loop: stopped; took T plans, M of them mixed with another plan; refused 0 copies
  (this version refuses nothing)
```

This version takes a copy at every tick, so `T` counts the ticks since the
first plan, and `M` is nearly as large. The copies were taken while the
producer was writing: the start of the slot already held the new plan and
the rest still held the one before. The loop acted on such a mix at nearly
every tick, and only the tags let you see it.

---

## Step 2: a sequence word and a checksum
Duration: 8:00

The loop needs a way to tell a complete plan from one that is being written.
In this step the slot gets a **sequence word**, which the producer makes odd
before it writes and even when it has finished, and a **checksum** of the
plan. The loop takes a copy only if the word was even before it copied and
is unchanged after, and only if the checksum matches.

Replace `handover.h` with this version. `producer.c` and `loop.c` stay as
they are.

Most of the file is step 1's. These parts are new or changed, in the order
they come in the file:

* the comment at the top;
* `struct slot`: the words `seq` and `sum` are new, before the plan's words;
* `checksum()` is new;
* `ho_begin()`: its body is new;
* `ho_publish()`: its body is new;
* `struct reader`: the counters `busy`, `torn` and `bad_sum` are new;
* `ho_take()`: rewritten, down to its last four lines;
* `ho_report()` and `ho_show()`: each prints more.

The rest is as in step 1: the includes and the constants, `struct point`,
`struct plan`, `struct shared`, `copy_words()`, `ho_last()`, `ho_write()` and
`ho_plan()`.

```c
/* SPDX-FileCopyrightText: 2026 Anshul Bajaj
 * SPDX-License-Identifier: MIT
 *
 * handover.h: the shared object, and how a plan gets from the producer to
 * the loop. Version 2: one slot, with a sequence word and a checksum, so
 * that the loop never takes a plan that is still being written.
 *
 * The protocol is the usual sequence lock, written to the C11 memory model:
 * the plan's words are relaxed atomics, and the fences and the ordered
 * loads and stores of the sequence word are what keep a copy that overlaps
 * a write from being taken.
 */
#ifndef HANDOVER_H
#define HANDOVER_H

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SHM_NAME    "/handover"
#define PLAN_POINTS 50          /* a plan has 50 points, */
#define POINT_NS    20000000LL  /* one for each 20 ms from the time it was made */

struct point {
    int32_t plan;   /* the number of the plan this point belongs to */
    int32_t speed;  /* what the loop acts on */
};

/* A plan, as each process keeps it in its own memory. */
struct plan {
    uint64_t number;   /* 1, 2, 3, ... */
    int64_t made_ns;   /* CLOCK_MONOTONIC when the producer started it */
    struct point point[PLAN_POINTS];
};

#define PLAN_WORDS (sizeof(struct plan) / 8)
_Static_assert(sizeof(struct plan) % 8 == 0, "a plan is a whole number of 64-bit words");
/* The slots are shared between two processes, so their atomics must be lock-free. */
_Static_assert(ATOMIC_LONG_LOCK_FREE == 2 && ATOMIC_LLONG_LOCK_FREE == 2, "64-bit atomics are lock-free");

/* A plan in the shared object. */
struct slot {
    _Atomic uint64_t seq;               /* odd while the producer writes the slot, even when it is complete */
    _Atomic uint64_t sum;               /* the checksum of the plan */
    _Atomic uint64_t word[PLAN_WORDS];  /* the plan */
};

/* What the producer and the loop share. */
struct shared {
    struct slot slot;
};

/* FNV-1a over the plan's 64-bit words. */
static inline uint64_t checksum(const struct plan *p)
{
    uint64_t w[PLAN_WORDS];
    uint64_t h = 0xcbf29ce484222325u;
    memcpy(w, p, sizeof w);
    for (size_t i = 0; i < PLAN_WORDS; i++) {
        h = (h ^ w[i]) * 0x100000001b3u;
    }
    return h;
}

/* Copies the slot's words into c, with relaxed atomic loads. */
static inline void copy_words(struct plan *c, const struct slot *s)
{
    uint64_t w[PLAN_WORDS];
    for (size_t i = 0; i < PLAN_WORDS; i++) {
        w[i] = atomic_load_explicit(&s->word[i], memory_order_relaxed);
    }
    memcpy(c, w, sizeof *c);
}

/* ---- the producer's side ---- */

/* The number of the last plan in the object, 0 if none: a producer that is
   started again goes on from it. */
static inline uint64_t ho_last(const struct shared *sh)
{
    return atomic_load_explicit(&sh->slot.word[0], memory_order_relaxed);
}

/* The slot to write the next plan into. Makes its sequence word odd first:
   one more if it is even, two more if it is odd (a producer that died while
   writing left it so), so that it is odd and has changed. */
static inline struct slot *ho_begin(struct shared *sh)
{
    struct slot *s = &sh->slot;
    uint64_t q = atomic_load_explicit(&s->seq, memory_order_relaxed);
    atomic_store_explicit(&s->seq, q + 1 + (q & 1), memory_order_relaxed);
    /* Release fence: a loop whose copy sees any word written after this
       fence also sees the odd sequence word when it reads the word again
       after its acquire fence. */
    atomic_thread_fence(memory_order_release);
    return s;
}

/* Copies one field of the producer's plan mine (field points into mine)
   into the same place in slot s, with relaxed atomic stores. */
static inline void ho_write(struct slot *s, const struct plan *mine, const void *field, size_t size)
{
    size_t first = (size_t)((const char *)field - (const char *)mine) / 8;
    for (size_t i = 0; i < size / 8; i++) {
        uint64_t w;
        memcpy(&w, (const char *)field + 8 * i, sizeof w);
        atomic_store_explicit(&s->word[first + i], w, memory_order_relaxed);
    }
}

/* The plan mine, all written into slot s, is complete: its checksum, then
   the sequence word even. */
static inline void ho_publish(struct shared *sh, struct slot *s, const struct plan *mine)
{
    (void)sh;
    atomic_store_explicit(&s->sum, checksum(mine), memory_order_relaxed);
    uint64_t q = atomic_load_explicit(&s->seq, memory_order_relaxed);
    /* Release store: a loop that reads this even word with an acquire load
       also sees every word of the plan and its checksum. */
    atomic_store_explicit(&s->seq, (q | 1) + 1, memory_order_release);
}

/* ---- the loop's side ---- */

struct reader {
    struct plan copy[2];  /* private: the plan in use, and room for the next one */
    int cur;              /* copy[cur] is the plan in use, if has is 1 */
    int has;
    uint64_t took;        /* plans taken */
    uint64_t refused;     /* copies refused, all reasons */
    uint64_t busy, torn, bad_sum; /* the reasons */
};

/* Copies the newest plan into the reader's own memory and, if the copy is
   complete and newer than the plan in use, makes it the plan in use.
   Returns 1 if it took a plan. */
static inline int ho_take(struct reader *r, const struct shared *sh)
{
    const struct slot *s = &sh->slot;
    /* Acquire load: pairs with the producer's release store, so that after
       an even word the copy sees the plan that word completed. */
    uint64_t q = atomic_load_explicit(&s->seq, memory_order_acquire);
    if (q == 0) {
        return 0;   /* never written: nothing to take */
    }
    if (q & 1) {
        r->busy++;  /* being written */
        r->refused++;
        return 0;
    }

    int next = !r->cur;
    struct plan *c = &r->copy[next];
    uint64_t sum = atomic_load_explicit(&s->sum, memory_order_relaxed);
    copy_words(c, s);
    /* Acquire fence: pairs with the producer's release fence, so that if
       the copy saw any word of a newer write, the reload below sees that
       write's odd sequence word, or a later one. */
    atomic_thread_fence(memory_order_acquire);
    if (atomic_load_explicit(&s->seq, memory_order_relaxed) != q) {
        r->torn++;  /* the producer started writing during the copy */
        r->refused++;
        return 0;
    }
    if (checksum(c) != sum) {
        r->bad_sum++;
        r->refused++;
        return 0;
    }
    if (r->has && c->number <= r->copy[r->cur].number) {
        return 0;   /* nothing new */
    }
    r->cur = next;
    r->has = 1;
    r->took++;
    return 1;
}

/* The plan in use, or NULL. */
static inline const struct plan *ho_plan(const struct reader *r)
{
    return r->has ? &r->copy[r->cur] : NULL;
}

/* Prints why copies were refused. */
static inline void ho_report(const struct reader *r)
{
    printf("  refused: %llu being written, %llu changed during the copy, %llu with a bad checksum\n",
           (unsigned long long)r->busy, (unsigned long long)r->torn, (unsigned long long)r->bad_sum);
}

/* Prints what the shared object holds. */
static inline void ho_show(const struct shared *sh)
{
    uint64_t q = atomic_load_explicit(&sh->slot.seq, memory_order_acquire);
    printf("  slot: plan #%llu, %s\n", (unsigned long long)ho_last(sh), q & 1 ? "being written" : "complete");
}

#endif
```

What is new:

* **`struct slot`** now holds the sequence word `seq` and the checksum `sum`
  before the plan's words, all of them `_Atomic uint64_t`.
* **`ho_begin()`** makes the word odd with a relaxed store: one more if it is
  even, two more if it is odd, so that a word left odd by a producer that died
  while writing still changes. Then comes a **release fence**: it is there so
  that a loop whose copy saw any word written after it also sees the odd word
  when it reads the word again after its own acquire fence.
* **`ho_publish()`** stores the checksum of the producer's own plan, then
  makes the word even with a **release store**: it is there so that a loop
  that reads the even word with an acquire load also sees every word of the
  plan, and the checksum, as they were when the plan was complete.
* **`ho_take()`** reads the word with an **acquire load**, the other half of
  that release store. A word of 0 means the slot was never written, and an
  odd word that it is being written: either way there is nothing to take. If
  it is even, `ho_take()` copies the checksum and the plan's words into the
  reader's spare copy with relaxed loads. Then comes an **acquire fence**: it
  is there so that, if the copy saw any word the producer wrote after its
  release fence, the relaxed reload of the word that follows sees that odd
  word or a later one. `ho_take()` refuses the copy if the word has changed,
  or if the checksum of the copy is not `sum`. A complete plan that is newer
  than the one in use becomes the plan in use; the reader's other copy
  becomes the spare.
* **The checksum** is a second line of defence. With the protocol correct by
  the C11 memory model, it is there for what the sequence word can't see,
  such as a slot damaged by a stray write.
* **`ho_report()`** prints why copies were refused, and `ho_show()` whether
  the slot is being written.

This is the usual sequence lock, written to the C11 memory model: nothing in
it relies on the order in which one processor makes loads and stores
visible.

### Build and run

In the host terminal:

```bash
./build.sh
```

The new `handover.h` makes `struct shared` a different size, so the producer
replaces the object of step 1 when it starts. In **target 1**:

```bash
./loop
```

In **target 2**:

```bash
./producer
```

After a few seconds, stop the producer with **Ctrl-C** in target 2, then the
loop with **Ctrl-C** in target 1. Target 1 shows:

```text
loop: waiting for the producer
loop: no plan yet: safe default
loop: stopped; took 0 plans, 0 of them mixed with another plan; refused R copies
  refused: R being written, 0 changed during the copy, 0 with a bad checksum
```

The loop never took a mixed plan, but it hardly took a plan at all. Our
producer writes nearly all the time, so at nearly every tick the word was
odd and the copy was refused, and the loop stayed on its safe default. A
tick that falls between two plans finds the word even and takes that plan;
then you see the loop leave the safe default, and go back to it once that
plan has run out. The loop needs a complete plan that it can read while the
producer writes the next one: that is the next step.

---

## Step 3: three slots and a header
Duration: 10:00

In this step there are three slots, and a **header**: one 64-bit word that
names the newest complete plan and its slot. The producer writes each plan
into the slot after the one the header names, so it never writes the slot
the header names. When the plan is complete, the producer names it in the
header with one atomic store. The loop reads the header, and copies the slot
it names only when that is a plan it hasn't dealt with yet.

Replace `handover.h` with this version. `producer.c` and `loop.c` still stay
as they are.

Most of the file is step 2's. These parts are new or changed, in the order
they come in the file:

* the comment at the top;
* `SLOTS` is new;
* `struct shared`: the header, and three slots in place of one;
* `ho_last()`: reads the header;
* `ho_begin()`: its first two lines, which pick the slot;
* `ho_publish()`: one more store at its end, the header's (and the line
  `(void)sh;` is gone);
* `struct reader`: `not_named` and `seen` are new;
* `ho_take()`: a new start, down to the line that sets `s`, and a wider last
  check before the plan becomes the plan in use; the lines between them are
  step 2's;
* `ho_report()` and `ho_show()`: each prints more.

The rest is as in step 2: the includes and the constants, `struct point`,
`struct plan`, `struct slot`, `checksum()`, `copy_words()`, `ho_write()` and
`ho_plan()`.

```c
/* SPDX-FileCopyrightText: 2026 Anshul Bajaj
 * SPDX-License-Identifier: MIT
 *
 * handover.h: the shared object, and how a plan gets from the producer to
 * the loop. Version 3: three slots, each with a sequence word and a
 * checksum, and a header that names the newest complete one. The producer
 * writes into a slot the header does not name, and names it only when it
 * is complete; the loop copies the slot the header names.
 *
 * The protocol is the usual sequence lock, written to the C11 memory model:
 * the plan's words are relaxed atomics, and the fences and the ordered
 * loads and stores of the sequence word are what keep a copy that overlaps
 * a write from being taken.
 */
#ifndef HANDOVER_H
#define HANDOVER_H

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SHM_NAME    "/handover"
#define PLAN_POINTS 50          /* a plan has 50 points, */
#define POINT_NS    20000000LL  /* one for each 20 ms from the time it was made */

struct point {
    int32_t plan;   /* the number of the plan this point belongs to */
    int32_t speed;  /* what the loop acts on */
};

/* A plan, as each process keeps it in its own memory. */
struct plan {
    uint64_t number;   /* 1, 2, 3, ... */
    int64_t made_ns;   /* CLOCK_MONOTONIC when the producer started it */
    struct point point[PLAN_POINTS];
};

#define PLAN_WORDS (sizeof(struct plan) / 8)
_Static_assert(sizeof(struct plan) % 8 == 0, "a plan is a whole number of 64-bit words");
/* The slots are shared between two processes, so their atomics must be lock-free. */
_Static_assert(ATOMIC_LONG_LOCK_FREE == 2 && ATOMIC_LLONG_LOCK_FREE == 2, "64-bit atomics are lock-free");

/* A plan in the shared object. */
struct slot {
    _Atomic uint64_t seq;               /* odd while the producer writes the slot, even when it is complete */
    _Atomic uint64_t sum;               /* the checksum of the plan */
    _Atomic uint64_t word[PLAN_WORDS];  /* the plan */
};

#define SLOTS 3

/* What the producer and the loop share. */
struct shared {
    _Atomic uint64_t header;  /* 0 before the first plan, then (number << 2) | slot */
    struct slot slot[SLOTS];
};

/* FNV-1a over the plan's 64-bit words. */
static inline uint64_t checksum(const struct plan *p)
{
    uint64_t w[PLAN_WORDS];
    uint64_t h = 0xcbf29ce484222325u;
    memcpy(w, p, sizeof w);
    for (size_t i = 0; i < PLAN_WORDS; i++) {
        h = (h ^ w[i]) * 0x100000001b3u;
    }
    return h;
}

/* Copies the slot's words into c, with relaxed atomic loads. */
static inline void copy_words(struct plan *c, const struct slot *s)
{
    uint64_t w[PLAN_WORDS];
    for (size_t i = 0; i < PLAN_WORDS; i++) {
        w[i] = atomic_load_explicit(&s->word[i], memory_order_relaxed);
    }
    memcpy(c, w, sizeof *c);
}

/* ---- the producer's side ---- */

/* The number of the last plan in the object, 0 if none: a producer that is
   started again goes on from it. */
static inline uint64_t ho_last(const struct shared *sh)
{
    return atomic_load_explicit(&sh->header, memory_order_acquire) >> 2;
}

/* The slot to write the next plan into: the one after the slot the header
   names. Makes its sequence word odd first: one more if it is even, two more
   if it is odd (a producer that died while writing left it so), so that it
   is odd and has changed. */
static inline struct slot *ho_begin(struct shared *sh)
{
    uint64_t h = atomic_load_explicit(&sh->header, memory_order_acquire);
    struct slot *s = &sh->slot[((h & 3) + 1) % SLOTS];
    uint64_t q = atomic_load_explicit(&s->seq, memory_order_relaxed);
    atomic_store_explicit(&s->seq, q + 1 + (q & 1), memory_order_relaxed);
    /* Release fence: a loop whose copy sees any word written after this
       fence also sees the odd sequence word when it reads the word again
       after its acquire fence. */
    atomic_thread_fence(memory_order_release);
    return s;
}

/* Copies one field of the producer's plan mine (field points into mine)
   into the same place in slot s, with relaxed atomic stores. */
static inline void ho_write(struct slot *s, const struct plan *mine, const void *field, size_t size)
{
    size_t first = (size_t)((const char *)field - (const char *)mine) / 8;
    for (size_t i = 0; i < size / 8; i++) {
        uint64_t w;
        memcpy(&w, (const char *)field + 8 * i, sizeof w);
        atomic_store_explicit(&s->word[first + i], w, memory_order_relaxed);
    }
}

/* The plan mine, all written into slot s, is complete: its checksum, then
   the sequence word even, then the header names the slot, in one store. */
static inline void ho_publish(struct shared *sh, struct slot *s, const struct plan *mine)
{
    atomic_store_explicit(&s->sum, checksum(mine), memory_order_relaxed);
    uint64_t q = atomic_load_explicit(&s->seq, memory_order_relaxed);
    /* Release store: a loop that reads this even word with an acquire load
       also sees every word of the plan and its checksum. */
    atomic_store_explicit(&s->seq, (q | 1) + 1, memory_order_release);
    /* Release store: a loop that reads this header with an acquire load also
       sees the slot it names complete. */
    atomic_store_explicit(&sh->header, (mine->number << 2) | (uint64_t)(s - sh->slot), memory_order_release);
}

/* ---- the loop's side ---- */

struct reader {
    struct plan copy[2];  /* private: the plan in use, and room for the next one */
    int cur;              /* copy[cur] is the plan in use, if has is 1 */
    int has;
    uint64_t took;        /* plans taken */
    uint64_t refused;     /* copies refused, all reasons */
    uint64_t busy, torn, bad_sum, not_named; /* the reasons */
    uint64_t seen;        /* the last header dealt with */
};

/* If the header names a plan not yet dealt with, copies it into the
   reader's own memory and, if the copy is complete and is the plan the
   header names, makes it the plan in use. Returns 1 if it took a plan. */
static inline int ho_take(struct reader *r, const struct shared *sh)
{
    /* Acquire load: pairs with the producer's release store of the header,
       so that the slot it names is seen complete. */
    uint64_t h = atomic_load_explicit(&sh->header, memory_order_acquire);
    if (h == 0 || h == r->seen) {
        return 0;   /* nothing new */
    }
    r->seen = h;    /* dealt with now, whether it is taken or refused */
    if ((h & 3) >= SLOTS) {
        r->not_named++;
        r->refused++;
        return 0;
    }
    const struct slot *s = &sh->slot[h & 3];
    /* Acquire load: pairs with the producer's release store, so that after
       an even word the copy sees the plan that word completed. */
    uint64_t q = atomic_load_explicit(&s->seq, memory_order_acquire);
    if (q == 0) {
        return 0;   /* never written: nothing to take */
    }
    if (q & 1) {
        r->busy++;  /* being written */
        r->refused++;
        return 0;
    }

    int next = !r->cur;
    struct plan *c = &r->copy[next];
    uint64_t sum = atomic_load_explicit(&s->sum, memory_order_relaxed);
    copy_words(c, s);
    /* Acquire fence: pairs with the producer's release fence, so that if
       the copy saw any word of a newer write, the reload below sees that
       write's odd sequence word, or a later one. */
    atomic_thread_fence(memory_order_acquire);
    if (atomic_load_explicit(&s->seq, memory_order_relaxed) != q) {
        r->torn++;  /* the producer started writing during the copy */
        r->refused++;
        return 0;
    }
    if (checksum(c) != sum) {
        r->bad_sum++;
        r->refused++;
        return 0;
    }
    if (c->number != h >> 2 || (r->has && c->number <= r->copy[r->cur].number)) {
        r->not_named++; /* not the plan the header names, or not newer than ours */
        r->refused++;
        return 0;
    }
    r->cur = next;
    r->has = 1;
    r->took++;
    return 1;
}

/* The plan in use, or NULL. */
static inline const struct plan *ho_plan(const struct reader *r)
{
    return r->has ? &r->copy[r->cur] : NULL;
}

/* Prints why copies were refused. */
static inline void ho_report(const struct reader *r)
{
    printf("  refused: %llu being written, %llu changed during the copy, %llu with a bad checksum, "
           "%llu not the plan named\n",
           (unsigned long long)r->busy, (unsigned long long)r->torn, (unsigned long long)r->bad_sum,
           (unsigned long long)r->not_named);
}

/* Prints what the shared object holds. */
static inline void ho_show(const struct shared *sh)
{
    uint64_t h = atomic_load_explicit(&sh->header, memory_order_acquire);
    for (int i = 0; i < SLOTS; i++) {
        uint64_t q = atomic_load_explicit(&sh->slot[i].seq, memory_order_acquire);
        uint64_t n = atomic_load_explicit(&sh->slot[i].word[0], memory_order_relaxed);
        printf("  slot %d: plan #%llu, %s%s\n", i, (unsigned long long)n, q & 1 ? "being written" : "complete",
               h != 0 && (int)(h & 3) == i ? ", named in the header" : "");
    }
}

#endif
```

What is new:

* **`struct shared`** is the header and three slots. The header is 0 before
  the first plan, and then the plan's number shifted left by two, with the
  slot in the two low bits.
* **`ho_last()`** takes the last plan's number from the header.
* **`ho_begin()`** picks the slot after the one the header names: with plan
  `n` in slot `n % 3`, plan `n + 1` goes into slot `(n + 1) % 3`.
* **`ho_publish()`** makes the slot's word even, as before, and then stores
  the header with a **release store**: it is there so that a loop that reads
  the header with an acquire load sees the slot it names complete.
* **`ho_take()`** reads the header with an **acquire load**, the other half
  of that release store. If the header is 0, or the one it dealt with last,
  there is nothing new, and `ho_take()` returns after that one read.
  Otherwise it checks the named slot as in step 2, with the same fences, and
  also checks that the copy holds the plan the header names and that it is
  newer than the plan in use. Each header is dealt with once: if its copy is
  refused, the loop keeps its plan and waits for the next header.
* **`ho_show()`** prints the three slots, and which one the header names.

Why three slots, and not two? With two, the producer would start writing the
slot it named a moment ago as soon as it names the other one, and a loop that
read the header just before the change would be copying the slot being
written. With three, the producer comes back to a slot only after two more
plans. The sequence word is still checked, so even a loop held up for that
long refuses the copy rather than take it.

### Build and run

In the host terminal:

```bash
./build.sh
```

In **target 1**:

```bash
./loop
```

In **target 2**:

```bash
./producer
```

Target 1 shows a line for every tenth plan:

```text
loop: waiting for the producer
loop: no plan yet: safe default
loop: plan #1 taken: leaving the safe default
loop: took plan #10
loop: took plan #20
```

After a few seconds, stop the producer with **Ctrl-C** in target 2, then the
loop with **Ctrl-C** in target 1:

```text
loop: stopped; took T plans, 0 of them mixed with another plan; refused 0 copies
  refused: 0 being written, 0 changed during the copy, 0 with a bad checksum, 0 not the plan named
```

The loop never used a half-written plan: it refused no copy and took no
mixed one. It left the safe default once, at the first plan, and never went
back. What this output doesn't show is whether the loop took every plan the
producer published: neither program counts that.

Remove the shared object, so that the next step starts from plan #1. Do it
only now that the loop is stopped (step 4 says why):

```bash
./producer -r
```

```text
producer: removed /handover
```

---

## Step 4: kill the producer while it writes
Duration: 5:00

There's no new code in this step. You kill the producer while it writes a
plan, and see what the loop does with the plans it has.

In **target 1**, start the loop:

```bash
./loop
```

In **target 2**, start the producer in the background:

```bash
./producer &
```

The shell shows the job's number and the producer's process ID before the
producer's first line. Yours will be another number:

```text
[1] 786457
producer: starting at plan #1
```

When target 1 shows `loop: took plan #20`, kill the producer in target 2. It
is almost surely in the middle of a plan:

```bash
kill -9 %1
```

**If the shell doesn't answer** after a few seconds (what you type isn't
shown, or no prompt comes back), the producer is still running and target 1
goes on taking plans. Open another terminal and log in to the target as on
the set-up page, with the address that `echo $VM` printed:

```bash
ssh root@<address>
```

Kill the producer there by the process ID the shell showed after `[1]`:

```bash
kill -9 <process ID>
```

Then go on in that terminal as target 2.

Target 1 shows nothing for a moment: the loop is still acting on the last
plan it took. Then that plan runs out:

```text
loop: took plan #20
loop: plan #20 has run out: safe default
  slot 0: plan #21, being written
  slot 1: plan #19, complete
  slot 2: plan #20, complete, named in the header
```

Your plan numbers may be higher, if you kill the producer later, but the
pattern is the same:

* The loop went on with the last complete plan, the one the header names,
  until its last point, and then went to the safe default.
* The next slot in turn (here slot 0, after slot 2) is still marked as being
  written: the producer died there, part of the way through the next plan,
  and the header never named it. The loop never copied it.

### Start the producer again

In **target 2**, start a new producer, in the foreground this time:

```bash
./producer
```

```text
producer: going on from plan #20
```

and target 1 shows the loop taking its first plan:

```text
loop: plan #21 taken: leaving the safe default
```

The new producer took the last number from the header, and wrote plan #21
into the slot the old one had left odd: `ho_begin()` moved its word on by
two, so it stayed odd while the new plan was written, and became even when
the plan was complete.

Stop the producer with **Ctrl-C** in target 2, then the loop with **Ctrl-C**
in target 1. Its summary says `0 of them mixed` and `refused 0 copies`.

### Before you try it again

To kill the producer at another plan, stop the loop first, then remove the
shared object with `./producer -r`, and start again from the top of this
page.

**Don't run `./producer -r` while a loop is running.** Our loop opens and
maps the object once, when it starts, and never looks for it again. A loop
that is running when you remove the object stays on the object it mapped
(the [`shm_unlink()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/s/shm_unlink.html) page says what becomes of an object that is
still mapped). A producer started after that makes a new object and starts
at plan #1 there, and that loop never sees it: once the last plan it took
has run out, it stays on its safe default until you stop it and start it
again.

---

## Clean up, and what's next
Duration: 2:00

### Clean up

* Remove the shared object, in target 1 or 2, once the loop is stopped:

  ```bash
  ./producer -r
  ```

* Stop the virtual machine with **Ctrl-A** then **X** in its console, or with
  `mkqnximage --stop` in `~/qnx-vm`.

### What's next

[Foresight](https://github.com/Anshul-bajaj17/foresight) goes further, from the same design:

* What it hands over is a reflex that its AI fits every 100 ms, with a tick
  from which the loop may use it. Its loop checks the magic number, the
  version, every size and every number it will read before it switches to a
  new one.
* Its producer keeps track of a plan it has written but not yet named, so
  that it never writes into a slot the loop may still be copying.
* When no command has come from its AI for 150 ms, its loop starts a
  controlled stop and stops using the reflex; until the last reflex expires,
  the street thresholds in it still detect hazards.
* Its AI runs under [`slm`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/s/slm.html), configured to start it again when it dies,
  and its own programs give up root when they start.

### Licence

The code in this codelab is © 2026 Anshul Bajaj, under the MIT licence: each
file says so in its first lines.
