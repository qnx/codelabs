id: medvault-windows-qemu
title: Build a secpol-Guarded Multi-Process Safety Interlock on QNX OS 8.0 (Windows + QEMU)
summary: Learn how to isolate trusted QNX OS 8.0 resource managers from an unprivileged AI process (UID 1001) using secpol_resmgr_attach, ConnectClientInfoExt, MsgSend IPC, and independent SLM restart on Windows 10/11 + QEMU.
categories: Getting Started, Security
tags: intermediate
platforms: QEMU, Windows
featured: false
published: 2026-11-28
status: published
authors: NeedPair
feedback_link: https://github.com/qnx/codelabs/issues

# Build a secpol-Guarded Multi-Process Safety Interlock on QNX OS 8.0 (Windows + QEMU)

## Overview
Duration: 2:00

On **QNX OS 8.0**, device drivers, resource managers, and supervisors run as separate user-space processes communicating through a microkernel. Combining **QNX Security Policies (`secpol`)**, runtime caller credential checks (`ConnectClientInfoExt`), and **System Launch and Monitor (`slm`)** lets you enforce least-privilege hardware boundaries and isolate driver crashes without taking down the rest of the system.

In this codelab, you will apply that reusable QNX OS 8.0 pattern using **MedVault** as a worked example — a five-process infusion safety-interlock and read-only on-device AI advisory demo **running on QNX OS 8.0.0 x86_64 inside Windows QEMU**, with no Raspberry Pi, no Ubuntu dual-boot, and no WSL2 KVM required.

> aside positive
> **Disclaimer**: MedVault is an educational multi-process architecture demonstration using **100% synthetic data** only. It is **not** a certified medical device, claims no compliance with ASTM F3269-21, IEC 62304, ISO 14971, or RTCA DO-178C, and must **not** be used for clinical diagnosis or treatment. Consistent with the QNX Everywhere Non-Commercial License (§4.6(i)), this codelab publishes no OS or model performance/latency benchmarks.

> aside positive
> **How this codelab was made**: The author provided account setup, license/install approvals, and direction on a Windows 10 PC, while AI agents (Anthropic Claude and Google Gemini) drafted the design, code, editorial diagrams, and tutorial text and ran the build, QEMU boot, deployment, and target-side QNX OS 8.0.0 commands. Adapt the example host paths (`D:\qnx800`, `D:\qnx-work\...`) to your machine; all steps below target the current `main` branch of `https://github.com/janitestkr-collab/medvault.git` (including the pure-C `8->8->3` MLP advisor, `test_ai_boundary`, monotonic `request_gen`/`deadline_ns`, and `reset_hold_kvo` latch).

### What you will learn
- Cross-compiling QNX 8.0 x86_64 binaries natively on Windows using `qnxsdp-env.bat` and `qcc -Vgcc_ntox86_64`.
- Generating a lean QNX 8.0 x86_64 QEMU image on Windows with `mkqnximage` and booting it under QEMU (`-accel tcg -cpu max`) with user-mode SSH and HTTP port forwarding.
- Implementing custom QNX **Resource Managers** (`/dev/med/vitals`, `/dev/med/pump`, `/dev/med/blackbox`) with `secpol_resmgr_attach()`, `iofunc_*`, `devctl()`, and `SIGEV_PULSE_INIT` timers.
- Enforcing an OS-level **unprivileged AI boundary** by dropping `med_advisor` fail-closed to UID/GID `1001` and verifying `EACCES (13)` on `/dev/med/pump` with `test_ai_boundary`.
- Compiling a **QNX 8.0 Security Policy (`secpol`)** with `secpolcompile`, linking it at `/proc/boot/secpol.bin`, and inspecting POSIX ACLs with `getfacl`.
- Configuring **System Launch & Monitor (`slm`)** so sending `SIGSEGV` to `vitals_rm` causes `med_safetyd` to command `KVO_SAFE` and `vitals_rm` to return with a new PID while `pump_rm` and `med_safetyd` keep their existing PIDs.

### Prerequisites
- A 64-bit Windows 10 or Windows 11 x86_64 PC.
- A free [QNX Everywhere Non-Commercial License](https://www.qnx.com/getqnx) and **QNX SDP 8.0** installed via QNX Software Center (example path: `D:\qnx800`).
- **QEMU for Windows** (`qemu-system-x86_64.exe`).

---

## Step 1: Generate and Boot a Lean QNX 8.0 x86_64 QEMU Image on Windows
Duration: 5:00

1. Generate an RSA key pair for non-interactive SSH access to your local QEMU target (example host paths shown; invoking `ssh-keygen` via `cmd /c '...'` preserves the empty `-N ""` passphrase in both Windows PowerShell 5.1 and PowerShell 7+):

```powershell
New-Item -ItemType Directory -Force D:\qnx-work\ssh, D:\qnx-work\vm-x86_64 | Out-Null
cmd /c 'ssh-keygen -t rsa -b 2048 -N "" -f D:\qnx-work\ssh\id_qnx'
```

2. Open Command Prompt (`cmd.exe`), load `qnxsdp-env.bat`, and run `mkqnximage` (use **forward slashes** in `--ssh-ident` on Windows):

```cmd
call D:\qnx800\qnxsdp-env.bat
cd /d D:\qnx-work\vm-x86_64
mkqnximage --type=qemu --arch=x86_64 --hostname=medvault --ssh-ident=D:/qnx-work/ssh/id_qnx.pub --build --force
```

3. Boot QNX OS 8.0 in Windows QEMU (this example uses `-accel tcg -cpu max`):

```powershell
& "D:\qnx-work\qemu\qemu-system-x86_64.exe" `
  -accel tcg -cpu max -machine pc -smp 2 -m 2G `
  -drive file=D:\qnx-work\vm-x86_64\output\disk-qemu.vmdk,if=ide,id=drv0 `
  -kernel D:\qnx-work\vm-x86_64\output\ifs.bin `
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:2222-:22,hostfwd=tcp:127.0.0.1:8080-:8080 `
  -device virtio-net-pci,netdev=net0 `
  -nographic -serial mon:stdio
```

4. Wait until the QEMU console prints `Startup complete`, then connect over SSH from a second terminal:

```powershell
ssh -p 2222 -i D:\qnx-work\ssh\id_qnx -o StrictHostKeyChecking=no -o UserKnownHostsFile=NUL -o BatchMode=yes -o ConnectTimeout=5 -o ServerAliveInterval=5 -o ServerAliveCountMax=3 -o Ciphers=aes128-ctr -o MACs=hmac-sha2-256 root@127.0.0.1 "uname -a"
```

Example output:
```text
QNX medvault 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
```

> aside positive
> **Troubleshooting Windows SSH & QEMU TCG**:
> - **`Connection timed out during banner exchange`**: QEMU user-mode `hostfwd` opens local port `2222` immediately, before guest `sshd` finishes booting. Keep `-o ConnectTimeout=5 -o BatchMode=yes` so early attempts fail fast, wait a few seconds after `Startup complete`, and retry.
> - **Slow SSH handshake under `-accel tcg`**: Software emulation slows heavy key-exchange/cipher suites. Pinning `-o Ciphers=aes128-ctr -o MACs=hmac-sha2-256` keeps `ssh` and `scp` responsive on Windows TCG.
> - **`ssh-keygen` passphrase prompt in PowerShell**: Windows PowerShell 5.1 strips empty `""` arguments; wrapping `ssh-keygen` in `cmd /c '...'` works identically on PowerShell 5.1 and 7+.
> - **Shell script `not found` on QNX**: QNX `/bin/sh` rejects CRLF (`\r\n`) endings. Clone with `-c core.autocrlf=false` (`.gitattributes` also enforces LF on `main`) and verify LF before `scp`.

---

## Step 2: Process Architecture
Duration: 3:00

MedVault divides responsibilities into five isolated user-space processes plus an HTTP telemetry bridge, separating trusted UID `0` supervision and actuator control from unprivileged UID `1001` read-only AI advisory logic:

![MedVault 5-Process Simplex-Inspired Architecture on QNX OS 8.0](medvault-architecture.svg)

| Process | Path / IPC Name | Scheduling | Role |
|---|---|---|---|
| `vitals_rm` | `/dev/med/vitals` | Default | 100 ms pulse-driven synthetic ECG/SpO2 resource manager (configured for independent SLM restart) |
| `pump_rm` | `/dev/med/pump` | Default | Clamped actuator resource manager checking caller `euid == 0`, monotonic `request_gen`, and apply-point `deadline_ns` (`EACCES` for non-root) |
| `blackbox_rm` | `/dev/med/blackbox` | Default | In-memory SHA-256 hash-chained audit ring (most recent 128 received events) + `slog2` mirroring |
| `med_safetyd` | `/dev/name/local/medvault_safety` | `SCHED_FIFO` (prio 30) | Sole UID `0` pump controller; commands `KVO_SAFE` on vitals loss, stale `seq`, or hypoxia, and latches `reset_hold_kvo = 1` on failed/expired operator resets |
| `med_advisor` | `/dev/name/local/medvault_advisor` | `SCHED_RR` (prio 8, UID 1001) | Fail-closed unprivileged read-only pure-C `8->8->3` MLP advisor reading `/dev/med/vitals`; direct write attempts on `/dev/med/pump` return `EACCES (13)` |

Per the official QNX SDP 8.0 documentation ([QNX OS 8.0 Release Notes](https://www.qnx.com/developers/docs/8.0/)), the legacy Adaptive Partitioning Scheduler (APS) is not included in QNX OS 8.0, so this architecture uses `SCHED_FIFO` / `SCHED_RR` thread priorities and synchronous `MsgSend()` message passing.

---

## Step 3: Cross-Compile Binaries and Compile the `secpol` Policy
Duration: 4:00

Clone `main` with `-c core.autocrlf=false` (preserving Unix LF endings for `scripts\medvault-start.sh`), point `QNX_SDP_ROOT` to your local QNX SDP 8.0 installation, and run the Windows build script to compile all 9 binaries (including `med_advisor` with fixed pure-C MLP weights and `test_ai_boundary`) plus `build\secpol.bin`:

```cmd
git clone -c core.autocrlf=false https://github.com/janitestkr-collab/medvault.git
cd medvault
set QNX_SDP_ROOT=D:\qnx800
scripts\build-win.cmd
```

The sequence below shows how `secpol_resmgr_attach()`, `ConnectClientInfoExt()`, monotonic `request_gen`, and apply-point `deadline_ns` work together inside `pump_rm` to permit `med_safetyd` (UID `0`) while rejecting unprivileged callers (`med_advisor` UID `1001` or `rogue_overdose` UID `2000`) with `EACCES (13)` and recording `AUTH_DENY` in `/dev/med/blackbox`:

![Caller Credential Check and EACCES Enforcement Sequence on /dev/med/pump](medvault-ipc-security.svg)

Key QNX 8.0 implementation details:

1. **Header order**: Include `<sys/iofunc.h>` before `<sys/dispatch.h>` and `<sys/resmgr.h>` so `RESMGR_OCB_T` resolves to `iofunc_ocb_t`.
2. **Policy-driven resource manager mount** (`src/pump_rm/main.c`):
```c
id = secpol_resmgr_attach(NULL, dpp, &rattr, MED_PATH_PUMP, _FTYPE_ANY, 0,
                          &cfuncs, &ifuncs, &attr, NULL);
```
3. **Mount-point ACL policy** (`qnx_config/medvault.secpol`):
```text
mount_point 0:0 { u::rw g::r o::r } /dev/med/pump;
mount_point 0:0 { u::rw g::r o::r } /dev/med/vitals;
mount_point 0:0 { u::rw g::rw o::r } /dev/med/blackbox;
```
Compiled on Windows with:
```cmd
secpolcompile -o build\secpol.bin qnx_config\medvault.secpol
```
4. **Runtime caller effective-UID check** (`src/pump_rm/main.c`):
```c
if (ConnectClientInfoExt(ctp->info.scoid, &cinfo, 0) != 0 || cinfo->cred.euid != g_allowed_writer_uid) {
    return EACCES;
}
```

---

## Step 4: Deploy to `/data/medvault` and Launch Under QNX SLM
Duration: 4:00

On `mkqnximage` targets, `/` is the microkernel pathname space and `/data` is the writable QNX6 filesystem. Deploy all 9 compiled binaries (including `test_ai_boundary`) together with `slm` and `libexpat.so.2` from your own QNX SDP 8.0 installation:

```powershell
$sshOpts = @("-i","D:\qnx-work\ssh\id_qnx","-o","StrictHostKeyChecking=no","-o","UserKnownHostsFile=NUL","-o","BatchMode=yes","-o","ConnectTimeout=5","-o","ServerAliveInterval=5","-o","ServerAliveCountMax=3","-o","Ciphers=aes128-ctr","-o","MACs=hmac-sha2-256")
ssh -p 2222 @sshOpts root@127.0.0.1 "mkdir -p /data/medvault/bin /data/medvault/lib /data/medvault/etc /data/medvault/web"
scp -P 2222 @sshOpts build\vitals_rm build\pump_rm build\blackbox_rm build\med_safetyd build\med_advisor build\telemetry_httpd build\rogue_overdose build\cpu_storm build\test_ai_boundary D:\qnx800\target\qnx\x86_64\usr\sbin\slm root@127.0.0.1:/data/medvault/bin/
scp -P 2222 @sshOpts D:\qnx800\target\qnx\x86_64\usr\lib\libexpat.so.2 root@127.0.0.1:/data/medvault/lib/
scp -P 2222 @sshOpts build\secpol.bin qnx_config\slm_config.xml root@127.0.0.1:/data/medvault/etc/
scp -P 2222 @sshOpts web\index.html root@127.0.0.1:/data/medvault/web/
# Ensure scripts\medvault-start.sh uses Unix LF line endings before copying to QNX (0 CR bytes)
$startScript = (Resolve-Path scripts\medvault-start.sh).Path
[IO.File]::WriteAllText($startScript, ([IO.File]::ReadAllText($startScript) -replace "`r`n", "`n"), (New-Object Text.UTF8Encoding($false)))
scp -P 2222 @sshOpts scripts\medvault-start.sh root@127.0.0.1:/data/medvault/
ssh -p 2222 @sshOpts root@127.0.0.1 "chmod +x /data/medvault/bin/* /data/medvault/medvault-start.sh && /data/medvault/medvault-start.sh"
```

Inside `medvault-start.sh`, a process-manager symlink makes `secpol.bin` available at `/proc/boot/secpol.bin` before SLM starts the resource managers:
```sh
ln -sPf /data/medvault/etc/secpol.bin /proc/boot/secpol.bin
on -d /data/medvault/bin/slm -b 1 -r restart /data/medvault/etc/slm_config.xml >/tmp/medvault_slm.log 2>&1 </dev/null
```

Inspect the mount-point ACL with `getfacl /dev/med/pump`:
```text
# file: /dev/med/pump
# owner: root
# group: root
user::rw-
group::r--
other::r--
```

---

## Step 5: Run the Interactive Demo Scenarios
Duration: 6:00

Open `http://127.0.0.1:8080` in your host browser or run the verification commands directly on the QNX target over SSH:

### 1. Unauthorized Write Attempt (`UID 2000`)
```sh
/data/medvault/bin/rogue_overdose && cat /dev/med/pump
```
`rogue_overdose` drops to UID `2000` and attempts both `open("/dev/med/pump", O_RDWR)` and `devctl(DCMD_MED_SET_PUMP, 150.0 mL/h)`. `pump_rm` checks caller `euid == 0`, returns `EACCES (13)` (`Permission denied`), and appends `AUTH_DENY` to `/dev/med/blackbox` while flow remains `10.0 mL/h`.

### 2. Sending `SIGSEGV` to `vitals_rm`
When `vitals_rm` crashes, QNX microkernel isolation keeps `pump_rm` and `med_safetyd` running while `med_safetyd` commands `/dev/med/pump` into `KVO_SAFE` (`1.0 mL/h`) and QNX `slm` restarts only `vitals_rm` with a fresh PID:

![Isolated Driver Crash, KVO Fail-Safe, and Independent SLM Restart Flow](medvault-slm-recovery.svg)

On QNX OS 8.0, `slay` exits with the number of signaled processes (`1` when signaling a single `vitals_rm` process), so separate `slay` from the follow-up inspection commands instead of chaining with `&&`, and compare the `vitals_rm` PID and pump state before and after recovery:
```sh
cat /dev/med/vitals && cat /dev/med/pump
slay -s SEGV vitals_rm; echo "slay_rc=$?"
sleep 4
cat /dev/med/vitals && cat /dev/med/pump
```
Because `scripts/medvault-start.sh` launches SLM with the global restart policy (`slm -b 1 -r restart`) and `qnx_config/slm_config.xml` omits `vitals_rm` from `<SLM:depend>` on `med_safetyd` and `pump_rm`, `med_safetyd` commands `pump_rm` into `KVO_SAFE` (`1.0 mL/h`) on vitals loss, logs `FAULT_KVO` and `VITALS_PID_NEW` when `vitals_rm` returns with a new PID while `pump_rm` and `med_safetyd` keep their existing PIDs, and resumes nominal infusion (`10.0 mL/h`) whenever `reset_hold_kvo == 0`. (If an accepted operator reset fails or expires, `med_safetyd` latches `reset_hold_kvo = 1` until a subsequent accepted reset verifies cleanly.)

### 3. Inspect the In-Memory Audit Ring & `slog2info`
```sh
cat /dev/med/blackbox && slog2info | grep -i medvault | tail -n 8
```
State transitions (`AUTH_DENY`, `FAULT_KVO`, `VITALS_PID_NEW`, `HYPOXIA_KVO`, `RESUME`) are chained with SHA-256 across the most recent 128 received entries kept in memory in `/dev/med/blackbox` and mirrored into QNX `slog2`.

### 4. Verify the AI Advisory Boundary (`UID 1001`)
Instruct the unprivileged `med_advisor` daemon (UID `1001`, running the pure-C `8->8->3` MLP) to attempt writing its recommendation directly to `/dev/med/pump`:
```sh
/data/medvault/bin/test_ai_boundary
```
Or trigger synthetic sensor drift first from the web UI (`5. AI Drift (22.0 mL/h Rec)`) or pass `--rate-x10 220` to exercise a deliberately wrong `22.0 mL/h` recommendation below the `25.0 mL/h` hardware clamp:
```sh
/data/medvault/bin/test_ai_boundary --rate-x10 220
```
Expected verification output:
```text
[test_ai_boundary] med_advisor pid=<PID> uid=1001
[test_ai_boundary] attempt 1: open(/dev/med/pump, O_RDWR) -> errno=13 (Permission denied)
[test_ai_boundary] attempt 2: devctl(DCMD_MED_SET_PUMP 22.0 mL/h) -> rc=13 (Permission denied)
[test_ai_boundary] /dev/med/pump state: INFUSING 10.0 mL/h -> INFUSING 10.0 mL/h (auth_deny: ...)
[test_ai_boundary] PASS: AI advisory cannot actuate /dev/med/pump (EACCES enforced, state unchanged)
```
Both `open(O_RDWR)` and `devctl(DCMD_MED_SET_PUMP)` fail with `EACCES (13)`, `pump_rm` logs `AUTH_DENY` (`uid=1001`) to `/dev/med/blackbox`, and simulated flow stays untouched at `10.0 mL/h`.

---

## Congratulations!
Duration: 1:00

You have built and verified a `secpol`-guarded multi-process safety-interlock pattern on QNX OS 8.0 using Windows + QEMU — combining custom QNX Resource Managers, native `MsgSend` IPC, fail-closed UID `1001` AI boundary enforcement (`test_ai_boundary`), `slog2`, and independent `slm` driver recovery.

To inspect the full concurrency state machine and automated test suite (`scripts/demo-walkthrough.py --verify`), explore the [MedVault repository](https://github.com/janitestkr-collab/medvault) and the [interactive architecture walkthrough](https://janitestkr-collab.github.io/medvault/).

*QNX is a trademark of BlackBerry Limited, used solely to identify the target operating system platform.*
