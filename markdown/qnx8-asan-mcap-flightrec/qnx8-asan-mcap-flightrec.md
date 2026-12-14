id: qnx8-asan-mcap-flightrec
title: Catching Memory Bugs & Crashes in QNX 8.0 Resource Managers with ASan, UBSan & Foxglove MCAP
summary: Learn how to instrument QNX 8.0 C/C++ processes with AddressSanitizer and UBSan in QEMU, detect abrupt ASan/SIGSEGV crashes via microkernel disconnect pulses, and seal LZ4-compressed Foxglove MCAP black-box recordings.
categories: Debugging, Porting & Open Source
tags: intermediate
platforms: QEMU, Ubuntu, Windows (WSL)
published: 2026-12-10
featured: false
status: published
authors: QNX-MCAP Contributors
feedback_link: https://github.com/qnx/codelabs/issues

# Catching Memory Bugs & Crashes in QNX 8.0 Resource Managers with ASan, UBSan & Foxglove MCAP

## Overview
Duration: 3:00

Safety-critical robotics and automotive software on **QNX OS 8.0** relies on isolated user-space processes communicating through **resource managers** (`/dev/*`). Even with microkernel fault isolation, two engineering failures regularly ruin field deployments:

1. **Memory corruption** (out-of-bounds writes, heap overflows, undefined integer arithmetic) inside C/C++ clients or services.
2. **Silent telemetry loss when an untrusted process dies abruptly** (via AddressSanitizer abort, `SIGSEGV`, or `kill -9`), leaving half-written logs with no record of the moments leading up to the crash.

In this codelab, you will use **QNX SDP 8.0** in **QEMU** (no physical board required) to:

- Instrument a QNX 8.0 C++17 binary with **AddressSanitizer (`-fsanitize=address`)** and **UndefinedBehaviorSanitizer (`-fsanitize=undefined`)** using `q++`, including the two QNX-specific steps required on target (`-lasan -lubsan` and `on -ad`) plus two no-runtime alternatives (`-fsanitize-undefined-trap-on-error` and QNX `librcheck`).
- Build and install the **[Foxglove MCAP](https://github.com/foxglove/mcap)** QNX 8.0 port (`ports/mcap`) with **LZ4 + Zstd** chunk compression and verify it with `mcap_qnx_tests` and `qnx_mcap_info --verify-crc`.
- Connect an **ASan-instrumented AI planner** (`ai_planner_asan`) to a native QNX 8.0 **`/dev/flightrec` resource manager**: trigger a live heap-buffer-overflow so **ASan kills the planner**, watch the Neutrino kernel deliver `_PULSE_CODE_DISCONNECT` into `io_funcs.close_ocb`, and inspect the sealed `.mcap` black-box recording in 3D.

### What you'll need

- A **myQNX** account with a free non-commercial **[QNX Everywhere](https://www.qnx.com/products/everywhere/)** SDP 8.0 license *(see the official [Get a Non-Commercial QNX License](https://qnx.github.io/codelabs/) codelab)*.
- An Ubuntu 22.04/24.04 Linux host or **Windows 11 with WSL2 (Ubuntu)** and QEMU (`qemu-system-x86_64`) *(see the official [QSTI QEMU on Ubuntu](https://qnx.github.io/codelabs/) or [QSTI QEMU on WSL](https://qnx.github.io/codelabs/) codelabs)*.
- Host tools: `git`, `cmake`, `make`, `python3`, `curl`, `openssh-client`, `lz4`, `zstd`.
- Optional: **[Foxglove Studio](https://foxglove.dev/download)** or **[Lichtblick](https://github.com/lichtblick-suite/lichtblick)** to open the sealed `.mcap` recordings in 3D.

---

## Step 1: Clone the Repository & Boot QNX 8.0 in QEMU
Duration: 8:00

Clone the `qnx-mcap` repository and activate your QNX SDP 8.0 environment on your Linux/WSL2 host:

```bash
git clone https://github.com/cosmoh8sgrass/flightrec.git
cd flightrec

source ~/qnx800/qnxsdp-env.sh
q++ --version
```

You should see GCC 12.x targeting QNX Neutrino 8.0 (`q++`).

Next, generate a QNX 8.0 `x86_64` QEMU image with your SSH public key baked in for `root` (skip this if you already have a QSTI image with root SSH access):

```bash
mkdir -p ~/qnx-qemu
[ -f ~/.ssh/id_ed25519.pub ] || ssh-keygen -q -t ed25519 -N "" -f ~/.ssh/id_ed25519
(cd ~/qnx-qemu && mkqnximage --type=qemu --arch=x86_64 --ssh-ident="$HOME/.ssh/id_ed25519.pub" --build)
```

Launch QNX 8.0 in **Terminal 1** using the verified repository launcher (`scripts/run_qemu_qnx.sh`), which forwards localhost SSH (`2222 -> 22`), live Foxglove mirror (`9876 -> 9876`), and planner UDP (`15555 -> 15555`), enables KVM with the proper `host-phys-bits-limit` (39 on Intel, 40 on AMD), and attaches `virtio-rng-pci` for entropy:

```bash
./scripts/run_qemu_qnx.sh ~/qnx-qemu
```

<details>
<summary>Equivalent manual QEMU command (Intel KVM host)</summary>

```bash
qemu-system-x86_64 \
  --enable-kvm -cpu host,host-phys-bits-limit=39 \
  -smp 4 -m 4G \
  -drive file=$HOME/qnx-qemu/output/disk-qemu.vmdk,if=ide,id=drv0 \
  -kernel $HOME/qnx-qemu/output/ifs.bin \
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:2222-:22,hostfwd=tcp:127.0.0.1:9876-:9876,hostfwd=udp:127.0.0.1:15555-:15555 \
  -device virtio-net-pci,netdev=net0,mac=52:54:00:91:01:ea \
  -object rng-random,filename=/dev/urandom,id=rng0 \
  -device virtio-rng-pci,rng=rng0 \
  -nographic -serial mon:stdio
```

</details>

From **Terminal 2**, verify SSH connectivity as `root`:

```bash
ssh -p 2222 root@127.0.0.1 uname -a
# Expected: QNX noname 8.0.0 ... x86pc x86_64
```

---

## Step 2: Instrument a QNX 8.0 Binary with AddressSanitizer & UBSan
Duration: 10:00

`qcc` and `q++` accept `-fsanitize=address,undefined`. The sanitizer runtimes, `libasan.so.8` and `libubsan.so.1`, ship in the SDP package **`com.qnx.qnx800.target.tools.cpp`** (version `12.2.0.01008` or later). Verify they are installed:

```bash
ls "$QNX_TARGET/x86_64/lib/libasan.so.8" "$QNX_TARGET/x86_64/lib/libubsan.so.1"
```

The companion reproducer at `codelab/qnx8-asan-mcap-flightrec/buggy_sensor.cpp` simulates a malformed telemetry packet overflowing a 16-byte `label` field (and triggers a signed integer overflow with `--ubsan`):

```cpp
struct TelemetryPacket {
  uint32_t channel;
  char     label[16];
};

int main(int argc, char** argv) {
  if (argc > 1 && std::strcmp(argv[1], "--ubsan") == 0) {
    volatile int32_t tick_us = INT32_MAX - 10;
    int32_t next_tick = tick_us + 50; // signed overflow (UBSan)
    std::printf("Next tick=%d\n", next_tick);
    return 0;
  }

  const char* incoming = (argc > 1) ? argv[1] : "QNX8_OVERFLOW_PAYLOAD";
  const size_t len = std::strlen(incoming);

  auto* pkt = new TelemetryPacket();
  pkt->channel = 1;
  // Intentional 5-byte heap-buffer-overflow (21 bytes into 16-byte label)
  std::memcpy(pkt->label, incoming, len);
  std::printf("Channel %u label=%.16s\n", pkt->channel, pkt->label);
  delete pkt;
  return 0;
}
```

Two details differ from Linux when running ASan on a real QNX OS 8.0 target:

1. **`q++` does not implicitly link sanitizer runtimes.** Without `-lasan -lubsan`, linking fails with `undefined reference to '__asan_init'`.
2. **QNX's ASan runtime refuses to start under ASLR** (`This sanitizer is not compatible with enabled ASLR`). Launch the binary with **`on -ad`** to disable ASLR for that process.

Cross-compile, deploy, and run both the overflow and clean control checks:

```bash
cd codelab/qnx8-asan-mcap-flightrec
make QNX=1 buggy_sensor_asan

scp -P 2222 buggy_sensor_asan \
    "$QNX_TARGET/x86_64/lib/libasan.so.8" \
    "$QNX_TARGET/x86_64/lib/libubsan.so.1" \
    root@127.0.0.1:/tmp/

ssh -p 2222 root@127.0.0.1 '
  cd /tmp && export LD_LIBRARY_PATH=/tmp:/usr/lib:/lib
  on -ad ./buggy_sensor_asan SHORT          # in-bounds control: exits 0
  on -ad ./buggy_sensor_asan                # 21-byte overflow: ASan aborts
  on -ad ./buggy_sensor_asan --ubsan        # signed overflow: UBSan reports
'
```

Verified output from QNX OS 8.0 `x86_64` in QEMU (Dec 10, 2026, shadow map trimmed):

```text
=================================================================
==1126421==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x00000ae00b94 at pc 0x00010006433e bp 0x000000081c30 sp 0x0000000813d8
WRITE of size 21 at 0x00000ae00b94 thread T0
    #0 0x10006433d  (/data/var/tmp/libasan.so.8+0x2833d)
    #1 0x80498b0  (/data/var/tmp/buggy_sensor_asan+0x18b0)
    #2 0x8049645  (/data/var/tmp/buggy_sensor_asan+0x1645)

0x00000ae00b94 is located 0 bytes to the right of 20-byte region [0x00000ae00b80,0x00000ae00b94)
allocated by thread T0 here:
    #0 0x10009279f  (/data/var/tmp/libasan.so.8+0x5679f)
    #1 0x100cfc11f  (/system/lib/libc++.so.2+0xe111f)
    #2 0x80497bc  (/data/var/tmp/buggy_sensor_asan+0x17bc)
    #3 0x8049645  (/data/var/tmp/buggy_sensor_asan+0x1645)

SUMMARY: AddressSanitizer: heap-buffer-overflow (/data/var/tmp/libasan.so.8+0x2833d)
=>0x0003015c0170: 00 00[04]fa fa fa fa fa fa fa fa fa fa fa fa fa
==1126421==ABORTING
```

*(On a Linux host with GCC 13, `make buggy_sensor_asan` reports the same write as `unknown-crash`, because the 21-byte write starts inside the allocation. The `0 bytes after 20-byte region` line shows it is the same heap overflow.)*

Because the target lacks `llvm-symbolizer`, resolve the printed `+0x...` offsets on your host using the QNX cross `addr2line`:

```bash
ntox86_64-addr2line -Cfpe buggy_sensor_asan 0x18b0 0x17bc
# main at buggy_sensor.cpp:35   <- std::memcpy
# main at buggy_sensor.cpp:31   <- new TelemetryPacket
```

And the `--ubsan` run reports the signed integer overflow:

```text
buggy_sensor.cpp:23:35: runtime error: signed integer overflow: 2147483637 + 50 cannot be represented in type 'int'
Next tick=-2147483609
```

*(Pass `-fno-sanitize-recover=undefined` if you want UBSan to abort instead of continuing.)*

### No sanitizer runtime? Two checks that ship in every SDP 8.0

If `com.qnx.qnx800.target.tools.cpp` is not installed, build the two runtime-free targets (`make QNX=1 buggy_sensor_ubsan buggy_sensor`):

1. **UBSan trap mode** (`-fsanitize=undefined -fsanitize-undefined-trap-on-error`): emits hardware trap instructions (`SIGILL`, exit `132`) with no `libubsan.so`.
2. **QNX `librcheck`** (`$QNX_TARGET/x86_64/usr/lib/librcheck.so.1`): preload QNX's built-in heap checker (`LD_PRELOAD=librcheck.so MALLOC_FILLAREA=1 MALLOC_CKACCESS=1 MALLOC_ACTION=1 ./buggy_sensor`), which aborts inside `memcpy` (exit `134`) while `SHORT` exits `0`.

### Useful `ASAN_OPTIONS` on QNX 8.0

| Option | Effect on QNX 8.0 Target |
| :--- | :--- |
| `abort_on_error=1` | Terminate via `abort()` (`SIGABRT`) instead of `_exit(1)` so QNX `dumper` can capture a core file |
| `detect_stack_use_after_return=1` | Catch dangling pointers to popped stack frames |
| `log_path=/tmp/asan.log` | Persist sanitizer diagnostics when running headless daemons |

Return to the repository root before Step 3 (`cd ../..`).

---

## Step 3: Build `foxglove/mcap` (LZ4 + Zstd) & `/dev/flightrec` for QNX 8.0
Duration: 8:00

Upstream **[foxglove/mcap](https://github.com/foxglove/mcap)** compiles cleanly under QNX SDP 8.0 `q++` (`-std=c++17 -D_QNX_SOURCE`) with zero source patches. Our `ports/mcap/` directory adds:

- An official `qnx-ports/build-files` recursive Make recipe (`Makefile`, `common.mk`, `qnx.nto.toolchain.cmake`), exporting relocatable `mcap::mcap` CMake targets and `mcap.pc`.
- Opt-out ARMv8 hardware CRC32 (`-march=armv8-a+crc`, `MCAP_ARM64_CRC32=ON`) on `aarch64le`, activating upstream's `__ARM_FEATURE_CRC32` path since SDP 8.0's `<aarch64/syspage.h>` does not define a `CRC32` CPU flag.
- Native on-target validation & inspection tools: `mcap_qnx_tests`, `qnx_mcap_info --verify-crc`, and upstream's own Catch2 suite (`mcap_upstream_unit_tests`).

Cross-compile static `liblz4` 1.10.0, `libzstd` 1.5.6, `qnx-mcap`, and `/dev/flightrec` for QNX 8.0 `x86_64`:

```bash
source ~/qnx800/qnxsdp-env.sh
./scripts/build_qnx_compression.sh x86_64
```

You can also verify the standalone `qnx-ports` install recipe into a clean staging prefix without touching `$QNX_TARGET`:

```bash
make -C ports/mcap install USE_INSTALL_ROOT=true INSTALL_ROOT_nto=/tmp/qnx-mcap-stage JLEVEL=$(nproc)
```

Deploy and run `mcap_qnx_tests` natively on QNX 8.0 QEMU:

```bash
scp -P 2222 build-qnx-x86_64/mcap_qnx_tests root@127.0.0.1:/tmp/
ssh -p 2222 root@127.0.0.1 /tmp/mcap_qnx_tests
```

You should see all 8 checks pass, including LZ4 (~8.1×) and Zstd (~12.1×) compression ratios.

The install recipe also builds upstream's own Catch2 suite as `mcap_upstream_unit_tests`. On QNX OS 8.0 in QEMU, all 27 non-Linux test cases pass (1,666 assertions) when `/tmp` can hold a 2 GiB sparse file. In the `mkqnximage` QEMU image `/tmp` is a 64 MB qnx6 partition that can't, so one case fails there (26 of 27, 1,658 assertions). Either point `/tmp` at RAM for the run (`ln -sP /dev/shmem /tmp`, undo with `rm /tmp`) or skip that case with `mcap_upstream_unit_tests "~*2GiB*"`.

---

## Step 4: Connect ASan to `/dev/flightrec` (`_PULSE_CODE_DISCONNECT`)
Duration: 10:00

Now connect Step 2's sanitizer abort directly to a real QNX 8.0 resource manager.

In QNX Neutrino, every open file descriptor to `/dev/flightrec` corresponds to an Open Control Block (OCB) tracked by the microkernel. When a client dies abnormally — whether via **AddressSanitizer abort**, `SIGSEGV`, or `kill -9` — without calling `DCMD_FLIGHTREC_UNREGISTER_CLIENT`, the kernel delivers `_PULSE_CODE_DISCONNECT` to `/dev/flightrec`'s dispatch loop, invoking `flightrec_close_ocb()` (`flightrec/daemon/resmgr_qnx.cpp`):

```cpp
int flightrec_close_ocb(resmgr_context_t* ctp,
                        void* reserved,
                        RESMGR_OCB_T* ocb) {
  if (ocb != nullptr && ocb->client_id != 0) {
    // If DCMD_FLIGHTREC_UNREGISTER_CLIENT was never called, emit a
    // FAULT_KERNEL_DISCONNECT marker and queue an fsync-sealed MCAP snapshot
    // on the lower-priority SCHED_FIFO writer thread.
    g_engine->handle_client_disconnect(ocb->client_id);
    ocb->client_id = 0;
  }
  return iofunc_close_ocb_default(ctp, reserved, &ocb->hdr);
}
```

A periodic 100 ms `CLOCK_MONOTONIC` timer pulse (`pulse_attach` + `SIGEV_PULSE_INIT` + `timer_create`) attached to the same `dispatch_t` catches deadlocked clients that stop sending heartbeats.

### Keep the ASan report, not just the crash

The disconnect pulse tells `/dev/flightrec` *that* the planner died. *Why* it died is in the ASan report, and that goes to the planner's stderr, which is gone once the process is. ASan's runtime can hand you the report before it aborts: register a callback with `__asan_set_error_report_callback()` and send the text into the resource manager while the file descriptor is still open. `flightrec/include/flightrec/sanitizer_report.hpp` does this for `ai_planner`:

```cpp
// Weak, so a runtime without the hook still links; the forwarder then reports "unavailable".
extern "C" void __asan_set_error_report_callback(void (*cb)(const char*)) __attribute__((weak));

inline void on_asan_report(const char* report) {
  // ... JSON-escape `report` into a static buffer (no malloc: we are inside ASan's error path)
  client->publish(log_channel, seq++, payload, len, ts);           // FATAL foxglove.Log on /flightrec/logs
  client->inject_fault(FLIGHTREC_FAULT_SANITIZER, 4, "ai_planner", // SANITIZER marker on /flightrec/faults
                       "AddressSanitizer: heap-buffer-overflow (WRITE of size 21)", false);
}
```

On QNX, `write()` and `devctl()` to a resource manager are synchronous `MsgSend()` calls: each one returns only after `/dev/flightrec` has the record in its ring. So the report is in the black box before ASan calls `abort()`, and before the kernel delivers `_PULSE_CODE_DISCONNECT`. The crash snapshot then holds the whole sequence: the report, the `SANITIZER` marker, the `KERNEL_DISCONNECT` about a millisecond later, and `veh_ctrl`'s safe stop.

Two details matter inside the callback. Don't allocate: the process is in the middle of an ASan error report. The client's `publish()` therefore uses `writev()` with the header and payload in place instead of building a `std::vector`. And strip ANSI colour codes: ASan colours its report when stderr is a terminal, as it is over `ssh`.

Build an **ASan-instrumented `ai_planner_asan`** right now and deploy it alongside `/dev/flightrec`:

```bash
q++ -Vgcc_ntox86_64 -std=c++17 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
    -D_QNX_SOURCE -Iflightrec/include \
    flightrec/sim/ai_planner.cpp -o build-qnx-x86_64/ai_planner_asan -lasan -lubsan -lsocket

ssh -p 2222 root@127.0.0.1 'mkdir -p /tmp/qnx_mcap /tmp/qnx_recordings'
scp -P 2222 \
    build-qnx-x86_64/flightrec_daemon build-qnx-x86_64/flightrec_ctl \
    build-qnx-x86_64/veh_ctrl build-qnx-x86_64/perception_sim \
    build-qnx-x86_64/ai_planner_asan build-qnx-x86_64/qnx_mcap_info \
    "$QNX_TARGET/x86_64/lib/libasan.so.8" "$QNX_TARGET/x86_64/lib/libubsan.so.1" \
    root@127.0.0.1:/tmp/qnx_mcap/
```

Run the live ASan crash-isolation sequence inside QNX 8.0 QEMU, querying `/dev/flightrec` **while the daemon is still running**:

```bash
ssh -p 2222 root@127.0.0.1 '
set -e
rm -f /tmp/qnx_recordings/*.mcap
/tmp/qnx_mcap/flightrec_daemon --out-dir /tmp/qnx_recordings --device /dev/flightrec \
    --compression lz4 --posttrigger-ms 3000 --live-port 9876 \
    > /tmp/qnx_recordings/daemon.log 2>&1 &
DPID=$!
sleep 0.8

/tmp/qnx_mcap/veh_ctrl --duration-ms 12000 > /tmp/qnx_recordings/veh.log 2>&1 &
VPID=$!
/tmp/qnx_mcap/perception_sim --duration-ms 12000 > /tmp/qnx_recordings/perc.log 2>&1 &
PPID_S=$!

# Launch ASan-instrumented ai_planner with ASLR disabled (on -ad):
# Phase 1: nominal -> Phase 2: 42.5 m/s runaway (clamped to 14.0 m/s) ->
# Phase 3: real 5-byte heap-buffer-overflow -> ASan aborts -> _PULSE_CODE_DISCONNECT!
LD_LIBRARY_PATH=/tmp/qnx_mcap:/usr/lib:/lib \
  on -ad /tmp/qnx_mcap/ai_planner_asan --fault-mode sequence-asan --fault-after-ms 1500 \
  > /tmp/qnx_recordings/ai_asan.log 2>&1 &
AIPID=$!

wait $AIPID || echo "[QNX] ai_planner_asan aborted by ASan as expected (status=$?)"
wait $VPID $PPID_S

echo "=== Live JSON from cat /dev/flightrec ==="
cat /dev/flightrec
echo "=== Typed devctl() stats ==="
/tmp/qnx_mcap/flightrec_ctl status

kill -INT $DPID
wait $DPID || true

echo "=== Priority each client was handled at ==="
grep "Priority inheritance" /tmp/qnx_recordings/daemon.log

echo "=== ASan report from ai_planner_asan ==="
head -n 25 /tmp/qnx_recordings/ai_asan.log
# Printed by the callback: was the report recorded in the black box? Expect log=ok, fault marker=ok.
grep "ASan report forwarded" /tmp/qnx_recordings/ai_asan.log

LIVE_MCAP=$(ls -t /tmp/qnx_recordings/flightrec_live_*.mcap | head -n 1)
/tmp/qnx_mcap/qnx_mcap_info --verify-crc "$LIVE_MCAP"

# Read the ASan report back out of the sealed crash snapshot, still on the target:
CRASH_MCAP=$(ls /tmp/qnx_recordings/incident_*_crash_ai_planner.mcap | head -n 1)
/tmp/qnx_mcap/qnx_mcap_info --topic /flightrec/logs "$CRASH_MCAP" | grep -A 4 "FATAL ai_planner"
'
```

Two numbers in that command decide what the black box ends up holding. `--posttrigger-ms 3000` makes `/dev/flightrec` keep recording for 3 s after a fault before it seals the snapshot. `veh_ctrl` gives up on a silent planner after 350 ms and then needs 2.15 s to brake from 14 m/s, so a shorter window seals a snapshot in which the vehicle is still moving. `--duration-ms 12000` keeps the controller and the perception process running until after the stop: on the target, the ASan planner's first command arrives about 3 s into the run and it crashes 3 s after that.

Output from QNX OS 8.0 `x86_64` in QEMU (Dec 12 2026, via `scripts/verify_qnx_phase4.sh`, which runs the same sequence with `--out-dir /tmp/qnx_recordings_asan`), trimmed. That run still used shorter settings (`--duration-ms 6800`, `--posttrigger-ms 1800`), so your record counts will be higher and your snapshot will include the stop. ASan stops the planner at its 21-byte write into a 20-byte object. Before the process aborts, the error callback sends the report into `/dev/flightrec`; because the process then dies without unregistering, the kernel's disconnect pulse makes `/dev/flightrec` seal the black box with the report already inside:

```text
[ai_planner] Sequence phase 3: triggering intentional heap-buffer-overflow (ASan)!
==4366361==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x00000ad00b04 ...
WRITE of size 21 at 0x00000ad00b04 thread T0
0x00000ad00b04 is located 0 bytes to the right of 20-byte region [0x00000ad00af0,0x00000ad00b04)
[flightrec] ASan report forwarded to /dev/flightrec: log=ok (2626 bytes), fault marker=ok
[flightrec] CRASH DETECTED: Unexpected kernel disconnect from 'ai_planner' (pid=4366361) without graceful unregister (crash/kill -9)
[flightrec] Sealed crash-safe MCAP snapshot (684 records, 82949 bytes): /tmp/qnx_recordings_asan/incident_002_crash_ai_planner.mcap
=== Typed devctl() stats ===
Messages ingested : 684
Ring drops        : 0
IPC latency (us)  : p50=4.91 | p99=214.68 | max=472.90
Crashed clients   : 1
Fault events      : 4
Recording         : OK
=== Priority each client was handled at ===
[flightrec] Priority inheritance: 'ai_planner' (pid 4366361) sent at priority 10; /dev/flightrec handled it at priority 10 (lowest of its first 8 messages)
[flightrec] Priority inheritance: 'veh_ctrl' (pid 4366358) sent at priority 24; /dev/flightrec handled it at priority 24 (lowest of its first 8 messages)
[flightrec] Priority inheritance: 'perception_sim' (pid 4366359) sent at priority 10; /dev/flightrec handled it at priority 10 (lowest of its first 8 messages)
=== qnx_mcap_info --verify-crc (live recording) ===
Data section CRC  : PASS
Summary CRC       : PASS
CRC32 Verification: 11 chunks CRC-verified, 684 messages decoded, 0 errors -> PASS
=== qnx_mcap_info --topic /flightrec/logs (crash snapshot) ===
--- [6.1369 s] FATAL ai_planner
==4366361==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x00000ad00b04 ...
WRITE of size 21 at 0x00000ad00b04 thread T0
    #0 0x10006433d  (/data/var/tmp/qnx_mcap/libasan.so.8+0x2833d)
    #1 0x807f396  (/data/var/tmp/qnx_mcap/ai_planner_asan+0x37396)
```

The `Recording : OK` line comes from `flightrec_ctl` reading the status JSON with `read()` on `/dev/flightrec`; it says the recorder has had no write errors. The crash snapshot from this run is committed in the repository under `samples/qnx8-asan/`.

The last command uses the port's own reader to print `/flightrec/logs` from the sealed file: a `FATAL ai_planner` entry followed by the same `ERROR: AddressSanitizer: heap-buffer-overflow` lines. On a robot with no host attached, that is enough to see why the planner died.

### See whose priority the recorder ran at

`/dev/flightrec` has a single receive thread started at `--ipc-prio` 20, yet it never handles the controller's logging at 20. A `write()` is a `MsgSend()`, and QNX runs the receiving thread at the sender's priority while it handles the message ([priority inheritance](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.sys_arch/topic/ipc_Priority_inheritance_messages.html)). `veh_ctrl` sends at `SCHED_FIFO` 24, so its messages are handled at 24. The untrusted planner sends at its own, lower priority, so a flood from it runs below the controller instead of at the recorder's 20.

You don't have to take that on trust. For each client's first few `write()`s, `flightrec_write()` reads its own running priority with `pthread_getschedparam()`. It keeps the `sched_curpriority` field, which is the priority the kernel is scheduling the thread at right now. It stores that next to `ctp->info.priority`, the sender's priority. When the client disconnects, or dies, the recorder logs the pair. The `grep` in the run above prints one line per client; these are the three from the QNX run:

```text
[flightrec] Priority inheritance: 'ai_planner' (pid 4366361) sent at priority 10; /dev/flightrec handled it at priority 10 (lowest of its first 8 messages)
[flightrec] Priority inheritance: 'veh_ctrl' (pid 4366358) sent at priority 24; /dev/flightrec handled it at priority 24 (lowest of its first 8 messages)
[flightrec] Priority inheritance: 'perception_sim' (pid 4366359) sent at priority 10; /dev/flightrec handled it at priority 10 (lowest of its first 8 messages)
```

The planner's line comes first because it is the client that died. Each client was handled at its own priority, never at the receive thread's 20. `scripts/verify_qnx_phase4.sh` fails unless every pair matches. Try `veh_ctrl --rt-prio 30`: both numbers on its line should follow.

*(Prefer a 1-command automated run using the standard `SIGSEGV` planner? Run `FLIGHTREC_COMPRESSION=lz4 ./scripts/deploy_and_demo_qnx.sh`, which runs the full sequence, prints `cat /dev/flightrec` and `flightrec_ctl status` before stopping the daemon, verifies chunk CRCs on QNX, and pulls all `.mcap` files into `recordings/qnx8-run/`.)*

---

## Step 5: Inspect the Sealed LZ4 `.mcap` in 3D & Run the AI Post-Mortem
Duration: 8:00

Pull the QNX-recorded `.mcap` files back to your host, run the AI Post-Mortem Analyzer, and launch the zero-dependency Foxglove WebSocket bridge + Mission Control dashboard:

```bash
mkdir -p recordings/qnx8-run
scp -P 2222 root@127.0.0.1:/tmp/qnx_recordings/*.mcap recordings/qnx8-run/

LIVE_MCAP="$(ls -t recordings/qnx8-run/flightrec_live_*.mcap | head -n 1)"
python3 host/ai_postmortem.py "$LIVE_MCAP" \
  --json-out recordings/qnx8-run/report.json \
  --md-out   recordings/qnx8-run/report.md

python3 host/foxglove_bridge.py \
  --replay "$LIVE_MCAP" \
  --report-json recordings/qnx8-run/report.json
```

Open **Foxglove Studio** or **[Lichtblick](https://github.com/lichtblick-suite/lichtblick)** → **Layouts → Import from file** → select `host/foxglove_studio_layout.json` → **Open Connection → Foxglove WebSocket → `ws://127.0.0.1:8765`** (or drag and drop `recordings/qnx8-run/flightrec_live_*.mcap` directly).

Watch the 3D ego vehicle shift from **emerald (`NOMINAL`)** to **amber (`ENVELOPE_CLAMP`)** to **crimson (`SAFE_STOP_FALLBACK`)** right across the exact millisecond the untrusted planner died:

![QNX 8.0 recording in the 3D layout: the ego vehicle in ENVELOPE_CLAMP, clamped to 14.0 m/s, with the pedestrian ahead](qnx8-3d-envelope-clamp.png)

![The same recording 2 s later: SAFE_STOP_FALLBACK after the planner missed its 350 ms deadline](qnx8-3d-safe-stop.png)

These frames are from a real QNX 8.0 LZ4 recording (`flightrec_live_1796917613.mcap`, 10.15× compression), opened in Lichtblick 1.31 with `host/foxglove_studio_layout.json`. The layout's Log panel reads `/flightrec/logs`, so the planner's own ASan report shows up there as a `FATAL` entry at the moment of the crash.

Now ask the post-mortem about the crash snapshot itself. It finds the ASan report in the sealed file, pulls out the error class, the access and the first user-code frames, and works out how long before the kernel disconnect the report was recorded. QNX has no symbolizer on the target, so frames come out as `module+offset`. The report then prints the exact host command that resolves them:

```bash
CRASH_MCAP="$(ls recordings/qnx8-run/incident_*_crash_ai_planner.mcap | head -n 1)"
python3 host/ai_postmortem.py "$CRASH_MCAP" --no-llm | sed -n '/AddressSanitizer Report Recovered/,/^```$/p'
# - **Symbolize on the host:** `ntox86_64-addr2line -Cfpe ai_planner_asan 0x... 0x...`
ntox86_64-addr2line -Cfpe build-qnx-x86_64/ai_planner_asan <offsets from the line above>
# (anonymous namespace)::trigger_heap_overflow(char const*) at .../flightrec/sim/ai_planner.cpp:65
# (anonymous namespace)::trigger_heap_overflow(char const*) at .../flightrec/sim/ai_planner.cpp:57
```

Once you have seen how it works, let the post-mortem run that command for you. Point `--binary-dir` at the host-side build of the crashed binary. It resolves the frames, then quotes the faulting lines from your checkout:

```bash
python3 host/ai_postmortem.py "$CRASH_MCAP" --no-llm --binary-dir build-qnx-x86_64 \
  --md-out recordings/qnx8-run/crash_report.md > /dev/null
sed -n '/Faulting code/,/^```$/p' recordings/qnx8-run/crash_report.md
# **Faulting code** (`flightrec/sim/ai_planner.cpp`, in `trigger_heap_overflow`):
# >   65    std::memcpy(const_cast<char*>(pkt->label), const_cast<const char*>(src), len);
```

It only reads files inside the checkout (`--source-root`, default the repo root), so a forged path in a recording can't make it print anything else.

With an LLM key set (`GEMINI_API_KEY`, `OPENAI_API_KEY` or `ANTHROPIC_API_KEY`) and without `--no-llm`, the same evidence goes into the prompt, so the narrative names the faulting line and the fix instead of guessing from telemetry.

Visit **`http://127.0.0.1:8080`** for the Mission Control dashboard served by `foxglove_bridge.py`:

![Mission Control replaying the crash snapshot sealed on QNX 8.0: SAFE_CONTAINED, 684 messages in 11 CRC-checked LZ4 chunks, veh_ctrl's jitter and logging cost for every tick, and the AddressSanitizer report with the faulting line ai_planner.cpp:65](mission-control.png)

The *Real-Time Evidence* section plots `veh_ctrl`'s wake-up jitter and logging cost for every tick; the dashed line is the kernel disconnect, after which the recorder sealed and `fsync`'ed the snapshot, and the controller still missed no period. The *Crash report* section is the planner's own ASan report, read from `/flightrec/logs` in the sealed crash snapshot, with how long before the kernel disconnect it was recorded. Built with `--binary-dir`, the report also shows the faulting code with line 65 marked. This screenshot is the static replay from `scripts/build_replay_site.sh` on the committed sample.

---

## Congratulations!
Duration: 1:00

You have built and verified an end-to-end QNX OS 8.0 debugging and black-box recording pipeline in QEMU:

- **Sanitizers on QNX 8.0:** Caught a heap-buffer-overflow and signed integer overflow with `-fsanitize=address,undefined -lasan -lubsan` under `on -ad`, resolved stack offsets with `ntox86_64-addr2line`, and verified the no-runtime UBSan trap and `librcheck` fallbacks.
- **Microkernel fault detection:** Connected an ASan-instrumented process directly to `/dev/flightrec`, letting QNX Neutrino's `_PULSE_CODE_DISCONNECT` → `io_funcs.close_ocb` and a 100 ms `SIGEV_PULSE` timer watchdog seal crash-safe telemetry automatically.
- **Sanitizer reports that survive the crash:** Used `__asan_set_error_report_callback()` and synchronous resource-manager `MsgSend()` to record the ASan report in the black box before the process aborted, then resolved its offsets on the host from the sealed file.
- **Industry-standard robotics telemetry:** Built **Foxglove MCAP** with LZ4 & Zstd compression for QNX 8.0, verified every chunk CRC32 natively with `qnx_mcap_info --verify-crc`, and visualized the incident in 3D.

### Next Steps

- Compile the reference least-privilege policy (`secpolcompile -o secpol.bin flightrec/qnx/flightrec.secpol`) and inspect `flightrec/qnx/secpol_verify.cpp` to explore QNX boot-time process confinement.
- Cross-compile `ports/mcap` for `aarch64le` (`./scripts/build_qnx_compression.sh aarch64le`) with hardware ARMv8 CRC32 (`-march=armv8-a+crc`) and test it on QNX 8.0 ARM64 QEMU with `./scripts/verify_qnx_aarch64_qemu.sh` (needs `qemu-system-arm` and the SDP packages `com.qnx.qnx800.target.qemuvirt` and `com.qnx.qnx800.target.driver.virtio.devb`). On the emulated Cortex-A57 it reports `HW CRC32: ARMv8 FEAT_CRC32 enabled` and passes all 8 `mcap_qnx_tests`.

> **Verification note:** `buggy_sensor_asan` under `on -ad`, `librcheck`, UBSan trap, LZ4+Zstd `build_qnx_compression.sh` + `mcap_qnx_tests` (8/8), `/dev/flightrec` LZ4 recording, `qnx_mcap_info --verify-crc`, Lichtblick 1.31 3D layout, and Mission Control dashboard were verified on QNX OS 8.0 `x86_64` in QEMU/KVM with SDP 8.0 (`com.qnx.qnx800.target.tools.cpp` 12.2.0.01008). On Dec 11 2026, `scripts/verify_qnx_phase4.sh` also verified on that target the `make -C ports/mcap install`/`uninstall` recipe for `x86_64` and `aarch64le`, upstream's Catch2 suite (27 of 27 non-Linux cases with `/tmp` on `/dev/shmem`; 26 of 27 with the image's 64 MB qnx6 `/tmp`, which can't hold the >2 GiB sparse file of one case), and the live `ai_planner_asan --fault-mode sequence-asan` → `/dev/flightrec` flow in Step 4. `scripts/verify_qnx_aarch64_qemu.sh` ran `mcap_qnx_tests` (8/8, hardware CRC32) and the upstream suite natively on QNX OS 8.0 `aarch64le` in `qemu-system-aarch64`. The same day, the sweep on branch `phase5-upgrades` verified on `x86_64` that the ASan report reaches the sealed snapshot (`log=ok`), is read back on the target with `qnx_mcap_info --topic`, and resolves with `ntox86_64-addr2line` to `trigger_heap_overflow`; that the data-section and summary CRCs pass; and that `flightrec_ctl status` reports `Recording : OK`.
