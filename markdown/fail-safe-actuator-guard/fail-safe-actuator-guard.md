id: fail-safe-actuator-guard
title: Build a Fail-Safe Actuator Guard with QNX Message Passing
summary: Use QNX processes, message passing, pulses and the kernel's disconnect notification to build a guardian that cuts power to a heater within milliseconds when its controller crashes or freezes, then restarts the controller safely.
categories: Real-Time & Safety
tags: intermediate
platforms: QNX on VirtualBox
published: 2026-12-07
featured: false
status: published
authors: Natnael Negussie
feedback_link: https://github.com/qnx/codelabs/issues

# Build a Fail-Safe Actuator Guard with QNX Message Passing

## Overview
Duration: 3:00

Machines that heat, move or pump things must fail **safe**. If the software that drives a heater
crashes while the heater is on, something has to switch it off, quickly, even though the software
that was supposed to do that is dead.

In this codelab you build that "something": a small **guardian** process that owns a heater relay
and only lets it turn on while the controller is provably healthy. You will see the guardian react
to two kinds of failure:

- **Crash**: the controller process dies. The QNX kernel tells the guardian immediately.
- **Freeze**: the controller is still running but stuck. The guardian notices the missing
  heartbeats, kills it and cuts the heater.

A supervisor then starts a fresh controller, and the heater stays off until the new controller has
proven itself with 10 healthy heartbeats.

This is the core pattern of [Muqet](https://github.com/Natiitank/muqet), a fail-safe neonatal
incubator brain built on QNX OS 8.0. Here it is boiled down to one file of about 250 lines.

### What you'll learn

- Splitting a system into **isolated processes**, so a crash in one can't corrupt another
- **Synchronous message passing**: `name_attach`, `name_open`, `MsgSend`, `MsgReceive`, `MsgReply`
- **Pulses** for one-way notifications, and **timer pulses** for a drift-free 100 ms loop
- Using the kernel's **`_PULSE_CODE_DISCONNECT`** to detect a dead client instantly
- **Heartbeats** to detect a frozen process
- **`SCHED_FIFO` priorities** so the guardian always runs first
- Restarting a process with **`posix_spawn`**

### What you'll need

- A QNX Everywhere (non-commercial) license and **QNX SDP 8.0**
- **VS Code** with the **QNX Toolkit** extension
- A QNX x86_64 target running in **VirtualBox**, created by the QNX Toolkit (`mkqnximage`)
- Basic C or C++

No extra hardware is needed. The "heater" is a variable, and you can wire it to a real relay later.

## The design
Duration: 4:00

```
             posix_spawn                     posix_spawn
 supervisor ─────────────► guardian (prio 25)  ◄───────── supervisor restarts
     │                     owns the heater relay            the worker if it dies
     │ posix_spawn            ▲        ▲
     ▼                        │        │ _PULSE_CODE_DISCONNECT
  worker (prio 20) ───────────┘        │ (sent by the kernel when the
     MsgSend: "heater 60 %"            │  worker's connection disappears)
     MsgSendPulse: heartbeat (pid)  ───┘
```

Three roles live in one executable, chosen by a command-line argument:

| Role | Priority | Job |
|---|---|---|
| **guardian** | 25 (highest) | Server. Owns the relay. Grants heater requests only while the worker is healthy. |
| **worker** | 20 | Client. Every 100 ms: asks for 60 % heat (`MsgSend`) and sends a heartbeat pulse. Can be told to crash or hang. |
| **supervisor** | normal | Starts both, and restarts the worker whenever it exits. |

The key idea: **the worker asks, the guardian decides.** The worker never touches the relay. Even a
worker with a bug can only ask, and the guardian answers "0 %" whenever it doesn't trust it.

## Create the project
Duration: 5:00

1. In VS Code, open the **QNX** panel and choose **Create new QNX Project**. Pick a **C++**,
   **executable**, **Makefile** project and name it `guardian`. The QNX Toolkit uploads the
   program to `/tmp/<project name>` on the target, so it will run as `/tmp/guardian`.
2. Replace the generated source file with `guardian.cpp` from this codelab (full listing in the
   last step, or download it from the
   [Muqet repository](https://github.com/Natiitank/muqet/tree/main/codelab)).
3. Make sure your VirtualBox target is running: in the **QNX Targets** view, hover over your VM and
   press **Run VM** (▷).

The default QNX project Makefile compiles every `.cpp` file in the folder into one executable, so
there is nothing else to configure.

## Step 1: The guardian becomes a server
Duration: 6:00

A QNX server creates a **channel** and gives it a name that clients can look up. `name_attach`
does both:

```cpp
set_priority(kPrioGuardian);                       // SCHED_FIFO 25: we always run first
name_attach_t* att = name_attach(nullptr, kGuardianName, 0);
if (!att) { perror("name_attach"); return 1; }
if (!start_ticker(att->chid, kPrioGuardian)) { perror("timer"); return 1; }
```

The guardian then sits in a single `MsgReceive` loop. Everything arrives on the same channel:
messages from clients, and pulses from the kernel and the timer.

```cpp
union {
    struct _pulse pulse;
    uint16_t type;
    HeaterRequest req;
} msg;

for (;;) {
    int rcvid = MsgReceive(att->chid, &msg, sizeof(msg), nullptr);
    if (rcvid > 0) {         // a message: the sender is blocked until we MsgReply
        ...
    } else {                 // rcvid == 0: a pulse (one-way, nobody is waiting)
        ...
    }
}
```

`rcvid > 0` means a **message**. The sender is now blocked in `MsgSend` until we reply. That's what
makes QNX message passing synchronous and easy to reason about.

Handling a heater request is one line of policy:

```cpp
} else if (msg.type == MSG_SET_HEATER) {
    HeaterReply rep{};
    rep.applied = allowed ? msg.req.percent : 0;   // the guardian has the last word
    relay = rep.applied;
    MsgReply(rcvid, EOK, &rep, sizeof(rep));
}
```

Positive
: When a client calls `name_open`, the first message it sends is an `_IO_CONNECT`. Reply `EOK`
to it, or `name_open` will fail.

## Step 2: A drift-free 100 ms loop with timer pulses
Duration: 5:00

Instead of `sleep()` in a loop, which drifts and can't be interrupted by other events, ask the
kernel to deliver a **pulse** to your channel at a fixed period:

```cpp
static bool start_ticker(int chid, int prio) {
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, prio, PULSE_TICK, 0);   // "send me PULSE_TICK"
    timer_t timer;
    timer_create(CLOCK_MONOTONIC, &ev, &timer);
    itimerspec its{};
    its.it_value.tv_nsec = kPeriodNs;                   // first tick after 100 ms
    its.it_interval.tv_nsec = kPeriodNs;                // then every 100 ms
    return timer_settime(timer, 0, &its, nullptr) == 0;
}
```

The guardian now wakes up for **three** reasons on one channel: client messages, heartbeat pulses
and its own 100 ms tick. No threads, no polling.

## Step 3: The worker as a client
Duration: 5:00

The worker looks the guardian up by name, then runs its own timer loop:

```cpp
int coid = name_open(kGuardianName, 0);      // retry until the guardian is up
...
HeaterRequest req{MSG_SET_HEATER, 0, 60};    // "please, 60 % heat"
HeaterReply rep{};
MsgSend(coid, &req, sizeof(req), &rep, sizeof(rep));
MsgSendPulse(coid, kPrioWorker, PULSE_HEARTBEAT, getpid());   // "I'm alive, my pid is ..."
```

Two things happen every cycle:

- **`MsgSend`**: a request that waits for the guardian's decision. The reply says how much heat was
  really applied.
- **`MsgSendPulse`**: a heartbeat that doesn't wait. It carries the worker's **pid** in the pulse
  value, so the guardian knows which process to kill if it ever freezes.

## Step 4: Detect a crash instantly
Duration: 5:00

When a process dies, for any reason (a crash, `abort()`, `kill -9`), the QNX kernel tears down its
connections. A server that created its name with `name_attach` then receives a
**`_PULSE_CODE_DISCONNECT`** pulse identifying the dead connection (`scoid`).

The guardian remembers which connection belongs to the current worker, using the heartbeat's
`scoid`:

```cpp
case PULSE_HEARTBEAT:
    if (msg.pulse.scoid != worker_scoid) {       // a new worker
        worker_scoid = msg.pulse.scoid;
        beats = 0;
    }
    worker_pid = msg.pulse.value.sival_int;
    last_beat = now_s();
    if (++beats == 10 && !allowed) {
        allowed = true;                          // proven healthy: heat may flow
        printf("... verified (10 beats): heater ALLOWED\n");
    }
    break;
```

and cuts the heater the moment that connection disappears:

```cpp
case _PULSE_CODE_DISCONNECT:
    ConnectDetach(msg.pulse.scoid);              // free the server-side connection
    if (msg.pulse.scoid == worker_scoid) {
        printf("... kernel: worker is GONE -> heater relay OFF\n");
        worker_scoid = -1;
        allowed = false;
        relay = 0;
    }
    break;
```

No polling and no guessing: the kernel itself is the witness.

Negative
: Only react to the disconnect of the **worker's** connection. Other clients (a logger, a
dashboard) may come and go without being a safety problem. Tracking `scoid` makes that distinction.

## Step 5: Detect a freeze with heartbeats
Duration: 4:00

A frozen process is the nastier failure: it's still alive, so no disconnect pulse ever arrives. The
heartbeat catches it. On every 100 ms tick, the guardian checks how old the last heartbeat is:

```cpp
case PULSE_TICK:
    if (allowed && now_s() - last_beat > 0.5) {   // alive but silent: frozen
        printf("... no heartbeat for 500 ms -> heater relay OFF, killing pid %d\n", worker_pid);
        allowed = false;
        relay = 0;
        kill(worker_pid, SIGKILL);                // let the supervisor restart it
    }
    break;
```

Killing the frozen worker turns a "hang" into a "crash", and the system already knows how to
recover from that: a disconnect pulse follows, and the supervisor restarts it.

Because the guardian runs at **priority 25** with `SCHED_FIFO`, a worker spinning in a busy loop at
priority 20 can't starve it. The guardian's tick always runs on time.

## Step 6: Restart with posix_spawn
Duration: 4:00

The supervisor starts the other two roles as separate processes from the same executable, and
restarts the worker whenever it exits:

```cpp
pid_t spawn_role(const char* self, const char* role, const char* fault) {
    char* argv[] = {(char*)self, (char*)role, (char*)fault, nullptr};
    pid_t pid;
    if (posix_spawn(&pid, self, nullptr, nullptr, argv, environ) != 0) return -1;
    return pid;
}
...
if (waitpid(worker, &status, WNOHANG) == worker) {        // the worker died
    printf("[SUPER]  worker exited -> starting a fresh one\n");
    worker = spawn_role(argv[0], "worker", "none");       // the fresh copy has no bug
}
```

The new worker gets a **new connection** (new `scoid`), so the guardian starts counting heartbeats
from zero. Heat is allowed again only after **10 healthy beats** (1 second). A controller that
crashes again right away never gets the heater back.

## Run it: crash
Duration: 4:00

Build and run with **Run as QNX Application**. With no argument, the worker crashes 5 seconds after
it starts. This is real output from a QNX 8.0 VirtualBox target (your pids and timings will differ slightly).
The guardian and the worker each count time from their own start, so their clocks are a few hundred
milliseconds apart:

```console
[GUARD]  running at priority 25, heater relay OFF
[SUPER]  guardian pid 712725, worker pid 712727
[WORKER] pid 712727 started (fault: crash)
[WORKER]  0.1s heater asked 60%, got 0%
[GUARD]    1.3s worker pid 712727 verified (10 beats): heater ALLOWED
[WORKER]  1.1s heater asked 60%, got 60%
[WORKER]  2.1s heater asked 60%, got 60%
[WORKER]  3.1s heater asked 60%, got 60%
[WORKER]  4.1s heater asked 60%, got 60%
[WORKER] simulated bug: crashing now
[GUARD]    5.6s kernel: worker is GONE -> heater relay OFF (was 60%)
[SUPER]  worker exited -> starting a fresh one
[WORKER] pid 716823 started (fault: none)
[WORKER]  0.1s heater asked 60%, got 0%
[GUARD]    6.7s worker pid 716823 verified (10 beats): heater ALLOWED
[WORKER]  1.1s heater asked 60%, got 60%
...
[SUPER]  demo finished
```

Read it as a story:

1. The first worker asks for heat but **gets 0 %** until it has proven itself.
2. It crashes. Within milliseconds the kernel tells the guardian, and the **relay goes off**.
3. The supervisor starts a fresh worker. It also gets 0 % until **10 healthy beats** later.

## Run it: freeze
Duration: 3:00

Now make the worker hang instead. Run the program with the argument `hang`, either from a target
shell (`/tmp/guardian hang`) or by adding the argument to your launch configuration. You should see
something like:

```console
[WORKER] simulated bug: stuck in a loop
[GUARD]    5.9s no heartbeat for 500 ms -> heater relay OFF (was 60%), killing pid 2273311
[GUARD]    5.9s kernel: worker is GONE -> heater relay OFF (was 0%)
[SUPER]  worker exited -> starting a fresh one
[WORKER] pid 2273317 started (fault: none)
[GUARD]    7.0s worker pid 2273317 verified (10 beats): heater ALLOWED
```

The heartbeat timeout catches the freeze within 500 ms. The kill converts it into a crash, and the
same recovery path takes over.

Positive
: Try changing the timeout from 500 ms to 200 ms, or the number of verification beats from 10 to
3, and watch how the timing changes. In a real product these numbers come from the physics: how
long can the heater stay on, unsupervised, before it becomes dangerous?

## Going further
Duration: 3:00

You now have the backbone of a fail-safe controller. Ideas to extend it:

- **Drive real hardware.** Put the relay behind a GPIO, or behind a microcontroller that has its
  own watchdog. Muqet uses an ESP32 that also switches the heater off if QNX goes quiet for
  1.5 seconds: a third, independent safety layer.
- **Let the guardian read the sensors itself**, so it can also stop an overheating system even when
  the controller's math is wrong. Muqet's safety monitor reads the temperatures directly and has a
  latched over-temperature trip that only a nurse can reset.
- **Add a low-priority "smart" process.** Muqet runs a learning advisor at priority 10 that predicts
  how long a baby stays warm during a power cut. It can never touch the heater, and it can never
  delay the safety process.

See the full project: [github.com/Natiitank/muqet](https://github.com/Natiitank/muqet).

## Full source: guardian.cpp
Duration: 1:00

The complete file is available as
[codelab/guardian.cpp](https://github.com/Natiitank/muqet/blob/main/codelab/guardian.cpp) in the
Muqet repository. It builds with the default QNX Toolkit Makefile and needs no extra libraries.

### What you learned

- Isolated **processes** contain failures.
- **`MsgSend`/`MsgReceive`/`MsgReply`** give you synchronous, easy-to-reason-about requests.
- **Pulses** carry one-way events: timer ticks, heartbeats and kernel notifications.
- **`_PULSE_CODE_DISCONNECT`** tells a server the moment a client dies.
- **Heartbeats + `kill`** turn a silent freeze into a recoverable crash.
- **`SCHED_FIFO` priorities** keep the guardian on time, whatever the other processes do.
- **Verification before re-enabling** stops a crash loop from flapping the heater on and off.
