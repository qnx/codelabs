id: qnxpilot-mcp-debugging-and-porting
title: Debug QNX 8.0 Microkernel IPC and Port Linux Daemons with MCP and AI Agents
summary: Build and boot QNX 8.0 on QEMU in WSL2, run a native /dev/qnxpilot resource manager, connect an MCP server for pidin and slog2info diagnostics, and port Linux C code to QNX Neutrino APIs.
categories: AI & ML, Getting Started
tags: intermediate
platforms: QEMU, Windows (WSL)
published: 2026-12-11
featured: false
status: published
authors: Shenglu Zhang
feedback_link: https://github.com/qnx/codelabs/issues

# Debug QNX 8.0 Microkernel IPC and Port Linux Daemons with MCP and AI Agents

## Overview
Duration: 2:00

General-purpose AI coding agents often default to Linux assumptions—emitting `epoll`, `timerfd`, `cpu_set_t`, or `/proc/stat` calls—and lack live visibility into QNX Neutrino microkernel thread states (`RECEIVE`, `REPLY`, `NANOSLEEP`) or `slog2` shared-memory logs.

In this codelab, you will set up **QNXPilot**: a complete QNX SDP 8.0 development, microkernel fault-isolation, and Linux-to-QNX porting workflow running on QEMU inside Ubuntu 22.04 / WSL2.

### What you will learn

- How to build and boot a QNX 8.0 `x86_64` QEMU image with `mkqnximage` and passwordless SSH over user-mode networking (no Linux bridge configuration needed).
- How to cross-compile and run a native QNX 8.0 Resource Manager (`/dev/qnxpilot`) and `MsgSend`/`MsgReceive`/`MsgReply` IPC client/server pair with `qcc`.
- How to connect an MCP server (`host-mcp`) so Claude Code or Cursor can inspect live `pidin` blocking graphs and `slog2info -S` logs.
- How to inject controlled `devctl()` faults (`STALL` and `SIGSEGV`) to observe QNX microkernel process isolation in action.
- How to audit a Linux daemon for QNX 8.0 blockers and verify its native QNX port end-to-end.

### Prerequisites

- A free **QNX Everywhere** non-commercial license and **QNX Software Development Platform (SDP) 8.0** installed in Ubuntu 22.04 or WSL2 (`~/qnx800`).
- **Node.js 22+**, **Git**, and **QEMU** (`qemu-system-x86_64`, `sshpass`, `cmake`).
- No physical target hardware is required.

Positive
: Developing inside Ubuntu / WSL2 avoids Windows Smart App Control blocks on `qcc.exe` while keeping KVM hardware acceleration available via `/dev/kvm`.

## Build and Boot QNX 8.0 on QEMU in WSL2
Duration: 4:00

First, clone QNXPilot and install the Ubuntu/WSL2 host prerequisites (`qemu-system-x86`, `cmake`, `sshpass`, `build-essential`, `openssh-client`):

```bash
git clone https://github.com/TheCrowd/qnxpilot.git
cd qnxpilot
bash scripts/setup-wsl-qemu.sh
```

Next, generate an SSH key (if you do not already have one) and build a clean QNX 8.0 `x86_64` QEMU target image using `mkqnximage`:

```bash
[ -f ~/.ssh/id_ed25519 ] || ssh-keygen -t ed25519 -N "" -f ~/.ssh/id_ed25519
source ~/qnx800/qnxsdp-env.sh
mkdir -p ~/qnx-vm && cd ~/qnx-vm
mkqnximage --type=qemu --arch=x86_64 --users=root/root:qnxuser/qnxuser --ssh-ident="$HOME/.ssh/id_ed25519.pub" --ram=2G --cpu=2 --noprompt --force
```

Boot the QNX 8.0 VM using QEMU user-mode networking (`hostfwd=tcp::2222-:22`), which avoids having to configure `virbr0`/`br0` bridges inside WSL2:

```bash
bash /path/to/qnxpilot/scripts/launch-qnx-qemu.sh
```

Once `Startup complete` appears on the serial console, verify SSH connectivity from a second terminal:

```bash
ssh -p 2222 root@127.0.0.1 "uname -a"
```

You should see output similar to:

```text
QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
```

## Cross-Compile and Run a Native QNX Resource Manager and IPC Pair
Duration: 4:00

The `target-qnx/` directory contains four native QNX Neutrino 8.0 C programs built with `qcc -Vgcc_ntox86_64 -Wall -Wextra -O2 -lslog2`:

- `qnxpilot-rm` (`src/qnxpilot_rm.c`): registers `/dev/qnxpilot` via `dispatch_create()` and `resmgr_attach()`, returning live JSON on `read()` and forwarding `devctl()` fault commands.
- `sensor-server` (`src/sensor_server.c`): registers `qnxpilot/sensor` via `name_attach()`, configures `SCHED_FIFO`, and serves sensor frames via `MsgReceive()` / `MsgReply()`.
- `control-client` (`src/control_client.c`): connects via `name_open()` and issues `MsgSend()` guarded by `TimerTimeout(_NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY)` so IPC stalls never hang the client indefinitely.
- `fault-ctl` (`src/fault_ctl.c`): CLI wrapper calling `devctl()` on `/dev/qnxpilot`.

Negative
: When writing QNX Resource Managers, always include `<sys/iofunc.h>` **before** `<sys/dispatch.h>`. Including `<sys/dispatch.h>` first causes `<sys/resmgr.h>` to default `RESMGR_OCB_T` to `void`, breaking `ocb->offset` access.

Cross-compile and deploy all four binaries to `/tmp/qnxpilot/` inside your running QEMU VM:

```bash
bash scripts/build-and-deploy.sh --deploy
```

Start the resource manager, IPC server, and client on QNX, then read `/dev/qnxpilot` directly:

```bash
ssh -p 2222 root@127.0.0.1 '
  /tmp/qnxpilot/qnxpilot-rm </dev/null >/tmp/qnxpilot/rm.log 2>&1 &
  /tmp/qnxpilot/sensor-server </dev/null >/tmp/qnxpilot/sensor.log 2>&1 &
  sleep 1
  /tmp/qnxpilot/control-client </dev/null >/tmp/qnxpilot/client.log 2>&1 &
  sleep 2
  cat /dev/qnxpilot
'
```

You will see live JSON directly from the QNX Resource Manager:

```json
{"device":"/dev/qnxpilot","rm_pid":901141,"sensor_pid":901142,"sensor_reachable":true,"fault_mode":"NONE","devctl_count":0,"uptime_sec":3,"last_event":"Initialized /dev/qnxpilot resource manager"}
```

## Connect an AI Coding Agent via the QNXPilot MCP Server
Duration: 3:00

Install dependencies and run the test suite for `host-mcp`:

```bash
cd host-mcp
npm install
npm run typecheck
npm test
```

Register `qnxpilot-mcp` in your MCP-compatible coding agent (Claude Code, Cursor, or Gemini CLI) using the configuration in `host-mcp/mcp-config.example.json`:

```json
{
  "mcpServers": {
    "qnxpilot": {
      "command": "npx",
      "args": ["tsx", "/path/to/qnxpilot/host-mcp/src/index.ts"]
    }
  }
}
```

The MCP server exposes six tools backed by real SSH/SCP and `qcc` calls (fail-closed unless `QNXPILOT_SIMULATE=1` is explicitly set):

1. `qnx_target_inspect`: runs `uname -a`, `pidin -F "%a %b %N %J %p %d %B"`, and `cat /dev/qnxpilot`.
2. `qnx_ipc_graph`: builds a process blocking graph to detect `REPLY` stalls, deadlocks, priority inversions, and missing critical services.
3. `qnx_slog2_tail`: parses `slog2info -S` structured logs with optional `buffers`, `severityFilter`, and `keyword` filters.
4. `qnx_port_audit`: scans C/C++ codebases and Makefiles against 14 Linux-to-QNX rules and optionally validates with `qcc`.
5. `qnx_deploy_and_run`: compiles with `qcc` and SCPs binaries onto QNX.
6. `qnx_fault_inject`: calls `fault-ctl` and immediately evaluates post-fault IPC health.

Positive
: Note the QNX 8.0 `pidin` format `-F "%a %b %N %J %p %d %B"` puts `%B` (Blocked target) **last**, because non-blocked threads leave `%B` blank and would otherwise shift columns left. Passing `-S` to `slog2info` ensures explicit severity tokens (`SLOG2_INFO`, `SLOG2_WARNING`, `SLOG2_CRITICAL`).

## Inject Controlled Microkernel Faults and Observe Process Isolation
Duration: 3:00

Trigger an intentional 3-second IPC reply stall via `fault-ctl` (or ask your AI agent to invoke `qnx_fault_inject` with `action: "stall"`):

```bash
ssh -p 2222 root@127.0.0.1 '/tmp/qnxpilot/fault-ctl stall 3000 && sleep 1 && pidin -F "%a %b %N %J %p %d %B" | grep -E "pid|qnxpilot|sensor|control"'
```

You can observe `control-client` explicitly `REPLY`-blocked on `sensor-server`'s PID while `sensor-server` sleeps:

```text
     pid tid name               STATE          prio  data Blocked
  901141   1 qnxpilot-rm        RECEIVE         10r  192K 1
  901142   1 sensor-server      NANOSLEEP       10f  128K
  917527   1 control-client     REPLY           10r  128K 901142
```

![IPC stall detected in QNXPilot topology](img/02-fault-ipc-stall.png)

Now reset and inject a `SIGSEGV` crash into `sensor-server` to demonstrate QNX microkernel fault isolation:

```bash
ssh -p 2222 root@127.0.0.1 '/tmp/qnxpilot/fault-ctl reset && /tmp/qnxpilot/fault-ctl crash && sleep 1 && cat /dev/qnxpilot'
```

`sensor-server` terminates cleanly while `qnxpilot-rm`, `control-client`, and the QNX microkernel remain unaffected (`/dev/qnxpilot` reports `"sensor_reachable":false,"fault_mode":"CRASH"`), and `slog2info -S -b qnxpilot_rm,qnxpilot_sensor,qnxpilot_client` records the `SLOG2_CRITICAL` event. Restarting `sensor-server` allows `control-client` to reconnect automatically:

```bash
ssh -p 2222 root@127.0.0.1 '/tmp/qnxpilot/sensor-server </dev/null >/tmp/qnxpilot/sensor.log 2>&1 & sleep 2 && tail -n 3 /tmp/qnxpilot/client.log'
```

![SIGSEGV process isolation in QNX 8.0](img/03-fault-sigsegv-isolation.png)

![slog2info CRITICAL and WARNING logs](img/04-slog2-critical-logs.png)

## Audit and Port a Linux Daemon to QNX 8.0
Duration: 3:00

The repository includes an unported Linux daemon in `samples/linux-telemetry-daemon/` containing common porting traps: `sys/epoll.h`, `sys/timerfd.h`, `sys/eventfd.h`, `sys/inotify.h`, `pthread_setaffinity_np`, `/proc/stat`, multithreaded `fork()`, and a Makefile missing `-lsocket`.

Attempting to compile it directly with `qcc` fails immediately on `sys/epoll.h`:

```bash
source ~/qnx800/qnxsdp-env.sh
make -C samples/linux-telemetry-daemon CC=qcc CFLAGS="-Vgcc_ntox86_64"
# fatal error: sys/epoll.h: No such file or directory
```

Running `qnx_port_audit` against `samples/linux-telemetry-daemon` flags every blocker (`Readiness Score: 0/100`) and provides the exact QNX 8.0 replacements implemented in `samples/qnx-telemetry-daemon/telemetry_daemon_qnx.c`:

| Linux API / Flag | QNX 8.0 Native Replacement |
| :--- | :--- |
| `epoll_create1()` / `epoll_ctl()` | `ChannelCreate(0)` + `ConnectAttach()` + `MsgReceivePulse()` |
| `timerfd_create()` | `timer_create(CLOCK_MONOTONIC, ...)` + `SIGEV_PULSE_INIT()` |
| `eventfd()` | `MsgSendPulse()` |
| `pthread_setaffinity_np()` / `cpu_set_t` | `ThreadCtl(_NTO_TCTL_RUNMASK, ...)` |
| `/proc/stat` & `inotify` | `sysconf(_SC_NPROCESSORS_ONLN)`, `clock_gettime()`, `stat()` |
| `-lpthread -lrt` (missing `-lsocket`) | `-lsocket -lslog2` (pthreads & timers are in QNX `libc`) |

![Linux daemon audit 0/100 and qcc failure](img/05-port-audit-before-linux.png)

Re-running `qnx_port_audit` on `samples/qnx-telemetry-daemon/` scores **100 / 100 (0 findings)**, compiles cleanly with `qcc`, and executes on QEMU:

```bash
make -C samples/qnx-telemetry-daemon clean all
scp -P 2222 samples/qnx-telemetry-daemon/telemetry-daemon-qnx root@127.0.0.1:/tmp/qnxpilot/
ssh -p 2222 root@127.0.0.1 '/tmp/qnxpilot/telemetry-daemon-qnx --ticks 3 && slog2info -S -b qnx_telemetry'
```

![Ported QNX daemon audit 100/100 and qcc pass](img/06-port-audit-after-qnx.png)

## Launch the Visual Workbench UI and Next Steps
Duration: 1:00

QNXPilot also includes a React + Vite Workbench UI showing a live SVG IPC topology diagram, one-click `devctl()` fault injection buttons, `slog2info -S` filtering, and an interactive Porting Auditor with Before/After source diffing:

```bash
bash scripts/dev-workbench.sh
# Open http://127.0.0.1:5173
```

![QNXPilot Live Web Workbench on QNX 8.0.6 QEMU](img/01-healthy-live-topology.png)

### Further Reading

- [QNX SDP 8.0 Quick Start Guide](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.qnxsdp.quickstart/topic/about.html)
- [QNX Linux Porting Guide](https://www.qnx.com/developers/docs/qnxeverywhere/com.qnx.doc.qpg/topic/about.html)
- [QNX Codelabs Collection](https://qnx.github.io/codelabs/)
