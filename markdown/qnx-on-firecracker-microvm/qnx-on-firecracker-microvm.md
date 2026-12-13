id: qnx-on-firecracker-microvm
title: Boot QNX 8.0 as a Firecracker microVM and Run a Fleet of Virtual ECUs
summary: Boot one QNX 8.0 image on Firecracker and QEMU microvm through the PVH boot protocol, drive virtio-MMIO storage and networking from QNX resource managers, and verify a fleet of isolated virtual ECUs from CI.
categories: Virtualization, Storage & Hardware
tags: advanced
platforms: QEMU, Firecracker, Ubuntu, Windows (WSL)
published: 2026-12-13
featured: false
status: published
authors: saanvikrishna
feedback_link: https://github.com/qnx/codelabs/issues

# Boot QNX 8.0 as a Firecracker microVM and Run a Fleet of Virtual ECUs

## Introduction
Duration: 3:00

### Overview

Software-defined vehicles are tested long before the hardware exists, in pipelines that start hundreds of disposable virtual ECUs. MicroVMs such as **Firecracker** and **QEMU `-M microvm`** are built for exactly this: they start fast, they are small, and each instance is isolated. But a microVM is not a PC. There is no BIOS, no PCI bus, and on some versions no ACPI. Devices appear as virtio register windows at fixed memory addresses.

In this codelab you boot an unmodified QNX 8.0 kernel and `startup-apic` on that machine. You will use [HANGAR](https://github.com/saanvikrishna/hanger), an open-source (Apache-2.0) board support package. Along the way you will see how each missing piece of the PC is replaced.

### What you'll learn

- How Firecracker and QEMU microvm enter a guest through the Xen **PVH** protocol, and how to hand off from PVH to QNX 8.0 startup.
- How `startup-apic` finds the IOAPIC when the hypervisor provides no ACPI tables.
- How QNX drivers discover **virtio-MMIO** devices without PCI, and receive their interrupts with `InterruptAttachEvent()` and pulses.
- How to boot **one image as many ECUs**, each with its own identity, disk and network port.
- How the QNX microkernel lets you kill a storage or network driver mid-I/O and recover without a reboot.

### What you'll build

A bootable `hangar-qnx-pvh.elf` that runs on both hypervisors. Then a five-ECU networked fleet, verified from the host with a JUnit report, and a hundred isolated clones of a running QNX instance.


---

## Set Up Your System
Duration: 10:00

### What you'll need

- A [QNX SDP 8.0 non-commercial license](https://www.qnx.com/products/everywhere/) and QNX SDP 8.0 installed. This codelab assumes `~/qnx800`.
- An x86_64 Linux host, or Windows 11 with WSL2 (Ubuntu 24.04 was used here).
- KVM access for your user.
- About 2 GB of free RAM for the fleet steps.

### Check KVM

```bash
ls -l /dev/kvm
```

Your user must be able to read and write `/dev/kvm`. If it can't:

```bash
sudo usermod -aG kvm $USER
```

Then sign out and back in. On WSL2, run `wsl --shutdown` from PowerShell and reopen the terminal.

### Install the host tools

```bash
sudo apt update
sudo apt install -y build-essential binutils git python3 qemu-system-x86 curl
```

### Get HANGAR

```bash
git clone --branch v1.0.0 https://github.com/saanvikrishna/hanger.git
cd hanger
bash scripts/setup-host.sh
```

`setup-host.sh` installs Firecracker into `~/.local/bin` and reports the QEMU and KVM status. This codelab was verified with Firecracker v1.18.0 and QEMU 8.2.2.

---

## Understand the Target Machine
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

That is a 4 KiB register window at physical address `0xc0001000`, interrupting on GSI 5. QEMU microvm instead places up to 24 windows at `0xfeb00000 + 0x200 * n`, on GSI `16 + n`.

To boot and be useful, QNX needs four things from the BSP:

1. A way to be **entered** (Step "Enter QNX through PVH").
2. A description of the **interrupt controller** (Step "Give startup an IOAPIC").
3. **Drivers** that speak virtio over MMIO (Step "Drive virtio-MMIO from a resource manager").
4. A way for each instance to learn **its own identity** (Step "One image, many ECUs").

---

## Enter QNX through PVH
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

The hypervisor enters `_pvh_start` in 32-bit protected mode with paging off. `%ebx` holds the physical address of `struct hvm_start_info`, which carries the command line, the memory map and an optional ACPI RSDP.

The entry code then does four things:

1. Clears `.bss`.
2. Builds identity-mapped page tables covering the first 4 GiB with 2 MiB pages.
3. Enables PAE and `EFER.LME`, turns paging on, and far-jumps into 64-bit code.
4. Calls `pvh_main()` in `pvh_boot.c`.

The QNX image filesystem (IFS) produced by `mkifs` is linked into the same ELF at `0x400200` (`bsp/pvh_shim/linker_qnx.ld`). QNX 8.0's x86_64 startup entry point is 64-bit code that expects the Multiboot magic in `EAX` and a pointer to the Multiboot information in `EBX`. The hand-off is therefore short:

```asm
pvh_handoff_mb1:
    cli
    movq %rdi, %rcx          /* IFS entry point (e_entry) */
    movl %esi, %ebx          /* &multiboot_info */
    movl $0x2BADB002, %eax
    jmp *%rcx
```

Before jumping, `build_multiboot_info()` converts the PVH memory map (`struct hvm_memmap_table_entry`) into a Multiboot memory map. It marks the shim's own page tables and stack as reserved, because they are still live while startup runs.

Positive
: The Makefile reads the IFS entry point with `readelf -h` and passes it to the shim as `QNX_ENTRY`, so the shim always jumps to the right address after you rebuild the IFS.

---

## Give Startup an IOAPIC
Duration: 4:00

`startup-apic` reads the ACPI MADT to find the local APIC and the IOAPIC. When the hypervisor passes no RSDP in `hvm_start_info`, and none is found in the BIOS area, `ensure_acpi_madt()` builds the minimum at physical `0xd0000`:

- an **RSDP** (`"RSD PTR "`, revision 0) pointing to
- an **RSDT** with a single entry pointing to
- a **MADT** with one local APIC and one IOAPIC at `0xfec00000`, GSI base 0.

It then points the BIOS data area's EBDA segment (`0x40e`) at `0xd000`, which is where startup searches for the RSDP.

When the hypervisor does provide ACPI, as Firecracker v1.18 does, the shim leaves the tables alone. Either way, `startup-apic` programs the IOAPIC, and a driver that attaches to GSI 5 receives real interrupts. You will see the proof in the boot log as `irq_enabled=1`.

---

## Drive virtio-MMIO from a Resource Manager
Duration: 8:00

HANGAR's virtio transport lives in `drivers/common/virtio_mmio.c`. Every driver uses it in the same order.

**1. Map and identify the device.**

```c
void *mapped = mmap_device_memory(NULL, map_len,
                                  PROT_READ | PROT_WRITE | PROT_NOCACHE,
                                  0, page_base);
/* check MagicValue == "virt", Version is 1 (legacy) or 2 (modern), DeviceID != 0 */
```

**2. Reset and negotiate features** with `hangar_mmio_reset_and_init()`:

1. Write `STATUS = 0` and wait until it reads back 0.
2. Set `ACKNOWLEDGE`, then `DRIVER`.
3. Read the device features. A modern (v2) device must offer `VIRTIO_F_VERSION_1`.
4. Write the intersection of the device's features and the driver's.
5. Set `FEATURES_OK` and confirm the device kept it.

**3. Allocate a virtqueue** in physically contiguous memory:

```c
void *mem = mmap(NULL, size, PROT_READ | PROT_WRITE | PROT_NOCACHE,
                 MAP_PHYS | MAP_ANON | MAP_PRIVATE, NOFD, 0);
off64_t phys; size_t contig;
mem_offset64(mem, NOFD, size, &phys, &contig);   /* require contig >= size */
```

Modern devices take the descriptor, available and used ring addresses separately (`QUEUE_DESC_LOW` and so on). Legacy devices take one page frame number (`QUEUE_PFN`).

**4. Attach the interrupt as a pulse** and wait for completions:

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

`hangar-blk` (`drivers/virtio-blk/virtio_blk.c`) is a QNX resource manager that registers `/dev/vda`. Each `read()` or `write()` becomes a three-descriptor chain: request header, data, status byte. Every request is checked against the disk capacity. `io_sync()` sends `VIRTIO_BLK_T_FLUSH` when the device has a write cache. If a request never completes, the driver resets the device, rebuilds the queue and carries on.

QNX's own block stack then mounts it. From `bsp/microvm.build`:

```text
on -T hangar_blk_t -u 21:21 /proc/boot/hangar-blk &
waitfor /dev/vda 1
on -T devb_t /proc/boot/devb-loopback loopback denyno,rw,heads=64,tracks=32,fd=/dev/vda,blksz=512 blk cache=512k &
waitfor /dev/lo0 2
```

### The network driver

`devs-vtnet_mmio.so` is a native x86_64 **io-sock** driver; QNX SDP 8.0 ships a `devs-vtnet_mmio.so` for aarch64 only.

- It registers with `SYSINIT` and creates `vtnet0` with `if_alloc()` and `ether_ifattach()`.
- It transmits from one DMA buffer per descriptor.
- It delivers received frames with `if_input()` from a `kthread_add()` receive thread.

Start it like any io-sock driver:

```text
io-sock -d vtnet_mmio
```

---

## One Image, Many ECUs
Duration: 4:00

A fleet needs every instance to know who it is, but rebuilding the image per ECU would defeat the point. HANGAR places a 1 KiB template, `/proc/boot/bootinfo.dat`, in the IFS. The template holds the signature `HANGBOOT` followed by the version word `HBI1`.

At boot, `pvh_main()` scans the embedded IFS for that pair, between the linker symbols `_qnx_ifs_start` and `_qnx_ifs_end`. It then writes in this instance's command line, including `hangar.id=` and any `virtio_mmio.device=` entries. Because this happens in RAM before startup runs, the image file on disk never changes.

Inside QNX, any process reads its identity with ordinary file I/O. `hangar_discover_mmio_slots()` uses the same file to find the devices:

```c
FILE *fp = fopen("/proc/boot/bootinfo.dat", "rb");
/* signature matches and version == patched → parse virtio_mmio.device= entries */
nslots = hangar_parse_mmio_cmdline(bi.cmdline, slots, max_slots);
```

When the command line carries no device list (QEMU microvm), the driver falls back to QEMU's fixed slot layout.

---

## Build the Image
Duration: 5:00

From the `hanger` directory:

```bash
make all                                       # host build of the shim + 7 unit tests
QNX_SDP=~/qnx800 bash scripts/build-qnx.sh     # drivers, security policy, IFS
make -C bsp/pvh_shim qnx-pvh                   # PVH ELF with the IFS inside
```

`build-qnx.sh` does three things:

1. Compiles `hangar-blk`, `hangar-ser`, `hangar-agent` and `devs-vtnet_mmio.so` with `qcc -Vgcc_ntox86_64`.
2. Compiles the security policy `bsp/hangar.secpol` with `secpolcompile`.
3. Packs `build/hangar-microvm.ifs` with `mkifs`.

The last command embeds that IFS and links `build/hangar-qnx-pvh.elf`.

Expected output of the unit tests:

```text
ALL VIRTIO TESTS PASSED (7/7)
```

---

## Boot on Firecracker
Duration: 3:00

```bash
python3 scripts/test-qnx-fc-blk.py
```

The script writes a Firecracker configuration with one virtio-blk drive and boots `hangar-qnx-pvh.elf`. Expected output:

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

- The shim found the device list.
- QNX startup took over at the IFS entry point.
- `hangar-blk` attached with a working interrupt (`irq_enabled=1`).
- `io-blk` mounted the disk as QNX6.
- The instance reported the identity it was given (`id=fc-virtio-01`).

---

## Run a Fleet and Verify It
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

Each ECU gets its own sparse disk and a host TCP port forwarded to port 8080 in the guest. `verify` connects to each ECU and expects a reply that carries that ECU's own identity, `HANGAR_TCP_OK id=ecu-00N`. The reply travels through `devs-vtnet_mmio.so`. Each ECU becomes one JUnit test case, with `boot`, `blk`, `mount` and `net` properties your CI can display.

Now clone a running ECU a hundred times with Firecracker snapshots:

```bash
python3 fleet/hangar.py snapshot --out /tmp/hangar-snap
python3 fleet/hangar.py restore 100 --snap /tmp/hangar-snap
python3 fleet/hangar.py down
```

```text
100 of 100 QNX microVM clones restored and wrote+read back a unique token; 100 of 100 disk images isolated (own token only); 100 of 100 passed
```

Each clone gets its own copy of the disk. On the clone's QNX console the tool writes a unique token to that clone's QNX6 filesystem, reads it back and unmounts. On the host it then checks that each disk image holds that clone's token and no other's.

---

## Kill a Driver, Keep the ECU
Duration: 4:00

In QNX, drivers are ordinary processes. Try it on a running guest:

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

**Block test.** The first test runs `slay -s KILL hangar-blk` while the QNX6 filesystem is mounted. It relaunches the driver under its security type, restarts `devb-loopback` and remounts. Then it reads back a file written before the fault. QNX never reboots.

**Network test.** The second test kills `io-sock`. A small supervisor script restarts it with `devs-vtnet_mmio.so` and reconfigures `vtnet0`, and host-to-guest TCP works again.

Positive
: Every service in this image runs under its own QNX security type. `bsp/hangar.secpol` is pushed with `secpolpush` at boot and enforced with `on -T`, and the HANGAR drivers run as non-root users. Run `python3 scripts/test-qnx-secpol.py` to see the policy refuse a driver started under the wrong type.

---

## Troubleshooting
Duration: 2:00

| Symptom | What to do |
|---|---|
| `/dev/kvm is not read/write accessible` | Add your user to the `kvm` group and sign in again. On WSL2, run `wsl --shutdown` first. |
| `Unable to start "ksh" (12)` | The guest is out of memory. Give it at least 48 MiB; the fleet default is `--mem 64`. |
| No `HANGAR_READY` line | Rebuild with `make -C bsp/pvh_shim qnx-pvh` after any IFS change, because the shim embeds the IFS at link time. |
| `irq_enabled=0` | Startup did not program the IOAPIC. Look for `[HANGAR-PVH] installed ACPI MADT` or the hypervisor's own MADT in the boot log. |
| `python3 fleet/hangar.py doctor` reports WARN | `doctor` checks KVM, Firecracker, QEMU and the built images. Fix each WARN line in turn. |

---

## Congratulations
Duration: 1:00

You booted QNX 8.0 on a machine with no BIOS, no PCI and possibly no ACPI. You also drove virtio storage and networking from QNX resource managers and an io-sock driver, ran a verified fleet of virtual ECUs, cloned a running QNX instance a hundred times, and restarted drivers without rebooting.

### Where to go next

- Read the [HANGAR architecture guide](https://github.com/saanvikrishna/hanger/blob/v1.0.0/docs/architecture.md) for the driver internals and the full security policy.
- Add your own service to `bsp/microvm.build`, give it a type in `bsp/hangar.secpol`, and check it across the whole fleet with `hangar verify --junit`.
- Explore the QNX documentation on [writing a resource manager](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.resmgr/topic/about.html) and on [security policies](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/security_policies.html).
