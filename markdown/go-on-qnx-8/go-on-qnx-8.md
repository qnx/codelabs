id: go-on-qnx-8
title: Your first Go program on QNX 8.0
summary: Cross-compile Go for QNX 8.0 without the SDP, run it in QEMU, use QNX message passing with priority inheritance from Go, and run the Go toolchain on QNX itself.
categories: Getting Started
tags: intermediate
platforms: QEMU
published: 2026-12-10
featured: false
status: draft
authors: krishnakumar-101
feedback_link: https://github.com/qnx/codelabs/issues

# Your first Go program on QNX 8.0

## Overview
Duration: 2:00

Go is a memory-safe language with a large standard library and a fast compiler. This lab uses a port of Go 1.27.5 to QNX OS 8.0 on x86-64. You will:

- build the Go toolchain and cross-compile a QNX executable on Linux, with no QNX SDP involved;
- run it on QNX 8.0 under QEMU;
- send QNX messages from Go and watch a Go server inherit its client's priority;
- compile and test a Go program on the QNX guest itself.

### What you need

- A Linux x86-64 host or Ubuntu on WSL2, with Git, Go 1.27.2, binutils, Python 3, QEMU, OpenSSH and `curl`.
- A copy of the [Go on QNX port](https://github.com/krishnakumar-101/go-on-qnx). Run the commands below from its root directory.
- From "Boot the QNX guest" onward, a [QNX SDP 8.0 installation](https://qnx.software/en/developers/get-started/qnx-everywhere) with `qcc`, `mkqnximage` and the x86-64 target. The SDP and guest images are not part of the port.

## Build the toolchain
Duration: 8:00

```bash
go version
scripts/build-host
scripts/verify-host out/qnx
```

`build-host` checks out the Go revision named in `upstream.env`, applies the port and builds a toolchain that runs on Linux. `verify-host` uses it to link QNX executables for the sample programs and for the Go command itself. The last line should read:

```
PASS linked QNX executables for the samples and for the Go toolchain itself, without the QNX SDP
```

## Cross-compile a QNX executable
Duration: 3:00

```bash
mkdir -p out
cat > out/first.go <<'EOF'
package main

import (
    "fmt"
    "runtime"
)

func main() {
    fmt.Printf("Hello from %s/%s\n", runtime.GOOS, runtime.GOARCH)
}
EOF

GOOS=qnx GOARCH=amd64 CGO_ENABLED=0 work/go/bin/go build -o out/first out/first.go
readelf -l out/first | grep interpreter
```

The interpreter is `/usr/lib/ldqnx-64.so.2`, the QNX program loader. Go's own linker wrote this file: `CGO_ENABLED=0` means no C compiler took part. Do not run it on Linux; it is a QNX program.

## Boot the QNX guest
Duration: 4:00

Point `GOQNX_SDP` at your SDP if it is not in `~/qnx800`. Load its environment and start QEMU:

```bash
source "${GOQNX_SDP:-$HOME/qnx800}/qnxsdp-env.sh"
GOQNX_VM_DATA_MB=2048 GOQNX_VM_MEM_MB=1536 scripts/qnx-vm up
scripts/qnx-vm run out/first
```

The first `up` builds a QNX 8.0 disk image with `mkqnximage`. The data partition holds the Go source, tools and build cache in the last step. If you already used this VM directory with a smaller partition, set `GOQNX_VM_DIR` to a fresh directory for this lab. `run` copies the executable to the guest over SSH and prints its output:

```
Hello from qnx/amd64
```

The guest's SSH and HTTP ports are forwarded on your host's loopback only. If they are taken, set `GOQNX_VM_SSH_PORT` and `GOQNX_VM_HTTP_PORT`, and use a fresh `GOQNX_VM_DIR`.

## Verify an HTTP service on the guest
Duration: 3:00

```bash
scripts/build-qnx http
scripts/verify-qnx http
```

The verifier starts a Go HTTP server on QNX, calls `/healthz` from Linux through the forwarded port and reads `/metrics`. The health response names `qnx/amd64`, and `goqnx_proc_processes` is counted from the guest's `/proc`.

## Send QNX messages from Go
Duration: 5:00

QNX is built on synchronous messages. A client's `MsgSend` blocks until the server replies, and while the server works on the message the kernel runs it at the client's priority. Package `qnx` in the port gives Go these calls. It uses cgo, so this step links with `qcc`.

```bash
export PATH="$PWD/scripts:$PATH"
GOOS=qnx GOARCH=amd64 CGO_ENABLED=1 CC=qnx-cc \
    work/go/bin/go build -o out/priority ./examples/priority
scripts/qnx-vm run out/priority
```

One Go server, registered under a name, answers clients at three priorities:

```
server thread 2 ran at priority 10 for "a client at priority 10"
server thread 2 ran at priority 21 for "a client at priority 21"
server thread 2 ran at priority 40 for "a client at priority 40"
```

Open `examples/priority/main.go`. The server is `qnx.Listen` and `Serve`; the client is `qnx.Dial` and `Send`; `qnx.LockThread` gives a goroutine's thread a QNX priority. The same calls reach a server written in C: see `examples/servo`, where a Go gateway talks to a 1 kHz control loop.

## Run the Go toolchain on QNX
Duration: 6:00

The Go command and compiler are Go programs, so the port can build them for QNX too:

```bash
scripts/verify-toolchain
```

The script copies a QNX build of the toolchain and the standard library's source to the guest, then runs it there. Look for these lines:

```
qnx$ go version
go version go1.27.5 qnx/amd64

qnx$ go build -o hello .

qnx$ ./hello built natively
compiled and linked on qnx/amd64 by go1.27.5; ...

qnx$ go test -v .
--- PASS: TestSum (0.00s)
```

There is no C compiler on the guest. The Go program you see running was compiled and linked on QNX.

## Next steps and cleanup
Duration: 1:00

Stop the guest with `scripts/qnx-vm down`; the disk image is kept for next time.

- `scripts/verify-servo` runs the C control loop and Go gateway and measures the loop's timing while the gateway is under load.
- `docs/qnx-behaviour.md` in the port describes where QNX 8.0 differs from other Unix kernels and how the port handles each difference.
- `docs/qemu.md` covers troubleshooting and the standard-library test runner.
