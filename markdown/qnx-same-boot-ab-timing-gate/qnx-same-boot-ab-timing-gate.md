id: qnx-same-boot-ab-timing-gate
title: Catch Real-Time Timing Regressions Before Merge with a Same-Boot A/B Gate on QNX 8.0
summary: Use qnx-flow, an open-source same-boot A/B gate, to time the old and new version of a function in one QNX 8.0 boot on a SCHED_FIFO thread, catch a refactor that loses priority inheritance, and gate merges on the exit code.
categories: Developer Tools
tags: intermediate
platforms: QEMU
published: 2026-12-15
featured: false
status: published
authors: Prateek Srivastava
feedback_link: https://github.com/prats-2311/qnx-flow/issues

# Catch Real-Time Timing Regressions Before Merge with a Same-Boot A/B Gate on QNX 8.0

## Overview
Duration: 2:00

Unit tests answer "is it correct?", not "did it get slower?". On a real-time system, slower can mean a high-priority thread that waits much longer for a lock, while every functional test still passes.

In this codelab you use [qnx-flow](https://github.com/prats-2311/qnx-flow), an open-source (Apache-2.0) host tool, to compile the old and new version of a function for QNX 8.0, boot QNX once in QEMU, and time both versions interleaved on a real-time thread. You then catch a refactor that swaps a `pthread_mutex_t` for a `sem_t`: both versions pass their functional tests, but the steering thread waits about 13 times longer for its lock.

### What you'll build

- A two-function A/B case with `QNX_AB_CASE` that qnx-flow reports as `REGRESSION`.
- A steer-by-wire example that shows a lost priority inheritance, then its fix.
- A merge gate that exits `1` on a regression and writes a JSON verdict.

### What you'll learn

- How qnx-flow builds with `qcc`, packs a boot image with `mkqnximage`, and boots QNX 8.0 headless in QEMU.
- How a `SCHED_FIFO` priority-60 thread pinned to CPU 0 with `ThreadCtl` times both versions with `ClockCycles()`, and how the host checks that QNX really applied that priority and CPU mask.
- Why a semaphore has no owner, so QNX can't boost a low-priority lock holder.

### What you'll need

- A QNX Everywhere licence with QNX SDP 8.0 installed. See [Get a non-commercial QNX licence](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/).
- Docker Desktop (macOS or Windows) or Docker Engine (Linux), and Git and Python 3.
- No target hardware: everything runs in QEMU.

Negative
: All timings in this codelab come from QEMU TCG (emulated). Compare A with B in the same run; don't read the absolute microseconds as hardware times.

## Set up qnx-flow and QNX SDP 8.0
Duration: 10:00

Clone the repository:

```bash
git clone https://github.com/prats-2311/qnx-flow.git
cd qnx-flow
```

The QNX SDP is licensed, so it is not in the repository. Link your SDP 8.0 installation and your `.qnx` licence folder into `qnx/` (both paths are git-ignored):

```bash
ln -s ~/qnx800 qnx/sdp800
ln -s ~/.qnx qnx/dot-qnx
```

Build the `qnx-dev` image, which runs `qcc`, `mkqnximage` and QEMU in a Linux container:

```bash
docker build --platform linux/amd64 -t qnx-dev qnx/
```

Positive
: On a Linux host with the SDP environment sourced (`source ~/qnx800/qnxsdp-env.sh`), you can skip Docker and add `--native` to any command.

Check the host side. This needs no QNX at all:

```bash
python3 -m unittest discover -s tests/host
```

The last line reads `OK (skipped=10)`.

## Run the QNX 8.0 smoke test
Duration: 3:00

Run the bundled smoke test. It cross-compiles with `qcc`, builds a boot image with `mkqnximage`, boots QNX 8.0 in headless QEMU, runs the test from the boot script, and shuts the guest down:

```bash
./qnx-flow test --suite tests/smoke_all_pass.c
```

Output from a QEMU TCG (emulated) run:

```text
[qnx-flow] Step 1/3: Cross-compiling tests/smoke_all_pass.c (QNX 8.0 x86_64)...
[qnx-flow] Step 2/3: Synthesizing QNX IFS boot image...
[qnx-flow] Step 3/3: Booting headless QEMU & executing tests...

====================================================================
                  QNX 8.0 TEST & BENCHMARK REPORT
====================================================================
 TEST NAME                        | STATUS   | CYCLES     | LATENCY
--------------------------------------------------------------------
 test_smoke_pid                   | PASS     | 78,000     | 78.12 µs
--------------------------------------------------------------------
 OVERALL: ALL 1 TESTS PASSED
====================================================================
```

If you see this table, your SDP, Docker image and QEMU are working.

## Write your first A/B case
Duration: 8:00

An A/B suite is one C file that holds both versions of the code. Create `tests/my_ab_case.c`:

```c
#include <stdint.h>
#include "qnx_flow_agent.h"

static volatile uint32_t g_sink = 0;

static void __attribute__((noinline)) work_loop(int iters) {
    volatile uint32_t acc = 0x13572468u;
    for (int i = 0; i < iters; i++) {
        acc = (acc * 1664525u) + (uint32_t)i + 1013904223u;
    }
    g_sink = acc;
}

static void fn_base(void)   { work_loop(20000); }
static void fn_slower(void) { work_loop(25000); } /* +25% iterations */

int main(void) {
    qnx_flow_suite_t s;
    qnx_flow_init(&s);
    QNX_AB_CASE(&s, my_par_control, fn_base, fn_base,   40);
    QNX_AB_CASE(&s, my_regression,  fn_base, fn_slower, 40);
    return qnx_flow_run(&s);
}
```

Each `QNX_AB_CASE` line registers a name, the old function (A), the new function (B) and the number of pairs. `my_par_control` compares a function with itself, so it should come back `PAR`.

Inside QNX, `include/qnx_flow_agent.h` does the following for each case:

1. Starts a measuring thread at `SCHED_FIFO` priority 60, pinned to CPU 0 with `ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, ...)`, and reads both settings back.
2. Runs one discarded warm-up pair, then 40 pairs, alternating A-then-B and B-then-A, timing each call with `ClockCycles()`.
3. Sends the raw cycle counts with `MsgSend` to a priority-10 reporter thread, so printing never runs inside the timed loop. It also serves progress at `/dev/qnxflow` through a resource manager.

Run it:

```bash
./qnx-flow ab --suite tests/my_ab_case.c
```

Output from a QEMU TCG (emulated) run:

```text
============================================================================================
                     QNX-FLOW SAME-BOOT A/B REGRESSION REPORT
============================================================================================
 CASE                         | A (old) (µs)   | B (new) (µs)   | RATIO   | P-VALUE   | VERDICT
--------------------------------------------------------------------------------------------
 my_par_control               | 57.18          | 57.18          | 1.00x   | 8.81e-01  | PAR
 my_regression                | 61.50          | 76.83          | 1.25x   | 3.79e-12  | REGRESSION
--------------------------------------------------------------------------------------------
 PAR = no significant change · REGRESSION = B slower beyond the threshold · FASTER = B faster
 AGENT CHECK: OK (policy=FIFO prio=60 reporter=10 runmask=0x1 resmgr=/dev/qnxflow batches=2 os=QNX 8.0.0)
 OVERALL EXIT CODE: 1
============================================================================================
```

How to read it:

- **RATIO** is the median of B divided by the median of A. **P-VALUE** comes from a Mann-Whitney U test on the host.
- The default rule calls a case `REGRESSION` when B is more than 10% slower and p < 0.01.
- **AGENT CHECK** lists what QNX itself reported: FIFO policy, priority 60, reporter priority 10, CPU mask `0x1`, a working `/dev/qnxflow`, one `MsgSend` batch per case, and the release from `uname()`. If any of these is missing, the run fails, because a timing number means nothing unless the OS proves how it ran.

## Catch a lost priority inheritance
Duration: 8:00

Now a real-time example. In `examples/steer_by_wire_ab.c`, three threads share one CPU:

- **Steering control** at priority 60 updates shared torque state under a lock. Its lock wait is what qnx-flow times.
- **Simulated CAN burst** at priority 30 is busy work that runs whenever it is released.
- **Diagnostics logger** at priority 10 holds the same lock while it takes a snapshot.

The refactor under test swaps the lock. Compare the two versions in `examples/steer/torque_mutex.c` and `examples/steer/torque_sem.c`: `pthread_mutex_lock` becomes `sem_wait`, and `pthread_mutex_unlock` becomes `sem_post`.

First, run the functional tests for both versions:

```bash
./qnx-flow test --suite examples/steer_by_wire_functional.c
```

```text
 TEST NAME                        | STATUS   | CYCLES     | LATENCY
--------------------------------------------------------------------
 test_torque_mutex_version        | PASS     | 91,667     | 91.95 µs
 test_torque_semaphore_version    | PASS     | 1,446,458  | 1450.94 µs
--------------------------------------------------------------------
 OVERALL: ALL 2 TESTS PASSED
```

Both pass, so a test-only pipeline would merge the refactor. Now run the same-boot A/B gate:

```bash
./qnx-flow ab --suite examples/steer_by_wire_ab.c
```

```text
 CASE                         | A (old) (µs)   | B (new) (µs)   | RATIO   | P-VALUE   | VERDICT
--------------------------------------------------------------------------------------------
 steer_ctl_same               | 15.46          | 15.57          | 1.01x   | 6.98e-02  | PAR
 steer_refactor_semaphore     | 15.75          | 202.27         | 12.84x  | 1.41e-14  | REGRESSION
--------------------------------------------------------------------------------------------
 AGENT CHECK: OK (policy=FIFO prio=60 reporter=10 runmask=0x1 resmgr=/dev/qnxflow batches=2 os=QNX 8.0.0)
 OVERALL EXIT CODE: 1
```

The steering thread now waits about 13 times longer for its lock. Here is why:

- **With the mutex**, the logger holds the lock and steering asks for it. A QNX mutex has an owner, so QNX boosts the logger to priority 60. The CAN load at 30 can't cut in, the logger finishes, and steering gets the lock quickly.
- **With the semaphore**, there is no owner, so QNX can't boost the logger. The CAN load at 30 preempts the logger, which still holds the lock, and steering waits for all of it.

The suite uses `QNX_AB_CASE_HOOKS` so that setting up this scenario (releasing the logger and the CAN load) happens outside the timer, and only the lock wait is measured.

Restore the mutex and check the fix:

```bash
./qnx-flow ab --suite examples/steer_by_wire_fixed_ab.c
```

```text
 steer_fix_mutex_restored     | 15.92          | 15.94          | 1.00x   | 9.77e-01  | PAR
 OVERALL EXIT CODE: 0
```

`PAR` and exit code `0`: safe to merge.

## Gate merges on the exit code
Duration: 4:00

`qnx-flow ab` exits `0` only when every case is `PAR` or `FASTER` and every agent check passes. It exits `1` on any `REGRESSION`, any case with too few samples (`INSUFFICIENT`), or a failed check, so any CI job can use it as a merge gate.

Write the verdict as JSON for your pipeline:

```bash
./qnx-flow ab --suite examples/steer_by_wire_ab.c --json reports/verdict.json
echo "exit=$?"
```

The JSON holds `verdicts` (ratio, p-value, medians and sample counts per case), `agent` (the checks QNX reported), `agent_failures`, `decision_rule` and `exit_code`.

The merge rule is yours. Add `threshold` and `alpha` to `qnx-flow.json`, for example to block at 5% slower:

```json
"threshold": 0.05,
"alpha": 0.01
```

Negative
: CI runners need a licensed QNX SDP 8.0. The repository's `action.yml` wrapper for self-hosted runners has not been tested.

## Ask your AI coding agent (optional)
Duration: 5:00

qnx-flow also runs as an MCP server, so an AI coding agent can run the same gate. Print a drop-in configuration:

```bash
./qnx-flow mcp --config
```

Add the printed `qnx-flow` entry to your agent's MCP settings (Claude Code, Cursor, Zed, or any MCP-capable agent). The server offers five tools: `qnx_build`, `qnx_run_tests`, `qnx_ab_compare`, `qnx_system_info` and `qnx_benchmark_latency`.

Then ask your agent, for example:

```text
Use the qnx_ab_compare tool on examples/steer_by_wire_ab.c, then read that file.
Is this change safe to merge? Give the verdict with the slowdown ratio and the root cause in the code.
```

The tool returns the same JSON as `ab --json`, marked as an error when the verdict is a regression, so the agent sees that the change is blocked and can read the code to explain why.

## Congratulations
Duration: 1:00

You timed two versions of a function in one QNX 8.0 boot, proved how the measuring thread ran, and caught a refactor that passes its tests but loses priority inheritance.

### What you've learned

- Unit tests answer "is it correct?"; a same-boot A/B gate answers "did it get slower?".
- QNX mutexes inherit priority; semaphores have no owner, so they can't.
- Read back `SCHED_FIFO`, priority and the CPU mask from QNX before trusting a timing number.

### Next steps

- Wrap your own functions with `QNX_AB_CASE`, or `QNX_AB_CASE_HOOKS` when the scenario needs untimed setup.
- Add `--tail` to also check the 95th percentile, for regressions that only hit some calls (it needs at least 100 pairs).
- Try `--arch aarch64le` to run the gate on ARM64 QNX under QEMU.
- Read the [qnx-flow README](https://github.com/prats-2311/qnx-flow) for every command and flag.
