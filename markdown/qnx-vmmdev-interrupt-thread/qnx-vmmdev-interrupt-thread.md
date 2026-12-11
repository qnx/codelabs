id: qnx-vmmdev-interrupt-thread
title: Write a user-space PCI driver with an interrupt service thread (no hardware needed)
summary: Find the VirtualBox guest device with libpci, send it requests through an I/O port, and wake an interrupt service thread from the host. QNX 8.0 in a VirtualBox VM on Windows.
categories: Storage & Hardware
tags: intermediate
platforms: VirtualBox, Windows
published: 2026-12-11
featured: false
status: published
authors: gifate
feedback_link: https://github.com/qnx/codelabs/issues

# Write a user-space PCI driver with an interrupt service thread

## Overview

Duration: 3:00

On QNX a driver is an ordinary process. In this codelab you write one for a real PCI device without any
hardware: the VMMDev, which every VirtualBox VM has (vendor 0x80EE, device 0xCAFE). You will:

- get permission for `in`/`out` instructions,
- find the device and become its owner with `libpci`, and map its I/O port,
- get a page of memory the device can reach, below 4 GB,
- send it requests (who you are, what time it is),
- turn your thread into an interrupt service thread and wake it from Windows.

QNX 8.0 replaced interrupt service routines with interrupt service threads. This codelab uses
`InterruptAttachThread()` and `InterruptWait()`.

The finished program is `examples/vmmdev-hello/vmmdev-hello.c` in the
[Houseguest repository](https://github.com/gifate/houseguest), under 200 lines.

## What you need

Duration: 5:00

- Windows 11 with VirtualBox 7.2 and the QNX SDP 8.0.
- An x86_64 QNX 8.0 VM made by `mkqnximage --type=vbox`, with ssh access as root. The
  [mkqnximage](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/m/mkqnximage.html)
  page shows how; [`docs/SETUP.md`](https://github.com/gifate/houseguest/blob/main/docs/SETUP.md) in the
  Houseguest repository lists the commands.
- Only one process can own a PCI device. If the VM runs a driver for the VMMDev (for example
  `houseguestd`), stop it first: `slay -f houseguestd`.

Build on Windows in a Command Prompt where `qnxsdp-env.bat` ran, copy the program to the VM and run it
there as root. Start the VM first (`houseguest up`, or `mkqnximage --run=-h` in its folder). `VBoxManage`
is in `C:\Program Files\Oracle\VirtualBox`; put that folder on the PATH of each Command Prompt you use here
with `set "PATH=C:\Program Files\Oracle\VirtualBox;%PATH%"`, as
[`docs/SETUP.md`](https://github.com/gifate/houseguest/blob/main/docs/SETUP.md) does. Run
`mkqnximage --getip` in the VM's folder to get `<VM address>`. For `<key>`, give the private key whose
`.pub` file you gave `mkqnximage --ssh-ident` (`C:\qnxvm\hg_key` in
[`docs/SETUP.md`](https://github.com/gifate/houseguest/blob/main/docs/SETUP.md)).
With the OpenSSH client of Windows, give ssh and scp this cipher and MAC, and make the copied file
executable with `chmod +x`:

```
qcc -Vgcc_ntox86_64 -o vmmdev-hello vmmdev-hello.c -lpci
scp -i <key> -c aes128-ctr -o MACs=hmac-sha2-256 vmmdev-hello root@<VM address>:/tmp/
ssh -i <key> -c aes128-ctr -o MACs=hmac-sha2-256 root@<VM address> "chmod +x /tmp/vmmdev-hello && /tmp/vmmdev-hello"
```

## Get I/O privilege first

Duration: 4:00

A thread needs I/O privilege before it may use `in` and `out`. In QNX 8.0 ask for the lowest level that
is enough, `_NTO_IO_LEVEL_1`:

```c
ThreadCtl(_NTO_TCTL_IO_LEVEL, (void *)(uintptr_t)_NTO_IO_LEVEL_1);
```

Do this before the first `libpci` call: in this VM the PCI library reads the configuration space with
`in`/`out` instructions inside your process, so it needs the privilege too. Run the program as root.

## Find the device

Duration: 5:00

Look at the PCI bus first. In the VM, `pci-tool -v` lists a device "VirtualBox Guest Service" with
vendor 80EE and device CAFE. In code, `pci_device_find()` returns its bus, device and function:

```c
bdf = pci_device_find(0, 0x80EE, 0xCAFE, PCI_CCODE_ANY);
if (bdf == PCI_BDF_NONE)
    /* not a VirtualBox VM */
```

## Become the owner and read the resources

Duration: 5:00

`pci_device_attach()` with `pci_attachFlags_e_OWNER` makes your process the device's owner. Only the
owner may read the base address registers with `pci_device_read_ba()`; a shared attach gets
`PCI_ERR_NOT_OWNER` there. The VMMDev has one I/O port range and one memory range. You need the I/O port
and the interrupt:

```c
dev = pci_device_attach(bdf, pci_attachFlags_e_OWNER, &err);
pci_device_read_ba(dev, &nba, ba, pci_reqType_e_UNSPECIFIED);
pci_device_read_irq(dev, &nirq, irq);
```

Pick the entry whose `type` is `pci_asType_e_IO`.

## Map the I/O port

Duration: 2:00

With the privilege in place, map the four bytes of the port:

```c
port = mmap_device_io(4, io);
```

## Memory the device can reach

Duration: 6:00

The device reads your requests from physical memory, and the I/O port takes a 32-bit address. So the
memory must be contiguous and below 4 GB, even in a VM with more memory. Typed memory gives exactly
that: open the region `/memory/below4G`, map one page from it, and ask for its physical address with
`mem_offset64()`:

```c
tm = posix_typed_mem_open("/memory/below4G", O_RDWR, POSIX_TYPED_MEM_ALLOCATE_CONTIG);
page = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, tm, 0);
mem_offset64(page, NOFD, 4096, &pa, &contig);
```

Open `/memory/below4G` itself, not `/memory/below4G/ram/sysram`. `pidin syspage=asinfo` in the VM shows
the names the startup gives the RAM: only part of the RAM below 4 GB is under `/memory/below4G/ram/sysram`,
while `/memory/below4G` takes system RAM anywhere below 4 GB.

## Send requests

Duration: 8:00

A VMMDev request is a structure: a 24-byte header (size, version, type, return code and two reserved
words) followed by the request's own fields. Write it into the page, then write the page's physical
address to the I/O port. For simple requests the host has finished when `out32()` returns, and the
answer is in the same memory:

```c
out32(port, page_pa);
rc = ((struct req_hdr *)page)->rc;
```

Send two requests:

1. Report guest info (type 50) with the interface version 1.4 and the OS type. The host refuses most
   requests until a guest has said who it is.
2. Get host time (type 10). The answer is the host's clock in milliseconds since 1970.

The program prints the host clock. A return code below 0 is an error from the host.

## Wake an interrupt service thread from Windows

Duration: 10:00

Now make the calling thread the device's interrupt service thread:

```c
id = InterruptAttachThread(irq[0], 0);
```

Tell the host which events should raise the interrupt with the filter mask request (type 42). The
"display change request" event (0x4) is one you can cause from Windows at any time, even for a VM
without a window. Then acknowledge the events (type 41) once, which lowers the line if an earlier user
left it raised.

Wait with `InterruptWait()`. It has no timeout argument; set one with `TimerTimeout()` first:

```c
TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_INTR, NULL, &timeout, NULL);
InterruptWait(flags, NULL);
```

While the program waits, run on Windows:

```
VBoxManage controlvm <VM name> setvideomodehint 800 600 32
```

The kernel masks the interrupt before it wakes your thread. Acknowledge the events: the answer says
which events were pending, and reading them lowers the line. Pass `_NTO_INTR_WAIT_FLAGS_UNMASK` on the
next `InterruptWait()` so the kernel unmasks the line again. If the events are 0, another device shares
the line; wait again.

The whole run, in my VM (your addresses and clock will differ):

```
VMMDev: I/O port 0xd040, interrupt 11
request page at physical address 0x6990000
report guest info: rc 0
host clock (UTC): Fri Nov 27 01:14:10 2026
filter mask: rc 0
waiting up to 60 s; on Windows run: VBoxManage controlvm <vm> setvideomodehint 800 600 32
interrupt: host events 0x4 (display change request)
```

## Clean up

Duration: 2:00

Leave the device as you found it: clear the filter mask, `InterruptDetach()`, unmap the page and the
port, `pci_device_detach()`. If you stopped `houseguestd`, start it again.

## Next steps

Duration: 2:00

- Use `InterruptAttachEvent()` instead, and get the interrupt as a pulse on a channel that also serves
  other messages.
- Requests that take time, like the HGCM calls of the VirtualBox host services, answer "in progress" and
  complete later with an interrupt. Houseguest uses them for shared folders.
- Wrap the device in a resource manager, so other programs use it with `open()` and `read()`.

Oracle, Java, MySQL, and NetSuite are registered trademarks of Oracle and/or its affiliates. VirtualBox
is a registered trademark of Oracle and/or its affiliates. QNX is a trademark or registered trademark of
BlackBerry Limited. Microsoft, PowerShell and Windows are trademarks of the Microsoft group of companies.
Other names may be trademarks of their respective owners. Houseguest is an independent project. It is
not affiliated with or endorsed by Oracle, BlackBerry or Microsoft.
