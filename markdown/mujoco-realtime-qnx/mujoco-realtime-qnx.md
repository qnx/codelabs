id: mujoco-realtime-qnx
title: Run MuJoCo Robot Physics in a Real-Time Loop on QNX 8.0
summary: Cross-compile the MuJoCo physics engine for QNX 8.0, prove it with the upstream test suite, and drive a walking robot from a 500 Hz timer pulse with a neural-network brain in a separate process talking over QNX message passing.
categories: Robotics, AI & ML
tags: intermediate
platforms: QEMU
published: 2026-12-12
featured: false
status: published
authors: Darshan Rajagoli
feedback_link: https://github.com/qnx/codelabs/issues

# Run MuJoCo Robot Physics in a Real-Time Loop on QNX 8.0

## Overview
Duration: 3:00

[MuJoCo](https://github.com/google-deepmind/mujoco) is the physics engine behind much of today's robot-learning research. Policies are trained in it, then deployed to real robots. Those robots usually run a real-time OS, but as far as we know MuJoCo had never been built for one.

In this codelab you will:

1. Cross-compile MuJoCo 4.1.0 for QNX 8.0 (x86_64 and aarch64le).
2. Run MuJoCo's own test suite (4,779 tests) on a QNX target and see it pass.
3. Learn about a QNX libc pitfall, `strtod` not correctly rounded, and how the port fixes it.
4. Build `duckrt`: a walking robot whose **body** (MuJoCo physics, 500 Hz) and **brain** (a neural-network policy, 50 Hz) are two QNX processes. A timer **pulse** releases the body every 2 ms, and the body asks the brain with **`MsgSend`**.
5. Measure deadline misses and wake-up latency, and compare them with Linux.

### What you'll need

- A QNX Everywhere (non-commercial) license and QNX SDP 8.0 installed with QNX Software Center
- A Linux host or WSL2 (Ubuntu 22.04+), with `cmake` ≥ 3.24, `git`, `ninja` or `make`
- A QNX 8.0 target: the QEMU x86_64 image made with `mkqnximage` works (use at least 4 GB RAM for the full test suite)
- About 10 GB of disk space and an internet connection (CMake fetches MuJoCo's small dependencies)

### What you'll learn

- How a CMake project with many `FetchContent` dependencies is cross-built in the `qnx-ports` layout
- Which POSIX/libc differences on QNX 8.0 bite C/C++ code, and the minimal fixes
- Periodic real-time release with `timer_create` + `SIGEV_PULSE_INIT` + `MsgReceivePulse`
- Client/server with `name_attach` / `name_open` / `MsgSend` / `MsgReceive` / `MsgReply`

## Get the sources
Duration: 3:00

```bash
mkdir -p ~/qnx-ws && cd ~/qnx-ws
git clone https://github.com/qnx-ports/build-files.git
git clone https://github.com/darshanrajagoli/mujoco-qnx.git
git clone --branch 4.1.0 --depth 1 https://github.com/google-deepmind/mujoco.git
cd mujoco && git apply ../mujoco-qnx/ports/mujoco/qnx-port.patch && cd ..
cp -r mujoco-qnx/ports/mujoco build-files/ports/
```

The patch is small (5 files). It covers:

| File | Why |
|---|---|
| `engine_util_errmem.c` | QNX has `localtime_r`; the `#if` list did not know `__QNX__` |
| `glad.c` | `<link.h>` lives at `<sys/link.h>` on QNX |
| `engine_qnx_strtod.cc` (new) | Correctly rounded `strtod`/`strtof` (see the step "A libc pitfall") |
| `mujoco_qnx.lds` (new) | Exports those two symbols from `libmujoco.so` |
| `CMakeLists.txt` | Wires the two files in on QNX only |

## Cross-compile
Duration: 15:00

```bash
source ~/qnx800/qnxsdp-env.sh
cd ~/qnx-ws/build-files/ports/mujoco
make -C nto-x86_64-o install -j$(nproc)          # x86_64
make -C nto-aarch64-le install -j$(nproc)        # aarch64le (Raspberry Pi 4/5, etc.)
```

The interesting part is `common.mk`. Each flag fixes one specific problem:

```make
-DEXTRA_CMAKE_C_FLAGS="$(CFLAGS) -Dinline=__inline__"   # miniz is C90; QNX headers use 'static inline'
-DEXTRA_CMAKE_CXX_FLAGS="$(CFLAGS) -D_QNX_SOURCE"       # abseil/gtest need POSIX decls
-DLIBM_LIBRARY=$(QNX_TARGET)/$(CPUVARDIR)/lib/libm.so   # libccd's FindLibM misses QNX_TARGET
-DCMAKE_CXX_STANDARD_LIBRARIES=-lregex                  # POSIX regex is a separate lib on QNX
-DCMAKE_GTEST_DISCOVER_TESTS_DISCOVERY_MODE=PRE_TEST    # don't run QNX binaries on the host
```

Positive
: For aarch64, the CMake processor name must be `aarch64le` (that is what `qcc -Vgcc_ntoaarch64le` expects), while the binutils prefix is `ntoaarch64-` without `le`. Mixing them up gives a confusing "compiler is broken" error.

Check the result:

```bash
file $QNX_TARGET/../stage/x86_64/usr/local/lib/libmujoco.so.4.1.0
# ELF 64-bit LSB shared object, x86-64 ... interpreter /usr/lib/ldqnx-64.so.2
```

## Run the upstream tests on QNX
Duration: 15:00

Build with tests on (`BUILD_TESTING=ON make ...`), then copy the library, the plugins, the test binaries and MuJoCo's `test/` and `model/` folders to the target:

```bash
TARGET=root@localhost; P="-P 2222"           # QEMU image with hostfwd 2222->22
ssh -p 2222 $TARGET mkdir -p /data/mj/{bin,lib/mujoco_plugin}
scp $P build/lib/libmujoco.so*          $TARGET:/data/mj/lib/
scp $P build/lib/mujoco_plugin/*.so     $TARGET:/data/mj/lib/mujoco_plugin/
scp $P build/bin/*_test                 $TARGET:/data/mj/bin/
scp $P -r ~/qnx-ws/mujoco/test ~/qnx-ws/mujoco/model $TARGET:/data/mj/
```

On the target, run every test binary from the `test/` folder:

```sh
export LD_LIBRARY_PATH=/data/mj/lib:/data/mj/lib/mujoco_plugin
export MUJOCO_PLUGIN_DIR=/data/mj/lib/mujoco_plugin
cd /data/mj/test
for t in /data/mj/bin/*_test; do $t > /data/mj/$(basename $t).log 2>&1 || echo "FAIL $t"; done
grep -h "^\[  PASSED  \]" /data/mj/*.log | awk '{s+=$4} END {print s " passed"}'
```

Expected: no `FAIL` lines and **4779 passed** (2 tests are skipped upstream on every platform).

Negative
: `package_uri_test` expects its plugin in `MUJOCO_PLUGIN_DIR=/data/mj/lib` (this mirrors MuJoCo's own CTest setup). Two tests allocate more than 2 GB, so give the QEMU VM 4 GB or more.

## A libc pitfall: strtod
Duration: 5:00

The first test run on QNX failed 6 XML round-trip tests by one unit in the last place. The cause: **QNX 8.0's `strtod`/`strtof` are not correctly rounded.**

Try it on your target:

```c
#include <stdio.h>
#include <stdlib.h>
int main(void) { printf("%.9g\n", strtof("2.1", NULL)); }   /* prints 2.10000014, not 2.0999999 */
```

Print 200,000 random doubles with `%.17g` and parse them back: on QNX 8.0 **51% come back different**, and 34% of floats with `%.9g`. On Linux it is 0%. Every model that is saved and re-loaded drifts.

The port adds `engine_qnx_strtod.cc`, a QNX-only `strtod`/`strtof` built on the correctly rounded [fast_float](https://github.com/fastfloat/fast_float) parser. It is exported from `libmujoco.so`, so it also covers C++ streams inside MuJoCo. After the fix: **0 of 200,000** differ.

Positive
: If you port other software that saves and re-loads floating-point text (configs, models, logs), check for the same problem.

## Build duckrt: body and brain
Duration: 10:00

`duckrt` uses the open-source Open Duck Mini v2 robot model and its walking policy. The policy (a small MLP) is exported to plain C and matches the ONNX original to 4.6e-6.

```bash
cd ~/qnx-ws/mujoco-qnx/demo/duckrt
qcc -Vgcc_ntox86_64 -O2 -o duckrt duckrt.c policy.c \
    -I ~/qnx-ws/mujoco/include -L <stage>/x86_64/usr/local/lib -lmujoco -lm
scp -P 2222 duckrt root@localhost:/data/duck/
```

### The brain: a message-passing server

```c
name_attach_t *att = name_attach(NULL, "duckrt-brain", 0);
for (;;) {
    int rcvid = MsgReceive(att->chid, &rq, sizeof rq, NULL);
    if (rcvid == 0) continue;                        /* pulse */
    brain_handle(&rq, &rp);                          /* run the policy */
    MsgReply(rcvid, EOK, &rp, sizeof rp);
}
```

The client blocks in `MsgSend` until the reply arrives. The server runs at the **client's priority** (QNX priority inheritance), so a 60-priority body never waits behind a lower-priority brain.

### The body: released by a timer pulse

```c
SIGEV_PULSE_INIT(&ev, coid, prio, PULSE_TICK, 0);
timer_create(CLOCK_MONOTONIC, &ev, &tid);
/* absolute first expiry on the same grid we measure against */
timer_settime(tid, TIMER_ABSTIME, &it, NULL);
for (;;) {
    MsgReceivePulse(chid, &p, sizeof p, NULL);       /* every 2 ms */
    mj_step(m, d);                                   /* 500 Hz physics */
    if (c % 10 == 0) MsgSend(brain, &rq, sizeof rq, &rp, sizeof rp);   /* 50 Hz brain */
}
```

The body also calls `mlockall()` and runs with `SCHED_FIFO`. It logs each cycle into a pre-allocated buffer, so there is no I/O in the loop.

## Run it and measure
Duration: 5:00

```sh
cd /data/duck/xmls
export LD_LIBRARY_PATH=/data/mj/lib
/data/duck/duckrt brain -p 50 &
/data/duck/duckrt body -m scene_flat_terrain.xml -t 30 -p 60 -o /data/duck/run.csv
```

Output:

```json
{"os":"qnx","cycles":15000,"deadline_misses":...,"worst_wake_late_us":...,"walked_m":2.79,"fell":false}
```

The duck walks about 2.8 m in 30 s on QNX, the same as on Linux, so the port gives the same physics. Now start eight CPU hogs (`sh -c 'while :; do :; done' &`) and run again. The `results/` folder of the repo has the charts and the script (`bench.sh`) to reproduce the Linux comparison.

## Recap
Duration: 1:00

You built MuJoCo for QNX 8.0 on two architectures and verified it with 4,779 upstream tests. You found and fixed a libc rounding problem. You also ran a robot with QNX-native real-time primitives: timer pulses, `MsgSend` with priority inheritance, `SCHED_FIFO` and locked memory.

Next ideas:

- Run on a Raspberry Pi 5 (aarch64le build) instead of QEMU, for real hardware timing
- Replace the duck with your own MJCF model, and the brain with an ONNX Runtime policy (also in `qnx-ports`)
- Use MuJoCo as a model-predictive controller inside a QNX control loop
