id: ivshmem-driver-qnx8-qemu
title: Write a QEMU ivshmem driver for QNX 8.0
summary: Find QEMU's ivshmem PCI device from QNX 8.0, map its BARs, publish /dev/ivshm0 as a resource manager, and prove mmap() with the Linux host.
categories: Getting Started
tags: intermediate
platforms: QEMU
published: 2026-11-29
featured: false
status: published
authors: yayguru
feedback_link: https://github.com/qnx/codelabs/issues

# Write a QEMU ivshmem driver for QNX 8.0

## Overview
Duration: 3:00

This codelab walks you through a PCI resource manager for QEMU's **ivshmem** device (`vendor 1af4`, `device 1110`). You will find the device from QNX 8.0, map its register BAR and its shared-memory BAR, present the region as `/dev/ivshm0`, and prove that a guest `mmap()` is visible to a Linux process on the host.

The working source lives in [github.com/yayguru/qnx-ivshm](https://github.com/yayguru/qnx-ivshm) (MIT). This tutorial is written so you can follow it against that tree, or write the same pieces yourself.

### What you will have at the end

- A QNX 8.0 x86_64 guest in QEMU with `pci-server` and `sshd`.
- A resource manager, `ivshm`, that owns `1af4:1110` and publishes `/dev/ivshm0`.
- A guest client that `mmap()`s that device and writes a magic the host can read in `/dev/shm/ivshm0`.
- A small 100 Hz mailbox demo, and an optional host-side speedometer with a PEER_BAD lamp.

No target board is required. All of this was run on QEMU 10.x with TCG.

### What you'll need

- A Linux host with `qemu-system-x86_64`, `gcc`, `python3`, `ssh`/`scp`, and `make`.
- A licensed QNX SDP 8.0 install (typically `/opt/qnx800`). After `source /opt/qnx800/qnxsdp-env.sh`, both `qcc -Vgcc_ntox86_64` and `mkqnximage` must work.
- Several gigabytes free for the guest image. This tutorial keeps images under `/opt/qnx-work` so the source tree stays small.
- A writable POSIX shm path, usually `/dev/shm`.

You do not need KVM. If `/dev/kvm` is not writable, QEMU uses TCG (`--cpu max`).

### Licence note

Do not publish performance or functional evaluations of QNX-provided RTOS or middleware. Measuring *your* program's late wakeups is fine; do not present them as a QNX-versus-Linux result.

---

## Get the source and run the host tests
Duration: 4:00

```bash
git clone https://github.com/yayguru/qnx-ivshm.git ivshm
cd ivshm
make host-test
```

The last line should be `ok`. This builds and runs the `ivring` unit test (seqlock + CRC-32 of `"123456789"` is `0xCBF43926`) and builds `ivshm-host`. No SDP is required for this step.

If `/opt/qnx-work` exists, artefacts land in `/opt/qnx-work/build`; otherwise in `./.work/build`. You can force a location:

```bash
make host-test QNX_WORK=/tmp/ivshm-work
```

The repository does not contain SDP headers, libraries, images, or license keys.

---

## Cross-compile the QNX programs
Duration: 3:00

```bash
source /opt/qnx800/qnxsdp-env.sh
make qnx
ls ${QNX_WORK:-/opt/qnx-work}/stage
```

You should see `ivshm`, `ivshm-tool`, `cockpit`, and `ivshm-mmap`. `qcc` may warn about `io_funcs.read = ...` pointer types (`void *` versus `iofunc_ocb_t *`); the binaries still link.

---

## Build a QNX 8.0 QEMU image
Duration: 8:00

```bash
source /opt/qnx800/qnxsdp-env.sh
scripts/build-image.sh
```

The script creates `/opt/qnx-work/ssh/id_ed25519` if needed (the key stays on the host, not in the git tree) and runs:

```bash
mkdir -p /opt/qnx-work/image
cd /opt/qnx-work/image
mkqnximage --type=qemu --arch=x86_64 \
    --graphics=no --python=no --perl=no --usb=no \
    --sshd-pregen=yes --ssh-ident=/opt/qnx-work/ssh/id_ed25519.pub \
    --hostname=ivshm --ram=512 --cpu=2 --secpol=no \
    --noprompt --force
```

Check for `/opt/qnx-work/image/output/ifs.bin` and `/opt/qnx-work/image/output/disk-qemu.vmdk`. If you already ran `make qnx`, the script also bakes those binaries into `local/snippets/system_files.custom`. You can still overwrite them later with `scripts/install-guest.sh`.

---

## Boot QEMU with ivshmem-plain
Duration: 5:00

```bash
scripts/run-qemu.sh
scripts/wait-ssh.sh
```

`run-qemu.sh` creates a 16 MiB POSIX object at `/dev/shm/ivshm0`, uses user-mode networking (`hostfwd=tcp:127.0.0.1:2222-:22`), and daemonizes QEMU with the serial log at `/opt/qnx-work/logs/qemu-serial.log`. Do not use `-nographic` together with `-daemonize`.

`wait-ssh.sh` should print `ssh ready after Ns`. In the serial log you should see `Startup complete` and a line like `QNX ivshm 8.0.0 ... x86_64`.

Confirm the PCI device from the guest:

```bash
scripts/ssh.sh pci-tool
```

Look for a function with `vid/did: 1af4/1110` and the name `QEMU Inter-VM shared memory device` (often `B000:D04:F00`; the slot may vary).

---

## Install and start the resource manager
Duration: 6:00

```bash
scripts/install-guest.sh
scripts/ssh.sh 'ivshm > /tmp/ivshm.log 2>&1 &'
sleep 1
scripts/ssh.sh 'cat /tmp/ivshm.log; ivshm-tool info'
```

Expected driver log (addresses may differ):

```text
found ivshmem at 00:04.0
pci_device_read_ba returned 2 regions
  MEM bar_num=0 addr=0xfebd2000 size=256 ...
  MEM bar_num=2 addr=0xfd000000 size=16777216 ...
mapped BAR0/regs ...
mapped shm ...
exported BAR as anonymous shm fd=4 for client mmap()
ivshm ready on /dev/ivshm0 (16777216 bytes of shared memory)
```

Expected `ivshm-tool info`:

```text
ivshmem 1af4:1110 at 00:04.0
IVPosition=0 doorbell=1
shm paddr=0xfd000000 size=16777216
```

(`doorbell=1` here only means BAR0 is mapped, not that MSI-X delivery works.)

What the driver just did:

1. `pci_device_find(0, 0x1af4, 0x1110, PCI_CCODE_ANY)` then `pci_device_attach(..., pci_attachFlags_OWNER)`.
2. `pci_device_read_ba` — BAR0 is the 256-byte register block; the large BAR is the shared memory.
3. `procmgr_ability` (`MEM_PHYS`, `INTERRUPT`, `IO`) and `ThreadCtl(_NTO_TCTL_IO*)`, then `mmap_device_memory`.
4. `resmgr_attach` on `/dev/ivshm0` with `io_read` / `io_write` / `io_devctl` / `io_lseek` / `io_mmap`.
5. `shm_open(SHM_ANON)` + `shm_ctl(SHMCTL_PHYS, paddr, size)` so `_IO_MMAP` can hand that object to `procnto` with `_IO_MMAP_REPLY_FLAGS_SERVER_SHMEM_OBJECT`.

---

## Prove the mapping from both sides
Duration: 5:00

Write a magic with read/write:

```bash
scripts/ssh.sh ivshm-tool hello
python3 - <<'PY'
import os, struct
fd = os.open('/dev/shm/ivshm0', os.O_RDONLY)
print(hex(struct.unpack('<I', os.pread(fd, 4, 0))[0]))
os.close(fd)
PY
```

Expected: the guest prints `wrote magic 0x49565348 at offset 0`; the host prints `0x49565348`.

Now the `mmap()` path:

```bash
scripts/ssh.sh 'ivshm-mmap /dev/ivshm0 write; ivshm-mmap /dev/ivshm0 read'
python3 - <<'PY'
import os, mmap, struct
fd = os.open('/dev/shm/ivshm0', os.O_RDONLY)
m = mmap.mmap(fd, 16 * 1024 * 1024, access=mmap.ACCESS_READ)
print(hex(struct.unpack_from('<I', m, 0x3000)[0]))
m.close(); os.close(fd)
PY
```

Expected: the guest prints `mmap ok` and `read magic=0x4d4d4150 (ok)`; the host prints `0x4d4d4150`.

A late-found bug worth remembering: the `_IO_MMAP` reply must live in the resource manager's message buffer (`msg`), not in a C stack local. `_RESMGR_PTR` is realized after the handler returns.

---

## Run the 100 Hz mailbox demo
Duration: 4:00

Layout (each side writes only its own fields):

| Offset | Writer | Contents |
| --- | --- | --- |
| 0x0000 | QNX | magic `IVSH` |
| 0x0004 | Linux host | magic `HOST` |
| 0x1000 | QNX | `ivshm_vehicle` (tick, speed, rpm, telltales) |
| 0x2000 | Linux host | `ivshm_cmd` |

```bash
scripts/run-demo.sh 6
```

This starts `ivshm` if needed, runs `ivshm-host --wait-magic --seconds 6` on the host, and `cockpit /dev/ivshm0 6` in the guest. Expect the guest to report `peer_ok=1 host_seen=1` and a `ticks=` value around 600.

The `missed=` count is this publisher's own late wakeups under TCG, not a measurement of the QNX RTOS — do not publish it as one.

---

## Optional: host speedometer and PEER_BAD
Duration: 4:00

```bash
scripts/run-web.sh
```

Open `http://127.0.0.1:8787` on the same machine (the server binds loopback only). In another terminal:

```bash
scripts/ssh.sh 'cockpit /dev/ivshm0 15'
```

The needle should move. Click **Host heartbeat** off; the PEER_BAD lamp should come on within a fraction of a second. The guest sets telltale bit `0x80` when the host mailbox carries `IVSHM_INJ_STOP` (or when a previously seen host goes silent for 25 ticks). Click the control back on to clear it.

API, if you want numbers without a browser:

```bash
curl -sS http://127.0.0.1:8787/api/state
curl -sS -X POST http://127.0.0.1:8787/api/inject \
    -H 'content-type: application/json' -d '{"mode":"stop"}'
```

---

## Optional: ivshmem-doorbell, and a known limitation
Duration: 4:00

```bash
scripts/stop-qemu.sh
MODE=doorbell scripts/run-qemu.sh
scripts/wait-ssh.sh
scripts/install-guest.sh
scripts/ssh.sh 'ivshm > /tmp/ivshm.log 2>&1 &'
sleep 1
scripts/ssh.sh 'cat /tmp/ivshm.log; ivshm-tool irq'
python3 host/ivshmem-server.py ring \
    --socket /opt/qnx-work/logs/ivshmem.sock --peer 0 --vector 0
scripts/ssh.sh 'ivshm-tool irq-wait'
```

On the machine used to write this codelab, MSI-X *enable* and `InterruptAttachEvent` succeeded, and the host ring client completed, but `irq-wait` reported `no pulse in 5s`. Shared memory and `mmap()` still worked. Treat polling as the supported notification mode unless you have verified pulses yourself (for example on KVM). Debian's QEMU packages do not ship `ivshmem-server`; the project tree includes `host/ivshmem-server.py`.

The mkqnximage PCI server looks for capability modules under `/proc/boot`, not `/lib/dll/pci`. The driver sets `PCI_CAP_MODULE_DIR=/proc/boot` when it finds `pci_cap-0x11.so` there. Without that, `pci_device_read_cap` returns `PCI_ERR_NO_MODULE` (420).

---

## Stop and next steps
Duration: 1:00

```bash
scripts/stop-qemu.sh
```

That also stops a doorbell server or web process started with the scripts in the repository.

You now have a QNX 8.0 resource manager that talks to a QEMU PCI device, a proven `mmap()` path into the same pages the host sees, and a documented limitation around doorbell/MSI-X under TCG. The full sources, verification notes, and licence are at [github.com/yayguru/qnx-ivshm](https://github.com/yayguru/qnx-ivshm).
