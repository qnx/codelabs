id: qnx-safety-supervisor-untrusted-ai
title: A 1 kHz safety loop that survives its own drivers and an untrusted AI, on QNX 8.0
summary: Run a 1 kHz safety loop next to an untrusted AI process on QNX 8.0, break the drivers and the controller on purpose, contain 17 attacks with uids, abilities, a priority ceiling and a secure security policy, and prove it all with a kernel trace.
categories: Security, Real-Time
tags: advanced
platforms: QEMU
published: 2026-12-08
featured: false
status: published
authors: Alex Adeyemi Owoade
feedback_link: https://github.com/alexowoade/pulseguard-rt/issues

# A 1 kHz safety loop that survives its own drivers and an untrusted AI, on QNX 8.0

## Overview
Duration: 3:00

**Target:** QNX Neutrino 8.0, x86_64 under QEMU/KVM (no hardware needed)
**Time:** about 90 minutes
**You need:** QNX SDP 8.0 (free licence), a Linux host with KVM, Python 3 with numpy, gcc
**Repository:** `https://github.com/alexowoade/pulseguard-rt`

### What you will build and prove

You will run five QNX processes that control a simulated robot joint, then break them on purpose and watch the kernel trace show what happened:

1. Kill, deadlock and spin the joint driver. Torque goes off within 2.5 ms of the driver going silent, and the driver is replaced without a reboot.
2. Kill and freeze the safety controller. The simulated drive's own watchdog cuts torque, and the supervisor replaces the controller.
3. Let an "AI" process burn 100% CPU. The 1 kHz loop misses nothing.
4. Treat the AI process as compromised. It tries 17 attacks. On a default image 16 are refused by uids and `procmgr_ability()`, and one gets through. On a fully secure image with a priority ceiling, all 17 are refused, and the kernel refuses some of them before any server code runs.
5. Train the AI on data from the same C model that runs on the target, and compare it honestly with two plain detectors.

Each module ends with a checkpoint command and the output to expect. The numbers you see will differ slightly from these; the shapes should not.

## The target image
Duration: 8:00

Build a small x86_64 QEMU image and boot it.

```bash
source ~/qnx800/qnxsdp-env.sh
mkdir -p ~/qnx800/images/pulseguard-qemu && cd ~/qnx800/images/pulseguard-qemu
mkqnximage --noprompt --type=qemu --arch=x86_64 --hostname=pulseguard \
  --data-size=256 --data-inodes=24000 --ssh-ident="$HOME/.ssh/id_ed25519.pub" --build
```

Boot it from the disk image, with one flag that matters for every timing number later:

```bash
qemu-system-x86_64 --enable-kvm -cpu host -overcommit cpu-pm=on -smp 2 -m 1024M -nographic \
  -drive file=output/disk-qemu.vmdk,format=vmdk,if=ide,id=drv0 \
  -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
  -netdev user,id=net0,hostfwd=tcp::2222-:22 -device virtio-net-pci,netdev=net0
```

> **Gotcha: idle virtual CPUs wake late.** Without `-overcommit cpu-pm=on`, every idle halt of a virtual CPU exits to the host. The wake-up can take milliseconds. In our measurements an idle QNX guest showed 2.7 ms period spikes, and they vanished as soon as the virtual CPUs stayed busy. The flag keeps the halt inside the guest. It also makes each vCPU use a full host core.

> **Gotcha: guest-to-host UDP.** Do not add `hostfwd=udp::9001-:9001`. QEMU already routes guest UDP to `10.0.2.2`, and a hostfwd would take port 9001 away from the cockpit on the host.

**Checkpoint 1**

```bash
ssh -p 2222 root@127.0.0.1 'uname -a; pidin info | head -3; which tracelogger'
```
Expect `QNX pulseguard 8.0.0 ... x86_64`, two CPUs, and `/system/bin/tracelogger`.

## Build, deploy, look around
Duration: 8:00

```bash
git clone https://github.com/alexowoade/pulseguard-rt && cd pulseguard-rt
make all deploy
ssh -p 2222 root@127.0.0.1 'nohup /data/pulseguard/bin/supervisor > /tmp/pg.log 2>&1 < /dev/null & sleep 3; cat /tmp/pg.log'
```

`make all` builds with `-Werror`. `make deploy` copies the binaries to a staging directory and renames them into place. Copying straight over a running executable fails on QNX, and a half-finished deploy is easy to miss.

The five processes, and why each one exists:

| Process | Role |
| :--- | :--- |
| `joint_hw` | Stands in for a servo drive and the joint. It runs the physics on its own 1 kHz clock, so the world keeps moving whether software answers or not. |
| `sensor_rm` | The driver: a resource manager at `/dev/pulseguard/sensor` that writes commands into the drive's "registers" (shared memory). |
| `safety_ctrl` | The 1 kHz safety controller. |
| `anomaly_sidecar` | The AI. Untrusted by design. |
| `supervisor` | Starts everything in order and restarts what dies. |

**Checkpoint 2**

```bash
ssh -p 2222 root@127.0.0.1 'pidin -F "%a %b %N %p %U %J" | grep -E "joint|sensor|safety|anomaly|supervisor"; ls -l /dev/pulseguard/ /dev/shmem/ | grep -E "sensor|pg_"'
```
Expect five uids (0, 610, 611, 612, 613) and the controller's threads at 70f, 69f and 20f. The sidecar shows `15s` (sporadic), and the driver shows `69f`: it inherited the I/O thread's priority. The device node is `crw------- 612 612`, and the drive registers are `rw-rw---- 610 620`.

## The driver as a resource manager (`src/sensor_rm.c`)
Duration: 10:00

Three details are worth reading in the source.

**An extended OCB records who opened the device.** `IOFUNC_OCB_T` is defined before `<sys/iofunc.h>` is included, and the mount structure points at a custom `ocb_calloc`. `io_open()` reads the client's credentials with `iofunc_client_info_ext()` and refuses everyone except the controller's uid and root. Only an OCB opened by uid 612 may send `PG_DCMD_STEP_AND_READ`, so root can open the device to inject faults or run `cat`, but cannot drive the joint.

**Realistic hangs.** A driver that "hangs" by parking the request and then politely answering the kernel's unblock pulse is not hung. `PG_FAULT_HANG` blocks the handler thread on a semaphore, and `PG_FAULT_SPIN` busy-loops in it. In both modes the handler services nothing, unblock pulses included. A 5 s safety net ends both, so a broken experiment cannot wedge the VM.

> **Gotcha: `TimerTimeout` does not save a client from a truly stuck server.** On a channel with `_NTO_CHF_UNBLOCK` (every resource manager channel), a timed-out client stays REPLY-blocked until the server handles the unblock pulse. A stuck server never does. That is why the controller never sends to the driver from its real-time thread (Module 4).

**Privilege drop with priority inheritance intact.** The driver keeps `PROCMGR_AID_PRIORITY` after dropping root. Without it, QNX caps a non-root server's inherited priority at 63, so a controller at 69 would be served at 63, and anything at 64-68 could delay the reply. That is a priority inversion. You can see the fix in Checkpoint 2: the driver shows `69f`.

## A loop that never waits on another process (`src/safety_ctrl.c`)
Duration: 10:00

The 1 kHz thread receives timer pulses on a channel created with `_NTO_CHF_FIXED_PRIORITY | _NTO_CHF_PRIVATE`. No other process can connect to it (containment probe 15 tries), and no pulse can change its priority.

Every external interaction has a bounded cost:

- **Driver transactions** run in a separate I/O thread at 69. The loop posts a request, then spins on the completion flag against `ClockCycles()` for at most 500 us. Spinning is deliberate: QNX rounds blocking timeouts up to the 1 ms clock tick, which is too coarse for a 500 us budget.
- **One late reply is tolerated. Two in a row mean STO.** A single hypervisor stall should not cost a driver restart, and a driver that stops answering is caught 1.5 ms later.
- **STO goes through an independent line.** The controller owns a shared object, `/pg_sto_line`, read-only to the drive. It writes the STO request and a heartbeat there every cycle, so a hung driver cannot block torque off.
- **Hang reports run in their own thread.** After 3 ms of a stuck driver, the loop posts a semaphore. A report thread sends a message to the supervisor. It uses a message, not a pulse, because QNX refuses pulses from a non-root process to a root process, and because a message lets the supervisor check the sender's uid.
- **AI advice arrives as messages** to an advisory thread. That thread checks the sender's uid and range-checks the score. Because the channel does not use fixed priority, the thread runs at the AI's priority while it handles a message, and the AI pays for its own messages out of its sporadic budget.
- **Logging and UDP telemetry** run in a priority-20 thread that reads a seqlock snapshot. The real-time thread makes no file or network calls.

**Checkpoint 4**

```bash
ssh -p 2222 root@127.0.0.1 '/data/pulseguard/bin/fault_inject hang; sleep 2; /data/pulseguard/bin/fault_inject status; grep -E "STO|HUNG|RECOVERED" /tmp/pg.log | tail -4'
```
Expect `STO ENGAGED reason=DRIVER_HANG`, `DRIVER_HUNG corroborated -> SIGKILL`, a restart, and `RECOVERED ... in about 8 ms`, with `miss=0`.

## When the controller itself fails (`src/joint_hw.c`, `src/supervisor.c`)
Duration: 8:00

Run both experiments:

```bash
ssh -p 2222 root@127.0.0.1 'F=/data/pulseguard/bin/fault_inject; $F kill-ctrl; sleep 2; $F freeze-ctrl; sleep 2; $F status'
```

`kill-ctrl` is the easy case: `waitpid()` returns, and the supervisor restarts the controller within about a millisecond. The new controller starts with STO asserted and re-arms the drive only after it has read the joint.

`freeze-ctrl` sends `SIGSTOP`. The process is alive, so `waitpid()` sees nothing. Two layers catch it:

1. The drive watches the heartbeat on the STO line. After more than 5 ms of silence it latches STO by itself, as a real servo drive does with its STO input. Only a new `reset_token` from a live controller re-arms it.
2. The supervisor's stall thread watches the controller's published cycle counter. After 50 ms without progress it kills the controller, and the normal restart path takes over.

**Checkpoint 5:** `wdt_trips=1`, `ctrl_respawns=2`, `state=0` (NORMAL), and in the log `CONTROLLER STALLED 5x ms -> SIGKILL`.

## Containing a compromised AI process (`src/anomaly_sidecar.c`, `include/pg_common.h`)
Duration: 10:00

`pg_drop_privileges()` does three things in a fixed order:

1. While still root, it allows each ability on the keep list for the non-root domain and locks it, and denies and locks every other ability in both domains. Granting must happen first, because a non-root process can no longer grant itself anything.
2. It calls `setgroups`, `setgid` and `setuid` to switch to the process's own uid.
3. It denies and locks `SETUID` and `SETGID`, so there is no way back.

Now run the attacks:

```bash
ssh -p 2222 root@127.0.0.1 'F=/data/pulseguard/bin/fault_inject; $F exploit; sleep 1; $F probes'
```

**Checkpoint 6:** `16/17 blocked`. Probe 16 succeeds on purpose. Without `procnto -P`, any unprivileged thread may run at up to 63, which is enough to escape `SCHED_SPORADIC`. It is still below every safety thread, which is why those threads sit at 64 and above. Module 7 closes it. Note which mechanism stopped each of the other attacks:

| Probe | Stopped by |
| :--- | :--- |
| spawn, fork, I/O privileges, re-enabling an ability, setuid, pathspace, clock, W+X memory | locked `procmgr_ability()` |
| opening the actuator | the driver's `io_open()` uid check (EACCES) |
| drive registers, STO line, controller state | file modes on the shared objects (EACCES) |
| killing the controller | different uid (EPERM) |
| priority 71 | the unprivileged ceiling of 63 |
| fake timer ticks | `_NTO_CHF_PRIVATE` |
| forged hang report | the supervisor's uid check, and `forged_rejected=1` in the status |

> **Gotcha: a shared-memory reader can be crashed by its writer.** A process that can write a shared object can shrink it, and every process mapping the object then takes `SIGBUS` on its next read. That is why the AI talks to the controller with messages, not through a shared object the AI owns.

## The same rules, enforced by the kernel (`security/`, `image/`)
Duration: 15:00

So far a bug in a server's own checks would open a hole. A security policy moves the channel rules into the kernel. You will end with an image built with `--secpol=secure`, where every process runs under the policy.

1. **Learn.** Build a second image with `--secpol=develop` and no policy. Run the whole system once with `on -T pg_supervisor_t`; the supervisor spawns each child with `secpol_posix_spawnattr_settypeid()`. Also log in over ssh and copy a file with scp, so sshd's needs get recorded. Save `/dev/secpolgenerate/policy`. Ours is `security/learned/learned-develop.secpol`.
2. **Review.** `security/pulseguard.secpol` holds the PulseGuard rules, written against the intended channel graph. It contains no rule that lets `pg_sidecar_t` connect to `pg_sensor_rm_t` or `pg_supervisor_t`.
3. **Add what learning cannot see.** `security/hand-rules.secpol` holds two rules, each with its reason: `trace` for the root shell, because `secpolgenerate` owns the trace facility while learning, and `setuid:0 setgid:0` for sshd on x86_64.
4. **Merge and compile.** `make secpol` replaces every learned `pg_*` block with the reviewed rules, appends the hand rules, and compiles the result.
5. **Close the priority gap.** Copy `image/opt_pg_prio_ceiling` to `local/opt_scripts/`. This adds a `--pg-prio-ceiling` option to mkqnximage that passes `-P 16` to `procnto`, so unprivileged threads get priorities 1-15 only.
6. **Build secure.** `mkqnximage --secpol=secure --policy=security/pulseguard-image.secpol --pg-prio-ceiling=16 --build`.

> **Gotcha: a supplied policy must declare every type the image uses.** If you pass only your own types, boot fails with `on: Security type invalid (devb-eide)`. Start from a learned policy of the base system.

> **Gotcha: a spawned child inherits its parent's priority.** Under the policy, `pg_sidecar_t` may not use priorities above 15, and the sidecar failed to start with EPERM because it inherited the supervisor's 64. The supervisor now sets each child's start priority with `posix_spawnattr_setschedparam()`.

> **Gotcha: a new mkqnximage option needs a default.** If the image directory has a `local/options` file, mkqnximage loads it instead of computing defaults, and your new option is reported as unknown. Append `OPT_PG_PRIO_CEILING='no'` to `local/options` once.

> **Gotcha: in develop mode there is no kernel trace for you.** `secpolgenerate` owns the trace facility, so `tracelogger` records an empty file. In secure mode `secpolgenerate` is not running, and the trace works again, given the `trace` ability.

**Checkpoint 7:** on the secure image, `pidin -p 1 arg` shows `procnto-smp-instr ... -P 16`, and `fault_inject probes` shows 17/17 blocked. Probes 4 and 14 now fail with `Operation not permitted`, EPERM from `ConnectAttach`, instead of the servers' EACCES: the kernel refused them before the driver or supervisor ran any code. Probe 16 fails too.

## Verify, trace, benchmark, train
Duration: 15:00

**Verification with a kernel trace**

```bash
./scripts/run_verification.sh
```

The script injects every fault while `tracelogger` records. It decodes the trace with `traceprinter`, groups the events into one causal chain per fault, re-measures the loop from kernel timestamps, checks every invariant, and seals the bundle with SHA-256.

> **Gotcha: `traceprinter` sometimes prints a user event's data as a string.** When `d0` happens to be printable, the line contains `STR:"..."`, and the string can contain quotes. Anchor your parser on the hex fields. `parse_causal_trace.py` refuses to report anything if a single user event fails to parse.

**Benchmark, fairly**

`bench/rt_bench.c` compiles for both QNX and Linux, and `scripts/run_benchmarks.sh` runs it in a QNX guest and an Ubuntu guest with the same QEMU flags. In the results, both `SCHED_FIFO` loops hold up under a CPU storm, and the QNX default class does not, because equal priorities round-robin with a 4 ms slice. The point of QNX here is not raw single-thread latency. It is everything in Modules 3 to 7.

**Train and evaluate the AI**

```bash
make ml
```

`ml/gen_dataset.c` includes the same `pg_joint_model.h`, `pg_control_law.h` and `pg_features.h` as the target, so training data and runtime data come from one model. Labels come from simulator ground truth. The test set includes EMI bursts on the torque sensor as hard negatives, and two plain detectors are tuned on training data for comparison. In our run the MLP caught bearing wear earlier than a plain limit, but a plain encoder-discrepancy limit caught drift far sooner than the MLP. So drift detection now lives in the controller as a deterministic check, and the AI keeps the job it is better at.

**Cockpit**

```bash
python3 cockpit/server.py      # http://127.0.0.1:8088
```

The cockpit shows live telemetry and the jitter histogram, has buttons for every fault, shows the recorded evidence, and exports a SHA-256-stamped report.

## Porting to a board
Duration: 3:00

Everything is POSIX plus QNX APIs that are the same on aarch64. Build with `make ARCH=aarch64le`. Replace `joint_hw` with a real drive interface: map its registers with `mmap_device_memory()` in the driver, and wire the STO line to a GPIO or the drive's STO input. Measure again on the board before you rely on any number from this codelab.
