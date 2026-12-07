id: valkey-qnx8-codelab
title: Port, Benchmark, and Access Valkey 9.2.1 over Native IPC on QNX OS 8.0 (Apple Silicon & Linux + QEMU)
summary: Cross-compile Valkey 9.2.1 for QNX SDP 8.0 using Docker and QEMU, resolve POSIX/io-sock portability gaps, and expose a zero-socket /dev/valkey QNX Resource Manager with pulse wakeups.
categories: Open-Source Ports, Real-Time IPC
tags: intermediate
platforms: QEMU, Raspberry Pi 5, macOS (Docker)
published: 2026-11-30
featured: false
status: published
authors: breakneo
feedback_link: https://github.com/breakneo/earn-valkey-qnx/issues

# Port, Benchmark, and Access Valkey 9.2.1 over Native IPC on QNX OS 8.0

## Overview
Duration: 4:00

In real-time automotive, robotics, and medical systems running on **QNX OS 8.0**, processes frequently need sub-millisecond shared state, ring buffers, and pub/sub notifications without sacrificing microkernel isolation. **Valkey** (the Linux Foundation's open-source BSD-3-Clause successor to Redis) provides an ideal C11 in-memory engine, yet requires targeted adjustments for QNX `io-sock`, `libc` memory accounting, and event multiplexing.

In this Codelab, you will:
1. Spin up a reproducible **QNX SDP 8.0** cross-compilation environment on **Apple Silicon macOS** (or Linux) using `linux/amd64` Docker and QEMU.
2. Patch and cross-compile **Valkey 9.2.1** (`valkey-server`, `valkey-cli`, `valkey-benchmark`) cleanly with `qcc`.
3. Build and attach `/dev/valkey`, a native **QNX Resource Manager** that lets network-isolated processes read/write keys via `MsgSend()` and receive **Pub/Sub pulse wakeups** via `MsgDeliverEvent()`.
4. Run `valkey-benchmark` and `ClockCycles()` IPC latency measurements inside QNX 8.0 on QEMU.

### What you'll need

- A free **QNX Everywhere** non-commercial license ([qnx.com/products/everywhere](https://www.qnx.com/products/everywhere/))
- Docker Desktop (with `linux/amd64` emulation enabled on Apple Silicon Macs)
- QEMU (`brew install qemu` on macOS or `apt install qemu-system-arm` on Linux)
- Git and CMake >= 3.24

---

## Step 1: Prepare the Dockerized QNX SDP 8.0 Build Container
Duration: 8:00

QNX SDP 8.0 host tools target Linux x86_64 and Windows. On Apple Silicon Macs (`arm64`), running an `ubuntu:22.04` `linux/amd64` container lets you run `qnxsoftwarecenter_clt`, `qcc`, and `mkqnximage` cleanly without a dedicated x86 Linux box.

```bash
git clone https://github.com/breakneo/earn-valkey-qnx.git
cd earn-valkey-qnx

# Build the linux/amd64 builder image (includes CMake 3.31.7, JRE, Tcl)
docker build --platform linux/amd64 -t valkey-qnx8-builder:latest -f docker/Dockerfile.qnx8 docker/

# Download qnx-setup-*-linux.run from myQNX into ~/Downloads/, then run:
./scripts/install-sdp8.sh
```

<aside class="negative">
  <strong>Security Note:</strong> Never commit your myQNX credentials, <code>.run</code> installer, or <code>qnx800/</code> directory to Git. The included <code>.gitignore</code> blocks all credential and SDK artifacts automatically.
</aside>

---

## Step 2: Understand the QNX 8.0 Portability Fixes for Valkey 9.2.1
Duration: 6:00

Before cross-compiling Valkey 9.2.1, fetch the upstream tarball and inspect our minimal patch set:

```bash
./scripts/fetch-valkey.sh
./scripts/apply-patches.sh --check
./scripts/apply-patches.sh
```

Key QNX Neutrino 8.0 adjustments in `patches/0001-qnx8-platform-support.patch` and `qnx.nto.toolchain.cmake`:

1. **`libc` Threading, Static Lua & Dynamic Export (`ValkeySetup.cmake`, `qnx.nto.toolchain.cmake`)**: QNX `libc` natively includes POSIX threads and `dlopen()`. We link `-lsocket -lm`, enable CMake `WHOLE_ARCHIVE` + `-Wl,--export-dynamic` so `dlopen(NULL, RTLD_NOW)` resolves statically linked `ValkeyModule_OnLoad_lua`, and propagate `CMAKE_C_COMPILER_TARGET` cleanly across subprojects such as `deps/fpconv`.
2. **Event Multiplexing Beyond `FD_SETSIZE=256` (`src/ae_poll.c`)**: QNX `<sys/select.h>` defaults `FD_SETSIZE` to `256`, which breaks `valkey-benchmark` (`setsize = 10240`). We introduce a zero-allocation `poll(2)` backend (`ae_poll.c`) that works seamlessly with QNX `io-sock` and `_IO_NOTIFY` while keeping opt-in `VALKEY_QNX_USE_KQUEUE` and `FD_SETSIZE=16384`.
3. **QNX Header Compatibility (`src/fmacros.h`, `src/config.h`, `src/endianconv.h`, `src/server.h`)**: Define `_QNX_SOURCE`, `#undef` conflicting `<net/netbyte.h>` `bswap*` macros, restore `IOV_MAX` (`1024` matching QNX `UIO_MAXIOV`), provide `<strings.h>` + `MIN`/`MAX` guards, rename `struct malloc_stats` to `struct valkey_malloc_stats` (preventing collision with deprecated QNX `<malloc.h>`), and map `valkey_set_thread_title(name)` to `pthread_setname_np(pthread_self(), name)`.
4. **Timezone & Temporary Files (`src/util.c`, `src/config.c`)**: On QNX 8.0, `gettimeofday()` requires its second argument to be `NULL`; `getTimeZone()` switches to `tzset(); return timezone;`, and config rewrites use POSIX `mkstemp()`.

<aside class="negative">
  <strong>Docker Gotcha:</strong> When invoking <code>qcc</code> inside a Docker container, always mount <code>~/.qnx</code> (<code>~/.qnx-docker</code>) <strong>read-write</strong>; mounting QNX license state read-only causes <code>qcc</code> to block waiting on its license lockfile.
</aside>

---

## Step 3: Cross-Compile Valkey 9.2.1 & `/dev/valkey` for QNX 8.0
Duration: 7:00

Run the automated cross-compilation script targeting both `aarch64le` and `x86_64` (or pick a single architecture):

```bash
./scripts/build-qnx8.sh all
```

You can also build using the official `qnx-ports/build-files` recursive `Makefile` layout inside `qnx-ports/ports/valkey/`:

```bash
cd qnx-ports/ports/valkey/nto-aarch64-le
make QNX_PROJECT_ROOT=/workspace/.cache/valkey-9.2.1 install
```

<aside class="positive">
  <strong>Artifacts Ready:</strong> <code>valkey-server</code>, <code>valkey-cli</code>, <code>valkey-benchmark</code>, and the native QNX binaries <code>valkey-resmgr</code> + <code>valkey-ipc-client</code> are emitted under <code>out/aarch64le/bin/</code> and <code>out/x86_64/bin/</code>.
</aside>

---

## Step 4: Build & Boot QNX 8.0 on QEMU and Run `valkey-server`
Duration: 5:00

Package the cross-compiled QNX 8.0 binaries into a bootable QEMU image via `mkqnximage`, then boot QNX Neutrino 8.0 with port forwarding (`2222 -> 22`, `6379 -> 6379`):

```bash
./scripts/build-qemu-image.sh
./scripts/run-qemu-qnx8.sh x86_64
```

Inside the QNX 8.0 guest shell (binaries are installed at `/data/valkey`):

```sh
/data/valkey/valkey-server --port 6379 --save "" --appendonly no </dev/null >/tmp/valkey.log 2>&1 &
/data/valkey/valkey-cli PING
# Output: PONG

/data/valkey/valkey-cli EVAL "return 'lua-ok:' .. redis.call('GET', KEYS[1])" 1 qnx:hello
/data/valkey/valkey-benchmark -t ping,set,get,incr,lpush,lpop -n 5000 -c 10 -q
```

Verified output inside QNX Neutrino 8.0.0 QEMU (`x86_64` TCG emulation, 2 vCPUs, 1 GB RAM):

```text
PING_INLINE: 4081.63 requests per second, p50=1.831 msec
PING_MBULK: 4332.76 requests per second, p50=1.767 msec
SET: 3855.05 requests per second, p50=2.007 msec
GET: 4156.28 requests per second, p50=1.887 msec
INCR: 4262.57 requests per second, p50=1.847 msec
LPUSH: 3968.25 requests per second, p50=2.055 msec
LPOP: 4006.41 requests per second, p50=2.039 msec
```

<aside class="negative">
  <strong>Important QNX Daemon Note:</strong> Launch <code>valkey-server</code> in background (<code>&amp;</code>) or via QNX <code>slm</code> / startup scripts rather than passing <code>--daemonize yes</code>. QNX Neutrino discourages <code>fork()</code> after thread/runtime lock initialization (<code>daemonize()</code>), whereas direct backgrounding runs cleanly with zero lock contention (<code>valkey_version:9.2.1</code>, <code>multiplexing_api:poll</code>, <code>Static Module 'lua' successfully loaded</code>).
</aside>

---

## Step 5: Access Valkey Over Native QNX IPC (`/dev/valkey`) Without TCP Sockets
Duration: 8:00

In safety-critical QNX deployments, `secpol` security policies often restrict untrusted or real-time partitions from opening TCP/IP sockets (`io-sock`). The `valkey-resmgr` daemon bridges that boundary by exposing **`/dev/valkey`** as a standard QNX Resource Manager backed by per-open `valkey_ocb_t` state:

```sh
# Start the /dev/valkey resource manager in QNX 8.0
/data/valkey/valkey-resmgr 127.0.0.1 6379 </dev/null >/tmp/resmgr.log 2>&1 &

# POSIX file access on a single open descriptor (no TCP socket needed by caller)
exec 3<>/dev/valkey
printf 'SET ipc:posix qnx8-ok\n' >&3 && read -r r1 <&3
printf 'GET ipc:posix\n' >&3 && read -r r2 <&3
exec 3>&-
# Output: r1="OK", r2="qnx8-ok"

# Measure native MsgSend(_IO_MSG) + ClockCycles() round-trip latency
/data/valkey/valkey-ipc-client 500
# Verified QNX 8.0 output:
# [valkey-ipc-client] 500 MsgSend SET ops -> avg=495678 ns min=424340 ns max=1093875 ns
# [valkey-ipc-client] MsgSend GET sensor:rpm:3 -> status=0 val=3499 (latency=539432 ns)
```

Or run the entire automated 6-stage verification inside the guest with one command:

```sh
/data/valkey/run-demo.sh
```

### Real-Time Pub/Sub Pulse Wakeups
Clients can call `devctl(fd, DCMD_VALKEY_REG_PULSE, &reg)` to bind a `SIGEV_PULSE` event to any Valkey Pub/Sub channel. Whenever an upstream `PUBLISH` arrives, `valkey-resmgr` invokes `MsgDeliverEvent()` to wake the real-time QNX thread deterministically—no busy-polling required.

---

## Step 6: Verify Host Unit Tests & Next Steps
Duration: 3:00

Validate the RESP2 encoder/decoder, command router, and Pub/Sub pulse fan-out locally anytime:

```bash
make -C qnx-bridge test
```

Full source repository, QNX build recipes, and raw QEMU logs: [github.com/breakneo/earn-valkey-qnx](https://github.com/breakneo/earn-valkey-qnx) (MIT License).

You now have a complete, production-structured Valkey 9.2.1 port and native microkernel IPC bridge running on QNX OS 8.0!
