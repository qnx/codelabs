id: qnx8-restartable-watchdog
title: Kick the Watchdog Only on Proof of Work: A Restartable Watchdog Driver on QNX 8.0
summary: Drive QEMU's emulated Intel 6300ESB watchdog from a QNX 8.0 program, wrap it in a resource manager that slm restarts, kick it only while real work progresses, and kill the driver without resetting the machine.
categories: Real-Time & Safety, Drivers & Hardware
tags: intermediate
platforms: QEMU
published: 2026-11-29
featured: false
status: published
authors: Tushar Agarwal
feedback_link: https://github.com/TusharTechs/kickgate/issues

# Kick the Watchdog Only on Proof of Work: A Restartable Watchdog Driver on QNX 8.0

## Overview
Duration: 3:00

A hardware watchdog resets the machine unless software reloads ("kicks") it in time. Two mistakes make one useless:

* **Kicking on a timer.** A thread that kicks every 500 ms keeps kicking while the rest of the program is stuck. The watchdog then guards the kicking thread and nothing else.
* **A driver that can't die.** On QNX the watchdog driver is an ordinary process. If it crashes and the restarted copy stops or reprograms the timer, the machine is unprotected exactly when something has gone wrong.

In this codelab you fix both, on QNX OS 8.0 in QEMU, with no hardware to buy:

1. Boot QNX 8.0 x86_64 in QEMU with an emulated **Intel 6300ESB** watchdog.
2. Find the device with `pci-tool`.
3. Arm and kick it from a small QNX program.
4. Wrap it in a resource manager that serves `/dev/watchdog0`.
5. Supervise that driver with **slm** (System Launch and Monitor).
6. Kick only while a worker's progress counter advances.
7. Kill the driver with `SIGKILL` and watch slm restart it. The new instance **adopts the running timer**, so the machine doesn't reset.

```text
 worker ──progress?──► write() ──► /dev/watchdog0 (wdtd) ──► 6300ESB in QEMU
                                         ▲                       │
                                    slm restarts it      no kick in time:
                                    when it dies          QEMU pauses the VM
```

### What you'll need

* A Linux x86_64 host with the **QNX SDP 8.0** installed (a free [non-commercial licence](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/) is enough). You need `qcc` and `mkqnximage` from it.
* **QEMU** with `qemu-system-x86_64` (this codelab was tested with QEMU 11.1).
* An ssh key pair (`ssh-keygen -t ed25519` if you don't have one).
* Basic C. No prior resource-manager experience is needed.

<aside class="positive">
<strong>On a Mac with Apple silicon?</strong> The SDP host tools are x86_64 Linux programs. Run <code>qcc</code> and <code>mkqnximage</code> in an x86_64 Linux container (for example Ubuntu 24.04 under colima with Rosetta) and run QEMU natively from Homebrew. That is how this codelab was tested.
</aside>

### What you'll learn

* How to find a PCI device and map its registers from a QNX process
* Why QEMU's 6300ESB needs exact-width PCI configuration writes, and how to issue them
* How to write a minimal QNX resource manager with `read()` and `write()` handlers
* How to supervise a driver with slm, and what slm does when it keeps dying
* How to gate watchdog kicks on proof of work
* How a restarted driver adopts hardware that is already running

This codelab is a cut-down version of [Kickgate](https://github.com/TusharTechs/kickgate), a progress-gated watchdog supervisor for QNX 8.0. Kickgate adds escalating recovery, an owner model, a `devctl()` API, a security policy and a host-side driver oracle.

## Build and boot the QNX image
Duration: 8:00

### Build the image

Source the SDP environment and build a QEMU image with `mkqnximage`. Use one CPU (you'll see why in the next steps), start the system with slm, and install your public key for root login:

```bash
source ~/qnx800/qnxsdp-env.sh
mkdir -p ~/wdtlab/image ~/wdtlab/src
cd ~/wdtlab/image
mkqnximage --type=qemu --arch=x86_64 --cpu=1 --ram=1G --hostname=wdtlab \
  --ip=dhcp --slm=yes --ssh-ident=$HOME/.ssh/id_ed25519.pub
```

The disk image is `~/wdtlab/image/output/disk-qemu`.

### Boot it with a watchdog

`mkqnximage --run` would start QEMU for you, but you need some extra options, so start QEMU yourself:

```bash
cd ~/wdtlab/image
qemu-system-x86_64 -machine pc -cpu IvyBridge -smp 1 -m 1G \
  -icount shift=0,sleep=off \
  -drive file=output/disk-qemu,format=raw,if=ide \
  -netdev user,id=n0,hostfwd=tcp:127.0.0.1:2222-:22 -device virtio-net-pci,netdev=n0 \
  -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
  -device i6300esb -action watchdog=pause \
  -display none -serial mon:stdio
```

| Option | Why |
| :--- | :--- |
| `-device i6300esb` | Adds the emulated Intel 6300ESB watchdog on the PCI bus. |
| `-action watchdog=pause` | When the watchdog fires, QEMU **pauses** the VM instead of resetting it, so you can see that it fired. |
| `-icount shift=0,sleep=off` | The guest clock advances with executed instructions, not with your host's wall clock. A slow, emulated (TCG) guest then can't miss a kick just because the host was busy, and the timing you see repeats from run to run. When the guest is idle, its clock jumps ahead to the next timer, so it runs far ahead of the wall clock. |
| `-smp 1` | One CPU. The configuration-space access in the next steps relies on it. |
| `-serial mon:stdio` | The QNX console is in this terminal. Press **Ctrl-A** then **C** to switch to the QEMU monitor and back. |
| `hostfwd=...:2222-:22` | ssh to the guest on `localhost:2222`. |

Leave this terminal open: it is the **console**. Open a second terminal on the host and log in:

```bash
ssh -p 2222 root@localhost
```

<aside class="negative">
Every image rebuild creates new ssh host keys. If ssh refuses to connect with a host-key warning, run <code>ssh-keygen -R "[localhost]:2222"</code> and try again.
</aside>

All times in this codelab are **QEMU virtual time** on this emulated device. They describe the behaviour of the programs you write, not the performance of QNX.

<aside class="negative">
<strong>Guest time doesn't wait for you.</strong> While you type, the guest is idle and its clock skips ahead. A watchdog that nothing is kicking can therefore fire before you finish typing the next command. Whenever this codelab arms a timer by hand, it does so in a single command line.
</aside>

## Find the watchdog with pci-tool
Duration: 4:00

In the ssh session, ask `pci-tool` for Intel's vendor ID and the 6300ESB's device ID:

```bash
pci-tool -V 0x8086 -D 0x25ab -v
```

After a short header, it shows the device:

```text
B000:D05:F00 @ idx 0
	vid/did: 8086/25ab
		Intel Corporation, 6300ESB Watchdog Timer
	class/subclass/reg: 08/80/00
		Other Base Systems Peripheral
```

The watchdog is bus 0, device 5, function 0. Look at its details:

```bash
pci-tool -d 0:5:0 -vvv
```

Among them:

```text
	cmd/status registers: 103/0
	Address Space list - 1 assigned
	    [0] MEM, addr=febd3000, size=10, align: 10, attr: 32bit CONTIG ENABLED
```

BAR0 is a 16-byte memory window (your address may differ). You need these registers:

| Where | Width | What |
| :--- | :--- | :--- |
| PCI config `0x60` | 16-bit | Configuration. Bit 2 picks the 1 MHz clock (0 = the slow "1 kHz" clock). Bit 5 disables the reboot. |
| PCI config `0x68` | 8-bit | Lock register. Bit 1 enables the timer. Bit 0 **locks** it on until the next reset. |
| BAR0 `+0x00`, `+0x04` | 32-bit | Stage 1 and stage 2 preload (20 bits each). |
| BAR0 `+0x0c` | 16-bit | Reload register. Write `0x80` then `0x86` to unlock the next write. Writing `0x100` after the unlock reloads the timer (a **kick**). |

The timer counts down in **two stages**: stage 1 from its preload, then stage 2 from its preload. A kick restarts stage 1. If stage 2 also runs out, the watchdog fires. With the slow clock, one preload tick is 2<sup>15</sup> × 30 ns, about 0.98 ms.

Read the two configuration registers. Both are zero after boot, so the timer is off:

```bash
pci-tool -d 0:5:0 --read=CFG:0x60,2
pci-tool -d 0:5:0 --read=CFG:0x68,1
```

## Arm and kick it from a QNX program
Duration: 12:00

### The hardware layer

The code in this step talks to the device directly. It finds the device through the PCI server, maps BAR0 with `mmap_device_memory()`, and writes the two configuration registers itself.

Why not use `pci_device_cfg_wr8()` and `pci_device_cfg_wr16()` for those writes? **QEMU's 6300ESB model (`hw/watchdog/wdt_i6300esb.c`) acts on `0x60` only for a 16-bit write and on `0x68` only for an 8-bit write.** A write of any other width is stored as ordinary configuration bytes and doesn't start the timer. In this setup, the same values written through the PCI server API read back correctly (`0x68` reads `02`), **but the timer never starts**. So `esb.c` issues the configuration cycles itself through the x86 ports `0xCF8` (address) and `0xCFC` (data), with exactly the width the register needs.

The address/data pair must not be split, so the code disables interrupts around it with `InterruptDisable()`. That needs I/O privilege, which `ThreadCtl(_NTO_TCTL_IO_LEVEL, ...)` requests (the process must run as root). Disabling interrupts only protects the pair on the CPU it runs on. That's why the image has one CPU. On a multi-core system, every user of `0xCF8`/`0xCFC` would have to share a lock.

In the ssh session you only run programs. Write and build the code on the host, in `~/wdtlab/src`.

Save this as `esb.h`:

```c
/* esb.h: minimal access to QEMU's Intel 6300ESB watchdog (PCI 8086:25ab) */
#ifndef ESB_H
#define ESB_H
#include <stdint.h>

int  esb_open(void);               /* find the device and map its registers; 0 or -1 */
void esb_arm(uint32_t timeout_ms); /* program the timeout and start the timer */
void esb_kick(void);               /* reload the timer */
void esb_stop(void);               /* stop the timer */
int  esb_running(void);            /* 1 if the timer is enabled */

#endif
```

Save this as `esb.c`:

```c
/* esb.c: Intel 6300ESB watchdog as emulated by QEMU (PCI 8086:25ab)
 *
 *   PCI config 0x60 (16-bit)  bit 2 selects the 1 MHz clock; 0 means 1 kHz
 *   PCI config 0x68 (8-bit)   bit 1 enables the timer, bit 0 locks it on for good
 *   BAR0 + 0x00, + 0x04       stage 1 and stage 2 preload (20 bits)
 *   BAR0 + 0x0c (16-bit)      write 0x80, 0x86 to unlock, then 0x100 to reload
 */
#include <errno.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <hw/inout.h>
#include <pci/pci.h>
#include "esb.h"

#define CFG_CONFIG  0x60
#define CFG_LOCK    0x68
#define LOCK_ENABLE 0x02
#define REG_PRE1    0x00
#define REG_PRE2    0x04
#define REG_RELOAD  0x0c
#define TICK_NS     983040ull       /* one preload tick at the 1 kHz scale: 2^15 x 30 ns */

static pci_bdf_t bdf;
static volatile uint8_t *bar;
static uintptr_t cf8, cfc;

/* Configuration mechanism #1: put the address in 0xCF8, then access 0xCFC
 * with exactly the width the register needs. */
static uint32_t cfg_addr(unsigned off)
{
    return 0x80000000u | (PCI_BUS(bdf) << 16) | (PCI_DEV(bdf) << 11)
         | (PCI_FUNC(bdf) << 8) | (off & 0xfc);
}

static void cfg_write(unsigned off, uint32_t v, int width)
{
    InterruptDisable();             /* keep the address/data pair together */
    out32(cf8, cfg_addr(off));
    if (width == 1) out8(cfc + (off & 3), (uint8_t)v);
    else            out16(cfc + (off & 2), (uint16_t)v);
    InterruptEnable();
}

static uint8_t cfg_read8(unsigned off)
{
    InterruptDisable();
    out32(cf8, cfg_addr(off));
    uint8_t v = in8(cfc + (off & 3));
    InterruptEnable();
    return v;
}

static void reg16(unsigned off, uint16_t v) { *(volatile uint16_t *)(bar + off) = v; }
static void reg32(unsigned off, uint32_t v) { *(volatile uint32_t *)(bar + off) = v; }
static void unlock(void) { reg16(REG_RELOAD, 0x80); reg16(REG_RELOAD, 0x86); }

int esb_open(void)
{
    /* I/O privilege: needed for in/out and InterruptDisable() */
    if (ThreadCtl(_NTO_TCTL_IO_LEVEL, (void *)(uintptr_t)_NTO_IO_LEVEL_1) == -1) return -1;

    bdf = pci_device_find(0, 0x8086, 0x25ab, PCI_CCODE_ANY);
    if (bdf == PCI_BDF_NONE) { errno = ENODEV; return -1; }
    pci_err_t err;
    pci_devhdl_t hdl = pci_device_attach(bdf, pci_attachFlags_OWNER, &err);
    if (hdl == NULL) { errno = EBUSY; return -1; }

    pci_ba_t ba[6];
    int_t nba = 6;
    if (pci_device_read_ba(hdl, &nba, ba, pci_reqType_e_UNSPECIFIED) != PCI_ERR_OK || nba < 1) {
        errno = ENXIO; return -1;
    }
    pci_cmd_t cmd;
    if (pci_device_read_cmd(bdf, &cmd) == PCI_ERR_OK && !(cmd & 0x2))
        pci_device_write_cmd(hdl, cmd | 0x2, &cmd);          /* memory space on */

    bar = mmap_device_memory(NULL, ba[0].size, PROT_READ | PROT_WRITE | PROT_NOCACHE, 0, ba[0].addr);
    if (bar == MAP_FAILED) return -1;
    cf8 = mmap_device_io(4, 0xcf8);
    cfc = mmap_device_io(4, 0xcfc);
    return 0;
}

void esb_kick(void) { unlock(); reg16(REG_RELOAD, 0x100); }

void esb_arm(uint32_t timeout_ms)
{
    /* the device expires in two stages; give each half of the timeout */
    uint64_t ticks = (uint64_t)timeout_ms * 1000000ull / 2 / TICK_NS;
    if (ticks < 1) ticks = 1;
    if (ticks > 0xfffff) ticks = 0xfffff;
    cfg_write(CFG_CONFIG, 0, 2);                 /* 16-bit: 1 kHz clock, reboot enabled */
    unlock(); reg32(REG_PRE1, (uint32_t)ticks);
    unlock(); reg32(REG_PRE2, (uint32_t)ticks);
    esb_kick();
    cfg_write(CFG_LOCK, LOCK_ENABLE, 1);         /* 8-bit: enable, but never lock */
}

void esb_stop(void) { esb_kick(); cfg_write(CFG_LOCK, 0, 1); }

int esb_running(void) { return (cfg_read8(CFG_LOCK) & LOCK_ENABLE) != 0; }
```

Things to notice:

* `esb_arm()` splits the timeout evenly over the two stages. With `-action watchdog=pause`, QEMU pauses the VM when stage 2 runs out.
* Every write to a preload register or the reload register is preceded by the unlock pair (`0x80`, `0x86`).
* `esb_arm()` never sets the lock bit. A locked timer can't be stopped until the next reset, which makes a lab very tedious.
* `esb_running()` reads the enable bit back. On this model the bit holds whatever was last written to `0x68`, even by a write that didn't start the timer. It is only a reliable "running" flag because every write to `0x68` is exact-width.

### A test program

Save this as `esbtest.c`:

```c
/* esbtest.c: arm the watchdog, kick it a few times, then stop kicking
 *   esbtest [timeout_ms] [kicks]     default: 2000 ms, 5 kicks
 *   esbtest stop                     stop the timer
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "esb.h"

int main(int argc, char **argv)
{
    if (esb_open() == -1) { perror("esb_open"); return 1; }
    if (argc > 1 && strcmp(argv[1], "stop") == 0) {
        esb_stop();
        printf("stopped, running=%d\n", esb_running());
        return 0;
    }
    unsigned timeout = argc > 1 ? (unsigned)atoi(argv[1]) : 2000;
    int kicks = argc > 2 ? atoi(argv[2]) : 5;

    esb_arm(timeout);
    printf("armed: timeout %u ms, running=%d\n", timeout, esb_running());
    for (int i = 1; i <= kicks; i++) {
        usleep(timeout * 1000 / 2);              /* kick at half the timeout */
        esb_kick();
        printf("kick %d\n", i);
    }
    printf("no more kicks: expect the watchdog in about %u ms\n", timeout);
    for (;;) pause();
}
```

### Build, copy and run

On the host, in `~/wdtlab/src`, build with `qcc` and copy the program to the guest's `/tmp`:

```bash
cd ~/wdtlab/src
qcc -Vgcc_ntox86_64 -O2 -Wall -Wextra -o esbtest esbtest.c esb.c -lpci
scp -P 2222 esbtest root@localhost:/tmp/
```

In the ssh session, arm a 2-second watchdog, kick it five times, then stop kicking:

```bash
/tmp/esbtest 2000 5
```

```text
armed: timeout 2000 ms, running=1
kick 1
kick 2
kick 3
kick 4
kick 5
no more kicks: expect the watchdog in about 2000 ms
```

About two seconds of guest time after the last kick, the ssh session freezes: the VM is paused. In the **console** terminal, press **Ctrl-A** then **C** to reach the QEMU monitor, and ask why:

```text
(qemu) info status
VM status: paused (watchdog)
```

Your program armed a real (emulated) watchdog, kept it alive, and let it fire. Type `quit` to stop QEMU, start it again with the same command, and log in again.

The timer doesn't belong to the process that armed it. Kill the process and the timer keeps counting. Try it in one line, stopping the timer from a second process before it fires:

```bash
/tmp/esbtest 2000 0 & sleep 1; slay esbtest; /tmp/esbtest stop
```

```text
armed: timeout 2000 ms, running=1
no more kicks: expect the watchdog in about 2000 ms
stopped, running=0
```

The VM keeps running. Keep this in mind: it is what makes a restartable driver possible.

Now see the width problem for yourself. The preloads still hold the 2-second timeout from `esbtest`. Enable the timer through the PCI server with `pci-tool`, wait 30 seconds of guest time, then clear the byte again:

```bash
pci-tool -d 0:5:0 --write=CFG:0x68,1=2; pci-tool -d 0:5:0 --read=CFG:0x68,1; sleep 30; pci-tool -d 0:5:0 --write=CFG:0x68,1=0
```

```text
B0:D5:F0 CFG

  [68] 02
```

The register reads back `02` ("enabled"), yet the VM is still running: whatever width the PCI server used for that write, the model didn't act on it. The last command clears the byte so that `wdtd`, later, won't mistake it for a running timer.

## Serve /dev/watchdog0 with a resource manager
Duration: 12:00

Only one process should touch the hardware. On QNX, that process is a **resource manager**: it registers a name in the path space, and other processes reach it with ordinary `open()`, `read()` and `write()`, which the kernel turns into messages.

`wdtd` serves `/dev/watchdog0` with a tiny protocol:

* `write()` anything: kick the timer. The first write arms it.
* `write()` `V`: stop the timer.
* `read()`: one line of status.

The part that matters later is in `main()`. When `wdtd` starts and finds the timer **already running**, an earlier instance armed it. `wdtd` then **adopts** it: it doesn't stop it and doesn't reprogram it. The timeout can't be read back from the device, so the instance that arms the timer records it in `/dev/shmem`, a RAM filesystem. The record outlives the process but not a reboot, and the hardware is reset on a reboot too.

Save this as `wdtd.c`:

```c
/* wdtd.c: a restartable watchdog resource manager serving /dev/watchdog0
 *
 *   write anything   kick the timer (the first write arms it)
 *   write "V"        stop the timer
 *   read             one line of status
 *
 *   wdtd [timeout_ms]                default 4000
 *
 * If the timer is already running when wdtd starts, an earlier instance armed it.
 * wdtd then adopts it: it neither stops nor reprograms the hardware.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include "esb.h"

#define STATE "/dev/shmem/wdtd.state"   /* RAM: survives wdtd, not a reboot */

static unsigned timeout_ms = 4000, kicks;
static int adopted;

/* The hardware can't tell us the timeout, so the instance that armed it records it. */
static void save_state(void)
{
    FILE *f = fopen(STATE, "w");
    if (f != NULL) { fprintf(f, "%u\n", timeout_ms); fclose(f); }
}

static void load_state(void)
{
    FILE *f = fopen(STATE, "r");
    if (f == NULL) return;
    if (fscanf(f, "%u", &timeout_ms) != 1) timeout_ms = 0;
    fclose(f);
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
    int st = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (st != EOK) return st;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;

    char c = 0;
    if (msg->i.nbytes > 0) resmgr_msgread(ctp, &c, 1, sizeof msg->i);
    if (c == 'V') {
        esb_stop();
        printf("wdtd: stopped by pid %d\n", ctp->info.pid);
    } else if (!esb_running()) {
        esb_arm(timeout_ms);
        save_state();
        adopted = 0;
        kicks = 0;
        printf("wdtd: armed, timeout %u ms, by pid %d\n", timeout_ms, ctp->info.pid);
    } else {
        esb_kick();
        kicks++;
    }
    _IO_SET_WRITE_NBYTES(ctp, msg->i.nbytes);
    return EOK;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int st = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (st != EOK) return st;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;

    static char line[96];     /* replied after we return, so not on the stack */
    int n = snprintf(line, sizeof line, "running=%d timeout_ms=%u kicks=%u adopted=%d\n",
                     esb_running(), timeout_ms, kicks, adopted);
    size_t left = ocb->offset < n ? (size_t)(n - ocb->offset) : 0;
    size_t len = left < msg->i.nbytes ? left : msg->i.nbytes;
    SETIOV(ctp->iov, line + ocb->offset, len);
    ocb->offset += len;
    _IO_SET_READ_NBYTES(ctp, len);
    return _RESMGR_NPARTS(len > 0 ? 1 : 0);
}

int main(int argc, char **argv)
{
    if (argc > 1) timeout_ms = (unsigned)atoi(argv[1]);
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (esb_open() == -1) { perror("wdtd: esb_open"); return 1; }

    if (esb_running()) {
        load_state();
        adopted = 1;
        printf("wdtd: adopted a running watchdog, timeout %u ms\n", timeout_ms);
    } else {
        printf("wdtd: watchdog idle; the first write arms it (%u ms)\n", timeout_ms);
    }

    dispatch_t *dpp = dispatch_create();
    static resmgr_connect_funcs_t cfuncs;
    static resmgr_io_funcs_t iofuncs;
    static iofunc_attr_t attr;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cfuncs, _RESMGR_IO_NFUNCS, &iofuncs);
    iofuncs.read = io_read;
    iofuncs.write = io_write;
    iofunc_attr_init(&attr, S_IFCHR | 0600, NULL, NULL);
    if (resmgr_attach(dpp, NULL, "/dev/watchdog0", _FTYPE_ANY, 0,
                      &cfuncs, &iofuncs, &attr) == -1) {
        perror("wdtd: resmgr_attach");
        return 1;
    }
    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        ctp = dispatch_block(ctp);
        dispatch_handler(ctp);
    }
}
```

How it fits together:

* `iofunc_func_init()` fills the connect and I/O tables with the default POSIX handlers. You replace only `read` and `write`.
* `iofunc_attr_init()` makes `/dev/watchdog0` a character device that only root can open (`0600`).
* `resmgr_attach()` registers the path. From then on, an `open("/dev/watchdog0")` anywhere in the system is a message to this process.
* The `dispatch_block()`/`dispatch_handler()` loop receives each message and calls your handler.
* `io_read()` replies with a pointer to a `static` buffer, because the reply is sent after the handler returns.

Build it on the host and copy it to the guest:

```bash
cd ~/wdtlab/src
qcc -Vgcc_ntox86_64 -O2 -Wall -Wextra -o wdtd wdtd.c esb.c -lpci
scp -P 2222 wdtd root@localhost:/tmp/
```

Try it in the ssh session. The third line arms the timer, kicks it twice and stops it, all in one go:

```bash
/tmp/wdtd & sleep 1
cat /dev/watchdog0
for i in 1 2 3; do echo k > /dev/watchdog0; done; cat /dev/watchdog0; echo V > /dev/watchdog0
cat /dev/watchdog0
slay wdtd
```

```text
wdtd: watchdog idle; the first write arms it (4000 ms)
running=0 timeout_ms=4000 kicks=0 adopted=0
wdtd: armed, timeout 4000 ms, by pid 831509
running=1 timeout_ms=4000 kicks=2 adopted=0
wdtd: stopped by pid 831509
running=0 timeout_ms=4000 kicks=2 adopted=0
```

The first `echo` armed the timer, the next two kicked it, and `V` stopped it. The pid is your shell's, because `echo` is built into the shell. Your pids will differ.

## Supervise the driver with slm
Duration: 6:00

The image already runs **slm**, which started most of the system at boot from a configuration file built into the image. To iterate without rebuilding the image, start a second slm instance with its own configuration and its own control path.

On the host, save this as `wdt.xml` and copy it, with `wdtd`, to the guest:

```xml
<SLM:system>
  <SLM:component name="wdtd">
    <SLM:command>/tmp/wdtd</SLM:command>
    <SLM:args>4000</SLM:args>
    <SLM:waitfor wait="pathname">/dev/watchdog0</SLM:waitfor>
  </SLM:component>
</SLM:system>
```

```bash
scp -P 2222 wdt.xml wdtd root@localhost:/tmp/
```

* `SLM:command` and `SLM:args` say what to run.
* `SLM:waitfor wait="pathname"` tells slm that `wdtd` is up once `/dev/watchdog0` exists. Components that depend on `wdtd` wait for that.
* By default slm restarts a component that dies (`-r restart`), at most twice per minute (`-R 2/min`).

In the ssh session, start the instance and ask it what it runs:

```bash
slm -n /dev/slm-wdt /tmp/wdt.xml & sleep 1
slmctl -n /dev/slm-wdt "active -v"
```

```text
wdtd: watchdog idle; the first write arms it (4000 ms)
wdtd  /tmp/wdtd  ACTIVE    INITIALIZED  901144
```

slm keeps running after you log out. `wdtd` inherits its standard output, so its messages appear in the session that started slm. Keep using that session for the next steps.

## Kick only on proof of work
Duration: 8:00

Now the kicker. `worker` runs a work thread that adds one to a progress counter for every unit of work it finishes. Every 500 ms the main thread checks the counter and kicks `/dev/watchdog0` **only if the counter moved**. A thread that is alive but stuck therefore stops the kicks.

To simulate a stuck work thread, create the file `/tmp/hang`. The work thread then waits in a loop, alive but making no progress, like a thread blocked on a reply that never comes.

`worker -n` is the naive version for comparison: it kicks every 500 ms, whatever the work thread is doing.

Look at `kick()`: if a `write()` fails, the worker closes the descriptor and opens `/dev/watchdog0` again on the next kick. You'll need that in the next step.

Save this as `worker.c`:

```c
/* worker.c: kick /dev/watchdog0 only while the work thread makes progress
 *   worker        kick only when the progress counter advanced since the last check
 *   worker -n     naive: kick every 500 ms whatever the work thread is doing
 *   touch /tmp/hang   hangs the work thread; rm /tmp/hang lets it go on
 */
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define HANG "/tmp/hang"

static atomic_uint progress;

static void *work(void *arg)
{
    (void)arg;
    for (;;) {
        while (access(HANG, F_OK) == 0) usleep(100 * 1000); /* alive, but stuck */
        usleep(50 * 1000);                               /* one unit of work */
        atomic_fetch_add(&progress, 1);
    }
    return NULL;
}

/* 0 kicked, -1 the driver is not there (yet). A restarted driver means a new open. */
static int kick(int *fd)
{
    if (*fd == -1) *fd = open("/dev/watchdog0", O_WRONLY);
    if (*fd == -1) return -1;
    if (write(*fd, "k", 1) == 1) return 0;
    close(*fd);
    *fd = -1;
    return -1;
}

int main(int argc, char **argv)
{
    int naive = argc > 1 && strcmp(argv[1], "-n") == 0;
    setvbuf(stdout, NULL, _IOLBF, 0);
    pthread_t t;
    pthread_create(&t, NULL, work, NULL);

    const char *said = "";
    unsigned last = 0;
    int fd = -1;
    for (;;) {
        usleep(500 * 1000);
        unsigned now = atomic_load(&progress);
        const char *state;
        if (!naive && now == last)  state = "no progress: not kicking";
        else if (kick(&fd) == 0)    state = naive ? "kicking on a timer" : "progress: kicking";
        else                        state = "no driver: retrying";
        last = now;
        if (strcmp(state, said) != 0) {                  /* print changes only */
            printf("worker: %s (progress %u)\n", state, now);
            said = state;
        }
    }
}
```

Build and copy it:

```bash
cd ~/wdtlab/src
qcc -Vgcc_ntox86_64 -O2 -Wall -Wextra -o worker worker.c
scp -P 2222 worker root@localhost:/tmp/
```

### First, the naive kicker

In the ssh session where slm is running:

```bash
/tmp/worker -n &
touch /tmp/hang
sleep 10
cat /dev/watchdog0
```

```text
wdtd: armed, timeout 4000 ms, by pid 913431
worker: kicking on a timer (progress 1)
running=1 timeout_ms=4000 kicks=18 adopted=0
```

The work thread has been stuck for ten seconds and the kicks never stopped. The watchdog can't see the hang. Clean up:

```bash
slay worker
rm /tmp/hang
echo V > /dev/watchdog0
```

### Now the gated kicker

```bash
/tmp/worker &
sleep 3
touch /tmp/hang
```

```text
wdtd: armed, timeout 4000 ms, by pid 962583
worker: progress: kicking (progress 9)
worker: no progress: not kicking (progress 59)
```

The kicks stop and, about four seconds of guest time later, the session freezes. In the console, **Ctrl-A C** and `info status` show `VM status: paused (watchdog)`. The hang was caught.

Quit QEMU and start it again. From the host, copy the programs again (files written just before the VM paused may not have reached the disk):

```bash
cd ~/wdtlab/src
scp -P 2222 wdtd worker wdt.xml root@localhost:/tmp/
```

Then log in, make sure the work thread won't hang, and start slm as before:

```bash
rm -f /tmp/hang
slm -n /dev/slm-wdt /tmp/wdt.xml &
```

## Kill the driver
Duration: 6:00

A watchdog that guards the system must outlive the process that drives it. Start the worker, then kill `wdtd` with a signal it can't catch:

```bash
/tmp/worker &
sleep 3
cat /dev/watchdog0
slay -s KILL wdtd
sleep 2
cat /dev/watchdog0
```

```text
wdtd: armed, timeout 4000 ms, by pid 606231
worker: progress: kicking (progress 9)
running=1 timeout_ms=4000 kicks=5 adopted=0
slm: Component 'wdtd' (pid 602136) terminated by uncaught signal 9
wdtd: adopted a running watchdog, timeout 4000 ms
worker: no driver: retrying (progress 68)
worker: progress: kicking (progress 78)
running=1 timeout_ms=4000 kicks=3 adopted=1
```

What happened, line by line:

1. `SIGKILL` ended `wdtd` at once. No cleanup code ran, and the hardware timer **kept counting**.
2. slm saw the death and started a new `wdtd`.
3. The new instance found the enable bit set, read the timeout from `/dev/shmem/wdtd.state`, and **adopted** the timer instead of stopping or reprogramming it.
4. The worker's next `write()` failed, because its descriptor belonged to the dead process. It opened `/dev/watchdog0` again, which now reaches the new instance, and the kicks resumed.
5. All of this happened inside the four-second timeout, so the VM is still running. Check with `info status` in the console if you like.

Compare the alternatives. A driver that stops the timer when it starts leaves the system unprotected whenever it crashes. A driver that reprograms the timer when it starts would overwrite a timeout it doesn't know. The hardware is the only reliable record that the watchdog is running, so `wdtd` reads it and adopts what it finds.

### When the driver keeps dying

slm restarts `wdtd` at most twice a minute of guest time. You already used one restart. Kill it twice more:

```bash
for i in 1 2; do slay -s KILL wdtd; sleep 2; done; slmctl -n /dev/slm-wdt "dead -v"
```

```text
slm: Component 'wdtd' (pid 630810) terminated by uncaught signal 9
wdtd: adopted a running watchdog, timeout 4000 ms
worker: no driver: retrying (progress 108)
worker: progress: kicking (progress 117)
slm: Component 'wdtd' (pid 659481) terminated by uncaught signal 9
worker: no driver: retrying (progress 147)
wdtd  /tmp/wdtd  INACTIVE  DEAD
```

The budget is spent, so slm leaves `wdtd` dead. (If more than a minute of guest time passed since the first kill, slm restarts it once more. Run the loop again.) Nobody can kick any more, and a few seconds later the VM pauses with `paused (watchdog)`. That is the design working: if software can't recover, the hardware resets the machine. On a real system you'd boot with `-action watchdog=reset`, or no `-action` at all.

## Make it part of the boot (optional)
Duration: 5:00

The second slm instance was a shortcut for development. To start `wdtd` and `worker` at every boot, add them to the image. `mkqnximage` reads extra files from `local/snippets` in the image directory.

On the host, list the binaries for the system partition. This heredoc expands `$HOME`, because the paths must be absolute:

```bash
cd ~/wdtlab/image
mkdir -p local/snippets
cat > local/snippets/system_files.custom <<EOF
[uid=0 gid=0 perms=0755] bin/wdtd=$HOME/wdtlab/src/wdtd
[uid=0 gid=0 perms=0755] bin/worker=$HOME/wdtlab/src/worker
EOF
```

Then add the two components to the system's slm configuration. Save this as `local/snippets/slm.custom`:

```xml
  <SLM:component name="wdtd">
    <SLM:depend>pci-server-patchup</SLM:depend>
    <SLM:depend state="stateless">root-fs</SLM:depend>
    <SLM:command>/system/bin/wdtd</SLM:command>
    <SLM:args>4000</SLM:args>
    <SLM:waitfor wait="pathname">/dev/watchdog0</SLM:waitfor>
  </SLM:component>

  <SLM:component name="worker">
    <SLM:depend state="stateless">wdtd</SLM:depend>
    <SLM:command>/system/bin/worker</SLM:command>
  </SLM:component>
```

Note `state="stateless"` on the worker's dependency. With a plain (stateful) dependency, slm also stops the worker whenever `wdtd` dies and starts a new one afterwards. The worker would lose its state, and in a bigger system everything that depends on the driver would restart with it.

Rebuild the image and boot it with the same QEMU command:

```bash
mkqnximage --build
```

The worker's messages now appear on the console. In the ssh session:

```bash
slmctl "active -v" | grep -E "wdtd|worker"
slay -s KILL wdtd
sleep 2
slmctl "active -v" | grep -E "wdtd|worker"
cat /dev/watchdog0
```

```text
wdtd                /system/bin/wdtd                     ACTIVE    INITIALIZED  81933
worker              /system/bin/worker                   ACTIVE    INITIALIZED  81938
wdtd                /system/bin/wdtd                     ACTIVE    INITIALIZED  532505
worker              /system/bin/worker                   ACTIVE    INITIALIZED  81938
running=1 timeout_ms=4000 kicks=3 adopted=1
```

`wdtd` has a new pid and has adopted the timer. The worker kept its pid: it was never stopped.

## Wrap-up
Duration: 2:00

You built a watchdog stack that catches a hung worker and survives the death of its own driver:

* `esb.c` arms and kicks QEMU's 6300ESB, with exact-width configuration cycles for the two registers that need them.
* `wdtd` is the only process that touches the hardware, serves `/dev/watchdog0`, and adopts a running timer when it restarts.
* slm restarts `wdtd`, and gives up after its recovery budget so the hardware can do its job.
* `worker` kicks only on proof of work, so a stuck thread stops the kicks.

### Going further

* **Owner checks.** Here any root process can kick or stop the timer. [Kickgate](https://github.com/TusharTechs/kickgate)'s `qwdtd` lets only the process that armed it (or, after a restart, the first one that kicks) do either.
* **A real API.** Replace the text protocol with `devctl()` commands, as `qwdtd` does.
* **Least privilege.** Run `wdtd` under a QNX security policy that grants only the abilities it needs (I/O privilege, the PCI device, its path), and run the worker as an unprivileged user.
* **Priorities.** Give `wdtd` and the kicker priorities above the work they supervise, and cap unprivileged priorities (`procnto -P`), so a runaway process can't starve the kicker.
* **Previous-reset flag.** The 6300ESB records that it reset the machine. Read it at boot to tell a watchdog reset from a power-on.
* **Several stuck states.** Kickgate tracks many services, each with its own progress window, and tries to restart a service before it lets the watchdog reset the machine.

### Clean up

Type `quit` in the QEMU monitor. Delete `~/wdtlab` when you're done.
