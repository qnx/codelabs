id: freeze-and-thaw-a-process
title: Freeze a running QNX 8.0 process into a file and continue it three times
summary: Stop a process through /proc, read its threads with a 60-line debugger of your own, then freeze the system's awk into a file, continue it three times with different input, and move a program between two QNX machines.
categories: System Programming
tags: intermediate
platforms: QEMU, Windows, Linux
published: 2026-12-15
status: published
authors: flip18731
feedback_link: https://github.com/qnx/codelabs/issues


# Freeze a running QNX 8.0 process into a file and continue it three times

## Overview
Duration: 3:00

What is a running process made of, and how much of it can you get hold of from outside? In
this codelab you find out by taking one apart. You write a small debugger that stops a
process and shows where its threads are. Then you freeze `awk`, the one that is on the
target, while it waits for its 101st line of input, and continue that one moment three
times with different input. You do the same with a program of your own and change its memory
from outside. At the end you move a running program from one QNX machine to
another without restarting it.

The tool that does the freezing is [Thaw](https://github.com/flip18731/thaw), a
checkpoint/restore program for QNX OS 8.0 in about 2,900 lines of C (MIT licence). It runs
entirely in user space. The programs it freezes are not modified and do not cooperate.

### What you'll learn
* How to stop a process and read its threads, registers and memory through `/proc/<pid>/as`
  and `devctl()`
* What a thread looks like that is blocked in a kernel call, and why it can be continued
* Why a stopped process is not frozen in time
* How to change a variable in a running program, and what an image keeps
* What belongs to a process (threads, memory, channels, timers, file descriptors) and what
  does not
* How a process can be rebuilt although QNX has no call that creates a thread in another
  process
* Why handing a process to another machine has three outcomes, not two

### What you'll need
* QNX Software Development Platform 8.0 with a free non-commercial licence. See
  [https://www.qnx.com/getqnx](https://www.qnx.com/getqnx).
* QEMU with `qemu-system-x86_64`.
* A host with a bash shell: Linux, or Windows with Git Bash.
* An ssh key pair (`ssh-keygen -t ed25519`).
* Some C. You should know what a thread and a file descriptor are.
* About 80 minutes.

### How this codelab was tested

| | |
|---|---|
| QNX | QNX SDP 8.0, target QNX OS 8.0.0 x86_64 (`uname -a`: `QNX qnxdev 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64`) |
| Target | an image made with `mkqnximage`, in QEMU 11.1.0, software emulation (TCG), 2 CPUs |
| Host | Windows 11 with Git Bash and PowerShell |
| Toolchain | `qcc -Vgcc_ntox86_64` and GNU make from the SDP |

I ran the steps from "Get the code and build it" to the end on 15 Dec 2026, on two virtual
machines that were already running. The step "Your turn" was added later that day and run on a
third one, started for it from the same image. The expected output blocks are copied from those runs.
Process ids, addresses and times will differ on your machine. I did not build the image
again for this codelab, and I did not run the Linux commands for starting QEMU; they are
given for completeness.

---

## Start a QNX 8.0 target
Duration: 10:00

If you already have a QNX 8.0 x86_64 target that you can reach with ssh as `root`, use it
and go on to the next step.

### Build an image

`mkqnximage` from the SDP builds an image that QEMU can boot. Load the SDP environment
first (on Linux: `source ~/qnx800/qnxsdp-env.sh`):

```bash
mkdir -p ~/qnx-image && cd ~/qnx-image
mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/.ssh/id_ed25519.pub
```

`--ssh-ident` puts your public key into the image, so that you can log in without a
password. The result is in `~/qnx-image/output` (`ifs.bin` and `disk-qemu.vmdk`).

### Boot it

The target's ssh port becomes port 2231 of your host. `snapshot=on` means that QEMU writes
nothing to the image, so you can always start again from a clean one.

Windows, in PowerShell. The script is in the repository that you clone in the next step; it
waits until QNX has booted:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\vm.ps1 -Image $HOME\qnx-image -Name A -SshPort 2231
```

Linux, in a terminal of its own:

```bash
IMG=~/qnx-image/output
qemu-system-x86_64 -cpu max -smp 2 -m 512M -kernel $IMG/ifs.bin \
  -drive file=$IMG/disk-qemu.vmdk,if=ide,snapshot=on \
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:2231-:22 -device virtio-net-pci,netdev=net0 \
  -object rng-builtin,id=rng0 -device virtio-rng-pci,rng=rng0 \
  -display none -serial stdio
```

> aside negative
>
> Use a test machine, not one that matters. You work as `root` here and stop processes.

---

## Get the code and build it
Duration: 4:00

On the host, in bash:

```bash
git clone https://github.com/flip18731/thaw.git
cd thaw
. scripts/env.sh
make
```

`scripts/env.sh` finds the SDP and defines helpers for the target. These are its settings;
set them before you source the file if yours differ:

| Variable | Default | Meaning |
|---|---|---|
| `QNX_SDP` | `~/qnx800` | where QNX SDP 8.0 is installed |
| `THAW_PORT` | `2231` | the target's ssh port on `127.0.0.1` |
| `THAW_KEY` | `~/.ssh/id_ed25519` | your private key |
| `THAW_DIR` | `/data/thaw` | where the programs go on the target |

The helpers are `tssh` (run a command on the target, or log in) and `tpush` (copy programs
into `/data/thaw` and make them executable). Copy the tool and a demo program:

```bash
tpush build/x86_64/thaw build/x86_64/tripmeter
tssh uname -a
```

Expected output:

```
QNX qnxdev 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
```

`tripmeter` is the patient for the next step, a small instrument-cluster program with three
threads: one draws a dashboard, one is woken 50 times a second by a timer pulse on its own
channel, and one writes a line per second to a log file.

**Checkpoint:** `tssh ls /data/thaw` lists `thaw` and `tripmeter`.

---

## Write a debugger in 60 lines
Duration: 12:00

On QNX every process has a directory in `/proc`. The file `as` in it ("address space") is
the process's memory, and `devctl()` calls on that file are the debugging interface.
Opening the file for writing makes you the process's debugger. Nothing else is needed: no
library and no kernel module.

Save this as `peek.c` in the `thaw` folder on your host:

```c
#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>
#include <sys/states.h>

static const char *state_name(int s) {
    switch (s) {
    case STATE_RUNNING:   return "RUNNING";
    case STATE_READY:     return "READY";
    case STATE_STOPPED:   return "STOPPED";
    case STATE_RECEIVE:   return "RECEIVE";
    case STATE_REPLY:     return "REPLY";
    case STATE_NANOSLEEP: return "NANOSLEEP";
    case STATE_CONDVAR:   return "CONDVAR";
    case STATE_MUTEX:     return "MUTEX";
    default:              return "other";
    }
}

int main(int argc, char **argv) {
    char path[64];
    procfs_status st;              /* what the kernel says about one thread */
    procfs_run run;
    uint32_t flag = _DEBUG_FLAG_RLC;                 /* run on last close */
    int e;

    if (argc < 2) { fprintf(stderr, "usage: peek PID [SECONDS]\n"); return 2; }
    snprintf(path, sizeof path, "/proc/%s/as", argv[1]);

    int fd = open(path, O_RDWR);                     /* opening it for writing makes us the debugger */
    if (fd == -1) { perror(path); return 1; }
    devctl(fd, DCMD_PROC_SET_FLAG, &flag, sizeof flag, 0);
    if ((e = devctl(fd, DCMD_PROC_STOP, &st, sizeof st, 0)) != EOK) {
        fprintf(stderr, "stop: %s\n", strerror(e));
        return 1;
    }

    /* Ask for thread `tid`; the kernel answers with that thread or the next one that exists. */
    for (int tid = 1;; tid = st.tid + 1) {
        memset(&st, 0, sizeof st);
        st.tid = tid;
        if (devctl(fd, DCMD_PROC_TIDSTATUS, &st, sizeof st, 0) != EOK || st.tid < tid) break;
        unsigned char code[2] = { 0, 0 };
        pread64(fd, code, sizeof code, st.ip - 2);   /* the file is the process's memory */
        printf("thread %d  %-9s  priority %d  kernel call %2d  pc %#lx  bytes before pc %02x %02x\n", st.tid,
               state_name(st.state), st.priority, st.syscall, (unsigned long)st.ip, code[0], code[1]);
    }
    fflush(stdout);
    if (argc > 2) sleep(atoi(argv[2]));              /* hold it, to look at it from outside */

    memset(&run, 0, sizeof run);
    if ((e = devctl(fd, DCMD_PROC_RUN, &run, sizeof run, 0)) != EOK) fprintf(stderr, "run: %s\n", strerror(e));
    close(fd);
    return 0;
}
```

The four calls that matter:

* **`DCMD_PROC_SET_FLAG`** with `_DEBUG_FLAG_RLC`, "run on last close". If your debugger
  dies, the kernel lets the process go, so that a bug in your tool does not leave somebody
  else's process standing still.
* **`DCMD_PROC_STOP`** stops every thread of the process.
* **`DCMD_PROC_TIDSTATUS`** describes one thread. You ask for a number and get that thread or
  the next one that exists, because thread ids can have gaps.
* **`DCMD_PROC_RUN`** lets the process go on.

Build it and copy it over:

```bash
qcc -Vgcc_ntox86_64 -O2 -Wall -o peek peek.c
tpush peek
```

Now log in to the target with `tssh`. The rest of this step happens there:

```bash
cd /data/thaw
rm -f /tmp/trip.log
./tripmeter > /dev/null &
./peek $!
```

Expected output:

```
thread 1  NANOSLEEP  priority 10  kernel call 75  pc 0x2bc397598a  bytes before pc 0f 05
thread 2  RECEIVE    priority 10  kernel call 14  pc 0x2bc39746fd  bytes before pc 0f 05
thread 3  NANOSLEEP  priority 10  kernel call 75  pc 0x2bc397598a  bytes before pc 0f 05
```

### Read it

All three threads are blocked in the kernel. Two sleep, and thread 2 waits in `MsgReceive()`
for the next timer pulse. The numbers are kernel calls; `<sys/kercalls.h>` lists 14 as
`__KER_MSG_RECEIVEV`.

The last column is the interesting one. `0f 05` is the machine code of the x86_64
instruction `syscall`. So each program counter points just behind the instruction that
entered the kernel. Remember that, it is the key to continuing such a thread later: move the
program counter back by these two bytes, and the thread makes the same kernel call again.

> aside positive
>
> You may see a thread as `STOPPED` instead, usually thread 2. Then its timer pulse came
> just as you stopped the process: the kernel call was finished, and the thread stopped on
> its way back into the program. A tool that wants to save a process has to deal with
> threads that move while it is looking.

### Stopped is not frozen in time

Run `peek` again, but let it hold the process for five seconds, and ask the system for its
opinion in the meantime. `pidin -p NAME -F %a` prints the process id:

```bash
./peek $(pidin -p tripmeter -F %a | tail -1) 5 > /dev/null &
pidin -p tripmeter
```

Expected output:

```
     pid tid name                         prio STATE          Blocked
121188373   1 ./tripmeter                   10r STOPPED
121188373   2 ./tripmeter                   10r STOPPED
121188373   3 ./tripmeter                   10r STOPPED
```

Wait until the five seconds are over and look at the program's log:

```bash
tail -5 /tmp/trip.log
```

Expected output:

```
seq=6 trip=00:00:05 odo=0.159 km speed=108 km/h host=qnxdev pid=121188373
seq=7 trip=00:00:06 odo=0.189 km speed=106 km/h host=qnxdev pid=121188373
seq=8 trip=00:00:12 odo=0.357 km speed=108 km/h host=qnxdev pid=121188373
seq=9 trip=00:00:13 odo=0.388 km speed=114 km/h host=qnxdev pid=121188373
seq=10 trip=00:00:14 odo=0.420 km speed=120 km/h host=qnxdev pid=121188373
```

No line was written for five seconds, and yet the trip time jumps from 6 to 12 seconds. The
timer belongs to the kernel and kept firing. Its pulses queued up on the channel, and the
program worked through them as soon as it could run again. To really keep a moment, you have
to save the state of the process, the time left on its timers included, and build a new
process from it.

```bash
slay tripmeter
```

**Checkpoint:** you can say why the program counter points behind a `syscall` instruction,
and why the odometer moved on although the process stood still.

---

## Bring awk to an interesting moment
Duration: 5:00

Now a program that nobody wrote for this: the `awk` on the target. Give it a rule with
memory. It reads one sensor value per line, counts how many in a row were over 80, and
reports an alarm at the end if there were three or more. Still on the target:

```bash
rule='{ run = ($1 > 80 ? run + 1 : 0); if (NR == 100) { print "READY", NR, run; fflush() } }
END { print NR, run, (run >= 3 ? "ALARM" : "OK") }'
```

Make 100 values, the last two of them over 80:

```bash
awk 'BEGIN { for (i = 0; i < 98; i++) print 60; print 81; print 81 }' > values
```

Feed them through a pipe that stays open, so that `awk` waits for more:

```bash
(cat values; sleep 1000) | awk "$rule" &
```

Expected output, after a moment:

```
READY 100 2
```

`awk` has read 100 values, and the last two were over 80. That knowledge exists only in its
variables and buffers. The next value decides: 79 ends the series, 81 makes it an alarm.

Where does it stand now? Ask `pidin` and your own tool:

```bash
pidin -p awk
./peek $(pidin -p awk -F %a | tail -1)
```

Expected output:

```
     pid tid name                         prio STATE          Blocked
121262102   1 system/bin/awk                10r REPLY          143370
thread 1  REPLY      priority 10  kernel call 11  pc 0x32eb8ac960  bytes before pc 0f 05
```

On QNX, `read()` is a message. `awk` has sent one to the server that owns the pipe and is
blocked until the reply comes. Kernel call 11 is `__KER_MSG_SENDV`, and 143370 is the
process id of that server: `pidin -p 143370 -F "%a %N"` shows that it is called `pipe`.

**Checkpoint:** `awk` is in state `REPLY`.

---

## Freeze it
Duration: 7:00

### Ask first

`thaw freeze -n` is a dry run. It stops the process for a moment, reports everything it
would save and everything it would lose, writes no image and lets the process run on:

```bash
./thaw freeze -n awk
echo $?
```

Expected output, shortened:

```
process   /system/bin/awk (pid 121262102 on qnxdev)
memory    164 KB saved in 41 pages (744 KB private address space; 1.8 MB mapped from files again)
contents  1 thread(s), 24 region(s), 4 connection(s), 0 channel(s), 0 timer(s)

threads
  tid  name             prio  state       continues by
    1  -                 10r  REPLY       entering MsgSendv again; was blocked on fd 0 (pipe)

connections
  fd 0   inherit     (pipe) -> the stream "thaw restore" has
  fd 1   inherit     /dev/ttyp0 -> the stream "thaw restore" has
  fd 2   inherit     /dev/ttyp0 -> the stream "thaw restore" has
  0s     system      process manager

not carried over
  the process has installed signal handlers; they are not carried over (README: limits)
3
```

Read the thread line: "entering MsgSendv again". That is the trick from the first step. The
thread is put back in front of its `syscall` instruction. The read that was interrupted
starts over, with the same arguments, in the new process.

The list at the end is just as important. Thaw has found no public way to read another
process's table of signal handlers, so it says so, and the exit status 3 lets a script
notice. Nothing in this `awk` run depends on its handlers.

Why are only 164 KB saved when the process uses far more? The program and its libraries are
mapped from files. Pages that still equal their file are stored as path, offset and
checksum, and pages that contain only zeros are skipped.

### Do it

`-k` ends the original once the image is written:

```bash
./thaw freeze -k -o moment.thaw awk
pidin -p awk
```

Expected output:

```
thaw: warning: the process has installed signal handlers; they are not carried over (README: limits)
thaw: froze awk (pid 121262102): 1 thread(s), 164 KB of memory in 41 pages, held for 46.0 ms; image moment.thaw (178 KB); original ended
     pid tid name                         prio STATE          Blocked
```

There is no `awk` process any more. `./thaw info moment.thaw` describes the file; its report
ends with this line:

```
checksum  88cb2e1cb90b4cc0, and it matches: the image is whole
```

> aside negative
>
> An image is a copy of a process's memory, passwords and keys included. Treat it like a
> core dump: do not publish it, and restore only images that you trust.

**Checkpoint:** `pidin -p awk` lists nothing, and `moment.thaw` exists.

---

## Continue one moment three times
Duration: 6:00

Give the frozen `awk` its 101st value, three times over:

```bash
echo 79 | ./thaw restore moment.thaw
echo 81 | ./thaw restore moment.thaw
echo 79 | ./thaw restore moment.thaw
```

Expected output:

```
thaw: awk continues as pid 121348118 (was pid 121262102 on qnxdev, frozen 3.8 s ago)
101 0 OK
thaw: awk continues as pid 121364502 (was pid 121262102 on qnxdev, frozen 5.6 s ago)
101 3 ALARM
thaw: awk continues as pid 121380886 (was pid 121262102 on qnxdev, frozen 7.4 s ago)
101 0 OK
```

Each `awk` read a single line and answers as one that has read 101. The third run shows that
continuing leaves the image as it was.

Now the control, an `awk` that starts fresh with the same input:

```bash
echo 81 | awk "$rule"
```

Expected output:

```
1 1 OK
```

The same program and the same input give another answer, because the history is missing. And
a complete run from the first value gives the answer of the thawed one:

```bash
(cat values; echo 81) | awk "$rule"
```

Expected output:

```
READY 100 2
101 3 ALARM
```

### Damage it

A process made from half an image would be worse than none. Cut the file short and try:

```bash
head -c 100000 moment.thaw > cut.thaw
echo 81 | ./thaw restore cut.thaw
echo $?
```

Expected output:

```
thaw: cut.thaw: image is cut short
1
```

Thaw reads the whole image and compares its checksum before it starts anything.

Clean up, and leave the target:

```bash
slay sleep
rm -f *.thaw values
exit
```

**Checkpoint:** you have seen `101 3 ALARM` from a process that read one line.

---

## Your turn: change a program's memory, then bring the old moment back
Duration: 10:00

`awk` was somebody else's program. Now freeze one of your own, and change it from outside
with a tool of your own. The question behind it: what exactly does the image keep?

### Write the patient

On the host, save this as `fuse.c` in the `thaw` folder. It counts down one per second from
1000 and prints `BOOM` at zero, so it would take almost 17 minutes:

```c
#include <stdio.h>
#include <unistd.h>

static volatile int left = 1000;                     /* seconds to go */

int main(void) {
    printf("fuse: pid %d, left is at %#lx\n", getpid(), (unsigned long)&left);
    fflush(stdout);
    for (; left > 0; left--) sleep(1);
    printf("fuse: BOOM (pid %d)\n", getpid());
    return 0;
}
```

### Write the tool

`peek` only read. The same file can also be written: `pwrite64()` on `/proc/<pid>/as` changes
the memory of the process. Save this as `poke.c`. It shows the integer at an address and, if
you give it a new value, replaces it:

```c
#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>

int main(int argc, char **argv) {
    char path[64];
    procfs_status st;
    procfs_run run;
    uint32_t flag = _DEBUG_FLAG_RLC;                 /* run on last close, as in peek */
    int e, value;

    if (argc < 3) { fprintf(stderr, "usage: poke PID ADDRESS [NEW VALUE]\n"); return 2; }
    snprintf(path, sizeof path, "/proc/%s/as", argv[1]);
    off64_t addr = strtoull(argv[2], NULL, 0);

    int fd = open(path, O_RDWR);
    if (fd == -1) { perror(path); return 1; }
    devctl(fd, DCMD_PROC_SET_FLAG, &flag, sizeof flag, 0);
    if ((e = devctl(fd, DCMD_PROC_STOP, &st, sizeof st, 0)) != EOK) {
        fprintf(stderr, "stop: %s\n", strerror(e));
        return 1;
    }

    if (pread64(fd, &value, sizeof value, addr) != sizeof value) { perror("read"); return 1; }
    printf("poke: %d", value);
    if (argc > 3) {
        value = atoi(argv[3]);
        if (pwrite64(fd, &value, sizeof value, addr) != sizeof value) { perror("write"); return 1; }
        printf(" -> %d", value);
    }
    printf("\n");

    memset(&run, 0, sizeof run);
    devctl(fd, DCMD_PROC_RUN, &run, sizeof run, 0);
    close(fd);
    return 0;
}
```

The stop around the access keeps the program from counting down between the read and the write.

Build both, copy them over and log in again:

```bash
qcc -Vgcc_ntox86_64 -O2 -Wall -o fuse fuse.c
qcc -Vgcc_ntox86_64 -O2 -Wall -o poke poke.c
tpush fuse poke
tssh
```

### Look into it, and keep the moment

On the target:

```bash
cd /data/thaw
./fuse &
```

Expected output:

```
fuse: pid 978968, left is at 0x1706156008
```

Put the address that *your* run prints into a variable, look at the counter, and freeze the
program. Without `-k` it runs on:

```bash
at=0x1706156008
./poke $(pidin -p fuse -F %a | tail -1) $at
./thaw freeze -o fuse.thaw fuse
```

Expected output:

```
poke: 995
thaw: froze fuse (pid 978968): 1 thread(s), 88 KB of memory in 22 pages, held for 212.9 ms; image fuse.thaw (99 KB); it runs on
```

### Shorten the fuse

```bash
./poke $(pidin -p fuse -F %a | tail -1) $at 3
```

Expected output, the second line a few seconds later:

```
poke: 992 -> 3
fuse: BOOM (pid 978968)
```

The program never noticed. It found a 3 in its own variable and went on from there. Wait for
the `BOOM` before you go on.

### Bring the old moment back

Before you type the next command: the process has ended, and the last value in its memory was
zero. What will the counter of the restored one be?

```bash
./thaw restore fuse.thaw &
```

Wait until it reports the new process, then look at the same address as before:

```bash
./poke $(pidin -p fuse -F %a | tail -1) $at
```

Expected output:

```
thaw: fuse continues as pid 1056793 (was pid 978968 on qnxdev, frozen 8.5 s ago)
poke: 991
```

It goes on from the moment of the freeze. Your 3 is not in it, because the image is a copy and
you changed the original afterwards. And the address still fits, although this is a new process
with a new id: Thaw puts the memory back where it was. It has to, because the program's own
pointers hold these addresses.

Shorten this one too, wait for its `BOOM`, clean up and leave the target:

```bash
./poke $(pidin -p fuse -F %a | tail -1) $at 3
sleep 5
rm -f fuse.thaw
exit
```

Expected output:

```
poke: 988 -> 3
fuse: BOOM (pid 1056793)
```

**Checkpoint:** you have seen two `BOOM` lines with two process ids, from a program that you
started once.

> aside positive
>
> Want to go further? Freeze `fuse` *after* you have shortened it to 60, and predict what the
> restored process shows.

---

## How a process is rebuilt
Duration: 8:00

Freezing is mostly reading. The other direction is harder, because QNX has no call that
creates a thread or maps memory in *another* process. A process has to rebuild itself, but a
process that is busy rebuilding itself is not yet the program it wants to become. Thaw solves
this with two parts. Both are in `src/restore.c`, and it is worth having it open now.

**The restorer works from the inside.** It is a second copy of `thaw`, started under the name
and with the arguments of the frozen program. It

1. maps the saved memory at the original addresses,
2. creates channels, timers, threads and descriptors until each has its old number; gaps are
   filled with placeholders that are removed again,
3. points every thread at the thread-local data of the thread it stands in for,
4. parks all threads in a loop that makes no kernel calls.

**The controller works from the outside.** It is the `thaw restore` that you started, and it
now does what your `peek` did, and a little more:

1. `DCMD_PROC_STOP`, and wait until every thread shows as stopped,
2. `DCMD_PROC_CURTHREAD` and `DCMD_PROC_SETGREG` for each thread: load the saved registers,
   the program counter among them,
3. remove the restorer's own code, heap and stacks with `munmap_peer()`,
4. `DCMD_PROC_RUN`.

From that instruction on, the process is the frozen program.

### Threads that were inside the kernel

You saw that the program counter of a blocked thread points behind `syscall`. `src/arch.h`
turns that into three ways to go on:

| The thread was | It continues by |
|---|---|
| in a sleep, `MsgReceive()`, a read, a mutex or semaphore wait | entering the same kernel call again: program counter minus two |
| waiting on a condition variable | getting the mutex and returning, a spurious wake-up, which every correct wait loop handles |
| in a wait with a timeout | returning `ETIMEDOUT` once, because the deadline cannot be carried over |

This is the whole first case:

```c
static inline void arch_reenter(void *greg, int kercall) {
    arch_regs *r = greg;
    r->rip -= ARCH_SYSCALL_LEN;
    r->rax = (uint64_t)kercall;
}
```

### Details that are easy to miss

* A locked mutex stores its owner, and that number contains part of the process id. The new
  process has a new id, so these words must be rewritten.
* The C library computes time from the CPU's cycle counter and remembers its rate. Another
  machine has another rate, and there this copy has to be corrected.
* While you read the memory, a thread may finish its kernel call, and the kernel writes a
  result into memory you have already saved. Thaw looks at every thread again afterwards and
  starts over if one has moved.

[How Thaw works](https://github.com/flip18731/thaw/blob/main/docs/how-it-works.md) covers all
of this in depth.

**Checkpoint:** you can explain why restoring needs one part inside the new process and one
outside.

---

## Move a program to another machine
Duration: 12:00

This step needs a second target. On Windows start it like the first one, with
`-Name B -SshPort 2233`; on Linux use the same QEMU command with port 2233.

Everything in this step runs on the host, in the `thaw` folder. Give the machines names and
copy the programs to the second one:

```bash
tssh 2231 hostname alpha
tssh 2233 hostname bravo
tpush 2233 build/x86_64/thaw build/x86_64/tripmeter
T=/data/thaw/thaw
```

Start `tripmeter` on alpha:

```bash
tssh 2231 'rm -f /tmp/trip.log'
tssh 2231 '/data/thaw/tripmeter < /dev/null > /dev/null 2>&1 &'
```

### Would it run there?

`restore -n` builds the process completely on bravo and removes it before it executes a
single instruction of the program. The original runs on:

```bash
tssh 2231 $T freeze -o - tripmeter | tssh 2233 $T restore -n -
```

Expected output:

```
thaw: froze tripmeter (pid 121569301): 3 thread(s), 112 KB of memory in 28 pages, held for 71.5 ms; image on standard output (135 KB); it runs on
thaw: warning: /data/var/tmp/trip.log does not exist here; a restore would start a new file for fd 3
thaw: check: tripmeter can be restored here (3 thread(s), 28 pages, every mapped file found and unchanged); the trial process 81371158 was removed before its first instruction
```

### Three answers, not two

When may you end the original? Not when the image is written: it could get lost on the way.
So `freeze -s` leaves the original suspended, and the answer of the other machine decides:

* **0**: the copy runs. End the original.
* **1**: no process was made. The original carries on.
* **anything else is not an answer.** `ssh` exits with 255 when the connection fails, and it
  can fail after the copy has started. Waking the original now could leave you with two
  running copies. Leave it suspended until someone has looked.

Put that into a shell function:

```bash
decide() {
    case $1 in
    0) tssh 2231 $T resume -k tripmeter ;;
    1) tssh 2231 $T resume tripmeter ;;
    *) echo "no answer from bravo: look there before tripmeter is resumed or ended" ;;
    esac
}
```

### A transfer that breaks

Let only the first 48 KB of the image through:

```bash
tssh 2231 $T freeze -s -o - tripmeter | { head -c 49152; cat > /dev/null; } | tssh 2233 $T restore -d -
decide $?
```

Expected output, without the report of the freeze:

```
thaw: the image on standard input: image is cut short
thaw: pid 121569301 continues (3 thread(s))
```

bravo refused it, and alpha's process carries on: the same process, with the same id.

### A transfer that works

```bash
tssh 2231 $T freeze -s -o - tripmeter | tssh 2233 $T restore -d -
decide $?
```

Expected output, without the report of the freeze:

```
thaw: warning: /data/var/tmp/trip.log does not exist here; fd 3 starts a new file
thaw: tripmeter continues as pid 81448982 (was pid 121569301 on alpha; that machine's clock is ahead of this one)
thaw: pid 121569301 ended
```

Wait a few seconds, then compare the program's own log on both machines:

```bash
tssh 2231 cat /tmp/trip.log
tssh 2233 cat /tmp/trip.log
```

Expected output, shortened to the last lines on alpha and the first ones on bravo:

```
seq=10 trip=00:00:10 odo=0.298 km speed=101 km/h host=alpha pid=121569301
seq=11 trip=00:00:11 odo=0.326 km speed=104 km/h host=alpha pid=121569301
seq=12 trip=00:00:12 odo=0.355 km speed=108 km/h host=alpha pid=121569301
```

```
seq=13 trip=00:00:14 odo=0.406 km speed=118 km/h host=bravo pid=81448982
seq=14 trip=00:00:15 odo=0.438 km speed=123 km/h host=bravo pid=81448982
seq=15 trip=00:00:16 odo=0.473 km speed=127 km/h host=bravo pid=81448982
```

The sequence numbers go on from one machine to the other, with none missing and none twice,
and so do the trip time and the odometer. The program was never restarted.

### An answer that gets lost

Start again on alpha, and this time replace bravo's answer with the 255 of a broken
connection:

```bash
tssh 2233 slay tripmeter
tssh 2231 '/data/thaw/tripmeter < /dev/null > /dev/null 2>&1 &'
tssh 2231 $T freeze -s -o - tripmeter | { tssh 2233 $T restore -d -; (exit 255); }
decide $?
```

Expected output, without the report of the freeze:

```
thaw: tripmeter continues as pid 81563670 (was pid 121827349 on alpha; that machine's clock is ahead of this one)
no answer from bravo: look there before tripmeter is resumed or ended
```

Do what the message says, and look at both:

```bash
tssh 2231 pidin -p tripmeter
tssh 2233 pidin -p tripmeter
```

Expected output:

```
     pid tid name                         prio STATE          Blocked
121827349   1 data/thaw/tripmeter           10r STOPPED
121827349   2 data/thaw/tripmeter           10r STOPPED
121827349   3 data/thaw/tripmeter           10r STOPPED
```

```
     pid tid name                         prio STATE          Blocked
81563670   1 tmp/.thaw-81559573/tripmeter  10r NANOSLEEP
81563670   2 tmp/.thaw-81559573/tripmeter  10r RECEIVE        1
81563670   3 tmp/.thaw-81559573/tripmeter  10r NANOSLEEP
```

The copy runs, and the original stands still: nothing happened twice. Now that you know, you
can decide:

```bash
tssh 2231 $T resume -k tripmeter
tssh 2233 slay tripmeter
```

**Checkpoint:** you have seen all three answers, and the original was never awake next to a
running copy.

---

## What does not come along, and what to try next
Duration: 3:00

A process is more than its memory, but not everything it uses belongs to it. Thaw does not
carry over

* installed signal handlers, and signals or pulses that are still queued,
* sockets, pipes and connections to other processes' channels,
* shared memory with other processes, names in the path space and interrupt handlers.

Files are opened again by path, and their contents are not rewound. The process id changes.
Both machines need the same architecture and identical library files. The
[list of limits](https://github.com/flip18731/thaw/blob/main/docs/limits.md) is complete and
worth reading before you use this on a program of your own.

### Try this

* Let `peek` print thread names. `DCMD_PROC_THREADCTL` is the call to look up, and
  `src/freeze.c` uses it.
* Freeze `awk` in the middle of a different rule. Which of its answers depend on its history?
* Run `thaw freeze -n` on a program of your own. What is on the list of things that would not
  come through?
* Run `scripts/demo.sh` in the repository. It shows the move from the last step with a live
  dashboard in two terminals.

### Clean up

On Windows, stop the machines with `scripts\vm.ps1 -Name A -Stop` and `-Name B -Stop`. On
Linux, press Ctrl-C in their terminals. Because of `snapshot=on`, the image is as it was
before.

### Learn more

* [Thaw on GitHub](https://github.com/flip18731/thaw): source, tests and test results
* `<sys/procfs.h>` and `<sys/debug.h>` in the SDP: all `DCMD_PROC_*` calls and their
  structures
* [QNX OS 8.0 documentation](https://www.qnx.com/developers/docs/8.0/)
