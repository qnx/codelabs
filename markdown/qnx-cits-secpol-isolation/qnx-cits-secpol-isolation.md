id: qnx-cits-secpol-isolation
title: Porting ETSI Car2X (Vanetza) to QNX OS 8.0 & Isolating Untrusted Packets with Compiled secpol
summary: Port Europe's reference Car2X stack (riebl/vanetza) to QNX OS 8.0, lock untrusted ASN.1 decoding behind an immutable compiled secpol sandbox, build a zero-allocation 50 Hz resource manager, and prove live crash survival across 200 kernel faults.
categories: Automotive, Security
tags: intermediate
platforms: QEMU, Raspberry Pi 5
published: 2026-12-10
featured: false
status: published
authors: Ahmed Osama Ali
feedback_link: https://github.com/AhmedOsamaAli/qnx-cits/issues

# Porting ETSI Car2X (Vanetza) to QNX OS 8.0 & Isolating Untrusted Packets with Compiled secpol

## Overview
Duration: 5:00

Over two million production vehicles on European roads already exchange open ETSI C-ITS (Car2X) wireless safety alerts — Cooperative Awareness Messages (CAM) at 1–10 Hz and event-triggered Decentralized Environmental Notification Messages (DENM) for sudden braking, ambulances, and highway roadworks.

That means an automotive safety ECU must decode binary ASN.1 UPER/OER frames sent by strangers over 5.9 GHz radio. Real vulnerabilities disclosed in 2026 (`CVE-2026-43988` and `CVE-2026-44905` in Vanetza ≤26.02; `CVE-2026-45615` in `asn1c`) show that a single malformed V2X packet can terminate or corrupt a decoder. In a conventional single-process stack, that one crash kills the entire driver safety warning loop.

In this hands-on codelab you will port `riebl/vanetza` v26.09 natively to **QNX OS 8.0**, split untrusted wireless decoding from deterministic safety evaluation across **four microkernel-isolated QNX processes** behind an immutable compiled security policy (`secpol`), and prove side-by-side that QNX-CITS survives 200 consecutive kernel faults with 100% safety-core uptime while an identical single-process baseline dies on the first crash.

![QNX-CITS Live A/B SIGSEGV Survival on QNX OS 8.0](hero-eebl-crash.png)

### What you will learn
- How to lock the QNX SDP 8.0 C++ ABI (`gcc_ntox86_64_gpp` / `gcc_ntoaarch64le_gpp`) when cross-compiling Boost 1.83 and `riebl/vanetza`.
- How to design a zero-heap-allocation, exception-free 50 Hz QNX Resource Manager (`/dev/cits/*`) communicating over fixed 96-byte CRC-32C `devctl()` envelopes.
- How to author and compile an immutable QNX `secpol` policy (`mkqnximage --secpol=secure`) with `secpol_resmgr_attach()` POSIX ACLs, `EROFS` metadata locks, and derived write-xor-execute (`__run`) types that block even an SSH `root` shell.
- How to build a single-reactor `MsgReceivePulse()` process supervisor with `TimerTimeout`-bounded RPCs, synchronous epoch fencing, 250 ms hang `SIGKILL`, and crash-storm lockout with automatic recovery.
- How to verify everything live on QNX OS 8.0 QEMU (`x86_64`), cross-compile for Raspberry Pi 4/5 (`aarch64le`), and inspect real EtherType `0x8947` frames in Wireshark.

### What you'll need
- A free non-commercial QNX Everywhere license for QNX SDP 8.0 (`~/qnx800`)
- An Ubuntu 24.04 x86_64 host (native Linux or Windows 11 WSL2 with `/dev/kvm`)
- QEMU (`qemu-system-x86_64`), CMake ≥3.20, Ninja, Git, Python 3, Catch2 v3, and ~6 GB free disk space
- **No QNX SDP installed right now?** You can still inspect live recorded QNX OS 8.0 (`0xd0c05808`) telemetry in the browser at https://ahmedosamaali.github.io/qnx-cits/ and follow every interactive probe in our hosted Web Codelab at https://ahmedosamaali.github.io/qnx-cits/codelab/.

<aside class="negative">
QNX SDP 8.0 cross-compilation tools run on Linux x86_64 (including WSL2) and Windows x86_64 hosts. Never mix QNX's libstdc++ (gcc_ntox86_64_gpp) and LLVM libc++ (gcc_ntox86_64_cxx) across Boost and Vanetza.
</aside>

### Mental Model Shift: Linux vs. QNX OS 8.0

| Concept | Linux Mental Model | QNX OS 8.0 Microkernel Mental Model |
|---|---|---|
| Architecture | Monolithic kernel holding drivers, filesystems, and TCP/IP | Tiny microkernel (`procnto-smp-instr`); networking (`io-sock`), disks (`devb`), and `/dev/cits/*` run in isolated user-space processes |
| Privilege isolation | `root` (`uid 0`) bypasses most discretionary checks | Compiled immutable `secpol` enforces Mandatory Access Control inside `procnto` — even `uid 0` gets `EPERM` on unauthorized paths or types |
| Real-time loop | `PREEMPT_RT` kernel patches | Native `SCHED_FIFO` priority preemption + `CLOCK_MONOTONIC` pulse timers delivered directly to a private `ChannelCreate()` |
| Fault blast radius | One crash in a shared process kills everything | A `SIGSEGV` in `cits-parser` is trapped by the MMU; `cits-advisor` keeps ticking at 50 Hz while `cits-supervisor` respawns a fresh parser |

---

## Step 1: Prepare QNX SDP 8.0 & Host Toolchain
Duration: 4:00

Install host build prerequisites and source your QNX SDP 8.0 environment:

```bash
sudo apt-get update && sudo apt-get install -y \
  build-essential cmake ninja-build git curl qemu-system-x86 \
  libboost-dev libboost-date-time-dev libboost-program-options-dev libssl-dev catch2 python3

git clone https://github.com/AhmedOsamaAli/qnx-cits.git
cd qnx-cits

source ~/qnx800/qnxsdp-env.sh
qcc -V
which mkqnximage secpolcompile
```

Expected output:

```text
cc: targets available in /home/<user>/qnx800/host/linux/x86_64/etc/qcc:
    12.2.0,gcc_ntox86_64_gpp (default)
    12.2.0,gcc_ntoaarch64le_gpp
/home/<user>/qnx800/host/linux/x86_64/usr/bin/mkqnximage
/home/<user>/qnx800/host/linux/x86_64/usr/bin/secpolcompile
```

---

## Step 2: Cross-Compile Boost 1.83 & Port `riebl/vanetza` v26.09
Duration: 10:00

### 2.1 Cross-compile Boost 1.83 locked to `gcc_ntox86_64_gpp`

```bash
mkdir -p ~/src/boost-build ~/qnx-sysroot/usr
cd ~/src/boost-build
curl -sSL -o boost_1_83_0.tar.bz2 https://archives.boost.io/release/1.83.0/source/boost_1_83_0.tar.bz2
tar -xjf boost_1_83_0.tar.bz2 && cd boost_1_83_0
./bootstrap.sh --with-libraries=date_time,system,program_options

cat > project-config-qnx.jam << 'EOF'
using qcc : 12.2.0 : q++ :
  <compileflags>"-Vgcc_ntox86_64_gpp -D_QNX_SOURCE -fPIC"
  <linkflags>"-Vgcc_ntox86_64_gpp"
  <archiver>ntox86_64-ar
  <ranlib>ntox86_64-ranlib
;
EOF

./b2 -j"$(nproc)" --user-config=project-config-qnx.jam \
  toolset=qcc target-os=qnxnto architecture=x86 address-model=64 \
  link=static runtime-link=shared threading=multi variant=release \
  --with-date_time --with-system --with-program_options \
  --prefix="$HOME/qnx-sysroot/usr" install
```

### 2.2 Patch & cross-compile `riebl/vanetza` (3 minimal hunks)

Our upstream PR (`riebl/vanetza#342`, passing 10/10 CI checks + SonarQube Quality Gate) needs only three portable hunks in `patches/vanetza/0001-qnx8-support.patch`:
1. `vanetza/asn1/support/GeneralizedTime.c`: include `defined(__QNX__)` in `HAVE_TM_GMTOFF`.
2. `vanetza/net/CMakeLists.txt`: gate Linux-only `AF_PACKET` `sockaddr.cpp` behind `if(CMAKE_SYSTEM_NAME STREQUAL "Linux")` while keeping POSIX `io_vector.cpp` enabled on QNX 8.0.
3. `cmake/GoogleTestTargets.cmake`: link QNX's `libregex` when `CMAKE_SYSTEM_NAME STREQUAL "QNX"`.

```bash
cd /path/to/qnx-cits
git clone https://github.com/riebl/vanetza.git ~/src/vanetza
git -C ~/src/vanetza checkout 12eb84d
git -C ~/src/vanetza apply "$PWD/patches/vanetza/0001-qnx8-support.patch"

# 1) Cross-compile Vanetza for QNX OS 8.0 x86_64
cmake -S ~/src/vanetza -B ~/build/vanetza-qnx -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/qnx800-x86_64.cmake" \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF \
  -DBUILD_SOCKTAP=OFF -DBUILD_TESTS=ON \
  -DVANETZA_WITH_OPENSSL=ON -DVANETZA_WITH_GEOGRAPHICLIB=OFF
cmake --build ~/build/vanetza-qnx -j"$(nproc)"
cmake --install ~/build/vanetza-qnx --prefix "$HOME/qnx-sysroot/usr"

# 2) Build Linux Vanetza static libs (enables cits_peer, cits_workbench & 5k decoder fuzzing)
cmake -S ~/src/vanetza -B ~/build/vanetza-linux -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF \
  -DBUILD_SOCKTAP=OFF -DBUILD_TESTS=OFF \
  -DVANETZA_WITH_OPENSSL=ON -DVANETZA_WITH_GEOGRAPHICLIB=OFF
cmake --build ~/build/vanetza-linux -j"$(nproc)"

file ~/build/vanetza-qnx/tests/GTest_Router
```

Expected output:

```text
.../GTest_Router: ELF 64-bit LSB pie executable, x86-64, version 1 (SYSV), dynamically linked, interpreter /usr/lib/ldqnx-64.so.2
```

<aside class="positive">
When run natively inside QNX OS 8.0, 116 of 117 Vanetza GTest binaries pass — exact 100% parity with Linux under -DVANETZA_WITH_GEOGRAPHICLIB=OFF. We also packaged a standalone QNX Ports recipe in ports/vanetza/ (PR qnx-ports/build-files#365).
</aside>

---

## Step 3: Verify the 96-Byte Zero-Allocation IPC Airlock
Duration: 6:00

`cits-parser` never shares memory or pointers with `cits-advisor`. Every decoded CAM/DENM crosses `/dev/cits/ingest` as a fixed 96-byte `CitsEventEnvelope` (`include/cits/ipc_contract.hpp`) protected by magic bytes, monotonic epoch, sequence number, and CRC-32C.

Run the host safety verification suite (31 Catch2 test cases incl. 8 mixed-signal adversarial attack defenses, 100,000 bit-flip fuzz cases, 5,000 adversarial Vanetza decoder frames, and the linker `--wrap` zero-heap-allocation tripwire):

```bash
cmake -S . -B build-host-noasan -G Ninja -DCITS_ENABLE_SANITIZERS=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build build-host-noasan -j"$(nproc)"
ctest --test-dir build-host-noasan --output-on-failure
./build-host-noasan/cits_zero_alloc_test
```

Expected output:

```text
100% tests passed, 0 tests failed out of 4
ZERO_ALLOC_PASS ticks=1000 ingests=10000 violations=0
```

<aside class="positive">
Fail-conservative rule: if cits-parser crashes or goes silent for more than 250 ms, cits-advisor never downgrades an active brake or emergency hazard to CLEAR_NOMINAL. It latches UNVERIFIED_HOLD until a fresh epoch-verified frame arrives.
</aside>

---

## Step 4: Enforce Boundaries with Compiled Immutable `secpol`
Duration: 8:00

Instead of relying on discretionary Unix permissions that `root` can bypass, `secpol/cits_rules.secpol` compiles directly into the QNX boot image (`mkqnximage --secpol=secure`, `policy id:d0c05808 (immutable)`):

```text
allow_attach cits_advisor_t {
    /dev/cits/state  /dev/cits/stations  /dev/cits/metrics
    /dev/cits/ingest /dev/cits/ctl       /dev/cits/ego
};
mount_point 2003:2003 { u::rw g::r o::0 u:2002:w }        /dev/cits/ingest;
mount_point 2003:2003 { u::rw g::r o::0 u:2001:rw }       /dev/cits/ctl;
mount_point 2003:2003 { u::rw g::r o::0 u:2005:w u:0:rw } /dev/cits/ego;
```

Key QNX 8.0 hardening techniques applied in `src/advisor/main.cpp` and `src/parser/main.cpp`:
1. **Boot-time launch (`post_start.custom`):** Removes `settypeid:cits_advisor_t` and `settypeid:cits_supervisor_t` from SSH `user_root_t`, blocking root escalation.
2. **Post-init W^X runtime transition:** Both `cits-advisor` and `cits-parser` call `secpol_transition_type(nullptr, "run", 0)` after mounting/binding, permanently shedding `prot_exec`, `map_fixed`, and `pathspace`.
3. **Read-only metadata lock:** `io_funcs.{chmod,chown,utime,acl}` return `EROFS` so even `root` cannot tamper with `/dev/cits/*` permissions or trigger `iofunc_acl` heap allocations.

---

## Step 5: Build the Single-Reactor Pulse Supervisor
Duration: 6:00

`cits-supervisor` (`src/supervisor/main.cpp`, `uid 2001`, `SCHED_FIFO 25`) combines kernel death events (`PROCMGR_EVENT_PROCESS_DEATH` via `procmgr_event_notify_add`) and a 100 ms watchdog timer inside a single `MsgReceivePulse()` loop:

1. Reaps crashed `cits-parser` via non-blocking `waitpid(-1, &st, WNOHANG)`.
2. Sends a `TimerTimeout`-bounded synchronous `devctl(/dev/cits/ctl, EPOCH_ADVANCE)` to `cits-advisor` and waits for ACK *before* spawning — eliminating stale-frame race conditions.
3. Spawns the replacement via `secpol_posix_spawnattr_settypeid()` + `posix_spawnattr_setcred()` so the child never executes under the supervisor's UID or type.
4. Enforces an exponential backoff ladder (`0 / 50 / 100 / 250 / 500 ms`) and enters `DEGRADED_LOCKED_OUT` on 5 faults within 10 s, keeping `cits-advisor` ticking at 50 Hz and auto-healing cleanly after an 8-second cooldown.

<aside class="negative">
Classic QNX 8.0 channel pitfall: create the advisor's dispatch channel with _NTO_CHF_FIXED_PRIORITY | _NTO_CHF_DISCONNECT | _NTO_CHF_UNBLOCK (not _NTO_CHF_COID_DISCONNECT, which is for client-side disconnects), and open /dev/cits/ctl with O_CLOEXEC so child processes never inherit control descriptors.
</aside>

---

## Step 6: Boot QNX OS 8.0 & Run Live Fault Proofs
Duration: 7:00

Cross-compile QNX-CITS, build the immutable-`secpol` QEMU image, boot QNX OS 8.0, and run both the L3/L4/L5 verification suite and the 200-fault statistical campaign:

```bash
source ~/qnx800/qnxsdp-env.sh
cmake -S . -B build-qnx -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/qnx800-x86_64.cmake -DCMAKE_BUILD_TYPE=Release -DCITS_BUILD_TESTS=OFF
cmake --build build-qnx -j"$(nproc)"

./host/scripts/qnx_vm.sh build-image
./host/scripts/qnx_vm.sh up
./host/scripts/qnx_vm.sh verify
python3 host/scripts/fault_campaign.py
python3 host/scripts/verify_claims.py

# Launch the live 60 Hz 3D Pro Workbench (open http://127.0.0.1:8080)
./build-host-noasan/cits_workbench --port 8080 --repo .
```

Expected verified QNX OS 8.0 output (`docs/evidence/live-qnx-verification.txt`, `docs/evidence/secpol-control-arm.txt` & `docs/evidence/fault-campaign-qnx8.txt`):

```text
policy id:d0c05808 (immutable)
on: Operation not permitted (/proc/boot/cits-advisor)
IMPOSTOR_ATTACH_PROBE uid=0 secpol=1 path=/dev/cits/ingest rc=-1 errno=1 (Operation not permitted)
chmod: chmod '/dev/cits/ingest' to 200000: Read-only file system
MONO: DEAD_SIGSEGV_CONFIRMED (HTTP :9101 refused + absent from QNX pidin)
ALL_LIVE_QNX_VERIFY_ASSERTIONS_PASSED

TOTAL_FAULTS_INJECTED = 200 (30 Isolated SIGSEGV + 10 Hang SIGKILL + 160 Storm-Cycle SIGSEGV across 32 Lockouts)
ADVISOR_UPTIME        = 100% (advisor_gen=1->1, gen_changes=0, ticks=496->37493)
FALSE_CLEAR_ADVISORY  = 0 (fail-conservative hold invariant)
SIGSEGV_FAST_RECOVERY = min 10.73 ms | median 15.16 ms | p95 26.75 ms | p99 32.90 ms | max 34.09 ms
HANG_SIGKILL_RECOVERY = min 55.48 ms | median 99.40 ms | max 133.27 ms
STORM_AUTO_HEAL       = 32/32 cycles | median 7.91 s | max 8.24 s
QNX_50HZ_METRICS      = missed_deadlines=2 (delta=2) | max_tick_jitter_ms=11.15
CAMPAIGN_PASS
```

![QNX-CITS Blind-Spot Verified Lane Yield for Rescue Ambulance Convoy](hero-ambulance.png)

### Troubleshooting Common QNX OS 8.0 Gotchas

| Symptom | Root Cause | Fix |
|---|---|---|
| Undefined `std::__1::` symbols linking Vanetza | Mixed LLVM `libc++` (`_cxx`) and GNU `libstdc++` (`_gpp`) | Rebuild Boost, Vanetza, and QNX-CITS strictly with `-Vgcc_ntox86_64_gpp` |
| `cits-parser` crashes on deep ASN.1 UPER frames | QNX default 512 KiB main thread stack overflow | Link parser & monolith with `-N 2048K` (already in `CMakeLists.txt`) |
| `secpolcompile` rejects channel creation | Non-private resource-manager channel needs `public_channel` | Grant `ability ... public_channel` in init type, then drop via `__run` transition |
| Slow CMake inside WSL2 | Windows `/mnt/c` entries on `PATH` cause 9P stalls | Trim `/mnt/c` from `PATH` before invoking `cmake` |

---

## Step 7: Cross-Compile for ARM64 (Pi 4/5) & Inspect in Wireshark
Duration: 4:00

Build all six native QNX-CITS binaries for ARM64 (`aarch64le`, Raspberry Pi 4 and 5):

```bash
source ~/qnx800/qnxsdp-env.sh
cmake -S . -B build-qnx-aarch64le -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/qnx800-aarch64le.cmake \
  -DCMAKE_BUILD_TYPE=Release -DCITS_BUILD_TESTS=OFF
cmake --build build-qnx-aarch64le -j"$(nproc)"
file build-qnx-aarch64le/cits-*
```

Expected output:

```text
build-qnx-aarch64le/cits-advisor: ELF 64-bit LSB pie executable, ARM aarch64, interpreter /usr/lib/ldqnx-64.so.2
```

Finally, open `docs/evidence/qnx-cits-etsi-capture.pcap` (or click **Export .pcap** in the Workbench's **ETSI ASN.1 Trace** tab) in desktop Wireshark to inspect native single-Ethernet `0x8947` GeoNetworking → BTP-B → ETSI CAM/DENM dissection.

### Summary & Next Steps
- **Interactive Browser Replay:** https://ahmedosamaali.github.io/qnx-cits/
- **Hosted Interactive Web Codelab:** https://ahmedosamaali.github.io/qnx-cits/codelab/
- **Upstream PRs:** https://github.com/riebl/vanetza/pull/342 and https://github.com/qnx-ports/build-files/pull/365
- **Engineering Scope & Non-Claims:** See `docs/LIMITATIONS.md`
