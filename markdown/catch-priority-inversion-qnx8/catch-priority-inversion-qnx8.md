id: catch-priority-inversion-qnx8
title: Catch a priority inversion on QNX 8.0 with a kernel trace and a timing contract
summary: Seed a real priority inversion into a small brake-by-wire app, see it in the QNX kernel trace, let a timing contract catch it and name the threads to blame, fix it with a priority-inheriting mutex, and prove the fix.
categories: Getting Started
tags: intermediate
platforms: QEMU, Ubuntu, Windows (WSL)
published: 2026-12-07
status: published
authors: yuan05-afk
feedback_link: https://github.com/yuan05-afk/tiktik/issues


# Catch a priority inversion on QNX 8.0

## Introduction
Duration: 2:00

A real-time system can be correct and still be late. The classic way to be late is **priority inversion**: a high-priority thread waits for a lock held by a low-priority thread, and a medium-priority thread that has nothing to do with either keeps the holder off the CPU. The high-priority thread's wait is no longer bounded by the critical section; it is bounded by however long the medium-priority work runs.

In this codelab you will:

* build and run a small **brake-by-wire** demo on a QNX 8.0 QEMU target,
* seed a priority inversion into it with an ordinary-looking code change,
* look at the inversion yourself in a raw kernel trace from `tracelogger` and `traceprinter`,
* catch it automatically with **timing contracts** and read the chain of threads to blame,
* fix it with a QNX mutex and prove the fix with the same contracts,
* write a contract of your own and test it offline against saved captures.

The tool used here is [Tiktik](https://github.com/yuan05-afk/tiktik), an open-source (Apache-2.0) timing-contract checker for QNX 8.0. Every command and every output in this codelab was run on a QNX 8.0.0 QEMU x86_64 target from a fresh clone.

### Prerequisites
* Ubuntu 22.04 or 24.04 (native, or WSL2 with nested virtualisation)
* A free non-commercial QNX SDP 8.0 licence, installed to `~/qnx800`. See [https://www.qnx.com/getqnx](https://www.qnx.com/getqnx)
* Python 3.11 or newer, `git`
* `qemu-system-x86 bridge-utils libvirt-clients libvirt-daemon-system` for the QEMU target

### The demo
Four processes share state in shared memory:

| Process | Priority | Job |
|---|---|---|
| `pedal_sensor` | 45 | samples the pedal every 5 ms and sends it to `brake_ctrl` |
| `brake_ctrl` | 45 (inherited from the sender) | reads shared state under a lock, sends the brake command |
| `telemetry` | 20 | wakes on a diagnostic record and compresses it: a 25 ms CPU burst |
| `diag_logger` | 10 | every 200 ms takes the lock, writes a record, kicks `telemetry`, releases the lock |

---

## Boot a QNX 8.0 target in QEMU
Duration: 8:00

If you already have a QNX 8.0 x86_64 QEMU target that you can reach as `root` over ssh, skip to the next step and set its address in `tiktik.yaml` (`target.host`).

`mkqnximage` comes with the SDP. `--ssh-ident` installs your public key, which is what enables root login over ssh. Root is needed for kernel tracing and for the priorities the demo uses.

```sh
source ~/qnx800/qnxsdp-env.sh
test -f ~/.ssh/id_ed25519 || ssh-keygen -q -t ed25519 -N '' -f ~/.ssh/id_ed25519
mkdir -p ~/qnx-images/qemu && cd ~/qnx-images/qemu
mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/.ssh/id_ed25519.pub --hostname=tiktik-qemu
mkqnximage --run=-h && mkqnximage --getip
```

QEMU networking uses libvirt's `default` network. If `--run` cannot start the network, run `sudo virsh net-start default` and try again. The first `--run` asks for `sudo` to allow the bridge helper.

Check that you can log in:

```sh
ssh root@$(mkqnximage --getip) uname -a
```

```
QNX tiktik-qemu 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
```

---

## Build the demo and check the setup
Duration: 5:00

Clone the repository, install the host tool, and build the target code with `qcc`:

```sh
git clone https://github.com/yuan05-afk/tiktik.git && cd tiktik
python3 -m venv .venv && . .venv/bin/activate && pip install -e host
source ~/qnx800/qnxsdp-env.sh
make -C agent                     # the on-target trace agent
make -C examples/brake-by-wire    # the four demo processes
```

`tiktik.yaml` finds the target with `mkqnximage --getip` in `~/qnx-images/qemu`. Now let `tiktik doctor` check the toolchain, ssh, root, `tracelogger` and the agent:

```sh
tiktik doctor
```

```
 ✓ qcc on PATH
 ✓ ssh on PATH
 ✓ target address resolved: 192.168.122.123
 ✓ target answers: QNX tiktik-qemu 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
 ✓ logged in as root (needed for tracing)
 ✓ tracelogger present on target
 ✓ agent present at /data/tiktik/tiktik-agent
 ✓ resource manager /dev/tiktik not running yet (tiktik run starts it)
```

If the agent line fails, that is expected on the very first run: `tiktik run` copies it to the target.

---

## Run the timing contracts on a healthy system
Duration: 3:00

Open `tiktik.yaml`. Each contract is a timing requirement written down. Here is the first one:

```yaml
- id: brake-latency
  description: Brake command leaves within 2 ms of every pedal sample
  type: latency
  from: {mark: pedal_sample}
  to:   {mark: brake_cmd_out}
  max: 2ms
```

`pedal_sample` and `brake_cmd_out` are user trace events that the demo writes with `trace_logf()`. The other contracts check the sensor's 5 ms period, that `brake_ctrl` is never blocked for more than 1 ms, that it never suffers a priority inversion longer than 200 µs, and that `telemetry` stays within 40 % of the CPU.

`tiktik run` copies the code to the target, starts the demo, records a 5-second kernel trace with the instrumented kernel, and checks every contract against it:

```sh
tiktik run --keep healthy.ndjson
```

```
tiktik · target qemu (QNX 8.0.0, x86pc, virtual) · 5.00 s capture · 36,520 events · 0 dropped

 ✓ brake-latency     1.90 ms worst          limit 2.00 ms
 ✓ sensor-period     4.23 ms worst gap      limit 5.00 ms ± 1.00 ms
 ✓ no-inversion      0 ns worst             limit 200 µs
 ✓ ctrl-blocked      621 µs worst           limit 1.00 ms
 ✓ telemetry-budget  38 %                   limit 40 %

5 pass · durations are indicative on a virtual target
```

Two things to notice:

* **0 dropped.** If the kernel had dropped trace events, a pass would be reported as *inconclusive* instead. A pass on an incomplete trace is not a pass.
* **indicative.** A QEMU target shares the host CPU, so absolute durations are not hardware numbers. The *causes* are the same on hardware; the exact microseconds are not.

Your numbers will differ a little from run to run.

### Look on the target: `/dev/tiktik`

`tiktik run` did not just ssh in and out. It started `tiktik-agent serve`, a QNX **resource manager**: a process that registers paths in the pathname space and answers `open`, `read` and `write` as messages. The capture went through it, and the host posted its verdicts back. Anything on the target can read them:

```sh
ssh root@$(cd ~/qnx-images/qemu && mkqnximage --getip) cat /dev/tiktik/status
```

```
state     idle
captures  1 done, 0 failed
last      34846 events, 0 dropped, 5.000 s window, kernel filtered with TraceEvent()
verdicts  (posted by the host after its last run)
PASS  brake-latency     1.02 ms worst        limit 2.00 ms
PASS  sensor-period     5.38 ms worst gap    limit 5.00 ms ± 1.00 ms
PASS  no-inversion      0 ns worst           limit 200 µs
PASS  ctrl-blocked      641 µs worst         limit 1.00 ms
PASS  telemetry-budget  28 %                 limit 40 %
```

(This output is from another healthy run, so its numbers differ from the ones above.) "kernel filtered with `TraceEvent()`" means the agent started the trace itself and told the kernel to log only the event classes Tiktik reads. That is why a busy system still gives a usable trace: with a thread hammering a kernel call, an unfiltered capture dropped 40 million events in 3 seconds, and the filtered one dropped none. `echo start 2000 > /dev/tiktik/ctl` starts a capture by hand, and `cat /dev/tiktik/events` waits until it is decoded, then prints the events.

---

## Seed the bug
Duration: 3:00

Shared state in this demo is guarded by a process-shared `pthread_mutex_t`. Now replace it with a semaphore, the way it often happens in real code: a semaphore with a count of 1 *looks* exactly like a lock.

```sh
python3 scripts/seed_bug.py
git diff
```

```diff
 static inline void state_lock(bbw_state_t *s)
 {
-    if (bug_is("sem-lock")) sem_wait(&s->sem);
-    else pthread_mutex_lock(&s->mtx);
+    sem_wait(&s->sem);
 }
 
 static inline void state_unlock(bbw_state_t *s)
 {
-    if (bug_is("sem-lock")) sem_post(&s->sem);
-    else pthread_mutex_unlock(&s->mtx);
+    sem_post(&s->sem);
 }
```

The code still compiles cleanly, still has correct mutual exclusion, and passes any functional test you could write for it. Rebuild:

```sh
make -C examples/brake-by-wire
```

Here is the problem. A QNX mutex has an **owner**, so when a priority-45 thread blocks on it, the kernel can raise the owner to priority 45 until it unlocks (priority inheritance, the default for QNX mutexes). A semaphore has **no owner**. When `brake_ctrl` (45) waits on it, the kernel has nobody to boost, so `diag_logger` (10) stays at priority 10, and `telemetry` (20) can preempt it for its whole 25 ms burst.

---

## See the inversion in the raw kernel trace
Duration: 8:00

Before using any tool, look at the evidence yourself. Copy the seeded build to the target (the healthy run in the previous step created `/data/tiktik/demo`), start the demo, record two seconds of kernel events with `tracelogger`, and stop it:

```sh
TARGET=root@$(cd ~/qnx-images/qemu && mkqnximage --getip)
scp examples/brake-by-wire/build/x86_64/* $TARGET:/data/tiktik/demo/
ssh -n $TARGET "/data/tiktik/demo/run.sh </dev/null >/dev/null 2>&1 & sleep 2; \
  tracelogger -w -s 2 -f /dev/shmem/demo.kev >/dev/null; /data/tiktik/demo/stop.sh"
scp $TARGET:/dev/shmem/demo.kev . && traceprinter -f demo.kev > demo.txt
wc -l demo.txt
```

`tracelogger -w -s 2` logs for two seconds in wide mode, which records priorities and arguments ([tracelogger reference](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/t/tracelogger.html)). The kernel only produces these events because QNX 8.0 ships an instrumented `procnto`. `traceprinter` on the host decodes the binary `.kev` file into text, one kernel event per line: about 70,000 lines for two seconds.

Find the process IDs of the three threads in the story, then print only their state changes around one of `brake_ctrl`'s semaphore waits:

```sh
pid_of() { grep -A1 "name:\./$1\$" demo.txt | grep -o "pid:[0-9]*" | head -1 | cut -d: -f2; }
BRAKE=$(pid_of brake_ctrl); LOGGER=$(pid_of diag_logger); TELEM=$(pid_of telemetry)
n=$(grep -n "THSEM .*pid:$BRAKE tid:1 " demo.txt | sed -n 2p | cut -d: -f1)
sed -n "$n,+800p" demo.txt \
  | grep -E "(THSEM|THRUNNING|THREADY) +pid:($BRAKE|$LOGGER|$TELEM) tid:1 |SYNC_SEM_POST" \
  | grep -v "THREADY .*pid:$TELEM" | uniq -f1 | head -9
```

```
t:0x7e56249e4fc CPU:00 THREAD :THSEM     pid:20258840 tid:1 priority:45 policy:2
t:0x7e56249e600 CPU:00 THREAD :THRUNNING pid:20258842 tid:1 priority:20 policy:2
t:0x7e5656257a8 CPU:00 THREAD :THSEM     pid:20258842 tid:1 priority:20 policy:2
t:0x7e5656259d4 CPU:00 THREAD :THRUNNING pid:20258839 tid:1 priority:10 policy:2
t:0x7e5656b243e CPU:00 KER_CALL :SYNC_SEM_POST/84
t:0x7e5656b2ca0 CPU:00 THREAD :THREADY   pid:20258840 tid:1 priority:45 policy:2
t:0x7e5656b2f18 CPU:00 KER_EXIT :SYNC_SEM_POST/84 ret_val:0x00000000 empty:0x00000000
t:0x7e5656b31a2 CPU:00 THREAD :THREADY   pid:20258839 tid:1 priority:10 policy:2
t:0x7e5656b3294 CPU:00 THREAD :THRUNNING pid:20258840 tid:1 priority:45 policy:2
```

(Spacing shortened. In this capture `brake_ctrl` was pid 20258840, `telemetry` 20258842 and `diag_logger` 20258839; yours will differ.)

Read it line by line:

1. `brake_ctrl` (priority 45) enters **THSEM**: blocked on a semaphore that `diag_logger` holds.
2. `telemetry` (priority 20) starts **running**. (`uniq` folded away hundreds of repeated RUNNING lines, one per timer tick: it keeps running.)
3. Much later, `telemetry` finishes its burst and goes back to waiting (THSEM on its own "kick" semaphore).
4. Only now does `diag_logger` (priority **10**) get the CPU.
5. It finishes its critical section and calls `sem_post()`.
6. `brake_ctrl` becomes ready and runs, far too late.

The timestamps are `ClockCycles()` values. The gap between lines 1 and 9 is the inversion. Note what is missing: at no point does `diag_logger` appear at priority 45. Nothing boosted it.

This is the whole diagnosis, and you found it by hand. It took a page of shell and the knowledge of which pids, which states and which wait to look at. The next step does the same thing automatically, for every cycle, against a written requirement.

---

## Catch it with timing contracts
Duration: 4:00

Run the contracts on the seeded build:

```sh
tiktik run --keep buggy.ndjson --report buggy.html
```

```
 ✗ brake-latency     25.29 ms worst         limit 2.00 ms   (23 of 913 samples)
 ✗ sensor-period     30.12 ms worst gap     limit 5.00 ms ± 1.00 ms   (23 of 818 samples)
 ✗ no-inversion      24.62 ms worst         limit 200 µs   (23 of 936 samples)
 ✗ ctrl-blocked      24.94 ms worst         limit 1.00 ms   (23 of 936 samples)
 ✓ telemetry-budget  28 %                   limit 40 %

✗ brake-latency — unbounded priority inversion
  brake_ctrl/ctrl_loop (prio 45) waited 24.94 ms on a semaphore held by diag_logger/main
  (prio 10). While it waited, telemetry/compress (prio 20) ran for 24.26 ms and kept the
  holder off the CPU. A semaphore has no owner, so the kernel could not boost the holder's
  priority. Likely fix: Guard this data with a mutex instead of a semaphore. QNX mutexes
  use priority inheritance by default; a semaphore has no owner to boost.
  Same root cause: sensor-period, no-inversion, ctrl-blocked

1 pass, 4 fail · durations are indicative on a virtual target
```

The exit code is 1, so this works as a CI gate.

What Tiktik did is what you just did by hand, done for each of the 23 failures:

* **The verdict** comes from the contract. 23 of 913 brake commands took over 2 ms, about one every 200 ms, which is `diag_logger`'s period.
* **The blame chain** comes from the trace. For the worst sample, it found what `brake_ctrl` was waiting on (a semaphore), who held it (`diag_logger`), and who ran on that CPU instead (`telemetry`), with how long each one took.
* **The grouping.** Four contracts failed, but they share one root cause, so you get one explanation, not four.

Open `buggy.html` in a browser for the same verdicts with a timeline of the three threads during the worst miss.

The causes are found by fixed rules over kernel events. No language model is involved in any verdict.

---

## Fix it and prove the fix
Duration: 4:00

Put the mutex back. In `examples/brake-by-wire/src/common.h`, change the two functions to:

```c
static inline void state_lock(bbw_state_t *s)
{
    pthread_mutex_lock(&s->mtx);
}

static inline void state_unlock(bbw_state_t *s)
{
    pthread_mutex_unlock(&s->mtx);
}
```

The mutex is created with `PTHREAD_PROCESS_SHARED` in `diag_logger.c`, and on QNX its default protocol is priority inheritance. Rebuild and run the same contracts:

```sh
make -C examples/brake-by-wire
tiktik run --keep fixed.ndjson
```

```
 ✓ brake-latency     849 µs worst           limit 2.00 ms
 ✓ sensor-period     5.33 ms worst gap      limit 5.00 ms ± 1.00 ms
 ✓ no-inversion      0 ns worst             limit 200 µs
 ✓ ctrl-blocked      378 µs worst           limit 1.00 ms
 ✓ telemetry-budget  28 %                   limit 40 %

5 pass · durations are indicative on a virtual target
```

The worst brake latency fell from 25.29 ms to 849 µs, and inversion time fell to zero. `telemetry` still runs its 25 ms bursts. The difference is that while `brake_ctrl` waits on the mutex, the kernel runs `diag_logger` at priority 45, so `telemetry` at 20 cannot preempt it.

To see inheritance in a raw trace, the repository has a known-answer test in `examples/m0/block10.c`: a priority-10 holder and a priority-30 waiter on one mutex. In its trace the waiter goes into **THMUTEX**, and the very next events show the *holder* running at `priority:30`.

---

## Write your own contract
Duration: 5:00

Contracts are how you keep a fix fixed. Add one that states a requirement directly: the pedal sensor itself must never suffer an inversion. Append it to the `contracts:` list at the end of `tiktik.yaml`:

```sh
cat >> tiktik.yaml <<'EOF'

  - id: sensor-never-inverted
    description: The pedal sensor never waits while lower-priority work runs
    type: no_priority_inversion
    thread: pedal_sensor/sample
    max: 200us
EOF
```

You do not need the target to test it. `tiktik check` runs the contracts against saved captures, the ones you kept with `--keep`:

```sh
tiktik check buggy.ndjson
tiktik check fixed.ndjson
```

```
 ✗ sensor-never-inverted  24.62 ms worst         limit 200 µs   (23 of 913 samples)
  Same root cause: sensor-period, no-inversion, ctrl-blocked, sensor-never-inverted
1 pass, 5 fail · durations are indicative on a virtual target

 ✓ sensor-never-inverted  1 µs worst             limit 200 µs
6 pass · durations are indicative on a virtual target
```

(Only the new contract's lines are shown.) The new contract fails on the buggy capture with the same root cause, and passes on the fixed one.

Try a typo: change `pedal_sensor/sample` in your new contract to `pedal_sensor/sampel` and run `tiktik check fixed.ndjson` again. The contract becomes an **error** (`'pedal_sensor/sampel' matched no threads`) and the exit code is 2, not 0: a selector that matches nothing is never a silent pass.

The available contract types are `latency`, `period`, `max_blocked`, `no_priority_inversion` and `cpu_budget`; `tiktik schema` prints the full schema for editors.

---

## Clean up and next steps
Duration: 2:00

Undo the seeded bug and the extra contract:

```sh
git checkout -- examples/brake-by-wire/src/common.h tiktik.yaml
```

Stop the QEMU target:

```sh
cd ~/qnx-images/qemu && mkqnximage --stop
```

### What you learned
* A semaphore used as a lock gives correct mutual exclusion and **unbounded** priority inversion on any RTOS, because it has no owner to boost.
* QNX mutexes have owners and inherit priority by default. In the kernel trace, the waiter is THMUTEX and the holder runs at the waiter's priority.
* `tracelogger` plus `traceprinter` show exactly what the scheduler did. Timing contracts turn that evidence into a pass/fail check you can run in CI.

### Going further
* The demo has two more seeded bugs: `tiktik run --bug fixed-prio` (a server channel created with `_NTO_CHF_FIXED_PRIORITY`, so it ignores its client's priority) and `tiktik run --bug hog`. Try to predict the blame chain before you run them.
* `tiktik mcp` exposes the same run/check/blame tools to a coding agent. [docs/agent-loop.md](https://github.com/yuan05-afk/tiktik/blob/main/docs/agent-loop.md) shows a recorded session in which an agent finds and fixes this exact bug on the QNX target.
* QNX documentation: [Capturing trace data](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.sat/topic/datacapture.html) in the System Analysis Toolkit guide, and the [traceprinter reference](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/t/traceprinter.html).
