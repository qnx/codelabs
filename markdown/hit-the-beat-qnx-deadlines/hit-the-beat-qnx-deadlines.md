id: hit-the-beat-qnx-deadlines
title: Hit the Beat: a 1 ms Deadline on QNX 8.0
summary: Build the skeleton of a real-time heart monitor in five small C programs on QNX 8.0 in QEMU: timer pulses, a read-only shared-memory ring, your first resource manager, a supervisor that restarts a killed process, and priority inheritance that saves a deadline.
categories: Getting Started
tags: beginner
platforms: QEMU, Windows (WSL)
published: 2026-12-14
featured: false
status: published
authors: Jemima Manwana
feedback_link: https://github.com/qnx/codelabs/issues

# Hit the Beat: a 1 ms Deadline on QNX 8.0

## Overview
Duration: 3:00

**Source code on GitHub:** [github.com/jemimamanwana/onthebeat](https://github.com/jemimamanwana/onthebeat) (the five programs are in [`docs/codelab/`](https://github.com/jemimamanwana/onthebeat/tree/35845831da9c3ef9420728f83a45594d4e8dd418/docs/codelab)) · [Demo video](https://www.youtube.com/watch?v=um5H-KSN-co)

**Build the skeleton of a real-time heart monitor in five small C programs, and check every deadline yourself.**

> aside negative
> **Not a medical device.** No shock is ever delivered. This is a tutorial about deadlines.

> aside positive
> **Per the QNX licence (section 4.6(i)), this codelab publishes no timing of QNX components and no comparison with other operating systems.** Every result is a count, a pass/fail, or a timing of our own code, following the [organisers' guidance](https://qnx.devpost.com/forum_topics/45882-can-hackathon-entries-publish-latency-measurements-made-on-qnx-8-0).

> aside positive
> **Verified 9 Dec 2026.** Every command was re-run from a fresh clone on a fresh guest, and every output block was captured there (steps 1, 2, 4 and 5 were captured again on 11 Dec 2026 after switching them to counts and pass/fail). Environment: QNX SDP 8.0 (`qcc` with gcc 12.2.0) on Ubuntu in WSL2, target = the QNX 8.0 quick-start image in QEMU with KVM, 4 virtual CPUs, 2 GB RAM: a virtual machine, not hardware. Your counts may differ a little; the *shape* of each result is the lesson.

### What you'll build

Five programs. Each one is a small copy of a piece of [On the Beat](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/README.md), a heart monitor that times a (simulated) shock to land on the heartbeat. Priorities are QNX thread priorities: higher runs first, 10 is the default.

```text
  [1] step1_pulse          a timer wakes it 360 times a second; on time?   prio 10, then 50
         |
  [2] step2_shm writer --> shared-memory ring --> readers map it read-only  prio 10
                                  |
  [3] step3_resmgr  --> /dev/cl/latest: a "file" that is really a process   prio 10 (root)
                                  ^
  [4] step4_supervisor     restarts the writer when it dies, in time?      spawns it at 50

  [5] step5_inherit    timer thread (62) --message--> driver thread (10)
                                           load thread (40) on the driver's CPU
```

### What you'll learn

- **Pulses** (step 1): how a QNX timer wakes a thread with a tiny message instead of a signal, and why absolute deadlines and priority decide whether you keep up.
- **Shared memory** (step 2): how to share data so the hardware (the MMU, memory management unit) stops a buggy reader from corrupting it.
- **Resource managers** (step 3): how an ordinary process can own a path like `/dev/cl/latest`, so `cat` and `echo` talk to it.
- **Process supervision** (step 4): how to start a process at a real-time priority and restart it within a millisecond when it dies.
- **Priority inheritance** (step 5): how QNX message passing stops a slow, low-priority driver from making a high-priority deadline miss, and what happens when you turn it off.

### Before you start

You need:

- **QNX SDP 8.0** (Software Development Platform, the QNX compiler and tools), installed in Linux or WSL at `~/qnx800`. A free non-commercial licence is available from qnx.com.
- The **QNX 8.0 QEMU quick-start image** unpacked at `~/qnx800/images/qemu/qemu` (it contains `output/ifs.bin` and `output/disk-qemu.vmdk`).
- **QEMU** (`sudo apt install qemu-system-x86`). KVM (the Linux hypervisor) is optional but makes the guest much faster.
- About **2 GB of free RAM** for the guest, plus some for your host.
- Basic C and a Linux shell. No QNX experience needed.

Time: **about 70 minutes.**

| Part | What | Time |
|---|---|---:|
| Step 0 | Build, boot the target, connect | 15 min |
| Step 1 | A deadline delivered as a pulse | 10 min |
| Step 2 | A ring that readers cannot damage | 10 min |
| Step 3 | Your first resource manager | 15 min |
| Step 4 | Keep it alive, and check the restart | 10 min |
| Step 5 | Priority inheritance saves the deadline | 10 min |

Output blocks show the shell prompt as `$`. Your real prompt on the target looks like `[qnxuser@qnxqemu ~/otb/codelab]$`.

## Step 0: Build, boot, connect
Duration: 15:00

**Goal: compile the five programs on your computer and copy them to a running QNX target.**

QNX programs are cross-compiled: you build on Linux with `qcc` and run the result on QNX. Our target is QNX running inside QEMU (an emulator), so you don't need a board.

In a Linux or WSL terminal, get the code and build it (skip the clone if you already have the repository):

```sh
git clone https://github.com/jemimamanwana/onthebeat.git && cd onthebeat
source ~/qnx800/qnxsdp-env.sh     # puts qcc on your PATH; needed in every new terminal
make -C docs/codelab              # builds all five into build/codelab-x86_64/
```

**Expected output**

```text
make: Entering directory '/home/you/onthebeat/docs/codelab'
qcc -Vgcc_ntox86_64 -std=c11 -O2 -Wall -Wextra -Werror -D_QNX_SOURCE -o ../../build/codelab-x86_64/step1_pulse step1_pulse.c
qcc -Vgcc_ntox86_64 -std=c11 -O2 -Wall -Wextra -Werror -D_QNX_SOURCE -o ../../build/codelab-x86_64/step2_shm step2_shm.c
qcc -Vgcc_ntox86_64 -std=c11 -O2 -Wall -Wextra -Werror -D_QNX_SOURCE -o ../../build/codelab-x86_64/step3_resmgr step3_resmgr.c
qcc -Vgcc_ntox86_64 -std=c11 -O2 -Wall -Wextra -Werror -D_QNX_SOURCE -o ../../build/codelab-x86_64/step4_supervisor step4_supervisor.c
qcc -Vgcc_ntox86_64 -std=c11 -O2 -Wall -Wextra -Werror -D_QNX_SOURCE -o ../../build/codelab-x86_64/step5_inherit step5_inherit.c
make: Leaving directory '/home/you/onthebeat/docs/codelab'
```

Open a **second terminal**, go to the same folder, and boot the target. Leave it running for the whole codelab:

```sh
bash image/run_qemu.sh fg         # boots QNX with no window; Ctrl-C stops it
```

**Expected output**

```text
QEMU started (pid 12345): serial 127.0.0.1:4555 (log /home/you/otb-qemu/serial.log), ssh 127.0.0.1:2222
```

Back in the first terminal, install an SSH (secure shell) key, copy the programs over, and log in:

```sh
bash image/setup_ssh.sh           # once per fresh guest: waits for boot (~1 min), installs a key
bash image/otb_ssh.sh 'mkdir -p otb/codelab'
scp -i ~/.ssh/otb_qnx -o UserKnownHostsFile=~/.ssh/otb_known_hosts -P 2222 \
    build/codelab-x86_64/* qnxuser@127.0.0.1:otb/codelab/
bash image/otb_ssh.sh             # opens a shell on the QNX target
```

**Expected output**

```text
guest shell is ready
key installed
ssh ok: QNX 8.0.0 as qnxuser
```

Then, on the target:

```sh
cd ~/otb/codelab
uname -a
```

**Expected output**

```text
QNX qnxqemu 8.0.0 2026/06/05-16:26:03EDT x86pc x86_64
```

> aside positive
> **Checkpoint:** `uname -a` says `QNX ... 8.0.0`, and `ls` shows `step1_pulse` to `step5_inherit`. You are on QNX. The user is `qnxuser` (password `qnxuser`), the quick-start image's default login.

About `sudo`: on the stock quick-start image, `qnxuser` may use `sudo` without a password, and may even set real-time priorities without it. Only step 3 strictly needs root (to own a path under `/dev`). We use `sudo` wherever a program changes priorities anyway, so the commands also work on images that restrict that.

**If you see something else**

- **`qcc: command not found`**: you are in a new terminal. Run `source ~/qnx800/qnxsdp-env.sh` again.
- **`WARNING: REMOTE HOST IDENTIFICATION HAS CHANGED!`** from `setup_ssh.sh`: a fresh guest makes new SSH host keys, and your computer remembers the old guest's key. We hit this every time we reset the image. Forget the old key, then run `setup_ssh.sh` again:
  `ssh-keygen -f ~/.ssh/otb_known_hosts -R '[127.0.0.1]:2222'`
- **`setup_ssh.sh` waits and then times out**: the guest is still booting or did not start. Look at the second terminal for errors, and at the boot log with `tail ~/otb-qemu/serial.log`.
- **`ssh: connect to host 127.0.0.1 port 2222: Connection refused`** after it worked before, and the QEMU terminal is back at its prompt: QEMU was stopped. The usual cause is the host running low on memory, which kills the biggest process. Close memory-hungry programs. On Windows you can give WSL more memory in `%UserProfile%\.wslconfig` (`[wsl2]` then `memory=6GB`), then run `wsl --shutdown` and start again. You can also boot a smaller guest with `RAM=1G bash image/run_qemu.sh fg`.
- **Boot is very slow**: KVM is not available, so QEMU emulates every instruction. Check `ls -l /dev/kvm` and that your user is in the `kvm` group. On WSL, KVM needs nested virtualisation (Windows 11).
- **Building for a Raspberry Pi** instead: `make -C docs/codelab ARCH=aarch64le`.

> aside positive
> **Try it:** run `pidin info` on the target. It shows the CPUs QNX sees and its free memory. Then run `pidin | head` to list processes and their threads. `pidin` is QNX's `ps`.

## Step 1: A deadline delivered as a pulse
Duration: 10:00

**Goal: wake a thread 360 times a second and count how many samples it handles on time.**

An ECG (electrocardiogram, the heart's electrical signal) is sampled 360 times a second, so a new sample is due every 2.78 ms. On QNX, a timer can deliver its expiry as a **pulse**: a tiny message that never blocks the sender. Your thread sleeps in `MsgReceivePulse()` until it arrives. There are no signal handlers, so there are no signal-safety rules to worry about.

The lines that matter ([step1_pulse.c, lines 30–63](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/docs/codelab/step1_pulse.c#L30-L63)):

```c
int chid = ChannelCreate(_NTO_CHF_PRIVATE);                 /* a channel: a mailbox for messages */
int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0); /* a connection the timer sends on */
struct sigevent ev;
SIGEV_PULSE_INIT(&ev, coid, SIGEV_PULSE_PRIO_INHERIT, CODE_TICK, 0);
timer_create(CLOCK_MONOTONIC, &ev, &tid);                   /* timer expiry = a pulse */
...
uint64_t dl = t0 + (uint64_t)i * 1000000000ull / HZ;        /* sample i's absolute deadline */
timer_settime(tid, TIMER_ABSTIME, &its, NULL);              /* one-shot at that exact time */
MsgReceivePulse(chid, &p, sizeof p, NULL);                  /* sleep until it fires */
if (now_ns() < dl + 1000000000ull / HZ) on_time++;          /* handled before sample i+1 was due? */
```

Each deadline is computed from the start time, `t0 + i/360 s`, and armed as an **absolute one-shot**. A late wake-up therefore never pushes the next deadline back. Over 1,800 deadlines (5 seconds) the program counts a sample as **on time** if it was handled before the next one was due, and prints the count: a pass/fail per sample, the way a real monitor would judge itself.

Run it at the default priority, then at priority 50 with FIFO scheduling (first in, first out: the thread runs until it blocks or something higher-priority wants the CPU):

```sh
./step1_pulse
sudo on -p 50f ./step1_pulse
```

**Expected output**

```text
$ ./step1_pulse
1800 deadlines at 360 Hz, clock period 1000 us, ClockCycles 2613924035 Hz
on time (handled before the next sample was due): 1799 of 1800
$ sudo on -p 50f ./step1_pulse
1800 deadlines at 360 Hz, clock period 1000 us, ClockCycles 2613924035 Hz
on time (handled before the next sample was due): 1800 of 1800
```

On an idle machine the two are about the same. Priority only matters when something else wants the CPU. So add load: four busy loops at the default priority, one per CPU. Run both again, then stop the loops:

```sh
for i in 1 2 3 4; do (while :; do :; done) & done
./step1_pulse
sudo on -p 50f ./step1_pulse
kill $(jobs -p)
```

**Expected output**

```text
$ for i in 1 2 3 4; do (while :; do :; done) & done
$ ./step1_pulse
1800 deadlines at 360 Hz, clock period 1000 us, ClockCycles 2613924035 Hz
on time (handled before the next sample was due): 1615 of 1800
$ sudo on -p 50f ./step1_pulse
1800 deadlines at 360 Hz, clock period 1000 us, ClockCycles 2613924035 Hz
on time (handled before the next sample was due): 1799 of 1800
$ kill $(jobs -p)
```

The exact counts vary from run to run in a VM; the gap between the two priorities is always there.

What the numbers mean:

- **Timers fire on the clock tick.** The program prints the clock period it ran with (1 ms here). 360 Hz deadlines don't line up with a 1 ms tick, so each wake-up waits for the next tick: a property of the system timer, not of your code. On this image, asking `ClockPeriod()` for a smaller tick returns *Not supported*, even as root. Design for the tick you have.
- **Under load, priority is what protects you.** At priority 10 the program shares the CPUs with the busy loops and misses samples. At priority 50 it preempts them (takes the CPU away the moment its timer fires) and keeps up as it did on the idle machine. On the Beat's shock timer runs at 62 for this reason.
- `on` starts a program with a given priority and policy. `use on` prints its help (`use` works for any QNX utility): `-p prio[r|f|o]` means round-robin, FIFO or other.

> aside positive
> **Checkpoint:** you see `clock period 1000 us`, (nearly) every sample on time on the idle machine, and under load clearly more samples on time at priority 50 than at priority 10.

**If you see something else**

- **A password prompt from `sudo`**: the stock quick-start image doesn't ask, but if yours does, the password is `qnxuser`.
- **The shell feels slow during the load test**: the loops run at priority 10 like your shell, so it still gets turns, just fewer. Type `kill $(jobs -p)` to stop them. Never run busy loops at a priority *above* your shell's: then the shell gets no CPU at all.
- **Many samples late even at priority 50**: QEMU is probably running without KVM. See Step 0's troubleshooting.

> aside positive
> **Try it: see why the deadline is absolute.** In [step1_pulse.c, lines 52–53](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/docs/codelab/step1_pulse.c#L52-L53), arm a *relative* timer instead: replace the two lines with
> `struct itimerspec its = { .it_value = { 0, 1000000000 / HZ } };` and `timer_settime(tid, 0, &its, NULL);`. Rebuild, copy, and run it. Predict the count before you look.

**What we saw**

```text
1800 deadlines at 360 Hz, clock period 1000 us, ClockCycles 2613924035 Hz
on time (handled before the next sample was due): 16 of 1800
```

Each relative timer starts *after* the last wake-up, so every bit of lateness adds up and the program falls further behind with every sample: after the first few, nothing is on time. With absolute deadlines a late wake-up is a one-off. On the Beat first used a periodic timer and switched to absolute one-shots for the same reason (DECISIONS D8).

## Step 2: A ring that readers cannot damage
Duration: 10:00

**Goal: share samples between processes so that a buggy reader cannot corrupt them.**

One process writes samples into a ring buffer (a fixed-size array that wraps around, overwriting the oldest sample) in shared memory, and any number of processes read them. Readers map the memory **read-only** (`PROT_READ`). The MMU then enforces it in hardware: a reader that tries to write is stopped on the spot. In On the Beat the AI classifier is such a reader, and this is why a broken AI can't damage the data the safety path uses.

The lines that matter ([step2_shm.c, lines 39–49](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/docs/codelab/step2_shm.c#L39-L49) and [lines 62–65](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/docs/codelab/step2_shm.c#L62-L65)):

```c
int fd = shm_open(NAME, writer ? (O_RDWR | O_CREAT) : O_RDONLY, 0644);   /* NAME is "/cl_ring" */
void *p = mmap(NULL, sizeof(ring_t), writer ? PROT_READ | PROT_WRITE : PROT_READ, MAP_SHARED, fd, 0);
...
atomic_store(&r->slot[i].seq, 2 * n + 1);  /* odd: being written */
r->slot[i].value = n;
r->slot[i].t_ns = now_ns();
atomic_store(&r->slot[i].seq, 2 * n + 2);  /* even: done */
```

Each slot has a sequence number: odd while it is being written, even when done. A reader checks that the number didn't change while it copied the slot. Nobody takes a lock, so **a reader can never block the writer**.

Start the writer in the background, read from it, then try to write through a read-only mapping:

```sh
./step2_shm writer &
./step2_shm reader
./step2_shm reader-write
echo $?
```

**Expected output**

```text
$ ./step2_shm writer &
[1] 6598684
$ ./step2_shm reader
sample 183
sample 543
sample 903
sample 1263
sample 1624
$ ./step2_shm reader-write
mapped PROT_READ; now writing to it...
segmentation violation     (core dumped) ./step2_shm reader-write
$ echo $?
139
```

What the numbers mean: the reader prints the newest sample once a second, and the sample number goes up by about 360 each time, so the reader always sees fresh data. The write attempt kills **only the reader**: exit status 139 is 128 + 11, and signal 11 is SIGSEGV (segmentation violation). The writer is still running; `jobs` shows it.

> aside positive
> **Checkpoint:** samples go up by about 360 per line, the write attempt ends with `segmentation violation`, and `jobs` still shows `./step2_shm writer &` running.

**If you see something else**

- **`no samples yet: is the writer running?`**: start the writer first (`./step2_shm writer &`), wait a moment, read again.
- **`/cl_ring: No such file or directory`** from the reader: no writer has run since boot, so the ring doesn't exist yet. Start the writer. (The ring lives in `/dev/shmem/cl_ring` and stays there after the writer stops.)
- **A step a little off 360** (say 359 or 361): the reader's one-second sleep and the writer's clock are not in step. That's normal.
- **Two writers**: if you started the writer twice, both write the same ring and the numbers jump around. Run `slay step2_shm` and start one.

> aside positive
> **Try it:** run two readers at the same time: `./step2_shm reader & ./step2_shm reader`. Both should see fresh samples, and the writer shouldn't notice. Why can't they slow it down?

**What we saw**

```text
sample 2001
sample 2362
sample 2722
...
sample 2002
sample 2362
sample 2722
...
```

Readers only *read* memory. They take no lock and send the writer no message, so the writer never waits for them.

**Leave the writer running.** Step 3 reads its ring.

## Step 3: Your first resource manager
Duration: 15:00

**Goal: make `/dev/cl/latest` a "file" whose contents come live from your process.**

On QNX, `open`, `read` and `write` are **messages**. A **resource manager** is an ordinary process that registers a path and answers those messages. Then every tool on the system (`cat`, `echo`, shell scripts, other people's programs) can talk to your process, with no client library.

The lines that matter ([step3_resmgr.c, lines 93–114](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/docs/codelab/step3_resmgr.c#L93-L114)):

```c
iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &io);  /* default handlers */
io.read = io_read;                                                       /* override two */
io.write = io_write;
iofunc_attr_init(&attr, S_IFREG | 0666, NULL, NULL);                    /* a regular file, rw for all */
resmgr_attach(dpp, &ra, "/dev/cl/latest", _FTYPE_ANY, 0, &cf, &io, &attr);
for (;;) { ctp = dispatch_block(ctp); dispatch_handler(ctp); }           /* wait, answer, repeat */
```

`io_read` ([lines 38–60](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/docs/codelab/step3_resmgr.c#L38-L60)) renders the newest sample from step 2's ring as text and replies with it. It returns 0 bytes at the end of the text, which is how `cat` knows to stop. `io_write` ([lines 62–77](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/docs/codelab/step3_resmgr.c#L62-L77)) copies the client's data out of the message with `resmgr_msgget()` and keeps it as a label.

> aside negative
> **Trap:** include `<sys/iofunc.h>` **before** `<sys/dispatch.h>`. Otherwise `RESMGR_OCB_T` (the type that holds each client's open-file state) is defined as `void` and nothing compiles.

Attaching a path under `/dev` needs root. Start it in the background, then use it like a file:

```sh
sudo true
sudo ./step3_resmgr &
ls -l /dev/cl/latest
cat /dev/cl/latest
echo "patient 7" > /dev/cl/latest
cat /dev/cl/latest
sleep 1; cat /dev/cl/latest
```

**Expected output**

```text
$ sudo true
$ sudo ./step3_resmgr &
serving /dev/cl/latest
$ ls -l /dev/cl/latest
-rw-rw-rw-  1 root root 0 2026-12-09 12:56 /dev/cl/latest
$ cat /dev/cl/latest
(no label): sample 4195
$ echo "patient 7" > /dev/cl/latest
$ cat /dev/cl/latest
patient 7: sample 4199
$ sleep 1; cat /dev/cl/latest
patient 7: sample 4565
```

What the numbers mean: the sample number went up by about 360 in one second. The "file" is live data from another process's shared memory, rendered on every read. On the Beat's `vitalsd` uses this exact pattern for `/dev/beat/hr`, `/dev/beat/sync` and `/dev/beat/latency`, and `echo crash > /dev/beat/ctl` is how you inject faults into the running system.

> aside positive
> **Checkpoint:** `cat /dev/cl/latest` prints your label and a sample number that grows by about 360 a second.

**If you see something else**

- **`resmgr_attach /dev/cl/latest (are you root?): Operation not permitted`**: you left out `sudo`.
- **`step3: /cl_ring not found (start 'step2_shm writer'); serving sample 0`**: the writer from step 2 isn't running. Start it (`./step2_shm writer &`), then stop and restart step 3 (`sudo slay step3_resmgr`).
- **The sample number doesn't change**: the writer stopped. `jobs` will not list it. Start it again, then restart step 3 so it maps the ring again.
- **A sudo password prompt appears and the shell seems stuck** (only on images where sudo asks for a password): a background command can't read your typing. That's why we run `sudo true` first, in the foreground: it asks once and remembers for a few minutes. Press Enter, run `sudo true`, then start step 3 again.

> aside positive
> **Try it: let the file's permissions do the work.** In [step3_resmgr.c, line 96](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/docs/codelab/step3_resmgr.c#L96), change `0666` to `0644` (only the owner, root, may write). Rebuild, copy, restart step 3, and try `echo "patient 7" > /dev/cl/latest` as `qnxuser`. Does `cat` still work?

**What we saw**

```text
-rw-r--r--  1 root root 0 2026-12-09 12:54 /dev/cl/latest
sh: cannot create /dev/cl/latest: Permission denied
(no label): sample 360
```

You wrote no permission code. The default `open` handler from `iofunc_func_init()` checks the mode against the client's user, just like a disk file.

Before step 4, stop both programs, so the only writer is the one step 4 starts:

```sh
sudo slay step3_resmgr
slay step2_shm
```

## Step 4: Keep it alive, and check the restart
Duration: 10:00

**Goal: restart a process the moment it dies, and check that each restart stays inside a time budget.**

A supervisor starts the child with `posix_spawn()` at **FIFO priority 50**. The priority is set as part of the spawn, so the child never runs at the wrong priority, not even for an instant. A second thread blocks in `waitpid()` and turns each death into a pulse to the main loop, so all decisions happen in one thread. The restart is timed with `ClockCycles()`, a free-running CPU cycle counter (divide by `SYSPAGE_ENTRY(qtime)->cycles_per_sec` to get seconds), and checked against a **100 ms budget**: the heartbeat period of On the Beat's AI, so a restarted process is back before its next heartbeat is due.

The lines that matter ([step4_supervisor.c, lines 28–60](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/docs/codelab/step4_supervisor.c#L28-L60) and [lines 75–93](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/docs/codelab/step4_supervisor.c#L75-L93)):

```c
posix_spawnattr_setflags(&a, POSIX_SPAWN_SETSCHEDULER | POSIX_SPAWN_SETSCHEDPARAM);
posix_spawnattr_setschedpolicy(&a, SCHED_FIFO);
posix_spawnattr_setschedparam(&a, &sp);                  /* priority 50 */
posix_spawn(&pid, argv[0], NULL, &a, argv, environ);
...
pid_t pid = waitpid(-1, &status, 0);                     /* reaper thread: blocks until a child dies */
MsgSendPulse(self_coid, -1, CODE_DIED, status);          /* tell the main loop */
...
uint64_t c0 = ClockCycles();                             /* death noticed */
start(argv + 1);
uint64_t c1 = ClockCycles();                             /* replacement spawned */
```

Start the supervisor with step 2's writer as its child, then kill the child twice with `SIGKILL`, the signal no program can catch:

```sh
sudo true
sudo ./step4_supervisor ./step2_shm writer &
sudo slay -s KILL step2_shm
sudo slay -s KILL step2_shm
```

**Expected output**

```text
$ sudo true
$ sudo ./step4_supervisor ./step2_shm writer &
started ./step2_shm, pid 806944, priority 50
$ sudo slay -s KILL step2_shm
child killed by signal 9
started ./step2_shm, pid 835616, priority 50
restart 1 inside the 100 ms budget: pass
$ sudo slay -s KILL step2_shm
child killed by signal 9
started ./step2_shm, pid 888864, priority 50
restart 2 inside the 100 ms budget: pass
```

What it means: `posix_spawn()` returned with a new writer well inside the budget after the death was noticed. (We print pass/fail rather than the time itself: following the organisers' guidance on the QNX licence, the codelab publishes no timing of QNX components, and a spawn time is mostly QNX's.) The ring lives in shared memory, so the new writer maps the same ring and keeps writing (its sample count starts again from 0). This small supervisor exits after 5 restarts and leaves the last writer running.

On the Beat's supervisor does this for six processes and adds two things: a heartbeat watchdog that kills a *hung* process (a crash is easy to see; a hang is the real danger), and a memory cap (`RLIMIT_AS`) so a *leaking* process fails on its own instead of starving the machine. On the same VM it brings the AI classifier back before its next heartbeat is due after a crash, a hang or a leak, while the shock timer keeps hitting the beat.

> aside negative
> **Trap: a pulse sets the receiver's priority.** A thread that receives a pulse runs at the pulse's priority (`-1` above means "the sender's"). On the Beat's supervisor received heartbeat pulses from the AI at priority 10, so after each one *it* was running at 10. Its watchdog was a timeout on `MsgReceive()`, and a timeout wakes the thread at whatever priority it has. When the AI hung and spun at priority 10 on the only free CPU, the supervisor, also at 10, could not run. It did not kill the hung AI until the load stopped, far past its 300 ms limit. The fix: make the watchdog tick a timer **pulse at the supervisor's own priority** (63), so each tick puts it back on top. After the fix, the hang is caught with the load still on ([DECISIONS D12](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/docs/DECISIONS.md)).

> aside positive
> **Checkpoint:** each kill prints `child killed by signal 9`, then a new pid and `restart N inside the 100 ms budget: pass`, and `pidin | grep step2_shm` shows exactly one writer.

**If you see something else**

- **`slay: Unable to find process 'step2_shm'`**: the writer isn't running. Start the supervisor first, wait for its `started` line, then kill.
- **Nothing is printed after a kill**: the supervisor itself isn't running (check `jobs`), so nobody restarts the writer. Start step 4 again.
- **Two writers after step 3**: you didn't stop the old one. Run `sudo slay step4_supervisor` and `sudo slay step2_shm`, then start this step again.
- **`FAIL` on a restart**: in a VM the host may have paused the guest for a moment. Run it a few times; if it keeps failing, check that nothing else at priority 50 or above is using the CPU.

> aside positive
> **Try it:** ask the child to stop politely instead: `sudo slay -s TERM step2_shm`. What does the supervisor report? Should a supervisor restart a process that was asked to stop? (On the Beat's does, because nothing should stop the safety path.)

**What we saw**

```text
$ sudo slay -s TERM step2_shm
child killed by signal 15
started ./step2_shm, pid 917536, priority 50
restart 3 inside the 100 ms budget: pass
```

The writer doesn't handle `SIGTERM`, so it dies with signal 15, and `WIFSIGNALED()` reports it like any other kill. To stop everything: `sudo slay step4_supervisor`, then `sudo slay step2_shm`.

Clean up before step 5:

```sh
sudo slay step4_supervisor
sudo slay step2_shm
```

## Step 5: Priority inheritance saves the deadline
Duration: 10:00

**Goal: watch a priority-10 driver meet a priority-62 deadline under load, then watch it fail with one flag changed.**

This step is On the Beat's headline result in miniature. In the main project, the process that decides when to shock (`syncd`, priority 62) is not the one that owns the shock output. That is `therapyd`, a separate process at the default priority 10, the way device drivers usually run. `syncd` sends it each shock as a QNX message. So what stops a priority-40 job from delaying a priority-62 deadline through a priority-10 driver?

**Priority inheritance.** By default, a thread that receives a message runs at the *sender's* priority until it replies. The driver is lifted to 62 for exactly as long as it handles the shock.

Here the three parts are threads in one program. A driver thread at 10 and a load thread at 40 share CPU 1. A timer thread at 62 on CPU 0 sends a shock request every 200 ms, each with a 60 ms deadline, and prints pass or fail: did the driver act inside the window? The only difference between the two runs is one channel flag ([step5_inherit.c, line 77](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/docs/codelab/step5_inherit.c#L77) and [lines 96–98](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/docs/codelab/step5_inherit.c#L96-L98)):

```c
chid = ChannelCreate(fixed ? _NTO_CHF_FIXED_PRIORITY : 0u);   /* the whole experiment */
...
TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &to, NULL);  /* 60 ms */
MsgSend(coid, &t0, sizeof t0, &act, sizeof act);               /* driver replies with its act time */
```

`_NTO_CHF_FIXED_PRIORITY` tells the kernel: don't lift receivers on this channel. `TimerTimeout()` arms a timeout for the next blocking call, here the send and the wait for the reply. `ThreadCtl(_NTO_TCTL_RUNMASK)` pins each thread to its CPU ([lines 34–43](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/docs/codelab/step5_inherit.c#L34-L43)).

The program is already on the target from Step 0. Run it both ways:

```sh
sudo ./step5_inherit pi
sudo ./step5_inherit fixed
```

**Expected output**

```text
$ sudo ./step5_inherit pi
driver channel: default (priority inheritance)
shock 0: on time: the driver acted inside the 60 ms window
shock 1 (load on): on time: the driver acted inside the 60 ms window
shock 2 (load on): on time: the driver acted inside the 60 ms window
shock 3 (load on): on time: the driver acted inside the 60 ms window
shock 4 (load on): on time: the driver acted inside the 60 ms window
shock 5 (load on): on time: the driver acted inside the 60 ms window
$ sudo ./step5_inherit fixed
driver channel: _NTO_CHF_FIXED_PRIORITY (no inheritance)
shock 0: on time: the driver acted inside the 60 ms window
shock 1 (load on): no shock (Connection timed out); the timer thread stayed blocked until the load ended
shock 2: on time: the driver acted inside the 60 ms window
shock 3: on time: the driver acted inside the 60 ms window
shock 4: on time: the driver acted inside the 60 ms window
shock 5: on time: the driver acted inside the 60 ms window
```

What the numbers mean:

- **With inheritance, the load makes no difference.** The message lifts the driver to 62 while it handles the request, so it preempts the load and every shock lands inside the window. (A kernel trace of the full system shows a detail: after replying, the driver waits for the next message still at 62. A waiting thread uses no CPU, so it costs nothing. [Trace and details](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/results/20261209_qnx_inheritance_trace/README.md).)
- **Without it, the driver stays at 10 and the load owns its CPU.** The request sent under load got no shock. Worse, the priority-62 timer thread stayed stuck until the 2-second load ended, even though it had asked for a 60 ms timeout. Only one request was sent under load, because the timer thread was blocked for the rest of it.

> aside negative
> **Trap: `_NTO_CHF_FIXED_PRIORITY` turns a slow driver into a priority inversion.** A priority inversion is when a high-priority thread waits on a low-priority one, so a medium-priority job (here the load) decides when the high-priority work runs. In the full system, with this flag on the driver's channel, `syncd` (priority 62) sat blocked in its first `MsgSend()` for **the whole run**, and not one shock was delivered. On our QNX 8.0 VM, the 60 ms timeout did not release a send to a receiver that could not run. We have not found this documented, so treat it as observed ([DECISIONS D14](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/docs/DECISIONS.md)). The lesson: leave inheritance on for anything a high-priority thread calls, or give the server a priority above the load.

**The headline result: 438 vs 0.** The same comparison with the full system for 300 s, using record 201 (atrial fibrillation) and priority-40 load on every CPU: with inheritance on, **438 of 439 beats were shocked on the beat** (the one miss was the detector's, not a timing failure). With it off, **0 shocks**, and the timing thread was blocked until the load stopped ([results](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/results/20261208_qnx_therapy/README.md), measured in a VM). In the live system, `echo pi-off > /dev/beat/ctl` flips the same switch, and the dashboard has a button for it.

> aside positive
> **Checkpoint:** in `pi` mode every shock, loaded or not, prints `on time`. In `fixed` mode the first loaded shock prints `no shock (Connection timed out)` and says the timer thread stayed blocked until the load ended.

**If you see something else**

- **`setup failed (run with sudo): ...`**: the program couldn't set a thread's priority or CPU. On the stock image `qnxuser` is allowed to, but other images may need `sudo`.
- **`setup failed ...: Invalid argument`** after you edited the CPU numbers: `ThreadCtl(_NTO_TCTL_RUNMASK)` on the 8.0 quick-start image accepts one CPU (for example `0x2`) or all of them (`0xf`), but not a subset like `0x6`. We confirmed this on a fresh guest.
- **Running on a 1-CPU guest**: the program pins its threads to CPU 0 and CPU 1, so it needs at least 2 CPUs. `run_qemu.sh` boots 4 by default (`CPUS=4`).
- **`was released by its timeout`** instead of `stayed blocked until the load ended`: the request was sent just as the 2 s load was ending, so the driver got the CPU back before the program could tell the two apart. Run it again.

> aside positive
> **Try it: fix it without inheritance.** Keep the `fixed` channel, but in [step5_inherit.c, line 48](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/docs/codelab/step5_inherit.c#L48) change the driver's priority from 10 to 41, one above the load. Rebuild, copy, run `sudo ./step5_inherit fixed`. What happens, and why is inheritance still the better fix?

**What we saw**

```text
driver channel: _NTO_CHF_FIXED_PRIORITY (no inheritance)
shock 0: on time: the driver acted inside the 60 ms window
shock 1 (load on): on time: the driver acted inside the 60 ms window
shock 2 (load on): on time: the driver acted inside the 60 ms window
...
```

A driver at 41 beats the load at 40, so every shock lands. But now the driver *always* runs above 40, even when its requests are unimportant, and the fix breaks as soon as someone adds load at 42. With inheritance, the driver runs at the priority of whoever is asking, and only while it works for them.

## Recap
Duration: 2:00

| Step | QNX feature | Where On the Beat uses it |
|---|---|---|
| 1 | Timer pulses (`timer_create`, `SIGEV_PULSE_INIT`, `MsgReceivePulse`) | [`ecg_src.c`](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/targets/qnx/ecg_src.c) `main()`: the 360 Hz sample clock; [`supervisor.c`](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/targets/qnx/supervisor.c) `main()`: the priority-63 watchdog tick |
| 2 | Shared memory (`shm_open`, `mmap` with `PROT_READ`) | [`common.c`](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/targets/qnx/common.c) `otb_shm_map()`: the sample ring; [`ai_analyst.c`](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/targets/qnx/ai_analyst.c) maps it read-only |
| 3 | Resource manager (`resmgr_attach`, `iofunc_*`, `dispatch_*`) | [`vitalsd.c`](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/targets/qnx/vitalsd.c) `main()`: `/dev/beat/hr`, `sync`, `latency`, `ctl` and more |
| 4 | `posix_spawn` with priorities, `waitpid`, `ClockCycles` | [`supervisor.c`](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/targets/qnx/supervisor.c) `spawn_child()`: six processes, heartbeats, memory caps |
| 5 | Priority inheritance on `MsgSend`, `_NTO_CHF_FIXED_PRIORITY`, `TimerTimeout` | [`syncd.c`](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/targets/qnx/syncd.c) `th_fire()` sends each shock; [`therapyd.c`](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/targets/qnx/therapyd.c) `main()` serves both channels |

The full map of every QNX feature in the project, by file and function, is in [`docs/QNX_EVIDENCE.md`](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/docs/QNX_EVIDENCE.md).

## Glossary
Duration: 2:00

| Term | Meaning |
|---|---|
| **Channel** | A kernel object a thread receives messages on, made with `ChannelCreate()`. Other threads `ConnectAttach()` to it, then send. |
| **Pulse** | A tiny, non-blocking message: just a small code and a value. Timers, interrupts and other processes can send one. The receiving thread runs at the pulse's priority. |
| **Resource manager** | An ordinary process that owns a path (like `/dev/cl/latest`) and answers the `open`, `read` and `write` messages clients send to it. Most QNX drivers are resource managers. |
| **Priority inheritance** | A server thread that receives a message runs at the sender's priority until it replies. On by default for QNX channels. |
| **Priority inversion** | A high-priority thread waits for a low-priority one, so a medium-priority job decides when the high-priority work runs. |
| **RUNMASK** | A bitmask of the CPUs a thread may run on, set with `ThreadCtl(_NTO_TCTL_RUNMASK)`. Bit 0 is CPU 0. `on -R` sets it for a whole program. |
| **ClockCycles** | `ClockCycles()` reads a free-running cycle counter, the cheapest high-resolution timestamp on QNX. Divide by `SYSPAGE_ENTRY(qtime)->cycles_per_sec` to get seconds. |
| **FIFO / RR** | Scheduling policies. FIFO: a thread runs until it blocks or a higher priority wants the CPU. RR (round-robin): the same, but equal-priority threads take turns. |

## Where to go next
Duration: 1:00

In this project:

- [`targets/qnx/syncd.c`](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/targets/qnx/syncd.c): the shock timer. Step 1's deadline plus a heartbeat detector, plus a safety check that skips a shock rather than fire it late.
- [`targets/qnx/therapyd.c`](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/targets/qnx/therapyd.c): step 5's driver, with both channels side by side.
- [`targets/qnx/supervisor.c`](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/targets/qnx/supervisor.c): step 4 with heartbeats and the priority-63 tick.
- [`targets/qnx/vitalsd.c`](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/targets/qnx/vitalsd.c): step 3 with seven files.
- The [main README](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/README.md) runs the whole system (`bash image/demo.sh`): load, AI crash and hang, and the network stack killed mid-run. The [demo video](https://www.youtube.com/watch?v=um5H-KSN-co) shows it in under 3 minutes.

In the QNX 8.0 documentation (links checked 9 Dec 2026):

- [Getting Started with the QNX OS](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.getting_started/topic/about.html): the best long read on message passing, pulses and timers.
- [Writing a Resource Manager](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.resmgr/topic/about.html): everything step 3 skipped.
- [System Architecture: Interprocess Communication](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.sys_arch/topic/ipc.html) and [Priority inheritance and messages](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.sys_arch/topic/ipc_Priority_inheritance_messages.html).
- Library reference for the calls used here: [`ChannelCreate()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/channelcreate.html), [`MsgReceivePulse()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreceivepulse.html), [`timer_create()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timer_create.html), [`ClockPeriod()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/clockperiod.html), [`shm_open()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/s/shm_open.html), [`resmgr_attach()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/r/resmgr_attach.html), [`posix_spawn()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/posix_spawn.html), [`ClockCycles()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/clockcycles.html), [`TimerTimeout()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timertimeout.html), [`ThreadCtl()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/threadctl.html).
- Utilities: [`on`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/o/on.html), and [`mkqnximage`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/m/mkqnximage.html) to build your own QEMU image.
- The headers are the final word on every call: `grep -r ClockPeriod $QNX_TARGET/usr/include`.

The capture script that produced every output block is [`image/target/codelab_capture.sh`](https://github.com/jemimamanwana/onthebeat/blob/35845831da9c3ef9420728f83a45594d4e8dd418/image/target/codelab_capture.sh). The codelab and its code are Apache-2.0, like the rest of the project.
