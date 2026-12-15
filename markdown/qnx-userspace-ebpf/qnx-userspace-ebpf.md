id: qnx-userspace-ebpf
title: Userspace eBPF and Live Kernel Tracing on QNX OS 8.0
summary: Build, verify, and deploy a microkernel-isolated userspace eBPF runtime and live kernel-trace consumer on QNX OS 8.0 with secpol mandatory mediation, SCHED_SPORADIC isolation, stock driver overlay, and lock-free /dev/shmem telemetry.
categories: Security, Real-Time
tags: advanced
platforms: QEMU, Raspberry Pi 5
feedback_link: https://github.com/bettersandeep/qnx-bpf/issues
published: 2026-12-15
status: published
authors: Sandeep Singh

# Userspace eBPF and Live Kernel Tracing on QNX OS 8.0

## Overview
Duration: 5:00

Linux runs eBPF programs inside ring-0 kernel space because its drivers, filesystems, and network stack live in a monolithic kernel.
On a hard real-time microkernel like QNX OS 8.0, device drivers already run as isolated user-space processes called resource managers.
Every client reaches a driver through kernel-mediated message passing (`MsgSendv` and `MsgReceive`).

In this codelab, you use that microkernel architecture to run verified `clang -target bpf` filters in user space without touching the QNX kernel.
Unlike standalone bytecode demos or single-filter examples, `qnx-bpf` ships four integrated capabilities:
1. A self-contained W^X-safe C11 eBPF VM wired into a `secpol`-enforced QNX resource manager (`qnx-bpfd`).
2. Stock driver interposition: `qnx-bpfd -O -p /dev/random` overlays the stock QNX 8.0 `/dev/random` driver with `_RESMGR_FLAG_BEFORE` and filters real reads with zero driver changes.
3. A live QNX 8.0 kernel-trace consumer (`qnx-bpf-trace`) that attaches to `TraceEvent(_NTO_TRACE_LOGGER_ATTACH / _NTO_TRACE_ALLOCBUFFER / _NTO_TRACE_WAITBUFFER_CPU)`, runs verified BPF probes on live kernel events, and writes `.kev` flight-recorder snapshots that the stock `traceprinter` decodes.
4. Hard real-time isolation using `SCHED_SPORADIC` and `ThreadCtl(_NTO_TCTL_RUNMASK)` on Core 1, plus lock-free `/dev/shmem` telemetry maps and a Verified QNX 8.0 Replay Studio.

Every number in this codelab comes from a recorded run on `QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64` (QEMU `-smp 2`):

| Proof | Recorded result | Evidence file |
|---|---|---|
| VM and verifier suite | 1,168 checks, 0 failed | `evidence/qnx800-live-trace.txt` |
| Mediated read cost | +6.22 us per read (eBPF VM delta) | `evidence/qnx800-qemu-verification.txt` |
| secpol bypass test | Direct open fails with `EPERM` | `evidence/qnx800-qemu-verification.txt` |
| Live kernel trace | 6,839 live events from 8 kernel buffers, `rc=0` | `evidence/qnx800-live-trace.txt` |
| Flight recorder | `.kev` of 2,022 events (35,059 bytes), 1,892 `traceprinter` lines, `rc=0` | `evidence/qnx800-live-trace.txt` |
| Stock `/dev/random` overlay | 64 real random bytes, 4 of 4 BPF calls passed | `evidence/qnx800-stock-driver.txt` |

![Linux Ring-0 eBPF vs QNX OS 8.0 Microkernel-Isolated Userspace eBPF](01-microkernel-ebpf-architecture.svg)

### What you will learn
- How to design a shared C11 ABI that respects QNX's 14-bit `devctl()` size limit using `_Static_assert` and `MsgSendv()`.
- How to compile standalone C eBPF filters with `clang -O2 -target bpf` and enforce a deterministic 1,024-instruction, forward-jump-only static verifier.
- How to build a mediating QNX resource manager (`resmgr_attach`, `iofunc_*`, `ChannelCreate(_NTO_CHF_FIXED_PRIORITY)`) that proxies custom or stock `/dev/*` devices (`-O` overlay mode with `_RESMGR_FLAG_BEFORE`).
- How to enforce mandatory zero-bypass mediation using QNX 8.0 `secpol` (`secpolcompile`, `secpolpush`, `on -T`), returning kernel `EPERM` on direct bypass attempts.
- How to isolate eBPF probe CPU usage on QNX OS 8.0 using `SCHED_SPORADIC` and `ThreadCtl(_NTO_TCTL_RUNMASK)` (replacing discontinued `SCHED_APS`).
- How to interpose a verified filter in front of a stock QNX 8.0 driver (`/dev/random`) with `qnx-bpfd -O` and `_RESMGR_FLAG_BEFORE`.
- How to attach `qnx-bpf-trace` to live QNX 8.0 kernel trace buffers (`TraceEvent`), compute live latency histograms, and dump `.kev` flight-recorder snapshots that the stock `traceprinter` decodes.
- How to stream lock-free telemetry over `/dev/shmem` using a sequence counter and verify CPU core pinning with `tracelogger` and `traceprinter`.

<aside class="positive">
<strong>Try it in your browser first:</strong> Open the interactive 3D + Text web edition of this codelab at <a href="https://qnx-bpf.bettersandeep.com/">https://qnx-bpf.bettersandeep.com/</a>.
The 3D QNX-BPF City shows secpol mediation, <code>SCHED_SPORADIC</code> isolation, the live kernel-trace stream, and the stock <code>/dev/random</code> overlay with the recorded QNX 8.0 numbers.
The Text view has live Verifier and secpol sandboxes.
You can also inspect 5 real QNX OS 8.0 recorded captures in the <a href="https://qnx-bpf.bettersandeep.com/studio/">Live Verified Replay Studio</a>.
</aside>

## Prerequisites, Cross-Compile, and QNX 8.0 QEMU Boot
Duration: 12:00

### What you need
- **QNX Software Development Platform (SDP) 8.0** (free non-commercial license via [QNX Everywhere](https://qnx.software/en/developers/get-started/qnx-everywhere)), providing `qcc` 12.2.0, `secpolcompile`, `mkqnximage`, `tracelogger`, and `traceprinter`.
- **LLVM Clang with the `bpf` backend** (Clang 16+ on Linux or Homebrew LLVM on macOS; the recorded runs used Ubuntu clang 18.1.3).
- **CMake 3.16+**, **Python 3.9+**, and **QEMU `x86_64`** with at least 2 virtual CPUs (or a **Raspberry Pi 5** for `aarch64le`).

<aside class="negative">
<strong>Hardware status:</strong> The <code>aarch64le</code> binaries cross-compile with <code>QCC 12.2.0</code> and 0 warnings.
All runtime proofs in this codelab were recorded on QNX OS 8.0 <code>x86_64</code> QEMU, not on physical Raspberry Pi 5 hardware.
</aside>

<aside class="negative">
<strong>Apple Clang warning:</strong> macOS system <code>clang</code> does not include the <code>bpf</code> backend.
Install LLVM via <code>brew install llvm</code> and add <code>export PATH="/opt/homebrew/opt/llvm/bin:$PATH"</code> to your shell (or build inside an Ubuntu 24.04 container with <code>clang-18</code>).
<code>cli/qnxbpf.py</code> also checks <code>/opt/homebrew/opt/llvm/bin/clang</code> automatically.
</aside>

### Verify your host shell
Source your QNX SDP 8.0 environment and verify every required tool:

```bash
source ~/qnx800/qnxsdp-env.sh
qcc -V 2>&1 | grep -E 'gcc_nto(x86_64|aarch64le)'
clang --print-targets | grep bpf
command -v secpolcompile mkqnximage qemu-system-x86_64
```

### Clone and cross-compile for QNX OS 8.0
Clone the repository and cross-compile all 8 CMake targets (6 QNX executables plus 2 static libraries: `libqnxbpf_vm.a` and `libbpfd_shm.a`) with zero warnings:

```bash
git clone https://github.com/bettersandeep/qnx-bpf.git
cd qnx-bpf

# Target 1: QNX OS 8.0 x86_64 (QEMU)
cmake -S . -B build-qnx-x86_64 \
  -DCMAKE_TOOLCHAIN_FILE=toolchain/qnx-x86_64.cmake \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-qnx-x86_64 -j4

# Target 2: QNX OS 8.0 aarch64le (Raspberry Pi 5)
cmake -S . -B build-qnx-aarch64le \
  -DCMAKE_TOOLCHAIN_FILE=toolchain/qnx-aarch64le.cmake \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-qnx-aarch64le -j4
```

Verify the 6 QNX `x86_64` executables:

```bash
ls -lh build-qnx-x86_64/src/bpfd/qnx-bpfd \
       build-qnx-x86_64/src/bpfd/qnx-bpf-trace \
       build-qnx-x86_64/src/bpfd/qnxbpf-bridge \
       build-qnx-x86_64/src/demo_targets/sensor_backend \
       build-qnx-x86_64/src/demo_targets/rt_control_loop \
       build-qnx-x86_64/tests/vm/test_qnxbpf_vm
```

Recorded sizes for the 5 original executables (built with `QCC 12.2.0`; `qnx-bpf-trace` must also be present):

```text
52K build-qnx-x86_64/src/bpfd/qnx-bpfd
43K build-qnx-x86_64/src/bpfd/qnxbpf-bridge
20K build-qnx-x86_64/src/demo_targets/sensor_backend
24K build-qnx-x86_64/src/demo_targets/rt_control_loop
63K build-qnx-x86_64/tests/vm/test_qnxbpf_vm
```

Compile every eBPF program in `bpf_progs/` (including the 3 kernel-trace probes) with `clang -O2 -target bpf`:

```bash
make -C bpf_progs all
ls bpf_progs/*.bpf.o
```

### Boot QNX OS 8.0 QEMU and start the target stack
Use the bundled 1-command helper script to bake the core binaries into `/data/qnxbpf/` inside a QNX 8.0 QEMU image and boot with port `8765` forwarded to `127.0.0.1:8765`:

```bash
./scripts/qnx8-qemu-demo.sh
```

The helper script stages `sensor_backend`, `qnx-bpfd`, `rt_control_loop`, `qnxbpf-bridge`, `test_qnxbpf_vm`, and `secpol.bin`.
It does not stage the kernel-trace files yet.
Before the live kernel-trace step, copy `qnx-bpf-trace`, the 3 trace probes, and the stock SDP `traceprinter` to `/data/qnxbpf/` on the target (for example with `scp`, or add them to the script's file list):

```bash
scp build-qnx-x86_64/src/bpfd/qnx-bpf-trace \
    bpf_progs/ipc_trace_hist.bpf.o \
    bpf_progs/ipc_reply_hist.bpf.o \
    bpf_progs/flight_trigger.bpf.o \
    "$QNX_TARGET/x86_64/usr/bin/traceprinter" \
    root@<TARGET_IP>:/data/qnxbpf/
```

Inside the QNX OS 8.0 QEMU console, start all four services before running any host CLI commands:

```bash
/data/qnxbpf/sensor_backend &
/data/qnxbpf/qnx-bpfd &
/data/qnxbpf/rt_control_loop &
/data/qnxbpf/qnxbpf-bridge -l 0.0.0.0 -p 8765 &
```

## Designing the QNX 14-Bit devctl() ABI and Bounded Verifier
Duration: 12:00

### Respecting QNX's 14-bit `devctl()` size limit
On QNX OS 8.0, standard `_DCMD_*` macros encode the argument size in 14 bits (maximum **16,383 bytes**).
If a control struct exceeds 16,383 bytes, the overflow bits silently corrupt the direction bits (`_POSIX_DEVDIR_TO` / `_POSIX_DEVDIR_FROM`) of the command code.

To prevent silent ABI corruption, `include/qnxbpf_abi.h` caps programs at **8,192 bytes (1,024 instructions)** and enforces the limit at compile time:

```c
#define QNXBPF_MAX_INSNS       1024U
#define QNXBPF_MAX_PROG_BYTES  (QNXBPF_MAX_INSNS * 8U)

_Static_assert(sizeof(qnxbpf_load_req_t) < 16384U,
               "qnxbpf_load_req_t must fit QNX 14-bit devctl size field");
```

On the transport side, `bpfd_dev_devctl()` in `src/bpfd/bpfd_shm.c` uses `MsgSendv()` with explicit IOVs, and `qnx-bpfd` reads the full client payload with `resmgr_msgread()`.

### Bounded static verification rules
Linux's in-kernel eBPF verifier is tens of thousands of lines of C.
Because `qnx-bpfd` runs in an isolated user-space process, we keep the verifier small, auditable, and strictly deterministic (`src/vm/qnxbpf_verifier.c`):

1. **Program length:** 1 to 1,024 instructions (multiple of 8 bytes, no truncated `LD_IMM64`).
2. **Forward-only control flow:** Every jump target must stay in bounds and jump strictly forward (`target > pc`).
   Because backward jumps are forbidden, a program of `N` instructions executes at most `N` steps.
3. **Register safety:** Only registers `R0..R10` are valid, and `R10` (the 512-byte stack frame pointer) is strictly read-only.
4. **Helper allowlist:** Only 6 O(1) helpers (`1:clock_cycles`, `2:map_inc`, `3:map_update`, `4:map_lookup`, `5:log_event`, `6:get_pid`) are permitted.
5. **No unresolved relocations:** Standalone ELF64 `.bpf.o` objects only; `EXIT` must be the final instruction.
6. **Runtime memory isolation:** Every load and store checks bounds against the 512-byte zeroed stack or `qnxbpf_ctx_t`, and read-only context header fields (`magic..timestamp_cycles`) fault with `EFAULT` if written.

<aside class="positive">
<strong>W^X security by default:</strong> <code>qnx-bpfd</code> runs strictly in W^X-safe interpreter mode (no <code>PROT_WRITE | PROT_EXEC</code> memory pages and no <code>prot_exec</code> secpol ability required).
</aside>

### Run the VM and verifier test suite on QNX OS 8.0
On your QNX 8.0 QEMU target (or host build), run `test_qnxbpf_vm`:

```bash
/data/qnxbpf/test_qnxbpf_vm
```

Verbatim verified output on `QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64`:

```text
random programs: 5919 of 200000 passed the verifier and ran
benchmark: 100000 invocations, cycle counter at 992474822 Hz (not the CPU clock)
  minimal                        2 insns     581.40 cycles/op     597.16 ns/op
  payload filter                 5 insns    1029.03 cycles/op    1037.26 ns/op
  map increment                  4 insns     871.77 cycles/op     878.49 ns/op
  1000 instructions            1000 insns  105795.31 cycles/op  106597.60 ns/op
1168 checks, 0 failed
```

## Writing and Cross-Compiling a `clang -target bpf` Filter
Duration: 10:00

One compiled `.bpf.o` ELF object runs identically on both QNX `x86_64` and QNX `aarch64le` because both targets are little-endian and execute inside the same bytecode VM.

### Inspect `bpf_progs/sensor_guard.bpf.c`
This filter mediates `/dev/sensor0`: reads pass and increment `map[0]`, safe 8-byte sensor writes (`msg_id <= 0x700`, `-1500 <= value <= 1500`) pass, and out-of-range writes are dropped and logged to the event ring:

```c
#include "qnxbpf_helpers.h"

#define MAX_MSG_ID  0x700U
#define MAX_VALUE   1500
#define MIN_VALUE   (-1500)

uint64_t sensor_guard(struct qnxbpf_ctx *ctx)
{
    struct qnxbpf_sensor_frame frame;

    if (ctx->payload_len != sizeof(frame)) {
        if (ctx->op != QNXBPF_OP_WRITE) {
            goto pass;
        }
        qnxbpf_map_inc(QNXBPF_MAP_DROPPED, 1);
        qnxbpf_log_event(QNXBPF_ACTION_DROP, 0, ctx->payload_len);
        return QNXBPF_ACTION_DROP;
    }

    __builtin_memcpy(&frame, ctx->payload, sizeof(frame));

    if (frame.msg_id > MAX_MSG_ID || frame.value > MAX_VALUE || frame.value < MIN_VALUE) {
        qnxbpf_map_inc(QNXBPF_MAP_DROPPED, 1);
        qnxbpf_log_event(QNXBPF_ACTION_DROP, frame.msg_id, (uint64_t)frame.value);
        return QNXBPF_ACTION_DROP;
    }

pass:
    qnxbpf_map_inc(QNXBPF_MAP_PASSED, 1);
    return QNXBPF_ACTION_PASS;
}
```

### Compile, verify, and disassemble with `cli/qnxbpf.py`
Use the `bpftool`-style CLI to compile, verify, and inspect the generated bytecode:

```bash
python3 cli/qnxbpf.py compile bpf_progs/sensor_guard.bpf.c -o /tmp/sensor_guard.bpf.o
python3 cli/qnxbpf.py verify /tmp/sensor_guard.bpf.o
python3 cli/qnxbpf.py dump /tmp/sensor_guard.bpf.o | head -n 8
```

Expected `verify` and `dump` output:

```text
Verdict: PASSED (36 / 1024 instructions, 0 backward jumps, helpers: 2:map_inc, 5:log_event)

Program: sensor_guard (/tmp/sensor_guard.bpf.o, section .text, 36 insns)
0000: (61) dst=r2 src=r1 off=+24 imm=0
0001: (15) dst=r2 src=r0 off=+4 imm=8
...
```

### Hands-on exercise: edit and hot-reload without rebooting
Tighten `MAX_VALUE` in `bpf_progs/sensor_guard.bpf.c` from `1500` to `500`, recompile, verify, and hot-attach it to the live QNX 8.0 target:

```bash
python3 cli/qnxbpf.py compile bpf_progs/sensor_guard.bpf.c -o /tmp/sensor_guard.bpf.o
python3 cli/qnxbpf.py verify /tmp/sensor_guard.bpf.o
python3 cli/qnxbpf.py attach --bridge http://127.0.0.1:8765 --prog /tmp/sensor_guard.bpf.o
```

Expected `attach` output:

```text
Attached sensor_guard to /dev/sensor0 (interpreter), program ID 0
```

Notice the single `pass:` label at the end of `sensor_guard`: keeping a single exit path prevents `clang -O2` from tail-merging two identical `PASS` blocks with a backward jump.

## Building the Mediating Resource Manager
Duration: 14:00

### Private-path mediation architecture
A naive proxy overlays `/dev/sensor0` with `_RESMGR_FLAG_BEFORE`, which misses clients that already hold an open file descriptor or connect directly to the driver's channel.
Instead, `qnx-bpf` uses **private-path mediation**:

1. The backend driver (`sensor_backend`) mounts at a private path (`/dev/priv/sensor0`).
2. `qnx-bpfd` mounts the control device (`/dev/qnx-bpf`, mode `0600`) and the public mediated path (`/dev/sensor0`, mode `0666`).
3. You can mediate **any** QNX `/dev/*` device path with zero C changes using CLI flags:

```bash
# Default mediation (/dev/sensor0 -> /dev/priv/sensor0)
/data/qnxbpf/qnx-bpfd &

# Arbitrary device mediation (example: CAN bus controller)
/data/qnxbpf/qnx-bpfd -p /dev/can0 -b /dev/priv/can0 &
```

### Why `_NTO_CHF_FIXED_PRIORITY` is critical on both servers
By default, QNX resource managers inherit the priority of the calling client thread via priority inheritance.
If a high-priority client sends a message to `qnx-bpfd` or `sensor_backend`, the server thread could inherit that priority and defeat your `SCHED_SPORADIC` isolation budget.

Both `qnx-bpfd` (`src/bpfd/bpfd_main.c`) and `sensor_backend` (`src/demo_targets/sensor_backend.c`) disable client priority inheritance on their data channels:

```c
int chid = ChannelCreate(_NTO_CHF_FIXED_PRIORITY);
if (chid == -1) {
    return errno;
}
dispatch_t *dispatch = dispatch_create_channel(chid, 0);
```

### Reference direct vs. mediated IPC latency on QNX OS 8.0
The table below shows recorded reference measurements from our QNX OS 8.0 (`x86_64` QEMU) verification harness (`evidence/qnx800-qemu-verification.txt`, 500 consecutive reads):

| Path | Condition | Average Latency (QEMU x86_64 TCG) | Delta |
|---|---|---:|---:|
| `/dev/priv/sensor0` | Direct driver read | 64.25 us/read | baseline |
| `/dev/sensor0` | Mediated (no eBPF attached) | 133.74 us/read | +69.49 us (IPC hop) |
| `/dev/sensor0` | Mediated + `sensor_guard` (36 insns) | 139.96 us/read | **+6.22 us (eBPF VM)** |

In the same recorded QNX OS 8.0 run, sending one safe 8-byte write (`msg_id=0x100, value=500`) and one unsafe write (`msg_id=0x900, value=9999`) to `/dev/sensor0` with `sensor_guard` attached produced:

```text
write safe   (msg_id=0x100 value=500): ret=8 errno=0 (No error)
write unsafe (msg_id=0x900 value=9999): ret=-1 errno=13 (Permission denied)
```

## Enforcing Zero Bypass with QNX 8.0 `secpol`
Duration: 12:00

Without a security policy, any root process that knows `/dev/priv/sensor0` can open it directly and bypass your eBPF filters.
QNX OS 8.0 `secpol` enforces default-deny access control on **channel connections** inside the microkernel.

![QNX OS 8.0 secpol Mandatory Mediation Boundary](02-secpol-mediation-boundary.svg)

### Inspect `secpol/qnxbpf.secpol`
Notice two strict QNX `secpol` syntax rules: type identifiers use underscores (never hyphens), and `allow_attach` takes a brace-enclosed path list:

```text
type sensor_drv_t;
type qnx_bpfd_t;
type qnxbpf_bridge_t;
type rt_ctrl_t;
type untrusted_client_t;

allow sensor_drv_t self:ability { pathspace public_channel };
allow_attach sensor_drv_t { /dev/priv/sensor0 };

# No prot_exec ability needed: W^X interpreter runs without RWX pages.
allow qnx_bpfd_t self:ability { pathspace public_channel };
allow_attach qnx_bpfd_t { /dev/qnx-bpf /dev/sensor0 };

# The ONLY channel connect rule to sensor_drv_t.
allow qnx_bpfd_t sensor_drv_t:channel connect;

allow qnxbpf_bridge_t qnx_bpfd_t:channel connect;
allow rt_ctrl_t self:ability { mem_lock };
allow rt_ctrl_t qnx_bpfd_t:channel connect;
allow untrusted_client_t qnx_bpfd_t:channel connect;
```

### Compile and enforce live on QNX OS 8.0
Compile the standalone policy on your host with `secpolcompile` (produces an 880-byte policy; when combined with your system's post-boot launcher rules in `/proc/boot/secpol.bin`, the compiled image policy is 1,120 bytes):

```bash
secpolcompile -o build-qnx-x86_64/secpol.bin secpol/qnxbpf.secpol
```

Place the compiled system policy at `/proc/boot/secpol.bin` in your IFS image (where `on -T` resolves type names), then activate it on the QNX OS 8.0 target with `secpolpush`, launch each server with `on -T`, and run the bypass test as `untrusted_client_t`:

```bash
/data/qnxbpf/secpolpush /proc/boot/secpol.bin
on -T sensor_drv_t /data/qnxbpf/sensor_backend &
on -T qnx_bpfd_t   /data/qnxbpf/qnx-bpfd &

# 1. Direct bypass attempt -> blocked in the QNX kernel with EPERM:
on -T untrusted_client_t -u 1000:1000 /data/qnxbpf/rt_control_loop -b

# 2. Mediated path -> succeeds through qnx_bpfd_t:
on -T untrusted_client_t -u 1000:1000 dd if=/dev/sensor0 bs=16 count=1

# 3. Control device -> blocked by mode 0600 with EACCES:
on -T untrusted_client_t -u 1000:1000 cat /dev/qnx-bpf
```

Verbatim verified output from real QNX OS 8.0 (`evidence/qnx800-qemu-verification.txt`):

```text
# /data/qnxbpf/secpolpush /proc/boot/secpol.bin; echo rc=$?
rc=0

# on -T untrusted_client_t -u 1000:1000 /data/qnxbpf/rt_control_loop -b; echo rc=$?
PASS: secpol denied direct open of /dev/priv/sensor0: Operation not permitted
rc=0

# on -T untrusted_client_t -u 1000:1000 dd if=/dev/sensor0 bs=16 count=1
16 bytes (16 B) copied

# on -T untrusted_client_t -u 1000:1000 cat /dev/qnx-bpf; echo rc=$?
cat: /dev/qnx-bpf: Permission denied
rc=1
```

<aside class="positive">
<strong>Why EPERM vs. EACCES matters:</strong> <code>EACCES</code> on <code>/dev/qnx-bpf</code> comes from POSIX file permissions (mode <code>0600</code>).
<code>EPERM</code> on <code>/dev/priv/sensor0</code> comes from QNX <code>secpol</code> inside the microkernel enforcing channel-type rules independently of file modes.
</aside>

## Proving Real-Time Isolation with `SCHED_SPORADIC`, `RUNMASK`, and `tracelogger`
Duration: 15:00

<aside class="negative">
<strong>QNX OS 8.0 scheduling change:</strong> QNX OS 8.0 discontinued the Adaptive Partitioning Scheduler (<code>SCHED_APS</code>).
Do not write <code>SCHED_APS</code> code for QNX 8.0; use native <code>SCHED_SPORADIC</code>, <code>SCHED_FIFO</code>, <code>ThreadCtl(_NTO_TCTL_RUNMASK)</code>, and <code>_NTO_CHF_FIXED_PRIORITY</code> instead.
</aside>

![QNX OS 8.0 Hard Real-Time Isolation with SCHED_SPORADIC and RUNMASK](03-sched-sporadic-isolation.svg)

### Configure isolation live from the host CLI
Attach the 651-instruction `stress_probe.bpf.o`, enable `SCHED_SPORADIC` (15 ms budget per 100 ms period, Core 1 affinity), and inspect live telemetry:

```bash
python3 cli/qnxbpf.py compile bpf_progs/stress_probe.bpf.c -o /tmp/stress_probe.bpf.o
python3 cli/qnxbpf.py attach --bridge http://127.0.0.1:8765 --prog /tmp/stress_probe.bpf.o
python3 cli/qnxbpf.py sporadic --bridge http://127.0.0.1:8765 --enable --budget-ms 15 --period-ms 100
python3 cli/qnxbpf.py status --bridge http://127.0.0.1:8765
```

Expected `status` excerpt on QNX OS 8.0 (`evidence/qnx800-qemu-verification.txt`):

```text
Programs
  ID  NAME          TARGET        MODE         INSNS  CALLS  PASS   DROP  INJECT  MAX CYCLES
  --  ------------  ------------  -----------  -----  -----  -----  ----  ------  ----------
  0   sensor_guard  /dev/sensor0  interpreter  36     31251  31250  1     0       4094750
  1   stress_probe  /dev/sensor0  interpreter  651    30749  30749  0     0       1710500
```

### Verify kernel scheduling with `pidin` and `tracelogger`
On the QNX OS 8.0 target (`-smp 2`), inspect thread policies with `pidin` and record a 1-second kernel trace with `tracelogger`:

```bash
pidin -F "%a %b %N %p %H %c" | grep -E "pid|sensor_backend|qnx-bpfd|rt_control_loop|qnxbpf-bridge"
tracelogger -n 1 -s 1 -f /tmp/qnxbpf.kev
traceprinter -f /tmp/qnxbpf.kev | grep THRUNNING | head -n 30
```

Verbatim verified output from real QNX OS 8.0 (`evidence/qnx800-tracelogger.txt`):

```text
     pid tid name               prio ExtSched                     code
  380930   1 sensor_backend      10r                             1016K
  393232   1 qnx-bpfd            10r                             1040K
  393232   2 qnx-bpfd             8s                             1040K
  393232   3 qnx-bpfd             8s                             1040K
  405522   1 rt_control_loop     50f                             1020K
```

And the matching QNX Neutrino 2.8.0 `traceprinter` kernel events:

```text
=== rt_control_loop (tid:1 = 1 kHz FIFO-50 loop pinned to CPU:00) ===
t:0x5957730de CPU:00 THREAD :THRUNNING pid:405522 tid:1
t:0x595b8a319 CPU:00 THREAD :THRUNNING pid:405522 tid:1

=== qnx-bpfd workers (tid:2 & tid:3 pinned to CPU:01, SCHED_SPORADIC 8s) ===
t:0x595862ada CPU:01 THREAD :THRUNNING pid:393232 tid:3
t:0x595b2b6a9 CPU:01 THREAD :THRUNNING pid:393232 tid:2

=== sensor_backend (fixed priority 10r, CPU:01) ===
t:0x595c5d367 CPU:01 THREAD :THRUNNING pid:380930 tid:1
```

Notice all three proofs in one capture:
1. `rt_control_loop` tid 1 runs at **`50f`** (`SCHED_FIFO`) exclusively on **`CPU:00`**.
2. `qnx-bpfd` worker tids 2 and 3 drop to **`8s`** (`SCHED_SPORADIC` low priority) on **`CPU:01`** when their 15 ms / 100 ms budget exhausts.
3. `sensor_backend` stays fixed at **`10r`** (`_NTO_CHF_FIXED_PRIORITY`) on **`CPU:01`**.

<aside class="negative">
<strong>Honest QEMU TCG caveat:</strong> Software-emulated QEMU TCG adds ~1.7 to 3.7 ms of host-timer jitter to a 1 ms virtual tick in both modes (recorded QEMU runs: unisolated Mode A <code>p50=1,769 us</code>, <code>probe_core=0</code>; isolated Mode B <code>p50=2,490 us</code>, <code>ticks</code> reset on switch, <code>probe_core=1</code>).
QEMU proves functional <code>SCHED_SPORADIC</code> throttling (<code>8s</code> in <code>pidin</code>), <code>RUNMASK</code> CPU separation (<code>CPU:00</code> vs <code>CPU:01</code> in <code>tracelogger</code>), stats reset, and 31,251 live BPF calls; deploy the cross-compiled <code>aarch64le</code> binaries on bare-metal Raspberry Pi 5 hardware for sub-100 us hard-RT jitter measurements.
</aside>

## Interposing a Stock QNX 8.0 Driver (`/dev/random`) with Zero Driver Changes
Duration: 10:00

Private-path mediation needs a driver that you can move to `/dev/priv/*`.
A stock QNX 8.0 driver such as `/dev/random` already owns its public path, and you cannot rebuild it.
`qnx-bpfd -O` (overlay mode) interposes on that driver without changing it.

### How overlay mode works
In `src/bpfd/bpfd_main.c`, overlay mode runs two calls in a fixed order:

1. `qnx-bpfd` opens the stock `/dev/random` **before** it attaches, so its backend file descriptor connects to the real driver and never to itself.
2. `qnx-bpfd` calls `resmgr_attach(..., _RESMGR_FLAG_BEFORE)` on the same path.
   The QNX path manager now resolves new opens of `/dev/random` to `qnx-bpfd` first.

Every new client read goes through the verified BPF program, and `qnx-bpfd` forwards it to the stock driver on its saved descriptor.

### Attach a filter to stock `/dev/random`
Stop any running `qnx-bpfd` and `qnxbpf-bridge` instances first, because the overlay instance also serves `/dev/qnx-bpf`.
Record the stock device node, then start the overlay and the bridge on the QNX OS 8.0 target:

```bash
slay -f qnx-bpfd qnxbpf-bridge
ls -l /dev/random
/data/qnxbpf/qnx-bpfd -O -p /dev/random &
/data/qnxbpf/qnxbpf-bridge -l 0.0.0.0 -p 8765 &
```

On the host, attach the same `sensor_guard.bpf.o` from the earlier step to `/dev/random`:

```bash
python3 cli/qnxbpf.py attach --bridge http://127.0.0.1:8765 --prog /tmp/sensor_guard.bpf.o --target /dev/random
```

On the target, read 64 bytes as 4 reads of 16 bytes, then check the live counters from the host:

```bash
# QNX target:
dd if=/dev/random bs=16 count=4 2>/tmp/dd.err | od -tx1; cat /tmp/dd.err

# Host:
python3 cli/qnxbpf.py status --bridge http://127.0.0.1:8765
```

Verified output from real QNX OS 8.0 (`evidence/qnx800-stock-driver.txt`; the bridge start line is skipped):

```text
# ls -l /dev/random
crw-rw-r--  1 root root 0,   1 2026-12-15 14:45 /dev/random

# /data/qnxbpf/qnx-bpfd -O -p /dev/random &
qnx-bpfd: serving /dev/qnx-bpf and /dev/random (overlay BEFORE /dev/random)

$ python3 cli/qnxbpf.py attach --bridge http://127.0.0.1:8765 --prog /tmp/sensor_guard.bpf.o --target /dev/random
Attached sensor_guard to /dev/random (interpreter), program ID 0

# dd if=/dev/random bs=16 count=4 2>/tmp/dd.err | od -tx1; cat /tmp/dd.err
0000000 d7 8c 71 5a 0d 7f 4e 7c ad af 68 a7 a1 59 e9 dd
0000020 2b 79 e4 77 be 7e 72 f9 5e 25 28 a0 d5 45 61 c7
0000040 0a 91 8d a4 e2 f0 a7 f5 98 05 8d d4 64 83 ee a0
0000060 81 28 bf 67 70 1a 1b 25 4a 3c 5d 7d ea b6 74 cf
0000100
4+0 records in
4+0 records out
64 bytes (64 B) copied, 0.041 s, 1.5 K/s

$ python3 cli/qnxbpf.py status --bridge http://127.0.0.1:8765
Programs
  ID  NAME          TARGET       MODE         INSNS  CALLS  PASS  DROP  INJECT  MAX CYCLES
  --  ------------  -----------  -----------  -----  -----  ----  ----  ------  ----------
  0   sensor_guard  /dev/random  interpreter  36     4      4     0     0       4119083

Maps (/dev/shmem/qnxbpf_maps)
  SLOT  VALUE  USE
  ----  -----  -------------
  0     4      frames passed
```

Notice three facts in this capture:
1. The client gets 64 real random bytes from the stock driver, so the overlay is transparent.
2. `CALLS=4` and `PASS=4` match the 4 reads of 16 bytes: the VM ran once on each read.
3. Map slot 0 is `4` because `sensor_guard` passes reads that are not 8-byte writes and increments `QNXBPF_MAP_PASSED`.

<aside class="negative">
<strong>Overlay mode is not zero-bypass mediation:</strong> <code>_RESMGR_FLAG_BEFORE</code> only catches new opens after <code>qnx-bpfd</code> attaches.
A client that already holds a descriptor, or that connects to the driver's channel directly, skips the filter.
Use overlay mode to observe and filter stock drivers that you cannot move.
Use private-path mediation plus <code>secpol</code> when you need a guarantee that no client can go around the filter.
</aside>

When you are done, stop the overlay instance and restart the default stack:

```bash
slay -f qnx-bpfd qnxbpf-bridge
/data/qnxbpf/qnx-bpfd &
/data/qnxbpf/qnxbpf-bridge -l 0.0.0.0 -p 8765 &
```

## Live QNX 8.0 Kernel-Trace eBPF and the `.kev` Flight Recorder
Duration: 15:00

Linux users run `bpftrace` to attach small programs to kernel events.
QNX OS 8.0 already records kernel events (thread state changes, kernel calls, message passing, interrupts) into trace buffers in the instrumented microkernel.
`qnx-bpf-trace` consumes those buffers live and runs a verified BPF program on every event, in user space, with no kernel changes.

### How `qnx-bpf-trace` works
`src/bpfd/trace_consumer.c` does five things:

1. It verifies the `.bpf.o` probe with the same static verifier as `qnx-bpfd` and runs it in the W^X interpreter.
2. It pins itself to Core 1 with `ThreadCtl(_NTO_TCTL_RUNMASK)` and runs under `SCHED_SPORADIC` (15 ms budget per 100 ms period, low priority 8), so a busy probe cannot starve Core 0.
3. It attaches to the kernel trace ring with `TraceEvent(_NTO_TRACE_LOGGER_ATTACH)` and `_NTO_TRACE_ALLOCBUFFER`, then waits for full buffers with `_NTO_TRACE_WAITBUFFER_CPU`.
4. For each 16-byte kernel event, it fills a `qnxbpf_trace_rec` (event class, event id, CPU, data words) and calls the probe.
   Probes update the same lock-free `/dev/shmem/qnxbpf_maps` as `qnx-bpfd`.
5. It keeps the last kernel buffers in a memory ring.
   When a probe returns `QNXBPF_ACTION_DROP`, it writes that ring to disk as a `.kev` file with a standard QNX trace header, so the stock `traceprinter` can decode it.

Usage:

```text
qnx-bpf-trace -p <probe.bpf.o> [-s seconds] [-o flight-dump.kev]
```

<aside class="negative">
<strong>One trace logger at a time:</strong> <code>qnx-bpf-trace</code> attaches as the kernel trace logger.
Stop <code>tracelogger</code> before you start it, and do not run two <code>qnx-bpf-trace</code> instances together.
</aside>

### Probe 1: count live kernel events (`ipc_trace_hist.bpf.c`, 24 insns)
This probe counts all events, then splits them by class (message passing, thread, kernel call) and by CPU into map slots 40 to 45:

```c
uint64_t ipc_trace_hist(struct qnxbpf_ctx *ctx)
{
    struct qnxbpf_trace_rec rec;

    if (ctx->payload_len < sizeof(rec)) {
        return QNXBPF_ACTION_PASS;
    }

    __builtin_memcpy(&rec, ctx->payload, sizeof(rec));
    qnxbpf_map_inc(QNXBPF_MAP_TRACE_TOTAL, 1);

    if (rec.ev_class == QNXBPF_TRACE_CLASS_COMM) {
        qnxbpf_map_inc(QNXBPF_MAP_TRACE_COMM, 1);
    } else if (rec.ev_class == QNXBPF_TRACE_CLASS_THREAD) {
        qnxbpf_map_inc(QNXBPF_MAP_TRACE_THREAD, 1);
    } else if (rec.ev_class == QNXBPF_TRACE_CLASS_KERCALL) {
        qnxbpf_map_inc(QNXBPF_MAP_TRACE_KERCALL, 1);
    }

    if (rec.cpu == 0U) {
        qnxbpf_map_inc(QNXBPF_MAP_TRACE_CPU0, 1);
    } else {
        qnxbpf_map_inc(QNXBPF_MAP_TRACE_CPU1, 1);
    }

    return QNXBPF_ACTION_PASS;
}
```

Run it for 2 seconds on the QNX OS 8.0 target:

```bash
/data/qnxbpf/qnx-bpf-trace -p /data/qnxbpf/ipc_trace_hist.bpf.o -s 2; echo rc=$?
```

Verbatim verified output (`evidence/qnx800-live-trace.txt`):

```text
qnx-bpf-trace: verified /data/qnxbpf/ipc_trace_hist.bpf.o (24 insns, W^X interpreter)
qnx-bpf-trace: kernel delivered buf_idx=0 (cpu=0, num_events=1011)
qnx-bpf-trace: kernel delivered buf_idx=1 (cpu=0, num_events=1011)
qnx-bpf-trace: consumed 8 kernel buffers, 6839 live events, 0 triggers
qnx-bpf-trace: /dev/shmem maps: total=6839 comm=226 thread=4200 kercall=1450 cpu0=3611 cpu1=3228 triggers=0
rc=0
```

The probe saw 6,839 live non-continuation kernel events in 2 seconds, split across CPU 0 (3,611) and CPU 1 (3,228).

### Probe 2: live log2 inter-event latency histogram (`ipc_reply_hist.bpf.c`, 60 insns)
This probe stores the previous event timestamp in map slot 47, computes the delta to the current event, and increments one of 16 log2 buckets (slots 16 to 31).
It finds the bucket with 4 fixed compare-and-shift steps instead of a loop, so the verifier accepts it as forward-only code:

```c
    delta = now_ts - prev_ts;
    if (delta > 0xFFFFU) {
        delta = 0xFFFFU;
    }
    if (delta >= 256U) { bucket += 8U; delta >>= 8; }
    if (delta >= 16U)  { bucket += 4U; delta >>= 4; }
    if (delta >= 4U)   { bucket += 2U; delta >>= 2; }
    if (delta >= 2U)   { bucket += 1U; }

    qnxbpf_map_inc(QNXBPF_MAP_LATENCY_BASE + bucket, 1);
```

```bash
/data/qnxbpf/qnx-bpf-trace -p /data/qnxbpf/ipc_reply_hist.bpf.o -s 2; echo rc=$?
```

Verified output (excerpt from `evidence/qnx800-live-trace.txt`; the 2 `kernel delivered` lines and the zeroed `maps:` summary line are skipped):

```text
qnx-bpf-trace: verified /data/qnxbpf/ipc_reply_hist.bpf.o (60 insns, W^X interpreter)
qnx-bpf-trace: consumed 8 kernel buffers, 6785 live events, 0 triggers
qnx-bpf-trace: /dev/shmem latency hist[0..15]: b0=0 b1=0 b2=0 b3=0 b4=0 b5=0 b6=0 b7=0 b8=213 b9=110 b10=74 b11=830 b12=1549 b13=1362 b14=1171 b15=1456
rc=0
```

Bucket `bN` counts deltas from `2^N` to `2^(N+1) - 1` trace clock cycles.
Bucket 15 also holds every delta that is larger than `0xFFFF` cycles, because the probe clamps it.

### Probe 3: flight recorder trigger (`flight_trigger.bpf.c`, 29 insns)
This probe counts message-passing (COMM) events.
When the count reaches 20, it fires once: it increments the trigger slot, logs the event, and returns `QNXBPF_ACTION_DROP`, which tells `qnx-bpf-trace` to dump its buffer ring:

```c
#define TRIGGER_IPC_THRESHOLD 20U

    if (rec.ev_class == QNXBPF_TRACE_CLASS_COMM) {
        uint64_t comm_count = qnxbpf_map_inc(QNXBPF_MAP_TRACE_COMM, 1);
        if (comm_count >= TRIGGER_IPC_THRESHOLD &&
            qnxbpf_map_lookup(QNXBPF_MAP_TRACE_TRIGGERS) == 0) {
            qnxbpf_map_inc(QNXBPF_MAP_TRACE_TRIGGERS, 1);
            qnxbpf_log_event(QNXBPF_ACTION_DROP, rec.ev_id, comm_count);
            return QNXBPF_ACTION_DROP;
        }
    }
```

Run it with `-o`, then decode the dump with the stock SDP `traceprinter`:

```bash
/data/qnxbpf/qnx-bpf-trace -p /data/qnxbpf/flight_trigger.bpf.o -s 2 -o /tmp/qnxbpf-flight.kev; echo rc=$?
ls -lh /tmp/qnxbpf-flight.kev
/data/qnxbpf/traceprinter -f /tmp/qnxbpf-flight.kev > /tmp/tp.out 2>&1; echo rc=$?; wc -l /tmp/tp.out; head -n 40 /tmp/tp.out
```

Verified output (excerpt from `evidence/qnx800-live-trace.txt`; `...` marks skipped lines, and some header and event lines are skipped):

```text
qnx-bpf-trace: verified /data/qnxbpf/flight_trigger.bpf.o (29 insns, W^X interpreter)
qnx-bpf-trace: FLIGHT RECORDER TRIGGERED -> wrote valid .kev (2022 events, 35059 bytes) to /tmp/qnxbpf-flight.kev
qnx-bpf-trace: consumed 8 kernel buffers, 6794 live events, 1 triggers
qnx-bpf-trace: /dev/shmem maps: total=6794 comm=338 thread=0 kercall=0 cpu0=0 cpu1=0 triggers=1
rc=0

-rw-r--r--  1 root root 34K 2026-12-15 15:27 /tmp/qnxbpf-flight.kev

rc=0
1892 /tmp/tp.out
TRACEPRINTER version 1.02
TRACEPARSER LIBRARY version 1.02
 -- HEADER FILE INFORMATION -- 
       TRACE_FILE_NAME:: /tmp/qnxbpf-flight.kev
       TRACE_VER_MAJOR:: 2
       TRACE_VER_MINOR:: 01
   TRACE_LITTLE_ENDIAN:: TRUE
        TRACE_ENCODING:: 16 byte events
  TRACE_CYCLES_PER_SEC:: 994839379
         TRACE_CPU_NUM:: 2
         TRACE_SYSNAME:: QNX
     TRACE_SYS_RELEASE:: 8.0.0
 -- KERNEL EVENTS -- 
t:0x8544ea182 CPU:00 CONTROL         :BUFFER             sequence = 1, num_events = 1011
t:0x8544ea182 CPU:00 THREAD          :THRUNNING          pid:1 tid:3 
t:0x8545d935b CPU:00 INTERRUPT       :INT_DELIVER       intr_id:0x80010000(2147549184)
t:0x8545e0ba3 CPU:00 SYSTEM          :TIMER              pid:585744 tid:1 timer_id:-1 flags:0x00000003 ACTIVE ABSOLUTE
t:0x8545ea4cb CPU:00 KER_CALL        :TIMER_TIMEOUT/75   timeout_flags:0x80001000 ntime(sec):35
...
```

Notice four facts in this capture:
1. The probe fired exactly once (`triggers=1`) and the dump holds 2 full kernel buffers (2 x 1,011 = 2,022 events).
2. The stock `traceprinter` accepts the file (`rc=0`) and decodes it into 1,892 lines of real `THREAD`, `INTERRUPT`, `SYSTEM:TIMER`, and `KER_CALL` events.
3. The header reports 2 CPUs, `uname()` target metadata (`QNX`, `noname`, `8.0.0`, `x86pc`), and the 994.8 MHz trace clock.
4. In the recorded trace runs, the existing VM and verifier suite also passed again on the same image: `1168 checks, 0 failed`.

### Hands-on exercise: tune the flight-recorder threshold
Change `TRIGGER_IPC_THRESHOLD` in `bpf_progs/flight_trigger.bpf.c` from `20U` to `200U`, rebuild, verify, copy, and run again:

```bash
make -C bpf_progs flight_trigger.bpf.o
python3 cli/qnxbpf.py verify bpf_progs/flight_trigger.bpf.o
scp bpf_progs/flight_trigger.bpf.o root@<TARGET_IP>:/data/qnxbpf/
# QNX target:
/data/qnxbpf/qnx-bpf-trace -p /data/qnxbpf/flight_trigger.bpf.o -s 2 -o /tmp/qnxbpf-flight.kev; echo rc=$?
```

Predict the result before you run it.
The recorded runs saw about 520 COMM events in 2 seconds, so a threshold of 200 still fires, but later in the run.
A threshold above the COMM count of your run never fires, and `qnx-bpf-trace` writes no `.kev` file.

<aside class="negative">
<strong>Honest caveat:</strong> Under QEMU TCG, the trace clock and event rates are emulated, so use the histogram to compare runs on the same target, not as absolute hardware latency.
</aside>

## Lock-Free `/dev/shmem` Telemetry, Studio, Troubleshooting, and Limits
Duration: 10:00

### Lock-free seqlock shared memory (`/dev/shmem/qnxbpf_maps`)
The real-time control loop must never block waiting on an HTTP dashboard.
`src/bpfd/bpfd_shm.c` maps a 21,472-byte `qnxbpf_shm_state_t` struct in `/dev/shmem/qnxbpf_maps` protected by an atomic sequence counter (`seq`):
- Writers increment `seq` to an odd number before writing and to an even number after writing.
- Readers (`qnxbpf-bridge`) copy a consistent snapshot without ever taking a lock that blocks `rt_control_loop`.
- `rt_control_loop` uses `bpfd_shm_try_write_lock()` and skips publishing on contention so it never misses a tick.

Launch the bridge on QNX and Studio on your host:

```bash
# On QNX OS 8.0 target:
/data/qnxbpf/qnxbpf-bridge -l 0.0.0.0 -p 8765 &

# On host:
python3 studio/server.py --port 8080 --bridge http://<TARGET_IP>:8765
# Open http://localhost:8080
```

Or boot the entire QNX 8.0 QEMU stack in one command using `scripts/qnx8-qemu-demo.sh`.

### Zero-reboot fault injection (`chaos_fault.bpf.c`)
Another high-value use of `qnx-bpf` is testing recovery paths (such as QNX High Availability Manager watchdogs) without rebuilding a driver.
`bpf_progs/chaos_fault.bpf.c` injects `EIO` (`errno=5`) on every 5th write or `devctl` using the atomic return value of `qnxbpf_map_inc()`:

```c
#include "qnxbpf_helpers.h"

#define FAULT_INTERVAL  5U
#define FAULT_ERRNO     5 /* EIO */

uint64_t chaos_fault(struct qnxbpf_ctx *ctx)
{
    if (ctx->op != QNXBPF_OP_WRITE && ctx->op != QNXBPF_OP_DEVCTL) {
        return QNXBPF_ACTION_PASS;
    }
    uint64_t count = qnxbpf_map_inc(QNXBPF_MAP_FAULT_COUNT, 1);
    if (count % FAULT_INTERVAL != 0) {
        return QNXBPF_ACTION_PASS;
    }
    ctx->inject_errno = FAULT_ERRNO;
    qnxbpf_log_event(QNXBPF_ACTION_INJECT_ERR, FAULT_ERRNO, count);
    return QNXBPF_ACTION_INJECT_ERR;
}
```

Compile, probe target features, and hot-attach `chaos_fault`:

```bash
python3 cli/qnxbpf.py feature --bridge http://127.0.0.1:8765
python3 cli/qnxbpf.py compile bpf_progs/chaos_fault.bpf.c -o /tmp/chaos_fault.bpf.o
python3 cli/qnxbpf.py attach --bridge http://127.0.0.1:8765 --prog /tmp/chaos_fault.bpf.o
```

Expected `feature` output:

```text
qnx-bpf runtime features (bpftool-style capability matrix):
  max_insns:      1024
  max_prog_bytes: 8192
  exec_modes:     interpreter (W^X default; JIT codegen reserved)
  helpers:        1:clock_cycles, 2:map_inc, 3:map_update, 4:map_lookup, 5:log_event, 6:get_pid
  isolation:      QNX secpol mandatory mediation + SCHED_SPORADIC + RUNMASK
  target_os:      QNX OS 8.0
  target_arch:    x86_64
```

### Troubleshooting: 3 Real Errors and How to Fix Them

1. **`secpolcompile` rejects your policy with a syntax error on type names:**
   - *Cause:* QNX `secpol` does not allow hyphens in type identifiers (for example `qnx-bpfd_t`) and requires braces around `allow_attach` paths.
   - *Fix:* Use underscores (`qnx_bpfd_t`) and brace lists (`allow_attach qnx_bpfd_t { /dev/sensor0 /dev/qnx-bpf };`).

2. **Verifier rejects a loop-free C filter with `backward jump (offset -N)`:**
   - *Cause:* `clang -O2` tail-merged two identical `return QNXBPF_ACTION_PASS;` blocks by emitting a backward jump from the bottom block to the top block.
   - *Fix:* Consolidate identical exits into a single `pass:` label at the bottom of the function so every branch jumps strictly forward.

3. **`DCMD_QNXBPF_LOAD` fails with `EBADMSG` or silent corruption on QNX:**
   - *Cause:* The struct passed to `devctl()` exceeded 16,383 bytes (14-bit size field overflow).
   - *Fix:* Keep `sizeof(qnxbpf_load_req_t) < 16384U` (enforced via `_Static_assert`), send with `MsgSendv()`, and read the full payload with `resmgr_msgread()`.

### Limits
- **No native JIT yet:** `qnx-bpfd` and `qnx-bpf-trace` run only the W^X-safe interpreter (no `PROT_WRITE | PROT_EXEC` pages). An x86_64 and AArch64 JIT with W^X `mprotect` and I-cache invalidation is planned work.
- **No program signing yet:** `.bpf.o` objects are verified but not cryptographically signed. Ed25519 signature checks before load are planned work. Until then, protect `/dev/qnx-bpf` (mode `0600`) and the bridge port.
- **QEMU TCG, not bare metal:** All runtime proofs were recorded on QNX OS 8.0 `x86_64` QEMU. TCG adds about 1.7 to 3.7 ms of host-timer jitter, so the latency numbers show function and relative cost, not hard real-time bounds. `aarch64le` binaries cross-compile with 0 warnings but were not run on physical Raspberry Pi 5 hardware.
- **Overlay mode is best effort:** `-O` with `_RESMGR_FLAG_BEFORE` does not catch clients that opened the stock driver before `qnx-bpfd` attached. Use private-path mediation plus `secpol` for zero bypass.
- **Bounded programs only:** 1,024 instructions, forward jumps only, and 6 helpers. Programs cannot loop.

### Next steps
- **Interactive 3D + Text web edition (3D QNX-BPF City, live Linux vs. QNX crash simulator, Lab Plant):** [https://qnx-bpf.bettersandeep.com/](https://qnx-bpf.bettersandeep.com/)
- **Hosted Verified QNX 8.0 Replay Studio (zero install):** [https://qnx-bpf.bettersandeep.com/studio/](https://qnx-bpf.bettersandeep.com/studio/)
- **Full MIT-licensed source & raw QNX 8.0 logs:** [https://github.com/bettersandeep/qnx-bpf](https://github.com/bettersandeep/qnx-bpf)
