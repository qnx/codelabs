id: epoll-timerfd-on-poll
title: Bring epoll and timerfd Code to QNX with a poll() Backend
summary: Give a small program written for Linux's epoll and timerfd a backend that provides those calls on poll(), test it on Linux, and run the program on QNX 8.0 with its code unchanged.
categories: Porting & Open Source, System Programming
tags: intermediate
platforms: QEMU
published: YYYY-MM-DD
featured: false
status: draft
authors: Anshul Bajaj
feedback_link: https://github.com/qnx/codelabs/issues

# Bring epoll and timerfd Code to QNX with a poll() Backend

## Overview
Duration: 3:00

Many Linux programs are built around one event loop: they put their sockets
and timers in an epoll instance and wait in `epoll_wait()` for whichever is
ready. In this codelab you take a small program of that kind that we wrote,
`beat`, and build it for QNX 8.0 without changing a line of it. The program is
written for Linux's epoll and timerfd; you write a backend that provides those
calls on
[`poll()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/poll.html),
in a folder of its own, and the program is built against it. At the end the
program and the backend's tests run on a QNX 8.0 target:

Recorded on QNX 8.0 in a QEMU virtual machine, on a laptop.

```text
received "beat 1"
received "beat 2"
received "beat 3"
3 sent, 3 received
```

### What you'll build

![beat.c includes sys/epoll.h and sys/timerfd.h. Built with gcc alone, it gets the C library's headers and functions. Built with -I platform/poll and our epoll_timerfd.c, by gcc for Linux or by qcc for QNX 8.0, it gets our headers, which rename the calls to poll_epoll_create1() and the others, and our functions, which run poll().](epoll-on-poll-layout.svg)

`beat` has one UDP socket and one periodic timer in its loop. You give it a
backend in four steps, and test each step on Linux before the next:

1. A platform folder whose headers stand in for the Linux ones, so that
   `beat.c` has no `#ifdef`.
2. `epoll_create1()` and `epoll_ctl()`, with the interest list kept in the
   process.
3. `epoll_wait()` on `poll()`: level-triggered only, at most `maxevents`
   descriptors at a time, each in its turn, and `EINTR` passed back to the
   caller.
4. Timers, each one end of a socket pair, which `epoll_wait()` writes into
   when they are due.

Then you build `beat` and the tests with
[`qcc`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/q/qcc.html)
and run them on a QNX 8.0 virtual machine, and you find a defect that we
planted in a copy of the backend, with the tests.

### What you'll learn

* How a folder of headers on the include path lets the same code build against
  another implementation of the calls it uses, with no `#ifdef`.
* How our backend keeps an epoll interest list in the process and waits on it
  with `poll()`.
* How our backend turns a timer into a descriptor that `poll()` can wait on:
  one end of a socket pair, written to from inside `epoll_wait()`.
* How small test programs, and defects planted on purpose, show whether a
  backend does what the program needs.

### Where this comes from

This is a cut-down version of the event-loop backend in our QNX 8.0 port of
[mavlink-router](https://github.com/mavlink-router/mavlink-router), which
routes MAVLink between a flight controller and ground endpoints.
mavlink-router is written for Linux's epoll and timerfd; our backend provides
those calls on `poll()`, in a folder of its own, so that the router's code
needed no per-system `#ifdef`. That layout is the one mavlink-router's
maintainer asked for in the review of the FreeBSD port
([mavlink-router#484](https://github.com/mavlink-router/mavlink-router/pull/484)).
The port is offered upstream in
[mavlink-router#510](https://github.com/mavlink-router/mavlink-router/pull/510).
The last page says where the full backend lives, and what it does that this
one leaves out.

### What you'll need

* A Linux host with `gcc`, `curl` and `patch`, and QNX SDP 8.0 installed. A
  non-commercial licence is free: see
  [Get a non-commercial QNX licence](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/).
* A QNX 8.0 x86_64 target that you can log in to as root over ssh. The next
  page builds one with
  [`mkqnximage`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/m/mkqnximage.html)
  and QEMU.
* Some C, and an idea of what `epoll_wait()` is for.

This codelab was tested with QNX SDP 8.0 on an Ubuntu 24.04 host (under WSL
2), with gcc 13.3, and with a QEMU target built by `mkqnximage` as the next
page shows.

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

Any QNX 8.0 x86_64 target that you can log in to as root over ssh will do. To
make one, build a QEMU virtual machine with
[`mkqnximage`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/m/mkqnximage.html).
QEMU and the network bridge the virtual machine uses must be set up first: the
[Install QEMU](https://qnx.github.io/codelabs/qsti-qemu-on-wsl/) step of the
codelab on running the QSTI on QEMU shows the commands. (This codelab was
tested on a host where all of that had been done before.)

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
machine again with `mkqnximage --run` in its console, with the same options as
above:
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
mkdir -p ~/beat/tests && cd ~/beat
```

Download the program and its tests. They are in the `codelab` folder of our
[mavlink-router-qnx](https://github.com/Anshul-bajaj17/mavlink-router-qnx)
repository, and these lines fetch them as they were at one commit, so that
they are the files this page shows:

```bash
base=https://raw.githubusercontent.com/Anshul-bajaj17/mavlink-router-qnx/f8f65480a315d3ba313dabbb7b50d6d5f77f2cb8/codelab
curl -fsSL -o beat.c $base/beat.c
for f in check.h test_ctl.c test_wait.c test_timer.c; do curl -fsSL -o tests/$f $base/tests/$f; done
```

### A target terminal

Open one more terminal and log in to the target in it, with the address that
`echo $VM` printed:

```bash
ssh root@<address>
```

We call it the **target terminal**. You run the QNX builds of the programs in
it, from root's home directory, where `build.sh` copies them on the page that
runs them on QNX. Until then, everything happens in the host terminal, in
`~/beat`.

---

## The program: one socket and one timer
Duration: 4:00

This is `beat.c`, as you downloaded it:

```c
/* SPDX-FileCopyrightText: 2026 Anshul Bajaj
 * SPDX-License-Identifier: Apache-2.0
 *
 * beat.c: a small event loop, written for Linux's epoll and timerfd. It has
 * one UDP socket and one periodic timer in its loop. At each tick of the
 * timer it sends a numbered beat to its own socket, and it prints each beat
 * that arrives there.
 *
 *   beat [count]
 *
 * It stops once count beats have arrived (with no count, never), or at
 * SIGINT or SIGTERM.
 */
#include <sys/epoll.h>
#include <sys/timerfd.h>

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static volatile sig_atomic_t stop;

static void on_signal(int sig)
{
    stop = sig;
}

static int fail(const char *what)
{
    fprintf(stderr, "beat: %s: %s\n", what, strerror(errno));
    return 1;
}

int main(int argc, char *argv[])
{
    int count = argc > 1 ? atoi(argv[1]) : 0;
    int sent = 0, received = 0;

    /* The handler only sets stop. When a signal ends the wait, epoll_wait()
     * returns -1 with EINTR, and the loop looks at stop. */
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    /* A UDP socket on a free port of 127.0.0.1, connected to itself. */
    struct sockaddr_in addr;
    socklen_t len = sizeof addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0 || bind(sock, (struct sockaddr *)&addr, sizeof addr) < 0
        || getsockname(sock, (struct sockaddr *)&addr, &len) < 0
        || connect(sock, (struct sockaddr *)&addr, sizeof addr) < 0)
        return fail("socket");

    /* A timer that is due once a second, from a second from now. */
    struct itimerspec every_second;
    memset(&every_second, 0, sizeof every_second);
    every_second.it_value.tv_sec = 1;
    every_second.it_interval.tv_sec = 1;
    int tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (tfd < 0 || timerfd_settime(tfd, 0, &every_second, NULL) < 0)
        return fail("timer");

    /* Both in one epoll instance, each known by its descriptor. */
    int ep = epoll_create1(EPOLL_CLOEXEC);
    struct epoll_event ev = {.events = EPOLLIN, .data.fd = sock};
    if (ep < 0 || epoll_ctl(ep, EPOLL_CTL_ADD, sock, &ev) < 0)
        return fail("epoll");
    ev.data.fd = tfd;
    if (epoll_ctl(ep, EPOLL_CTL_ADD, tfd, &ev) < 0)
        return fail("epoll");

    while (!stop && (count == 0 || received < count)) {
        struct epoll_event events[8];
        int n = epoll_wait(ep, events, 8, -1);
        if (n < 0) {
            if (errno == EINTR)
                continue; /* a signal: the loop's condition looks at stop */
            return fail("epoll_wait");
        }
        for (int i = 0; i < n; i++) {
            if (events[i].data.fd == tfd) {
                uint64_t ticks;
                if (read(tfd, &ticks, sizeof ticks) != (ssize_t)sizeof ticks)
                    continue;
                if (count == 0 || sent < count) {
                    char beat[32];
                    int size = snprintf(beat, sizeof beat, "beat %d", ++sent);
                    send(sock, beat, size, 0);
                }
            } else if (events[i].data.fd == sock) {
                char beat[32];
                ssize_t size = recv(sock, beat, sizeof beat - 1, 0);
                if (size < 0)
                    continue;
                beat[size] = '\0';
                printf("received \"%s\"\n", beat);
                received++;
            }
        }
    }

    if (stop)
        printf("stopped by %s\n", stop == SIGINT ? "SIGINT" : "SIGTERM");
    printf("%d sent, %d received\n", sent, received);
    close(ep);
    close(tfd);
    close(sock);
    return 0;
}
```

`beat` binds a UDP socket to a free port of `127.0.0.1` and connects it to
itself, so that what it sends there comes back to it. It makes a timer with
`timerfd_create()` and arms it with `timerfd_settime()`: from then on the
timer's descriptor becomes readable each time the timer is due. Both
descriptors go into one epoll instance, and the loop waits in `epoll_wait()`
for either. When the timer is readable, `beat` reads it and sends the next
numbered beat; when the socket is readable, it receives a beat and prints it.

It stops when `count` beats have arrived, or when **Ctrl-C** (`SIGINT`) or
`SIGTERM` comes. Its handler only sets `stop`. When the signal ends the wait,
`epoll_wait()` returns -1 with `EINTR`, and the loop goes round and finds
`stop` set.

In the host terminal, in `~/beat`, build it with the C library's epoll and
timerfd, and run it until three beats have arrived:

```bash
gcc -Wall -Wextra -O2 -o beat beat.c
./beat 3
```

```text
received "beat 1"
received "beat 2"
received "beat 3"
3 sent, 3 received
```

### What the backend must provide

Everything `beat` needs from epoll and timerfd comes through `<sys/epoll.h>`
and `<sys/timerfd.h>`:

* `epoll_create1()` with `EPOLL_CLOEXEC`; `epoll_ctl()` with `EPOLL_CTL_ADD`;
  `epoll_wait()`, with a timeout of -1; `struct epoll_event`, with `EPOLLIN`
  and the `fd` member of its `data`.
* `timerfd_create()` with `CLOCK_MONOTONIC`, `TFD_NONBLOCK` and `TFD_CLOEXEC`;
  `timerfd_settime()` with a relative time and a period; and `read()` of 8
  bytes from the timer's descriptor.

Our backend provides a little more: `EPOLL_CTL_MOD`, `EPOLL_CTL_DEL` and
`EPOLLOUT`, which mavlink-router's loop uses, and timeouts and absolute times,
as the full backend has them. It is level-triggered only.

---

## Step 1: a platform folder
Duration: 4:00

The backend lives in a folder of its own, `platform/poll`. Its headers have
the names of the ones `beat.c` includes, `sys/epoll.h` and `sys/timerfd.h`.
Built with `-I platform/poll`, `beat.c` finds ours first, because `gcc` looks
in the folders given with `-I` before the standard ones. So `beat.c` stays as
it is: it has no `#ifdef`, and doesn't know which epoll it gets.

This is the layout of mavlink-router's port: each system that needs one gets a
folder `src/platform/<system>/`, and the epoll backend has
`src/platform/poll/`.

Make the folder:

```bash
mkdir -p platform/poll/sys
```

Create `platform/poll/sys/epoll.h`:

```c
/* SPDX-FileCopyrightText: 2026 Anshul Bajaj
 * SPDX-License-Identifier: Apache-2.0
 *
 * sys/epoll.h of the poll() backend: the epoll calls, types and constants
 * that beat.c, the backend and its tests use, provided by
 * platform/poll/epoll_timerfd.c.
 * Level-triggered only. The functions are renamed, so that they never clash
 * with a C library's own epoll.
 */
#ifndef PLATFORM_POLL_SYS_EPOLL_H
#define PLATFORM_POLL_SYS_EPOLL_H

#include <fcntl.h>
#include <stdint.h>

#define EPOLL_CLOEXEC O_CLOEXEC

#define EPOLLIN      0x001
#define EPOLLPRI     0x002
#define EPOLLOUT     0x004
#define EPOLLERR     0x008
#define EPOLLHUP     0x010
#define EPOLLONESHOT (1U << 30)
#define EPOLLET      (1U << 31)

#define EPOLL_CTL_ADD 1
#define EPOLL_CTL_DEL 2
#define EPOLL_CTL_MOD 3

typedef union epoll_data {
    void *ptr;
    int fd;
    uint32_t u32;
    uint64_t u64;
} epoll_data_t;

struct epoll_event {
    uint32_t events;
    epoll_data_t data;
};

#define epoll_create1 poll_epoll_create1
#define epoll_ctl     poll_epoll_ctl
#define epoll_wait    poll_epoll_wait

int epoll_create1(int flags);
int epoll_ctl(int epfd, int op, int fd, struct epoll_event *event);
int epoll_wait(int epfd, struct epoll_event *events, int maxevents, int timeout);

#endif
```

and `platform/poll/sys/timerfd.h`:

```c
/* SPDX-FileCopyrightText: 2026 Anshul Bajaj
 * SPDX-License-Identifier: Apache-2.0
 *
 * sys/timerfd.h of the poll() backend: the timerfd calls and constants that
 * beat.c, the backend and its tests use, provided by
 * platform/poll/epoll_timerfd.c. A timer's expiries are written to it from
 * inside epoll_wait(), so it becomes readable only while a thread waits
 * there, and read() returns 1, not the number of expiries. The functions
 * are renamed, so that they never clash with a C library's own timerfd.
 */
#ifndef PLATFORM_POLL_SYS_TIMERFD_H
#define PLATFORM_POLL_SYS_TIMERFD_H

#include <fcntl.h>
#include <time.h>

#define TFD_NONBLOCK      O_NONBLOCK
#define TFD_CLOEXEC       O_CLOEXEC
#define TFD_TIMER_ABSTIME 1

#define timerfd_create  poll_timerfd_create
#define timerfd_settime poll_timerfd_settime

int timerfd_create(int clockid, int flags);
int timerfd_settime(int fd, int flags, const struct itimerspec *new_value,
                    struct itimerspec *old_value);

#endif
```

The types and constants are the ones `beat.c`, the backend and its tests use
by name. The `#define` lines rename the functions: `beat.c` still calls
`epoll_wait()`, but what it calls is `poll_epoll_wait()`. With the new names,
a build always says which epoll it uses: `nm` shows the `poll_` names, and a
build that leaves out `epoll_timerfd.c` fails to link, instead of linking
quietly against a C library's own `epoll_wait()`, if it has one. Nor do our
functions ever take the place of a C library's own for any other code in the
program.

Compile `beat.c` against the new headers, without linking it, and list the
functions it calls that start with `poll_`:

```bash
gcc -Wall -Wextra -O2 -I platform/poll -c -o beat-poll.o beat.c
nm -u beat-poll.o | grep poll_
```

```text
                 U poll_epoll_create1
                 U poll_epoll_ctl
                 U poll_epoll_wait
                 U poll_timerfd_create
                 U poll_timerfd_settime
```

These are the five functions the next three steps write, in
`platform/poll/epoll_timerfd.c`.

---

## Step 2: the interest list
Duration: 7:00

An epoll instance is a descriptor, and the descriptors it watches are its
**interest list**. Our backend keeps that list in the process, in a
`struct instance`, and the descriptor it hands out is an open `/dev/null`, so
that the program's `close()` works on it as on any other.

Create `platform/poll/epoll_timerfd.c`. Its includes are the ones the whole
file needs once step 4 is done:

```c
/* SPDX-FileCopyrightText: 2026 Anshul Bajaj
 * SPDX-License-Identifier: Apache-2.0
 *
 * epoll_timerfd.c: epoll and timerfd on poll(), for a program written for
 * Linux's epoll and timerfd. One thread only: nothing here takes a lock.
 */
#include <sys/epoll.h>
#include <sys/timerfd.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

/* An epoll instance is an open /dev/null, so that close() works on it, and
 * an interest list kept here, in the process. */
struct interest {
    int fd;
    uint32_t events;
    epoll_data_t data;
};

struct instance {
    int epfd;
    struct interest *list;
    int count, size;
    int next; /* where epoll_wait() starts looking next time */
};

static struct instance *instances;
static int n_instances;

static struct instance *find_instance(int epfd)
{
    for (int i = 0; i < n_instances; i++)
        if (instances[i].epfd == epfd)
            return &instances[i];
    return NULL;
}

static int find_fd(const struct instance *in, int fd)
{
    for (int i = 0; i < in->count; i++)
        if (in->list[i].fd == fd)
            return i;
    return -1;
}

int epoll_create1(int flags)
{
    if (flags & ~EPOLL_CLOEXEC) {
        errno = EINVAL;
        return -1;
    }
    int fd = open("/dev/null", O_RDONLY | (flags & EPOLL_CLOEXEC ? O_CLOEXEC : 0));
    if (fd < 0)
        return -1;

    /* An instance listed under this number was closed: start it afresh. */
    struct instance *in = find_instance(fd);
    if (in != NULL) {
        free(in->list);
    } else {
        struct instance *more = realloc(instances, (n_instances + 1) * sizeof *more);
        if (more == NULL) {
            close(fd);
            errno = ENOMEM;
            return -1;
        }
        instances = more;
        in = &instances[n_instances++];
    }
    *in = (struct instance){.epfd = fd};
    return fd;
}

int epoll_ctl(int epfd, int op, int fd, struct epoll_event *event)
{
    struct instance *in = find_instance(epfd);
    if ((in == NULL && fcntl(epfd, F_GETFD) < 0) || fd < 0 || fcntl(fd, F_GETFD) < 0) {
        errno = EBADF; /* epfd or fd is not open */
        return -1;
    }
    if (in == NULL || fd == epfd) {
        errno = EINVAL; /* not an instance, or an instance watching itself */
        return -1;
    }
    if (op == EPOLL_CTL_ADD || op == EPOLL_CTL_MOD) {
        if (event == NULL) {
            errno = EFAULT;
            return -1;
        }
        if (event->events & (EPOLLET | EPOLLONESHOT)) {
            errno = EINVAL; /* level-triggered only */
            return -1;
        }
    }

    int i = find_fd(in, fd);
    switch (op) {
    case EPOLL_CTL_ADD:
        /* Still listed: closed without EPOLL_CTL_DEL, and the number used
         * again. epoll forgets a descriptor when it is closed, so replace it. */
        if (i < 0) {
            if (in->count == in->size) {
                int size = in->size ? 2 * in->size : 8;
                struct interest *more = realloc(in->list, size * sizeof *more);
                if (more == NULL) {
                    errno = ENOMEM;
                    return -1;
                }
                in->list = more;
                in->size = size;
            }
            i = in->count++;
            in->list[i].fd = fd;
        }
        in->list[i].events = event->events;
        in->list[i].data = event->data;
        return 0;
    case EPOLL_CTL_MOD:
        if (i < 0) {
            errno = ENOENT;
            return -1;
        }
        in->list[i].events = event->events;
        in->list[i].data = event->data;
        return 0;
    case EPOLL_CTL_DEL:
        if (i < 0) {
            errno = ENOENT;
            return -1;
        }
        in->list[i] = in->list[--in->count]; /* the last one takes its place */
        return 0;
    }
    errno = EINVAL;
    return -1;
}
```

* `epoll_create1()` opens `/dev/null`, with `O_CLOEXEC` if the caller asked
  for `EPOLL_CLOEXEC`, and starts an empty list under that number. If an
  instance with that number is still listed, its descriptor was closed, so its
  list is dropped.
* `epoll_ctl()` checks its arguments and then adds, changes or deletes one
  entry. It refuses `EPOLLET` and `EPOLLONESHOT` with `EINVAL`: the backend is
  level-triggered only, as `beat` and mavlink-router's loop are.
* `EPOLL_CTL_ADD` of a number that is already in the list replaces the entry.
  A program that closes a descriptor without `EPOLL_CTL_DEL` expects epoll to
  forget it, and the next descriptor it opens may get the same number. Our
  list can't see the `close()`, so it treats the new `ADD` as a new
  descriptor.

### The calls in this step

Each links to its page in the QNX 8.0 documentation:

* [`open()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/o/open.html):
  `epoll_create1()` opens `/dev/null` with it, to have a descriptor that the
  caller can close.
* [`fcntl()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/f/fcntl.html):
  `epoll_ctl()` asks it for a descriptor's flags (`F_GETFD`), to refuse a
  descriptor that is not open with `EBADF`, and to answer `EINVAL` for an
  `epfd` that is open but is not one of our instances.

### Test it on Linux

`tests/test_ctl.c` checks what `epoll_create1()` and `epoll_ctl()` return, and
how they set `errno`. Each `CHECK()` that fails prints its line;
`tests/check.h` has the few lines that do this, and a watchdog: `start()`
calls `alarm(20)`, so that a test program that hangs is ended by `SIGALRM`.
Build it with your backend and run it:

```bash
gcc -Wall -Wextra -O2 -I platform/poll -o test_ctl tests/test_ctl.c platform/poll/epoll_timerfd.c
./test_ctl
```

```text
test_ctl
create_and_close
  ok
add_modify_delete
  ok
level_triggered_only
  ok
bad_arguments
  ok
a_reused_number_replaces_the_entry
  ok
28 checks, 0 failed
```

---

## Step 3: epoll_wait() on poll()
Duration: 9:00

`epoll_wait()` hands the whole interest list to `poll()`, and turns what comes
back into `struct epoll_event`s:

![One call of our epoll_wait(). Each round: fire the due timers (step 4); work out how long to wait, the time left of the timeout, cut short by the next timer (step 4); run poll() on the whole list. If poll() fails, return -1 with its errno, EINTR among them. Otherwise collect at most maxevents ready descriptors, starting after the last one reported, and drop the ones closed without EPOLL_CTL_DEL. If any were collected, return their number; if the timeout is over, return 0; otherwise go round again.](epoll-wait-round.svg)

Add this to the end of `platform/poll/epoll_timerfd.c`, leaving a blank line
before it:

```c
/* Helpers for epoll_wait() and the timers. */
#define NS_PER_MS  1000000ULL
#define NS_PER_SEC 1000000000ULL

static uint64_t now_ns(clockid_t clock)
{
    struct timespec ts;
    clock_gettime(clock, &ts);
    return (uint64_t)ts.tv_sec * NS_PER_SEC + (uint64_t)ts.tv_nsec;
}

/* What is left of a timeout in milliseconds that began at start: -1 stays
 * -1 (wait for ever). */
static int time_left(uint64_t start, int timeout)
{
    if (timeout <= 0)
        return timeout;
    uint64_t spent = (now_ns(CLOCK_MONOTONIC) - start) / NS_PER_MS;
    return spent >= (uint64_t)timeout ? 0 : timeout - (int)spent;
}

static short to_poll(uint32_t events)
{
    short p = 0;
    if (events & EPOLLIN)
        p |= POLLIN;
    if (events & EPOLLPRI)
        p |= POLLPRI;
    if (events & EPOLLOUT)
        p |= POLLOUT;
    return p;
}

static uint32_t to_epoll(short revents, uint32_t wanted)
{
    uint32_t e = 0;
    if (revents & POLLIN)
        e |= EPOLLIN;
    if (revents & POLLPRI)
        e |= EPOLLPRI;
    if (revents & POLLOUT)
        e |= EPOLLOUT;
    if (revents & POLLERR)
        e |= EPOLLERR;
    if (revents & POLLHUP) /* a reader then reads end of file: tell it too */
        e |= EPOLLHUP | (wanted & EPOLLIN);
    return e & (wanted | EPOLLERR | EPOLLHUP);
}

/* epoll_wait(): one poll() on the whole interest list. Level-triggered: a
 * descriptor that is still ready is reported again at the next call. */
int epoll_wait(int epfd, struct epoll_event *events, int maxevents, int timeout)
{
    struct instance *in = find_instance(epfd);
    if (in == NULL) {
        errno = fcntl(epfd, F_GETFD) < 0 ? EBADF : EINVAL; /* not open, or not an instance */
        return -1;
    }
    if (events == NULL || maxevents <= 0) {
        errno = EINVAL;
        return -1;
    }

    const uint64_t start = now_ns(CLOCK_MONOTONIC);
    for (;;) {
        int wait = time_left(start, timeout);

        int count = in->count;
        struct pollfd *p = calloc(count > 0 ? count : 1, sizeof *p);
        if (p == NULL) {
            errno = ENOMEM;
            return -1;
        }
        for (int i = 0; i < count; i++) {
            p[i].fd = in->list[i].fd;
            p[i].events = to_poll(in->list[i].events);
        }

        int r = poll(p, count, wait);
        if (r < 0) {
            int e = errno;
            free(p);
            errno = e;
            return -1; /* EINTR too: what a signal means is the caller's to decide */
        }

        /* At most maxevents, starting where the last call stopped, so that
         * every ready descriptor gets its turn. */
        int n = 0, last = -1;
        for (int k = 0; k < count && n < maxevents; k++) {
            int j = (in->next + k) % count;
            uint32_t e = to_epoll(p[j].revents, in->list[j].events);
            if (e == 0)
                continue;
            events[n].events = e;
            events[n].data = in->list[j].data;
            n++;
            last = j;
        }
        if (last >= 0)
            in->next = (last + 1) % count;

        /* A descriptor closed without EPOLL_CTL_DEL leaves the list. */
        for (int j = count - 1; j >= 0; j--)
            if (p[j].revents & POLLNVAL)
                in->list[j] = in->list[--in->count];
        free(p);

        if (n > 0)
            return n;
        if (time_left(start, timeout) == 0)
            return 0;
        /* Woken for a timer, or only closed descriptors were found: again. */
    }
}
```

* **Level-triggered.** Each call asks `poll()` afresh about every descriptor
  in the list, so one that is still ready, because nobody read it, is reported
  again. That is what `beat` and every level-triggered loop expect.
* **`maxevents`, each in its turn.** When more descriptors are ready than
  `maxevents`, the call reports the first `maxevents` it finds, and `in->next`
  remembers where it stopped; the next call starts there. A loop that asks for
  one event at a time still sees every ready descriptor.
* **`EINTR` goes back to the caller.** If `poll()` returns -1, `epoll_wait()`
  returns -1 too, with `poll()`'s `errno`, `EINTR` included. It doesn't wait
  again after a signal: only the caller knows what the signal means, and
  `beat` goes round its loop and finds `stop` set.
* **A hang-up reaches a reader.** `to_epoll()` reports `POLLHUP` as
  `EPOLLHUP`, and also as `EPOLLIN` if the caller asked for `EPOLLIN`, so that
  a reader reads, gets end of file and closes.
* **A closed descriptor leaves the list.** The call drops every descriptor
  that comes back with `POLLNVAL`, the flag for a descriptor that is not open,
  such as one closed without `EPOLL_CTL_DEL`.
* **The timeout.** A call can go round more than once (the next step adds a
  reason), so `time_left()` works out how much of the caller's timeout is left
  at each round, from `CLOCK_MONOTONIC`.

### The calls in this step

* [`poll()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/poll.html):
  each round hands it one `struct pollfd` for each entry of the interest list,
  with `POLLIN`, `POLLPRI` and `POLLOUT` as the entry asks, and the round's
  timeout in milliseconds.
* [`clock_gettime()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/clock_gettime.html):
  `time_left()` reads `CLOCK_MONOTONIC` with it.
* [`fcntl()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/f/fcntl.html):
  `epoll_wait()` checks `epfd` with it, as `epoll_ctl()` does.

### Test it on Linux

`tests/test_wait.c` checks each of these: a wait with nothing ready, which
returns 0 with a timeout of 0, and only after the whole timeout otherwise; a
descriptor reported while it is ready and not after it has been read;
`EPOLLOUT` when it was asked for; a deleted descriptor not reported; a pipe
whose writer has closed, reported to its reader as `EPOLLIN`; a closed
descriptor leaving the list; three ready descriptors taking turns at
`maxevents` 1; 150 descriptors in one call; and a signal ending a wait with
`EINTR`:

```bash
gcc -Wall -Wextra -O2 -I platform/poll -o test_wait tests/test_wait.c platform/poll/epoll_timerfd.c
./test_wait
```

```text
test_wait
nothing_ready
  ok
readable_and_level_triggered
  ok
writable_when_asked
  ok
deleted_is_not_reported
  ok
hang_up_reaches_the_reader
  ok
closed_without_delete_leaves_the_list
  ok
maxevents_takes_turns
  ok
many_descriptors
  ok
a_signal_ends_the_wait
  ok
57 checks, 0 failed
```

---

## Step 4: timers on a socket pair
Duration: 9:00

Our backend waits in `poll()`, which takes a list of descriptors, so our timer
is a descriptor: one end of a stream socket pair from `socketpair()`. The
caller gets one end; the backend keeps the other, and when the timer is due,
`epoll_wait()` writes 8 bytes into it, the value 1. The caller's end is then
readable, and `beat` reads those 8 bytes, as it would read a timerfd.

Nothing else writes into the socket, so a timer becomes readable only while
the program waits in `epoll_wait()`. That is enough for a program like `beat`
or mavlink-router, whose timers are all in the loop's interest list. And a
read gets 1, however many times the timer was due since the last read.

Add this block to `platform/poll/epoll_timerfd.c`, just above the comment that
starts `/* epoll_wait(): one poll() on the whole interest list`, with a blank
line between them:

```c
/* A timerfd is one end of a stream socket pair. The other end is ours:
 * epoll_wait() writes 8 bytes (the value 1) into it when the timer is due. */
struct timer {
    int rfd;            /* the caller's end */
    int wfd;            /* ours */
    clockid_t clock;
    uint64_t due_ns;    /* 0: disarmed */
    uint64_t period_ns; /* 0: fires once */
};

static struct timer *timers;
static int n_timers;

static struct timer *find_timer(int fd)
{
    for (int i = 0; i < n_timers; i++)
        if (timers[i].rfd == fd)
            return &timers[i];
    return NULL;
}

static int readable_now(int fd)
{
    struct pollfd p = {.fd = fd, .events = POLLIN};
    return poll(&p, 1, 0) > 0 && (p.revents & POLLIN);
}

/* Writes an expiry into the socket of each timer that is due, and moves its
 * due time on. */
static void fire_due_timers(void)
{
    for (int i = 0; i < n_timers; i++) {
        struct timer *t = &timers[i];
        if (t->due_ns == 0)
            continue;
        uint64_t now = now_ns(t->clock);
        if (t->due_ns > now)
            continue;
        /* The last expiry not read yet keeps it readable: write only when
         * it has been read. */
        if (!readable_now(t->rfd)) {
            uint64_t one = 1;
            if (send(t->wfd, &one, sizeof one, MSG_NOSIGNAL) < 0 && errno == EPIPE) {
                t->due_ns = 0; /* the caller closed its end */
                continue;
            }
        }
        if (t->period_ns == 0)
            t->due_ns = 0;
        else /* the next due time on the timer's schedule, after now */
            t->due_ns += ((now - t->due_ns) / t->period_ns + 1) * t->period_ns;
    }
}

/* Milliseconds until the first armed timer in this instance's list is due
 * (rounded up, so never early), or -1 if there is none. */
static int ms_to_next_timer(const struct instance *in)
{
    int64_t best = -1;
    for (int i = 0; i < n_timers; i++) {
        const struct timer *t = &timers[i];
        if (t->due_ns == 0 || find_fd(in, t->rfd) < 0)
            continue;
        uint64_t now = now_ns(t->clock);
        int64_t ms = t->due_ns <= now ? 0 : (int64_t)((t->due_ns - now + NS_PER_MS - 1) / NS_PER_MS);
        if (best < 0 || ms < best)
            best = ms;
    }
    return best > INT_MAX ? INT_MAX : (int)best;
}

int timerfd_create(int clockid, int flags)
{
    if ((clockid != CLOCK_MONOTONIC && clockid != CLOCK_REALTIME)
        || (flags & ~(TFD_NONBLOCK | TFD_CLOEXEC))) {
        errno = EINVAL;
        return -1;
    }
    int p[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, p) < 0)
        return -1;
    fcntl(p[1], F_SETFL, fcntl(p[1], F_GETFL) | O_NONBLOCK); /* ours never blocks */
    fcntl(p[1], F_SETFD, FD_CLOEXEC);
    if (flags & TFD_NONBLOCK)
        fcntl(p[0], F_SETFL, fcntl(p[0], F_GETFL) | O_NONBLOCK);
    if (flags & TFD_CLOEXEC)
        fcntl(p[0], F_SETFD, FD_CLOEXEC);

    /* A timer listed under this number was closed: start it afresh. */
    struct timer *t = find_timer(p[0]);
    if (t != NULL) {
        close(t->wfd);
    } else {
        struct timer *more = realloc(timers, (n_timers + 1) * sizeof *more);
        if (more == NULL) {
            close(p[0]);
            close(p[1]);
            errno = ENOMEM;
            return -1;
        }
        timers = more;
        t = &timers[n_timers++];
    }
    *t = (struct timer){.rfd = p[0], .wfd = p[1], .clock = clockid};
    return p[0];
}

static uint64_t to_ns(struct timespec ts)
{
    return (uint64_t)ts.tv_sec * NS_PER_SEC + (uint64_t)ts.tv_nsec;
}

static struct timespec to_timespec(uint64_t ns)
{
    struct timespec ts = {.tv_sec = (time_t)(ns / NS_PER_SEC), .tv_nsec = (long)(ns % NS_PER_SEC)};
    return ts;
}

int timerfd_settime(int fd, int flags, const struct itimerspec *new_value,
                    struct itimerspec *old_value)
{
    struct timer *t = find_timer(fd);
    if (t == NULL || (flags & ~TFD_TIMER_ABSTIME)) {
        errno = EINVAL;
        return -1;
    }
    if (new_value == NULL) {
        errno = EFAULT;
        return -1;
    }
    if (new_value->it_value.tv_sec < 0 || new_value->it_interval.tv_sec < 0
        || new_value->it_value.tv_nsec < 0 || new_value->it_value.tv_nsec >= (long)NS_PER_SEC
        || new_value->it_interval.tv_nsec < 0 || new_value->it_interval.tv_nsec >= (long)NS_PER_SEC) {
        errno = EINVAL;
        return -1;
    }

    uint64_t now = now_ns(t->clock);
    if (old_value != NULL) {
        old_value->it_value = to_timespec(t->due_ns == 0 ? 0 : t->due_ns > now ? t->due_ns - now : 1);
        old_value->it_interval = to_timespec(t->period_ns);
    }

    /* Setting the timer drops an expiry that has not been read. */
    uint64_t dropped;
    while (readable_now(t->rfd) && read(t->rfd, &dropped, sizeof dropped) > 0) {
    }

    uint64_t value = to_ns(new_value->it_value);
    t->period_ns = to_ns(new_value->it_interval);
    if (value == 0)
        t->due_ns = 0;
    else
        t->due_ns = flags & TFD_TIMER_ABSTIME ? value : now + value;
    return 0;
}
```

Then, in `epoll_wait()`, replace this line:

```c
        int wait = time_left(start, timeout);
```

with these:

```c
        fire_due_timers();
        int wait = time_left(start, timeout);
        int next = ms_to_next_timer(in);
        if (next >= 0 && (wait < 0 || next < wait))
            wait = next;
```

* `timerfd_create()` makes the socket pair, makes our end non-blocking, and
  applies `TFD_NONBLOCK` and `TFD_CLOEXEC` to the caller's end.
* `timerfd_settime()` sets the time the timer is next due (relative, or
  absolute with `TFD_TIMER_ABSTIME`), and its period; 0 disarms it. It drops
  an expiry that has not been read yet.
* `fire_due_timers()`, at the start of each round of `epoll_wait()`, writes an
  expiry into each timer that is due, unless the last one is still unread, and
  moves the due time on by whole periods.
* `ms_to_next_timer()` gives `poll()` a timeout that ends when the next timer
  in the list is due, rounded up to a whole millisecond. `fire_due_timers()`
  writes a timer only once it is due, so a timer is never early. When that
  timeout ends, the next round writes the timer and reports it.

### The calls in this step

* `socketpair()` and `send()`
  ([networking APIs](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.io_sock/topic/socket_api.html)):
  `timerfd_create()` makes one `AF_UNIX`, `SOCK_STREAM` pair for each timer,
  and `fire_due_timers()` writes each expiry with `send()` and `MSG_NOSIGNAL`,
  and disarms the timer if `send()` fails with `EPIPE`.
* [`fcntl()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/f/fcntl.html):
  sets `O_NONBLOCK` and `FD_CLOEXEC` on the ends.
* [`read()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/r/read.html):
  `timerfd_settime()` reads away an expiry that has not been read.
* [`clock_gettime()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/clock_gettime.html):
  each timer's due time is kept on the clock it was made with,
  `CLOCK_MONOTONIC` or `CLOCK_REALTIME`.

If a build fails and you can't see why, compare your file with ours:
[`codelab/platform/poll/epoll_timerfd.c`](https://github.com/Anshul-bajaj17/mavlink-router-qnx/blob/f8f65480a315d3ba313dabbb7b50d6d5f77f2cb8/codelab/platform/poll/epoll_timerfd.c).

### Test it on Linux

`tests/test_timer.c` checks a new timer's flags and the clocks, flags and
times it refuses; a one-shot timer that must not fire early and fires once; a
periodic one, whose third expiry comes no sooner than three periods after it
was set; expiries that pile up unread and read as 1; disarming and setting
again; and an absolute time:

```bash
gcc -Wall -Wextra -O2 -I platform/poll -o test_timer tests/test_timer.c platform/poll/epoll_timerfd.c
./test_timer
```

```text
test_timer
create
  ok
one_shot_not_early
  ok
periodic
  ok
unread_expiries_read_as_one
  ok
disarm_and_reset
  ok
absolute_time
  ok
51 checks, 0 failed
```

The tests of steps 2 and 3 still pass with the finished file:

```bash
for t in test_ctl test_wait; do gcc -Wall -Wextra -O2 -I platform/poll -o $t tests/$t.c platform/poll/epoll_timerfd.c && ./$t | tail -1; done
```

```text
28 checks, 0 failed
57 checks, 0 failed
```

Now build `beat` itself with the backend, and run it:

```bash
gcc -Wall -Wextra -O2 -I platform/poll -o beat-poll beat.c platform/poll/epoll_timerfd.c
./beat-poll 3
```

```text
received "beat 1"
received "beat 2"
received "beat 3"
3 sent, 3 received
```

The same program, from the same source, prints the same lines on the backend
you wrote.

---

## Run it on QNX 8.0
Duration: 5:00

Create `build.sh` in `~/beat`:

```bash
#!/bin/sh
# SPDX-FileCopyrightText: 2026 Anshul Bajaj
# SPDX-License-Identifier: Apache-2.0
#
# build.sh: builds beat and the three test programs with the poll() backend
# for QNX 8.0 on x86_64, into qnx/, and copies them to root's home on the
# target whose address is in $VM.
set -e
: "${VM:?set VM to the address of your QNX target first}"
mkdir -p qnx
flags="-Vgcc_ntox86_64 -Wall -Wextra -O2 -I platform/poll"
qcc $flags -o qnx/beat beat.c platform/poll/epoll_timerfd.c -l socket
for t in test_ctl test_wait test_timer; do
    qcc $flags -o qnx/$t tests/$t.c platform/poll/epoll_timerfd.c -l socket
done
echo "built: qnx/beat qnx/test_ctl qnx/test_wait qnx/test_timer"
# If the copy fails, try again for a few seconds before giving up.
for try in 1 2 3 4 5; do
    if scp -q qnx/beat qnx/test_ctl qnx/test_wait qnx/test_timer "root@$VM:" 2>/dev/null; then
        echo "copied to $VM"
        exit 0
    fi
    sleep 1
done
scp -q qnx/beat qnx/test_ctl qnx/test_wait qnx/test_timer "root@$VM:"
```

and make it executable:

```bash
chmod +x build.sh
```

`build.sh` compiles `beat` and the three test programs with
[`qcc`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/q/qcc.html)
for QNX 8.0 on x86_64, with the same `-I platform/poll` and the same
`epoll_timerfd.c`, into `qnx/`. It links them with `-l socket`. Then it copies
them to root's home directory on the target, trying again for a few seconds if
the copy fails. In the host terminal:

```bash
./build.sh
```

In the **target terminal**, run the three test programs, and show the last
line of each:

```bash
for t in test_ctl test_wait test_timer; do ./$t | tail -1; done
```

Recorded on QNX 8.0 in a QEMU virtual machine, on a laptop.

```text
28 checks, 0 failed
57 checks, 0 failed
51 checks, 0 failed
```

Run `beat` until three beats have arrived:

```bash
./beat 3
```

Recorded on QNX 8.0 in a QEMU virtual machine, on a laptop.

```text
received "beat 1"
received "beat 2"
received "beat 3"
3 sent, 3 received
```

Now run it with no count, wait until it has printed `received "beat 2"`, and
press **Ctrl-C**:

```bash
./beat
```

Recorded on QNX 8.0 in a QEMU virtual machine, on a laptop.

```text
received "beat 1"
received "beat 2"
stopped by SIGINT
2 sent, 2 received
```

The signal ended the wait in `epoll_wait()`, our backend passed `EINTR` back,
and `beat` found `stop` set: it stopped with every beat it sent received.

For an aarch64 target, put `-Vgcc_ntoaarch64le` in place of `-Vgcc_ntox86_64`
in `build.sh`. The programs build that way too, but we haven't run them on
such a target.

---

## Exercise: find the planted defect
Duration: 6:00

To check that mavlink-router's tests would notice a broken backend, we planted
six defects, one at a time, in its backend and its main loop, and ran the
tests against each. Every one made the tests fail. One of them, rewritten for
this backend, is in `exercise.patch`. Find it with the tests, without reading
the patch.

In the host terminal, make a copy of your folder, and apply the patch to the
copy:

```bash
cp -r ~/beat/. ~/beat-exercise && cd ~/beat-exercise
base=https://raw.githubusercontent.com/Anshul-bajaj17/mavlink-router-qnx/f8f65480a315d3ba313dabbb7b50d6d5f77f2cb8/codelab
curl -fsSL $base/exercise.patch | patch -p1
```

```text
patching file platform/poll/epoll_timerfd.c
```

Build the three test programs from the copy:

```bash
for t in test_ctl test_wait test_timer; do gcc -Wall -Wextra -O2 -I platform/poll -o $t tests/$t.c platform/poll/epoll_timerfd.c; done
```

Run them one by one. One of them stops in the middle: wait until its watchdog
(the `alarm(20)` in `tests/check.h`) ends it. The shell then prints
`Alarm clock`.

```bash
./test_ctl
./test_wait
./test_timer
```

Which test didn't finish, and what was it waiting for? Read that test in
`tests/test_wait.c`, then find the part of `epoll_timerfd.c` that should have
ended the wait.

**Hint:** the last test name that `test_wait` printed, just above
`Alarm clock`, is the test that never finished. Look at what your
`epoll_wait()` does when `poll()` fails.

### The answer

```text
test_wait
nothing_ready
  ok
readable_and_level_triggered
  ok
writable_when_asked
  ok
deleted_is_not_reported
  ok
hang_up_reaches_the_reader
  ok
closed_without_delete_leaves_the_list
  ok
maxevents_takes_turns
  ok
many_descriptors
  ok
a_signal_ends_the_wait
Alarm clock
```

`a_signal_ends_the_wait` waits in `epoll_wait()` with nothing to wait for but
a signal: a child process sends it `SIGUSR1`. The patch makes `epoll_wait()`
go back to `poll()` when `poll()` fails with `EINTR`:

```diff
--- a/platform/poll/epoll_timerfd.c
+++ b/platform/poll/epoll_timerfd.c
@@ -385,8 +385,10 @@
         if (r < 0) {
             int e = errno;
             free(p);
+            if (e == EINTR)
+                continue; /* interrupted: wait again */
             errno = e;
-            return -1; /* EINTR too: what a signal means is the caller's to decide */
+            return -1;
         }
 
         /* At most maxevents, starting where the last call stopped, so that
```

So the signal can no longer end the wait, and the test waits until the
watchdog's `SIGALRM` ends the program. Waiting again after `EINTR` looks
careful, but only the caller knows what a signal means. `beat` with this
backend shows it too. Build it in the copy, run it, and press **Ctrl-C** once
it has printed `received "beat 2"`:

```bash
gcc -Wall -Wextra -O2 -I platform/poll -o beat-poll beat.c platform/poll/epoll_timerfd.c
./beat-poll
```

```text
received "beat 1"
received "beat 2"
^Cstopped by SIGINT
3 sent, 2 received
```

It doesn't stop at **Ctrl-C**. It stops at the next tick of its timer, because
the timer ends the wait and the loop then finds `stop` set; and it has sent
one more beat, which it never receives. Run on its own, `beat` still stops, a
tick late, and the defect is easy to miss. The test fails on it.

To fix the copy, take the patch out again:

```bash
curl -fsSL $base/exercise.patch | patch -p1 -R
```

---

## What's next
Duration: 2:00

### What you learned

* A folder of headers with the system's names, first on the include path, lets
  code written for one set of calls build against another, with no `#ifdef` in
  the code.
* Our backend keeps each epoll interest list in the process, behind an open
  `/dev/null`, and runs `poll()` on the whole list at each call:
  level-triggered, at most `maxevents` at a time, each descriptor in its turn.
* A signal that interrupts `poll()` ends `epoll_wait()` with `EINTR`, and the
  caller decides what to do.
* A timer can be one end of a socket pair: `epoll_wait()` writes into the
  other end when the timer is due, and cuts `poll()`'s wait short at the time
  the next timer is due.
* Small test programs check each step, and a planted defect checks the tests.

### Clean up

* Remove the copy for the exercise: `cd ~ && rm -rf ~/beat-exercise`.
* Stop the virtual machine with **Ctrl-A** then **X** in its console, or with
  `mkqnximage --stop` in `~/qnx-vm`.

### Where the real thing lives

* **Patch 0011** of
  [mavlink-router-qnx](https://github.com/Anshul-bajaj17/mavlink-router-qnx),
  [`0011-platform-epoll-and-timerfd-on-poll.patch`](https://github.com/Anshul-bajaj17/mavlink-router-qnx/blob/main/patches/0011-platform-epoll-and-timerfd-on-poll.patch),
  adds the full backend to mavlink-router, in `src/platform/poll/`. The
  repository builds the patched router for QNX 8.0 with one script, and holds
  the runs we recorded on QNX.
* **[mavlink-router#510](https://github.com/mavlink-router/mavlink-router/pull/510)**
  offers the 13 patches upstream: the platform layer, the full backend, and
  event-loop tests that run against both the system's epoll and the backend on
  Linux.
* **[qnx-ports/build-files#364](https://github.com/qnx-ports/build-files/pull/364)**
  offers a recipe that builds mavlink-router for QNX with the QNX ports' build
  files.

The full backend does more than this one:

* It takes a lock, so that `epoll_ctl()` from another thread during an
  `epoll_wait()` takes effect at the next `epoll_wait()`.
* It recognises each instance and timer by its descriptor's device and inode
  too (from `fstat()`), so that a number closed and used again for another
  file is not mistaken for them.
* It reports due timers first, in the order they were due, and forgets a timer
  whose caller closed its end.
* It also refuses `EPOLLEXCLUSIVE`, and its functions are called
  `mavlink_router_epoll_wait()` and so on.
* Meson chooses it with `-Depoll=poll`, or with the default `-Depoll=auto`
  when it doesn't find `sys/epoll.h` and `sys/timerfd.h`; on Linux,
  `-Depoll=poll` builds and tests it too.

### Licence

The code in this codelab is © 2026 Anshul Bajaj, under the Apache License 2.0:
each source file says so in its first lines.
