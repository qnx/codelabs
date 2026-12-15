id: post-aps-lockstep-qnx8
title: Post-APS Real-Time Containment and 2oo3 Lockstep Self-Healing on QNX 8.0
summary: Build, fault-inject, and kernel-trace a 3-core lockstep self-healing arbiter on QNX SDP 8.0 without APS using SCHED_SPORADIC, ClockId(), MsgReply fan-out, and /proc/<pid>/as bit-flips.
categories: Real-Time & Safety, Low-Level
tags: advanced
platforms: QEMU, Raspberry Pi 5, Windows (WSL)
published: 2026-12-15
featured: false
status: published
authors: Emmanuel Adedeji Aroso
feedback_link: https://github.com/qnx/codelabs/issues

# Post-APS Real-Time Containment & 2oo3 Lockstep Self-Healing on QNX 8.0

## Overview
Duration: 3:00

Developers migrating from QNX SDP 7.1 to **QNX Software Development Platform (SDP) 8.0** often reach for Adaptive Partitioning (`APS`) to stop runaway threads from starving safety-critical control loops. In SDP 8.0, APS is **discontinued** so the next-generation microkernel scheduler can guarantee constant-time dispatch across multi-core SoCs.

At the same time, traditional process watchdogs (`slm` / heartbeats) fail against **Silent Data Corruption (SDC)**: a single cosmic-ray bit-flip in a floating-point variable can force a hard-over `+50 N` output while the process stays alive and answers every health ping in microseconds.

In this hands-on codelab, you will compile, deploy, fault-inject, and kernel-trace a **standalone 3-core lockstep flight arbiter** in [`lab/`](lab/) using native QNX 8.0 primitives:

```
         CPU 0 (SCHED_FIFO 62)
  +--------------------------------+
  |          lab-arbiter           |  100 Hz CLOCK_MONOTONIC pulse
  |   TimerTimeout() + ClockId()   |  2oo3 CRC-32C + 56 B Scrubbing
  +----+----------+----------+-----+
       |          |          |        Back-to-back MsgReply() wakeups
       v          v          v
     [L0]       [L1]       [L2]       MMU-isolated lab-lane replicas
     CPU 1      CPU 2      CPU 3      (SCHED_SPORADIC 55 -> 12, 1.5 ms cap)
       ^          ^          ^
       +----------+----------+------- /proc/<pid>/as live XOR bit-flips (lab-seu)
```

### What you'll build
A minimal, dependency-free QNX 8.0 C11 system (`lab-arbiter`, `lab-lane`, `lab-seu`) in under 450 lines of code that:
- Runs 3 isolated control replicas across cores 1–3 synchronized by a CPU-0 arbiter at `100 Hz`.
- Survives live `/proc/<pid>/as` bit-flips across all three fault classes (**SDC**, **SEFI infinite loop**, and **SIGSEGV pointer corruption**) with `0` missed control cycles and sub-5 ms self-healing.

### What you'll learn
1. **`SCHED_SPORADIC` + `SchedSet()`** to demote a CPU-spinning thread from priority `55` to `12` after a `1.5 ms` budget in post-APS QNX 8.0.
2. **`ClockId(pid, 1)` + `clock_gettime()`** with `PROCMGR_AID_XPROCESS_QUERY` to audit cross-process CPU burn after a `TimerTimeout()`.
3. **Server-driven parallel lockstep** using `name_attach()`, parked `MsgSend()`, simultaneous `MsgReply()` wakeups, and `ThreadCtl(_NTO_TCTL_RUNMASK, ...)`.
4. **Solving the QNX `REPLY`-blocked `SIGKILL` deadlock** via `MsgError(ECANCELED)` and `_PULSE_CODE_UNBLOCK`.
5. **Verifying real multi-core execution** inside `tracelogger` / `traceprinter`.

### What you'll need
- A **QNX SDP 8.0** development environment ([QNX Everywhere non-commercial license](https://qnx.software/en/developers/get-started/qnx-everywhere)) on Linux or Windows WSL2 (`Ubuntu 24.04`), with `qcc`, `mkqnximage`, `tracelogger`, and `traceprinter`.
- Either a **4-vCPU QEMU `x86_64` VM** (covered in Step 1) or a **Raspberry Pi 5** (`aarch64le`).
- SSH + SCP access to the QNX 8.0 target (`root` or `qnxuser` with `PROCMGR_AID_XPROCESS_DEBUG` enabled).

---

## Step 1: Boot a 4-vCPU QNX 8.0 Target with Procfs Access
Duration: 5:00

Ensure your QNX SDP 8.0 environment is sourced in bash (Linux or WSL2 `Ubuntu 24.04`):

```bash
# On Windows WSL2 with nestedVirtualization=true, enable KVM first if needed:
sudo modprobe kvm_intel
source ~/qnx800/qnxsdp-env.sh
qcc -V | head -n 5
```

Create a 4-vCPU QEMU image with `--cpu=4` (note singular `--cpu`) and `--secure-procfs=no` so our `/proc/<pid>/as` fault injector can inspect and flip live memory pages during this lab:

```bash
mkdir -p ~/lockstep-lab && cd ~/lockstep-lab
mkqnximage --type=qemu --arch=x86_64 --cpu=4 --secure-procfs=no --run
```

Negative
: Use `--cpu=4` (singular), not `--cpus=4` — `mkqnximage` on QNX SDP 8.0 exits with `Unknown option --cpus`. Also note `--secure-procfs=no` is strictly for local fault-injection testing; production targets keep `--secure-procfs=yes` or grant `PROCMGR_AID_XPROCESS_DEBUG` via `secpol`.

If `virbr0` bridged networking is unavailable on WSL2, boot with QEMU user-mode port forwarding instead:

```bash
cd ~/lockstep-lab
qemu-system-x86_64 -smp 4 --enable-kvm --cpu host -m 1G \
  -drive file=output/disk-qemu.vmdk,if=ide,id=drv0 \
  -netdev user,id=net0,hostfwd=tcp::2222-:22 -device virtio-net-pci,netdev=net0 \
  -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
  -kernel output/ifs.bin -nographic
```

Verify your QNX 8.0 target has 4 CPUs online over SSH:

```bash
ssh -p 2222 root@127.0.0.1 "uname -a; pidin info"
```

Expected output:

```text
QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
CPU:X86_64 Release:8.0.0  FreeMem:838MB/1023MB BootTime:Dec 15 12:41:28 UTC 2026
Processes: 28, Threads: 165
Processor1: 524974 Intel 686 F6M140S1 2419MHz FPU
Processor2: 524974 Intel 686 F6M140S1 2419MHz FPU
Processor3: 524974 Intel 686 F6M140S1 2419MHz FPU
Processor4: 524974 Intel 686 F6M140S1 2419MHz FPU
```

---

## Step 2: Inspect and Build the Standalone 3-Lane Lab
Duration: 5:00

Clone the repository on your host and enter `codelab/lab/`:

```bash
git clone https://github.com/emarc99/triplex.git
cd triplex/codelab/lab
ls -1
```

You will see four compact C11 sources and a `Makefile`:
- [`lab_proto.h`](lab/lab_proto.h): `_Static_assert`-checked 64-byte lane state, Castagnoli `CRC-32C` digest (`0x82F63B78`), and branch-free `lab_compute_step()`.
- [`lab_lane.c`](lab/lab_lane.c): MMU-isolated worker pinned to CPU `1..3` with `SCHED_SPORADIC` (`55 -> 12`) and `PROCMGR_AID_EOL` lockdown.
- [`lab_arbiter.c`](lab/lab_arbiter.c): `CPU 0` `100 Hz` pulse loop, `MsgReply()` fan-out, `TimerTimeout()`, `ClockId()`, `2oo3` voting, safe `SIGKILL` + `posix_spawn()` + 56-byte scrubbing.
- [`lab_seu.c`](lab/lab_seu.c): External `/proc/<pid>/as` single-bit XOR injector (`sdc`, `sefi`, `crash`) with zero cheat branches inside `lab-lane`.

| Offset | Field (`lab_lane_state_t`) | Fault Mode (`lab-seu`) | Effect Without `2oo3` |
|---|---|---|---|
| `+0x07` | `integ_x` IEEE-754 exponent MSB (`0xBF`) | `sdc` (`XOR 0x40 -> 0xFF`) | Process stays alive, outputs `+50000 mN` hard-over (`-10000 mN` nominal) |
| `+0x3B` | `filter_iters` (`4`) | `sefi` (`XOR 0x40 -> 0x40000004`) | 1B+ iteration spin hangs the core until `SCHED_SPORADIC` demotes `55 -> 12` |
| `+0x35` | `guard_ptr` (bit 47) | `crash` (`XOR 0x80`) | Non-canonical / unmapped pointer dereference -> hardware `SIGSEGV` |

Build the binaries cleanly with `qcc` (pass `QNX_ARCH=gcc_ntoaarch64le` if targeting a Raspberry Pi 5):

```bash
make clean all
# Or for Raspberry Pi 5 (ARM64):
# make QNX_ARCH=gcc_ntoaarch64le clean all
```

Expected build output (`0` errors, `0` warnings under `-Werror`):

```text
qcc -Vgcc_ntox86_64 -std=c11 -O2 -Wall -Wextra -Werror lab_arbiter.c -o build/lab-arbiter -lm
qcc -Vgcc_ntox86_64 -std=c11 -O2 -Wall -Wextra -Werror lab_lane.c -o build/lab-lane -lm
qcc -Vgcc_ntox86_64 -std=c11 -O2 -Wall -Wextra -Werror lab_seu.c -o build/lab-seu -lm
```

Copy all three binaries onto the running QNX 8.0 target:

```bash
scp -P 2222 build/lab-arbiter build/lab-lane build/lab-seu root@127.0.0.1:/tmp/
```

---

## Step 3: Run Parallel 3-Core Lockstep (MsgReply Fan-Out)
Duration: 7:00

In naive client-server designs, one arbiter polls three workers sequentially over three separate RPCs. In **server-driven lockstep** ([`lab_lane.c`](lab/lab_lane.c)), each replica sends a `READY` / `RESULT` message via `MsgSend()` and stays **REPLY-blocked** on the arbiter's channel until the `10 ms` `CLOCK_MONOTONIC` timer pulse arrives.

Each replica pins itself to a distinct CPU core (`1 << (1 + lane_id)`):

```c
unsigned runmask = (1U << (1U + lane_id));
ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)runmask);
```

Negative
: Pass the runmask **by value cast to `void *`** (`(void *)(uintptr_t)runmask`), not `&runmask`! Passing a stack pointer interprets memory address bits as CPU cores — a classic QNX bug that silently pins threads to wrong or empty core sets.

Launch `lab-arbiter` on the QNX target (use `--timeout-ms 25` if your QEMU host lacks `/dev/kvm` and runs in software TCG emulation):

```bash
ssh -p 2222 root@127.0.0.1 "/tmp/lab-arbiter --timeout-ms 5 > /tmp/lab_arbiter.log 2>&1 &"
ssh -p 2222 root@127.0.0.1 'pidin -F "%a %n %p %J" | grep -E "PID|lab-"'
```

Expected `pidin` output (showing three isolated `lab-lane` replicas `REPLY`-blocked on `lab-arbiter`):

```text
 1667095 tmp/lab-arbiter                                                                   55f RECEIVE
 1675289 tmp/lab-lane                                                                      55s REPLY
 1675291 tmp/lab-lane                                                                      55s REPLY
 1675292 tmp/lab-lane                                                                      55s REPLY
```

Positive
: Notice `lab-arbiter` displays `55f RECEIVE` even though `SchedSet()` configured FIFO priority `62`: on QNX Neutrino, receiving a message from a priority-`55` lane inherits the client's priority (`55`) unless `_NTO_CHF_FIXED_PRIORITY` is set on the channel. When the priority-`62` timer pulse fires, the arbiter resumes at `62f`.

Check the first lines of `/tmp/lab_arbiter.log`:

```bash
ssh -p 2222 root@127.0.0.1 "head -n 6 /tmp/lab_arbiter.log"
```

Expected output (`vote_us` < 1 ms across all 3 cores):

```text
[ARBITER] QNX 8.0 lockstep started (CPU 0, prio 62, deadline=5 ms)
[READY] All 3 lanes pinned (CPUs 1..3): L0=1675289 (0x24522df000) L1=1675291 (0x518f3d1000) L2=1675292 (0x3e1bcc0000)
[TICK 0001] 3oo3 UNANIMOUS | voted=-10000 mN | crc=0x7f1fc271 | vote_us=946 | L0=1675289 L1=1675291 L2=1675292 | masked=0 heals=0 missed=0
[TICK 0050] 3oo3 UNANIMOUS | voted=-10000 mN | crc=0x7e18569d | vote_us=817 | L0=1675289 L1=1675291 L2=1675292 | masked=0 heals=0 missed=0
[TICK 0100] 3oo3 UNANIMOUS | voted=-10000 mN | crc=0xfde09859 | vote_us=153 | L0=1675289 L1=1675291 L2=1675292 | masked=0 heals=0 missed=0
```

Notice each lane mapped `lab_lane_state_t` at a **different ASLR virtual address** (`0x24522df000`, `0x518f3d1000`, `0x3e1bcc0000`), yet `lab_state_digest()` excludes `guard_ptr` so all three compute bit-exact identical `CRC-32C` values.

---

## Step 4: Inject Silent Data Corruption (/proc/\<pid\>/as) & Mask in 1 Cycle
Duration: 7:00

Inject a single real bit-flip into Lane 1's live exponent byte (`+0x07 ^= 0x40`) using `/proc/<pid>/as` (`O_RDWR`):

```bash
ssh -p 2222 root@127.0.0.1 "/tmp/lab-seu sdc 1; sleep 1; tail -n 5 /tmp/lab_arbiter.log"
```

Expected output (verified on QNX 8.0):

```text
lab-seu [sdc] -> Lane 1 (pid=1675291) @ 0x518f3d1007 : 0xbf -> 0xff (XOR 0x40)
[MASKED] tick=101 Lane 1 SDC rejected: raw=50000 mN (crc=0x49e3b65b) != majority=-10000 mN (crc=0xcc4054da)
[HEAL] tick=101 Lane 1 respawned (pid 1675291 -> 1736733) & scrubbed in 4578 us | 3oo3 restored
[TICK 0150] 3oo3 UNANIMOUS | voted=-10000 mN | crc=0xe3469d60 | vote_us=536 | L0=1675289 L1=1736733 L2=1675292 | masked=1 heals=1 missed=0
```

In one `10 ms` cycle, Lane 1 lied silently with `+50000 mN`, the `2oo3` voter kept `-10000 mN` on output, replaced PID `1675291` with fresh PID `1736733`, scrubbed its checkpoint state in **`4.58 ms`**, and resumed unanimous `3oo3` lockstep with **`missed=0`**.

---

## Step 5: Contain Runaway SEFI Hangs Without APS (SCHED_SPORADIC + ClockId)
Duration: 7:00

Now corrupt Lane 2's loop counter (`filter_iters`: `4 -> 0x40000004`, over 1 billion iterations). Because QNX 8.0 removed APS, [`lab_lane.c`](lab/lab_lane.c) protects its core using `SCHED_SPORADIC`:

```c
sp.sched_priority               = 55;        /* Initial high priority */
sp.sched_ss_low_priority        = 12;        /* Demoted once budget expires */
sp.sched_ss_max_repl            = 4;
sp.sched_ss_init_budget.tv_nsec = 1500000L;  /* 1.5 ms budget */
sp.sched_ss_repl_period.tv_nsec = 10000000L; /* 10.0 ms replenishment */
SchedSet(0, 0, SCHED_SPORADIC, &sp);
```

When Lane 2 exceeds the arbiter's `5 ms` `TimerTimeout()`, `lab-arbiter` audits its cross-process CPU time via `ClockId(pid, 1)` (`PROCMGR_AID_XPROCESS_QUERY`) and kills + respawns it cleanly.

Positive
: Official QNX SDP 8.0 documentation recommends POSIX `clock_getcpuclockid()` for portable code. This lab calls the underlying kernel call `ClockId(pid, 1)` directly so `tracelogger` records explicit `KER_CALL :CLOCK_ID/68` events during audits.

Negative
: **The QNX `REPLY`-Blocked `SIGKILL` Trap:** On QNX Neutrino, a thread blocked inside `MsgSend()` (`REPLY`-blocked) **will NOT terminate** on `kill(pid, SIGKILL)` until the server unblocks or errors its `rcvid` (`_PULSE_CODE_UNBLOCK`). Calling `waitpid(pid, &st, 0)` immediately after `kill()` deadlocks the arbiter forever! Always call `MsgError(parked_rcvid, ECANCELED)` **before** `kill(pid, SIGKILL)`, handle `_PULSE_CODE_UNBLOCK` with `MsgError(pulse.value.sival_int, EINTR)`, and reap with `waitpid(-1, &st, WNOHANG)`.

Trigger the live SEFI loop hang on Lane 2:

```bash
ssh -p 2222 root@127.0.0.1 "/tmp/lab-seu sefi 2; sleep 1; tail -n 4 /tmp/lab_arbiter.log"
```

Expected output:

```text
lab-seu [sefi] -> Lane 2 (pid=1675292) @ 0x3e1bcc003b : 0x00 -> 0x40 (XOR 0x40)
[SEFI] tick=215 Lane 2 timed out >5 ms (ClockId CPU burn=5986 us, SCHED_SPORADIC capped)
[HEAL] tick=215 Lane 2 respawned (pid 1675292 -> 1785883) & scrubbed in 2723 us | 3oo3 restored
[TICK 0250] 3oo3 UNANIMOUS | voted=-10000 mN | crc=0x1d4b0d3a | vote_us=425 | L0=1675289 L1=1736733 L2=1785883 | masked=2 heals=2 missed=0
```

---

## Step 6: Hardware SIGSEGV Recovery & Kernel Trace Verification (tracelogger)
Duration: 6:00

Flip bit 47 of Lane 0's local canary pointer (`guard_ptr`) while capturing a 3-second kernel trace with `tracelogger` (`lab_lane.c` sets `RLIMIT_CORE = 0` so QNX `dumper` does not stall channel teardown to write core files):

```bash
ssh -p 2222 root@127.0.0.1 'tracelogger -s 3 -f /tmp/lab.kev >/dev/null 2>&1 & TL=$!; sleep 0.4; /tmp/lab-seu crash 0; wait $TL; tail -n 4 /tmp/lab_arbiter.log'
```

Expected console output:

```text
lab-seu [crash] -> Lane 0 (pid=1675289) @ 0x24522df035 : 0x00 -> 0x80 (XOR 0x80)
[CRASH] tick=371 Lane 0 disconnected (_PULSE_CODE_DISCONNECT / SIGSEGV)
[HEAL] tick=371 Lane 0 respawned (pid 1675289 -> 1847321) & scrubbed in 4940 us | 3oo3 restored
[TICK 0700] 3oo3 UNANIMOUS | voted=-10000 mN | crc=0xd411978c | vote_us=350 | L0=1847321 L1=1736733 L2=1785883 | masked=3 heals=3 missed=0
```

All 3 lanes (`L0`, `L1`, `L2`) now run under brand-new PIDs (`1847321`, `1736733`, `1785883`) while maintaining **`missed=0` across 700 ticks**.

Copy `/tmp/lab.kev` to your host to inspect the kernel events with `traceprinter` (or **VS Code QNX Toolkit → System Profiler**):

```bash
scp -P 2222 root@127.0.0.1:/tmp/lab.kev .
traceprinter -f lab.kev | grep -E "SCHED_SET|CLOCK_ID|PROCCREATE_NAME|lab-" | head -n 30
```

On this 3-second `CRASH`/`HEAL` window, `traceprinter` decodes **`61,655` real kernel events** (`1.17 MB`), showing `lab-arbiter` pinned on **CPU 0 (`998` `THRUNNING` events)** and `lab-lane` distributed across **CPUs 1, 2, 3 (`122 / 322 / 325` events)** alongside `SCHED_SET` (`SCHED_SPORADIC`) calls. For reference, the 24-hit full Triplex storm trace ([`docs/artifacts/storm.kev`](https://github.com/emarc99/triplex/blob/main/docs/artifacts/storm.kev), `298,648` events across `27` PIDs) produces the timeline below:

![QNX SDP 8.0 4-Core Kernel Trace Timeline](img/kernel_trace_storm.svg)

---

## Step 7: Troubleshooting Common QNX 8.0 Pitfalls
Duration: 3:00

| Symptom | Root Cause on QNX SDP 8.0 | Fix |
|---|---|---|
| `mkqnximage: Unknown option --cpus` | QNX 8.0 CLI renamed the flag to singular `--cpu` | Use `mkqnximage --cpu=4 ...` |
| `/dev/kvm: No such file or directory` in WSL2 | Kernel module unloaded across WSL2 restarts | Run `sudo modprobe kvm_intel && sudo chmod 666 /dev/kvm`, or omit `--enable-kvm` and pass `--timeout-ms 25` to `lab-arbiter` |
| `open(/proc/<pid>/as, O_RDWR) failed: Permission denied` | Image built with default `--secure-procfs=yes` | Rebuild VM with `--secure-procfs=no` or grant `PROCMGR_AID_XPROCESS_DEBUG` in `secpol` |
| `ClockId(pid, 1)` returns `-1` (`EPERM`) | Cross-process CPU clock needs explicit ability | Retain `PROCMGR_AID_XPROCESS_QUERY` before calling `PROCMGR_AOP_LOCK \| PROCMGR_AID_EOL` |
| `lab-arbiter` hangs forever after `kill(pid, SIGKILL)` | Lane is `REPLY`-blocked in `MsgSend()` | Call `MsgError(parked_rcvid, ECANCELED)` **before** `kill()`, handle `_PULSE_CODE_UNBLOCK`, and use `waitpid(-1, &st, WNOHANG)` |
| `ld: cannot find -lpthread` | In QNX SDP 8.0, pthreads live in `libc` | Remove `-lpthread` from `qcc` link flags |

---

## Cleanup and Next Steps
Duration: 2:00

Clean temporary lab processes and scratch files from the QNX target:

```bash
ssh -p 2222 root@127.0.0.1 "slay -f lab-arbiter lab-lane; rm -f /tmp/lab-arbiter /tmp/lab-lane /tmp/lab-seu /tmp/lab_arbiter.log /tmp/lab_lanes.txt /tmp/lab.kev"
```

### Extending This Pattern: The Full Triplex Orbital Flight Computer

The rest of this repository extends `codelab/lab/` into a complete **2D Clohessy-Wiltshire orbital docking computer** verified against a 24-hit radiation storm (`0.0998 m` bit-exact docking, `1.62–5.43 ms` heals, `0` missed cycles in [`docs/QNX_TARGET_RESULTS.md`](https://github.com/emarc99/triplex/blob/main/docs/QNX_TARGET_RESULTS.md)):
- **Zero-Trust Resource Manager ([`src/qnx/drv_rcs.c`](https://github.com/emarc99/triplex/blob/main/src/qnx/drv_rcs.c)):** Uses `secpol_resmgr_attach()` + `ConnectClientInfoExt(..., _NTO_CLIENTINFO_GETTYPEID)` so rogue `/dev/rcs/thruster` writes fail with `EPERM`.
- **Policy-Derived Child Transitions ([`image/policy.txt`](https://github.com/emarc99/triplex/blob/main/image/policy.txt)):** `triplex-mgr` transitions workers into `lane_t` via `secpol_posix_spawnattr_settypeid()`.
- **Mission Control HUD ([`dashboard/index.html`](https://github.com/emarc99/triplex/blob/main/dashboard/index.html)):** Real-time HTML5 Canvas comparison proving why `1-Lane` and `1oo2 Dual` collide while `3oo3 Triplex` survives.

![Triplex Live QNX SDP 8.0 Mission Control HUD](img/mission_control_qnx8.png)
