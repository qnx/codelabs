id: measure-fixed-workload-qnx
title: Measure Any Fixed Workload on QNX 8.0 in 15 Minutes
summary: Build a deterministic program with the QNX SDP 8.0 toolchain, boot it inside QNX 8.0 under QEMU, and measure a fixed amount of work two independent ways — wall clock and the QNX cycle counter — then flip real-time scheduling on and measure again.
categories: Getting Started, Real-Time
tags: intermediate
platforms: QEMU
published: 2026-12-12
featured: false
status: published
authors: FITHRIYAH
feedback_link: https://github.com/qnx/codelabs/issues

# Measure Any Fixed Workload on QNX 8.0 in 15 Minutes

## Overview
Duration: 2:00

**What you will do:** build a small deterministic program with the
QNX SDP 8.0 toolchain, boot it inside QNX 8.0 under QEMU, run a
*fixed* amount of work, and read its execution time two independent
ways — wall clock and the QNX cycle counter — then flip real-time
scheduling on and measure again.

**Why this pattern matters:** if the workload is fixed and
deterministic, every run does exactly the same work, so any timing
difference is the operating system, never the program. That is the
whole trick behind latency certification for deadline-driven
systems — and it works for *any* fixed workload, not just the chess
engine used here.

The example workload and all tooling live in the open-source
repository [fithriyah9/qnx-uci-bench](https://github.com/fithriyah9/qnx-uci-bench);
clone it and work from its root throughout this codelab.

### What you'll need

- QNX SDP 8.0 installed (free non-commercial licence via QNX
  Everywhere / myQNX) — this codelab assumes it lives in `~/qnx800`.
- `qemu-system-x86_64` on the host.
- The [qnx-uci-bench repository](https://github.com/fithriyah9/qnx-uci-bench) cloned.
- A QNX 8.0 Quick Start Target Image with the engine inside it.
  Build one with the SDP's `mkqnximage --type=qemu --noprompt` and
  add the compiled `qub-engine-nto` to the data partition (with
  mkqnximage's `local/snippets/data_files.custom` mechanism). The
  image used for this project's evidence is called `disk-qemu`
  below; substitute your own path.

## Build the workload twice
Duration: 3:00

The same C source builds for Linux (parity baseline) and for QNX:

```sh
make                 # gcc -> ./qub-engine
make check           # perft self-test vs published node counts
. ~/qnx800/qnxsdp-env.sh
make -f qnx/Makefile.qnx   # qcc -Vgcc_ntox86_64 -> qnx/qub-engine-nto
```

`make check` must end with `perft self-test: all counts match`.
Those counts (startpos depth 3 = 8,902, depth 4 = 197,281, …) are
published reference values: matching them proves the workload is
bit-exact before you measure anything.

## Boot QNX 8.0 and start the workload
Duration: 2:00

```sh
QNX_IMAGE=/path/to/disk-qemu ./scripts/run-qemu.sh
```

Wait for the guest banner (`QNX noname 8.0.0 … x86_64`) and a root
shell, then start the engine inside the guest:

```sh
/data/qub-engine-nto
```

You are now talking UCI to a program running on QNX. (The script
uses QEMU's `pc` machine type on purpose: the QSTI's disk driver
finds no controller on `q35`.)

## Run a fixed workload in the guest
Duration: 3:00

Correctness first — the same perft checks, now on QNX:

```
position fen rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1
perft 5
```

Expected: `perft 5: 4865609 nodes in … ms` — the count matches the
published value exactly (the milliseconds are your first in-guest
measurement).

Now the measured workload — exactly 100,000 search nodes, no more,
no less:

```
position fen r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1
go nodes 100000
```

## Read the result: cycles and time
Duration: 3:00

The engine answers with one `info` line and a `bestmove`:

```
info depth 4 score cp 80 nodes 100000 time 1328 nps 75300 cycles 1986762720 cps 1496156413
bestmove e2a6
```

Read it like this:

- `time 1328` — wall-clock milliseconds for the search
  (`CLOCK_MONOTONIC`).
- `cycles 1986762720` — raw CPU cycles for the *same* search, from
  QNX's `ClockCycles()` counter.
- `cps 1496156413` — cycles per second, from the QNX system page.

Cross-check them: `cycles / cps = 1986762720 / 1496156413 ≈ 1.328 s`
— the cycle counter and the wall clock agree, so the measurement is
internally consistent. Cycles are the finer instrument: they keep
counting at CPU resolution even when wall-clock timestamps are
coarse, which is why real-time work on QNX is timed this way.

## Flip real-time scheduling on and re-measure
Duration: 2:00

```
setoption name RealTime value true
```

The engine answers `info string realtime: SCHED_FIFO priority 20
applied` — it has just moved its own thread into QNX's
run-to-completion scheduling class via `pthread_setschedparam`.
Repeat the earlier `go nodes 100000` command and compare `time` and
`cycles` with the previous step. Then switch back:

```
setoption name RealTime value false
```

You have just run the exact experiment a developer validating QNX
for a control loop needs: same fixed work, same binary, scheduling
class as the only variable.

## Scale up to a full bench series
Duration: 2:00

One query is an anecdote; a distribution is evidence. The host tool
automates the series — it boots the guest through the serial bridge
and drives the same fixed-work queries from outside:

```sh
python3 host/bench.py --engine ./qub-engine --label linux \
    --engine2 "python3 scripts/qemu-bridge.py --image /path/to/disk-qemu" \
    --label2 qnx-qemu \
    --nodes 100000 --repeats 2 --deadline-ms 1000 \
    --out report-qnx-qemu
```

This writes `report-qnx-qemu.json` / `.html` with p50 / p95 / p99 /
max latency, jitter (p99 − p50) and deadline misses per target.
**p99, max, jitter and misses are the determinism score**; p50 is
just speed. One honesty note: if your host has no KVM, QEMU emulates
the CPU (TCG), so host-observed latencies measure the emulator —
the *in-guest* `time`/`cycles` numbers from the earlier steps are
the QNX measurements. This project's own evidence was gathered
exactly that way; see the `evidence/` folder in the repository.
You can audit every published number in one command from a clean
clone: `python3 scripts/verify_evidence.py` (exit 0 = all
reproduce).

## Where to go next
Duration: 1:00

The workload is interchangeable; the instrument is the product.
Any program that (1) does a fixed, deterministic amount of work per
request and (2) answers over stdio can be measured with this exact
pattern: wrap it behind the same request/response shape, time it
with `ClockCycles()` on QNX, and let the host tool build the
distribution. A control-law evaluation, a signal-processing kernel
or a planner all fit. Start from `src/engine.c` (workload +
instrumentation) and `src/timing.h` (the two clocks) in the
[qnx-uci-bench repository](https://github.com/fithriyah9/qnx-uci-bench),
and read the Reviewer Verification Guide in its top-level
`README.md` to see how every claim in this codelab maps to code and
committed evidence.
