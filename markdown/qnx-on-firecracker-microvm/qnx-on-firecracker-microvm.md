id: qnx-on-firecracker-microvm
title: Boot QNX 8.0 on Firecracker and QEMU microVMs
summary: Boot one QNX 8.0 image on Firecracker and QEMU microvm through the PVH boot protocol, drive virtio-MMIO storage and networking from QNX resource managers and io-sock, and verify a fleet of isolated virtual ECUs from CI
categories: Virtualization, Storage & Hardware
tags: advanced
platforms: QEMU, Firecracker, Ubuntu, Windows (WSL)
published: 2026-12-13
featured: false
status: published
authors: saanvikrishna
feedback_link: https://github.com/qnx/codelabs/issues


# Boot QNX 8.0 on Firecracker and QEMU microVMs

## Introduction
Duration: 3:00

Software-defined vehicles are tested long before the hardware exists, in CI pipelines that start hundreds of short-lived virtual ECUs. MicroVMs such as Firecracker and QEMU `-M microvm` are built for that job: they start quickly, use little memory, and isolate every instance. A microVM is not a PC, though. There is no BIOS and no PCI bus, and depending on the version there may be no ACPI tables at all. Devices appear as virtio register windows at fixed physical addresses.

This codelab boots an unmodified QNX 8.0 `procnto` and `startup-apic` on that machine with [HANGAR](https://github.com/saanvikrishna/hanger), an Apache-2.0 board support package, and shows how each missing piece of the PC is replaced.

**What you will learn:**

* How Firecracker and QEMU microvm enter a guest through the Xen PVH protocol, and how to hand off to QNX 8.0 startup
* How `startup-apic` finds the IOAPIC when the hypervisor provides no ACPI tables
* How QNX drivers discover virtio-MMIO devices without PCI and receive interrupts with `InterruptAttachEvent()` and pulses
* How one image boots as many ECUs, each with its own identity, disk and network port
* How to verify a fleet from CI, clone a running QNX instance, and restart a driver without rebooting

**Prerequisites:**

* A [QNX SDP 8.0 non-commercial license](https://www.qnx.com/products/everywhere/) with QNX SDP 8.0 installed (this codelab uses `~/qnx800`)
* An x86_64 Linux host, or Windows 11 with WSL2 (Ubuntu 24.04 was used here)
* Read/write access to `/dev/kvm`
* About 2 GB of free RAM for the fleet steps

> **Note:** Everything in this codelab runs on your development host. QNX runs inside the microVMs; no QNX hardware target is needed.

Here is the whole system at a glance:

![HANGAR: the fleet tool starts Firecracker or QEMU microvm, the PVH boot shim hands off to QNX startup, and the HANGAR drivers bring up storage, networking and the console inside each QNX guest](qnx-on-firecracker-microvm-flow.svg)

---

## How it works — Overview
Duration: 4:00

A microVM keeps only what a cloud guest needs:

| A PC has | A microVM has |
|---|---|
| BIOS or UEFI, ACPI tables describing devices | A PVH entry point and, depending on the version, minimal or no ACPI |
| A PCI bus with enumerated devices | virtio-MMIO register windows at fixed addresses |
| IDE, AHCI or NVMe disk controllers | virtio-blk over MMIO |
| PCI network cards | virtio-net over MMIO |
| 8259 PIC and IOAPIC | LAPIC and IOAPIC, plus a 16550 UART on COM1 (`0x3f8`) |

Firecracker tells the guest where its devices are on the kernel command line:

```text
virtio_mmio.device=4K@0xc0001000:5
```

That is a 4 KiB register window at physical address `0xc0001000` that interrupts on GSI 5. QEMU microvm instead places up to 24 windows at `0xfeb00000 + 0x200 * n` on GSI `16 + n`.

To boot and do useful work, QNX needs four things from the board support package:

* A way to be **entered** (Step 2)
* A description of the **interrupt controller** (Step 3)
* **Drivers** that speak virtio over MMIO (Step 4)
* A way for each instance to learn **its own identity** (Step 5)

---

## Step 1 — Set up the host
Duration: 10:00

Check KVM access:

```bash
ls -l /dev/kvm
```

If your user cannot read and write it, add yourself to the `kvm` group and sign in again:

```bash
sudo usermod -aG kvm $USER
```

> **Note:** On WSL2, run `wsl --shutdown` from PowerShell after changing groups, then open a new terminal.

Install the host tools:

```bash
sudo apt update
sudo apt install -y build-essential binutils git python3 qemu-system-x86 curl
```

Get HANGAR and install Firecracker:

```bash
git clone --branch v1.0.0 https://github.com/saanvikrishna/hanger.git
cd hanger
bash scripts/setup-host.sh
```

`setup-host.sh` installs Firecracker into `~/.local/bin` and reports the QEMU and KVM status. This codelab was validated with Firecracker v1.18.0 and QEMU 8.2.2.

---

## Step 2 — Enter QNX through PVH
Duration: 6:00

Firecracker loads an ELF64 file and looks for a Xen ELF note that names a 32-bit physical entry point. HANGAR declares it in `bsp/pvh_shim/pvh_entry.S`:

```asm
.section .note.Xen, "a", @note
.align 4
    .long 4                     /* namesz: "Xen\0" */
    .long 4                     /* descsz: 4 bytes */
    .long 18                    /* XEN_ELFNOTE_PHYS32_ENTRY */
    .asciz "Xen"
    .align 4
    .long _pvh_start
```

The hypervisor enters `_pvh_start` in 32-bit protected mode with paging off, and `%ebx` holds the physical address of `struct hvm_start_info`. That structure carries the command line, the memory map and an optional ACPI RSDP. The entry code does four things:

1. Clears `.bss`.
2. Builds identity-mapped page tables for the first 4 GiB with 2 MiB pages.
3. Enables PAE and `EFER.LME`, turns on paging and far-jumps into 64-bit code.
4. Calls `pvh_main()` in `pvh_boot.c`.

The QNX image filesystem (IFS) produced by `mkifs` is linked into the same ELF at `0x400200` (`bsp/pvh_shim/linker_qnx.ld`). QNX 8.0's x86_64 startup entry point is 64-bit code that expects the Multiboot magic in `EAX` and a pointer to the Multiboot information in `EBX`, so the hand-off is short:

```asm
pvh_handoff_mb1:
    cli
    movq %rdi, %rcx          /* IFS entry point (e_entry) */
    movl %esi, %ebx          /* &multiboot_info */
    movl $0x2BADB002, %eax
    jmp *%rcx
```

Before jumping, `build_multiboot_info()` converts the PVH memory map (`struct hvm_memmap_table_entry`) into a Multiboot memory map. It marks the shim's own page tables and stack as reserved, because they are still live while startup runs.

> **Note:** The Makefile reads the IFS entry point with `readelf -h` and passes it to the shim as `QNX_ENTRY`, so the shim always jumps to the right address after you rebuild the IFS.

---

## Step 3 — Give startup an IOAPIC
Duration: 4:00

`startup-apic` reads the ACPI MADT to find the local APIC and the IOAPIC. When the hypervisor passes no RSDP in `hvm_start_info` and none is found in the BIOS area, `ensure_acpi_madt()` builds the minimum at physical `0xd0000`:

* An **RSDP** (`"RSD PTR "`, revision 0) that points to
* an **RSDT** with a single entry that points to
* a **MADT** with one local APIC and one IOAPIC at `0xfec00000`, GSI base 0

It then points the BIOS data area's EBDA segment (`0x40e`) at `0xd000`, which is where startup searches for the RSDP.

When the hypervisor does provide ACPI, as Firecracker v1.18 does, the shim leaves the tables alone. Either way, `startup-apic` programs the IOAPIC, and a driver that attaches to GSI 5 receives real interrupts. You will see `irq_enabled=1` in the boot log in Step 7.

---

## Step 4 — Drive virtio-MMIO from a resource manager
Duration: 8:00

HANGAR's virtio transport is in `drivers/common/virtio_mmio.c`. Every driver uses it in the same order.

**1. Map and identify the device:**

```c
void *mapped = mmap_device_memory(NULL, map_len,
                                  PROT_READ | PROT_WRITE | PROT_NOCACHE,
                                  0, page_base);
/* MagicValue must be "virt", Version 1 (legacy) or 2 (modern), DeviceID non-zero */
```

**2. Reset and negotiate features** (`hangar_mmio_reset_and_init()`):

1. Write `STATUS = 0` and wait until it reads back 0.
2. Set `ACKNOWLEDGE`, then `DRIVER`.
3. Read the device features. A modern (v2) device must offer `VIRTIO_F_VERSION_1`.
4. Write the intersection of the device's features and the driver's.
5. Set `FEATURES_OK` and confirm that the device kept it.

**3. Allocate each virtqueue in physically contiguous memory:**

```c
void *mem = mmap(NULL, size, PROT_READ | PROT_WRITE | PROT_NOCACHE,
                 MAP_PHYS | MAP_ANON | MAP_PRIVATE, NOFD, 0);
off64_t phys; size_t contig;
mem_offset64(mem, NOFD, size, &phys, &contig);   /* require contig >= size */
```

Modern devices take the descriptor, available and used ring addresses separately (`QUEUE_DESC_LOW` and the registers that follow it). Legacy devices take a single page frame number (`QUEUE_PFN`).

**4. Attach the interrupt as a pulse and wait for completions:**

```c
SIGEV_PULSE_INIT(&ev, coid, SIGEV_PULSE_PRIO_INHERIT, HANGAR_IRQ_PULSE_CODE, 0);
intr_id = InterruptAttachEvent(irq, &ev, _NTO_INTR_FLAGS_TRK_MSK);

TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &timeout_ns, NULL);
if (MsgReceivePulse(chid, &pulse, sizeof(pulse), NULL) == 0 &&
    pulse.code == HANGAR_IRQ_PULSE_CODE) {
    uint32_t isr = read32(INTERRUPT_STATUS);
    write32(INTERRUPT_ACK, isr);
    InterruptUnmask(irq, intr_id);
}
```

### The block driver

`hangar-blk` (`drivers/virtio-blk/virtio_blk.c`) is a QNX resource manager that registers `/dev/vda`:

* Each `read()` or `write()` becomes a three-descriptor chain: request header, data and status byte.
* Every request is checked against the disk capacity.
* `io_sync()` sends `VIRTIO_BLK_T_FLUSH` when the device has a write cache.
* If a request never completes, the driver resets the device, rebuilds the queue and keeps serving.

QNX's own block stack then mounts the disk. From `bsp/microvm.build`:

```text
on -T hangar_blk_t -u 21:21 /proc/boot/hangar-blk &
waitfor /dev/vda 1
on -T devb_t /proc/boot/devb-loopback loopback denyno,rw,heads=64,tracks=32,fd=/dev/vda,blksz=512 blk cache=512k &
waitfor /dev/lo0 2
```

### The network driver

`devs-vtnet_mmio.so` is a native x86_64 io-sock driver. QNX SDP 8.0 ships `devs-vtnet_mmio.so` for aarch64 only.

* It registers with `SYSINIT` and creates `vtnet0` with `if_alloc()` and `ether_ifattach()`.
* It transmits from one DMA buffer per descriptor.
* It delivers received frames with `if_input()` from a `kthread_add()` receive thread.

Start it like any io-sock driver:

```bash
io-sock -d vtnet_mmio
```

---

## Step 5 — Boot one image as many ECUs
Duration: 4:00

A fleet needs every instance to know who it is, but rebuilding the image for each ECU would defeat the point. HANGAR puts a 1 KiB template, `/proc/boot/bootinfo.dat`, in the IFS: the signature `HANGBOOT` followed by the version word `HBI1`.

At boot, `pvh_main()` scans the embedded IFS for that pair, between the linker symbols `_qnx_ifs_start` and `_qnx_ifs_end`, and writes in this instance's command line, including `hangar.id=` and any `virtio_mmio.device=` entries. This happens in RAM before startup runs, so the image file on disk never changes.

Inside QNX, any process reads its identity with ordinary file I/O. `hangar_discover_mmio_slots()` uses the same file to find the devices:

```c
FILE *fp = fopen("/proc/boot/bootinfo.dat", "rb");
/* signature matches and version == patched: parse virtio_mmio.device= entries */
nslots = hangar_parse_mmio_cmdline(bi.cmdline, slots, max_slots);
```

When the command line carries no device list (QEMU microvm), the driver falls back to QEMU's fixed slot layout.

---

## Step 6 — Build the image
Duration: 5:00

From the `hanger` directory:

```bash
make all                                       # host build of the shim and its unit tests
QNX_SDP=~/qnx800 bash scripts/build-qnx.sh     # drivers, security policy, IFS
make -C bsp/pvh_shim qnx-pvh                   # PVH ELF with the IFS inside
```

`build-qnx.sh` does three things:

1. Compiles `hangar-blk`, `hangar-ser`, `hangar-agent` and `devs-vtnet_mmio.so` with `qcc -Vgcc_ntox86_64`.
2. Compiles the security policy `bsp/hangar.secpol` with `secpolcompile`.
3. Packs `build/hangar-microvm.ifs` with `mkifs`.

The last command embeds that IFS and links `build/hangar-qnx-pvh.elf`.

The unit tests end with:

```text
ALL VIRTIO TESTS PASSED (7/7)
```

---

## Step 7 — Boot on Firecracker
Duration: 3:00

```bash
python3 scripts/test-qnx-fc-blk.py
```

The script writes a Firecracker configuration with one virtio-blk drive and boots `hangar-qnx-pvh.elf`:

```text
[HANGAR-PVH] QNX 8.0 microVM PVH boot shim active
[HANGAR-PVH] discovered virtio_mmio.device=4K@0xc0001000:5
[HANGAR-PVH] Handing off to QNX 8.0 startup (MB1) @ 0x0000000000402008...
HANGAR: QNX 8.0 microVM BSP booting...
hangar-blk: attached virtio-blk @ 0xc0001000 (32768 sectors, irq=5, irq_enabled=1, flush=0)
HANGAR_BLK_TEST PASS (/dev/vda 512B write+read verified)
HANGAR_MOUNT_TEST PASS (/dev/lo0 -> /mnt qnx6fs verified)
HANGAR_READY id=fc-virtio-01 blk=1 lo=1 net=0
Firecracker QNX 8.0 Blk+Mount Checks: 4 of 4 passed
```

Read it from the top:

1. The shim found the device list.
2. QNX startup took over at the IFS entry point.
3. `hangar-blk` attached with a working interrupt (`irq_enabled=1`).
4. `io-blk` mounted the disk as QNX6.
5. The instance reported the identity it was given (`id=fc-virtio-01`).

---

## Step 8 — Run a fleet and verify it
Duration: 5:00

Start five networked ECUs on QEMU microvm:

```bash
python3 fleet/hangar.py up 5 --backend qemu --disk-mb 16 --net
python3 fleet/hangar.py verify --junit build/junit.xml
python3 fleet/hangar.py down
```

```text
5 of 5 microVMs reached ready (5 of 5 running)
5 of 5 booted, 5 of 5 blk-ok, 5 of 5 mounted, 5 of 5 net-ok, 5 of 5 passed
JUnit XML written to build/junit.xml
```

Each ECU gets its own sparse disk and a host TCP port forwarded to port 8080 in the guest. `verify` connects to each ECU and expects a reply that carries that ECU's own identity, `HANGAR_TCP_OK id=ecu-00N`, served through `devs-vtnet_mmio.so`. Every ECU becomes one JUnit test case with `boot`, `blk`, `mount` and `net` properties.

Now clone a running ECU a hundred times with Firecracker snapshots:

```bash
python3 fleet/hangar.py snapshot --out /tmp/hangar-snap
python3 fleet/hangar.py restore 100 --snap /tmp/hangar-snap
python3 fleet/hangar.py down
```

```text
100 of 100 QNX microVM clones restored and wrote+read back a unique token; 100 of 100 disk images isolated (own token only); 100 of 100 passed
```

Each clone runs on its own copy of the disk. Through the clone's QNX console, the tool writes a unique token to that clone's QNX6 filesystem, reads it back and unmounts. It then checks on the host that each disk image holds that clone's token and no other's.

---

## Step 9 — Restart a driver without rebooting
Duration: 4:00

In QNX, drivers are ordinary processes. Kill them on a running guest and watch the system recover:

```bash
python3 scripts/test-qnx-driver-restart.py
python3 scripts/test-qnx-net-restart.py
```

```text
  [PASS] Boot: hangar-blk attached, QNX6 mounted
  [PASS] Pre-fault: file written and flushed to /dev/vda
  [PASS] hangar-blk killed while /mnt mounted, re-attached with IRQ
  [PASS] Storage stack restarted, file read back intact
Block driver restart: 4 of 4 checks passed
  [PASS] Boot: vtnet0 up, guest -> host TCP verified
  [PASS] Host -> guest TCP :8080 before fault
  [PASS] io-sock killed, supervisor restarted vtnet0
  [PASS] Host -> guest TCP :8080 resumed after restart
Network driver restart: 4 of 4 checks passed
```

The first test runs `slay -s KILL hangar-blk` while the QNX6 filesystem is mounted. It then relaunches the driver under its security type, restarts `devb-loopback`, remounts, and reads back a file written before the fault. The second test kills `io-sock`; a small supervisor script restarts it with `devs-vtnet_mmio.so` and reconfigures `vtnet0`, and host-to-guest TCP works again. QNX never reboots.

> **Note:** Every service in this image runs under its own QNX security type. `bsp/hangar.secpol` is pushed with `secpolpush` at boot and enforced with `on -T`, and the HANGAR drivers run as non-root users. Run `python3 scripts/test-qnx-secpol.py` to see the policy refuse a driver started under the wrong type.

---

## Troubleshooting
Duration: 2:00

### `/dev/kvm is not read/write accessible`

Add your user to the `kvm` group (`sudo usermod -aG kvm $USER`) and sign in again. On WSL2, run `wsl --shutdown` first.

### `Unable to start "ksh" (12)`

The guest ran out of memory. Give it at least 48 MiB; the fleet tool defaults to `--mem 64`.

### No `HANGAR_READY` line

The shim embeds the IFS at link time. Rebuild with `make -C bsp/pvh_shim qnx-pvh` after every IFS change.

### `irq_enabled=0`

Startup did not program the IOAPIC. Look for `[HANGAR-PVH] installed ACPI MADT`, or for the hypervisor's own MADT, in the boot log.

### `hangar.py doctor` reports `WARN`

`python3 fleet/hangar.py doctor` checks KVM, Firecracker, QEMU and the built images. Fix each `WARN` line in turn.

---

## Summary
Duration: 1:00

You booted QNX 8.0 on a machine with no BIOS and no PCI, drove virtio storage and networking from QNX, ran a verified fleet of virtual ECUs, cloned a running QNX instance a hundred times and restarted drivers without rebooting. Key points to carry forward:

* Firecracker and QEMU microvm enter the guest through PVH; a small shim hands off to QNX startup with the Multiboot magic in `EAX` and the info pointer in `EBX`
* `startup-apic` needs a MADT; build a minimal RSDP/RSDT/MADT when the hypervisor provides none
* Without PCI, discover devices from `virtio_mmio.device=` entries or the VMM's fixed MMIO layout, and map them with `mmap_device_memory()`
* Use `InterruptAttachEvent()` with a pulse, acknowledge `INTERRUPT_STATUS`, then `InterruptUnmask()`
* Keep virtqueue memory physically contiguous and confirm it with `mem_offset64()`
* Patch a per-instance identity into the IFS at boot so one image serves the whole fleet
* Drivers are processes: kill one, restart it, and the ECU keeps running

To go further, read the [HANGAR architecture guide](https://github.com/saanvikrishna/hanger/blob/v1.0.0/docs/architecture.md), the QNX guides to [writing a resource manager](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.resmgr/topic/about.html) and [security policies](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/security_policies.html), or add your own service to `bsp/microvm.build` and check it across the fleet with `hangar verify --junit`.
