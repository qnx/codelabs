id: qnx-virtio-crypto-driver
title: Build, read and crash an interrupt-driven virtio driver on QNX OS 8.0
summary: Build, run and read a real QNX 8.0 device driver for QEMU's virtio-crypto device: libpci, DMA memory, a virtqueue, an interrupt thread, a resource manager, least privilege and crash recovery.
categories: Drivers & Hardware
tags: intermediate
platforms: QEMU, Windows, Linux
published: 2026-12-11
status: published
authors: flip18731
feedback_link: https://github.com/qnx/codelabs/issues


# Build, read and crash an interrupt-driven virtio driver on QNX OS 8.0

## Overview
Duration: 2:00

In this codelab you build and run `devc-vcrypto`, a QNX OS 8.0 device driver for the
virtio-crypto device that QEMU emulates, so you need no special hardware. Then you read the
driver step by step, in the order a driver needs its pieces, and check each piece on the
running system. You also write a small client and extend the driver yourself. At the end you kill the driver in the middle of a request and watch the
application keep going.

### What you'll learn
* How a QNX driver finds and owns a PCI device with `libpci`
* How to get DMA memory with `mmap(MAP_PHYS)` and `mem_offset64()`
* How a split virtqueue works, and which memory barriers it needs
* How to handle interrupts in an interrupt service thread with `InterruptAttachThread()` / `InterruptWait()`,
  with MSI-X vectors from the PCI server or with the interrupt line
* How to publish a `/dev` node as a resource manager with per-client state
* How to extend the driver and prove that it cleans up after a client that was killed
* How priority inheritance through message passing looks in a driver
* How to drop privileges with `procmgr_ability()`
* How to make a driver restartable and test it by crashing it
* How to watch a driver while it works, and how to put it behind QNX's `/dev/crypto` so that
  stock OpenSSL uses it

### What you'll need
* QNX Software Development Platform 8.0 with a free non-commercial licence. See
  [https://www.qnx.com/getqnx](https://www.qnx.com/getqnx).
* QEMU 7 or newer with the `virtio-crypto-pci` device (part of the standard QEMU build).
* A host with a bash shell: Linux, or Windows with Git Bash.
* An ssh key pair (`ssh-keygen -t ed25519`).
* About 110 minutes.

### How this codelab was tested

| | |
|---|---|
| QNX | QNX SDP 8.0, target QNX OS 8.0.0 x86_64 (`uname -a`: `QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64`) |
| Target | QEMU 11.1.0, `qemu-system-x86_64`, TCG, 2 CPUs, 1 GB |
| Host | Windows 11 with Git Bash and PowerShell |
| Toolchain | `qcc -Vgcc_ntox86_64` from the SDP, GNU make from the SDP |

Except for the later additions named below, every command in this codelab was run from scratch
on that setup on 11 Dec 2026, and every
"expected output" block is copied from a run. The driver got MSI-X support on 14 Dec 2026.
The build output, the status page and the log in "Start the driver", the MSI-X part of the
interrupt step, and the steps "Watch the driver while it works" and "Put the device behind
/dev/crypto" are from that day, from a second QNX 8.0.0 x86_64 image under the same QEMU
settings. The step "Your turn" was added and run on 15 Dec 2026 under QEMU 11.1.0 with 256 MB of
memory. The other blocks are from 11 Dec. Process ids, times and counters will differ
on your machine. The Linux commands are given for completeness; I did not run them.

---

## Get the code and set up the shell
Duration: 5:00

Clone the repository:

```bash
git clone https://github.com/flip18731/qnx-virtio-crypto.git
cd qnx-virtio-crypto
```

The helper scripts find the SDP and the target through a few variables, with these defaults
(see `scripts/env.sh`):

| Variable | Default | Meaning |
|---|---|---|
| `QNX_SDP` | `~/qnx800` | where QNX SDP 8.0 is installed |
| `QNX_SSH_HOST`, `QNX_SSH_PORT` | `127.0.0.1`, `2222` | the target's ssh, forwarded by QEMU |
| `QNX_SSH_KEY` | `~/.ssh/id_ed25519` | your private key; its public half goes into the image |
| `TARGET_DIR` | `/tmp/vc` | where the binaries go on the target |

If your SDP is somewhere else, set it once per shell:

```bash
export QNX_SDP=/path/to/qnx800
```

On Linux, `scripts/env.sh` sources `qnxsdp-env.sh` for you. On Windows in Git Bash it sets
`QNX_HOST`, `QNX_TARGET` and `PATH` itself, because `qnxsdp-env.sh` assumes a Linux host.

> aside negative
>
> On Windows, use Git Bash's `ssh` and `scp` (`/usr/bin/ssh`). The scripts do this
> automatically. Windows OpenSSH on ARM64 fails against the QNX sshd with `Corrupted MAC on input`.

---

## Build a QNX 8.0 image and boot it with a virtio-crypto device
Duration: 10:00

### Build the image

`mkqnximage` builds a ready-to-boot QEMU image. It already contains everything this codelab
uses on the target: `pci-server`, `pci-tool`, `slog2info`, QNX's crypto library `libqcrypto`
and its OpenSSL plugin.

First load the SDP environment into your shell, so that `mkqnximage` and `qcc` are found.
Linux: `source ~/qnx800/qnxsdp-env.sh`. Windows, in Git Bash from the repository:
`source scripts/env.sh`.

```bash
mkdir -p ~/qnx-image && cd ~/qnx-image
mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/.ssh/id_ed25519.pub
cd -
```

Expected output (end):

```
Generating ifs . . .
Building boot partition . . .
Building disk . . .
Target type: qemu
Architecture: x86_64
```

The image is in `~/qnx-image/output` (`ifs.bin`, `disk-qemu.vmdk`).

> aside negative
>
> The test host for this codelab is a Windows-on-ARM laptop, where the bash that ships with the
> SDP does not run `mkqnximage` under x64 emulation. A copy of `mkqnximage` was run with Git Bash
> instead. On a
> regular x86_64 Linux or Windows host, run `mkqnximage` as shown in its
> [documentation](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/m/mkqnximage.html).

### Boot it with a virtio-crypto device

The important part is two extra QEMU arguments: a crypto backend inside QEMU, and the
virtio-crypto PCI device that exposes it to the guest.

```
-object cryptodev-backend-builtin,id=cryp0
-device virtio-crypto-pci,cryptodev=cryp0
```

The repository has a start script that adds them, plus networking with ssh forwarded to
port 2222.

Windows (PowerShell), waits until QNX has booted:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\start-qemu.ps1 -Image $HOME\qnx-image
```

If QEMU is not in `C:\Program Files\qemu`, add `-Qemu <path to qemu-system-x86_64.exe>`.

Expected output:

```
QNX booted after 5 s (QEMU pid 30916)
```

Linux (foreground with the serial console; use a second terminal for the next steps):

```bash
scripts/start-qemu.sh ~/qnx-image
```

### Find the device

Log in and look for the device. Virtio's PCI vendor id is `1af4`. Virtio 1.x devices use
device id `0x1040 + type`, and crypto is type 20, so the device id is `1054`:

```bash
ssh -p 2222 root@127.0.0.1
```

```
# uname -a
QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
# pci-tool -v | grep -i -B1 -A2 1054
B000:D05:F00 @ idx 7
	vid/did: 1af4/1054
		Red Hat, Inc., Virtio 1.0 crypto
	class/subclass/reg: 00/ff/00
```

**Checkpoint:** `uname` reports `8.0.0` and the device is listed.

---

## Build the driver and copy it to the target
Duration: 5:00

In the repository on the host:

```bash
scripts/dev.sh build
scripts/dev.sh deploy
```

`build` runs `make`, which calls `qcc` for each program. Expected output (compiler flags
shortened to `...`):

```
mkdir -p build/x86_64
qcc -Vgcc_ntox86_64 ...  -o build/x86_64/devc-vcrypto driver/main.c driver/vcrypto_hw.c driver/virtio_pci.c driver/startup_test.c -lpci -lslog2
qcc -Vgcc_ntox86_64 ...  -o build/x86_64/vctest tools/vctest.c -lcrypto
qcc -Vgcc_ntox86_64 ...   -shared -fPIC -o build/x86_64/qcrypto-vcrypto.so plugin/qcrypto_vcrypto.c -Wl,--whole-archive -lqcrypto_pluginS -Wl,--no-whole-archive -lqcrypto
qcc -Vgcc_ntox86_64 ...  -o build/x86_64/vcdemo tools/vcdemo.c -lqcrypto
qcc -Vgcc_ntox86_64 ...  -Iinclude -o build/x86_64/vcadv tests/adv.c -lcrypto
qcc -Vgcc_ntox86_64 ...  -Iinclude -o build/x86_64/vccombo tests/combo.c -lcrypto
qcc -Vgcc_ntox86_64 ...  -Iinclude -o build/x86_64/vcfuzz tests/fuzz.c -lcrypto
qcc -Vgcc_ntox86_64 ...  -o build/x86_64/vcota tools/vcota.c tools/vcota2.c -lqcrypto -lcrypto
qcc -Vgcc_ntox86_64 ...  -Iinclude -o build/x86_64/vcguard tools/vcguard.c -lm
qcc -Vgcc_ntox86_64 ...  -Iinclude -o build/x86_64/vcabuse tests/abuse.c
qcc -Vgcc_ntox86_64 ...  -Iinclude -o build/x86_64/vcbench tests/bench.c
qcc -Vgcc_ntox86_64 ...  -o build/x86_64/vcsecoc tools/vcsecoc.c -lqcrypto -lcrypto -lsocket
qcc -Vgcc_ntox86_64 ...  -shared -fPIC -o build/x86_64/devcrypto-vcrypto.so plugin/devcrypto_vcrypto.c
qcc -Vgcc_ntox86_64 ...  -Iinclude -o build/x86_64/vcdevcr tests/devcr.c -ldevcr-ioctl -lcrypto
qcc -Vgcc_ntox86_64 ...  -Iinclude -o build/x86_64/vctop tools/vctop.c
```

The flags are `-O2 -Wall -Wextra -Wshadow -Werror=implicit-function-declaration
-fstack-protector-strong`, and the build has no warnings. `deploy` prints nothing when it
works; it copies the fifteen programs and plugins, a `qcrypto.conf` and a small supervisor
script to `/tmp/vc` on the target:

```
# ls /tmp/vc
devc-vcrypto
devcrypto-vcrypto.so
qcrypto-vcrypto.so
qcrypto.conf
vcabuse
vcadv
vcbench
vccombo
vcdemo
vcdevcr
vcfuzz
vcguard
vcota
vcrypto-supervise.sh
vcsecoc
vctest
vctop
```

You will use nine of them: `devc-vcrypto` (the driver), `vctest` (known-answer tests and a
cross-check against OpenSSL), `vcdemo` (an ordinary qcrypto application), `vcadv`,
`vccombo` and `vcfuzz` (hostile clients), `vctop` (the live view), and
`devcrypto-vcrypto.so` with its test `vcdevcr` (the device behind `/dev/crypto`). `/tmp` is in RAM on this image: after a reboot, deploy again.

---

## Start the driver and read its status page
Duration: 5:00

On the target:

```
# cd /tmp/vc
# ./devc-vcrypto -U 100:100 -G 101
# cat /dev/vcrypto
devc-vcrypto: virtio-crypto driver for QNX OS 8.0
pci            : B0:D5:F0 (1af4:1054) irq 260 (MSI-X, 2 vectors, interrupt service thread)
device status  : ready
services       : 0x7 (cipher)
cipher algos   : aes-cbc 
max key / req  : 64 bytes / 65536 bytes (device: 1048576)
sessions open  : 0
requests       : 0
bytes          : 0
errors         : 0
interrupts     : 256
completions    : 2 at once, 254 woken by interrupt, 0 by the lost-interrupt watchdog, 0 by spin (-s)
clients        : 1 tracked, 0 limited by a monitor, 0 under a learned quota, 0 untracked opens
monitor        : none, model version >= 0
uptime         : 1 s
startup AES-CBC: disabled (0 requests, 0 bytes)
```

The driver daemonizes. `-U 100:100` makes it drop from root to uid 100 after start-up, and
`-G 101` names a uid that may read client statistics (not needed here). `./devc-vcrypto -h`
prints all options (after an "illegal option -- h" line).

The status page already tells you a lot:
* the device found on PCI bus 0, device 5, and how it interrupts: two MSI-X vectors here
  (`-I intx` makes the driver use the interrupt line instead, as `irq 10 (interrupt service thread)`);
* the algorithms the device offers: QEMU's builtin backend offers AES-CBC only;
* how each completion was found. Even before you ran anything there are 256: at start-up
  the driver cleans up device sessions a crashed predecessor might have left (you will see
  why later).

The driver also logs to `slog2`:

```
# slog2info | grep -i vcrypto | tail -5
Dec 14 16:40:18.034          devc_vcrypto.40656917              vcrypto      0  virtio-crypto at B0:D5:F0
Dec 14 16:40:18.036          devc_vcrypto.40656917              vcrypto      0  MSI-X: 2 vectors, IRQ 260 for the virtqueues, IRQ 259 for configuration changes
Dec 14 16:40:18.037          devc_vcrypto.40656917              vcrypto      0  status=1 dataqueues=1 services=0x7 cipher_algos=0x0:8 maxkey=64
Dec 14 16:40:18.040          devc_vcrypto.40656917              vcrypto      0  attached to IRQ 260 (MSI-X, 2 vectors, interrupt service thread)
Dec 14 16:40:18.130          devc_vcrypto.40656917              vcrypto      0  ready: /dev/vcrypto (mode 660, uid 100, gid 100)
```

Check that the device works, with the NIST SP 800-38A test vectors and 75 random requests
compared with OpenSSL:

```
# ./vctest kat
[SKIP] F.1.1 ECB-AES128  algorithm not offered by this device
[PASS] F.2.1 CBC-AES128  encrypt ok, decrypt ok
[PASS] F.2.5 CBC-AES256  encrypt ok, decrypt ok
[SKIP] F.5.1 CTR-AES128  algorithm not offered by this device
KAT: 0 failed
# ./vctest cross 25 | tail -4
[PASS] aes-256-cbc  25/25 random requests: device == OpenSSL, decrypt(encrypt(x)) == x
[SKIP] aes-128-ctr  not offered by the device
[SKIP] aes-256-ctr  not offered by the device
cross-check: 0/75 requests failed
```

**Checkpoint:** `device status : ready` and `KAT: 0 failed`.

Now that it works, the next steps show how each part of it is built. The excerpts are from
the repository, shortened where marked with `…`.

---

## Find and own the device with libpci
Duration: 5:00

**Goal:** exclusive ownership of the device through `pci-server`.

```c
/* driver/virtio_pci.c, virtio_pci_find() */
vp->bdf = pci_device_find(idx, VIRTIO_VENDOR, did, PCI_CCODE_ANY);
…
vp->hdl = pci_device_attach(vp->bdf, pci_attachFlags_EXCLUSIVE_OWNER, &err);
if (vp->hdl == NULL) {
    log_err("pci_device_attach failed: %s", pci_strerror(err));
    …
```

`EXCLUSIVE_OWNER` makes a second driver instance fail cleanly instead of sharing the device.
Try it while the driver runs (`-d` keeps it in the foreground, `-v` logs to the terminal):

```
# ./devc-vcrypto -d -v; echo exit $?
devc-vcrypto: error: pci_device_attach failed: Device Has Already Been Exclusively Attached [(PCI_ERR_ATTACH_EXCLUSIVE)]
devc-vcrypto: error: cannot initialise virtio-crypto device #0: Resource busy
exit 1
```

### Map the BARs and find the virtio structures

A modern virtio PCI device has no fixed register layout. It lists its register blocks as
*vendor capabilities* in PCI configuration space (virtio specification, section 4.1.4):
common config, notify, ISR status and device config. Each points into a BAR.

```c
/* map every memory BAR (shortened) */
pci_device_read_ba(vp->hdl, &nba, ba, pci_reqType_e_UNSPECIFIED);
…
if (pci_device_map_as(vp->hdl, &ba[i], &xl) != PCI_ERR_OK) { … }
void *va = mmap_device_memory(NULL, xl.size, PROT_READ | PROT_WRITE | PROT_NOCACHE, 0, xl.addr);

/* walk the capability list */
pci_device_cfg_rd8(vp->bdf, PCI_CAP_PTR, &ptr);
ptr &= 0xfcu;                               /* the low two bits are reserved */
int guard = 48;
while (ptr != 0 && guard-- > 0) {
    pci_device_cfg_rd8(vp->bdf, ptr, &id);
    pci_device_cfg_rd8(vp->bdf, ptr + 1, &next);
    if (id == PCI_CAPID_VNDR) {
        pci_device_cfg_rd8(vp->bdf, ptr + 3, &cfg_type);
        pci_device_cfg_rd8(vp->bdf, ptr + 4, &bar);
        pci_device_cfg_rd32(vp->bdf, ptr + 8, &off);
        pci_device_cfg_rd32(vp->bdf, ptr + 12, &len);
        uint8_t *base = (bar < 6) ? vp->bar_va[bar] : NULL;
        if (base != NULL && (uint64_t)off + len <= vp->bar_size[bar]) {
            switch (cfg_type) {
            case VIRTIO_PCI_CAP_COMMON_CFG: … vp->common = (void *)(base + off); break;
            …
```

Two details matter:
* The `guard` counter stops a malformed, looping capability list.
* `off + len` is checked against the BAR size before it is used. The device is not trusted
  to describe itself correctly.

Finally, turn on memory decoding and bus mastering, which lets the device do DMA:

```c
pci_device_read_cmd(vp->bdf, &cmd);
cmd = (pci_cmd_t)((cmd | PCI_CMD_MEM | PCI_CMD_BUSMASTER) & ~PCI_CMD_INTX_DIS);
pci_device_write_cmd(vp->hdl, cmd, NULL);
```

Bus mastering must be turned **off** again on shutdown, before the memory it points to is
freed (`virtio_pci_release()`). Link with `-lpci`.

---

## Get DMA memory and drive a virtqueue
Duration: 10:00

### Physically contiguous memory

**Goal:** memory the device can read and write, and its physical address.

```c
/* driver/virtio_pci.c, dma_alloc() */
/* MAP_PHYS|MAP_ANON gives physically contiguous RAM (needs PROCMGR_AID_MEM_PHYS) */
#if defined(__x86_64__)
    const int prot = PROT_READ | PROT_WRITE;                   /* PCI DMA is cache-coherent on x86 */
#else
    const int prot = PROT_READ | PROT_WRITE | PROT_NOCACHE;    /* no snooping guarantee: uncached */
#endif
    void *va = mmap(NULL, size, prot, MAP_PHYS | MAP_ANON | MAP_SHARED, NOFD, 0);
    …
    off64_t pa;
    size_t contig = 0;
    if (mem_offset64(va, NOFD, size, &pa, &contig) == -1 || contig < size) { … }
```

`mem_offset64()` returns the physical address the device needs. Check `contig`: if it is
smaller than the size, the buffer is not contiguous and the device would write past it.

### A split virtqueue

A split virtqueue is three arrays shared with the device: descriptors, the *available* ring
(driver to device) and the *used* ring (device to driver). By default this driver keeps one
request in flight per queue, so a descriptor chain always starts at descriptor 0 (with `-q`
it keeps several, each in its own range of descriptors; see Next steps):

```c
/* driver/virtio_pci.c, vq_submit() */
for (unsigned i = 0; i < nsegs; i++) {
    struct vring_desc *d = &vq->desc[i];
    d->addr  = segs[i].pa;
    d->len   = segs[i].len;
    d->flags = (uint16_t)((segs[i].device_writes ? VRING_DESC_F_WRITE : 0) |
                          (i + 1 < nsegs ? VRING_DESC_F_NEXT : 0));
    d->next  = (uint16_t)(i + 1 < nsegs ? i + 1 : 0);
}
vq->avail_ring[vq->avail_shadow % vq->size] = 0;   /* head descriptor */
vio_wmb();                                         /* descriptors before avail idx */
vq->avail_shadow++;
*vq->avail_idx = vq->avail_shadow;

/* vq_kick() */
vio_mb();                                          /* avail idx visible before the doorbell */
…  *vq->notify = vq->index;

/* vq_poll_used() */
if (*vq->used_idx == vq->last_used) { … }          /* not done yet */
vio_rmb();                                         /* used idx before used ring / data */
```

The device is not trusted either. `used_ok()` in `driver/vcrypto_hw.c` checks every used
element before the result is used: it must name descriptor 0 (the head of the only chain in
flight) and may not claim more bytes than the chain's device-writable buffers hold. Anything
else marks the device broken, and the driver exits so that a fresh instance resets it.

The barriers are what make this work on Arm. `driver/virtio.h` defines them as compiler
barriers plus `mfence` on x86, and as `dmb oshst` / `dmb oshld` / `dsb sy` on AArch64. The
other observer is a bus master, so the barriers must reach the outer-shareable domain.

> aside positive
>
> Every request in this driver is a chain of a few descriptors: a request header, the IV and
> input data (device reads), and the output and a status byte (device writes). The data goes
> through one DMA bounce buffer, which the driver wipes after every request because it held
> keys and plaintext.

---

## Handle interrupts in a thread
Duration: 8:00

**Goal:** sleep until the device is done, instead of polling.

QNX lets an ordinary thread wait for an interrupt, so no driver code runs in kernel ISR
context. The QNX 8.0 programmer's guide prefers an *interrupt service thread*: the thread
attaches itself with `InterruptAttachThread()` and then blocks only in `InterruptWait()`:

```c
/* driver/vcrypto_hw.c, irq_thread(): runs at SCHED_FIFO priority 63 (-P) */
int id = InterruptAttachThread(dev->vp.irq, 0);   /* this thread becomes the IST */
if (id == -1) { … InterruptAttachEvent() as a fallback … }
…
for (;;) {
    if (InterruptWait(0, NULL) == -1) { … }     /* the kernel has masked the interrupt */
    pthread_mutex_lock(&dev->lock);
    …
    uint32_t isr;
    if (dev->vp.nvec) {                         /* MSI-X: a message, no line to lower */
        InterruptUnmask(dev->vp.irq, dev->irq_id);
        isr = 1u;
    } else {                                    /* the interrupt line (INTx) */
        isr = virtio_isr_ack(&dev->vp);         /* reading the ISR status clears the line */
        InterruptUnmask(dev->vp.irq, dev->irq_id);
        isr |= virtio_isr_ack(&dev->vp);        /* once more: see the box below */
        …
    }
    if (isr & 1u) {
        dev->irq_count++;
        pthread_cond_broadcast(&dev->cond);     /* wake the requester */
    }
    …
```

The requester (`submit_and_wait()`) kicks the queue and sleeps on the condition variable. Its
timeout is only a 100 ms watchdog against a lost interrupt. The driver counts how each
completion was found, so you can check that interrupts really do the work. After the tests
of the previous step:

```
# cat /dev/vcrypto | grep -e interrupts -e completions
interrupts     : 714
completions    : 15 at once, 703 woken by interrupt, 0 by the lost-interrupt watchdog, 0 by spin (-s)
```

"At once" means QEMU had already completed the request while the driver rang the doorbell.

### Which interrupt: MSI-X or the line

A PCI device can interrupt in two ways. The old one is a shared *line* (INTx): the driver
reads the device's ISR status register to lower it. The newer one is MSI-X: the device sends
a message, every purpose can have its own vector, and there is nothing to lower. On QNX the
PCI server hands out the vectors through a capability module of `libpci`. The driver asks
for two, one for configuration changes and one for the virtqueues:

```c
/* driver/virtio_pci.c, virtio_pci_msix_on(), shortened */
unsigned want = have >= 2 ? 2 : 1;
for (uint_t e = want; e < have; e++) (void)cap_msix_set_irq_entry(vp->hdl, cap, e, -1);
pci_err_t r = pci_device_cfg_cap_enable(vp->hdl, pci_reqType_e_MANDATORY, cap);
pci_irq_t irqs[2] = { -1, -1 };
int_t n = 2;
if (r == PCI_ERR_OK) r = pci_device_read_irq(vp->hdl, &n, irqs);    /* in table entry order */
if (r != PCI_ERR_OK || n != (int_t)want) {
    …                                           /* say why, and use the line */
    virtio_pci_msix_off(vp);
    return EIO;
}
```

Then it writes the two table entry numbers into the virtio configuration and **reads them
back**: a device that cannot route a vector answers `0xffff`
(`VIRTIO_MSI_NO_VECTOR`). In that case the driver resets the device and starts again on the
line. With two vectors the thread that wakes requesters is never woken for anything else; a
second thread at priority 10 handles configuration changes.

```
# pidin -p devc-vcrypto -f aNbhp
     pid name               tid thread name          prio
40656917 devc-vcrypto         1 1                     10r
40656917 devc-vcrypto         2 vcrypto-irq           63f
40656917 devc-vcrypto         3 vcrypto-cfg           10f
40656917 devc-vcrypto         4 vcrypto-signal        10r
```

You can try the other path without changing QEMU: `-I intx` makes the driver leave MSI-X alone.

```
# slay devc-vcrypto
# ./devc-vcrypto -I intx -U 100:100 -G 101
# grep ' irq ' /dev/vcrypto
pci            : B0:D5:F0 (1af4:1054) irq 10 (interrupt service thread)
# ./vctest kat | tail -1
KAT: 0 failed
# slay devc-vcrypto
# ./devc-vcrypto -U 100:100 -G 101
# grep ' irq ' /dev/vcrypto
pci            : B0:D5:F0 (1af4:1054) irq 260 (MSI-X, 2 vectors, interrupt service thread)
```

The repository tests the fallbacks with injected faults (no vectors, a refused vector,
completions on the wrong vector): see
[docs/MSIX.md](https://github.com/flip18731/qnx-virtio-crypto/blob/main/docs/MSIX.md).

> aside negative
>
> **A bug this driver really had.** The first version read the ISR status once, before
> `InterruptUnmask()`. Under load, a request sometimes completed in the short gap between the
> read and the unmask. The device raised the line while it was masked, the edge was lost, and
> the line stayed high, so no interrupt ever arrived again: every later completion was found
> by the 100 ms watchdog. The status page made this visible, because it counts completions
> by the way they were found. Reading the ISR status once more after the unmask fixed it.

Three rules for this thread:
* **Attach the interrupt before dropping privileges.** `InterruptAttachThread()` needs the
  `interrupt` ability, and the attach must come from the thread that waits. The driver waits
  until the thread reports the attach before it calls `procmgr_ability()`.
* **Never spin on an `InterruptWait()` error at FIFO priority.** The driver stops the thread
  and falls back to polling every millisecond.
* **Choose its priority on purpose (`-P`).** The default is 63, the highest priority an
  unprivileged process can use, so no application thread can delay the wake-up. The thread does
  very little per interrupt, which is what makes such a high priority acceptable.

> aside positive
>
> The QNX 8.0 programmer's guide calls an interrupt service thread (`InterruptAttachThread()`)
> the preferred method, and attaching an event (`InterruptAttachEvent()`) the alternative; see
> [Handling the interrupt: thread or event?](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.prog/topic/inthandler_Thread_or_Event.html).
> The driver uses the thread and keeps the event only as a fallback.
> `cat /dev/vcrypto` says which one is active on its `irq` line, for example
> `irq 260 (MSI-X, 2 vectors, interrupt service thread)`.

---

## Publish /dev/vcrypto as a resource manager
Duration: 10:00

**Goal:** clients use `open()`, `read()` and `devctl()` on a path, and the driver knows which
client is which.

```c
/* driver/main.c, main() (shortened) */
dispatch_t *dpp = dispatch_create_channel(-1, DISPATCH_FLAG_NOLOCK);
rattr.nparts_max = 4;
rattr.msg_max_size = sizeof(io_devctl_t) + sizeof(vcrypto_cipher_hdr_t) + VCRYPTO_MAX_IV + VCRYPTO_MAX_DATA + 64;
iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cfuncs, _RESMGR_IO_NFUNCS, &ifuncs);
ifuncs.read = io_read;
ifuncs.write = io_write;
ifuncs.devctl = io_devctl;
cfuncs.open = io_open;
iofunc_attr_init(&attr, S_IFCHR | mode, NULL, NULL);
attr.mount = &mountpoint;                 /* brings in our own OCB allocator */
resmgr_attach(dpp, &rattr, path, _FTYPE_ANY, 0, &cfuncs, &ifuncs, &attr);
…
for (;;) { if (dispatch_block(ctp) == NULL) continue; dispatch_handler(ctp); }
```

`read()` serves the status page you saw. Cipher work goes through `devctl()`.

### Per-client state in a custom OCB

The OCB (open control block) is the driver's state for one open descriptor. When a client
process dies, QNX closes its descriptors, so `ocb_free()` is the one place where a crashed
client's device sessions are cleaned up:

```c
static iofunc_funcs_t ocb_funcs = { .nfuncs = _IOFUNC_NFUNCS, .ocb_calloc = ocb_calloc, .ocb_free = ocb_free };
static iofunc_mount_t mountpoint = { .funcs = &ocb_funcs };

static void ocb_free(IOFUNC_OCB_T *o)
{
    vc_ocb_t *ocb = (vc_ocb_t *)o;
    for (unsigned i = 0; i < ocb->nsess; i++) {
        vcrypto_hw_destroy_session(&g_dev, ocb->sid[i]);
    }
    …
```

### Validate every message before touching it

Clients are untrusted. `devctl_checked()` has two QNX-specific checks:

```c
/* Our requests are never part of a combine message: the devctl must start
   at the beginning of the receive buffer, so the bounds below and the
   in-place reply both stay inside it. */
if (ctp->offset != 0) return EINVAL;
…
/* data sent to us must have arrived completely in the receive buffer (msg_max_size) */
if ((get_device_direction(msg->i.dcmd) & DEVDIR_TO) &&
    sizeof(msg->i) + inlen > (size_t)ctp->info.msglen) {
    return EMSGSIZE;
}
```

The first check fixed a real bug in this driver: a client can combine `lseek` and `devctl`
into one message, and then the devctl payload is not where the handler expects it. The
regression test sends exactly that:

```
# ./vccombo 16
combo: 16 lseek parts (256 bytes) + devctl, total msg 328 bytes, len 16 -> MsgSendv=-1 errno=22(Invalid argument) ret_val=0 status=-77 nbytes=0
  after: INFO rc=0
[PASS] combine message with 16 parts rejected, driver alive
```

### Scatter/gather and priority inheritance

The client sends header, IV and data as one `devctlv()` straight from its own buffers. The
driver works on the data in its receive buffer and answers with `MsgReplyv()` and three IOVs.
Neither side marshals the data into an extra buffer.

The dispatch thread receives each message **at the sender's priority**: QNX message passing
gives the driver priority inheritance for free. The driver records the priority each
client's request ran at, and `vcadv prio` checks it with a client at 30 and one at 7:

```
# ./vcadv prio
[PASS] P1 client at priority 30: measured driver thread priority 30: requests ok=y, sent at 30, driver thread ran at 30
[PASS] P2 client at priority 7: measured driver thread priority 7: requests ok=y, sent at 7, driver thread ran at 7
summary: 2 pass, 0 fail
```

---

## Your turn: kill a client and count what it left behind
Duration: 10:00

**Goal:** write a client that dies without cleaning up, and extend the driver so that its
status page shows what it cleaned up for that client.

### Write the client

On the host, create `tools/vccrash.c` in the repository. It opens three device sessions and then
kills itself, so none of its own clean-up code can run:

```c
#include <devctl.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include "../include/vcrypto.h"

int main(void)
{
    int fd = open("/dev/vcrypto", O_RDWR);
    if (fd == -1) { perror("/dev/vcrypto"); return 1; }
    for (int i = 1; i <= 3; i++) {
        vcrypto_session_t s = { .algo = VCRYPTO_CIPHER_AES_CBC, .op = VCRYPTO_OP_ENCRYPT, .keylen = 16 };
        int rc = devctl(fd, DCMD_VCRYPTO_SESSION_CREATE, &s, sizeof(s), NULL);
        printf("session %d: %s\n", i, strerror(rc));
    }
    fflush(stdout);
    raise(SIGKILL);
}
```

The key is all zeros, which is fine for a test that never encrypts anything. `devctl()` returns
the error number itself; it does not set `errno`.

### Extend the driver

The driver destroys these sessions in `ocb_free()`, but its status page does not say so. Add a
counter in `driver/main.c`. Lines with a `+` are new, and the line with a `-` is replaced:

```diff
+static unsigned g_reclaimed;        /* sessions freed because their client went away */
+
 static void ocb_free(IOFUNC_OCB_T *o)
 {
…
     if (ocb->nsess) {
+        g_reclaimed += ocb->nsess;
         log_info("client closed: destroyed %u session(s)", ocb->nsess);
     }
```

and, further down in `status_text()`, a line for it:

```diff
         "sessions open  : %u\n"
+        "reclaimed      : %u\n"
         "requests       : %llu\n"
…
-        g_dev.sessions_open, (unsigned long long)g_dev.requests,
+        g_dev.sessions_open, g_reclaimed, (unsigned long long)g_dev.requests,
```

The counter needs no lock: one thread runs the dispatch loop, so `ocb_free()` and the `read()`
that builds the status page never run at the same time.

### Build and try it

On the host, in the repository. `deploy` stops the running driver before it copies the new one:

```bash
scripts/dev.sh build
. scripts/env.sh
qcc -Vgcc_ntox86_64 -O2 -Wall -Wextra -D_QNX_SOURCE -o build/x86_64/vccrash tools/vccrash.c
scripts/dev.sh deploy
```

Before you run it: how many sessions will be open after the client died, and what will the new
line say? Then check on the target:

```
# cd /tmp/vc
# chmod +x vccrash
# ./devc-vcrypto -U 100:100 -G 101
# ./vccrash
session 1: No error
session 2: No error
session 3: No error
Killed 
# grep -E "^(sessions|reclaimed)" /dev/vcrypto
sessions open  : 0
reclaimed      : 3
```

The client never closed anything. The kernel closed its descriptor when the process died, the
resource manager library called `ocb_free()`, and the driver gave the three sessions back to the
device. Run `./vccrash` again and the count goes to 6.

**Checkpoint:** `sessions open : 0` and `reclaimed : 3` after the first run. The remaining steps
work with your extended driver. To go back to the original, run `git checkout driver/main.c` on
the host, then build and deploy again.

---

## Drop privileges
Duration: 5:00

**Goal:** after start-up, the driver can do no more than it needs.

```c
/* driver/main.c, drop_privileges(): keep interrupt, deny and lock the rest */
const unsigned keep = PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_ALLOW | PROCMGR_AOP_LOCK;
const unsigned deny = PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK;
int rc = procmgr_ability(0,
                         keep | PROCMGR_AID_INTERRUPT,
                         PROCMGR_ADN_ROOT | PROCMGR_AOP_ALLOW | PROCMGR_AID_SETUID,
                         PROCMGR_ADN_ROOT | PROCMGR_AOP_ALLOW | PROCMGR_AID_SETGID,
                         deny | PROCMGR_AID_EOL);
…
if (set_ids && (setgroups(0, NULL) == -1 || setgid(gid) == -1 || setuid(uid) == -1)) return errno;
return procmgr_ability(0, deny | PROCMGR_AID_SETUID, deny | PROCMGR_AID_SETGID, PROCMGR_AID_EOL);
```

The order matters:
1. Map the device memory, allocate DMA memory and attach the interrupt **before** this call.
2. Then drop to uid 100.
3. Then lock `setuid` away, so the driver can never become root again.

Port I/O is denied too, but one x86 detail needs care. libpci reads PCI configuration space
through I/O ports, so `main()` asks for an I/O privilege level at start-up, and threads created
afterwards inherit it. Before the driver is ready, the thread that will parse client messages
and the interrupt thread give it up again; only the signal thread keeps it, because the orderly
shutdown turns off bus mastering through libpci, and that thread never handles a client message:

```c
/* driver/main.c, main(), just before drop_privileges() */
/* this thread parses untrusted client messages from now on: no port I/O */
if (ThreadCtl(_NTO_TCTL_IO_LEVEL, (void *)(uintptr_t)_NTO_IO_LEVEL_NONE) == -1) { … }
```

**Checkpoint:** the node belongs to uid 100, and so does the driver:

```
# ls -l /dev/vcrypto; pidin -p devc-vcrypto -f anU
crw-rw----  1 100 100 0,   1 2026-12-11 16:05 /dev/vcrypto
     pid name                                                                                    uid 
 1126421 ./devc-vcrypto                                                                          100 
```

---

## Use the driver from an unchanged application
Duration: 5:00

Applications on QNX 8.0 use the qcrypto library. The repository's plugin,
`qcrypto-vcrypto.so`, registers the device's algorithms with qcrypto, so an application does
not need to know the driver exists. A configuration file decides which requests go where:

```
# cat /tmp/vc/qcrypto.conf
# qcrypto configuration for the demo (QCRYPTO_CONF=/tmp/vc/qcrypto.conf).
# Requests tagged "hw" go to the virtio-crypto device; everything else to OpenSSL.
vcrypto    tags=hw
openssl-3  tags=*
```

`vcdemo check` encrypts and decrypts through qcrypto, once with the tag `hw` (the device) and
once with `sw` (OpenSSL), and compares the results:

```
# export LD_LIBRARY_PATH=/tmp/vc QCRYPTO_CONF=/tmp/vc/qcrypto.conf
# ./vcdemo check
tag "hw" -> plugin vcrypto, tag "sw" -> plugin openssl-3
[PASS] aes-128-cbc padding=none    hw(encrypt) == sw(encrypt), hw(decrypt(sw)) == plaintext
[PASS] aes-128-cbc padding=pkcs7   hw(encrypt) == sw(encrypt), hw(decrypt(sw)) == plaintext
[PASS] aes-128-cbc padding=iso7816 hw(encrypt) == sw(encrypt), hw(decrypt(sw)) == plaintext
[PASS] aes-128-cbc in place, chunk=1190   hw(encrypt) == sw(encrypt), hw(decrypt) == plaintext
[PASS] aes-192-cbc padding=none    hw(encrypt) == sw(encrypt), hw(decrypt(sw)) == plaintext
[PASS] aes-192-cbc padding=pkcs7   hw(encrypt) == sw(encrypt), hw(decrypt(sw)) == plaintext
[PASS] aes-192-cbc padding=iso7816 hw(encrypt) == sw(encrypt), hw(decrypt(sw)) == plaintext
[PASS] aes-192-cbc in place, chunk=21895  hw(encrypt) == sw(encrypt), hw(decrypt) == plaintext
[PASS] aes-256-cbc padding=none    hw(encrypt) == sw(encrypt), hw(decrypt(sw)) == plaintext
[PASS] aes-256-cbc padding=pkcs7   hw(encrypt) == sw(encrypt), hw(decrypt(sw)) == plaintext
[PASS] aes-256-cbc padding=iso7816 hw(encrypt) == sw(encrypt), hw(decrypt(sw)) == plaintext
[PASS] aes-256-cbc in place, chunk=153    hw(encrypt) == sw(encrypt), hw(decrypt) == plaintext
```

**Checkpoint:** the first line says `tag "hw" -> plugin vcrypto`. If it says
`plugin openssl-3`, the plugin was not found; see Troubleshooting.

---

## Crash the driver on purpose
Duration: 8:00

**Goal:** a driver crash costs a restart, not a reboot, and the application does not notice.

On QNX a driver is an ordinary process, so you can plan for its death:

1. **Restart it.** Production systems use QNX's System Launch and Monitor (SLM); the
   repository has a configuration in `config/slm-vcrypto.xml`. Here you use the small
   `vcrypto-supervise.sh`, which restarts the driver whenever it exits.
2. **Reset the device and reclaim state** a killed instance left behind. After `SIGKILL` no
   clean-up code runs, so the new instance destroys stale device sessions at start-up
   (`vcrypto_hw_reclaim()`). That is the work you saw counted on the first status page.
3. **Let clients reconnect.** The qcrypto plugin reopens `/dev/vcrypto`, re-creates its
   session and retries the request once (`reconnect()` in `plugin/qcrypto_vcrypto.c`).
   Retrying is safe only because a failed request changes neither the IV nor the output
   buffer.

Stop the driver you started by hand, start the supervisor, and run an application that
encrypts and decrypts 200 times while you kill the driver twice, first with a segmentation
fault and then with `SIGKILL`:

```
# slay devc-vcrypto
# ./vcrypto-supervise.sh -U 100:100 -G 101 > sup.log 2>&1 &
# sleep 2; ./vcdemo loop 200 > demo.log 2>&1 & sleep 1; slay -s SEGV devc-vcrypto; sleep 1; slay -s KILL devc-vcrypto; wait $!; tail -3 demo.log
round trip  150: ok (0 failed so far)
round trip  200: ok (0 failed so far)
200 round trips, 0 failed
# cat sup.log
Memory fault (core dumped) 
vcrypto-supervise: devc-vcrypto exited (status 139), restart #1
Killed 
vcrypto-supervise: devc-vcrypto exited (status 137), restart #2
# slog2info | grep -e reclaimed -e 'ready:' | tail -3
Dec 11 16:06:00.382           devc_vcrypto.1667074              vcrypto      0  ready: /dev/vcrypto (mode 660, uid 100, gid 100)
Dec 11 16:06:02.378           devc_vcrypto.1720322              vcrypto      0  reclaimed 1 stale device session(s) of a previous instance
Dec 11 16:06:02.381           devc_vcrypto.1720322              vcrypto      0  ready: /dev/vcrypto (mode 660, uid 100, gid 100)
```

**Checkpoint:** `200 round trips, 0 failed`, two restarts in `sup.log`, and a reclaimed
session after the `SIGKILL`.

---

## Attack it with hostile clients
Duration: 5:00

A driver is a trust boundary: any process that can open `/dev/vcrypto` can send it anything.
The repository has two tools for that.

`vcadv malformed` sends 54 malformed requests (bad lengths, ids, operations) and checks that
each one is refused and that nothing leaks:

```
# ./vcadv malformed | tail -4
[PASS] M17 op=3 rejected: rc=22(Invalid argument)
[PASS] M17 op=4294967295 rejected: rc=22(Invalid argument)
[PASS] M99 sessions_open back to baseline: before=0 after=0
summary: 54 pass, 0 fail
```

`vcfuzz` sends random messages from several processes and, now and then, a correct request
whose result it compares with OpenSSL. Here: 2 processes with 20,000 messages each.

```
# ./vcfuzz 20000 1 2
fuzzing pid 1720322: 2 processes x 20000 messages, seed 1
  proc 1: 20000 messages (2187 accepted, the rest refused), 313 oracle checks, 0 wrong
  proc 0: 20000 messages (2169 accepted, the rest refused), 313 oracle checks, 0 wrong
[PASS] F1 no fuzzer process hung or crashed: 0 of 2
[PASS] F2 every oracle request during fuzzing == OpenSSL: 0 processes saw a wrong result
[PASS] F3 driver never restarted: pid before 1720322, after 1720322
[PASS] F4 device sessions back to baseline: before 0, after 0
[PASS] F5 driver still correct after fuzzing: 0 of 20 requests wrong
summary: 5 pass, 0 fail (40000 messages in total, seed 1)
```

**Checkpoint:** `summary: 5 pass, 0 fail`, and the driver's pid is the same before and after.

---

## Watch the driver while it works
Duration: 3:00

**Goal:** see the interrupts, the clients and their priorities live.

`cat /dev/vcrypto` is one snapshot. `vctop` is a live view of the same driver: four times a
second it sends one read-only `devctl` (`DCMD_VCRYPTO_WATCH`) and shows what changed. Open a
second ssh session to the target, in a terminal of at least 100 × 34 characters, and start it:

```
# cd /tmp/vc
# ./vctop
```

In the first session, give the driver work at two priorities:

```
# on -p 30 ./vctest cross 200 > /dev/null &
# on -p 10 ./vctest cross 200 > /dev/null &
```

`vctop -1` prints the same view once, as plain text. Taken while the two clients were working:

```
# ./vctop -1 | cut -c1-100
 devc-vcrypto  virtio-crypto driver - QNX OS 8.0
----------------------------------------------------------------------------------------------------
 DEVICE   pci B0:D5:F0   READY   AES-CBC   sessions 4   timeout 5000 ms   start-up check off
 IRQ      260 - MSI-X, 2 vectors, interrupt service thread - priority 63   config changes 0
 WORK     624 req/s  20.2 MiB/s   total 4,451 requests, 70.2 MiB   errors 0
 DONE BY  interrupt 10,312 (99.2 %)   at once 85   watchdog 0   spin 0   (how each device request wa
 MONITOR  none attached   model version >= 0
-- clients: 3 connected, 11 in the table -----------------------------------------------------------
     PID  PROGRAM        PRIO      SESS   REQ/S   REQUESTS      DATA  REFUSED  STATE
 41140246 vctest         30>30     2/64     346        961  30.9 MiB        0  ok
 41140247 vctest         10>10     2/64     278        820  26.7 MiB        0  ok
 41164824 vctop          10>10     0/64       0          0       0 B        0  this viewer
```

Read it like this:
* `PRIO` is "sent at > served at". The driver has one thread for requests. QNX message passing
  raises or lowers it to the priority of the client it is working for, so `30>30` and `10>10`
  are the same thread at two priorities. This is the priority inheritance you measured in the
  resource manager step.
* `DONE BY` is the counter from the interrupt step: `watchdog 0` means no interrupt was lost.
* `SESS` is "sessions held / quota"; `REFUSED` counts requests the driver refused for that client.

The driver answers `DCMD_VCRYPTO_WATCH` only for root and for the monitor uid (`-G`), because
the table shows other processes, and a viewer never changes the driver's state. Leave `vctop`
with `q`.

> aside positive
>
> From the host, `scripts/live.sh` runs a two-minute scenario under this view: three ways into
> the driver, priorities, two driver crashes and a guard. A recorded run and what every line
> means are in [docs/LIVE.md](https://github.com/flip18731/qnx-virtio-crypto/blob/main/docs/LIVE.md).

---

## Put the device behind /dev/crypto
Duration: 5:00

**Goal:** let programs that know nothing about this driver use the device, for example stock
OpenSSL.

QNX has its own `/dev/crypto` service, `devcrypto`, with the cryptodev API, and it loads
backend plugins. The repository has one
([plugin/devcrypto_vcrypto.c](https://github.com/flip18731/qnx-virtio-crypto/blob/main/plugin/devcrypto_vcrypto.c))
that runs AES-CBC on the device through `/dev/vcrypto`, builds AES-CMAC from it, and leaves
everything else to QNX's own software plugin.

On the host, copy QNX's service, its software plugin, the ioctl library and the OpenSSL engine
from your SDP to the target (they are not in the QEMU image):

```bash
scripts/dev.sh devcrypto
```

On the target, start the service with the plugin and run its tests:

```
# cd /tmp/vc
# export LD_LIBRARY_PATH=/tmp/vc
# ./devcrypto -o verbose $PWD/devcrypto-vcrypto.so
# ./vcdevcr all | tail -3
4 threads, 50 AES-256-CBC round trips each, one key per thread
  200 round trips, every result == OpenSSL                   ok
vcdevcr all: 16 checks, 0 failed: PASS
```

Now stock OpenSSL with QNX's `devcrypto` engine. Encrypt 3 MiB through `/dev/crypto`, once
more in software, and compare:

```
# export OPENSSL_ENGINES=$PWD/engines
# K=000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f; V=000102030405060708090a0b0c0d0e0f
# dd if=/dev/urandom of=fw.bin bs=65536 count=48 2>/dev/null
# grep ^requests /dev/vcrypto
requests       : 1901
# LD_PRELOAD=$PWD/libdevcr-ioctl.so.1 openssl enc -engine devcrypto -aes-256-cbc -K $K -iv $V -in fw.bin -out fw.dev
Engine "devcrypto" set.
# grep ^requests /dev/vcrypto
requests       : 2670
# openssl enc -aes-256-cbc -K $K -iv $V -in fw.bin -out fw.sw
# cmp fw.dev fw.sw && echo identical
identical
# rm fw.bin fw.dev fw.sw
```

The driver counted 769 requests for OpenSSL: 768 pieces of 4 KiB and one block of padding.
`./vctop -1` shows who sent them:

```
     PID  PROGRAM        PRIO      SESS   REQ/S   REQUESTS      DATA  REFUSED  STATE
 40902678 devcrypto      10>10    16/64       0      2,520  7.25 MiB        0  ok
```

One process, `devcrypto`, holds 16 device sessions: the plugin keeps a small pool and maps any
number of `/dev/crypto` sessions onto it.

> aside negative
>
> For the driver, everybody behind `/dev/crypto` is one client: its quotas see `devcrypto`,
> not the programs that use it, and `devcrypto` runs as root. This and the other limits are in
> [docs/DEVCRYPTO.md](https://github.com/flip18731/qnx-virtio-crypto/blob/main/docs/DEVCRYPTO.md).

**Checkpoint:** `vcdevcr all: 16 checks, 0 failed: PASS`, and `identical`.

---

## Clean up
Duration: 1:00

Stop the `/dev/crypto` service if you started it, then the supervisor; it stops the driver
with it (an orderly shutdown that destroys all device sessions, resets the device and turns
off bus mastering):

```
# slay devcrypto
# kill $(cat /tmp/vc/supervise.pid)
```

Then leave the ssh session and stop QEMU (Linux: `Ctrl-a x` in its console; Windows: in PowerShell,
`Stop-Process -Id <QEMU pid>` with the pid that `start-qemu.ps1` printed).

---

## Troubleshooting
Duration: 3:00

Real messages from the test run, and what they mean:

| What you see | Cause | Fix |
|---|---|---|
| `ssh: connect to host 127.0.0.1 port 2222: Connection refused` | QEMU is not running, or QNX has not finished booting | start it with `scripts/start-qemu.ps1` / `start-qemu.sh` and wait for the boot |
| `sh: cd: /tmp/vc - No such file or directory` | the target was rebooted; `/tmp` is in RAM | `scripts/dev.sh deploy` again |
| `pci_device_attach failed: Device Has Already Been Exclusively Attached [(PCI_ERR_ATTACH_EXCLUSIVE)]` | another driver instance owns the device, for example one started by the supervisor | stop the supervisor and the driver (`kill $(cat /tmp/vc/supervise.pid)`, `slay devc-vcrypto`), then start one |
| `cannot initialise virtio-crypto device #0: No such device` (or `#1` with `-i 1`) | no virtio-crypto device with that index; QEMU was started without `-device virtio-crypto-pci` | check `pci-tool -v` for `1af4/1054`; start QEMU with the two extra arguments |
| `/dev/vcrypto: No such file or directory` | the driver is not running | start it (`./devc-vcrypto -U 100:100 -G 101`) |
| `tag "hw" -> plugin openssl-3` | qcrypto did not find the plugin, so `hw` fell through to OpenSSL | `export LD_LIBRARY_PATH=/tmp/vc` |
| `qcrypto init (): config file loading failed` | `QCRYPTO_CONF` points nowhere | `export QCRYPTO_CONF=/tmp/vc/qcrypto.conf` |
| `[SKIP] … algorithm not offered by this device` | QEMU's builtin crypto backend offers AES-CBC only | expected; not an error |

Problems you may hit when you write your own driver:

| Symptom | Cause | Fix |
|---|---|---|
| `mmap(MAP_PHYS)` or `InterruptAttachThread()` fails with `EPERM` | privileges were dropped too early | do both before `procmgr_ability()` |
| The device never completes; the requester times out | missing barrier before the doorbell, or bus mastering off | `vio_mb()` before the kick; check `PCI_CMD_BUSMASTER` |
| Works on x86, corrupt data on Arm | cached DMA memory or missing outer-shareable barriers | `PROT_NOCACHE` on non-x86, `dmb oshst`/`dmb oshld` |
| Interrupts stop under load; only the watchdog finds completions | a completion between the ISR read and the unmask left the line high | read the ISR status again after `InterruptUnmask()` |
| `MSI-X capability module not loaded (… PCI_ERR_NO_MODULE …): the INTx line is used` in `slog2info` | `libpci` did not find `pci_cap-0x11.so`; the driver was started without `PCI_CAP_MODULE_DIR` | not an error, the line works. The driver looks in `/lib/dll/pci`, `/proc/boot`, `/system/lib/dll/pci` and `/usr/lib/dll/pci`; if your image keeps the module elsewhere, set `PCI_CAP_MODULE_DIR` to that directory |
| `devctl` payload is garbage for some clients | combine messages | reject `ctp->offset != 0` |

---

## Next steps
Duration: 1:00

* Read the whole driver with the code tour in the
  [README](https://github.com/flip18731/qnx-virtio-crypto#code-tour), and its failure-mode
  table in [docs/SAFETY.md](https://github.com/flip18731/qnx-virtio-crypto/blob/main/docs/SAFETY.md).
* Run it on AArch64: the same source drives the device over virtio-mmio on QEMU's `virt`
  machine (`make ARCH=aarch64le`, `devc-vcrypto -M qemu-virt`). Only the transport changes;
  see [docs/AARCH64.md](https://github.com/flip18731/qnx-virtio-crypto/blob/main/docs/AARCH64.md).
* See what happens when MSI-X fails: the fault matrix in
  [docs/MSIX.md](https://github.com/flip18731/qnx-virtio-crypto/blob/main/docs/MSIX.md),
  which also says how to run it.
* Keep several requests in the device at once: `devc-vcrypto -q 4` gives each request its
  own slot, leaves the client reply-blocked while the device works and collects the result
  at the waiting client's priority. What it gains and what it costs an urgent client is in
  [docs/INFLIGHT.md](https://github.com/flip18731/qnx-virtio-crypto/blob/main/docs/INFLIGHT.md).
* Start the driver with SLM instead of the supervisor script:
  [config/slm-vcrypto.xml](https://github.com/flip18731/qnx-virtio-crypto/blob/main/config/slm-vcrypto.xml).
* Point `vcadv` and `vcfuzz` at your own driver: the checks are generic for a devctl-based
  resource manager with sessions.
* Reference: [QNX OS 8.0 programmer's guide on interrupts](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.prog/topic/inthandler.html),
  [resource managers](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.resmgr/topic/about.html),
  [`procmgr_ability()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/procmgr_ability.html).
