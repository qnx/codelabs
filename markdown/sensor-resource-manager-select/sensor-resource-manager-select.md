id: sensor-resource-manager-select
title: Stream Sensor Samples into a QNX 8.0 Resource Manager and Wake select() Readers Correctly
summary: Build a resource manager that turns a sensor stream into /dev/sensor/<name>, serve it from a fixed-priority thread pool, check permissions in io_open, and wake select() readers with iofunc_notify_trigger. Includes the one-argument mistake that leaves every select() reader asleep.
categories: Embedded Systems, Resource Managers
tags: intermediate
platforms: QEMU
published: 2026-12-15
featured: false
status: published
authors: 1fakhri
feedback_link: https://github.com/qnx/codelabs/issues

# Stream Sensor Samples into a QNX 8.0 Resource Manager and Wake select() Readers Correctly

## Overview
Duration: 2:00

A sensor producer should not have to know who consumes its samples. On QNX the natural shape is a **resource manager**: one process owns `/dev/sensor/0`, the producer `write()`s readings into it, and any number of consumers `open()`, `select()` and `read()` it with plain POSIX calls.

We build that resource manager (`sensor_rm`), a writer and a `select()` reader. Along the way we hit an easy, hard-to-see mistake: if the writer's context is passed to the notification trigger, `select()` readers are **never woken**. In a real project (QuakeStop, an earthquake early-warning stopper) three `select()` readers received 0 of 300 packets on QNX 8.0 until one line changed. We reproduce the bug on purpose, then fix it.

### What you'll learn

Resource manager structure with `iofunc` and a ring buffer; how `iofunc_notify_trigger()` makes `select()` work and why the `_strict` variant with the writer's context does not; a `SCHED_FIFO` thread pool; permission checks in `io_open`.

### What you'll need

- QNX SDP 8.0 with a valid license, on a Linux or Windows host
- Basic C and a shell; `qemu-system-x86_64` and about 4 GB of disk for the QEMU image

The full code is in `code/` (`sensor_rm.c`, `writer.c`, `reader_select.c`, `sensor.h`, `Makefile`); excerpts below are abridged.

## Step 1: How the pieces fit
Duration: 3:00

A resource manager does three things: `dispatch_create_channel()` wraps the channel it receives on (Step 6 says why we make that channel ourselves instead of calling `dispatch_create()`); `resmgr_attach()` registers a path (`/dev/sensor/0`) with tables of **connect functions** (`open`, `stat`) and **I/O functions** (`read`, `write`, `close`, `select`); a **thread pool** loops in `dispatch_block()` / `dispatch_handler()`.

The `iofunc` layer supplies a default for every handler, so we replace only what we need. We extend its per-device `iofunc_attr_t` and per-`open()` `iofunc_ocb_t` by making each the **first member** of our own struct. The device holds the ring and notify array; the OCB holds a per-reader `cursor` (and a parked `rcvid` for blocking reads):

```c
struct sensor_dev {
    iofunc_attr_t    attr;          /* must be first */
    iofunc_notify_t  notify[3];     /* select()/poll() arming: input, output, out-of-band */
    sensor_sample_t  ring[RING];    /* the last 64 samples */
    uint64_t         head;          /* sequence number of the next sample */
    ...
};
```

For `iofunc` to allocate the bigger OCB, `#define IOFUNC_OCB_T struct sensor_ocb` **before** `<sys/iofunc.h>` (and register `ocb_calloc` / `ocb_free`); also `#define THREAD_POOL_PARAM_T dispatch_context_t` for Step 6.

Each open starts its `cursor` at the current `head`, so **every reader sees every sample written after its own open()**: a broadcast stream, not a queue.

## Step 2: Build the code
Duration: 3:00

In a shell with the SDP environment loaded:

```bash
source ~/qnx800/qnxsdp-env.sh
cd codelab/code && make
```

Expect three `qcc -Vgcc_ntox86_64 -O2 -Wall -Wextra -o <prog> <prog>.c` lines (`sensor_rm`, `writer`, `reader_select`) and no warnings. The `-V` flag targets the QEMU image; for a Raspberry Pi 4 use `make TARGET=gcc_ntoaarch64le`.

## Step 3: The read and write handlers
Duration: 5:00

**Write** appends to the ring. The message carries only a header, so the payload is fetched with `resmgr_msgread()`, and the ring changes under `iofunc_attr_lock()` because the pool runs handlers concurrently. After storing the samples, `sensor_write` wakes parked readers and then notifies `select()` readers (Step 4).

**Read** returns one `sensor_sample_t` per call; a reader more than 64 samples behind skips to the oldest one still in the ring. With nothing to read, `O_NONBLOCK` gets `EAGAIN`; otherwise we park the client (`ocb->parked = 1; ocb->rcvid = ctp->rcvid;`) and return `_RESMGR_NOREPLY`. A later `write()` finds the parked reader and calls `MsgReply()`. An `unblock` handler answers a parked reader with `MsgError(rcvid, EINTR)` on a signal, so it never stays stuck.

## Step 4: select() and the trap
Duration: 8:00

`select()` and `poll()` both become one `_IO_NOTIFY` message. The **notify handler** reports which conditions are already true; if one the client asked for is, `iofunc_notify()` answers at once, otherwise it **arms** an entry in `notify[]`. The **write handler** then triggers the armed clients.

```c
if ((ocb->hdr.ioflag & _IO_FLAG_RD) && ocb->cursor < dev->head) trig |= _NOTIFY_COND_INPUT;
rc = iofunc_notify(ctp, msg, dev->notify, trig, NULL, NULL);
```

"Input ready" is **per descriptor** (`cursor < head`), not "ring non-empty". `close_ocb` calls `iofunc_notify_remove()` so a dead reader leaves nothing armed, and unlinks the OCB from the device's list while it still holds the attribute lock, so a writer walking that list never touches a freed OCB.

### The pitfall: passing the writer's context

Two trigger functions look interchangeable:

```c
iofunc_notify_trigger(dev->notify, n, IOFUNC_NOTIFY_INPUT);                 /* all armed readers */
iofunc_notify_trigger_strict(ctp, dev->notify, n, IOFUNC_NOTIFY_INPUT);     /* only ctp's descriptor */
```

`_strict` notifies only entries armed **through the descriptor `ctp` belongs to**. In `sensor_write`, `ctp` is the **writer's** message. The writer never calls `select()`, so nothing is armed through its descriptor and the trigger wakes nobody, with no error and no log line. Readers sit in `select()` until their timeout.

QuakeStop hit exactly this: the smoke test's `select()` readers got 0 of 300 packets. Consumers with a 50 to 100 ms timeout still got data, because each timeout re-armed `select()`, so the system **looked** fine, with polling jitter. The fix was one line:

```diff
-    if (accepted) iofunc_notify_trigger_strict(ctp, st->notify, 1, IOFUNC_NOTIFY_INPUT);
+    if (accepted) iofunc_notify_trigger(st->notify, 1, IOFUNC_NOTIFY_INPUT);
```

Afterwards all three readers got 300 of 300 packets, at about 0.2 ms p99 latency. Use `_strict` only when the descriptor that armed the notification is the one that caused the event.

In our code `make BUG=1` (defines `STRICT_BUG`) compiles the strict call in, so we can watch it fail in Step 7.

## Step 5: Permission checks in io_open
Duration: 3:00

`iofunc_open_default()` compares the caller to the mode bits (we use `0644`, owned by the writer uid). That is not enough: **root passes every mode check**, and the mode says nothing about how many writers there may be. So `sensor_open` adds its own rules before delegating:

```c
if (wants_write) {
    iofunc_client_info(ctp, 0, &ci);
    if (ci.cred.euid != g_writer_uid && ci.cred.euid != 0) return EACCES;
    if (dev->writer_open)                                  return EBUSY;
}
rc = iofunc_open_default(ctp, msg, &dev->attr, extra);
```

The caller's identity comes from the **message** (`iofunc_client_info`), never the resource manager's own uid. The real code holds one lock across the check and `writer_open = 1`, so two simultaneous openers cannot both win, and `close_ocb` clears the flag.

## Step 6: A thread pool at a fixed priority
Duration: 3:00

Handler latency is the latency of the pool's threads, so fix their priority. That takes two things.

First, the pool must create its threads at our `SCHED_FIFO` priority (default 50) instead of inheriting it from whichever thread asked for help:

```c
pthread_attr_setinheritsched(&pattr, PTHREAD_EXPLICIT_SCHED);  /* do NOT inherit from the creator */
pthread_attr_setschedpolicy(&pattr, SCHED_FIFO);
pthread_attr_setschedparam(&pattr, &sp);                       /* then pool.attr = &pattr; thread_pool_create() */
```

Second, the channel must not hand the client's priority to the thread that receives. By default a QNX server thread runs at the priority of the message it is handling, and keeps it until its next receive. With `dispatch_create()`'s channel, one `ls -l /dev/sensor` from a priority-10 shell leaves a pool thread showing `10f` in `pidin`. So we create the channel ourselves with `_NTO_CHF_FIXED_PRIORITY` (plus the two flags `dispatch_create()` would set) and wrap it:

```c
int chid = ChannelCreate(_NTO_CHF_FIXED_PRIORITY | _NTO_CHF_DISCONNECT | _NTO_CHF_UNBLOCK);
dispatch_t *dpp = dispatch_create_channel(chid, 0);
```

Every handler then runs at 50, whoever calls. Raising priority needs privilege, so start `sensor_rm` as root. The `lo_water`, `hi_water`, `increment` and `maximum` pool settings are in `sensor_rm.c`.

## Step 7: Boot QNX 8.0 in QEMU, run it, see the bug
Duration: 15:00

Build a QEMU image with `mkqnximage`, installing your public key for root (`ssh-keygen -q -t ed25519 -N '' -f ~/.ssh/qnx_codelab` makes one; on Windows press Enter twice if it prompts). Boot it, then in a second terminal copy the binaries over (`<ip>` comes from `--getip`) and log in:

```bash
mkdir -p ~/qnx-image && cd ~/qnx-image
mkqnximage --noprompt --force --build --type=qemu --arch=x86_64 \
    --ssh-ident=$HOME/.ssh/qnx_codelab.pub --hostname=sensor --cpu=2 --ram=1G
mkqnximage --run
# second terminal
mkqnximage --getip
scp -i ~/.ssh/qnx_codelab sensor_rm writer reader_select root@<ip>:/tmp/
ssh -i ~/.ssh/qnx_codelab root@<ip>
```

On the target, check that it is QNX 8.0 and that the three programs arrived:

```bash
uname -a ; ls -l /tmp/sensor_rm /tmp/writer /tmp/reader_select
```

```
QNX quakestop 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
-rwxr-xr-x  1 root root 13688 2026-12-12 16:33 /tmp/reader_select
-rwxr-xr-x  1 root root 19808 2026-12-12 16:34 /tmp/sensor_rm
-rwxr-xr-x  1 root root  9504 2026-12-12 16:33 /tmp/writer
```

(Our image's hostname is `quakestop`; yours says `sensor`.)

### Run the fixed build

Use three `ssh` sessions on the target. In shell 1 start the resource manager; it stays in the foreground:

```bash
cd /tmp && ./sensor_rm -p 50 -w 1001 0                # shell 1
ls -l /dev/sensor ; pidin -p sensor_rm               # shell 2
```

```
sensor_rm: 1 device(s) under /dev/sensor, SCHED_FIFO 50, writer uid 1001
total 0
crw-r--r--  1 1001 root 0,   1 2026-12-12 16:34 0
     pid tid name                         prio STATE          Blocked
43577376   1 ./sensor_rm                   50f RECEIVE        1
43577376   2 ./sensor_rm                   50f RECEIVE        1
43577376   3 ./sensor_rm                   50f RECEIVE        1
```

Shell 1 prints the first line. `/dev/sensor/0` is `crw-r--r--`, owned by uid 1001, and every pool thread is at priority 50 `FIFO` (`50f`), although the `ls` that just went through one of them ran at the shell's priority 10 (Step 6).

In shell 2 start a `select()` reader (20 samples, 1000 ms timeout); in shell 3 send 20 readings (1000, 1010, ... 1190), one every 50 ms:

```bash
/tmp/reader_select /dev/sensor/0 20 1000      # shell 2
/tmp/writer /dev/sensor/0 20 50               # shell 3
```

```
writer: sent 20 readings to /dev/sensor/0              # shell 3
seq=0 value=1000 latency=0.02 ms                       # shell 2
seq=1 value=1010 latency=0.07 ms
seq=2 value=1020 latency=0.07 ms
...
seq=18 value=1180 latency=0.06 ms
seq=19 value=1190 latency=0.04 ms
reader: 20 samples, 20 select() wake-ups, 0 late
```

Every sample arrives with sub-millisecond latency (0.02 to 0.08 ms here), and the summary is `reader: 20 samples, 20 select() wake-ups, 0 late`: each sample woke `select()` by itself.

### Reproduce the bug

Stop `sensor_rm` (Ctrl-C), rebuild with the bug, copy it over, restart it and repeat the reader and writer:

```bash
make clean && make BUG=1 sensor_rm
scp -i ~/.ssh/qnx_codelab sensor_rm root@<ip>:/tmp/
```

The writing takes 1 second and the reader's timeout is 1000 ms. No write wakes the reader: it sees samples only when a `select()` times out, and then reads whatever has piled up. Here the first timeout found 14 samples and the second found the other 6:

```
seq=0 value=1000 latency=697.08 ms  (found after select timeout)
seq=1 value=1010 latency=646.03 ms  (found after select timeout)
...
seq=13 value=1130 latency=34.27 ms  (found after select timeout)
seq=14 value=1140 latency=984.12 ms  (found after select timeout)
...
seq=19 value=1190 latency=729.38 ms  (found after select timeout)
reader: 20 samples, 0 select() wake-ups, 20 late
```

Every line says `(found after select timeout)`, latencies spread from 0 to 1000 ms (34 to 984 ms here), and the summary is `0 select() wake-ups, 20 late`. One argument different; rebuild without `BUG=1` to restore the fix.

### Check the permission rule

```bash
on -u 2000 /tmp/writer /dev/sensor/0 1 10     # a different uid: refused
on -u 1001 /tmp/writer /dev/sensor/0 1 10     # the configured writer uid: accepted
/tmp/writer /dev/sensor/0 1 10 &  /tmp/writer /dev/sensor/0 1 10    # second root writer while the first is open
```

```
/dev/sensor/0: Permission denied
writer: sent 1 readings to /dev/sensor/0
/dev/sensor/0: Resource busy
writer: sent 1 readings to /dev/sensor/0
```

The first fails with `Permission denied` (`EACCES`) and the second works. In the third line, the overlapping writer gets `Resource busy` (`EBUSY`) while the background writer, which opened first, sends its reading.

## What we learned
Duration: 2:00

- Make `iofunc_attr_t` and `iofunc_ocb_t` the first member of your own structs; a per-descriptor cursor into a ring gives broadcast semantics.
- Arm in the `_IO_NOTIFY` handler with `iofunc_notify()`; wake in the write handler with `iofunc_notify_trigger(notify, n, IOFUNC_NOTIFY_INPUT)`. **Do not pass the writer's `ctp` to `iofunc_notify_trigger_strict()`**: it wakes only readers armed through the writer's own descriptor, which is nobody.
- Test `select()` with a timeout longer than your data interval and check the "late" count. A short timeout turns `select()` into a poll and hides the bug.
- Put checks that matter (who may write, how many writers) in `io_open`; the mode check lets root through.
- Fix the pool's priority with `PTHREAD_EXPLICIT_SCHED` and `SCHED_FIFO`, and receive on a `_NTO_CHF_FIXED_PRIORITY` channel so a handler never takes its client's priority. Next: `devctl()` health queries, `_NOTIFY_COND_OUTPUT` flow control, dropping root via `procmgr_ability()`.
