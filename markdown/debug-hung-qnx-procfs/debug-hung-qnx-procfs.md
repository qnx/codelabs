id: debug-hung-qnx-procfs
title: Find Deadlocks on QNX 8.0 with pidin and procfs
summary: Reproduce a message-passing deadlock and a mutex deadlock in QEMU, read them with pidin, write a small procfs scanner that finds who blocks whom and the owner of a mutex, name the mutex from the ELF symbols, and verify the fix.
categories: Getting Started, Debugging
tags: intermediate
platforms: QEMU
published: 2026-12-15
featured: false
status: published
authors: Akhil Chr
feedback_link: https://github.com/qnx/codelabs/issues

# Find Deadlocks on QNX 8.0 with pidin and procfs

## Overview
Duration: 2:00

A hung real-time system rarely crashes. Threads wait on each other forever and the system still answers `ping`. In this codelab you will:

- build two classic hangs with `qcc` and run them on a QNX 8.0 QEMU target: a **message-passing deadlock** (`MsgSend` cycle) and a **mutex deadlock** (two locks taken in opposite order)
- read them with `pidin`: thread states `SEND`, `REPLY`, `MUTEX` and the *Blocked* column
- write a ~80-line C tool that walks `/proc` with `devctl(DCMD_PROC_TIDSTATUS)`, prints who each thread is blocked on, and reads the **owner of a contended mutex** from the stuck process
- turn the mutex address into its **variable name** with `/proc/<pid>/pmap` and `nm`, fix both hangs and check the fix on the target

### What you'll build

![Wait-for graph of IPC deadlock, mutex deadlock, and CPU starvation](img/report-graph.png)

### What you'll need

- A QNX Everywhere licence and QNX SDP 8.0 installed on a Linux host or WSL2 (see *Get a Free Non-Commercial QNX 8.0 License* and *Running the QSTI on QEMU using WSL*)
- A QEMU target made with `mkqnximage` that you can reach over SSH, for example `mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/.ssh/id_ed25519.pub`
- Basic C

### What you'll learn

- How QNX message passing maps to thread states: `MsgSend()` blocks in **SEND** until the server calls `MsgReceive()`, then in **REPLY** until `MsgReply()`
- How to read thread status of any process through procfs
- Why a cycle in the "blocked on" graph is a hang that never resolves

## Build a message-passing deadlock
Duration: 8:00

Each instance creates a channel, publishes `pid chid` in a file, connects to its peer, and calls `MsgSend()` **before** it ever calls `MsgReceive()`. Two instances wait for each other forever.

![Message-passing deadlock cycle between ipc_cycle a and ipc_cycle b](img/ipc-cycle.png)

Create `ipc_cycle.c`:

```c
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/neutrino.h>

int main(int argc, char **argv)
{
    const char *me = argc > 1 ? argv[1] : "a";
    const char *peer = strcmp(me, "a") == 0 ? "b" : "a";
    char path[64];
    int chid = ChannelCreate(0);

    snprintf(path, sizeof path, "/tmp/cycle_%s", me);
    FILE *f = fopen(path, "w");
    fprintf(f, "%d %d\n", getpid(), chid);
    fclose(f);

    int pid = 0, peer_chid = 0, coid = -1;
    snprintf(path, sizeof path, "/tmp/cycle_%s", peer);
    while (coid == -1) {
        f = fopen(path, "r");
        if (f && fscanf(f, "%d %d", &pid, &peer_chid) == 2) {
            coid = ConnectAttach(0, pid, peer_chid, _NTO_SIDE_CHANNEL, 0);
        }
        if (f) fclose(f);
        sleep(1);
    }
    sleep(1);
    char msg[] = "ping", reply[8];
    MsgSend(coid, msg, sizeof msg, reply, sizeof reply);   /* BUG: nobody is receiving */
    for (;;) {
        rcvid_t rcvid = MsgReceive(chid, msg, sizeof msg, NULL);
        MsgReply(rcvid, 0, "ok", 3);
    }
}
```

Build and copy it to the target (replace the IP with yours):

```bash
source ~/qnx800/qnxsdp-env.sh
qcc -Vgcc_ntox86_64 -Wall -o ipc_cycle ipc_cycle.c
scp ipc_cycle root@192.168.122.50:/tmp/
ssh root@192.168.122.50 'cd /tmp && rm -f cycle_* && ./ipc_cycle a & ./ipc_cycle b &'
```

**You should see:** both `ipc_cycle` processes stay running in the background and never exit.

## Build a mutex deadlock
Duration: 5:00

Two threads take two mutexes in opposite order (the "ABBA" pattern):

![ABBA mutex deadlock with takes_A_then_B and takes_B_then_A](img/abba-mutex.png)

```c
#include <pthread.h>
#include <unistd.h>

static pthread_mutex_t A = PTHREAD_MUTEX_INITIALIZER, B = PTHREAD_MUTEX_INITIALIZER;

static void *t1(void *x) { (void)x; pthread_mutex_lock(&A); usleep(200000); pthread_mutex_lock(&B); return NULL; }
static void *t2(void *x) { (void)x; pthread_mutex_lock(&B); usleep(200000); pthread_mutex_lock(&A); return NULL; }

int main(void)
{
    pthread_t a, b;
    pthread_create(&a, NULL, t1, NULL);
    pthread_setname_np(a, "takes_A_then_B");
    pthread_create(&b, NULL, t2, NULL);
    pthread_setname_np(b, "takes_B_then_A");
    pthread_join(a, NULL);
    return 0;
}
```

```bash
qcc -Vgcc_ntox86_64 -Wall -o abba abba.c
scp abba root@192.168.122.50:/tmp/ && ssh root@192.168.122.50 '/tmp/abba &'
```

**You should see:** `/tmp/abba` launches in the background and stays alive without exiting.

## Read the hang with pidin
Duration: 5:00

```bash
ssh root@192.168.122.50 'pidin -F "%a %b %28n %h %p %J %B" | grep -E "ipc_cycle|abba"'
```

You will see something like:

```
 1888277   1 ./ipc_cycle      1                10r SEND     1888278
 1888278   1 ./ipc_cycle      1                10r SEND     1888277
 1888279   1 ./abba           1                10r JOIN     2
 1888279   2 ./abba           takes_A_then_B   10r MUTEX    (0x4507044010) 1888279-03 #0
 1888279   3 ./abba           takes_B_then_A   10r MUTEX    (0x4507044008) 1888279-02 #0
```

- `SEND` + a pid: the thread called `MsgSend()` and that process has not received it. Each `ipc_cycle` is blocked on the other: a **cycle**.
- `MUTEX` + `(address) pid-tid`: the thread waits for the mutex at that address, owned by that thread. Thread 2 waits for thread 3 and thread 3 for thread 2: another cycle.

A thread in `REPLY` on a driver or `RECEIVE` on its own channel is normal. Only a **cycle** never resolves.

Positive
: This is the whole idea: build a graph "thread -> what it is blocked on" and look for cycles.

**You should see:** two `ipc_cycle` rows in `SEND` pointing at each other's PID, and two `abba` threads in `MUTEX` pointing at each other's tid.

## Read thread status yourself through procfs
Duration: 15:00

Every process has `/proc/<pid>/ctl`. `devctl(fd, DCMD_PROC_TIDSTATUS, ...)` returns a `procfs_status` (`debug_thread_t`) for the thread whose `tid` you set, or the next one after it. It contains the state, priority, and a `blocked` union. For `SEND`/`REPLY`, `blocked.connect.pid` is the process you are waiting on. For `MUTEX`, `blocked.sync.sync` is the address of the mutex in that process.

A mutex's `sync_t` holds its owner. Read it from the process's address space at `/proc/<pid>/as`. On QNX 8.0 the low 16 bits of `__owner` are the owner's thread id; the top bit means "someone is waiting".

Create `whoblocks.c`:

```c
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <devctl.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>
#include <sys/states.h>

static int mutex_owner(int pid, uint64_t addr)
{
    char path[64];
    sync_t s;
    snprintf(path, sizeof path, "/proc/%d/as", pid);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = pread(fd, &s, sizeof s, (off_t)addr);
    close(fd);
    return n == (ssize_t)sizeof s ? (int)(s.__owner & 0xffff) : -1;
}

static void scan(int pid)
{
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/ctl", pid);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return;
    procfs_status st;
    memset(&st, 0, sizeof st);
    st.tid = 1;
    while (devctl(fd, DCMD_PROC_TIDSTATUS, &st, sizeof st, NULL) == EOK) {
        if (st.state == STATE_SEND || st.state == STATE_REPLY) {
            printf("%d/%d %s -> pid %d (blocked %llu ms)\n", pid, (int)st.tid,
                   st.state == STATE_SEND ? "SEND" : "REPLY", st.blocked.connect.pid,
                   (unsigned long long)(st.nsec_since_block / 1000000));
        } else if (st.state == STATE_MUTEX) {
            uint64_t addr = (uint64_t)st.blocked.sync.sync;
            printf("%d/%d MUTEX %#llx owned by tid %d\n", pid, (int)st.tid,
                   (unsigned long long)addr, mutex_owner(pid, addr));
        }
        st.tid++;
    }
    close(fd);
}

int main(void)
{
    DIR *d = opendir("/proc");
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        int pid = atoi(e->d_name);
        if (pid > 0) scan(pid);
    }
    closedir(d);
    return 0;
}
```

Build and run it as root on the target:

```bash
qcc -Vgcc_ntox86_64 -Wall -o whoblocks whoblocks.c
scp whoblocks root@192.168.122.50:/tmp/ && ssh root@192.168.122.50 /tmp/whoblocks
```

```
57351/1 REPLY -> pid 49157 (blocked 1247069 ms)
1888277/1 SEND -> pid 1888278 (blocked 3013 ms)
1888278/1 SEND -> pid 1888277 (blocked 4013 ms)
1888279/2 MUTEX 0x4507044010 owned by tid 3
1888279/3 MUTEX 0x4507044008 owned by tid 2
```

Follow the arrows: 1888277 -> 1888278 -> 1888277, and tid 2 -> tid 3 -> tid 2. Both are cycles. The first line (the console shell `REPLY`-blocked on the serial driver for 20 minutes) is normal: it waits for keyboard input and is not part of a cycle.

Negative
: Reading another process's memory needs root (or the matching `secpol` abilities). Read only the mutex word, never write.

**You should see:** two `SEND` lines forming a PID cycle and two `MUTEX` lines whose `owned by tid` values point at each other.

## Name the mutex
Duration: 5:00

An address like `0x5397c9d008` says nothing in a bug report. The process map in `/proc/<pid>/pmap` says which file each address belongs to; subtract that file's load base and you get an address you can look up in the program's symbol table.

```bash
ssh root@192.168.122.50 'P=$(pidin -p abba -f a | tail -1 | tr -d " "); grep abba /proc/$P/pmap | cut -d, -f1,8,13'
```

The fields are the mapping's start address, its offset in the file, and the file:

```
0x0000005397c9b000,0x0000000000000000,/data/var/tmp/abba
0x0000005397c9c000,0x0000000000000000,/data/var/tmp/abba
0x0000005397c9d000,0x0000000000001000,/data/var/tmp/abba
```

The first mapping (offset 0) is the load base, `0x5397c9b000`. On the host, list the data symbols of the same binary:

```bash
ntox86_64-nm abba | grep -E " [dDbB] [AB]$"
```

```
0000000000002008 d A
0000000000002010 d B
```

`0x5397c9d008 - 0x5397c9b000 = 0x2008`: thread 3 waits for **`A`**, and thread 2 (waiting at `...010`) for **`B`**. Now the report can say "takes_B_then_A waits for A, held by takes_A_then_B".

**You should see:** the subtracted hex offset matches the symbol address printed by `ntox86_64-nm` for `A` and `B`.

## Fix the hangs
Duration: 8:00

**IPC cycle: receive before you send.** Serve the channel from its own thread, created before the first `MsgSend()`:

```c
static int chid;

static void *serve(void *x)
{
    (void)x;
    char msg[8];
    for (;;) {
        rcvid_t rcvid = MsgReceive(chid, msg, sizeof msg, NULL);
        MsgReply(rcvid, 0, "ok", 3);
    }
    return NULL;
}

/* in main(): */
    chid = ChannelCreate(0);
    pthread_t server;
    pthread_create(&server, NULL, serve, NULL);
```

Then `main()` can `MsgSend()` to its peer in a loop. For a bounded wait instead, call `TimerTimeout()` with `_NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY` before `MsgSend()`.

**ABBA: one lock order, and release both.** Both threads run the same order:

```c
pthread_mutex_lock(&A);
usleep(200000);
pthread_mutex_lock(&B);
pthread_mutex_unlock(&B);
pthread_mutex_unlock(&A);
```

Rebuild, rerun, and check again (real output, the same in three runs 1 s apart; the `REPLY -> pid 1` line of the SSH session itself is left out):

```
57351/1 REPLY -> pid 49157 (blocked 2236514 ms)
9220121/2 MUTEX 0x31fd2c5008 owned by tid 3
```

and `pidin` shows each `ipc_fixed` with a thread in `RECEIVE` and the other in `NANOSLEEP` between messages. One thread waiting for a mutex its neighbour holds is ordinary contention: the owner (tid 3) is in `NANOSLEEP` inside its critical section, not blocked, so there is no cycle and it will unlock.

Negative
: Our first "fixed" version forgot the two `pthread_mutex_unlock()` calls. Thread 2 returned holding `A` and `B`, and thread 3 stayed `MUTEX`-blocked on a mutex owned by **a thread that no longer exists**. That is a hang with no cycle at all: check that the owner tid printed by `whoblocks` is still alive (`pidin -p <pid>`). On QNX 8.0 a normal mutex is not released when its owner exits; use `pthread_mutexattr_setrobust()` if a thread may die holding a lock.

![Orphaned mutex diagram showing control_loop waiting on exited tid 3](img/orphan-mutex.png)

Positive
: `whoblocks` is a snapshot. A thread can be `SEND`-blocked for a moment on a server that is about to call `MsgReceive()`; only an edge that is still there one or two seconds later, and forms a cycle, is a hang. Also skip `SEND` edges to a process that has a thread in `RECEIVE`: it will take the message at once.

**You should see:** no `SEND` cycle in `whoblocks`, and each `ipc_fixed` instance shows one thread in `RECEIVE` and one in `NANOSLEEP`.

## Catch it before it runs
Duration: 5:00

You do not have to wait for a target to hang before finding lock-order bugs. Every time a function calls `pthread_mutex_lock(&Y)` while already holding mutex `X`, it adds a directed edge `X -> Y` to the program's lock-order graph. If another function acquires the same locks in reverse order (`Y -> X`), the graph contains a cycle, which means two threads can deadlock whenever their timings overlap. The same static pass can also flag any `return` statement reached while a mutex is still held, catching orphaned mutexes before the binary is ever flashed. Running a static check in CI turns a runtime deadlock into an immediate build failure.

Run `hangwatch lint` on the buggy `abba.c` from earlier:

```bash
hangwatch lint abba.c
```

```
                                   Hangwatch Lint (3 finding(s))                                   
+-------------------------------------------------------------------------------------------------+
| Rule     | Level    | Location                   | Message                                      |
|----------+----------+----------------------------+----------------------------------------------|
| HW-L002  | ERROR    | abba.c:6                   | Function t1() returns while holding mutexes  |
|          |          |                            | 'A', 'B': orphaned mutex if this thread      |
|          |          |                            | exits here.                                  |
|          |          |                            | Fix: Unlock 'A', 'B' before returning (e.g.  |
|          |          |                            | jump to a shared cleanup label), or use      |
|          |          |                            | pthread_mutexattr_setrobust() if a thread    |
|          |          |                            | may exit unexpectedly while holding a lock.  |
| HW-L001  | ERROR    | abba.c:7                   | Lock-order inversion between A and B: A -> B |
|          |          |                            | at abba.c:6 (t1) vs B -> A at |
|          |          |                            | abba.c:7 (t2).                |
|          |          |                            | Fix: Enforce one global lock order across    |
|          |          |                            | all threads: take A before B at both call    |
|          |          |                            | sites.                                       |
| HW-L002  | ERROR    | abba.c:7                   | Function t2() returns while holding mutexes  |
|          |          |                            | 'B', 'A': orphaned mutex if this thread      |
|          |          |                            | exits here.                                  |
|          |          |                            | Fix: Unlock 'B', 'A' before returning (e.g.  |
|          |          |                            | jump to a shared cleanup label), or use      |
|          |          |                            | pthread_mutexattr_setrobust() if a thread    |
|          |          |                            | may exit unexpectedly while holding a lock.  |
+-------------------------------------------------------------------------------------------------+
```

Now run it on the fixed `abba_fixed.c` (same lock order `A` then `B`, and both mutexes unlocked before returning):

```bash
hangwatch lint abba_fixed.c
```

```
hangwatch lint: 0 findings (clean).
```

**You should see:** exit code `2` with `HW-L001` (the lock-order cycle) and one `HW-L002` per thread function (each returns while still holding both locks) on `abba.c`, and exit code `0` (`0 findings (clean).`) on `abba_fixed.c`.

## Automate it (optional)
Duration: 5:00

[Hangwatch](https://github.com/4akhilch-cmd/hangwatch) packages this idea as an on-target resource manager (`hangwatchd`, `cat /dev/hangwatch`) plus a host CLI that watches the target over SSH, freezes an incident bundle when a cycle persists, and verifies the fix:

```bash
pip install git+https://github.com/4akhilch-cmd/hangwatch
hangwatch watch --host 192.168.122.50
hangwatch verify samples/incident_bugs samples/incident_fixed
```

## Troubleshooting
Duration: 3:00

- **`pidin` shows nothing for `ipc_cycle` or `abba`:** the process already exited (for example, `ipc_cycle` failed to open `/tmp/cycle_*`). Re-run `rm -f /tmp/cycle_* && ./ipc_cycle a & ./ipc_cycle b &` on the target and check `pidin` again.
- **`Permission denied` opening `/proc/<pid>/as`:** reading another process's address space requires `root` (or matching `secpol` procfs abilities). Run `/tmp/whoblocks` as `root` over SSH.
- **`qcc: command not found`:** the SDP 8.0 environment is not loaded in your current shell. Run `source ~/qnx800/qnxsdp-env.sh` first and verify with `qcc -V`.
- **`whoblocks` prints only the shell `REPLY` line:** the demo programs are not running or already exited before you scanned. Start `/tmp/ipc_cycle` and `/tmp/abba` again in the background, wait 2 seconds, and re-run `/tmp/whoblocks`.

## Congratulations
Duration: 1:00

You reproduced two classic QNX hangs, read them with `pidin`, wrote a procfs tool that finds who blocks whom and who owns a mutex, named the mutex from `/proc/<pid>/pmap` and the symbol table, and verified both fixes on the target. You also met a third hang that has no cycle: a mutex whose owner has exited.

### Further reading

- QNX 8.0 docs: *Message passing* in the System Architecture guide
- `procfs` and `devctl()` in the QNX 8.0 Programmer's Guide (`DCMD_PROC_TIDSTATUS`, `debug_thread_t`)
- `pidin` in the Utilities Reference
- `pthread_mutexattr_setrobust()` in the C Library Reference (owners that die)
