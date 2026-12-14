id: jsbsim-controller-deadlines
title: When the Plane Flies but the Controller Is Late
summary: Diagnose missed flight-controller deadlines using recorded QNX measurements and a reproducible scheduling experiment.
categories: Application Development
tags: intermediate
platforms: QEMU
published: 2026-12-13
featured: false
status: published
authors: Anush Tikoo
feedback_link: https://github.com/anushTikoo/jsbsim-qnx/issues

# When the Plane Flies but the Controller Is Late

## Overview
Duration: 1:00

Investigate controller deadlines with JSBSim on QNX 8.0. Work through the recorded exercises in 10–15 minutes, or reproduce the full experiment in 30–45 minutes after setup. You'll measure time from scheduled release, use a trace to explain the scheduler, and write a timing check you can run in CI.

[Launch the interactive browser lab — no QNX installation required](https://anushtikoo.github.io/jsbsim-qnx/codelab.html)

In the browser lab, scrub the recorded flight and compare the two scheduling modes at the same aircraft state. Then magnify the trace markers and inspect the scheduler events that explain their ordering.

## 0. Can you spot the missed deadline?
Duration: 2:00

A flight controller requests an aircraft update every 8.333 ms. Two requests returned valid aircraft states, and both measured **6.203 ms** from send to reply. Did both replies meet the deadline?

Record your prediction before continuing. Choose both, only A, only B, or insufficient information.

You’ll learn to distinguish simulation time from elapsed time, find the delay that makes a reply late, and use a QNX kernel trace to explain a scheduling decision. Then you’ll write a check you can run in CI.

- **Recorded experiments** · About 10–15 minutes in the browser, with no QNX installation.
- **QNX experiment** · About 30–45 minutes after setup on an x86_64 QNX 8.0 QEMU/KVM guest. Basic command-line and programming experience is enough.

## 1. Choose the right clock interval
Duration: 2:00

### Revisit your prediction

You need the time elapsed before sending to tell which reply met the deadline.

Now add the time between scheduled release and send. Request A spent **0.386 ms** and B spent **2.717 ms** before sending. Calculate both totals before checking the result.

A completes in 6.589 ms and B completes in 8.920 ms. The RTTs differ by only 109 ns. Both rows come from [fixed-priority trial 3](https://github.com/anushTikoo/jsbsim-qnx/blob/main/docs/evidence/priority-original/loaded-3-priority-fixed.csv), steps 644 and 345 respectively. Displayed values are rounded.

The controller is released every 1/120 s. The benchmark measures three intervals on a monotonic clock:

| CSV field | Starts | Ends |
| --- | --- | --- |
| `dispatch_ns` | Scheduled release | Request sent |
| `round_trip_ns` | Request sent | Reply received |
| `completion_ns` | Scheduled release | Reply received |

Check the invariant `dispatch_ns + round_trip_ns == completion_ns`. Use `completion_ns * 120 > 1_000_000_000` to check the exact period without rounding it to 8.333 ms. A reply at the deadline is on time.

JSBSim advances by one fixed simulation step for each accepted command. Its `time_s` measures aircraft model time. The controller's deadline uses elapsed time even when the recorded flight states agree.

## 2. Make the checker fail correctly
Duration: 3:00

**Browser route.** Run the interactive checker in the [browser lab](https://anushtikoo.github.io/jsbsim-qnx/codelab.html).

**Local route.** Install Git and Python 3, then clone the repository.

**Linux host · clone the project**

```sh
git clone https://github.com/anushTikoo/jsbsim-qnx.git
cd jsbsim-qnx
```

Run the faulty condition against the three original fixed-priority trials. The first 120 rows of each trial are warm-up. Keep exactly 600 timed rows from each 720-row trial.

**Linux host · repository root**

```sh
python3 - <<'PY'
from pathlib import Path
import sys
sys.path.insert(0, "demo/tools")
from summarize_ipc import load_trial

root = Path("docs/evidence/priority-original")
samples = [row for trial in (1, 2, 3)
           for row in load_trial(root / f"loaded-{trial}-priority-fixed.csv", 720)[1]]
misses = sum(round_trip_ns * 120 > 1_000_000_000
             for dispatch_ns, round_trip_ns, completion_ns in samples)
print(f"{len(samples)} samples, {misses} misses: {'FAIL' if misses else 'PASS'}")
PY
```

**Check.** The script prints `1800 samples, 0 misses: PASS`. Substitute one of the three timing fields in the comparison. Compare the updated count and repeat with the inheritance files.

### Expected counts and percentile explanation

With `completion_ns`, the original results are 5 misses at fixed priority and 0 with inheritance. The release-to-reply p99 was 7.788 ms at fixed priority, below the budget. Five of 1,800 samples (0.28%) can exceed the deadline while p99 remains below it. A requirement of zero observed misses must check each timed sample.

## 3. Run on a QNX guest or inspect the recordings
Duration: 3:00

**Recorded route.** Compare the two configurations on the same workload. Sweep the acceptance threshold and inspect state at an individual step. The original benchmark ran at 120 Hz, and changing a threshold re-evaluates the same observations.

These measurements describe the JSBSim controller and simulation workload under two application scheduling configurations on the documented guest. Results depend on workload, target, and host.

### Run on your QNX guest

**What you need.** An x86_64 Linux host with Git, Bash, CMake, Ninja, GNU tar, coreutils, OpenSSH, util-linux and Python 3. Install QNX SDP 8.0 with an appropriate license and start an x86_64 QNX 8.0 guest with at least two virtual CPUs and SSH access. Optional fresh traces require an instrumented QNX kernel and permission to run `sudo -n tracelogger` without a password prompt. Godot is optional throughout the scheduling investigation.

| Linux host | Connection | QNX guest |
| --- | --- | --- |
| QNX SDP, `qcc` / `q++`, Python analysis | SSH and copied CSVs | JSBSim service, benchmark client, competing task |

Use the repository from the local checker exercise. If you took the browser route, clone it using the commands in the previous step.

**Linux host · repository root, guest preflight**

```sh
export QNX_SSH=qnxuser@GUEST_IP
ssh "$QNX_SSH" uname -a
./quickstart.sh --doctor
```

Expect `Guest: QNX 8.0.0 x86_64` in the doctor's output. If the SDK lives elsewhere, set `QNX_SDP` to its installation directory. For a forwarded port, configure the host alias in OpenSSH or pass `--ssh-port PORT` to quickstart.

**Linux host · repository root**

```sh
./quickstart.sh --verify
./quickstart.sh --benchmark
```

**Expected output · verification**

```text
OK baseline matched the expected exit 0.
OK reduced-throttle matched the expected exit 3.
PASS all headless flight and controller checks.
```

The reduced-throttle failure is intentional. Save the **QNX demo directory** from verification for the optional controller exercise. Save **Results on this host** from the benchmark and use its `priority` subdirectory for the regression check. Each command creates a fresh bundle on the guest and a fresh run directory under `build/quickstart` on Linux.

Verify that the benchmark reports 1,800 timed updates per mode and matching flight state. Compare the miss counts and the long tail. A run with zero misses in both modes can still show different timing distributions.

## 4. Predict which thread runs
Duration: 2:00

Three threads share guest CPU 1: the P20 controller, the P16 competing task, and the P12 JSBSim server. They use FIFO scheduling, with larger values denoting higher priority. The competing task is released for each request and uses a six-millisecond elapsed-time busy loop. The controller calls `MsgSend()` and blocks.

**Predict.** Which thread runs first after the controller blocks in each configuration?

Record your predicted order in both modes before continuing.

**Apply it.** A high-priority loop calls a logging service that compresses large writes. Should the compression run at the caller's priority? Consider replying after bounded work and doing the diagnostic processing on a separate worker.

## 5. Read the kernel trace
Duration: 3:00

### Check your scheduling prediction

| Channel | First after controller blocks | Then |
| --- | --- | --- |
| Fixed priority | Competing task at P16 | JSBSim server at P12 handles the request |
| Default | JSBSim server handles the request at P20 | Competing task at P16 |

The [benchmark implementation](https://github.com/anushTikoo/jsbsim-qnx/blob/main/demo/flight/ipc-benchmark.cpp#L389-L443) calls `transport.open(fixed ? _NTO_CHF_FIXED_PRIORITY : 0)`. The transport passes the flags to `ChannelCreate()`. QNX enables message-driven inheritance on an ordinary channel. The flag suppresses it for that channel. [QNX message-driven priority inheritance](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.sys_arch/topic/ipc_Priority_inheritance_messages.html)

### Compare the recorded markers

Use the recorded markers first. At step 100, predict which marker follows dispatch: the reply or the competing task. Then compare both modes and try another step.

| Trace event | Meaning |
| --- | --- |
| 700 | Controller dispatch marker |
| 701 | Controller received the reply |
| 703 | Competing task logged its marker |
| THREADY | Thread is eligible to execute |
| THRUNNING | Scheduler selected the thread |
| THREPLY | Client is waiting for the reply |

**Recorded route.** Use the [fixed](https://github.com/anushTikoo/jsbsim-qnx/blob/main/docs/evidence/trace/fixed.csv) and [inheritance](https://github.com/anushTikoo/jsbsim-qnx/blob/main/docs/evidence/trace/inherit.csv) marker CSVs and the [fixed](https://github.com/anushTikoo/jsbsim-qnx/blob/main/docs/evidence/trace/step-100-fixed.txt) and [inheritance](https://github.com/anushTikoo/jsbsim-qnx/blob/main/docs/evidence/trace/step-100-inherit.txt) step-100 scheduler excerpts. The latter come from the full kernel trace.

### Capture and decode on QNX

**Linux host · repository root, with an instrumented guest running**

```sh
./quickstart.sh --benchmark trace-priority
```

**Linux host · use the results path from this trace run**

```sh
source "${QNX_SDP:-$HOME/qnx800}/qnxsdp-env.sh"
TRACE_DIR="/path/to/printed/results/trace-priority"
for mode in fixed inherit; do
    "$QNX_HOST/usr/bin/traceprinter" -n -p 't:%t CPU:%C %Z:%z ' \
        -f "$TRACE_DIR/priority-$mode.kev" -o "$TRACE_DIR/priority-$mode.txt"
    grep 'CPU:1 .*EVENT:70[013] .*d0:0x00000064' "$TRACE_DIR/priority-$mode.txt"
done
```

`0x00000064` is decimal step 100. Inspect the scheduler transitions between these markers.

### Check the recorded order

| Relative to dispatch at step 100 | Fixed priority | Inheritance |
| --- | --- | --- |
| Competing thread starts running | 9 µs | 281 µs |
| App logs marker 703 | 15 µs | 285 µs |
| JSBSim starts running | 6,025 µs | 20 µs at P20 |
| App logs reply marker | 6,258 µs | 272 µs |

The scheduler and application log different events. The competing thread can start running before it emits marker 703. The reply precedes marker 703 in 0/360 fixed steps and 360/360 inheritance steps. This separate three-second instrumented experiment illustrates the scheduling mechanism. The uninstrumented trials provide the deadline counts.

## 6. Turn the finding into a regression check
Duration: 4:00

The checker validates headers, sample counts, consecutive steps, finite aircraft states and the timing invariant. It skips one second in each trial, then counts late replies and reports the worst sample. Use the host's `priority` results directory in place of the archived directory to check a fresh run.

**Linux host · repository root**

```sh
python3 demo/tools/check_deadlines.py --results docs/evidence/priority-original \
    --mode fixed --rate 120 --max-misses 0
python3 demo/tools/check_deadlines.py --results docs/evidence/priority-original \
    --mode inherit --rate 120 --max-misses 0
```

**Expected output · fixed priority**

```text
Deadline: 8.333333 ms (1/120 s)
Samples evaluated: 1800
Deadline violations: 5 (allowed: 0)
Worst completion: 8.920 ms (trial 3, step 345)
Maximum lateness: 0.587 ms
FAIL
```

**Expected output · message-driven inheritance**

```text
Deadline: 8.333333 ms (1/120 s)
Samples evaluated: 1800
Deadline violations: 0 (allowed: 0)
Worst completion: 4.140 ms (trial 2, step 291)
Maximum lateness: 0.000 ms
PASS
```

Exit codes are **0** for a satisfied timing requirement, **2** for invalid or incomplete measurements, and **3** for valid measurements that violate the requirement.

**Check incomplete evidence.** Copy the inheritance dataset, remove one row, and predict the exit status.

**Linux host · repository root**

```sh
tmp=$(mktemp -d)
cp docs/evidence/priority-original/* "$tmp/"
sed -i '122d' "$tmp/loaded-1-priority-inherit.csv"
python3 demo/tools/check_deadlines.py --results "$tmp" --mode inherit
echo "$?"
```

Expect exit 2. To apply this to another controller, define the release and reply points, preserve every sample and its step number, document warm-up and workload, and enforce your actual requirement in CI.

## 7. Investigate a new recording
Duration: 5:00

A teammate repeated the same experiment. Its flight states match and p99 round trip is below the deadline. Use the [rerun data](https://github.com/anushTikoo/jsbsim-qnx/tree/main/docs/evidence/priority-rerun) before continuing to the worked solution. Determine the timed sample count, which mode missed, trial and step, send delay, RTT, completion, lateness, and what the state comparison establishes.

### Hints

Discard the first second in each trial. Inspect completion in each mode, then subtract the exact period from the latest reply. Compare aircraft-state fields using the summary tool.

Write down your findings before continuing to the worked solution.

## Review the rerun solution
Duration: 2:00

Run the checker on `docs/evidence/priority-rerun` for both modes. Use the worst trial and step to look up the original row. Compare the state fields with `python3 demo/tools/summarize_ipc.py docs/evidence/priority-rerun`.

The six trials give 1,800 timed updates per mode and matching recorded aircraft states. Fixed priority misses once, at trial 1 step 318. Inheritance has zero misses. For that fixed request, pre-send time is 1.915 ms, RTT is 6.738 ms, and completion is 8.653 ms, or about 0.320 ms late. The matching states show that the recorded aircraft trajectory was preserved in these trials. Timing needs its own requirement.

## Extensions
Duration: 10:00

### A. A higher aircraft can still be descending

Inspect the baseline and reduced-throttle data at 8 s and 16 s. Would checking only for altitude gain catch the descent? The reduced-throttle aircraft rises from 424.9 to 442.7 ft AGL but is descending at 8.64 ft/s at the checkpoint. The [requirement](https://github.com/anushTikoo/jsbsim-qnx/blob/main/docs/evidence/climb-baseline/requirements.xml) tests `climb_ft_s > 0` at 16 s. Try a threshold of 10 ft/s. Both runs fail.

### B. Replace the controller

Prepare both guest terminals before starting the simulation service. It waits up to 30 seconds for its client. Open both in the **QNX demo directory** printed by verification. Use a fresh results directory for each run.

**Linux host · repository root**

```sh
source "${QNX_SDP:-$HOME/qnx800}/qnxsdp-env.sh"
mkdir -p build/controller-example
qnx_demo_dir='/path/to/QNX demo directory'
for target in 81 70; do
    sed "s/target_airspeed = 80;/target_airspeed = $target;/" \
        demo/flight/controller-client.cpp > build/controller-example/client.cpp
    q++ -Vgcc_ntox86_64 -std=gnu++17 -O2 -I demo/flight \
        build/controller-example/client.cpp -o "build/controller-example/controller-$target"
    scp "build/controller-example/controller-$target" "$QNX_SSH:$qnx_demo_dir/"
done
ssh -t "$QNX_SSH" "cd '$qnx_demo_dir' && sh"
```

**QNX guest · terminal A, deployed bundle**

```sh
flight/JSBSim-controller flight controller-81-run
```

**QNX guest · terminal B, deployed bundle**

```sh
./controller-81 SERVER_PID CHANNEL_ID 1440
flight/JSBSim-check-scenario --requirements controller \
    flight/requirements/controller.xml controller-81-run
echo "$?"
```

The service prints two numbers on one line, the PID followed by the channel ID. Repeat with `controller-70` and `controller-70-run`. In the [recorded results](https://github.com/anushTikoo/jsbsim-qnx/blob/main/docs/evidence/controller-target-comparison.txt), the 81 kt target finished at 79.84 kt and exited 0. The 70 kt target reached a minimum of 74.50 kt at 9.325 s and exited 3. Inspecting only the final speed cannot verify the whole 7–12 s interval. This controller advances on replies. The timing benchmark releases updates on a 120 Hz wall-clock schedule. [Controller protocol](https://github.com/anushTikoo/jsbsim-qnx/blob/main/docs/controller-protocol.md)

### C. Investigate a one-ULP portability difference

The production port selects the POSIX `strerror_r` signature and adds QNX socket headers and linkage. A separate numerical investigation isolated the decimal conversion of `1.2`: on the tested QNX toolchain it landed one adjacent double away from the literal. A strict equality assertion detects this even when the decimal output looks identical.

The stock assertions passed 286/286 on Fedora and 279/286 on QNX. An experiment with measured tolerance changes passed 286/286 on both. Compare the small reproducer and results before deciding what should be an exact requirement. [Numerical investigation](https://github.com/anushTikoo/jsbsim-qnx/blob/main/docs/upstream-validation.md#numerical-follow-up) · [Upstream portability PR](https://github.com/JSBSim-Team/jsbsim/pull/1568)

## Troubleshooting and validation
Duration: 2:00

| Symptom | Action |
| --- | --- |
| SSH fails | Check login and address with `ssh -o BatchMode=yes "$QNX_SSH" uname -a`. Connect interactively once to establish trust. |
| QNX compiler missing | Set `QNX_SDP` or source `qnxsdp-env.sh`. Verify `QNX_HOST` and `QNX_TARGET` in that shell. |
| CPU affinity fails | Check `pidin syspage=cpuinfo` on the guest and provision at least two vCPUs. |
| Tracing fails | Check for the instrumented kernel and permission to run `sudo -n tracelogger`. Use the archived markers and excerpts to continue. |
| Controller connection times out | Check the printed PID and channel ID, open both terminals before starting the service, and launch a fresh service. |
| Run has no misses | Compare completion distributions and trace order. Treat the miss count as a measurement specific to the run. |

Keep the CSVs and environment information with any reported result. Stop any service you started for the exercise and clean up the specific temporary guest and host directories after saving evidence. [Tutorial validation](https://github.com/anushTikoo/jsbsim-qnx/blob/main/docs/evidence/tutorial-validation.md) · [Standalone replay](https://anushtikoo.github.io/jsbsim-qnx/evidence/replay.html) · [36-second walkthrough](https://anushtikoo.github.io/jsbsim-qnx/media/codelab-walkthrough.mp4)
