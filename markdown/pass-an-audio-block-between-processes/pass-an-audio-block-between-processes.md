id: pass-an-audio-block-between-processes
title: Pass an Audio Block Between Processes Every 1.33 ms, and Keep Playing When One Dies
summary: Hand 64-sample audio blocks from a real-time supervisor to a worker process with QNX message passing, catch the worker's death with a disconnect pulse, keep a hung worker from starving anything with sporadic scheduling, and raise the system tick so a 1.33 ms period is actually 1.33 ms.
categories: Real-Time, Audio
tags: intermediate
platforms: QEMU
published: 2026-12-09
featured: false
status: published
authors: RaYYeR220
feedback_link: https://github.com/qnx/codelabs/issues

# Pass an Audio Block Between Processes Every 1.33 ms, and Keep Playing When One Dies

## Overview
Duration: 3:00

Audio is the most audible real-time workload there is: at 48 kHz with 64-sample blocks, a new block is due every **1.33 ms**, and a late block is a click. In this codelab you split an audio pipeline into two processes, a **spine** that owns the deadline and a **worker** that does the processing, and make the pair survive the worker dying, hanging, or running late.

You will build two small programs, `bp-spine` and `bp-cell`, and use four QNX features along the way:

- **Send / receive / reply message passing**: the worker *asks* for work by sending a message and stays reply-blocked; the spine's *reply* is the next block.
- **Disconnect pulses** (`_NTO_CHF_DISCONNECT`): the spine learns the moment the worker's process is gone.
- **`SCHED_SPORADIC`**: a worker that spins forever is limited to a CPU budget per period, so it cannot starve the rest of the system.
- **The system tick** (`procnto -C`): timers are rounded to the tick, and the default 1 ms tick is coarser than a 1.33 ms period.

These are the same mechanisms the [Stompcell](https://github.com/RaYYeR220/stompcell) neural guitar amp uses to run five effects as five processes.

### What you'll need

- A free QNX Everywhere licence and QNX SDP 8.0 ([Get a non-commercial QNX licence](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/#0))
- A QNX 8.0 target: the QEMU image from `mkqnximage` (the outputs below come from x86_64 under KVM). The programs are plain QNX C and should also build for a Raspberry Pi 5 Quick Start image, but that was not tested here
- `ssh` access to the target as root

### What you'll learn

- How a reply can carry the next unit of work, and why that makes "is the worker ready?" free to answer
- How to put a deadline on `MsgReceive` with `TimerTimeout`
- How to detect a dead client without polling
- How sporadic scheduling contains a runaway thread
- How to check and change the timer granularity of your target

## Get the code and build it
Duration: 5:00

The two programs and a shared header are in the Stompcell repository under `codelab/blockpass`:

```bash
git clone https://github.com/RaYYeR220/stompcell.git
cd stompcell/codelab/blockpass
source ~/qnx800/qnxsdp-env.sh
qcc -Vgcc_ntox86_64 -O2 -Wall -o bp-spine spine.c -lm
qcc -Vgcc_ntox86_64 -O2 -Wall -o bp-cell cell.c
```

For an AArch64 target such as a Raspberry Pi 5, use `-Vgcc_ntoaarch64le` instead (untested here).

Copy both to the target:

```bash
scp bp-spine bp-cell root@<target>:/tmp/
```

The header fixes the protocol. The worker sends a `bp_msg` (its result for the previous block, or `BP_READY` the first time); the spine replies with a `bp_block` (the next block):

```c
#define BP_BLOCK 64              /* samples per block */
#define BP_PERIOD_NS 1333333ull  /* 64 samples at 48 kHz */

typedef struct { uint32_t type; uint32_t pad; uint64_t seq; float samples[BP_BLOCK]; } bp_msg;   /* worker -> spine */
typedef struct { uint64_t seq; float samples[BP_BLOCK]; } bp_block;                           /* spine -> worker */
```

## The hand-over: a reply is the next block
Duration: 8:00

Look at the worker's loop in `cell.c`. It never waits for a "go" signal: it *sends*, and the send blocks until the spine replies.

```c
int coid = name_open(BP_NAME, 0);
bp_msg msg = {.type = BP_READY};
for (;;) {
  MsgSend(coid, &msg, sizeof(msg), &b, sizeof(b));    /* reply-blocked until the next block */
  for (int i = 0; i < BP_BLOCK; i++) msg.samples[i] = 0.8f * b.samples[i];   /* the "effect" */
  msg.type = BP_DONE;
  msg.seq = b.seq;
}
```

The spine keeps the receive id of the last message it got from the worker. Holding a receive id means *the worker is idle and waiting*; replying to it hands over the block:

```c
if (waiting) {                                 /* the worker is reply-blocked on us */
  MsgReply(waiting, EOK, &b, sizeof(b));       /* this reply is block n */
  waiting = 0;
}
```

Then the spine waits for the answer, but never past its deadline. `TimerTimeout` arms a timeout for the next kernel call that blocks in RECEIVE state:

```c
uint64_t left = start + deadline_ns - now_ns();
TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &left, NULL);
rcvid_t r = MsgReceive(chid, &in, sizeof(in), &info);   /* -1 with ETIMEDOUT at the deadline */
```

If the answer does not come in time, the spine plays the block itself (here: the dry input). A worker that is still busy with an old block simply has no pending receive id, so it cannot hold up the next one.

Run it. Start the spine, then the worker in a second shell:

```bash
# shell 1 on the target
/tmp/bp-spine 300          # deadline: 300 us after each block starts
# shell 2
/tmp/bp-cell
```

The spine prints one line a second (750 blocks):

```
served    0  carried  750  late   0  deaths 0  worst round trip    0 us  wake-up median  262 us, worst  5230 us
served    0  carried  750  late   0  deaths 0  worst round trip    0 us  wake-up median  249 us, worst  4125 us
served  726  carried   24  late   2  deaths 0  worst round trip  442 us  wake-up median  222 us, worst  8662 us
served  750  carried    0  late   0  deaths 0  worst round trip  239 us  wake-up median  208 us, worst   571 us
served  750  carried    0  late   0  deaths 0  worst round trip  275 us  wake-up median  206 us, worst   411 us
```

`served` counts blocks the worker answered in time, `carried` the blocks the spine played itself, `late` the blocks it handed over but had to carry because the answer missed the deadline. Before the worker starts, every block is carried; once it connects, the worker serves them. The wake-up columns come back in the last step.

These outputs come from QNX 8.0 in QEMU with KVM on a Windows desktop (WSL2), so the virtual CPUs are sometimes descheduled for a few milliseconds: that is where the occasional multi-millisecond worst case comes from. Your numbers on a board or a quiet Linux host will be steadier.

### Same core, direct switch

Pin both processes to one core and watch the worst round trip. With both on one core, `MsgReply` makes the worker ready and, as soon as the spine blocks in `MsgReceive`, the kernel switches straight to it: no cross-core wake-up on the path.

```bash
on -C 1 /tmp/bp-spine 300     # `on -C` sets the runmask (core 1)
on -C 1 /tmp/bp-cell
```

```
served    0  carried  750  late   0  deaths 0  worst round trip    0 us  wake-up median  156 us, worst  1983 us
served  738  carried   12  late   0  deaths 0  worst round trip  136 us  wake-up median  161 us, worst  3065 us
served  750  carried    0  late   0  deaths 0  worst round trip  112 us  wake-up median  153 us, worst   305 us
served  750  carried    0  late   0  deaths 0  worst round trip  147 us  wake-up median  164 us, worst   544 us
served  750  carried    0  late   0  deaths 0  worst round trip  168 us  wake-up median  162 us, worst   373 us
```

The worst round trip in a steady second drops from 239–442 µs to 112–168 µs. In a virtual machine the gain is larger than on bare metal, because waking another virtual CPU goes through the host.

## A dead worker is a pulse, not a timeout
Duration: 6:00

The spine created its channel with `_NTO_CHF_DISCONNECT`:

```c
int chid = ChannelCreate(_NTO_CHF_DISCONNECT | _NTO_CHF_FIXED_PRIORITY);
```

When the last connection from a client process to the channel goes away (for example because the process died), the kernel sends the channel a `_PULSE_CODE_DISCONNECT` pulse. On QNX 8 the server connection id is in the pulse's `scoid` field:

```c
if (r == 0 && in.pulse.code == _PULSE_CODE_DISCONNECT) {
  if (in.pulse.scoid == worker_scoid) deaths++;
  ConnectDetach(in.pulse.scoid);    /* release the server connection */
}
```

`_NTO_CHF_FIXED_PRIORITY` matters too: without it, a server thread that receives a message runs at the *sender's* priority. The spine runs at 60 and the worker at 50; with a fixed-priority channel the spine never drops to 50 just because it received the worker's result.

Kill the worker while the spine runs:

```bash
slay -s KILL bp-cell
```

```
served  750  carried    0  late   0  deaths 0  worst round trip  491 us  wake-up median  151 us, worst   392 us
served    6  carried  744  late   0  deaths 1  worst round trip   44 us  wake-up median  163 us, worst  2761 us
served    0  carried  750  late   0  deaths 1  worst round trip    0 us  wake-up median  162 us, worst   399 us
served  716  carried   34  late   0  deaths 1  worst round trip  131 us  wake-up median  157 us, worst   536 us
served  750  carried    0  late   0  deaths 1  worst round trip  108 us  wake-up median  162 us, worst   582 us
```

Every block after the kill is carried by the spine, and `deaths` tells you the worker is gone, not merely late: the disconnect pulse arrived in the same second. Start the worker again (`on -C 1 /tmp/bp-cell &`) and it is served again from the next block.

## A hung worker gets a budget
Duration: 6:00

A worker stuck in an infinite loop at `SCHED_FIFO` priority 50 owns its core until something preempts it. Anything else at priority 50 or below on that core stops. To see it, put a "canary" on the same core at priority 40 that prints the time once a second, then start a worker that hangs after 2,000 blocks (about 2.7 s):

```bash
on -C 1 /tmp/bp-spine 300 > spine.txt &
on -C 1 -p 40 sh -c 'while :; do echo "canary $(date +%T)"; sleep 1; done' &
on -C 1 /tmp/bp-cell --hang-after 2000 &
sleep 6; slay -s KILL bp-cell
```

The worker printed `worker: hanging now` and was killed at 00:11:09. The canary:

```
canary 00:11:02
canary 00:11:03
canary 00:11:04
canary 00:11:05
canary 00:11:09
canary 00:11:10
```

and the spine, while the worker hung:

```
served  497  carried  253  late   5  deaths 0  worst round trip  257 us  wake-up median  170 us, worst  8501 us
served    0  carried  750  late   0  deaths 0  worst round trip    0 us  wake-up median  180 us, worst 10114 us
served    0  carried  750  late   0  deaths 0  worst round trip    0 us  wake-up median  154 us, worst 10109 us
served    0  carried  750  late   0  deaths 1  worst round trip    0 us  wake-up median  156 us, worst   715 us
```

The spine, at priority 60, keeps every block playing: once the worker stops answering, each block is carried. The canary is not so lucky: it falls silent from the moment the worker hangs until the worker is killed.

Now give the worker a sporadic budget instead. `SCHED_SPORADIC` runs the thread at its normal priority for at most `sched_ss_init_budget` per `sched_ss_repl_period`, then drops it to `sched_ss_low_priority` until the budget is replenished:

```c
sp.sched_priority = 50;
sp.sched_ss_low_priority = 5;
sp.sched_ss_max_repl = 8;
sp.sched_ss_repl_period.tv_nsec = 1333333;          /* one block period */
sp.sched_ss_init_budget.tv_nsec = budget_us * 1000;
pthread_setschedparam(pthread_self(), SCHED_SPORADIC, &sp);
```

Run the same experiment with a 250 µs budget per block period:

```bash
on -C 1 /tmp/bp-cell --hang-after 2000 --sporadic 250 &
```

This time the worker hung at about 00:11:16 and was killed at 00:11:19, and the canary never missed a beat:

```
canary 00:11:15
canary 00:11:16
canary 00:11:17
canary 00:11:18
canary 00:11:19
canary 00:11:20
```

The spine keeps every block playing either way (it never waits past its deadline). What the budget buys you is everything else: the canary keeps its once-a-second beat while the hung worker spends most of each period at priority 5, waiting to be killed and restarted.

## Is 1.33 ms really 1.33 ms?
Duration: 6:00

Timers on QNX are rounded to the system tick unless they are high-resolution. Print your target's tick:

```bash
cat /proc/config | grep clock_freq
```

The default is `clock_freq:1000`, a 1 ms tick. A 1.33 ms period then wakes on 1 ms boundaries: late by about 0.33, 0.67 and 1.0 ms in turn. The spine already asks for zero timer tolerance (`procmgr_timer_tolerance`), but on a target whose timer hardware gives no high-resolution timers that is not enough. `bp-spine` measures it: `wake-up` is how long after the block's start time `clock_nanosleep` actually returned, as the median and the worst of each second. On the default tick, pinned as before:

```
clock_freq:1000
served  750  carried    0  late   0  deaths 0  worst round trip  143 us  wake-up median  744 us, worst  2581 us
served  750  carried    0  late   0  deaths 0  worst round trip   92 us  wake-up median  748 us, worst  1275 us
served  750  carried    0  late   0  deaths 0  worst round trip  101 us  wake-up median  741 us, worst  1219 us
served  750  carried    0  late   0  deaths 0  worst round trip   81 us  wake-up median  747 us, worst  1190 us
```

Every block starts about three quarters of a millisecond late, more than half of its 1.33 ms, and the worker's deadline is counted from that late start.

Raise the tick in the image's buildfile and rebuild the IFS. With `mkqnximage` the generated buildfile is `output/build/ifs.build`:

```bash
sed -i 's/procnto-smp-instr -mr/procnto-smp-instr -C 10000 -mr/' output/build/ifs.build
mkifs -o output output/build/ifs.build output/ifs.bin
```

`-C 10000` asks for a 10 kHz tick (100 µs). Boot the new image and run the same thing again:

```
clock_freq:10000
served  750  carried    0  late   0  deaths 0  worst round trip  157 us  wake-up median  142 us, worst   414 us
served  750  carried    0  late   0  deaths 0  worst round trip  422 us  wake-up median  143 us, worst   515 us
served  750  carried    0  late   0  deaths 0  worst round trip  115 us  wake-up median  137 us, worst   370 us
served  750  carried    0  late   0  deaths 0  worst round trip  263 us  wake-up median  135 us, worst   295 us
```

The median wake-up drops from about 745 µs to about 140 µs, and the worst case from over a millisecond to a few hundred microseconds. A faster tick costs a little CPU in clock interrupts; measure it on your target before you pick a rate.

## What you built
Duration: 1:00

- A worker that asks for work by sending, so "is it ready?" is simply "do I hold its receive id?"
- A deadline on every block with `TimerTimeout`, and a fallback that plays when the deadline passes
- Death detection by disconnect pulse, with no polling
- A CPU budget per block for the worker with `SCHED_SPORADIC`
- A system tick that matches your period

Stompcell builds a five-effect neural guitar amp on exactly these pieces, with a warm copy of each effect in the spine, so a crashed amp is replaced by the same tone instead of a dry signal. See [the repository](https://github.com/RaYYeR220/stompcell).
