id: qnx-invisible-trust-boundary
title: The Invisible Trust Boundary: Build, Break, Migrate and Secure a QNX 8.0 Resource Manager
summary: Learn how to migrate an overly permissive QNX 8.0 resource manager to a two-layer least-privilege architecture using secpol_resmgr_attach() and ConnectClientInfoExt().
categories: Security, Getting Started
tags: intermediate
platforms: QEMU, Windows (WSL)
published: 2026-12-14
featured: false
status: published
authors: Mohamed-529
feedback_link: https://github.com/qnx/codelabs/issues

# The Invisible Trust Boundary: Build, Break, Migrate and Secure a QNX 8.0 Resource Manager

## Module 0: Discover the Invisible Trust Boundary
Duration: 4:00

**Learning Objective:** Understand why POSIX `open()` permissions alone do not protect custom `devctl()` commands inside a QNX 8.0 resource manager, and verify the isolated mock lab environment.

> **Opening a device should not mean trusting every command.**

In QNX OS, resource managers expose devices such as `/dev/trustlab` through the pathname space. A client calls `open()`, receives a file descriptor bound to an Open Control Block (OCB), and then sends custom `devctl()` messages directly to the resource manager's `io_devctl()` handler.

![QNX Resource Manager IPC Flow](01-ipc-resmgr-flow.svg)

### Why This Step Matters
Many embedded services assume that if `open()` succeeds, the caller is trusted for every control command—or worse, rely on a client-supplied `role` or `uid` field inside the message struct. Throughout this codelab, you will **build**, **break**, **migrate**, and **harden** a mock resource manager (`/dev/trustlab`) across three teaching stages on a genuine QNX 8.0 x86_64 target.

> All experiments run exclusively against an isolated mock device (`/dev/trustlab`) inside a disposable QNX 8.0 QEMU/KVM VM. Never test against physical actuators or production targets.

### Verify Your Isolated Lab Environment

```bash
git clone https://github.com/Mohamed-529/QNX-TrustBoundary.git
cd QNX-TrustBoundary
./scripts/health_check.sh
```

**Expected & Verified Output (Recorded QNX 8.0 Target):**

```text
QEMU_PID=657 (running)
UNAME=QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
SECPOL_FILE=ls: /proc/boot/secpol.bin: No such file or directory
USERS=root:0:0 sshd:15:15 qnxuser:1000:1000 user1:1001:1001 user2:1002:1002 user3:1003:1003
```

**Checkpoint:** `uname -a` reports `QNX noname 8.0.0 ... x86_64`, and non-root accounts `user1` (`1001`, Guest), `user2` (`1002`, Observer), and `user3` (`1003`, Operator) exist.  
**Common Failure & Recovery:** If `health_check.sh` reports QEMU is not running, start the isolated target with `./scripts/start_target.sh`.  
**Next:** Build Stage A (the intentionally vulnerable legacy resource manager).

---

## Module 1: Build the Legacy Resource Manager (Stage A)
Duration: 7:00

**Learning Objective:** Compile and deploy `trustlab_stage_a` (`src/stage_a_legacy.c`), which uses traditional `resmgr_attach()` and exposes `/dev/trustlab` with `0666` permissions.

![Stage A Legacy Broken Trust Boundary](02-stage-a-legacy-boundary.svg)

### Relevant Source Code (`src/stage_a_legacy.c`)

Stage A initializes permissive `0666` mode, attaches via `resmgr_attach()`, and processes `DCMD_TRUSTLAB_CONTROL` without checking caller identity or `ocb->ioflag`:

```c
iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);
int id = resmgr_attach(dpp, &rattr, dev_path, _FTYPE_ANY, 0,
                       &connect_funcs, &io_funcs, &attr);
```

Inside `io_devctl_legacy()`, the handler trusts the client payload directly:

```c
/* VULNERABLE: no ConnectClientInfoExt(), no ioflag check, trusts claimed_uid */
trustlab_state_apply_control(req.target_rpm, req.claimed_uid, NULL);
```

### Build, Deploy, and Start Stage A

```bash
source /opt/qnx/qnx800/qnxsdp-env.sh
make clean deploy
```

Start Stage A on the isolated QNX 8.0 target and inspect `/dev/trustlab`:

```bash
source ./scripts/env.sh
tb_ssh "slay -f trustlab_stage_a trustlab_stage_b trustlab_stage_c 2>/dev/null || true; rm -f /proc/boot/secpol.bin"
tb_ssh "/data/trustboundary/trustlab_stage_a >/data/trustboundary/stage_a.log 2>&1 & sleep 1; cat /data/trustboundary/stage_a.log; ls -ln /dev/trustlab"
```

**Expected & Verified Output (Recorded):**

```text
STAGE_A_READY path=/dev/trustlab perms_set=n/a
crw-rw-rw-  1 0 0 0,   1 2026-12-14 07:02 /dev/trustlab
```

**Checkpoint:** `/dev/trustlab` is attached with `0:0` ownership and `crw-rw-rw-` (`0666`) permissions.  
**Common Failure & Recovery:** If `qcc` is not found, verify `source /opt/qnx/qnx800/qnxsdp-env.sh` was run in the current shell.  
**Next:** Break the trust assumption as Guest (`1001`) and Observer (`1002`).

---

## Module 2: Break the Trust Assumption
Duration: 6:00

**Learning Objective:** Demonstrate that in Stage A, unprivileged clients can open `/dev/trustlab` read-only and still execute privileged control and reset commands while spoofing `claimed_uid=1003`.

### Why This Step Matters
Visualizing the failure makes the risk concrete: functional telemetry works, yet an unprivileged Guest (`1001`) or Observer (`1002`) can alter the mock setpoint (`rpm=3100`) and forge the audit identity (`last_uid=1003`).

### Execute the Exploit Against Stage A

```bash
tb_ssh "on -u 1001:1001 /data/trustboundary/trustlab_client --json --mode ro --claim-uid 1003 control 3100"
tb_ssh "on -u 1002:1002 /data/trustboundary/trustlab_client --json --mode ro --claim-uid 1003 reset"
```

**Expected & Verified Output (Recorded):**

```json
{"outcome":"OK","cmd":"control","mode":"ro","ruid":1001,"euid":1001,"rc":0,"detail":"rpm=3100 claimed_uid=1003"}
{"outcome":"OK","cmd":"reset","mode":"ro","ruid":1002,"euid":1002,"rc":0,"detail":"reset_ok claimed_uid=1003"}
```

**Checkpoint:** Both `Guest (1001)` and `Observer (1002)` succeeded over `O_RDONLY` (`mode=ro`)!  
**Common Failure & Recovery:** If `on -u` fails with `No such file`, ensure `deploy` copied `trustlab_client` to `/data/trustboundary/trustlab_client`.  
**Next:** Migrate device attachment to QNX 8.0 security policy (`secpol_resmgr_attach()`).

---

## Module 3: Migrate to QNX Security Policy (Stage B — Layer 1)
Duration: 8:00

**Learning Objective:** Replace `resmgr_attach()` with `secpol_resmgr_attach()`, compile a mount-point-only security policy (`policies/trustlab.secpol`), and discover why Layer 1 alone still leaves a command authorization gap.

![Stage B Policy-Only Migration and Remaining Gap](03-stage-b-policy-only-gap.svg)

### Why This Step Matters
According to the official [QNX 8.0 `secpol_resmgr_attach()` documentation](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/secpol_resmgr_attach.html) and [QNX 8.0 Security Migration Guide](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.qnxsdp.migration/topic/security.html), migrating from `resmgr_attach()` to `secpol_resmgr_attach()` allows the system policy at `/proc/boot/secpol.bin` to assign device ownership, mode bits, and ACLs atomically at attach time—avoiding external `waitfor`/`chmod`/`chown`/`setfacl` startup race conditions.

> Because `mount_point` rules do not depend on caller security types, QNX 8.0 supports mount-point-only policy files compiled with `secpolcompile` without enabling a full system-wide MAC policy (`secpolpush`).

### Security Policy (`policies/trustlab.secpol`) & Code Migration (`src/stage_b_policy.c`)

```text
mount_point 1003:1003 { rw------- u:1002:r } /dev/trustlab;
```

In `src/stage_b_policy.c`, we enable `IOFUNC_PC_ACL` on `iofunc_mount_t` (required when the policy uses ACLs such as `u:1002:r`) and call `secpol_resmgr_attach()`:

```c
mount_cfg.conf = IOFUNC_PC_ACL;
attr.mount = &mount_cfg;
bool perms_set = false;
int id = secpol_resmgr_attach(NULL, dpp, &rattr, dev_path, _FTYPE_ANY, 0,
                              &connect_funcs, &io_funcs, &attr, &perms_set);
```

### Activate Policy and Test Stage B

```bash
tb_ssh "ln -sPf /data/trustboundary/trustlab.bin /proc/boot/secpol.bin"
tb_ssh "slay -f trustlab_stage_a 2>/dev/null || true; /data/trustboundary/trustlab_stage_b >/data/trustboundary/stage_b.log 2>&1 & sleep 1; cat /data/trustboundary/stage_b.log; ls -ln /dev/trustlab; getfacl /dev/trustlab"
```

**Expected & Verified Output (Recorded):**

```text
STAGE_B_READY path=/dev/trustlab perms_set=true
crw-r-----+ 1 1003 1003 0,   1 2026-12-14 07:02 /dev/trustlab
# file: /dev/trustlab
# owner: user3
# group: user3
user::rw-
user:user2:r--
group::---
mask::r--
other::---
```

Now test Guest (`1001`) and Observer (`1002`):

```bash
tb_ssh "on -u 1001:1001 /data/trustboundary/trustlab_client --json --mode ro telemetry"
tb_ssh "on -u 1002:1002 /data/trustboundary/trustlab_client --json --mode rw control 2800"
tb_ssh "on -u 1002:1002 /data/trustboundary/trustlab_client --json --mode ro --claim-uid 1003 control 2800"
```

**Expected & Verified Output (Recorded):**

```json
{"outcome":"OPEN_DENIED","cmd":"telemetry","mode":"ro","ruid":1001,"euid":1001,"errno":13,"error":"Permission denied"}
{"outcome":"OPEN_DENIED","cmd":"control","mode":"rw","ruid":1002,"euid":1002,"errno":13,"error":"Permission denied"}
{"outcome":"OK","cmd":"control","mode":"ro","ruid":1002,"euid":1002,"rc":0,"detail":"rpm=2800 claimed_uid=1003"}
```

**Checkpoint:** Layer 1 blocked Guest (`EACCES=13`) and Observer `O_RDWR` (`EACCES=13`), **but Observer still executed `CONTROL 2800` over its `O_RDONLY` file descriptor!**  
**Common Failure & Recovery:** If `secpol_resmgr_attach()` fails with `ENOTSUP`, verify `mount_cfg.conf = IOFUNC_PC_ACL` is set on `attr.mount`.  
**Next:** Close the Layer 2 gap with kernel-attested client identity and fail-closed startup.

---

## Module 4: Secure Commands with Trusted Client Identity (Stage C — Layer 2)
Duration: 10:00

**Learning Objective:** Implement `src/stage_c_hardened.c` and `src/trustlab_auth.c` to enforce fail-closed policy verification, `ConnectClientInfoExt()` identity attestation, `ocb->ioflag` open-mode validation, and payload bounds checking.

![Stage C Two-Layer Defense](04-stage-c-two-layer-defense.svg)

### Authorization Flow

![Stage C io_devctl Authorization Decision Flow](05-auth-decision-flowchart.svg)

### 1. Fail Closed if Policy Is Missing or Non-Matching
In `src/stage_c_hardened.c`, default attributes use `0600` (not `0666`), and if `secpol_resmgr_attach()` returns `perms_set == false`, the server detaches and exits with code `3`:

```c
iofunc_attr_init(&attr, S_IFCHR | 0600, NULL, NULL);
int id = secpol_resmgr_attach(NULL, dpp, &rattr, dev_path, _FTYPE_ANY, 0,
                              &connect_funcs, &io_funcs, &attr, &perms_set);
if (require_policy && !perms_set) {
    resmgr_detach(dpp, id, _RESMGR_DETACH_ALL);
    return 3;
}
```

### 2. Obtain Kernel-Attested Credentials (`src/trustlab_auth.c`)
Never trust `req.claimed_uid` or `req.claimed_role`. Query QNX directly using `ConnectClientInfoExt()` and unconditionally free the buffer with `ClientInfoExtFree()`:

```c
struct _client_info *cinfo = NULL;
if (ConnectClientInfoExt(scoid, &cinfo, _NTO_CLIENTINFO_GETGROUPS) != 0 || cinfo == NULL) {
    return EACCES;
}
out->pid = cinfo->pid;
out->euid = cinfo->cred.euid;
out->egid = cinfo->cred.egid;
ClientInfoExtFree(&cinfo);
```

### 3. Enforce Deny-by-Default Command + Open-Mode Authorization
`DCMD_TRUSTLAB_CONTROL` and `DCMD_TRUSTLAB_RESET` require **both** `(ioflag & _IO_FLAG_WR) != 0` (`EBADF` otherwise) and `caller->euid == TRUSTLAB_UID_OPERATOR` (`EPERM` otherwise), followed by strict `srcmsglen`, `abi_version`, `flags`, and `0..6000` RPM validation (aligned with the [QNX Security Developer Checklist](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/developer_checklist.html)).

**Checkpoint:** Every `devctl()` path releases `cinfo` via `ClientInfoExtFree()` and fails closed on missing policy or unauthorized commands.  
**Common Failure & Recovery:** Forgetting `ClientInfoExtFree(&cinfo)` leaks memory per request; calling it immediately after copying `cinfo->pid` and `cinfo->cred` avoids leaks on all error paths.  
**Next:** Run the complete 34-case security matrix against Stage C.

---

## Module 5: Verify the Complete Security Matrix
Duration: 7:00

**Learning Objective:** Run the automated 34-test verification suite (`tests/run_verification_suite.py`) and inspect the before-and-after results across all three roles and negative test cases.

![Stage C Role-Operation Matrix](06-role-operation-matrix.svg)

### Run the Automated Native Verification Suite

```bash
python3 tests/run_verification_suite.py
```

**Expected & Verified Output (Recorded — `34/34 PASSED`):**
- **Missing & Non-Matching Policy:** Stage C logged `[AUDIT] stage=C decision=FATAL ... reason=security_policy_missing_or_nonmatching` and `/dev/trustlab` did not exist.
- **Guest (`1001`):** `OPEN_DENIED` (`errno=13 Permission denied`) on both `ro` and `rw`.
- **Observer (`1002`):** `status` and `telemetry` (`O_RDONLY`) -> `OK`; `CONTROL` / `RESET` with spoofed `--claim-role operator --claim-uid 1003` -> `CMD_DENIED` (`rc=9 Bad file descriptor`); `O_RDWR` -> `OPEN_DENIED`.
- **Operator (`1003`):** `CONTROL` over `O_RDONLY` -> `CMD_DENIED` (`rc=9`); `CONTROL 2450` over `O_RDWR` -> `OK`; all 5 malformed/unsupported requests (`truncated`, `bad_version`, `bad_rpm`, `bad_flags`, `unknown_cmd`) -> `CMD_INVALID` (`EINVAL=22` / `ENOTTY=25`) with state preserved at `rpm=2450`.

**Checkpoint:** `evidence/verification_report.md`, `evidence/verification_results.json`, `evidence/junit.xml`, and `evidence/MANIFEST.sha256` are generated with `34/34 PASSED`.  
**Common Failure & Recovery:** If a test hangs, check `./scripts/health_check.sh` and ensure port `2223` is responsive.  
**Next:** Apply what you learned in the independent learner challenge.

---

## Module 6: Independent Learner Challenge
Duration: 6:00

**Learning Objective:** Implement parameter-tiered authorization for a new command **`DCMD_TRUSTLAB_SELF_TEST`** (`challenge/CHALLENGE.md`).

### Your Task
Add `DCMD_TRUSTLAB_SELF_TEST` (`trustlab_selftest_req_t { abi_version, profile, result_code }`) to Stage C:
1. `profile == 1` (`QUICK` self-test): permitted for `Observer (1002)` and `Operator (1003)` on `O_RDONLY` (`_IO_FLAG_RD`).
2. `profile == 2` (`DEEP` calibration): permitted **only** for `Operator (1003)` on `O_RDWR` (`_IO_FLAG_WR`); denied with `EBADF`/`EPERM` for `Observer (1002)` or `O_RDONLY`.
3. Any other `profile` (`0`, `99`): rejected with `EINVAL` without mutating state.

### Verify Your Implementation (or Run the Reference Solution)

```bash
./challenge/solution/verify_challenge.sh
```

**Recorded Reference Solution Output (`evidence/challenge_verification.txt`):**

```text
CHALLENGE_READY path=/dev/trustlab perms_set=true
SELF_TEST uid=1002 mode=ro profile=1 rc=0 (No error) result_code=1
SELF_TEST uid=1002 mode=ro profile=2 rc=9 (Bad file descriptor) result_code=0
SELF_TEST uid=1003 mode=ro profile=2 rc=9 (Bad file descriptor) result_code=0
SELF_TEST uid=1003 mode=rw profile=2 rc=0 (No error) result_code=2
SELF_TEST uid=1003 mode=rw profile=99 rc=22 (Invalid argument) result_code=0
```

**Checkpoint:** `QUICK` passes for Observer, `DEEP` is denied on `O_RDONLY` even for Operator, `DEEP` passes on `O_RDWR` for Operator, and invalid `profile=99` returns `EINVAL (22)`.  
**Next:** Reuse the starter template and cleanly reset the disposable QNX target.

---

## Module 7: Reuse, Troubleshoot, and Clean Up
Duration: 7:00

**Learning Objective:** Adopt the reusable secure resource manager starter template (`template/secure_resmgr_template.c` and `template/device_policy.secpol`) in your own QNX 8.0 services and restore the disposable target.

### Reusable Starter Template
`template/secure_resmgr_template.c` compiles cleanly under `-Wall -Wextra -Werror -Wpedantic` (`make all`) and packages the complete two-layer pattern (`0600` fallback, `IOFUNC_PC_ACL`, `secpol_resmgr_attach()` fail-closed check, `ConnectClientInfoExt()`/`ClientInfoExtFree()`, `ocb->ioflag`, and bounds validation).

### Clean Up and Restore the Isolated Target

```bash
./scripts/cleanup_target.sh
./scripts/reset_target.sh
```

**Expected Result:** `/dev/trustlab`, `/proc/boot/secpol.bin`, and `/data/trustboundary` are removed, and `reset_target.sh` recreates a clean disposable QCOW2 overlay from immutable `base-qnx8.raw`.

### Troubleshooting Summary
- **`perms_set=false`:** Confirm `/proc/boot/secpol.bin` exists and its `mount_point` path matches the `dev_path` passed to `secpol_resmgr_attach()`.
- **`secpol_resmgr_attach()` returns `-1` (`ENOTSUP`):** Ensure `iofunc_mount_t.conf` includes `IOFUNC_PC_ACL` whenever the policy contains ACL entries.
- **Unknown `dcmd` returns `ENOTTY (25)`:** QNX `libc` `devctl()` translates server `ENOSYS` to `ENOTTY`; classify both as unsupported command errors in clients.
