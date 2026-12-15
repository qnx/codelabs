id: qnx-composer-studio-scheduling
title: Learn QNX Scheduling, Message Passing and Security with QNX Composer Studio
summary: Build small QNX 8.0 systems visually, predict their timing, read the generated C or C++, then run, tune and secure them on QNX 8.0 in QEMU.
categories: Getting Started, Developer Tools
tags: beginner
platforms: QEMU
published: 2026-12-15
featured: false
status: published
authors: Ahmed Haggag
feedback_link: https://github.com/Ahmed-Haggag-2016/qnx-composer-studio/issues

# Learn QNX Scheduling, Message Passing and Security with QNX Composer Studio

## Overview
Duration: 2:00

You'll build small QNX systems in a visual tool, predict their timing with a simulator and a response-time analysis, read the C or C++ it generates, and run it on QNX 8.0 to check. Each step changes one thing and shows its effect: timers and pulses, priorities, message passing and priority inheritance, runmasks, mutex protocols, live tuning, and an enforced security policy.

### What you'll need

- A QNX Everywhere license and QNX SDP 8.0 installed at `~/qnx800`
- A Linux PC with KVM, QEMU (`qemu-system-x86_64`), Python 3 and a browser
- Basic C or C++; no QNX experience needed

### What you'll learn

- How QNX timers deliver pulses, and how priorities decide who runs
- How `MsgSend` blocking and priority inheritance avoid priority inversion
- How runmasks, mutex protocols and the security policy change a running system
- How to prove a deadline before you build, and confirm it on the real kernel

## Step 0: Start the Studio and QNX
Duration: 8:00

```bash
git clone https://github.com/Ahmed-Haggag-2016/qnx-composer-studio.git && cd qnx-composer-studio
scripts/install_desktop.sh      # optional: adds it to your applications menu
scripts/start.sh --app          # its own window (or scripts/start.sh for your browser)
```

The first run builds a QNX 8.0 image with `mkqnximage` (about a minute), boots it headless in QEMU, and opens <http://127.0.0.1:8080>. You should see three columns: **Configure** on the left, **Simulator** in the middle, **Generated code** on the right, and the pill **QNX: not running** at the top.

To check that QNX is up:

```bash
. scripts/vm_env.sh && vm_ssh uname -a      # QNX qcs 8.0.0 ... x86pc x86_64
```

---

## Step 1: A periodic task
Duration: 6:00

Choose **Examples… → 1 · Hello, periodic task**.

In **Generated code**, open `sensor.cpp` and find step 5 of `main()`:

```cpp
SIGEV_PULSE_INIT(&ev, self, 30, qcs::kPulseTick, 0);
timer_create(CLOCK_MONOTONIC, &ev, &tid);
```

QNX timers don't call your code. They send a **pulse** to a channel, and the component's `MsgReceive()` loop wakes up at the priority the pulse carries (30).

Now change **work (µs)** for `sensor` from 1000 to 9000. The timeline updates at once, and the green bars get almost as long as the period. Set it to 11000. The checker reports `overload` (more work than period), and **Run on QNX** is disabled until you fix it. Set it back to 1000.

Press **▶ Run on QNX**. The QNX tab shows the four steps: generate, `q++` build, copy, start. In the simulator table, the blue column is measured on QNX.

---

## Step 2: Priorities
Duration: 6:00

Load **5 · Rate-monotonic priorities**. Three tasks share CPU0. The fastest one (2 ms) has the *lowest* priority.

The table shows `fast` missing deadlines, and the timeline shows it waiting (amber) while `slow` runs. The **Checks** tab explains the rule: *give shorter periods higher priorities*.

Fix it: give `fast` priority 30 and `slow` priority 10. All misses disappear. Press **Run on QNX** to confirm on the real kernel.

---

## Step 3: Message passing and priority inheritance
Duration: 9:00

Load **3 · Priority inversion**:
- `controller` (priority 50) asks `driver` for something every 10 ms with `MsgSend`. It blocks until `driver` replies.
- `driver` runs at priority 5, and its channel has **priority inheritance off**.
- `media` keeps both CPUs busy at priority 10.

The simulator shows `controller` red (blocked in MsgSend) for the whole window, and the table says it never finishes a period. Open `driver.cpp`:

```cpp
int chid = ChannelCreate(_NTO_CHF_DISCONNECT | _NTO_CHF_UNBLOCK | _NTO_CHF_FIXED_PRIORITY);
```

`_NTO_CHF_FIXED_PRIORITY` means the driver keeps its own priority (5) while serving, so `media` at 10 always wins. That's a **priority inversion**: a medium-priority task blocks a high-priority one through a low-priority one.

Press **Run on QNX**, then open the **QNX (live)** tab. The thread table shows `controller` blocked in `SEND` or `REPLY` (depending on whether the driver got its message before the load started) and `driver` `READY` at priority 5, never getting a CPU to finish. The **Measured on QNX** table says `sending → driver` with the time it has been waiting.

Now tick **priority inherit.** for `driver`. The flag disappears from `driver.cpp`, and the simulator shows `controller` finishing every period. Run on QNX again. The thread table now shows `driver` running at 50 while it serves `controller`.

---

## Step 4: CPU partitioning
Duration: 5:00

Load **4 · CPU partitioning**. `loop` and the `batch` load have the same priority (10) and are both pinned to CPU1, so they take turns in 4 ms round-robin slices. Look at `loop`'s worst response.

Untick CPU **1** for `loop` and tick **0**. Its waiting time disappears. In `loop.cpp`:

```cpp
ThreadCtl(_NTO_TCTL_RUNMASK, reinterpret_cast<void *>(0x1u));
```

Or press **🪄 Fix it for me** above the table: it finds the same move (loop → CPU0) and shows the bound before and after. **Preview**, then **Apply**; **Undo** takes it back.

Run on QNX to compare. (Here the simulator is more pessimistic than QNX about how often round-robin sharing misses a deadline. See the README's comparison table.)

---

**See it live:** with the system running, open **Runtime (live)** in the middle column. In the *Message passing* layer, the controller → driver arrow is red and labelled BLOCKED; in *Threads*, `driver` runs at `50 ⇡ from 5` once inheritance is on, because it inherited the controller's priority. The *Hardware* layer shows both CPUs at 100% from the media load.

---

## Step 5: A deadlock
Duration: 3:00

Load **7 · Deadlock**. `alpha` and `beta` each send to the other with `MsgSend`. The checker reports `deadlock: alpha → beta → alpha` before you build anything, and the timeline shows both blocked.

In `beta`'s **sends**, change **MsgSend** to **pulse**. A pulse never waits, so the cycle is gone.

---

## Step 5b: Mutexes and their protocols
Duration: 5:00

Load **8 · Mutex priority inversion**. `control` (priority 50) and `logger` (priority 5) both lock the mutex `bus`, and a media decoder load at priority 15 shares CPU0. Under **Mutexes** at the top of Configure, `bus` uses **PRIO_NONE**: in the timeline, `control` sits red (blocked on the mutex) for almost 7 ms while the decoder runs instead of `logger`, and it misses its 5 ms deadline. The Checks tab explains why.

Switch `bus` to **PRIO_INHERIT**. `logger` now runs at 50 while `control` waits, so the wait shrinks to `logger`'s 2 ms hold time and the misses stop. Then try **PRIO_PROTECT** with ceiling 50: `logger` runs at 50 as soon as it locks, so `control` never waits for the mutex at all, only for the CPU. Each time, `control.cpp` shows the call that changed:

```cpp
pthread_mutexattr_setpshared(&a, PTHREAD_PROCESS_SHARED);   // in qcs::shared_mutex()
pthread_mutexattr_setprotocol(&a, PTHREAD_PRIO_INHERIT);
```

Run all three on QNX: we measured 7.33 ms worst response with 3.4 misses/s, then 2.07 ms, then 1.50 ms. The QNX tab and the Runtime view show each lock's worst wait and hold time.

---

## Step 6: Add a component, write code by hand, and undo
Duration: 6:00

Load **2 · Client and server**. Press **+ New component** and type `Body Control` as its name. The code name becomes `body_control`, and nothing else changes while you type. Give it priority 15 and a 20 ms period, press **Preview** to see it in the timeline, then **Add to system**.

Select `filter`. In **custom C++ code**, the `on_message` box already sets `reply.value`. Add:

```cpp
if (msg.seq % 1000 == 0) comp.log(0, "served %u requests", msg.seq);
```

Under the box, the Studio compiles it with `q++` as you type: delete the `;` and you'll see `expected ';'… (at the end of this code)` on that line within a second. Put it back, then press **Save**: it appears in `filter.cpp`. Now edit `control.cpp` directly in the **Generated code** panel. For example, in `on_tick`:

```cpp
if (tick % 2000 == 0) comp.log(1, "hand-written line, tick %llu", (unsigned long long)tick);
```

The file is marked **✎ edited by hand**. Builds now use your version, and model changes no longer reach that file until you press **Revert to generated**. Run on QNX and look for both lines in **Component log**.

Press **↶** (Undo, Ctrl+Z) a few times, or open **History** and click an earlier step. The model, the generated code and the simulation all go back.

---

**Prefer C?** In the component form, set **language** to **C**: the file becomes `filter.c` (built with `qcc`), the custom code is converted (`reply->value = qcs_value();`), and the compile check uses the C compiler. Run it: nothing else changes.

---

## Step 6a: Calibrate the model from QNX
Duration: 3:00

Still in **2 · Client and server**, select `control` and type `qcs::busy_us(300);  // the real control law` into its `on_tick` box: code the model knows nothing about. **Save** and **Run on QNX**. After a few seconds the bar above the simulator table says **⚠ QNX uses more CPU than modelled: control**. Press **📏 Calibrate from QNX**: QNX measured about 470 µs of CPU per period (`CLOCK_THREAD_CPUTIME_ID`) against 150 µs configured, so `control` gets a *measured extra* of about 320 µs. The table shows what that does to the guaranteed bound. **Apply** it: the simulator and the analysis now use what your code really costs.

---

## Step 6b: Tune the running system live
Duration: 4:00

Load **6 · Vehicle ECU** and press **Run on QNX**. When the QNX pill says *running ecu*, tick **auto** next to **⚡ Apply live**.

Select `brake`, set **priority** to `8` and its **CPUs** to **1** only (where the infotainment load runs at priority 10), then **Save**. Within a second the QNX tab says `⚡ brake: cpus, priority applied live`, and the blue QNX columns show brake missing deadlines: about 80 per second in our runs, with no rebuild and no restart. The **guaranteed ≤** column turns red too. Set the priority back to `90` and **Save**: the misses stop.

What happened on QNX: `qcs_monitor` wrote the new settings into `/qcs_brake` and sent a pulse to brake's channel; brake's event loop called its generated `apply_tune()`, which you can read in `brake.cpp`:

```cpp
pthread_setschedparam(pthread_self(), t.policy, &sp);                   // priority, policy
ThreadCtl(_NTO_TCTL_RUNMASK, reinterpret_cast<void *>(mask));           // CPUs
timer_create(CLOCK_MONOTONIC, &ev, &tid);                               // new pulse priority
timer_settime(g_timer, 0, &its, nullptr);                               // and period
```

Priority, policy, CPUs, period, work, deadline, work per request and CPU load (priority and duty) change live. Anything structural (new components, sends, channels, inheritance, custom code) is listed as *needs Run on QNX*.

---

## Step 6c: Enforce the security policy
Duration: 3:00

With **6 · Vehicle ECU** loaded (run it once on the develop image first, so the recorder has seen it), open the **QNX (live)** tab and press **🔒 Enforce policy on QNX**. In about 25 seconds the Studio builds an image whose kernel enforces `work/ecu/secure.pol`, boots it, runs the system and probes it. The table lists what each component tried and what QNX answered: `adas` may connect to `steering` (it sends to it) but not to `actuator`, `brake` may use priority 90 but not 91, nobody may register a name that isn't theirs. The pill reads **image: secure · policy ENFORCED**.

Now set `brake`'s priority to 95 with **⚡ Apply live**: the log shows `priority 95 refused: Operation not permitted`, because the policy grants brake 0-90. Press **Back to develop image** when you're done.

---

## Step 6d: Import a running system
Duration: 2:00

With any system running, open **QNX (live)** and press **⇩ Import a running system…**. The Studio reads every process on the target: your components are ticked, system services (io-sock, sshd, devb-eide…) are listed too. Press **Import selected as a new model**: the Studio rebuilds a model from what the kernel reports (priorities, runmasks, timer periods, CPU per period, registered names, connections). Open **What was guessed** to see what it couldn't measure. The imported Vehicle ECU matches the original in 68 of 72 fields. Tick `io-sock` too, and you can analyse your design together with the network stack it shares the CPUs with.

---

## Step 6e: The evidence report
Duration: 1:00

Press **🧾 Report** in the header. It opens (and downloads) `ecu_evidence.html`: the summary at the top says how many deadlines are proven, whether QNX measured any misses and how many policy probes passed; below are the bounds with their breakdown, the measurements, the policy and the SHA-256 of every file. Print it to PDF to attach it to a review. Check one hash yourself: `sha256sum work/ecu/brake.cpp`.

Open the **Activity** tab next to *QNX (live)*: every change you made in this codelab is there, with the exact fields (old → new), and every action on QNX with its result. Each entry carries the SHA-256 of the previous one, so the pill turns red if anyone edits `work/activity.jsonl`; the report's last section shows the same log.

---

## Step 6f: Kernel costs and a real kernel trace
Duration: 4:00

With **6 · Vehicle ECU** running on QNX, open **QNX (live)** and press **⏱ Measure kernel costs**. `qcs_bench` runs on the target for about 10 s, above every application priority, and reports the MsgSend round trip (about 1 µs), pulse delivery with a context switch (about 0.5 µs), timer release jitter, and what `qcs_monitor` itself costs per snapshot. Press **Use p99 in the model**: the System section now shows these kernel costs, and the simulator and the **guaranteed ≤** column include them (the monitor becomes platform load at priority 60).

Now press **📼 Trace on QNX** above the timeline and set the window to 10 ms. Under the simulated timeline you get the real one, captured by QNX's `tracelogger` and decoded with `traceprinter`: brake runs, blocks in its MsgSend to actuator, and finishes, exactly as predicted. Look at ADAS: on QNX it can move to CPU0 and wait there behind brake and steering.

---

## Step 6g: Your own program, and a worker pool
Duration: 4:00

**Your own program.** Press **+ New component**, name it `Camera`, priority 25, CPU 1, a 10 ms period and 100 µs of work. Under **existing program**, enter a QNX binary: a path on the target (e.g. `/usr/bin/yourapp`), or **upload** a file you built with `q++`. **Add to system** and **Run on QNX**: `start.sh` starts it as `on -p 25r -R 0x2 -T qcs_camera_t -u …`, and it appears in the live view and the resources table. **📏 Calibrate** sets its work from the CPU share it really uses.

**A worker pool.** Load **2 · Client and server**, select `filter` and set **worker threads** to 3, then **Save**. `filter.cpp` now starts three `worker()` threads on its channel; with clients sending at the same time, each request is served in its own worker at its client's priority. Run it and look at `filter` in the Threads layer: one main thread plus three workers.

To name requirements your own way, fill in **requirement ID** (timing) and **isolation req. ID** on a component: the evidence report (🧾 Report) traces each to its proof, and `scripts/qcs check --junit` uses the same IDs.

---

## Step 7: Take it to a project
Duration: 2:00

After a run, `work/<system>/` holds everything:

| File | Use it for |
|---|---|
| `*.cpp`, `qcs_runtime.h`, `Makefile` | `make` with your QNX environment (`CPU=aarch64le` for a Raspberry Pi) |
| `start.sh`, `stop.sh` | Start each component as its own user and security type |
| `buildfile.build` | Lines for your mkifs buildfile |
| `policy.pol` | Security-policy rules to merge into your system policy |
| `secure.pol` | After 🔒 Enforce: the complete policy (your image's system rules + these), as built into the secure image |
| `model.json` | The model. Open it again with **Open…** |

To keep it right as the project changes, check the model in CI: `scripts/qcs check model.json --junit qcs.xml` fails when a deadline is no longer proven (see `.github/workflows/qcs.yml`).

You've now used QNX timers and pulses, fixed priorities, rate-monotonic order, `MsgSend` and priority inheritance, runmasks, mutex protocols, deadlock detection, live tuning, the security policy, and hand-written code on top of generated code, and checked each one on the real kernel.
