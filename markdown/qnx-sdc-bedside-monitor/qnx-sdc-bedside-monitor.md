id: qnx-sdc-bedside-monitor
title: A Standard Medical-Device Network on QNX 8.0 (IEEE 11073 SDC)
summary: Run Dräger's open-source IEEE 11073 SDC stack on QNX 8.0 in QEMU, port what it needs with qnx-ports' abuild, and build a real-time alarm that keeps going when the network side is killed.
categories: Porting & Open Source
tags: intermediate
platforms: QEMU, Windows (WSL)
published: 2026-12-12
featured: false
status: published
authors: Jemima Manwana
feedback_link: https://github.com/qnx/codelabs/issues

# A Standard Medical-Device Network on QNX 8.0 (IEEE 11073 SDC)

## Overview
Duration: 3:00

**Source code on GitHub:** [github.com/jemimamanwana/qnx-sdc](https://github.com/jemimamanwana/qnx-sdc)

**Run IEEE 11073 SDC on QNX, with a real-time alarm that survives a crash.**

> **Research and demo use only. Not for clinical use.**

| | |
|---|---|
| Time | about 90 minutes, of which about 30 is unattended builds |
| Level | intermediate: you're comfortable in a Linux shell; no QNX experience needed |
| You need | a Windows 11 PC with WSL2 (Ubuntu 24.04), virtualization enabled, about 15 GB free, internet, and a free [QNX Everywhere](https://www.qnx.com/products/everywhere/) licence to install QNX SDP 8.0 |

> **Per the QNX licence, this codelab and its repo publish no QNX timer or IPC timing.** Results are counts and pass/fail.

### What you'll build

```
QNX 8.0.5 in QEMU                                          WSL2 Ubuntu
rtcore (C++, SCHED_FIFO) ──MsgSend/MsgReply── gateway.py ──SDC──► consumer_ws.py ──WebSocket──► dashboard
  owns the vitals + alarm                      (sdc11073)          (sdc11073)
```

A simulated bedside monitor:
- A **real-time core** on QNX owns the vital signs and the tachycardia alarm.
- A separate **SDC gateway** publishes them with Dräger's standard-conformant `sdc11073` stack.
- A **consumer** on Linux shows them on a web dashboard.

Then you `kill -9` the gateway and watch the alarm keep going.

### What you'll learn

- How to boot the QNX 8.0.5 Quick Start image and use it as a native build host (`apk`, `abuild`)
- Why medical-device discovery (WS-Discovery multicast) needs a bridged network, and how to set one up in WSL
- How to port a Python C extension to QNX as an aports package (lxml)
- QNX message passing (`name_attach`, `MsgSend`, `MsgReply`), timer pulses, SCHED_FIFO and slog2
- How splitting real-time and network code into separate processes gives fault isolation
- How QNX's System Launch and Monitor (SLM) starts processes in order and restarts the one that fails
- How a QNX resource manager turns a process's state into a file you can `cat`

Each step ends with a **✅ Checkpoint** showing what you should see. Every checkpoint output is taken from this project's `evidence/` logs.

## Install QNX SDP 8.0 and clone the project
Duration: 10:00

1. Install QNX SDP 8.0 with the QNX Software Center into `~/qnx800` in WSL. Include the **QNX SDP 8.0 Quick Start Target Image for QEMU** (it lands in `~/qnx800/images/qemu`).
2. Clone this repo:
   ```bash
   git clone https://github.com/jemimamanwana/qnx-sdc.git ~/qnx-sdc && cd ~/qnx-sdc
   source ~/qnx800/qnxsdp-env.sh
   echo "$QNX_TARGET"
   ```

✅ **Checkpoint:** `$QNX_TARGET` prints `…/qnx800/target/qnx`. If it's empty, you ran the script instead of *sourcing* it.

> **QNX note.** The SDP has two halves: `QNX_HOST` (tools that run on your PC, like `qcc`) and `QNX_TARGET` (headers and libraries for the QNX side). In this codelab we mostly build *on* QNX itself, the way qnx-ports does.

## A network where multicast works
Duration: 5:00

SDC devices find each other with WS-Discovery: UDP multicast to `239.255.255.250:3702`. QEMU's default user-mode networking drops multicast, so we make a Linux bridge, `br-qnx`, that acts like a real switch.

```bash
sudo bash scripts/host-setup.sh      # once: packages, lets QEMU attach to br-qnx, runs net-up.sh
sudo bash scripts/net-up.sh          # after every WSL restart
```

`net-up.sh` gives WSL `192.168.77.1/24` and turns IGMP snooping off on the bridge. It routes multicast out of the bridge, adds NAT so the guest can reach the internet, and starts a DHCP server for `.100`–`.150`.

✅ **Checkpoint:** `ip -br addr show br-qnx` shows `192.168.77.1/24`. It reads DOWN until the guest attaches; that's expected.

## Boot QNX 8.0.5
Duration: 5:00

Make a working copy of the image, so the SDP's original stays untouched, and boot it headless on the bridge:

```bash
mkdir -p target/quickstart && cp -a --sparse=always ~/qnx800/images/qemu/qemu/. target/quickstart/
bash scripts/run-quickstart.sh
export QNX_IP=192.168.77.114          # use the address run-quickstart.sh printed
```

✅ **Checkpoint:** `quickstart up at 192.168.77.114` (your address may differ). The first boot of a fresh image takes a few minutes; the script waits for it.

Now test multicast in both directions. This is the go/no-go test for SDC:
```bash
scp scripts/mcast-test.py qnxuser@$QNX_IP:      # password: qnxuser (the documented Quick Start default)
ssh qnxuser@$QNX_IP 'python3 mcast-test.py recv '$QNX_IP' 15' &
python3 scripts/mcast-test.py send 192.168.77.1 10
```
Then run the same test the other way round (QNX sends, WSL receives).

✅ **Checkpoint:** 10/10 packets each way ([`evidence/network/multicast-qnx805.log`](https://github.com/jemimamanwana/qnx-sdc/blob/main/evidence/network/multicast-qnx805.log)).

## Turn the guest into a build host
Duration: 5:00

```bash
bash scripts/qnx-buildhost-setup.sh $QNX_IP
```

This script:
- installs an SSH key;
- creates an `abuild` signing key;
- clones qnx-ports/aports;
- writes `~/work/build-env.sh`.

It also works around a gap in the image: `abuild` needs `date` and `getopt`, and the Quick Start image doesn't have them as commands, so the script links BusyBox's versions (reported as [qnx-ports/aports#978](https://github.com/qnx-ports/aports/issues/978)).

From here on, use this helper:
```bash
Q() { ssh -o UserKnownHostsFile=~/.ssh/qnxsdc_known_hosts -i ~/.ssh/qnxsdc_ed25519 qnxuser@$QNX_IP ". ~/work/build-env.sh; $*"; }
Q 'uname -a; apk info -v | grep ^qnx-base-'
```

✅ **Checkpoint:** `qnx-base-8.0.5-r1`. `uname -r` prints `8.0.0` on every 8.0.x release; the package version tells you the point release.

> **QNX note.** A non-login ssh session on QNX only has `/proc/boot:/system/bin` in `PATH`. `/proc/boot` is the boot image (IFS), a read-only filesystem in RAM. `build-env.sh` adds `/usr/bin`, where the packages installed by apk live.

> **QNX note: sudo.** On the Quick Start image, qnxuser's `sudo` needs no password: qnxuser is in the `abuild` group, and the image's `/etc/sudoers.d/01-abuild` gives that group `NOPASSWD: ALL`. So plain `sudo` works over ssh, with no terminal, in this codelab and in its scripts.

## Port lxml and build the SDC dependency chain
Duration: 30:00

`sdc11073` needs `lxml`, which isn't in QNX's repo yet, and `aiohttp`, which is in open pull requests. Our lxml recipe is sent upstream as [qnx-ports/aports#979](https://github.com/qnx-ports/aports/pull/979).

```bash
scp -r -o UserKnownHostsFile=~/.ssh/qnxsdc_known_hosts -i ~/.ssh/qnxsdc_ed25519 \
    ports/aports/extra/python3-lxml qnxuser@$QNX_IP:work/aports/extra/
scp -o UserKnownHostsFile=~/.ssh/qnxsdc_known_hosts -i ~/.ssh/qnxsdc_ed25519 \
    ports/aports/build-chain.sh ports/aports/install-runtime.sh qnxuser@$QNX_IP:work/
Q 'sh ~/work/build-chain.sh all'
```

Open `ports/aports/extra/python3-lxml/APKBUILD` while it builds. Two lines are QNX-specific:
- `CPPFLAGS="${CPPFLAGS} -fPIC"`. Python on QNX reports an empty `CCSHARED`, so C extensions get compiled without `-fPIC` and fail to link ([#977](https://github.com/qnx-ports/aports/issues/977)). The fix is merged upstream in CPython ([cpython#163494](https://github.com/python/cpython/pull/163494)); #977 stays open until qnx-ports' python3 picks it up.
- `TESTOPTS="'!test_schematron'"`. The deprecated non-ISO Schematron API segfaults on an empty schema with libxml2 2.15.3. The cause is a libxml2 bug that glibc hides ([libxml2#1247](https://gitlab.gnome.org/GNOME/libxml2/-/work_items/1247)). The supported `isoschematron` module is still tested.

The aiohttp chain is built from @angterence's open PRs, pinned to their commits, with two small documented fixes (see the README).

✅ **Checkpoint:** `~/work/logs/python3-lxml.log` ends with `Ran 2030 tests … OK`, and `Q 'ls ~/packages/extra/x86_64'` lists 9 `.apk` files.

## Install the SDC runtime
Duration: 5:00

`sdc11073` uses `ifaddr` to find network adapters. On QNX, `ifaddr` found adapters but **no IP addresses**. QNX's network stack, io-sock, comes from FreeBSD, so `struct sockaddr` starts with a length byte. Apply our 3-line patch (merged upstream as [ifaddr/ifaddr#116](https://github.com/ifaddr/ifaddr/pull/116), but not in an ifaddr release yet):

```bash
scp -o UserKnownHostsFile=~/.ssh/qnxsdc_known_hosts -i ~/.ssh/qnxsdc_ed25519 \
    ports/ifaddr/patches/*.patch qnxuser@$QNX_IP:work/ifaddr.patch
Q 'cd ~/work && git clone -q https://github.com/ifaddr/ifaddr.git ifaddr-master && cd ifaddr-master \
   && git checkout -q e1a1534 && git apply ~/work/ifaddr.patch && sh ~/work/install-runtime.sh ~/work/ifaddr-master'
```

✅ **Checkpoint:** the script lists `lxml.etree 6.2.1`, `aiohttp`, `ifaddr` and `sdc11073`, then `adapters: [('lo0', ['127.0.0.1']), ('vtnet0', ['192.168.77.114'])]` with your guest's address ([`evidence/ifaddr/`](https://github.com/jemimamanwana/qnx-sdc/tree/main/evidence/ifaddr)).

## Fix the guest clock
Duration: 2:00

SDC timestamps every value, and the guest boots with its clock several minutes wrong. Under QEMU its clock rate is also further off than `ntpd` can correct. `chrony`, from QNX's repo, can handle it:

```bash
bash scripts/guest-clock.sh          # after every guest boot
```

✅ **Checkpoint:** `Selected source … (pool.ntp.org)` and `System clock was stepped by …`.

## First contact: SDC from QNX to Linux
Duration: 5:00

Set up the Linux consumer, then start the smoke-test provider on QNX:

```bash
python3 -m venv _src/venv-consumer && _src/venv-consumer/bin/pip install -q sdc11073==3.0.0
scp -r -o UserKnownHostsFile=~/.ssh/qnxsdc_known_hosts -i ~/.ssh/qnxsdc_ed25519 demo qnxuser@$QNX_IP:work/
Q '~/work/venv-sdc/bin/python3 ~/work/demo/smoke/provider.py --adapter vtnet0 --seconds 60' &
sleep 5; _src/venv-consumer/bin/python demo/smoke/consumer.py --ip 192.168.77.1 --min-reports 10
```

✅ **Checkpoint:** `MATCH`, then `CONNECTED …` and `RESULT PASS reports=10` ([`evidence/sdc/qnx805-smoke-e2e.log`](https://github.com/jemimamanwana/qnx-sdc/blob/main/evidence/sdc/qnx805-smoke-e2e.log)).

You've just run the standard-conformant SDC stack on QNX: discovery, GetMdib, and a WS-Eventing subscription with live reports.

> **If every report fails** with `ValueError: Stop argument for islice()`, your python3 is the stock r5. QNX returns -1 for `sysconf(SC_IOV_MAX)`, which breaks asyncio ([python/cpython#163474](https://github.com/python/cpython/issues/163474)). `demo/qnx_compat.py` works around it at runtime; the provider prints `qnx_compat=['asyncio SC_IOV_MAX -1 -> 16']` when it does.

## The bedside monitor
Duration: 10:00

Build the real-time core natively on QNX, then start it. `run-qnx.sh start` hands both processes to QNX's **System Launch and Monitor** (SLM), which starts the core, waits for its channel, then starts the gateway:

```bash
Q 'sudo apk add -q qnx-libslog2-dev'
Q 'cd ~/work/demo/bedside && clang++ -O2 -std=c++17 -o rtcore rtcore.cpp -lslog2 && sh run-qnx.sh start --tachy-at 20 --tachy-for 40'
_src/venv-consumer/bin/python demo/bedside/consumer_ws.py
```

Open **http://localhost:8765/?ws=ws://localhost:8765** in your Windows browser. About 22 s after the start, HR climbs above 120 and the tachycardia alarm goes off.

Now read `demo/bedside/rtcore.cpp`; it's short. The parts to notice:
- `timer_create(CLOCK_MONOTONIC, …SIGEV_PULSE…)`: the kernel sends the process a **pulse**, a tiny message, every 100 ms. The main loop is one `MsgReceive()` that handles both timer pulses and gateway requests.
- `name_attach("qnxsdc-vitals")`: the core publishes a named channel. The gateway finds it with `name_open` and asks for data with `MsgSend`. The core answers with `MsgReply`, which **never waits** for the client.
- `pthread_setschedparam(…SCHED_FIFO, 30…)`: a priority above every normal process (they run at 10). No root needed.
- `slog2`: the alarm also goes to QNX's system log. `Q 'slog2info | grep qnxsdc_rtcore | tail -3'` shows lines like `qnxsdc_rtcore.<pid>  rtcore  0  ALARM ON  tachycardia: HR 134 > 120 for 2 s`. The buffer set name's `-` is displayed as `_`.
- `start_bedside_resmgr()`: a **resource manager**. `resmgr_attach` puts two read-only files (mode `0444`) into the pathname space, `/dev/bedside/vitals` and `/dev/bedside/alarm`, served by their own priority-10 thread. In QNX, a file is just a server that answers `open` and `read` messages. The RT loop publishes to the files with one lock-free `std::atomic` store, so a slow reader can never make it wait. Try `Q 'cat /dev/bedside/vitals /dev/bedside/alarm'`.

Then read `demo/bedside/qnxsdc.slm.xml`. Each `<SLM:component>` is one process:
- The core waits for `<SLM:waitfor wait="pathname">/dev/name/local/qnxsdc-vitals</SLM:waitfor>`, the name it attaches. So the gateway, which has `<SLM:depend>rtcore</SLM:depend>`, only starts once the channel exists.
- The gateway has `<SLM:repair>restart</SLM:repair>`: when it dies, SLM starts a new one.
- The core has `<SLM:ability>pathspace,nonroot,allow</SLM:ability>`. Attaching a pathname such as `/dev/bedside/alarm` needs the `pathspace` ability, and a non-root process doesn't have it. rtcore gives it up again with `procmgr_ability()` as soon as it has attached.
- The core has `<SLM:repair>none</SLM:repair>` on purpose: if the alarm process ever died, that should be visible, not hidden by a quiet restart.

`Q 'sh ~/work/demo/bedside/run-qnx.sh status'` lists both components as `ACTIVE` with their pids.

> **QNX note: SLM and sudo.** `run-qnx.sh` runs its own `slm` (`-n /dev/slm-qnxsdc`) next to the system's, through `sudo -n`. Both components still run as `qnxuser` (`<SLM:user>`). On the Quick Start image, qnxuser's sudo needs no password (the `abuild` group's rule above). If yours asks for one, `run-qnx.sh` says so and falls back to `supervise.py`, a small Python supervisor that does the same job, but without `/dev/bedside` (nobody gives rtcore the ability); `SUPERVISOR=python` picks it on purpose.

> **QNX note: priority inheritance.** Run `Q 'pidin -P rtcore'` a few times. The thread is usually at `30f` (FIFO, 30), but sometimes at `10f`. While a server thread handles a message, QNX runs it at the sender's priority, so the low-priority gateway can't borrow the core's high priority. The next timer pulse, sent at 30, raises it back.

✅ **Checkpoint:** the dashboard shows `SDC LINK: CONNECTED`, live HR, SpO2 and NIBP, and the alarm banner. On QNX, `~/work/logs/rtcore.log` prints `ALARM ACTIVE …` every second, and `Q 'cat /dev/bedside/alarm'` prints `ACTIVE`.

## Break it on purpose
Duration: 5:00

The point of splitting real-time and network code into separate processes: kill the network side while the alarm is on.

```bash
Q 'sh ~/work/demo/bedside/run-qnx.sh kill-gateway; cat /dev/bedside/alarm'
```

The alarm file says `ACTIVE` straight after the kill: the core never noticed it was a client short.

Watch the dashboard:
- It shows `SDC LINK LOST` and freezes the values, saying the bedside alarm keeps running.
- A few seconds later it's back, with the alarm still on.

On QNX, `rtcore.log` printed `ALARM ACTIVE` every second throughout, plus `GATEWAY SILENT` and then `GATEWAY POLLING again`. SLM noticed the kill and started a new gateway: `Q 'cat ~/work/logs/slm.log'` shows `slm: Component 'gateway' (pid …) terminated by uncaught signal 9`, and `run-qnx.sh status` shows the gateway with a new pid and the core with its old one.

Now test it properly, three kills in a row:
```bash
Q 'sh ~/work/demo/bedside/run-qnx.sh stop'; kill %1 2>/dev/null
bash demo/bedside/fault-test.sh 3
```

✅ **Checkpoint:** every check says `PASS`, including `SLM started a new gateway`, `cat /dev/bedside/alarm read ACTIVE before, during and after the kill` and `RT core: the same process before the first kill and after the last`, and the run ends with `RESULT PASS (3/3 kills recovered; the local alarm never stopped or skipped a beat)`, as in [`evidence/bedside/qnx805-fault-isolation.log`](https://github.com/jemimamanwana/qnx-sdc/blob/main/evidence/bedside/qnx805-fault-isolation.log). The report gives pass/fail only: per the QNX licence, this repo publishes no QNX timer or IPC timing.

> **The whole demo in one command.** `bash demo/demo.sh` runs steps 9 and 10 scene by scene and waits for Enter between scenes, which is handy for recording. `--auto` runs it straight through and ends with `DEMO PASS`.

## Clean up
Duration: 1:00

```bash
Q 'sh ~/work/demo/bedside/run-qnx.sh stop'
kill "$(cat target/quickstart/qemu.pid)"
```

## Troubleshooting
Duration: 2:00

| Symptom | Cause | Fix |
|---|---|---|
| `abuild-sign: getopt: cannot execute` / `date: command not found` | Quick Start image has neither command | `qnx-buildhost-setup.sh` links BusyBox's (#978) |
| `relocation R_X86_64_PC32 … recompile with -fPIC` | `CCSHARED` is empty in QNX's Python | add `-fPIC` to `CPPFLAGS` (#977; fixed upstream in CPython by cpython#163494) |
| sdc11073 finds no adapter addresses | ifaddr uses the Linux `sockaddr` layout on QNX | Step 6 patch (ifaddr#116) |
| Provider runs, but every notification fails with `islice()` ValueError | `sysconf(SC_IOV_MAX)` = -1 | qnx-ports' python3 3.14.11 ([aports#993](https://github.com/qnx-ports/aports/pull/993)), which carries the upstream asyncio fix, or `demo/qnx_compat.py` |
| Python segfaults in `ctypes.CDLL('libc.so')` | `libc.so` points at a second copy of libc | use `ctypes.CDLL(None)` |
| `syntax error: '(' unexpected` in a script with `stop()` | QNX `sh` predefines `stop` as an alias | rename the function |
| `cat: /dev/bedside/alarm: No such file or directory`, and `rtcore.log` says `WARN no /dev/bedside` | rtcore was started without the `pathspace` ability (directly, or under `supervise.py`) | start it with `run-qnx.sh start`, so SLM gives it the ability |
| Consumer never reconnects after a provider restart (`Connection refused`) | sdc11073's discovery cache keeps the old port | `discovery.clear_remote_services()` before searching |
| Timestamps between WSL and QNX disagree by up to 0.5 s | WSL's own clock drifts and gets stepped by Hyper-V | compare intervals on one clock (`CLOCK_MONOTONIC`), or run chrony in WSL too |

## What you did
Duration: 1:00

- Booted QNX 8.0.5 and used it as a native build host, as qnx-ports does.
- Ported lxml (a C extension) as an aports package, and found and reported four platform gaps upstream.
- Ran Dräger's standard-conformant IEEE 11073 SDC stack on QNX for the first time we know of.
- Built a real-time core with QNX timer pulses, message passing, SCHED_FIFO and slog2, and showed that it keeps alarming while the network side crashes and QNX's System Launch and Monitor brings it back.

