id: qnx-i2c-ddk-master-qemu
title: Write a QNX 8.0 I2C bus driver with the DDK, and test it with no hardware
summary: Write an I2C master driver on the QNX I2C DDK (libi2c-master), first for a simulated sensor and then for the Raspberry Pi 4's I2C controller with its registers and interrupt, all on QEMU, and watch what QNX does when a sensor is missing, a driver stops, and a driver dies.
categories: Drivers & Services, Camera & Sensors
tags: intermediate
platforms: QEMU, Ubuntu
published: 2026-12-15
featured: false
status: published
authors: Ayush Kumar
feedback_link: https://github.com/qnx/codelabs/issues

# Write a QNX 8.0 I2C bus driver with the DDK, and test it with no hardware

## What you will build
Duration: 2:00

Every I2C sensor on a QNX board is reached through an **I2C master driver**: a process that owns the bus controller and serves `/dev/i2cN`. In this codelab you write one with the QNX I2C Driver Development Kit (DDK), run it on QNX 8.0 in QEMU, and read a temperature sensor through it. You need no I2C hardware. Your first driver's "controller" is a few lines of C that answer like a TMP102 temperature sensor at address `0x48`. Your second drives a real controller design, the Raspberry Pi 4's, through its registers and its interrupt, on QEMU's model of the board.

Bringing up the I2C bus is one of the first jobs on a new board: temperature sensors, power-management chips, EEPROMs, touch controllers and camera and display links are all configured over I2C. The codelab has two parts. Part 1, about 85 minutes, runs on an x86_64 QNX target in QEMU and needs only the SDP and the DDK. Part 2, about 35 minutes and optional, runs on QEMU's Raspberry Pi 4 and needs three more things, which its first step lists. Together they take you from what the DDK expects of a driver, and what applications see when the bus or the driver fails, to a driver for a real controller, which you then compare with the one QNX ships in its Raspberry Pi 4 BSP.

![tempread, your application, opens /dev/i2cN and calls devctl(DCMD_I2C_SENDRECV): a QNX message, so the application is REPLY blocked until the driver replies. Your driver is one ordinary process: libi2c-master, from the DDK, gives it main(), the resource manager for /dev/i2cN and every standard DCMD_I2C_* devctl, and calls your function table: init(), set_slave_addr(), send(), recv(), xfer(), set_bus_speed(). You write two such drivers. In Part 1, i2c-tempsim serves /dev/i2c5 and simulates a TMP102 at 0x48 on an x86_64 QNX 8.0 target in QEMU. In the optional Part 2, i2c-bsc serves /dev/i2c1 and programs the Raspberry Pi 4 BSC's registers at 0xfe804000 and waits for interrupt 149, on QEMU's Raspberry Pi 4, to read QEMU's TMP105 at 0x48.](how-it-works.png)

**What you will do:**

* Build a QNX 8.0 target for QEMU and log in to it with SSH
* Write the driver: one table of functions is all the DDK asks of you
* Write an application that reads the sensor with the standard `DCMD_I2C_*` devctls
* See which of your functions the DDK calls for each request, and what it does when nothing answers
* Stop the driver while the application waits on it, then kill it and start it again
* Change one capability bit and predict how the DDK drives your controller differently
* Write a driver for the Raspberry Pi 4's I2C controller that programs its registers and waits for its interrupt, boot it on QEMU's Pi 4, and read a sensor model whose temperature you set

**What you will learn about QNX:**

* `libi2c-master` provides `main()`, the resource manager that serves `/dev/i2cN`, and the standard `DCMD_I2C_*` devctls. You provide only the controller, as a table of functions.
* Everything an application does with `/dev/i2c5` is a QNX message to the driver's process: while the driver does not reply, the application is **REPLY blocked** on it.
* A driver is an ordinary process: when it dies, its `/dev/i2c5` goes away, a waiting application gets an error, and the rest of the system keeps running.
* A driver reaches its controller with `mmap_device_io()` and `InterruptAttachThread()`/`InterruptWait()`, and the thread that waits for the interrupt runs at the priority of the client it serves.

<aside class="positive">
You will meet <strong>Predict</strong> boxes along the way. Decide on an answer before you run the command: being wrong, then seeing why, is how it sticks.
</aside>

Every output in this codelab was captured from a run of its commands, in order, on 14 December 2026: the build steps on Ubuntu 24.04 (x86_64) with QNX SDP 8.0, the target an x86_64 QNX 8.0 image from `mkqnximage` in QEMU 11.1. Process ids, dates and free memory will differ on yours, and paths in your home directory are shown from `~`. The Raspberry Pi 4 steps ran on QEMU 11.1's `raspi4b`, with the BSP package 0.4.0 (build 837); a script typed their console commands. The same steps were also run with an aarch64le target; see [the run record](https://github.com/shaunmortal/ferry/blob/main/ferry/codelab/i2c-ddk-master/runs/2026-12-14.md).

---

## Before you begin
Duration: 10:00

You need:

1. **QNX SDP 8.0 on a Linux x86_64 host, with a free non-commercial license.** If you do not have one yet, follow the QNX codelab [How to get a Free Non-commercial QNX License](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/), then install QNX SDP 8.0 with the QNX Software Center. The commands assume it is in `~/qnx800`.
2. **These packages**, installed with the QNX Software Center on top of the SDP 8.0 baseline. This codelab was run with all of them:
    * `com.qnx.qnx800.target.bsp.i2c`: the I2C DDK, which holds `<hw/i2c.h>` and `libi2c-master.a`
    * `com.qnx.qnx800.host.mkqnximage`: QNX's tool that builds an image for QEMU
    * `com.qnx.qnx800.target.qemuvirt`, `com.qnx.qnx800.target.driver.virtio` and `com.qnx.qnx800.target.net.devsvirtio`: drivers the QEMU image uses
3. **QEMU and an SSH client**: on Ubuntu, `sudo apt install qemu-system-x86 openssh-client`.
4. **Only for Part 2, the optional Raspberry Pi 4 steps:** the Pi 4 BSP package, `unzip`, `dtc` and QEMU 9.0 or later; "A real controller" lists them. Part 1 works without them.

Check that the DDK is where the build expects it:

```bash
source ~/qnx800/qnxsdp-env.sh
ls $QNX_TARGET/usr/include/hw/i2c.h $QNX_TARGET/x86_64/lib/libi2c-master.a
```

```text
QNX_HOST=~/qnx800/host/linux/x86_64
QNX_TARGET=~/qnx800/target/qnx
MAKEFLAGS=-I~/qnx800/target/qnx/usr/include
~/qnx800/target/qnx/usr/include/hw/i2c.h
~/qnx800/target/qnx/x86_64/lib/libi2c-master.a
```

If `ls` cannot find them, install `com.qnx.qnx800.target.bsp.i2c`. Then check QEMU:

```bash
qemu-system-x86_64 --version | head -1
```

```text
QEMU emulator version 11.1.4
```

---

## Build a QNX target and log in
Duration: 8:00

Everything this codelab makes goes into `~/i2c-lab`. It must be a new directory, because the clean-up step deletes it. Create it, with an SSH key that only this lab uses:

```bash
mkdir ~/i2c-lab &&
    ssh-keygen -q -t ed25519 -N '' -C i2c-lab -f ~/i2c-lab/id_lab
```

If `mkdir` reports `File exists`, stop and move that directory away first. Then write a small file that every terminal you use will read. It sets up the SDP and defines `on` (run a command as root on the target) and `put` (copy files to `/tmp` on the target):

```bash
cat > ~/i2c-lab/env.sh <<'EOF'
source ~/qnx800/qnxsdp-env.sh > /dev/null
LAB=~/i2c-lab
SSHOPT="-i $LAB/id_lab -o IdentitiesOnly=yes -o UserKnownHostsFile=$LAB/known_hosts"
SSHOPT="$SSHOPT -o StrictHostKeyChecking=accept-new -o LogLevel=ERROR"
on()  { ssh $SSHOPT -p 2223 root@127.0.0.1 "$@"; }
put() { scp $SSHOPT -P 2223 "$@" root@127.0.0.1:/tmp/; }
EOF
source ~/i2c-lab/env.sh
```

In a new terminal, run `source ~/i2c-lab/env.sh` again. Now build a QNX 8.0 image for QEMU, with your key allowed to log in as root:

```bash
mkdir ~/i2c-lab/target && cd ~/i2c-lab/target
mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/i2c-lab/id_lab.pub --noprompt \
    > ~/i2c-lab/mkqnximage.log
ls output/ifs.bin output/disk-qemu.vmdk
```

```text
output/disk-qemu.vmdk
output/ifs.bin
```

`mkqnximage` builds only in an empty directory or one it built before, so its log goes one level up. Boot the image. QEMU's user-mode networking forwards port 2223 on your machine to the target's SSH server, so you need no network bridge and no `sudo`:

```bash
cd ~/i2c-lab/target
qemu-system-x86_64 -smp 2 -m 1G -cpu max \
    -drive file=output/disk-qemu.vmdk,if=ide,id=drv0 \
    -netdev user,id=net0,hostfwd=tcp:127.0.0.1:2223-:22 -device virtio-net-pci,netdev=net0 \
    -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
    -kernel output/ifs.bin -display none -serial file:serial.log -monitor none \
    -pidfile qemu.pid -daemonize
for i in $(seq 60); do grep -q "Startup complete" serial.log && break; sleep 1; done
tail -2 serial.log
```

```text
Startup complete
QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
```

`-cpu max` emulates the CPU, which works on any host. On a Linux host with KVM you can use `-enable-kvm -cpu host` instead, which is faster; the run behind this codelab used `-cpu max`. If you see no `Startup complete` after a minute, read `serial.log`.

<aside>
<strong>An aarch64le target instead:</strong> build the image with <code>--arch=aarch64le</code>, build the programs with <code>-Vgcc_ntoaarch64le</code>, and boot with <code>qemu-system-aarch64 -machine virt-7.2 -cpu cortex-a57 -smp 2 -m 1G</code>, the disk as <code>-drive file=output/disk-qemu.vmdk,if=none,id=drv0 -device virtio-blk-device,drive=drv0</code>, the devices <code>virtio-net-device</code> and <code>virtio-rng-device</code> in place of <code>virtio-net-pci</code> and <code>virtio-rng-pci</code>, and every other option as above. QEMU 11 warns that <code>virt-7.2</code> is deprecated; it still boots. Every other step is the same, with the same outputs: see the run record.
</aside>

Log in, and note when the target booted: you will check later that it never rebooted.

```bash
on uname -a
on 'pidin info | head -1'
```

```text
QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
CPU:X86_64 Release:8.0.0  FreeMem:860MB/1023MB BootTime:Dec 13 22:45:03 UTC 2026
```

<aside class="positive">
<strong>Check:</strong> <code>on uname -a</code> prints a QNX 8.0.0 x86_64 line. The first <code>on</code> adds the target's host key to <code>~/i2c-lab/known_hosts</code>.
</aside>

---

## Write the driver: no main()
Duration: 5:00

A QNX resource manager usually starts in `main()`: it creates a channel, attaches a path name and loops receiving messages. An I2C master driver built on the DDK has no `main()` of its own. It links `libi2c-master`, which has `main()`, parses the options common to every I2C driver (such as `--u`, the unit number that names `/dev/i2cN`), attaches `/dev/i2cN`, and handles every `DCMD_I2C_*` devctl. It calls your code through a table of functions.

Write the first part of the driver: the simulated sensor's state, and `init()` and `fini()`.

```bash
cd ~/i2c-lab
cat > i2c-tempsim.c <<'EOF'
/*
 * i2c-tempsim: an I2C master driver for QNX 8.0, written with the I2C DDK (libi2c-master).
 * Its "controller" is simulated, with one TMP102-style temperature sensor at address 0x48,
 * so it runs on QEMU with no I2C hardware.
 *
 *   i2c-tempsim --u 5 &          -> /dev/i2c5
 *
 * libi2c-master provides main(), the resource manager at /dev/i2c<unit> and the standard
 * DCMD_I2C_* devctls. This file provides only the controller: i2c_master_getfuncs() hands
 * the library a table of functions, and the library calls them for every client request.
 * On a real board, these are the functions that would touch the controller's registers.
 */
#include <errno.h>
#include <hw/i2c.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define SENSOR_ADDR 0x48   /* where the simulated sensor answers */
#define REG_TEMP    0x00   /* temperature, read-only: 12 bits, 0.0625 C per step, left-aligned */
#define REG_CONFIG  0x01
#define REG_TLOW    0x02
#define REG_THIGH   0x03

/* Every call from libi2c-master is logged, so you can see which function serves which devctl */
#define trace(...) fprintf(stderr, "i2c-tempsim: " __VA_ARGS__)

struct tempsim {
    unsigned addr;          /* the address the next transfer goes to (set_slave_addr) */
    unsigned speed;         /* the bus speed a client asked for, in Hz */
    uint8_t pointer;        /* the sensor's register pointer: the first byte of every write */
    uint16_t regs[4];       /* the sensor's registers */
    unsigned reads;         /* temperature reads so far: each warms the sensor by 0.25 C */
};

/* What a controller reports when nobody acknowledges the address */
static const i2c_status_t ADDR_NACK = I2C_STATUS_DONE | I2C_STATUS_NACK | I2C_STATUS_ADDR_NACK;

static void *tempsim_init(int argc, char *argv[])
{
    struct tempsim *d = calloc(1, sizeof *d);

    trace("init(argc %d)", argc);       /* the options libi2c-master did not take */
    for (int i = 0; i < argc; i++) {
        fprintf(stderr, " %s", argv[i]);
    }
    fprintf(stderr, "\n");

    if (d == NULL) {
        return NULL;
    }
    d->speed = 100000;
    d->regs[REG_CONFIG] = 0x60A0;    /* the TMP102's power-on values */
    d->regs[REG_TLOW] = 0x4B00;      /* 75 C */
    d->regs[REG_THIGH] = 0x5000;     /* 80 C */
    trace("simulated controller ready, sensor at 0x%02x\n", SENSOR_ADDR);
    return d;
}

static void tempsim_fini(void *hdl)
{
    trace("fini\n");
    free(hdl);
}

static uint16_t temperature(struct tempsim *d)
{
    unsigned sixteenths = 21 * 16 + 8 + 4 * d->reads++;   /* 21.5 C, then +0.25 C a read */
    return (uint16_t)(sixteenths << 4);
}

EOF
```

* `init()` receives the command line without the options the library took, and returns a **handle**: a pointer to your controller's state, which the library passes back to every other function. Return `NULL` and the driver does not start.
* The simulated TMP102 has four 16-bit registers and a **pointer**: the first byte of every write selects the register that later reads return. Its temperature rises by 0.25 °C on every read, so you can tell each read really reached the "chip".
* `trace()` logs every call to standard error, so you can watch which function the library calls for which request.

---

## Write the driver: the bus
Duration: 6:00

These are the functions that move bytes. On a board, they would program the I2C controller's registers; here they talk to the simulated sensor.

```bash
cd ~/i2c-lab
cat >> i2c-tempsim.c <<'EOF'
/* A write: the first byte sets the pointer; two more bytes write that register */
static i2c_status_t tempsim_send(void *hdl, void *buf, unsigned int len, unsigned int stop)
{
    struct tempsim *d = hdl;
    const uint8_t *b = buf;

    trace("send(%u bytes, stop %u)\n", len, stop);
    if (d->addr != SENSOR_ADDR) {
        return ADDR_NACK;
    }
    if (len >= 1) {
        d->pointer = b[0] & 0x03;
    }
    if (len >= 3 && d->pointer != REG_TEMP) {
        d->regs[d->pointer] = (uint16_t)(b[1] << 8 | b[2]);
    }
    return I2C_STATUS_DONE;
}

/* A read: the register the pointer selects, most significant byte first */
static i2c_status_t tempsim_recv(void *hdl, void *buf, unsigned int len, unsigned int stop)
{
    struct tempsim *d = hdl;
    uint8_t *b = buf;
    uint16_t v;

    trace("recv(%u bytes, stop %u)\n", len, stop);
    if (d->addr != SENSOR_ADDR) {
        return ADDR_NACK;
    }
    v = d->pointer == REG_TEMP ? temperature(d) : d->regs[d->pointer];
    for (unsigned i = 0; i < len; i++) {
        b[i] = i % 2 == 0 ? v >> 8 : v & 0xFF;
    }
    return I2C_STATUS_DONE;
}

/* DCMD_I2C_SENDRECV: a write, a repeated start, then a read, as one transfer */
static i2c_status_t tempsim_xfer(void *const hdl, void *const sbuf, const uint32_t slen,
                                 void *const rbuf, const uint32_t rlen)
{
    i2c_status_t st = I2C_STATUS_DONE;

    trace("xfer(send %u, recv %u)\n", (unsigned)slen, (unsigned)rlen);
    if (slen != 0) {
        st = tempsim_send(hdl, sbuf, slen, rlen == 0);
    }
    if (rlen != 0 && st == I2C_STATUS_DONE) {
        st = tempsim_recv(hdl, rbuf, rlen, 1);
    }
    return st;
}

EOF
```

* `send()` and `recv()` return a **bitmask of status bits** from `<hw/i2c.h>`, not an errno value. `I2C_STATUS_DONE` (0x001) means the transfer finished. When no device acknowledges the address, a controller reports `I2C_STATUS_DONE | I2C_STATUS_NACK | I2C_STATUS_ADDR_NACK` (0x211): that is what this driver returns for any address but `0x48`.
* `stop` says whether to end with a STOP condition. With `stop` 0 the controller keeps the bus, so the next transfer starts with a **repeated start**: the usual way to write a register number and then read that register.
* `xfer()` does a write and a read as one transfer. Keep it in mind: the last step asks when the library uses it.

---

## Write the driver: the function table
Duration: 4:00

```bash
cd ~/i2c-lab
cat >> i2c-tempsim.c <<'EOF'
static int tempsim_abort(void *hdl, int rcvid)
{
    (void)hdl;
    trace("abort(rcvid %d)\n", rcvid);   /* transfers finish at once here: nothing to abort */
    return 0;
}

static int tempsim_set_slave_addr(void *hdl, unsigned int addr, i2c_addrfmt_t fmt)
{
    struct tempsim *d = hdl;

    trace("set_slave_addr(0x%02x)\n", addr);
    if (fmt != I2C_ADDRFMT_7BIT || addr > 0x7F) {
        errno = EINVAL;
        return -1;
    }
    d->addr = addr;
    return 0;
}

static int tempsim_set_bus_speed(void *hdl, unsigned int speed, unsigned int *ospeed)
{
    struct tempsim *d = hdl;

    trace("set_bus_speed(%u)\n", speed);
    if (speed == 0 || speed > 400000) {
        errno = EINVAL;
        return -1;
    }
    d->speed = speed;
    if (ospeed != NULL) {
        *ospeed = speed;
    }
    return 0;
}

static int tempsim_driver_info(void *hdl, i2c_driver_info_t *info)
{
    (void)hdl;
    trace("driver_info\n");
    info->speed_mode = I2C_SPEED_STANDARD | I2C_SPEED_FAST;
    info->addr_mode = I2C_ADDRFMT_7BIT;
    info->verbosity = 0;
    info->caps = 0;
    return 0;
}

static int tempsim_ctl(void *hdl, int cmd, void *msg, int msglen, int *nbytes, int *info)
{
    (void)hdl; (void)msg; (void)msglen; (void)nbytes; (void)info;
    trace("ctl(cmd 0x%x)\n", (unsigned)cmd);
    return ENOTTY;                   /* no driver-specific devctls */
}

static int tempsim_bus_reset(void *hdl)
{
    (void)hdl;
    trace("bus_reset\n");
    return EOK;
}

static int tempsim_version_info(i2c_libversion_t *version)
{
    version->major = I2CLIB_VERSION_MAJOR;
    version->minor = I2CLIB_VERSION_MINOR;
    version->revision = I2CLIB_REVISION;
    return 0;
}

/* The one symbol libi2c-master looks for: the table of this controller's functions */
int i2c_master_getfuncs(i2c_master_funcs_t *funcs, int tabsize)
{
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, init, tempsim_init, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, fini, tempsim_fini, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, send, tempsim_send, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, recv, tempsim_recv, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, xfer, tempsim_xfer, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, abort, tempsim_abort, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, set_slave_addr, tempsim_set_slave_addr, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, set_bus_speed, tempsim_set_bus_speed, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, driver_info, tempsim_driver_info, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, ctl, tempsim_ctl, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, bus_reset, tempsim_bus_reset, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, version_info, tempsim_version_info, tabsize);
    return 0;
}
EOF
```

* `i2c_master_getfuncs()` is the one symbol `libi2c-master` looks for. `I2C_ADD_FUNC` fills an entry only if it fits in `tabsize`, the size of the table the library was built with, so one driver works with an older or newer library. An entry you do not fill keeps the library's default: `<hw/i2c.h>` asks you to leave it unchanged, not to set it to `NULL`.
* `set_slave_addr()` stores the address the next transfer goes to. `driver_info()` reports what the controller can do: speeds, 7-bit addresses, and `caps`, which is 0 here.
* `ctl()` gets any devctl the library does not handle itself. Returning `ENOTTY` says "not supported".

---

## Write the application
Duration: 6:00

An application needs no DDK library: only `<hw/i2c.h>`, `open()` and `devctl()`. Write it:

```bash
cd ~/i2c-lab
cat > tempread.c <<'EOF'
/*
 * tempread: an application that reads a TMP102-style sensor through any QNX I2C master driver,
 * using only the standard DCMD_I2C_* devctls from <hw/i2c.h>.
 *
 *   tempread [/dev/i2c5]
 *
 * It reads the temperature three times, sets the high limit and reads it back, then talks to
 * an address where nothing answers. Exits 0 when everything behaved as expected.
 */
#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <hw/i2c.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define SENSOR 0x48
#define ABSENT 0x49

/* Write the register pointer, repeated start, read two bytes: one devctl, one transfer */
static int read_reg(int fd, unsigned addr, uint8_t reg, uint16_t *val)
{
    struct {
        i2c_sendrecv_t hdr;
        uint8_t data[2];             /* the pointer going out, the register coming back */
    } m = {.hdr = {.slave = {addr, I2C_ADDRFMT_7BIT}, .send_len = 1, .recv_len = 2, .stop = 1},
           .data = {reg}};
    int err = devctl(fd, DCMD_I2C_SENDRECV, &m, sizeof(m), NULL);

    if (err == EOK) {
        *val = (uint16_t)(m.data[0] << 8 | m.data[1]);
    }
    return err;
}

/* Write the pointer and a 16-bit value, most significant byte first */
static int write_reg(int fd, unsigned addr, uint8_t reg, uint16_t val)
{
    struct {
        i2c_send_t hdr;
        uint8_t data[3];
    } m = {.hdr = {.slave = {addr, I2C_ADDRFMT_7BIT}, .len = 3, .stop = 1},
           .data = {reg, val >> 8, val & 0xFF}};

    return devctl(fd, DCMD_I2C_SEND, &m, sizeof(m), NULL);
}

static double celsius(uint16_t raw)
{
    return (int16_t)raw / 16 * 0.0625;   /* 12 bits, left-aligned, 0.0625 C per step */
}

int main(int argc, char *argv[])
{
    const char *path = argc > 1 ? argv[1] : "/dev/i2c5";
    uint16_t v = 0;
    i2c_status_t st = 0;
    int bad = 0, err, fd;

    fd = open(path, O_RDWR);
    if (fd == -1) {
        fprintf(stderr, "tempread: open %s: %s\n", path, strerror(errno));
        return 1;
    }

    for (int i = 0; i < 3; i++) {
        err = read_reg(fd, SENSOR, 0x00, &v);
        printf("temperature  %s  raw 0x%04x  %.2f C\n", strerror(err), v, celsius(v));
        bad |= err != EOK;
    }

    err = write_reg(fd, SENSOR, 0x03, 0x1E00);                /* high limit: 30.00 C */
    bad |= err != EOK || read_reg(fd, SENSOR, 0x03, &v) != EOK || v != 0x1E00;
    printf("high limit   %s  raw 0x%04x  %.2f C\n", strerror(err), v, celsius(v));

    err = read_reg(fd, ABSENT, 0x00, &v);
    if (devctl(fd, DCMD_I2C_STATUS, &st, sizeof(st), NULL) != EOK) {
        st = 0;
    }
    printf("address 0x%02x %s (devctl returned %d), DCMD_I2C_STATUS 0x%x\n",
           ABSENT, strerror(err), err, (unsigned)st);
    bad |= err != EIO;

    close(fd);
    printf("%s\n", bad ? "FAIL" : "PASS");
    return bad;
}
EOF
```

* The message for `DCMD_I2C_SENDRECV` is a header, `i2c_sendrecv_t` (the address, how many bytes to send and to receive, and `stop`), followed by the data. One buffer goes out with the register number and comes back holding the bytes read: the `F` in its definition, `__DIOTF`, means data flows **to and from** the driver.
* `devctl()` returns `EOK` or an errno value itself. It does not return -1 and set `errno`, so test its return value.
* `DCMD_I2C_SEND` writes; `DCMD_I2C_STATUS` reads the status bits of the last transfer.

<aside class="positive">
<strong>Predict:</strong> <code>read_reg()</code> asks for one write of one byte (the register number) and one read of two bytes, in one <code>DCMD_I2C_SENDRECV</code>. Which of the driver's functions will the library call for it? Write your answer down: you will check it in two steps.
</aside>

---

## Build, copy and start the driver
Duration: 5:00

Build both programs. The driver links the DDK library, and `libsecpol`, which the library needs:

```bash
cd ~/i2c-lab
qcc -Vgcc_ntox86_64 -Wall -Wextra -Werror -o i2c-tempsim i2c-tempsim.c -l:libi2c-master.a -lsecpol
qcc -Vgcc_ntox86_64 -Wall -Wextra -Werror -o tempread tempread.c
ls i2c-tempsim tempread
```

```text
i2c-tempsim
tempread
```

Copy them to the target and start the driver as unit 5. The redirections let `on` return while the driver runs, and keep its trace in `/tmp/tempsim.log`:

```bash
cd ~/i2c-lab
put i2c-tempsim tempread
on '/tmp/i2c-tempsim --u 5 </dev/null >/dev/null 2>/tmp/tempsim.log &'
on 'waitfor /dev/i2c5 5 && ls -l /dev/i2c5 && pidin -p i2c-tempsim'
```

```text
crw-rw----  1 root root 0,   1 2026-12-13 22:45 /dev/i2c5
     pid tid name                         prio STATE          Blocked                     
  696341   1 tmp/i2c-tempsim               10r RECEIVE        1                           
```

`--u 5` is the library's option: the driver serves `/dev/i2c5`. `pidin` shows the driver's only thread in `RECEIVE` on channel 1: waiting for a message, like every idle resource manager.

---

## Read the sensor
Duration: 5:00

<aside class="positive">
<strong>Predict:</strong> the last thing <code>tempread</code> does is read from address <code>0x49</code>, where nothing answers. What will that <code>devctl()</code> return?
</aside>

```bash
on /tmp/tempread
```

```text
temperature  No error  raw 0x1580  21.50 C
temperature  No error  raw 0x15c0  21.75 C
temperature  No error  raw 0x1600  22.00 C
high limit   No error  raw 0x1e00  30.00 C
address 0x49 Input/output error (devctl returned 5), DCMD_I2C_STATUS 0x211
PASS
```

The temperature rises by 0.25 °C a read, the high limit reads back as written, and the read from `0x49` failed with `EIO`. Now look at what the driver was asked to do:

```bash
on cat /tmp/tempsim.log
```

```text
i2c-tempsim: init(argc 1) /tmp/i2c-tempsim
i2c-tempsim: simulated controller ready, sensor at 0x48
i2c-tempsim: set_bus_speed(100000)
i2c-tempsim: driver_info
i2c-tempsim: set_slave_addr(0x48)
i2c-tempsim: send(1 bytes, stop 0)
i2c-tempsim: recv(2 bytes, stop 1)
i2c-tempsim: set_slave_addr(0x48)
i2c-tempsim: send(1 bytes, stop 0)
i2c-tempsim: recv(2 bytes, stop 1)
i2c-tempsim: set_slave_addr(0x48)
i2c-tempsim: send(1 bytes, stop 0)
i2c-tempsim: recv(2 bytes, stop 1)
i2c-tempsim: set_slave_addr(0x48)
i2c-tempsim: send(3 bytes, stop 1)
i2c-tempsim: set_slave_addr(0x48)
i2c-tempsim: send(1 bytes, stop 0)
i2c-tempsim: recv(2 bytes, stop 1)
i2c-tempsim: set_slave_addr(0x49)
i2c-tempsim: send(1 bytes, stop 0)
```

Compare this with your prediction:

* **At start-up**, the library called `init()` with only the program name (it took `--u 5` itself), then `set_bus_speed(100000)` and `driver_info()`. It reads your capabilities once, when the driver starts.
* **Each `DCMD_I2C_SENDRECV`** became three calls: `set_slave_addr(0x48)`, `send()` of one byte with `stop 0`, and `recv()` of two bytes with `stop 1`. That is the repeated start. **`xfer()` was never called**, although it is in the table.
* **The `DCMD_I2C_SEND`** of the high limit became `set_slave_addr()` and one `send()` of three bytes with `stop 1`.

---

## When nothing answers
Duration: 4:00

Look at the end of the trace and at the last line `tempread` printed:

```bash
on 'tail -2 /tmp/tempsim.log'
```

```text
i2c-tempsim: set_slave_addr(0x49)
i2c-tempsim: send(1 bytes, stop 0)
```

For address `0x49` the library called `set_slave_addr(0x49)` and `send()`, and `send()` returned 0x211. The library did not call `recv()`: it stops at the first step that fails. `tempread` saw:

* `devctl()` returned 5, `EIO`. Every I2C failure reaches the application as one errno.
* `DCMD_I2C_STATUS` returned the status bits your `send()` returned: 0x211 is `I2C_STATUS_ADDR_NACK` (0x200), `I2C_STATUS_NACK` (0x010) and `I2C_STATUS_DONE` (0x001). An application that needs to tell "no device" from another failure asks for them.

---

## Everything is a message
Duration: 5:00

Stop the driver with `SIGSTOP`, then start `tempread` in the background:

```bash
on 'slay -s STOP i2c-tempsim'
on '/tmp/tempread > /tmp/tempread.out 2>&1 &'
```

<aside class="positive">
<strong>Predict:</strong> what state will <code>pidin</code> show for <code>tempread</code>, and which process will it name?
</aside>

```bash
on 'pidin -p tempread; pidin -p i2c-tempsim'
```

```text
     pid tid name                         prio STATE          Blocked                     
  938006   1 tmp/tempread                  10r REPLY          696341                      
     pid tid name                         prio STATE          Blocked                     
  696341   1 tmp/i2c-tempsim               10r STOPPED                                    
```

`tempread` is **REPLY blocked** on the driver's process id. Everything `tempread` does with `/dev/i2c5` (its `open()`, each `devctl()`, its `close()`) is a message to the driver's process, and REPLY means that process has the message but has not replied yet. `libi2c-master` receives these messages and replies for you; a stopped driver replies to nothing. Let it run again:

```bash
on 'slay -s CONT i2c-tempsim; sleep 1; cat /tmp/tempread.out'
```

```text
temperature  No error  raw 0x1640  22.25 C
temperature  No error  raw 0x1680  22.50 C
temperature  No error  raw 0x16c0  22.75 C
high limit   No error  raw 0x1e00  30.00 C
address 0x49 Input/output error (devctl returned 5), DCMD_I2C_STATUS 0x211
PASS
```

This is why an application that must keep its timing does not do bus I/O in its control loop: if the driver is slow, the application waits with it.

---

## Kill the driver
Duration: 4:00

Stop the driver again, let `tempread` block on it, and then kill the driver:

```bash
on 'slay -s STOP i2c-tempsim; /tmp/tempread > /tmp/tempread.out 2>&1 & sleep 1;
    slay -s KILL i2c-tempsim; sleep 1; cat /tmp/tempread.out'
on 'ls /dev/i2c5; /tmp/tempread'
```

```text
tempread: open /dev/i2c5: No such process
ls: /dev/i2c5: No such file or directory
tempread: open /dev/i2c5: No such file or directory
```

When the driver died, the kernel freed `tempread` from its wait with `ESRCH` ("No such process"), and `/dev/i2c5` went away with the process that served it: the next `open()` fails with `ENOENT`. Nothing else stopped. Start the driver again:

```bash
on '/tmp/i2c-tempsim --u 5 </dev/null >/dev/null 2>/tmp/tempsim.log &'
on 'waitfor /dev/i2c5 5 && /tmp/tempread | tail -1'
on 'pidin info | head -1'
```

```text
PASS
CPU:X86_64 Release:8.0.0  FreeMem:859MB/1023MB BootTime:Dec 13 22:45:03 UTC 2026
```

The boot time is the one you noted after logging in: a driver died and came back, and QNX never rebooted. On a product, QNX's System Launch and Monitor (SLM) can do this restart for you.

---

## Your turn: a controller that cannot hold the bus
Duration: 10:00

Some I2C controllers cannot keep the bus between two messages: they always end a message with a STOP, even when asked for a repeated start. `<hw/i2c.h>` has a capability bit for them, `I2C_CAPS_FORCE_STOP`. A driver that sets it in `driver_info()` asks the library to hand it a write followed by a read as one combined transfer, so the controller can make the repeated start itself.

**Your task:** make `i2c-tempsim` report `I2C_CAPS_FORCE_STOP`, rebuild it, restart it and read the sensor again.

<aside class="positive">
<strong>Predict:</strong> which functions will the library call now for each <code>DCMD_I2C_SENDRECV</code>? And for the <code>DCMD_I2C_SEND</code> of the high limit?
</aside>

**Hints**, one at a time if you need them:

1. Which of your functions tells the library what the controller can do? Find where it sets `caps`.
2. Look at where `driver_info` appears in the trace from "Read the sensor": the library asks once, at start-up. A new binary needs a new driver process.
3. `put` cannot write over the file of a program that is still running, even one that is still exiting after `slay`. Remove the old file on the target before you copy the new one.

Try it yourself first. Then compare with one solution, and with what it printed here.

### One solution

```bash
cd ~/i2c-lab
sed -i 's/info->caps = 0;/info->caps = I2C_CAPS_FORCE_STOP;/' i2c-tempsim.c
grep -n 'info->caps' i2c-tempsim.c
qcc -Vgcc_ntox86_64 -Wall -Wextra -Werror -o i2c-tempsim i2c-tempsim.c -l:libi2c-master.a -lsecpol
```

```text
168:    info->caps = I2C_CAPS_FORCE_STOP;
```

```bash
cd ~/i2c-lab
on 'slay i2c-tempsim; while [ -e /dev/i2c5 ]; do sleep 1; done; rm /tmp/i2c-tempsim'
put i2c-tempsim
on '/tmp/i2c-tempsim --u 5 </dev/null >/dev/null 2>/tmp/tempsim.log &'
on 'waitfor /dev/i2c5 5 && /tmp/tempread | tail -1'
on 'sed -n 5,12p /tmp/tempsim.log'
```

```text
PASS
i2c-tempsim: set_slave_addr(0x48)
i2c-tempsim: xfer(send 1, recv 2)
i2c-tempsim: send(1 bytes, stop 0)
i2c-tempsim: recv(2 bytes, stop 1)
i2c-tempsim: set_slave_addr(0x48)
i2c-tempsim: xfer(send 1, recv 2)
i2c-tempsim: send(1 bytes, stop 0)
i2c-tempsim: recv(2 bytes, stop 1)
```

The first line waits until the old driver no longer serves `/dev/i2c5`, then removes its file. Without the `rm`, a run of this step failed with `scp: dest open "/tmp/i2c-tempsim": Failure`, and the old driver binary started again: a program that is still exiting holds its file, and `scp` cannot write over it, while `rm` only removes the name. Each `DCMD_I2C_SENDRECV` now reaches your `xfer()`. The `send()` and `recv()` lines under it are this driver's own `xfer()` calling them; a real controller's `xfer()` would program one combined write-then-read instead. The three-byte write still goes to `send()`: there is nothing to combine.

Put the line back if you like: `sed -i 's/info->caps = I2C_CAPS_FORCE_STOP;/info->caps = 0;/' i2c-tempsim.c`.

---

## A real controller: the Raspberry Pi 4's, in QEMU
Duration: 6:00

This step starts Part 2, which is optional: about 35 minutes, with the three things listed below. If you stop after Part 1, go on to "Common mistakes".

So far the controller was a few lines of C. QEMU also models the Raspberry Pi 4 (the `raspi4b` machine), down to the registers of its I2C controllers and the interrupts they raise, and it can put chip models written by QEMU's developers on their buses. One of them is the TMP105, a sibling of the TMP102 with its registers at the same four addresses. In the next steps you write `i2c-bsc`, a driver for the Pi 4's I2C controller, boot QNX with it on QEMU's Pi 4, and read the TMP105 with the same `tempread`, unchanged.

The Pi 4's I2C controller is the **BSC** (Broadcom Serial Controller), described in "BCM2711 ARM Peripherals", the SoC's public datasheet. Your driver uses six of its registers:

| Offset | Register | What your driver does with it |
|---|---|---|
| 0x00 | `C`, control | `I2CEN` enables the controller, `ST` starts a transfer, `READ` makes it a read, `CLEAR` empties the FIFO. `INTT`, `INTR` and `INTD` choose what raises the interrupt: the FIFO needing writing, needing reading, or the transfer being done. |
| 0x04 | `S`, status | `TXD`: the FIFO can take a byte to send. `RXD`: it holds a received byte. `DONE`: the transfer is over. `ERR`: the slave did not acknowledge its address. Writing 1 clears `DONE` and `ERR`. |
| 0x08 | `DLEN` | How many bytes the transfer moves. |
| 0x0c | `A` | The slave address. |
| 0x10 | `FIFO` | One byte in or out per access. |
| 0x14 | `DIV` | The clock divider: SCL is the 500 MHz core clock divided by `DIV`. |

A transfer: write `A` and `DLEN`, then `C` with `I2CEN` and `ST` (and `READ` for a read). The controller then raises its interrupt while its FIFO needs writing or reading, and when the transfer is done.

You need three more things:

* **The Raspberry Pi 4 BSP**: install `com.qnx.qnx800.bsp.hw.raspberrypi_bcm2711_rpi4` with the QNX Software Center, with the same free license. It puts a zip in `~/qnx800/bsp` that holds the Pi 4's startup program and console driver.
* **`unzip` and the device tree compiler**: on Ubuntu, `sudo apt install unzip device-tree-compiler`.
* **QEMU 9.0 or later** for `aarch64`, which has the `raspi4b` machine: on Ubuntu the package is `qemu-system-arm`. Ubuntu 24.04's QEMU is 8.2 and does not have `raspi4b`; use a later Ubuntu release or a QEMU built from source.

```bash
ls ~/qnx800/bsp/BSP_raspberrypi-bcm2711-rpi4_*.zip
```

```text
~/qnx800/bsp/BSP_raspberrypi-bcm2711-rpi4_be-800_SVN1032634_JBN837.zip
```

```bash
qemu-system-aarch64 -machine help | grep raspi4b
dtc --version
```

```text
raspi4b              Raspberry Pi 4B (revision 1.5)
Version: DTC 1.8.1
```

---

## Write the BSC driver
Duration: 8:00

`i2c-bsc.c` keeps the shape of `i2c-tempsim.c`: the same table, and `send()` and `recv()` returning the same status bits. The simulated sensor goes; registers and an interrupt come in. First, the registers, `init()` and `fini()`:

```bash
cd ~/i2c-lab
cat > i2c-bsc.c <<'EOF'
/*
 * i2c-bsc: an I2C master driver for QNX 8.0 on the Raspberry Pi 4's I2C controller, the BSC,
 * written with the I2C DDK (libi2c-master). It is i2c-tempsim with the simulated sensor taken
 * out: send() and recv() program the controller's registers and wait for its interrupt.
 *
 *   i2c-bsc --u 1 &          -> /dev/i2c1, served by BSC1
 *
 * Registers and bits: "BCM2711 ARM Peripherals", chapter 3 (BSC). Run here on QEMU's model of
 * the Raspberry Pi 4 (-M raspi4b), not on a board.
 */
#include <errno.h>
#include <hw/i2c.h>
#include <hw/inout.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <time.h>

#define BSC1_BASE   0xfe804000u     /* BSC1's registers, as the BCM2711 maps them for the CPU */
#define BSC1_IRQ    149             /* its interrupt: 96 + 53, as the BSP's bcm2711.h numbers it */
#define REGS_LEN    0x20
#define CORE_CLOCK  500000000u      /* the clock the BSC divides to make SCL */
#define TIMEOUT_NS  100000000ull    /* give up on a transfer after 100 ms */

#define C     0x00     /* control */
#define S     0x04     /* status */
#define DLEN  0x08     /* how many bytes to transfer */
#define A     0x0c     /* the slave address */
#define FIFO  0x10     /* data in and out, one byte per access */
#define DIV   0x14     /* clock divider */

#define C_I2CEN  0x8000     /* controller enabled */
#define C_INTR   0x0400     /* interrupt while the receive FIFO needs reading */
#define C_INTT   0x0200     /* interrupt while the transmit FIFO needs writing */
#define C_INTD   0x0100     /* interrupt when the transfer is done */
#define C_ST     0x0080     /* start a transfer */
#define C_CLEAR  0x0030     /* empty the FIFO */
#define C_READ   0x0001     /* the transfer is a read */
#define S_CLKT   0x0200     /* the slave stretched the clock too long */
#define S_ERR    0x0100     /* the slave did not acknowledge its address */
#define S_RXD    0x0020     /* the FIFO holds received data */
#define S_TXD    0x0010     /* the FIFO can take data to send */
#define S_DONE   0x0002     /* the transfer is over */

#define trace(...) fprintf(stderr, "i2c-bsc: " __VA_ARGS__)

struct bsc {
    uintptr_t regs;         /* the controller's registers, mapped into this process */
    int iid;                /* this thread's attachment to the controller's interrupt */
    unsigned addr;          /* the address the next transfer goes to (set_slave_addr) */
};

static const i2c_status_t ADDR_NACK = I2C_STATUS_DONE | I2C_STATUS_NACK | I2C_STATUS_ADDR_NACK;

static uint32_t rd(struct bsc *d, unsigned reg)
{
    return in32(d->regs + reg);
}

static void wr(struct bsc *d, unsigned reg, uint32_t val)
{
    out32(d->regs + reg, val);
}

static void *bsc_init(int argc, char *argv[])
{
    struct bsc *d = calloc(1, sizeof *d);

    (void)argc; (void)argv;
    if (d == NULL) {
        return NULL;
    }
    d->regs = mmap_device_io(REGS_LEN, BSC1_BASE);
    if (d->regs == (uintptr_t)MAP_FAILED) {
        perror("i2c-bsc: mmap_device_io");
        free(d);
        return NULL;
    }
    wr(d, C, C_CLEAR);                       /* disabled, interrupts off, FIFO empty */
    wr(d, S, S_CLKT | S_ERR | S_DONE);       /* these three clear when you write 1 */

    /* The library serves every request from this thread, so this thread waits for the interrupt */
    d->iid = InterruptAttachThread(BSC1_IRQ, _NTO_INTR_FLAGS_NO_UNMASK);
    if (d->iid == -1) {
        perror("i2c-bsc: InterruptAttachThread");
        munmap_device_io(d->regs, REGS_LEN);
        free(d);
        return NULL;
    }
    trace("init: BSC1 registers at 0x%x, interrupt %d\n", BSC1_BASE, BSC1_IRQ);
    return d;
}

static void bsc_fini(void *hdl)
{
    struct bsc *d = hdl;

    wr(d, C, C_CLEAR);
    InterruptDetach(d->iid);
    munmap_device_io(d->regs, REGS_LEN);
    free(d);
}

EOF
```

* `mmap_device_io()` maps the controller's registers into the driver's address space, and `in32()` and `out32()` from `<hw/inout.h>` read and write them. BSC1's registers are at physical address `0xfe804000` and its interrupt is 149: the numbers QNX's own BSP uses for BSC1.
* `InterruptAttachThread()` makes the calling thread the one that waits for the controller's interrupt. `init()` can do it for `send()` and `recv()` because `libi2c-master` calls all of them on one thread: `pidin` showed `i2c-tempsim` with only one. With `_NTO_INTR_FLAGS_NO_UNMASK` the interrupt stays masked until the driver first waits for it.

Then a transfer, and the table:

```bash
cd ~/i2c-lab
cat >> i2c-bsc.c <<'EOF'
/* Move what the FIFO can move now. Returns the bytes done so far. */
static unsigned move_data(struct bsc *d, uint8_t *buf, unsigned len, unsigned done, int read)
{
    while (done < len && (rd(d, S) & (read ? S_RXD : S_TXD))) {
        if (read) {
            buf[done++] = (uint8_t)rd(d, FIFO);
        } else {
            wr(d, FIFO, buf[done++]);
        }
    }
    return done;
}

/* One transfer: start it, then do what the status register asks at each interrupt */
static i2c_status_t transfer(struct bsc *d, uint8_t *buf, unsigned len, int read)
{
    uint64_t timeout;
    unsigned done = 0, irqs = 0;
    uint32_t s;
    i2c_status_t st;

    wr(d, S, S_CLKT | S_ERR | S_DONE);
    wr(d, A, d->addr);
    wr(d, DLEN, len);
    wr(d, C, C_I2CEN | C_ST | C_CLEAR | C_INTD | (read ? C_READ | C_INTR : C_INTT));
    for (;;) {
        timeout = TIMEOUT_NS;
        TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_INTR, NULL, &timeout, NULL);
        if (InterruptWait(_NTO_INTR_WAIT_FLAGS_UNMASK, NULL) == -1) {
            break;                           /* ETIMEDOUT: no interrupt in 100 ms */
        }
        irqs++;
        if (rd(d, S) & (S_ERR | S_CLKT)) {
            break;
        }
        done = move_data(d, buf, len, done, read);
        if (rd(d, S) & S_DONE) {
            done = move_data(d, buf, len, done, read);   /* a read may leave bytes in the FIFO */
            break;
        }
    }
    s = rd(d, S);
    wr(d, C, C_CLEAR);                       /* interrupts off, controller off until the next one */
    wr(d, S, S_CLKT | S_ERR | S_DONE);

    if (s & S_ERR) {
        st = ADDR_NACK;
    } else if ((s & S_DONE) && done == len) {
        st = I2C_STATUS_DONE;
    } else {
        st = I2C_STATUS_DONE | I2C_STATUS_ERROR;
    }
    trace("%s %u bytes at 0x%02x: %u interrupt(s), S 0x%03x, %u bytes moved, status 0x%x\n",
          read ? "read" : "write", len, d->addr, irqs, (unsigned)s, done, (unsigned)st);
    return st;
}

static i2c_status_t bsc_send(void *hdl, void *buf, unsigned int len, unsigned int stop)
{
    (void)stop;                              /* the BSC ends every transfer with a STOP */
    return transfer(hdl, buf, len, 0);
}

static i2c_status_t bsc_recv(void *hdl, void *buf, unsigned int len, unsigned int stop)
{
    (void)stop;
    return transfer(hdl, buf, len, 1);
}

static int bsc_set_slave_addr(void *hdl, unsigned int addr, i2c_addrfmt_t fmt)
{
    struct bsc *d = hdl;

    if (fmt != I2C_ADDRFMT_7BIT || addr > 0x7F) {
        errno = EINVAL;
        return -1;
    }
    d->addr = addr;
    return 0;
}

static int bsc_set_bus_speed(void *hdl, unsigned int speed, unsigned int *ospeed)
{
    struct bsc *d = hdl;
    unsigned div;

    if (speed == 0 || speed > 400000) {
        errno = EINVAL;
        return -1;
    }
    div = (CORE_CLOCK + speed - 1) / speed;  /* round up: never faster than asked */
    div += div & 1;                          /* the BSC uses an even divider */
    wr(d, DIV, div);
    trace("set_bus_speed(%u): DIV %u, SCL %u Hz\n", speed, div, CORE_CLOCK / div);
    if (ospeed != NULL) {
        *ospeed = CORE_CLOCK / div;
    }
    return 0;
}

static int bsc_driver_info(void *hdl, i2c_driver_info_t *info)
{
    (void)hdl;
    info->speed_mode = I2C_SPEED_STANDARD | I2C_SPEED_FAST;
    info->addr_mode = I2C_ADDRFMT_7BIT;
    info->verbosity = 0;
    info->caps = 0;
    return 0;
}

static int bsc_version_info(i2c_libversion_t *version)
{
    version->major = I2CLIB_VERSION_MAJOR;
    version->minor = I2CLIB_VERSION_MINOR;
    version->revision = I2CLIB_REVISION;
    return 0;
}

/* Eight entries, as in QNX's own i2c-bcm2711: the library's defaults serve the rest */
int i2c_master_getfuncs(i2c_master_funcs_t *funcs, int tabsize)
{
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, init, bsc_init, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, fini, bsc_fini, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, send, bsc_send, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, recv, bsc_recv, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, set_slave_addr, bsc_set_slave_addr, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, set_bus_speed, bsc_set_bus_speed, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, driver_info, bsc_driver_info, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, version_info, bsc_version_info, tabsize);
    return 0;
}
EOF
```

* `transfer()` starts the controller and waits in `InterruptWait()`. `_NTO_INTR_WAIT_FLAGS_UNMASK` unmasks the interrupt as the wait begins; when it fires, the kernel masks it again and wakes the thread. The thread reads `S` and does what it says: fill the FIFO, empty it, or stop at `DONE` or `ERR`. `TimerTimeout()` limits each wait to 100 ms.
* At the end it writes `C` with `I2CEN` off, so the controller raises no interrupt until the next transfer. (QEMU's model also starts a transfer on any write to `C` that has `I2CEN` set.)
* `ERR` becomes the same 0x211 that `i2c-tempsim` returned: the datasheet describes `ERR` as the slave not acknowledging its address.
* `stop` is ignored, because the BSC ends every transfer with a STOP: it is a controller that cannot hold the bus. The TMP105 keeps its pointer across a STOP, so a write and then a read still read the register the write chose.
* The table has eight entries. `xfer`, `abort`, `ctl` and `bus_reset` are left out, so the library's defaults serve them.

---

## Build a Raspberry Pi 4 image
Duration: 6:00

Build the driver and `tempread` for the Pi 4's 64-bit ARM cores, and unpack the BSP:

```bash
mkdir ~/i2c-lab/pi && cd ~/i2c-lab
qcc -Vgcc_ntoaarch64le -Wall -Wextra -Werror -o pi/i2c-bsc i2c-bsc.c -l:libi2c-master.a -lsecpol
qcc -Vgcc_ntoaarch64le -Wall -Wextra -Werror -o pi/tempread tempread.c
unzip -q ~/qnx800/bsp/BSP_raspberrypi-bcm2711-rpi4_*.zip -d pi/bsp
ls pi/i2c-bsc pi/tempread pi/bsp/prebuilt/aarch64le/boot/sys/startup-bcm2711-rpi4
```

```text
pi/bsp/prebuilt/aarch64le/boot/sys/startup-bcm2711-rpi4
pi/i2c-bsc
pi/tempread
```

The image needs no network and no disk: `mkifs` packs the BSP's startup program, the kernel, a shell on the console and your two programs into one file. Write its build file and make the image:

```bash
cd ~/i2c-lab/pi
cat > pi.build <<'EOF'
[image=0x80000]
[virtual=aarch64le,raw] boot = {
    startup-bcm2711-rpi4 -v -D miniuart -u reg -r 0,4096,1
    [module=gicv2] PATH=/proc/boot:/bin LD_LIBRARY_PATH=/proc/boot procnto-smp-instr
}
[+script] startup-script = {
    procmgr_symlink ../../proc/boot/ldqnx-64.so.2 /usr/lib/ldqnx-64.so.2
    slogger2
    pipe
    devc-serminiuart -b115200 -c500000000 -e -F -u1 0xfe215000,125
    waitfor /dev/ser1
    reopen /dev/ser1
    [+session] ksh &
}
[uid=0 gid=0]
[type=link] /bin/sh=/proc/boot/ksh
[type=link] /tmp=/dev/shmem
[type=link] /dev/console=/dev/ser1
ldqnx-64.so.2
libc.so.6
libgcc_s.so.1
libsecpol.so.1
libslog2.so.1
libfsnotify.so.1
libm.so.3
libz.so.2
slogger2
pipe
devc-serminiuart
ksh
pidin
on
slay
waitfor
toybox
[type=link] /bin/cat=/proc/boot/toybox
[type=link] /bin/ls=/proc/boot/toybox
[type=link] /bin/sleep=/proc/boot/toybox
[type=link] /bin/tail=/proc/boot/toybox
i2c-bsc=./i2c-bsc
tempread=./tempread
EOF
mkifs -r bsp/prebuilt pi.build pi.ifs
ls pi.ifs
```

```text
pi.ifs
```

* `-r bsp/prebuilt` lets `mkifs` find the BSP's `startup-bcm2711-rpi4` and `devc-serminiuart`; everything else comes from the SDP. The startup and console options are the ones in the BSP's own `images/rpi4.build`, but without `-W 2500`, which arms the watchdog: QEMU's Pi 4 resets as soon as the watchdog is armed.
* `[+session] ksh` puts a shell on the console. `pipe` serves the shell's pipes, `on` runs a program at a priority you choose, and `toybox` provides `cat`, `ls`, `sleep` and `tail`.

QEMU's Pi 4 also needs a device tree, which the startup program reads: without one it stops at once with `ERROR: No FDT data found`. One that gives the RAM below 1 GB is enough:

```bash
cd ~/i2c-lab/pi
cat > pi.dts <<'EOF'
/dts-v1/;
/ {
    compatible = "raspberrypi,4-model-b", "brcm,bcm2711";
    #address-cells = <2>;
    #size-cells = <1>;
    memory@0 {
        device_type = "memory";
        reg = <0 0 0x3b400000>;
    };
    chosen { };
};
EOF
dtc -q -I dts -O dtb -o pi.dtb pi.dts && ls pi.dtb
```

```text
pi.dtb
```

---

## Boot the Pi 4 and read a real controller
Duration: 8:00

Boot it in a new terminal, which becomes the Pi's console. `-device tmp105` puts QEMU's TMP105 model on BSC1's bus, at address `0x48`:

```bash
cd ~/i2c-lab/pi
qemu-system-aarch64 -M raspi4b -kernel pi.ifs -dtb pi.dtb -display none \
    -serial null -serial mon:stdio -device tmp105,id=tmp0,bus=i2c-bus.1,address=0x48
```

The startup program reports on the CPUs and the memory it found. Its last lines, and the shell's prompt:

```text
System page at phys:0000000000015000 user:ffffff8040208000 kern:ffffff8040204000
Starting next program at vffffff80600724d0
# 
```

The console is the Pi's second serial port, the mini UART. QEMU shares the terminal with its monitor: press Ctrl-A then C to switch between the two, and Ctrl-A then X to quit QEMU. At the `#` prompt, start your driver as unit 1 and read the sensor:

```bash
i2c-bsc --u 1 2>/tmp/bsc.log &
waitfor /dev/i2c1 5 && tempread /dev/i2c1
```

```text
# i2c-bsc --u 1 2>/tmp/bsc.log &
[1] 6
# waitfor /dev/i2c1 5 && tempread /dev/i2c1
temperature  No error  raw 0x0000  0.00 C
temperature  No error  raw 0x0000  0.00 C
temperature  No error  raw 0x0000  0.00 C
high limit   No error  raw 0x1e00  30.00 C
address 0x49 Input/output error (devctl returned 5), DCMD_I2C_STATUS 0x211
PASS
[1] + Done                 i2c-bsc --u 1 2> /tmp/bsc.log 
```

`tempread` passed, unchanged: the same devctls, now through a controller with registers and an interrupt. QEMU's TMP105 starts at 0 °C, and address `0x49` failed with `EIO` and 0x211 as before. The shell reports the driver's job `Done` although the driver keeps running: `libi2c-master` makes the driver a daemon with `procmgr_daemon()`, and to the shell that looks like its child ending. Now the trace:

```bash
cat /tmp/bsc.log
```

```text
# cat /tmp/bsc.log
i2c-bsc: init: BSC1 registers at 0xfe804000, interrupt 149
i2c-bsc: set_bus_speed(100000): DIV 5000, SCL 100000 Hz
i2c-bsc: write 1 bytes at 0x48: 1 interrupt(s), S 0x052, 1 bytes moved, status 0x1
i2c-bsc: read 2 bytes at 0x48: 1 interrupt(s), S 0x052, 2 bytes moved, status 0x1
i2c-bsc: write 1 bytes at 0x48: 1 interrupt(s), S 0x052, 1 bytes moved, status 0x1
i2c-bsc: read 2 bytes at 0x48: 1 interrupt(s), S 0x052, 2 bytes moved, status 0x1
i2c-bsc: write 1 bytes at 0x48: 1 interrupt(s), S 0x052, 1 bytes moved, status 0x1
i2c-bsc: read 2 bytes at 0x48: 1 interrupt(s), S 0x052, 2 bytes moved, status 0x1
i2c-bsc: write 3 bytes at 0x48: 1 interrupt(s), S 0x052, 3 bytes moved, status 0x1
i2c-bsc: write 1 bytes at 0x48: 1 interrupt(s), S 0x052, 1 bytes moved, status 0x1
i2c-bsc: read 2 bytes at 0x48: 1 interrupt(s), S 0x052, 2 bytes moved, status 0x1
i2c-bsc: write 1 bytes at 0x49: 1 interrupt(s), S 0x155, 0 bytes moved, status 0x211
```

* `set_bus_speed(100000)` set `DIV` to 5000: 500 MHz / 5000 is 100 kHz.
* Each transfer took one interrupt and ended with `S` 0x052: `DONE` (0x002), with the FIFO empty (`TXE`, 0x040) and able to take data (`TXD`, 0x010). QEMU's model moves each byte the moment the driver touches the FIFO, so at the first interrupt the driver can finish the whole transfer. A real BSC at 100 kHz takes about 90 µs a byte, so on a board the driver would wait for more interrupts: that is what the loop is for.
* At `0x49`, `S` was 0x155: `ERR` (0x100) with the transfer still active (`TA`, 0x001) and nothing moved. That is the address NACK, now reported by the controller.

<aside class="positive">
<strong>Predict:</strong> next you set the TMP105 to 31.25 °C. What temperature will <code>tempread</code> print?
</aside>

Press Ctrl-A then C to reach QEMU's monitor, set the model's temperature (in thousandths of a degree), and press Ctrl-A then C again to go back to the console:

```bash
qom-set /machine/peripheral/tmp0 temperature 31250
```

```bash
tempread /dev/i2c1
```

```text
# tempread /dev/i2c1
temperature  No error  raw 0x1f00  31.00 C
temperature  No error  raw 0x1f00  31.00 C
temperature  No error  raw 0x1f00  31.00 C
high limit   No error  raw 0x1e00  30.00 C
address 0x49 Input/output error (devctl returned 5), DCMD_I2C_STATUS 0x211
PASS
```

31.00 °C, not 31.25 °C. Your driver is right: the TMP105 starts at 9-bit resolution, 0.5 °C a step, until its configuration register asks for more, and QEMU's model does the same. The TMP102 that `i2c-tempsim` simulated converts 12 bits from power-up. A real chip, or a faithful model of one, follows its datasheet and not your expectations.

`i2c-bsc` has been run on QEMU's model only, not on a Raspberry Pi 4.

---

## Compare with QNX's own driver
Duration: 5:00

QNX publishes its Raspberry Pi 4 BSP on GitHub under the Apache 2.0 license, including the source of its I2C driver for the same controller, `i2c-bcm2711`, built on the same `libi2c-master`: [src/hardware/i2c/bcm2711](https://github.com/qnx/bsp_raspberrypi-bcm2711-rpi4/tree/0e193945ce81c39845ebaec915d6b538bc5a8461/src/hardware/i2c/bcm2711). The links below are to one commit, so the files stay as described.

| | `i2c-bsc`, yours | `i2c-bcm2711`, QNX's |
|---|---|---|
| The table | 8 entries | The same 8 ([`lib.c`](https://github.com/qnx/bsp_raspberrypi-bcm2711-rpi4/blob/0e193945ce81c39845ebaec915d6b538bc5a8461/src/hardware/i2c/bcm2711/lib.c)) |
| Registers | `mmap_device_io()` in `init()`, at a fixed address | The same ([`init.c`](https://github.com/qnx/bsp_raspberrypi-bcm2711-rpi4/blob/0e193945ce81c39845ebaec915d6b538bc5a8461/src/hardware/i2c/bcm2711/init.c)), with the address and the interrupt from its `-p` and `-i` options |
| The interrupt | The library's own thread waits in `InterruptWait()`, inside `send()` and `recv()` | A thread of its own, attached with `InterruptAttachThread()`, loops in `InterruptWait()`, moves the data and wakes `send()` and `recv()` with a condition variable ([`wait.c`](https://github.com/qnx/bsp_raspberrypi-bcm2711-rpi4/blob/0e193945ce81c39845ebaec915d6b538bc5a8461/src/hardware/i2c/bcm2711/wait.c)) |
| `send()` | Starts the transfer, then fills the FIFO at each interrupt | Fills the FIFO, then starts the transfer ([`send.c`](https://github.com/qnx/bsp_raspberrypi-bcm2711-rpi4/blob/0e193945ce81c39845ebaec915d6b538bc5a8461/src/hardware/i2c/bcm2711/send.c)) |
| The timeout | 100 ms a wait | Worked out from the length and the bus speed ([`wait.c`](https://github.com/qnx/bsp_raspberrypi-bcm2711-rpi4/blob/0e193945ce81c39845ebaec915d6b538bc5a8461/src/hardware/i2c/bcm2711/wait.c)) |
| `set_bus_speed()` | `DIV` = 500 MHz / speed, rounded up to even | 500 MHz / speed ([`bus_speed.c`](https://github.com/qnx/bsp_raspberrypi-bcm2711-rpi4/blob/0e193945ce81c39845ebaec915d6b538bc5a8461/src/hardware/i2c/bcm2711/bus_speed.c)) |
| No acknowledge | 0x211 | `I2C_STATUS_NACK` ([`wait.c`](https://github.com/qnx/bsp_raspberrypi-bcm2711-rpi4/blob/0e193945ce81c39845ebaec915d6b538bc5a8461/src/hardware/i2c/bcm2711/wait.c)) |

<aside class="positive">
<strong>Find it in the source:</strong> <code>i2c-bcm2711</code>'s interrupt thread sets its own priority: find where. Then predict: when a client running at priority 40 asks your driver for a transfer, at what priority does your driver wait for the interrupt?
</aside>

Find out. Stop the driver, so that it holds the request, and send it one from a `tempread` started at priority 40 with `on -p 40`:

```bash
slay -s STOP i2c-bsc
on -p 40 tempread /dev/i2c1 > /tmp/t.out & sleep 1; pidin -p i2c-bsc; pidin -p tempread
slay -s CONT i2c-bsc; sleep 1; tail -1 /tmp/t.out
```

```text
# slay -s STOP i2c-bsc
# on -p 40 tempread /dev/i2c1 > /tmp/t.out & sleep 1; pidin -p i2c-bsc; pidin -p tempread
[1] 45063
     pid tid name                         prio STATE          Blocked                     
       6   1 proc/boot/i2c-bsc             40r STOPPED                                    
     pid tid name                         prio STATE          Blocked                     
   45063   1 proc/boot/tempread            40r REPLY          6                           
# slay -s CONT i2c-bsc; sleep 1; tail -1 /tmp/t.out
PASS
[1] + Done                 on -p 40 tempread /dev/i2c1 > /tmp/t.out 
```

The driver's thread now shows priority 40, the same as `tempread`: when a QNX server thread receives a message, it takes the sending thread's priority. Your driver waits for its interrupt in that thread, so it waits at the priority of the client it serves, and a low-priority client's transfer waits at low priority. [`wait.c`](https://github.com/qnx/bsp_raspberrypi-bcm2711-rpi4/blob/0e193945ce81c39845ebaec915d6b538bc5a8461/src/hardware/i2c/bcm2711/wait.c) instead calls `pthread_setschedprio()` to run QNX's interrupt thread at one fixed priority, 21, whoever asked.

One more difference matters on QEMU: its model drops bytes written to the FIFO before a transfer starts, and QNX's driver fills the FIFO first. `i2c-bcm2711` as shipped needs changes to work on QEMU's Pi 4, while yours was written for the model and has not met the chip. A model is not the chip: what works on one still has to be tried on the other.

---

## Common mistakes
Duration: 4:00

Each of these was tried on the same target.

**Leaving out `-lsecpol`.** The link fails. `libi2c-master`'s `main()` attaches `/dev/i2cN` with `secpol_resmgr_attach()` and switches to the driver's security policy type with `secpol_transition_type()`, so it needs `libsecpol`:

```text
$ qcc -Vgcc_ntox86_64 -o /tmp/no-secpol i2c-tempsim.c -l:libi2c-master.a 2>&1 |
>     grep -o 'undefined reference to .*'
undefined reference to `secpol_close'
undefined reference to `secpol_open'
undefined reference to `secpol_resmgr_attach'
undefined reference to `secpol_transition_type'
undefined reference to `secpol_close'
```

**Returning 0 for success.** `send()` and `recv()` return status bits, and 0 is not `I2C_STATUS_DONE`, so the library takes it as a failure. With `send()`'s success path changed to `return 0;` (the first `return I2C_STATUS_DONE;` in the file), every transfer reached the application as `EIO`:

```text
temperature  Input/output error  raw 0x0000  0.00 C
temperature  Input/output error  raw 0x0000  0.00 C
temperature  Input/output error  raw 0x0000  0.00 C
high limit   Input/output error  raw 0x0000  0.00 C
address 0x49 Input/output error (devctl returned 5), DCMD_I2C_STATUS 0x211
FAIL
```

**Testing `devctl()` for -1.** `devctl()` returns the errno value itself. `if (devctl(...) == -1)` never sees the `EIO` above.

**Starting a second driver on the same unit.** QNX lets two processes attach the same path name, and new `open()`s go to the newer one. Try it: start a second driver on unit 5, read the sensor, and count the transfers each one served:

```bash
on '/tmp/i2c-tempsim --u 5 </dev/null >/dev/null 2>/tmp/second.log &'
on 'sleep 2; /tmp/tempread | tail -1; pidin -p i2c-tempsim'
on 'echo first: $(grep -c set_slave_addr /tmp/tempsim.log), second: $(grep -c set_slave_addr /tmp/second.log)'
on 'slay i2c-tempsim'
```

```text
PASS
     pid tid name                         prio STATE          Blocked                     
 1425429   1 tmp/i2c-tempsim               10r RECEIVE        1                           
 1552406   1 tmp/i2c-tempsim               10r RECEIVE        1                           
first: 6, second: 6
```

The first driver's count is what it served before the second one started; every new transfer went to the second. `slay` stopped both. Before you start a driver, check with `pidin -p` that no other one serves that unit.

**Counting on `fini()`.** When `slay` ended the driver in these runs, its trace had no `fini` line. Do not leave the controller in a state that only `fini()` can make safe.

---

## Check your understanding
Duration: 4:00

1. A driver's `driver_info()` reports `caps` 0. Which of its functions does `libi2c-master` call for one `DCMD_I2C_SENDRECV`?
2. A driver's `send()` returns `I2C_STATUS_DONE | I2C_STATUS_NACK | I2C_STATUS_ADDR_NACK`. What does the application's `devctl()` return, and how can it tell that no device answered?
3. `pidin` shows an application `REPLY` blocked on a process. What is that process, and what two events can free the application?
4. Why does the driver's link line need `-lsecpol`?
5. You change `driver_info()` and copy the new binary over the old one while the driver runs. When does the library see the change?
6. (Part 2) Why can `i2c-bsc`'s `init()` attach the interrupt that `send()` and `recv()` wait for?
7. (Part 2) You set QEMU's TMP105 to 31.25 °C and `tempread` prints 31.00 °C. Is the driver wrong?

**Answers:**

1. `set_slave_addr()`, then `send()` with `stop` 0, then `recv()` with `stop` 1. `xfer()` is used only when `caps` has `I2C_CAPS_FORCE_STOP`.
2. `EIO`. `DCMD_I2C_STATUS` then returns 0x211, and `I2C_STATUS_ADDR_NACK` (0x200) says the address was not acknowledged.
3. The driver serving the path the application used. The driver replying (as after `SIGCONT`), or the driver dying, which fails the call with `ESRCH`.
4. `libi2c-master` attaches `/dev/i2cN` with `secpol_resmgr_attach()` and calls `secpol_transition_type()`.
5. Only when the new binary is started: the library calls `driver_info()` once, at start-up.
6. `libi2c-master` calls `init()` and every `send()` and `recv()` on the same, single thread, and `InterruptAttachThread()` makes the calling thread the one that waits.
7. No. The TMP105 starts at 9-bit resolution, 0.5 °C a step, and QEMU's model follows the datasheet.

---

## Clean up, and where to go next
Duration: 2:00

If you did Part 2, press Ctrl-A, then X, in the Raspberry Pi 4's terminal to quit QEMU there. Then stop the x86_64 target and delete the lab:

```bash
kill $(cat ~/i2c-lab/target/qemu.pid)
rm -rf ~/i2c-lab
```

**From one controller to another,** the shape stayed the same and only the function bodies changed: `init()` maps the registers and attaches the interrupt, `send()` and `recv()` program the controller and wait for it, and `set_bus_speed()` sets its clock divider. The library, `/dev/i2cN`, the devctls and `tempread` stayed as they were.

**Next steps:**

* Try `i2c-bsc` on a Raspberry Pi 4, in place of the BSP's `i2c-bcm2711`; it has not been run on a board.
* Run the driver under SLM, so QNX restarts it when it dies.
* Give it its own security policy type: the library already calls `secpol_transition_type()` for you.
* See Linux I2C sensor drivers, unchanged, use a QNX I2C master driver like this one: [Ferry](https://github.com/shaunmortal/ferry).
