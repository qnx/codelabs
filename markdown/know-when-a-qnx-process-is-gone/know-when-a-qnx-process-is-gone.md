id: know-when-a-qnx-process-is-gone
title: Know When a QNX Process Is Really Gone
summary: Build a small watcher for QNX 8.0 that tells you when a process has truly exited, even when it detaches from its parent, using waitpid, kill(pid, 0) and the process manager's death notification.
categories: System Programming
tags: intermediate
platforms: QEMU
published: 2026-12-09
featured: false
status: draft
authors: Kevin Cruz
feedback_link: https://github.com/qnx/codelabs/issues


# Know When a QNX Process Is Really Gone

## Overview
Duration: 3:00

A program that restarts a service, or frees something the service was using, has to act at the right moment: after the service has really exited, and not before. The obvious way to wait is `waitpid()`. It works for an ordinary child. It does not work for a child that calls `procmgr_daemon()`, because that call detaches the process from its parent while it keeps running with the same process ID, and `waitpid()` returns straight away.

In this codelab you build one small watcher and run it against a child process in two modes, ordinary and detaching, with two ways of waiting: the obvious one and a reliable one. You boot a tiny QNX 8.0 image in QEMU and read the difference in the output.

### What you'll learn

- Why `waitpid()` is not enough for a process that detaches.
- How to ask QNX's process manager to tell you about process deaths with `procmgr_event_notify_add()` and a pulse.
- How to turn that notification into a reliable "it is gone" decision, with a bounded wait.

### What you'll need

- A Linux host with the QNX Software Development Platform 8.0 installed. The free non-commercial license is enough: see [Get a non-commercial QNX license](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/#0).
- QEMU for x86-64 (`qemu-system-x86_64`). KVM makes it faster, but it is not required.
- A terminal and about 45 minutes. Basic C is enough.

---

## Set up your terminal
Duration: 3:00

Source the SDP environment in every terminal you use for this codelab, then create a work folder. The path below is where the QNX Software Center installs SDP 8.0 by default. Change it if you installed it elsewhere.

<!-- cmd -->
```bash
source ~/qnx800/qnxsdp-env.sh
mkdir -p ~/codelab-watch/src && cd ~/codelab-watch
```

Check that the tools you need are on your path:

```bash
qcc -V 2>&1 | head -3
which mkifs qemu-system-x86_64
```

You should see the compilers `qcc` lists and a path for each of the other two programs.

---

## Write the child
Duration: 4:00

The child is a program that prints a line, sleeps for a few seconds and exits. Given the argument `daemon`, it first calls `procmgr_daemon()`. That call detaches the process from the one that started it. The process keeps running, with the same process ID, but its parent no longer waits for it in the usual way.

Save this as `src/child.c`:

<!-- file: src/child.c -->
```c
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/procmgr.h>

int main(int argc, char **argv)
{
    const int seconds = argc > 2 ? atoi(argv[2]) : 3;
    if (argc > 1 && strcmp(argv[1], "daemon") == 0 &&
        procmgr_daemon(0, PROCMGR_DAEMON_NOCLOSE | PROCMGR_DAEMON_NODEVNULL) == -1) {
        perror("procmgr_daemon");
        return 1;
    }
    printf("child: running, pid %d\n", (int)getpid());
    fflush(stdout);
    sleep((unsigned)seconds);
    printf("child: exiting\n");
    return 0;
}
```

The two flags keep the process's standard streams open, so its output still reaches the console. According to the [`procmgr_daemon()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/procmgr_daemon.html) page, the function detaches the caller from its controlling terminal so it can run in the background as a system daemon, and the `status` argument is returned to the parent process as if `exit()` had been called. That is what makes a parent's `waitpid()` return while the process keeps running. The page lists the other flags.

---

## Write the watcher
Duration: 8:00

The watcher starts the child with `posix_spawn()`, waits for it using the method you name on the command line, and prints how long the wait took and whether the process ID still exists. Read the file once through before you save it. The next two sections explain the parts.

Save this as `src/watch.c`:

<!-- file: src/watch.c -->
```c
#include <errno.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <sys/siginfo.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define DEATH_PULSE (_PULSE_CODE_MINAVAIL + 1)
#define HEARTBEAT_NS 100000000ULL /* look again at least every 100 ms */

static uint64_t now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
}

/* True while the process ID exists. kill() with signal 0 only checks. */
static int exists(pid_t pid)
{
    return kill(pid, 0) == 0 || errno != ESRCH;
}

/* The obvious way: wait for the child. */
static int wait_naive(pid_t pid)
{
    int status;
    return waitpid(pid, &status, 0) == pid ? 0 : -1;
}

/* The reliable way: collect the child if it ended, and if the ID still exists, wake on any
 * process death and ask whether it is gone yet. */
static int wait_gone(pid_t pid)
{
    int status;
    if (waitpid(pid, &status, 0) == pid && !exists(pid))
        return 0;
    int result = -1;
    const int chid = ChannelCreate(_NTO_CHF_PRIVATE);
    if (chid == -1) {
        perror("ChannelCreate");
        return -1;
    }
    const int coid = ConnectAttach(ND_LOCAL_NODE, 0, chid, _NTO_SIDE_CHANNEL, _NTO_COF_CLOEXEC);
    if (coid == -1) {
        perror("ConnectAttach");
        goto destroy;
    }
    struct sigevent event;
    SIGEV_PULSE_INIT(&event, coid, SIGEV_PULSE_PRIO_INHERIT, DEATH_PULSE, 0);
    SIGEV_MAKE_UPDATEABLE(&event);
    if (MsgRegisterEvent(&event, SYSMGR_COID) == -1) {
        perror("MsgRegisterEvent");
        goto detach;
    }
    const int handle = procmgr_event_notify_add(PROCMGR_EVENT_PROCESS_DEATH, &event);
    if (handle == -1) {
        perror("procmgr_event_notify_add");
        goto detach;
    }
    /* Register first, then look: a death in between cannot be missed. */
    while (exists(pid)) {
        struct _pulse pulse;
        const uint64_t timeout = HEARTBEAT_NS;
        TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &timeout, NULL);
        if (MsgReceivePulse(chid, &pulse, sizeof(pulse), NULL) == -1 &&
            errno != ETIMEDOUT && errno != EINTR) {
            perror("MsgReceivePulse");
            goto remove;
        }
    }
    result = 0;
remove:
    procmgr_event_notify_delete(handle);
detach:
    ConnectDetach(coid);
destroy:
    ChannelDestroy(chid);
    return result;
}

int main(int argc, char **argv)
{
    if (argc != 3 || (strcmp(argv[1], "naive") != 0 && strcmp(argv[1], "gone") != 0) ||
        (strcmp(argv[2], "plain") != 0 && strcmp(argv[2], "daemon") != 0)) {
        fputs("usage: watch naive|gone plain|daemon\n", stderr);
        return 2;
    }
    char *args[] = { "child", argv[2], "3", NULL };
    pid_t pid;
    if (posix_spawn(&pid, "/proc/boot/child", NULL, NULL, args, NULL) != 0) {
        perror("posix_spawn");
        return 1;
    }
    const uint64_t start = now_ms();
    const int failed = strcmp(argv[1], "naive") == 0 ? wait_naive(pid) : wait_gone(pid);
    const uint64_t elapsed = now_ms() - start;
    printf("watch %s %s: returned after %llu ms, process %s\n", argv[1], argv[2],
           (unsigned long long)elapsed, failed ? "unknown" : exists(pid) ? "still exists" : "is gone");
    return failed ? 1 : 0;
}
```

---

## Build and boot an image
Duration: 6:00

Compile both programs for x86-64 with the strict warnings turned on:

<!-- cmd -->
```bash
for f in child watch; do
    qcc -Vgcc_ntox86_64 -std=c11 -D_QNX_SOURCE -Wall -Wextra -Werror -pedantic src/$f.c -o $f
done
```

The programs run inside a minimal QNX image that boots, starts a serial console, runs your checks and shuts down. The image file lists what goes into it. Save this as `image.build`:

<!-- file: image.build -->
```
[search=.:${QNX_TARGET}/x86_64:${QNX_TARGET}/x86_64/boot/sys]
[image=20m]
[virtual=x86_64,multiboot] boot = {
    startup-x86 -D8250..115200
    PATH=/proc/boot
    LD_LIBRARY_PATH=/proc/boot
    procnto-smp-instr
}

[+script] start = {
    devc-ser8250 -b115200 &
    waitfor /dev/ser1 5
    reopen /dev/ser1
    [+session] ksh /proc/boot/checks &
}

checks=checks.sh

/usr/lib/ldqnx-64.so.2=usr/lib/ldqnx-64.so.2
libc.so.6=lib/libc.so.6
libgcc_s.so.1=lib/libgcc_s.so.1
devc-ser8250=sbin/devc-ser8250
ksh=bin/ksh
on=bin/on
pidin=bin/pidin
shutdown=sbin/shutdown
toybox=usr/bin/toybox
child=child
watch=watch
```

The first block starts the kernel (`procnto-smp-instr`) with the x86 startup code on the serial port. The second runs when the system is up: it starts the serial driver and then runs `checks`. The rest lists the files copied into the image. The `[search=.:...]` line makes `mkifs` look in your current folder first, so it finds `child`, `watch` and `checks.sh`.

The checks run the watcher for all four combinations and then shut down. Save this as `checks.sh`:

<!-- file: checks.sh -->
```sh
for method in naive gone; do
    for mode in plain daemon; do
        watch $method $mode
    done
done
shutdown
```

Build the image:

<!-- cmd -->
```bash
mkifs image.build image.ifs
```

Boot it. QEMU exits by itself when the image shuts down. The command keeps the watcher's lines and the child's lines and drops the rest of the boot messages:

<!-- cmd -->
```bash
qemu-system-x86_64 -machine q35 -accel kvm -cpu host -smp 1 -m 512 \
    -nographic -no-reboot -kernel image.ifs | tr -d '\r' | grep -E '^(watch|child)'
```

You should see output like this:

<!-- output -->
```
child: running, pid 8196
child: exiting
watch naive plain: returned after 3004 ms, process is gone
watch naive daemon: returned after 0 ms, process still exists
child: running, pid 20484
child: running, pid 28677
child: exiting
child: exiting
watch gone plain: returned after 3002 ms, process is gone
child: running, pid 45060
child: exiting
watch gone daemon: returned after 3002 ms, process is gone
```

Process IDs and times will differ on your machine by a few milliseconds.

If you have no KVM on your machine, replace `-accel kvm -cpu host` with `-accel tcg -cpu max`. It is slower to boot and the times vary by tens of milliseconds, but the same four `watch` lines appear.

---

## Read the result
Duration: 4:00

The four lines are the whole lesson.

- **`naive plain`** waited 3003 ms and the process is gone. For an ordinary child, `waitpid()` does exactly what you expect.
- **`naive daemon`** returned after 0 ms and the process **still exists**. The child detached, so `waitpid()` came back at once. A supervisor that restarted a service or released a resource at this point would act on a process that is still running.
- **`gone plain`** and **`gone daemon`** both returned after about 3000 ms, when the child really exited, and both report that the process is gone.

The child's own lines show the same thing. In the `naive daemon` case the watcher's line appears before the child has printed anything, because `waitpid()` came back at once. That child then runs on by itself: its "running" and "exiting" lines turn up in the middle of the next test, which is why the `child:` lines after it do not pair up neatly. In the `gone daemon` test the watcher waited for its own child until it really exited.

### One more thing about ordinary children

`kill(pid, 0)` sends no signal. It only reports whether the process ID exists. An ordinary child that has exited but has not been waited for still exists in that sense until `waitpid()` collects it. That is why `wait_gone()` calls `waitpid()` first: for an ordinary child it collects the exit and the check that follows says "gone".

---

## How wait_gone works
Duration: 6:00

`wait_gone()` does three things in order.

### 1. Collect the child, then check

```c
int status;
if (waitpid(pid, &status, 0) == pid && !exists(pid))
    return 0;
```

If the child ended normally, `waitpid()` returns its ID and the ID no longer exists, so you are done. If the child detached, `waitpid()` also returns, but `exists(pid)` is still true, so you carry on.

### 2. Ask the process manager to tell you about deaths

```c
SIGEV_PULSE_INIT(&event, coid, SIGEV_PULSE_PRIO_INHERIT, DEATH_PULSE, 0);
SIGEV_MAKE_UPDATEABLE(&event);
MsgRegisterEvent(&event, SYSMGR_COID);
const int handle = procmgr_event_notify_add(PROCMGR_EVENT_PROCESS_DEATH, &event);
```

You describe the notification as a *pulse* that arrives on a channel you own. `MsgRegisterEvent()` registers that event with the process manager, and `procmgr_event_notify_add()` asks it to send the pulse whenever any process dies. See [`MsgRegisterEvent()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgregisterevent.html) and [`procmgr_event_notify_add()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/procmgr_event_notify_add.html).

The `procmgr_event_notify_add()` page describes `PROCMGR_EVENT_PROCESS_DEATH` as "a process died" for any process, and `PROCMGR_EVENT_DAEMON_DEATH` as the narrower event for processes in session 1, the one `procmgr_daemon()` puts a daemon into. This code uses the general one.

You use the pulse only as a wake-up. This code does not rely on it to say which process died. It asks the question you care about directly, with `exists(pid)`.

### 3. Look, wait, look again

```c
while (exists(pid)) {
    TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &timeout, NULL);
    MsgReceivePulse(chid, &pulse, sizeof(pulse), NULL);
}
```

The registration comes before the first check, so a death between the two cannot be missed. Each pass waits for a pulse, but `TimerTimeout()` limits the wait to 100 ms, so the loop looks again at least ten times a second whatever happens. [`TimerTimeout()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timertimeout.html) applies to the next blocking call, here `MsgReceivePulse()`.

---

## Try it: take the heartbeat away
Duration: 5:00

Is the 100 ms heartbeat doing the work, or the death notification? Find out by making the heartbeat a full minute. Copy the watcher, change one line and rebuild the image using the copy:

<!-- cmd -->
```bash
sed 's/#define HEARTBEAT_NS 100000000ULL/#define HEARTBEAT_NS 60000000000ULL/' src/watch.c > src/watch_slow.c
qcc -Vgcc_ntox86_64 -std=c11 -D_QNX_SOURCE -Wall -Wextra -Werror -pedantic src/watch_slow.c -o watch_slow
sed 's/^watch=watch$/watch=watch_slow/' image.build > image_slow.build
mkifs image_slow.build image_slow.ifs
qemu-system-x86_64 -machine q35 -accel kvm -cpu host -smp 1 -m 512 \
    -nographic -no-reboot -kernel image_slow.ifs | tr -d '\r' | grep '^watch gone daemon'
```

With the one-minute heartbeat the watcher still returns after about 3000 ms, not 60000:

<!-- output -->
```
watch gone daemon: returned after 3003 ms, process is gone
```

So it was the death notification that woke the loop, as the QNX page describes. Keep the heartbeat anyway as a safety bound: it means the loop does not depend on one wake-up arriving exactly when you expect.

---

## Limits and next steps
Duration: 3:00

- **Any death wakes it.** The pulse arrives for every process death on the system. That is cheap on a quiet system, and the loop simply checks `exists(pid)` and goes back to waiting.
- **Process IDs can be reused.** Treat the answer as "this ID has gone now". For anything longer-lived than a short supervisory decision, hold something that identifies the specific process.
- **`kill()` can fail for another reason.** `exists()` treats any error other than `ESRCH` as "still exists", for example `EPERM` if you are not allowed to signal that process. That is the safe side to err on.
- **It watches one machine.** The notification covers processes on the system that registered it.

Where to go from here:

- Act when the process is gone: restart it, or release a resource it was using. Do that only after `wait_gone()` returns 0.
- Add a deadline to `wait_gone()` and decide what your program does if the process never leaves.
- Read about [`posix_spawn()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/posix_spawn.html), [`waitpid()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/w/waitpid.html) and [`kill()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/k/kill.html) for the rest of what they report.
