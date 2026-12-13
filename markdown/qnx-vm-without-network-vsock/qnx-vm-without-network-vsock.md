id: qnx-vm-without-network-vsock
title: Talk to a QNX 8.0 VM Without a Network: vsock
summary: Boot QNX 8.0 in QEMU with no network card, then run commands, copy files and open sockets into it from the host over virtio-vsock.
categories: Getting Started, Storage & Hardware
tags: intermediate
platforms: QEMU
published: 2026-12-04
featured: false
status: published
authors: Hanjun Jeong
feedback_link: https://github.com/qnx/codelabs/issues

# Talk to a QNX 8.0 VM Without a Network: vsock

## Overview
Duration: 2:00

When you run QNX 8.0 in QEMU, getting a binary into the VM usually starts with networking: a bridge or TAP
device, DHCP, finding the VM's IP, ssh keys, scp. On a laptop under WSL, or in a CI runner, that is often the
part that does not work.

vsock is a socket between a VM and its host that needs no network at all. QEMU gives the VM a number, its
**CID**, on the command line, and the host connects to `(CID, port)` like any other socket.

In this codelab you will:

- build a QNX 8.0 image that starts a vsock driver at boot,
- boot it in QEMU with **no network card**,
- run commands and copy a program into it from the host,
- write a small QNX program that connects out to the host over vsock,
- see how the driver uses QNX message passing to block and wake clients.

### What you'll need

- A QNX Everywhere license and QNX SDP 8.0 installed (see the codelab "Get a non-commercial QNX license").
- An x86_64 Linux host (Ubuntu 22.04/24.04, or WSL2 on Windows 11) with QEMU and KVM.
- About 30 minutes.

## Check the host
Duration: 3:00

The host side of vsock in QEMU is the Linux `vhost_vsock` module. Load it and check the device node:

```bash
sudo modprobe vhost_vsock
ls -l /dev/vhost-vsock /dev/kvm
```

You should see both devices. Under WSL2 on Windows 11 they are there too (the WSL kernel builds
`vhost_vsock` as a module).

Install QEMU if you do not have it:

```bash
sudo apt-get install -y qemu-system-x86 python3
```

## Build the driver
Duration: 4:00

Get the driver source and build it with the SDP toolchain:

```bash
git clone https://github.com/JeongHanJun/qnx-vsock.git
cd qnx-vsock
source ~/qnx800/qnxsdp-env.sh
make
ls build/x86_64
```

You get four files:

| File | What it is |
|---|---|
| `vsockd` | the driver; it serves the device as `/dev/vsock` |
| `libvsock.a` | `vsock_connect()`, `vsock_listen()`, `vsock_accept()` |
| `vsock-agent` | small service that runs commands and moves files for the host |
| `vsock-cat` | `nc` for vsock |

## Build an image that starts the driver
Duration: 5:00

`mkqnximage` builds a QEMU image and lets you add files and startup commands through *snippets* in
`local/snippets/`. The repo has a script that writes two snippets and builds the image:

```bash
sh scripts/build-image.sh ~/qnxvm
```

It does the following:

```bash
mkdir -p ~/qnxvm/local/snippets && cd ~/qnxvm

# copy our binaries into the image
cat > local/snippets/system_files.custom <<EOF
[perms=755] bin/vsockd=$HOME/qnx-vsock/build/x86_64/vsockd
[perms=755] bin/vsock-agent=$HOME/qnx-vsock/build/x86_64/vsock-agent
[perms=755] bin/vsock-cat=$HOME/qnx-vsock/build/x86_64/vsock-cat
EOF

# start them at boot
cat > local/snippets/post_start.custom <<EOF
vsockd -v -d
vsock-agent &
EOF

mkqnximage --noprompt --force --type=qemu --arch=x86_64 --ssh-ident=none --build
```

## Boot with no network card
Duration: 3:00

Instead of `mkqnximage --run` (which sets up a network bridge), start QEMU yourself. Two options matter:
`-nic none` removes the network card, and `-device vhost-vsock-pci,guest-cid=3` adds the vsock device with
CID 3.

```bash
cd ~/qnxvm
qemu-system-x86_64 -enable-kvm -cpu host -smp 2 -m 1G -nographic \
  -nic none \
  -device vhost-vsock-pci,guest-cid=3 \
  -kernel output/ifs.bin -drive file=output/disk-qemu.vmdk,if=ide,id=drv0,snapshot=on \
  -serial mon:stdio
```

Near the end of the boot log you should see:

```
vsockd: virtio device 1af4:1053 at bdf 0x20, irq 11, notify mult 4
vsockd: /dev/vsock ready, guest CID 3, interrupt driven
vsock-agent: listening on vsock 3:5000
```

The networking step of the boot also says there is no interface. That is what we want.

To leave QEMU later, press `Ctrl-a` then `x`.

## Run commands from the host
Duration: 4:00

Open a second terminal on the host. `host/qvs.py` talks to `vsock-agent` on port 5000:

```bash
cd qnx-vsock/host
python3 qvs.py --cid 3 run uname -a
python3 qvs.py --cid 3 run ifconfig -l
```

```
QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
enc0 lo0 pflog0 pfsync0
```

No network interface, and the host still reached the VM.

Now copy a program in and run it. Build the example with `qcc`:

```bash
cd ..
qcc -Vgcc_ntox86_64 -o /tmp/hello examples/hello.c
python3 host/qvs.py --cid 3 push /tmp/hello /tmp/hello
python3 host/qvs.py --cid 3 run /tmp/hello
```

```
/tmp/hello -> cid 3:/tmp/hello (9248 bytes)
hello from QNX: pid 364566, 2 CPU(s), built with qcc
```

This is the edit, build, push, run loop with no IP addresses anywhere.

## Connect out from QNX to the host
Duration: 6:00

The host has CID 2. Any program on the host can listen with a normal `AF_VSOCK` socket. Start a listener on
port 7000 with Python:

```bash
python3 - <<'EOF'
import socket
s = socket.socket(socket.AF_VSOCK, socket.SOCK_STREAM)
s.bind((socket.VMADDR_CID_ANY, 7000)); s.listen(1)
c, addr = s.accept()
print("from", addr, c.recv(100))
EOF
```

On QNX, a vsock connection is an ordinary file descriptor. Here is a complete program
(`examples/hello-host.c` is the same file):

```c
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "vsock.h"

int main(void)
{
    int fd = vsock_connect(VMADDR_CID_HOST, 7000);   /* CID 2 = the host */
    if (fd < 0) {
        perror("vsock_connect");
        return 1;
    }
    const char *msg = "hello from QNX\n";
    write(fd, msg, strlen(msg));
    close(fd);
    return 0;
}
```

Build it, push it, run it:

```bash
qcc -Vgcc_ntox86_64 -Iinclude -o /tmp/hello-host examples/hello-host.c build/x86_64/libvsock.a
python3 host/qvs.py --cid 3 push /tmp/hello-host /tmp/hello-host
python3 host/qvs.py --cid 3 run /tmp/hello-host
```

The listener prints `from (3, ...) b'hello from QNX\n'`. The first number is the VM's CID.

If nothing listens on the port, `vsock_connect()` fails with `ECONNREFUSED`, the same as TCP.

## How the driver blocks and wakes clients
Duration: 7:00

`vsockd` is a QNX resource manager. Look at it from inside the VM:

```bash
python3 host/qvs.py --cid 3 run "pidin -p vsockd -f anJ"
```

```
     pid name                 STATE
  274451 system/bin/vsockd    RECEIVE
  274451 system/bin/vsockd    INTR
```

There is one thread, waiting in `MsgReceive()` (RECEIVE), plus the interrupt it attached with
`InterruptAttachEvent()` (INTR). The interrupt is delivered as a **pulse** on the same channel as client
messages, so packet handling and client requests never run at the same time and the driver needs no locks.

When your program calls `read()` and no data has arrived yet, the driver does not reply. It keeps the
client's receive ID and returns `_RESMGR_NOREPLY`:

```c
c->rd_rcvid  = ctp->rcvid;      /* remember who is waiting */
c->rd_nbytes = nbytes;
return _RESMGR_NOREPLY;         /* client stays REPLY-blocked */
```

Your program is now REPLY-blocked on `vsockd`. You can watch this happen. Start `vsock-cat` listening on a
port, so it blocks in `accept()`, and look at both processes:

```bash
python3 host/qvs.py --cid 3 run 'vsock-cat -l 7100 > /dev/null 2>&1 < /dev/null & sleep 1; pidin -p vsock-cat; pidin -p vsockd; slay -f vsock-cat'
```

```
     pid tid name                         prio STATE          Blocked
 1294358   1 system/bin/vsock-cat          10r REPLY          1236994
     pid tid name                         prio STATE          Blocked
 1236994   1 system/bin/vsockd             10r RECEIVE        1
 1236994   2 system/bin/vsockd            254i INTR
```

`vsock-cat` is in REPLY, and the Blocked column is the pid of `vsockd`: it sent its message and is waiting
for an answer that `vsockd` has not given yet. Meanwhile `vsockd` is back in RECEIVE, free to serve other
clients. Nothing polls and no thread is parked per client. Your pids will differ.

When a data packet arrives, the interrupt pulse runs the receive path, which copies the data straight to
the waiting client:

```c
MsgReplyv(rcvid, n, iov, parts);   /* wakes the client with the data */
```

`write()` without enough credit from the peer, `connect()` waiting for the peer's answer and `accept()` with
no pending connection all work the same way. If you press Ctrl-C, the kernel sends the driver an unblock
pulse and the driver answers the waiting client with `EINTR`.

This *deferred reply* is the usual way QNX drivers implement blocking calls, and you can reuse it in any
resource manager.

## Several VMs at once
Duration: 3:00

Each VM needs its own CID. The repo's fleet script boots four VMs (CID 3 to 6), none with a network
card, and runs the test suite in each of them from one host:

```bash
sh scripts/fleet.sh 4 ~/qnxvm
```

```
CID 5: noname 8.0.0 - 10 of 10 tests passed (QNX 8.0 x86_64 on QEMU/KVM, CID 5)
CID 6: noname 8.0.0 - 10 of 10 tests passed (QNX 8.0 x86_64 on QEMU/KVM, CID 6)
CID 3: noname 8.0.0 - 10 of 10 tests passed (QNX 8.0 x86_64 on QEMU/KVM, CID 3)
CID 4: noname 8.0.0 - 10 of 10 tests passed (QNX 8.0 x86_64 on QEMU/KVM, CID 4)
```

There are no IP addresses, port forwards or ssh keys to manage. That makes it easy to run QNX test VMs in
parallel on a CI machine.

## Wrap-up
Duration: 1:00

You booted QNX 8.0 without a network card and reached it from the host through vsock. You ran commands,
copied a program in, connected out from QNX, and saw how a resource manager blocks and wakes its clients with
deferred replies.

Things to try next:

- Stream the QNX system log to the host: run `slog2info -w | vsock-cat 2 6000` in the VM and
  `socat VSOCK-LISTEN:6000 -` on the host.
- Use `vsock_listen()` / `vsock_accept()` in your own service and `poll()` on the descriptors.
- Read `src/vsockd.c` to see the full packet handling and credit-based flow control.
