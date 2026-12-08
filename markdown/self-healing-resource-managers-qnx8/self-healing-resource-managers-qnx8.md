id: self-healing-resource-managers-qnx8
title: Self-Healing Resource Managers on QNX 8.0 with HAM, Guardian Mirroring, and FD-Preserving Recovery
summary: Install the QNX 8.0 High Availability Manager (HAM), build a self-healing Resource Manager in C11 with native microkernel Pulses and /proc/ham introspection, and survive SIGKILL, SIGSEGV, heartbeat deadlocks, sliding-window escalation, and killing HAM itself in QEMU.
categories: Systems & Microkernel, High Availability
tags: intermediate
platforms: QEMU, Windows, Ubuntu
published: 2026-12-07
featured: false
status: published
authors: Xuliu Tang
feedback_link: https://github.com/e2289450629/qnx-ham-studio/issues

# Self-Healing Resource Managers on QNX 8.0 with HAM, Guardian Mirroring, and FD-Preserving Recovery

## Overview
Duration: 2:00

In safety-critical automotive, medical, and robotics systems, crashing drivers must never crash the operating system or leave control loops wedged on stale file descriptors. Because QNX OS 8.0 isolates drivers as user-space **Resource Managers** communicating over synchronous microkernel message passing, a failed driver can be terminated, restarted, or escalated to a safe-hold fallback without rebooting the kernel.

In this codelab, you will build and verify a complete self-healing microkernel architecture on **QNX OS 8.0 in QEMU** using QNX's native **High Availability Manager (`ham`, `libham`, and `/proc/ham`)**:

* Install the QNX SDP 8.0 HAM package (`com.qnx.qnx800.target.os_services.ham`) and pack `/system/bin/ham` into a QEMU image with `mkqnximage`.
* Write a C11 Resource Manager (`/dev/aegis/telemetry`) that self-attaches to HAM (`ham_attach_self`), emits liveness heartbeats (`ham_heartbeat`) compliant with QNX 8.0's `HAMHBEATMIN` (1000 ms) rule, registers `CONDDEATH`, `CONDHBEATMISSEDHIGH`, `ham_condition_state()` (`HEALTHY -> DEGRADED`), and `ham_condition_raise()` (sensor drift), and tracks crash budgets with a `CLOCK_MONOTONIC` sliding window.
* Avoid real-world QNX 8.0 pitfalls: the `_IO_STAT` vs. `EEXIST` circular wait on `ham_action_waitfor()`, attaching `ham_action_notify_pulse()` without disturbing `restart_primary` after dropping `PROCMGR_AID_SPAWN`, and keeping `ChannelCreate(0)` public so HAM can deliver pulses.
* Recover a deadlocked Resource Manager via `CONDHBEATMISSEDHIGH` + `ham_action_notify_signal(SIGKILL)` and wake the client immediately via `ChannelCreate` + `MsgReceivePulse` + `pthread_cond_timedwait(CLOCK_MONOTONIC)`.
* Escalate sliding-window crash loops into a deterministic zero-output fallback Resource Manager (`ham_action_execute`).
* Keep a control client alive with zero crashes, stateful config re-sync (`qnx_ha_set_recovery_cb()`), and zero file-descriptor leaks using thread-safe `open()` + `dup2()` via the Apache-2.0 header-only library `qnx_ha_client.h` (bridging the gap left by legacy QNX 7.1 `libha`), verified through `DCMD_PROC_INFO` and `ConnectServerInfo()`.
* **Kill `/system/bin/ham` itself with `SIGKILL`** and watch QNX HAM's built-in **Guardian** promote itself into the new HAM daemon while keeping all supervision intact.
* Validate `mkqnximage` / IFS buildfiles (`qnx-ham check-image`), introspect `/proc/ham` live (`qnx-ham inspect`), scan C/C++ drivers (`qnx-ham scan`, 12 rules + SARIF 2.1.0), and enforce HA invariants in CI using [QNX-HAM Studio](https://github.com/e2289450629/qnx-ham-studio) (Apache-2.0).

### What you'll need

* A free non-commercial [QNX Everywhere](https://www.qnx.com/products/everywhere/) license and **QNX SDP 8.0** installed locally.
* **QEMU** (`qemu-system-x86_64`) on Windows or Linux (no physical board required).
* Python 3.10+ and `git` for the host CLI, C/C++ scanner, static SPOF auditor, and Workbench.

---

## Install the QNX 8.0 HAM Package
Duration: 3:00

A fresh QNX SDP 8.0 baseline installation includes the compiler toolchain (`qcc`) and `mkqnximage`, while the High Availability Manager lives in a dedicated free QNX Software Center package: **`com.qnx.qnx800.target.os_services.ham`**.

Install it via QNX Software Center GUI or the headless CLI:

```bash
qnxsoftwarecenter_clt \
  -myqnx.user "YOUR_MYQNX_EMAIL" \
  -myqnx.password "YOUR_MYQNX_PASSWORD" \
  -destination "$QNX_BASE" \
  -installPackage com.qnx.qnx800.target.os_services.ham
```

Verify that the headers, target libraries, and daemons are present for both `x86_64` and `aarch64le`:

```bash
ls "$QNX_TARGET/usr/include/ha/ham.h"
ls "$QNX_TARGET/x86_64/usr/sbin/ham" "$QNX_TARGET/x86_64/usr/lib/libham.so.2"
```

Open `$QNX_TARGET/usr/include/ha/ham.h` and notice a critical QNX 8.0 constant:

```c
#define HAMHBEATMIN 1000000000UL /* minimum hb interval (1000 msec) */
```

Passing a heartbeat period smaller than `1000 ms` (`HAMHBEATMIN`) to `ham_attach_self()` fails with `EINVAL`. Always clamp or validate heartbeat periods to `>= 1000 ms`.

---

## Clone QNX-HAM Studio and Cross-Compile the Target Suite
Duration: 4:00

Clone the Apache-2.0 repository and install the host CLI:

```bash
git clone https://github.com/e2289450629/qnx-ham-studio.git
cd qnx-ham-studio
pip install -e "./host[dev]"
```

Source your QNX SDP 8.0 environment (`source ~/qnx800/qnxsdp-env.sh` on Linux/WSL, or `call %USERPROFILE%\qnx800\qnxsdp-env.bat` on Windows) and compile all five QNX 8.0 target binaries with `qcc`:

```bash
make -C target
```

This builds five zero-warning, hardened C11 binaries for `gcc_ntox86_64` (pass `ARCH=gcc_ntoaarch64le` for Raspberry Pi 5):

| Binary | QNX 8.0 APIs Used | Role |
|---|---|---|
| `aegis_sensor_rm` | `resmgr_attach`, `dispatch_block`, `ham_attach_self`, `ham_condition`, `ham_condition_state`, `ham_condition_raise`, `ham_action_restart`, `ham_action_execute`, `ham_action_notify_signal`, `ham_action_notify_pulse`, `ham_heartbeat`, `procmgr_ability`, `ConnectClientInfoExt` | Primary telemetry Resource Manager at `/dev/aegis/telemetry` with `CLOCK_MONOTONIC` sliding-window escalation |
| `aegis_fallback_ctl` | `resmgr_attach`, `iofunc_devctl_default`, `procmgr_ability` | Zero-output safe-hold Resource Manager launched on escalation |
| `aegis_ctrl_client` | `ChannelCreate`, `MsgReceivePulse`, `pthread_cond_timedwait(CLOCK_MONOTONIC)`, `devctl`, `open`, `dup2` (`qnx_ha_client.h`) | Event-driven HA client waking immediately on HAM Pulses (`10/11/12/13/14`) and re-syncing config via post-recovery callbacks |
| `ham_studio_agent` | `/proc/<pid>/as` (`DCMD_PROC_INFO`), `ConnectServerInfo()`, `/proc/ham` tree introspection, `KILL_ENTITY`, `INJECT_RAISE_FAULT` | Universal on-target microkernel auditor and authenticated TCP `:5555` chaos bridge |
| `test_qnx_ha_client` | `qnx_ha_client.h` (`pthread_mutex_t`, `dup2`, recovery callbacks, `write`, failure propagation) | Standalone C11 unit test binary (runs on QNX 8.0 and Linux CI) |

---

## Build and Boot a HAM-Enabled QNX 8.0 QEMU Image
Duration: 5:00

Create a clean working directory outside your repository and initialize a QEMU `x86_64` image with `mkqnximage`:

```bash
mkdir -p ~/qnx-vm/qnx800-ham-qemu
cd ~/qnx-vm/qnx800-ham-qemu
mkqnximage --type=qemu --arch=x86_64 --ssh-ident=none --hostname=qnx-ham-target
```

Append the HAM runtime and your compiled binaries to `local/snippets/system_files.custom`:

```text
lib/libham.so.2=usr/lib/libham.so.2
[type=link] lib/libham.so=libham.so.2
bin/ham=usr/sbin/ham
bin/hamctrl=usr/sbin/hamctrl
bin/aegis_sensor_rm=/path/to/qnx-ham-studio/target/build/gcc_ntox86_64/aegis_sensor_rm
bin/aegis_fallback_ctl=/path/to/qnx-ham-studio/target/build/gcc_ntox86_64/aegis_fallback_ctl
bin/aegis_ctrl_client=/path/to/qnx-ham-studio/target/build/gcc_ntox86_64/aegis_ctrl_client
bin/ham_studio_agent=/path/to/qnx-ham-studio/target/build/gcc_ntox86_64/ham_studio_agent
bin/test_qnx_ha_client=/path/to/qnx-ham-studio/target/build/gcc_ntox86_64/test_qnx_ha_client
```

Validate your `system_files.custom` snippet before flashing with `qnx-ham check-image local/snippets/system_files.custom --strict` (catches missing `libham.so.2`, missing `libham.so` symlink, missing `ham`/`hamctrl`, or legacy `libha.so`), then rebuild the disk image:

```bash
qnx-ham check-image local/snippets/system_files.custom --strict
mkqnximage --build
```

Boot QNX OS 8.0 in QEMU (note `-cpu max` for x86_64 TCG support and user-mode port forwarding for `:5555`):

```bash
qemu-system-x86_64 \
  -m 2G -smp 2 -cpu max \
  -kernel output/ifs.bin \
  -drive file=output/disk-qemu,format=raw,if=ide \
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:5555-:5555 \
  -device virtio-net-pci,netdev=net0 \
  -nographic -serial mon:stdio
```

Wait for `Startup complete`, verify QNX 8.0 is running, and execute the standalone `qnx_ha_client.h` unit test directly inside QNX:

```sh
uname -a
# QNX qnx-ham-target 8.0.0 ... x86pc x86_64
/system/bin/test_qnx_ha_client
# {"test":"test_qnx_ha_client","passed":true,"reopens":24,"recovery_cbs":21,"orig_fd":3}
# (21 successful recovery callbacks + 3 forced-callback-failure retry checks)
```

---

## Understanding Three Critical QNX 8.0 HAM Patterns
Duration: 4:00

Before triggering faults, inspect three real-world QNX 8.0 HAM behaviors encoded in `target/src/aegis_sensor_rm.c`.

### Pattern 1: Avoid the `_IO_STAT` vs. `EEXIST` Circular Wait
When `CONDDEATH` executes `ham_action_restart()` followed by `ham_action_waitfor("/dev/aegis/telemetry", 5000)`, HAM probes `/dev/aegis/telemetry` (`_IO_STAT`) **before** deleting the previous entity record. If the newly restarted Resource Manager calls `ham_attach_self()` synchronously on the main thread before entering `dispatch_block()`:

1. HAM's `waitfor` blocks waiting for `_IO_STAT` from `dispatch_block()`.
2. `ham_attach_self()` returns `EEXIST` because HAM has not finished tearing down the previous entity.

**Fix:** Call `resmgr_attach()` and enter `dispatch_block()` immediately on the main thread, and run `ham_attach_self()` (with a bounded `EEXIST` retry loop) plus `ham_heartbeat()` from a worker thread:

```c
for (int attempt = 0; attempt < 25; ++attempt) {
    ehdl = ham_attach_self(g_entity_name, hb_ns, g_low_missed, g_high_missed, 0);
    if (ehdl != NULL || errno != EEXIST) break;
    sleep_ms(50); /* Wait while HAM clears the previous generation after _IO_STAT */
}
```

### Pattern 2: Recovering a Deadlocked Process with `CONDHBEATMISSEDHIGH` + Microkernel Pulses
A deadlocked Resource Manager is still alive in `/proc`, so `ham_action_restart()` alone will not replace it. Attach `ham_action_notify_signal()` to `CONDHBEATMISSEDHIGH` so HAM terminates the frozen PID with `SIGKILL` and notifies the client's QNX Channel via `ham_action_notify_pulse()`:

```c
ham_condition_t *c_hb = ham_condition(ehdl, CONDHBEATMISSEDHIGH, "on_hb_missed_high", 0);
ham_action_notify_signal(c_hb, "kill_frozen_rm", 0, getpid(), SIGKILL, 0, 0, 0);
ham_action_notify_pulse(c_hb, "pulse_hb_miss", 0, g_notify_pid, g_notify_chid, AEGIS_PULSE_HB_MISSED, (int)g_generation, 0);
```

### Pattern 3: Preserve `restart_primary` After Dropping `PROCMGR_AID_SPAWN`
After `aegis_sensor_rm` registers its restart policy with HAM, it denies and locks `PROCMGR_AID_SPAWN` and `PROCMGR_AID_FORK` via `procmgr_ability()` for least-privilege hardening. When a client dynamically subscribes a QNX Channel via `DCMD_AEGIS_SUBSCRIBE_PULSE` (validated with `ConnectClientInfoExt()`), attach `ham_action_notify_pulse()` onto the existing condition handle rather than recreating `ham_action_restart()`:

```c
ham_condition_t *c_death = ham_condition_handle(0, g_entity_name, "on_death", 0);
if (c_death != NULL) {
    ham_action_t *p = ham_action_notify_pulse(
        c_death, "pulse_restarted", 0, g_notify_pid, g_notify_chid, AEGIS_PULSE_RM_DEATH, (int)g_generation, 0);
    if (p) ham_action_handle_free(p);
    ham_condition_handle_free(c_death);
}
```

---

## Live Microkernel Chaos Lab in QNX 8.0 QEMU
Duration: 6:00

Inside your QNX 8.0 QEMU serial shell, launch HAM (with automatic Guardian mirroring), the primary Resource Manager, the recovery-aware client, and the microkernel auditor agent:

```sh
/system/bin/ham -vv -f /tmp/ham.log >/dev/null 2>&1 &
sleep 1
/system/bin/aegis_sensor_rm -F -p /dev/aegis/telemetry -i 1000 -l 1 -h 2 -m 2 -w 30 -f /system/bin/aegis_fallback_ctl >/tmp/rm.log 2>&1 &
sleep 1
/system/bin/aegis_ctrl_client -p /dev/aegis/telemetry -r 25 -b 250 -t 200 >/tmp/client.log 2>&1 &
QNX_HAM_AGENT_TOKEN=qnx-demo-token /system/bin/ham_studio_agent -p 5555 >/tmp/agent.log 2>&1 &
```

> aside positive
> **Tip:** Pass `-F` to `aegis_sensor_rm` to opt in to chaos fault-injection `devctl()` commands (disabled by default; verified via `ConnectClientInfoExt()`), set `QNX_HAM_AGENT_TOKEN` (or `-k <token>`) on `ham_studio_agent` to authenticate TCP chaos commands, and always pass `-f /tmp/ham.log` to `/system/bin/ham`. To shut HAM and its Guardian down cleanly later, run `/system/bin/hamctrl -stop`.

Inspect live microkernel state and QNX's native `/proc/ham` virtual filesystem tree:

```sh
/system/bin/ham_studio_agent -c STATUS
/system/bin/ham_studio_agent -c INSPECT_HAM
```

You will see TWO `ham` processes (the 8-thread primary daemon and its 1-thread Guardian mirror), the live `/proc/ham/aegis_sensor_rm/.info` stats (`HeartBeat Period: 1.000000000s`, `HeartBeat State: HEALTHY`), and `aegis_ctrl_client` holding `orig_fd: 3, cur_fd: 3, fds: 4, pulse_chid: 1, last_config_gain: 250`.

### Exercise 1: Kill the Driver (`SIGKILL`) and Verify Pulse + Recovery Callback + Zero-Leak Reconnect
```sh
/system/bin/ham_studio_agent -c INJECT_SIGKILL
sleep 2
/system/bin/ham_studio_agent -c STATUS
```
Notice:
* `aegis_sensor_rm` now has a **new PID** and `gen: 2`.
* `aegis_ctrl_client` has the **exact same PID**, `crashed: false`, `orig_fd: 3 == cur_fd: 3`, `fds: 4` (zero FD leak), `reopen_count: 1`, `recovery_cb_count: 1` (re-synced `last_config_gain: 250`), and `pulse_rx_count: 1` (`last_pulse_code: "AEGIS_PULSE_RM_DEATH"`).

### Exercise 2: Trigger `CONDSTATE` / `CONDRAISE` and Freeze Heartbeats (Deadlock Detection)
```sh
/system/bin/ham_studio_agent -c INJECT_RAISE_FAULT
/system/bin/ham_studio_agent -c INJECT_DEADLOCK
sleep 4
/system/bin/ham_studio_agent -c STATUS
```
Inspect `/tmp/ham.log`. First, `DCMD_AEGIS_RAISE_FAULT` triggers `ham_entity_condition_state(DEGRADED)` (Pulse `13`) and `ham_entity_condition_raise(DRIFT)` (Pulse `14`). Next, freezing heartbeats causes QNX HAM to fire `CONDHBEATMISSEDHIGH` (`aegis_sensor_rm/on_hb_missed_high/kill_frozen_rm`, delivering Pulse `11` and `SIGKILL`), which immediately triggers `CONDDEATH` (`on_death/log_restart`) and restarts `/dev/aegis/telemetry` with Pulse `10` (`AEGIS_PULSE_RM_DEATH`).

Reference capture from the automated verification run (launched with `-m 50` during Scenarios 1–3; in your `-m 2` interactive shell, the restart command will show `-m 2`):

```text
40.486219720s: User: aegis_sensor_rm/on_state_degraded/log_state_degraded: CONDSTATE HEALTHY->DEGRADED transition reported to HAM
40.486...s: Ham: Notify pulse code/value:13/31 to pid/chid: 3801109/1
40.487427255s: Ham: Entity Condition Raised: aegis_sensor_rm
40.488329054s: User: aegis_sensor_rm/on_fault_raised/log_fault_raised: CONDRAISE internal sensor drift fault reported to HAM
40.488...s: Ham: Notify pulse code/value:14/2 to pid/chid: 3801109/1
...
41.711081582s: Ham: Entity "aegis_sensor_rm" with pid: 3956754 died
41.712026732s: User: aegis_sensor_rm/on_death/log_restart: CONDDEATH detected; restarting primary Resource Manager
41.714880312s: Ham: Restarted: /system/bin/aegis_sensor_rm -p /dev/aegis/telemetry -e aegis_sensor_rm -i 1000 -l 1 -h 2 -m 50 -w 30 -f /system/bin/aegis_fallback_ctl -N 3801109 -C 1 -F
41.721992035s: Ham: Notify pulse code/value:10/31 to pid/chid: 3801109/1
```

### Exercise 3: Exhaust Sliding-Window Budget -> `SAFE_FALLBACK` Escalation
Inject crashes within the `window_sec` window until starts exceed `max_restarts`. HAM calls `ham_action_execute()` to spawn `aegis_fallback_ctl` on the exact same `/dev/aegis/telemetry` path and delivers Pulse `12` (`AEGIS_PULSE_ESCALATED`):

```text
25.525713541s: Ham: Entity "aegis_sensor_rm" with pid: 4653074 died
25.527112607s: User: aegis_sensor_rm/on_death/log_escalate: Restart budget exhausted; escalating to safe fallback
25.527294333s: Ham: Executing: /system/bin/aegis_fallback_ctl -p /dev/aegis/telemetry
25.530015632s: Ham: Waiting for /dev/aegis/telemetry for 5000 milliseconds
25.533905169s: Ham: Notify pulse code/value:12/2 to pid/chid: 4247573/1
```

`aegis_ctrl_client` transparently reconnects over the exact same file descriptor slot (`dup2`) and switches cleanly to `mode: "SAFE_FALLBACK"` with `sensor_milli: 0`.

### Exercise 4: Kill HAM Itself (`SIGKILL`) -> Guardian Self-Resurrection
```sh
/system/bin/ham_studio_agent -c INJECT_KILL_HAM
sleep 2
/system/bin/ham_studio_agent -c STATUS
```
Observe QNX HAM's built-in Guardian promote its original PID into the new 8-thread HAM daemon while spawning a brand-new Guardian mirror PID, preserving supervision for `aegis_sensor_rm` and `aegis_ctrl_client`. Run `/system/bin/ham_studio_agent -c "KILL_ENTITY aegis_sensor_rm"` right afterward to confirm the Resource Manager still restarts and the client recovers with `0` crashes and `orig_fd == cur_fd == 3`.

---

## Scan C/C++ Code, Introspect `/proc/ham`, and Enforce HA in CI
Duration: 4:00

Even on developer laptops or CI runners **without QNX SDP 8.0 installed**, you can scan real QNX C/C++ codebases, audit declarative topologies, generate multi-RM C11 scaffolds, and inspect captured QNX 8.0 sessions.

### 1. Static-Scan Real QNX C/C++ Source Code & Check IFS Images (SARIF 2.1.0 + JUnit)
Return to your host terminal in the cloned repository root (outside the QEMU VM directory):
```bash
cd /path/to/qnx-ham-studio
mkdir -p out
qnx-ham scan target/src --strict
qnx-ham scan examples/flawed_lidar_driver.c --sarif out/lidar.sarif --junit out/lidar.xml
qnx-ham check-image examples/valid_system_files.custom --strict
qnx-ham check-image examples/flawed_system_files.custom --sarif out/image.sarif
```
`target/src` passes with `0` errors; `examples/flawed_lidar_driver.c` exits `1` and reports **11 findings across 10 QNX 8.0 rules** (`10` errors, `1` warning from `QNXC001–QNXC012`), including legacy QNX 7.1 `<ha/ha.h>` (`QNXC008`), sub-`HAMHBEATMIN` (`QNXC001`), dangling `_RESMGR_PTR` stack buffers (`QNXC009`), `ham_action_restart()` after `PROCMGR_AID_SPAWN` denial (`QNXC010`), Linux `/proc/<pid>/fd` paths (`QNXC011`), and `ChannelCreate(_NTO_CHF_PRIVATE)` blocking HAM pulses (`QNXC012`).

### 2. Catch YAML SPOF Bugs and Generate Multi-Entity & Black-Box C11 Scaffolds
```bash
qnx-ham audit topologies/degraded-spof-bad.yaml --diff --write-repaired out/fixed.yaml --sarif out/audit.sarif
qnx-ham audit out/fixed.yaml --strict
qnx-ham generate topologies/adas-multi-rm-ha.yaml --out out/adas-scaffold
qnx-ham generate topologies/blackbox-external-ha.yaml --out out/blackbox-scaffold
```
Both generated scaffolds compile with `0` warnings via `qcc` for `x86_64` and `aarch64le` (writing per-architecture outputs into `build/$(ARCH)/`). Running the generated 2-RM ADAS pair side by side demonstrates microkernel fault isolation: terminating `radar_sensor_rm` heals radar transparently while `brake_actuator_rm` and `brake_safety_monitor` continue with `reopen_count == 0`.

### 3. Reverse-Discover Live `/proc/ham` and Launch the Workbench
With the QEMU guest and `ham_studio_agent` still running from the previous step:
```bash
qnx-ham inspect --qemu-host 127.0.0.1 --qemu-port 5555 --agent-token qnx-demo-token --export-yaml out/discovered.yaml
qnx-ham serve --mode replay --port 8080 --agent-token qnx-demo-token # passes token so Live mode works immediately
```
Open `http://127.0.0.1:8080` (or try the zero-install [online static replay](https://e2289450629.github.io/qnx-ham-studio/)) to step through the recorded 120-trial QNX OS 8.0 QEMU verification evidence, inspect `/tmp/ham.log` and `/proc/ham`, scan C source and IFS buildfiles, explore the dynamic YAML SPOF topology graph, or switch to **Live QEMU Target** mode.

![QNX-HAM Studio Avionics Telemetry Console showing HAM Guardian promotion, Native Pulses, and 120-trial functional proof](workbench-guardian-promotion.png)

---

## Summary and Next Steps
Duration: 1:00

You have built, crashed, scanned, and verified a self-healing QNX OS 8.0 microkernel architecture end to end:

* Installed `com.qnx.qnx800.target.os_services.ham` and configured HAM + Guardian mirroring in QEMU.
* Used native QNX 8.0 `libham` conditions (`CONDDEATH`, `CONDHBEATMISSEDHIGH`, `ham_condition_state`, `ham_condition_raise`, `CONDABNORMALDEATH`), actions (`ham_action_restart`, `ham_action_execute`, `ham_action_notify_signal`, `ham_action_notify_pulse`, `ham_action_waitfor`), `ChannelCreate`/`MsgReceivePulse` event-driven wakeup, `/proc/ham` introspection, and microkernel inspection (`DCMD_PROC_INFO`, `ConnectServerInfo`).
* Kept clients alive with zero crashes, stateful config recovery callbacks, and constant file descriptor counts via thread-safe `qnx_ha_client.h` (`open()` + `dup2()`, see [docs/QNX_HA_CLIENT.md](https://github.com/e2289450629/qnx-ham-studio/blob/main/docs/QNX_HA_CLIENT.md)).
* Automated 12-rule C/C++ scanning (`qnx-ham scan`), 6-rule IFS image checking (`qnx-ham check-image`), 12-rule YAML SPOF auditing (`qnx-ham audit`), SARIF 2.1.0 + JUnit XML exports, and multi-entity + black-box C11 scaffolding (`qnx-ham generate`).

### Further reading
* [QNX-HAM Studio Repository & 120-Trial + 2-RM Proof Evidence](https://github.com/e2289450629/qnx-ham-studio)
* [Migrating from QNX 7.1 `libha` to QNX 8.0 (`qnx_ha_client.h`)](https://github.com/e2289450629/qnx-ham-studio/blob/main/docs/QNX_HA_CLIENT.md)
* [QNX OS 8.0 High Availability Framework Documentation](https://www.qnx.com/developers/docs/8.0/)
