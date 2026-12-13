id: qnx-servo-bus-driver
title: Drive a robot arm's servo bus from QNX 8.0, no robot needed
summary: Write a QNX resource manager for the Feetech STS serial servo bus used by low-cost robot arms, test it against a byte-level bus emulator, and watch it handle a corrupted, noisy or unplugged bus.
categories: Drivers & Hardware, Robotics
tags: intermediate
platforms: QEMU, macOS, Linux
published: 2026-12-13
featured: false
status: published
authors: ansleyneojingyi
feedback_link: https://github.com/qnx/codelabs/issues

# Drive a robot arm's servo bus from QNX 8.0, no robot needed

## What you will build
Duration: 3:00

Low-cost robot arms such as the open-source SO-100/SO-101 move with **Feetech STS serial bus servos**. Six servos share one serial line. The computer sends a small packet to a servo id ("go to position 2600", "tell me where you are"), and that servo answers with a small packet of its own. There is no QNX driver for this bus, so in this codelab you write one.

You will build **sts-rm**, a QNX resource manager that turns the servo bus into files:

```text
/dev/sts/servo1   cat it to read the servo, echo "goal 2600" to move it, or use devctl()
/dev/sts/servo2
...
/dev/sts/bus      the driver's own counters: packets, timeouts, retries, checksum errors
```

You need **no robot and no serial adapter**. A small Python program, `sts_emu.py`, pretends to be six servos on the bus, byte for byte. You test the protocol code against it on your own computer first, then you boot QNX 8.0 in QEMU and connect a QEMU serial port to the same emulator, so the QNX driver reads and writes real serial bytes.

```text
  your computer                                  QNX 8.0 in QEMU
 +-------------------------+   serial bytes    +---------------------------+
 | sts_emu.py (6 servos)   |<----------------->| /dev/ser2 -> sts-rm        |
 |  TCP 127.0.0.1:5555     |   (QEMU UART)     |   /dev/sts/servo1..6       |
 +-------------------------+                   |   /dev/sts/bus             |
                                               | cat, echo, servo_wave.c    |
                                               +---------------------------+
```

**What you will do:**

* Read and write STS packets by hand, and write the checksum function yourself
* Make the parser survive line noise, and make transactions survive lost and corrupted replies
* Build the resource manager with `qcc` and give each servo a path in `/dev`
* Move a servo from the QNX shell with `cat` and `echo`, then from a C program with `devctl()`
* Break the bus on purpose (corrupt replies, noise, an unplugged servo) and watch the driver's counters

**What you will learn about QNX:** on QNX a driver is an ordinary process. It registers path names with `resmgr_attach()`, and the kernel delivers every `open()`, `read()`, `write()` and `devctl()` on those paths to it as a message. If it crashes, the kernel and your shell keep running. You will also use `readcond()`, a QNX call that reads from a serial port with a timeout in one step.

<aside class="positive">
This codelab is about the bus and the driver. It does not make a robot safe: a real arm also needs limits, a watchdog and an emergency stop that do not depend on this code.
</aside>

---

## Before you begin
Duration: 5:00

**For steps 2 to 7 (host only, about 25 minutes)** you need macOS or Linux with:

* a C compiler (`cc`: clang or gcc) and `make`
* Python 3.8 or newer (standard library only)
* `git`

**For steps 8 to 12 (QNX)** you also need:

* **QNX SDP 8.0 with a free non-commercial licence.** If you do not have one, follow [How to get a Free Non-commercial QNX License](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/) and install SDP 8.0 into `~/qnx800`.
* A QNX 8.0 target in QEMU made with `mkqnximage`, that you can log in to. The [QSTI on QEMU codelab](https://qnx.github.io/codelabs/setup-qsti-qemu-on-ubuntu/) shows one way.

Get the code:

```bash
git clone https://github.com/ansleyneojingyi/sts-resmgr sts-lab
cd sts-lab/src
ls
```

```text
Makefile  bus.c  bus.h  check.sh  checksum_exercise.c  servo_wave.c  sts.c
sts.h  sts_devctl.h  sts_emu.py  sts_rm.c  stsctl.c  test_sts.c
```

| File | What it is | Runs on |
|---|---|---|
| `sts.c`, `sts.h` | packet encoder and byte-at-a-time parser, pure C, no OS calls | host and QNX |
| `bus.c`, `bus.h` | opens the bus, sends a request, waits for the reply with a timeout, retries | host and QNX |
| `stsctl.c` | command-line tool that uses `bus.c` directly | host and QNX |
| `sts_rm.c` | the resource manager | QNX |
| `servo_wave.c` | a client of the resource manager that uses `devctl()` | QNX |
| `sts_emu.py` | six emulated servos on a TCP port | host |
| `check.sh` | the checker for every host step | host |

Check that everything builds and the checker runs:

```bash
make
./check.sh unit
```

```text
PASS protocol unit tests (8 cases)
----
ALL CHECKS PASSED
```

---

## How the servo bus talks
Duration: 5:00

Every packet the computer sends has the same shape:

```text
FF FF  ID  LEN  INSTR  P0 P1 ... Pn  CHK
```

* `FF FF` marks the start of a packet.
* `ID` is the servo (1 to 253; `FE` means "every servo, nobody answer").
* `LEN` is the number of parameters plus 2.
* `INSTR` is what to do: `01` PING, `02` READ, `03` WRITE, `83` SYNC_WRITE.
* `CHK = ~(ID + LEN + INSTR + P0 + ... + Pn) & 0xFF`: add the bytes after `FF FF`, invert, keep 8 bits.

The servo answers with the same shape, but where the request had `INSTR`, the reply has an **error byte** (`00` means fine).

A servo is a small table of registers. These are the ones you will use:

| Address | Size | Name | Meaning |
|---|---|---|---|
| `0x28` | 1 | TORQUE_ENABLE | 1 = the motor holds and moves; 0 = it goes limp |
| `0x2A` | 2 | GOAL_POSITION | where to go, 0..4095 ticks (4096 ticks = one turn), little-endian |
| `0x38` | 2 | PRESENT_POSITION | where it is now |
| `0x3A` | 2 | PRESENT_SPEED | ticks per second, sign in bit 15 |
| `0x3C` | 2 | PRESENT_LOAD | per mille of max torque, sign in bit 10 |

So "read servo 1's position" is a READ of 2 bytes at `0x38`:

```text
FF FF 01 04 02 38 02 BE
         |  |  |  |  +-- CHK = ~(01+04+02+38+02) = ~0x41 = 0xBE
         |  |  |  +----- read 2 bytes
         |  |  +-------- from address 0x38
         |  +----------- INSTR = READ
         +-------------- LEN = 2 parameters + 2
```

**Predict:** work out the bytes of a PING to servo 1 (no parameters), and the bytes of servo 1's answer (error byte `00`, no parameters). Write them down, then check in the next step.

---

## Talk to the emulated bus
Duration: 5:00

Start the emulator in its own terminal and leave it running:

```bash
python3 sts_emu.py -v
```

```text
sts-emu listening on 127.0.0.1:5555 servos=[1, 2, 3, 4, 5, 6]
```

In a second terminal, in `sts-lab/src`, send the PING and print the bytes both ways:

```bash
./build/host/stsctl hexping 1
```

```text
sent: FF FF 01 02 01 FB
got:  FF FF 01 02 00 FC
```

Was your prediction right? `01 + 02 + 01 = 04`, and `~04 = FB`. In the answer the error byte `00` replaces the instruction, so the sum is `03` and the checksum `FC`.

Now find the servos, read one and move it:

```bash
./build/host/stsctl scan 8
./build/host/stsctl read 1
./build/host/stsctl follow 1 2600
```

```text
found id 1
found id 2
found id 3
found id 4
found id 5
found id 6
6 servo(s) answered
id=1 pos=2048 speed=0 load=0 err=0x00
id=1 reached pos=2600 (goal 2600) after 14 reads
```

`follow` writes the goal, then reads the position until it is within 8 ticks of the goal. The emulator has no clock: every packet it handles moves each servo at most 40 ticks toward its goal. That is why the same commands always give the same output, here and later on QNX. 2600 - 2048 = 552 ticks takes 14 steps of up to 40.

The emulator terminal shows each request it decoded:

```text
sts-emu: req id=1 instr=0x02 params=3806
```

That is the READ from the previous step: address `0x38`, 6 bytes (position, speed and load in one go).

<aside class="positive">
<code>stsctl</code> reads the bus address from <code>-b</code>, or from the <code>STS_BUS</code> environment variable, or uses <code>tcp:127.0.0.1:5555</code>. On QNX you will pass a serial device such as <code>/dev/ser2</code> instead.
</aside>

---

## Exercise: write the checksum
Duration: 5:00

Open `checksum_exercise.c`. It holds an empty `sts_checksum()`:

```c
uint8_t sts_checksum(const uint8_t *p, size_t n)
{
    /* TODO(step 5): add up the n bytes p[0..n-1] (ID, LEN, INSTR/ERR and the
     * parameters), invert the sum, and keep the low 8 bits. */
    (void)p;
    (void)n;
    return 0;
}
```

`make exercise` builds `stsctl-ex` and `test_sts-ex` with **your** function instead of the one in `sts.c`. Before you write anything, run the check:

```bash
./check.sh exercise
```

```text
FAIL your sts_checksum() (unit tests below)
      | FAIL encode PING id 1 = FF FF 01 02 01 FB
      | FAIL encode READ checksum 0xBE
      | FAIL: 2 failure(s)
----
1 CHECK(S) FAILED
```

Now write the function (keep the emulator running) and run the check again until you see:

```text
PASS your sts_checksum() passes the unit tests
PASS the emulator accepts your packets
----
ALL CHECKS PASSED
```

<aside class="negative">
<strong>Hint 1:</strong> use an <code>unsigned</code> accumulator, not a <code>uint8_t</code>, and cut it to 8 bits only at the end. Both give the same answer here, but the wide sum is easier to debug.<br>
<strong>Hint 2:</strong> <code>~sum</code> flips every bit of the whole <code>unsigned</code>; the cast to <code>uint8_t</code> keeps the low 8.<br>
<strong>Answer:</strong> the reference is <code>sts_checksum()</code> at the top of <code>sts.c</code>.
</aside>

What does the emulator do with a packet whose checksum is wrong? Look at its terminal: `dropped request with bad checksum`. It does not answer at all, exactly like a real servo. Your driver must therefore treat "no answer" as a normal event, which is the next step.

---

## Survive noise, lost replies and corrupted replies
Duration: 7:00

A real servo bus is a single wire shared by six motors. Bytes get lost, flipped and added. `sts.c` and `bus.c` handle three cases:

1. **Garbage between packets.** The parser in `sts_parser_feed()` takes one byte at a time and hunts for `FF FF`. Anything else is skipped and counted in `resyncs`.
2. **A reply with a bad checksum.** The parser drops it and counts it in `chk_errors`; `sts_bus_txn()` sends the request again at once.
3. **No reply at all.** `sts_bus_txn()` waits for the reply up to `timeout_ms`, set by `DEFAULT_TIMEOUT_MS` in `bus.c` (100 milliseconds; a setting of this driver, not a measurement), then sends again. After 3 attempts it returns `-ETIMEDOUT`. It never blocks forever.

Here is the heart of `sts_bus_txn()` in `bus.c`:

```c
for (int attempt = 0; attempt < bus->max_attempts; attempt++) {
    if (attempt > 0) {
        bus->retries++;
        drain(bus);              /* drop late bytes so they can't pass for the next reply */
    }
    write_all(bus->fd, pkt, len);
    ...
    /* read until a valid reply from `id`, a corrupted reply, or the deadline */
}
return -ETIMEDOUT;
```

**Predict, before you run each command:** how many `retries` and `chk_errors` will each case show?

Stop the emulator (Ctrl-C) and start it so that every 3rd reply has a corrupted checksum:

```bash
python3 sts_emu.py --corrupt-every 3
```

```bash
./build/host/stsctl -s follow 1 2600
```

```text
id=1 reached pos=2600 (goal 2600) after 10 reads
stats: tx=16 rx=11 timeouts=0 retries=5 chk_errors=5 resync_bytes=0 stray=0
```

Five replies were corrupted, five requests were sent again, and the move still finished. Why 10 reads instead of 14? The emulator moves servos for every packet it receives, and retried requests are packets too.

Restart it with 3 bytes of line noise before every 2nd reply:

```bash
python3 sts_emu.py --noise-every 2
./build/host/stsctl -s follow 1 1500       # in the other terminal
```

```text
id=1 reached pos=1500 (goal 1500) after 14 reads
stats: tx=15 rx=15 timeouts=0 retries=0 chk_errors=0 resync_bytes=21 stray=0
```

No retries at all: the parser skipped 21 noise bytes (7 bursts of 3) and found every packet.

Finally, unplug servo 3:

```bash
python3 sts_emu.py --silent 3
./build/host/stsctl -s read 3              # in the other terminal
./build/host/stsctl scan 8
```

```text
stsctl: read id 3: Operation timed out
stats: tx=3 rx=0 timeouts=3 retries=2 chk_errors=0 resync_bytes=0 stray=0
found id 1
found id 2
found id 4
found id 5
found id 6
5 servo(s) answered
```

Three attempts, then a clean error. (On Linux the message reads `Connection timed out`; it is the same `ETIMEDOUT`.)

Run every host check in one go. Stop the emulator first; `check.sh` starts its own on a free port:

```bash
./check.sh
```

```text
PASS protocol unit tests (8 cases)
PASS PING id 1 bytes
PASS PING id 1 reply
PASS scan finds 6 servos
PASS servo 1 starts at 2048
PASS servo 1 reaches 2600
PASS servo 2 does not move with torque off
PASS absent id 9 times out after 3 attempts
PASS corrupt replies: move still completes
PASS corrupt replies: errors counted and retried
PASS line noise: move still completes
PASS line noise: parser resynced, no retries needed
PASS silent servo: clean error, not a hang
PASS silent servo: scan reports the other 5
----
ALL CHECKS PASSED
```

<aside class="positive">
The counters measure this driver, not QNX. They are the numbers you will watch on the target in step 12.
</aside>

---

## Boot QNX 8.0 with the bus on a serial port
Duration: 10:00

**From here on you need QNX SDP 8.0.** Steps run on your computer unless they say "on the target".

The emulator is a TCP server. QEMU can connect a guest serial port to a TCP server as a client, so the QNX driver will see the emulator's bytes on a UART. Start the emulator first, and let it accept QEMU's connection:

```bash
python3 sts_emu.py -v
```

Then start your target with **one extra QEMU option** for a second serial port:

```text
-serial tcp:127.0.0.1:5555
```

How to pass it: `mkqnximage`'s QEMU run script (`runimage`) appends the contents of a file named `local/qemu-options` in your image directory to the QEMU command line, so put the option there and boot as usual:

```bash
echo "-serial tcp:127.0.0.1:5555" > local/qemu-options
```

This codelab was tested on an **x86_64** target (QNX 8.0, `mkqnximage --type=qemu --arch=x86_64`, default options) under QEMU 11.1.3 on an Apple Silicon Mac. There QEMU has no hardware acceleration for an x86_64 guest, so it runs in TCG (software emulation): slower, but every output below is the same. The authors booted the image that `mkqnximage` wrote to `output/` with exactly this command line (from `qnx/codelab_lane.py` in the Lockstep repo, with its two ports fixed): the console is on the first serial port, served on TCP port 4444, and the option above is the second serial port.

```bash
qemu-system-x86_64 -accel tcg -cpu max -smp 2 -m 1G \
  -drive file=output/disk-qemu.vmdk,if=ide,id=drv0 -kernel output/ifs.bin \
  -device virtio-rng-pci,rng=rng0 -object rng-random,filename=/dev/urandom,id=rng0 \
  -nographic -monitor none \
  -chardev socket,id=con,host=127.0.0.1,port=4444,server=on,wait=on -serial chardev:con \
  -serial tcp:127.0.0.1:5555
```

QEMU waits (`wait=on`) until you attach to the console from a second terminal with `nc 127.0.0.1 4444`, then boots. Start the emulator on port 5555 first, because `-serial tcp:` connects to it at boot. On an x86_64 Linux host you can replace `-accel tcg` with `-accel kvm`. The aarch64 path below was cross-compiled but **not run** by the authors.

On an **x86_64** target the second PC serial port is COM2 (I/O port `0x2f8`, IRQ 3). If `/dev/ser2` does not exist on the target, start a second serial driver for it, on the target:

```bash
devc-ser8250 -u2 0x2f8,3
ls /dev/ser*
```

On the tested x86_64 image the default serial driver already serves COM2, so no extra command was needed:

```bash
ls /dev/ser*
```

```text
/dev/ser1  /dev/ser2
```

On an **aarch64** target, whether QEMU's `virt` board offers a second UART, and at which address, depends on your QEMU version and your image. If you cannot get a `/dev/ser2`, use the network instead of a UART: every command below takes `-b tcp:HOST:5555`, where HOST is your computer's address as the target sees it. Start the emulator with `--host 0.0.0.0` in that case so that it accepts connections from the target.

<aside class="negative">
With <code>-b tcp:...</code> the driver uses <code>poll()</code> on a socket instead of <code>readcond()</code> on a serial port. Everything else in this codelab is the same.
</aside>

Copy the sources to the target or build on your computer (next step) and copy the binaries.

---

## Build the driver with qcc and start it
Duration: 8:00

On your computer, set up the SDP environment and build for your target's architecture:

```bash
source ~/qnx800/qnxsdp-env.sh
make qnx                     # aarch64le
QNX_ARCH=x86_64 make qnx     # or, for an x86_64 target
```

```text
mkdir -p build/qnx-x86_64
qcc -Vgcc_ntox86_64 -O2 -Wall -Wextra -Werror -o build/qnx-x86_64/sts-rm sts_rm.c bus.c sts.c -lsocket   
qcc -Vgcc_ntox86_64 -O2 -Wall -Wextra -Werror -o build/qnx-x86_64/stsctl stsctl.c bus.c sts.c -lsocket   
qcc -Vgcc_ntox86_64 -O2 -Wall -Wextra -Werror -o build/qnx-x86_64/servo_wave servo_wave.c
# QNX_ARCH=aarch64le make qnx
mkdir -p build/qnx-aarch64le
qcc -Vgcc_ntoaarch64le -O2 -Wall -Wextra -Werror -o build/qnx-aarch64le/sts-rm sts_rm.c bus.c sts.c -lsocket   
qcc -Vgcc_ntoaarch64le -O2 -Wall -Wextra -Werror -o build/qnx-aarch64le/stsctl stsctl.c bus.c sts.c -lsocket   
qcc -Vgcc_ntoaarch64le -O2 -Wall -Wextra -Werror -o build/qnx-aarch64le/servo_wave servo_wave.c
```

No warnings: `-Werror` would have stopped the build. `-lsocket` is there because the `-b tcp:` fallback uses BSD sockets, which live in `libsocket` on QNX.

This builds three programs into `build/qnx-<arch>/`: `sts-rm`, `stsctl` and `servo_wave`. Copy them to the target (for example with `scp` to `/tmp`), then first talk to the bus without the driver, on the target:

```bash
cd /tmp
./stsctl -b /dev/ser2 scan 8
./stsctl -b /dev/ser2 hexping 1
```

```text
# ./stsctl -b /dev/ser2 scan 8
found id 1
found id 2
found id 3
found id 4
found id 5
found id 6
6 servo(s) answered
# ./stsctl -b /dev/ser2 hexping 1
sent: FF FF 01 02 01 FB
got:  FF FF 01 02 00 FC
```

Same bytes as on your computer: the protocol code is the same C file. Now start the resource manager, on the target:

```bash
./sts-rm -b /dev/ser2 &
ls -l /dev/sts
```

The start-up lines (in the tested run they were redirected to a file and printed with `cat`):

```text
sts-rm: /dev/sts/servo1
sts-rm: /dev/sts/servo2
sts-rm: /dev/sts/servo3
sts-rm: /dev/sts/servo4
sts-rm: /dev/sts/servo5
sts-rm: /dev/sts/servo6
sts-rm: /dev/sts/bus
sts-rm: 6 servo(s) on /dev/ser2
```

```text
# ls -l /dev/sts
total 0
crw-rw-rw-  1 root root 0,   1 bus
crw-rw-rw-  1 root root 0,   1 servo1
crw-rw-rw-  1 root root 0,   1 servo2
crw-rw-rw-  1 root root 0,   1 servo3
crw-rw-rw-  1 root root 0,   1 servo4
crw-rw-rw-  1 root root 0,   1 servo5
crw-rw-rw-  1 root root 0,   1 servo6
```

What happened in `main()` of `sts_rm.c`:

```c
iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
io_funcs.read = io_read;        /* cat /dev/sts/servo1         */
io_funcs.write = io_write;      /* echo goal 2600 > ...        */
io_funcs.devctl = io_devctl;    /* devctl(fd, DCMD_STS_..., ...) */

for (int id = 1; id <= maxid; id++) {
    if (sts_ping(&bus, (uint8_t)id) != 0)
        continue;                                   /* no servo with this id */
    snprintf(path, sizeof(path), "/dev/sts/servo%d", id);
    resmgr_attach(dpp, &rattr, path, _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &nodes[id].attr);
}
```

One `resmgr_attach()` per servo that answered a PING. Each path carries its own attribute structure, `node_t`, whose first member is the standard `iofunc_attr_t` and whose next member is the servo id. When a client reads `/dev/sts/servo3`, the library hands `io_read()` that servo's `node_t`, so one handler serves all six servos.

The driver is **single-threaded**: `dispatch_block()` takes one message at a time. Only one bus transaction is ever in flight, so the bus needs no lock, and two clients can never interleave their bytes on the wire.

On the serial path, `bus.c` waits for a reply with `readcond()`:

```c
/* return once >= 1 byte has arrived, or when `tenths` tenths of a second pass with none */
ssize_t r = readcond(bus->fd, buf, cap, 1, 0, tenths);
```

`readcond()` is a QNX call: it takes the minimum byte count and the timeout as arguments, so the driver does not have to change the port's `termios` settings before every read.

---

## Use the servos from the shell
Duration: 4:00

**Predict:** servo 1 is at 2048. What will two `cat` commands in a row print, and why are they different?

On the target:

```bash
cat /dev/sts/servo1
echo goal 2600 > /dev/sts/servo1
cat /dev/sts/servo1
cat /dev/sts/servo1
echo torque 0 > /dev/sts/servo2
echo goal 3000 > /dev/sts/servo2
cat /dev/sts/servo2
cat /dev/sts/bus
```

```text
# cat /dev/sts/servo1
id=1 pos=2048 speed=0 load=0 err=0x00
# echo goal 2600 > /dev/sts/servo1
# cat /dev/sts/servo1
id=1 pos=2088 speed=800 load=552 err=0x00
# cat /dev/sts/servo1
id=1 pos=2128 speed=800 load=512 err=0x00
# echo torque 0 > /dev/sts/servo2
# echo goal 3000 > /dev/sts/servo2
# cat /dev/sts/servo2
id=2 pos=2048 speed=0 load=0 err=0x00
# cat /dev/sts/bus
tx=13 rx=13 timeouts=0 retries=0 chk_errors=0 resync_bytes=0 stray=0
```

Every `cat` is a new transaction on the bus, and every packet moves the emulated servo up to 40 ticks, so the position climbs from one `cat` to the next. Servo 2 has torque off, so it ignores its goal.

`io_read()` asks the bus only when a read starts at offset 0 and keeps the text in the servo's `node_t`, so `cat`'s second `read()` (which gets end of file) sees the same text instead of a new, longer one.

`/dev/sts/bus` is read-only. Try writing to it:

```bash
echo hello > /dev/sts/bus
```

```text
# echo hello > /dev/sts/bus
```

The shell printed nothing, but the command failed: its exit status was 1 (recorded by the test harness), because `io_write()` returns `EPERM` for the bus node.

---

## Exercise: write a client with devctl()
Duration: 8:00

Text is handy in a shell, but a program wants typed data. `sts_devctl.h` defines three commands:

```c
#define DCMD_STS_GET_STATE  __DIOF(_DCMD_MISC, 0x51, sts_dc_state_t) /* driver -> client */
#define DCMD_STS_SET_GOAL   __DIOT(_DCMD_MISC, 0x52, uint16_t)       /* client -> driver */
#define DCMD_STS_SET_TORQUE __DIOT(_DCMD_MISC, 0x53, uint8_t)        /* client -> driver */
```

`__DIOF` means data flows **from** the driver, `__DIOT` **to** it. Write a program that opens `/dev/sts/servo1`, sends it to 2448, then 1648, then back to 2048, and after each goal calls `DCMD_STS_GET_STATE` until the position is within 8 ticks. Print one line per goal.

<aside class="negative">
<strong>Hint:</strong> <code>devctl(fd, DCMD_STS_SET_GOAL, &goal, sizeof(goal), NULL)</code> returns an error number (<code>EOK</code> on success), not -1 with <code>errno</code>.<br>
<strong>Answer:</strong> <code>servo_wave.c</code>.
</aside>

Run the reference (or yours), on the target:

```bash
./servo_wave /dev/sts/servo1
```

```text
goal 2448 -> pos 2448 after 4 reads
goal 1648 -> pos 1648 after 20 reads
goal 2048 -> pos 2048 after 10 reads
```

On the driver side, `io_devctl()` first lets `iofunc_devctl_default()` handle the standard commands, then switches on `msg->i.dcmd`. For `GET_STATE` it puts the answer after the reply header and returns it in one go:

```c
memcpy(_DEVCTL_DATA(msg->o), &out, sizeof(out));
msg->o.nbytes = sizeof(out);
return _RESMGR_PTR(ctp, &msg->o, sizeof(msg->o) + sizeof(out));
```

---

## Break the bus on purpose
Duration: 5:00

**Predict** what `cat /dev/sts/bus` will show after each of these, then try them.

1. On your computer, restart the emulator with `--corrupt-every 3`. QEMU's serial connection drops when the emulator stops, and with the plain `-serial tcp:` option **it does not come back** (tested: after an emulator restart every `cat` reports `Connection timed out`). Boot instead with a reconnecting socket for the second serial port, which QEMU 11 supports:

   ```text
   -chardev socket,id=sts,host=127.0.0.1,port=5555,reconnect-ms=1000 -serial chardev:sts
   ```

   With it, QEMU reconnected to the restarted emulator on its own (tested) and `sts-rm` kept running with the same `/dev/ser2`.
2. On the target: `echo goal 2600 > /dev/sts/servo1`, a few `cat /dev/sts/servo1`, then `cat /dev/sts/bus`.

```text
# echo goal 2600 > /dev/sts/servo1
# cat /dev/sts/servo1
id=1 pos=2088 speed=800 load=552 err=0x00
# cat /dev/sts/servo1
id=1 pos=2168 speed=800 load=472 err=0x00
# cat /dev/sts/servo1
id=1 pos=2208 speed=800 load=432 err=0x00
# cat /dev/sts/bus
tx=11 rx=10 timeouts=0 retries=1 chk_errors=1 resync_bytes=0 stray=0
```

3. Restart the emulator with `--silent 3`, then on the target: `cat /dev/sts/servo3`.

```text
# cat /dev/sts/servo3
cat: /dev/sts/servo3: Connection timed out
# cat /dev/sts/bus
tx=14 rx=10 timeouts=3 retries=3 chk_errors=1 resync_bytes=0 stray=0
```

The client got an error and its shell prompt back. The driver returned `ETIMEDOUT` to `cat` as the result of its `read()`: a resource manager reports errors to its clients exactly as a kernel driver would.

4. Kill the driver while a client has the device open: `./servo_wave /dev/sts/servo1 & slay sts-rm`.

Tested with the client's output sent to a file, so that it does not mix with the shell's job messages:

```text
# ./servo_wave /dev/sts/servo1 > /tmp/wave.out 2>&1 & slay sts-rm; sleep 2; cat /tmp/wave.out
[2] 385042
servo_wave: GET_STATE: No such process
# pidin -p sts-rm | tail -n +2 | wc -l; echo target still answering
0
target still answering
```

The driver was a process; it died, and nothing else did.

---

## Troubleshooting
Duration: 3:00

| What you see | Why | What to do |
|---|---|---|
| `cannot open bus 'tcp:127.0.0.1:5555': Connection refused` | the emulator is not running, or on another port | start `python3 sts_emu.py`; check the port it printed |
| `OSError: [Errno 48] Address already in use` from the emulator | an old emulator still holds the port | stop it, or use `--port 5560` and `-b tcp:127.0.0.1:5560` |
| `scan` finds no servos on the target | QEMU's second serial port is not connected, or the wrong `/dev/serN` | check the emulator printed `client connected`; `ls /dev/ser*` on the target |
| `scan` finds servos but `read` sometimes times out | another program is also using `/dev/ser2` (for example a shell on that port) | make sure only `sts-rm` or `stsctl` opens the port |
| on a real adapter, reads fail with `Input/output error` | some one-wire adapters echo your own request back, and the echo looks like a reply from the same id with the wrong length | read and discard as many bytes as you sent after each write (this codelab does not do it) |
| `resmgr_attach(/dev/sts/servo1): Operation not permitted` | the process lacks the ability to attach paths | run it as root on the lab target |
| `make qnx` says `qcc: command not found` | the SDP environment is not set up in this terminal | `source ~/qnx800/qnxsdp-env.sh` |
| `check.sh exercise` still fails after your change | the sum is not inverted, or it includes the two `FF` start bytes | compare with the worked example in step 3: PING id 1 must give `FB` |

---

## What you learned, and what's next
Duration: 3:00

**Check yourself:**

1. A READ of 6 bytes from address `0x38` of servo 2: what are LEN and CHK? <br>*(LEN = 2 + 2 = 4; CHK = ~(02+04+02+38+06) = ~0x46 = 0xB9)*
2. Why does the driver send a request again after a bad checksum, instead of waiting for the timeout? <br>*(The servo has already answered; waiting would only add delay. A bad reply is final.)*
3. Why does `sts-rm` need no mutex around the bus? <br>*(It is single-threaded: `dispatch_block()` hands it one message at a time.)*
4. What does a client see if the driver dies in the middle of its `devctl()`? <br>*(An error from `devctl()`; the client and the rest of the system keep running.)*
5. Why are `__DIOF` and `__DIOT` different? <br>*(They encode the direction of the data, so the library knows what to copy each way.)*

**Next steps:**

* **A real arm.** With a USB-serial adapter for Feetech servos and a QNX target that supports it, pass the adapter's device and the bus speed: `-b /dev/serusb1,baud=1000000`. (Not tested by the authors; start with torque off and the arm supported.)
* **Fewer bytes per cycle.** Add SYNC_READ and SYNC_WRITE so one packet reads or moves all six servos.
* **Who may move the arm.** Give `/dev/sts/servo*` mode `0660` and a group, or a QNX security policy type, so only your controller can write goals.
* **A watchdog.** Make the driver hold the last position (write the present position as the goal) if no client has written a goal recently.

---

## How this codelab was tested
Duration: 1:00

* Steps 2 to 7 were run from a fresh clone on macOS (Apple Silicon, Apple clang, Python 3) with `./check.sh`, which starts its own emulator on a free port and checks every output shown in those steps. All 14 checks pass, and the exercise check passes with the reference answer.
* Steps 8 to 12 were run on QNX 8.0 **x86_64** (`mkqnximage --type=qemu --arch=x86_64`, default options, the three programs placed in the image instead of copied with `scp`) under QEMU 11.1.3 in TCG mode on macOS (Apple Silicon), against `sts_emu.py` on the guest's COM2. The binaries were built with `make qnx` for x86_64 and aarch64le (both with `-Wall -Wextra -Werror`); the aarch64 target was **not** run. Every output in those steps is copied from that run's recorded console transcript.
* Counters and read counts shown here describe this driver and the emulator. Nothing in this codelab measures QNX itself.
