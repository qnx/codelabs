id: ghostboard-no-hardware
title: Run QNX's Raspberry Pi Hardware Samples with No Hardware
summary: Run QNX's own hardware samples and its Raspberry Pi 4 I2C driver on QNX 8.0 in QEMU with virtual parts, break the parts on purpose, fix a real bug in a sample, and watch QNX's message passing at work.
categories: Getting Started, Camera & Sensors
tags: beginner
platforms: QEMU
published: 2026-12-10
featured: false
status: published
authors: Mohit Rawat
feedback_link: https://github.com/qnx/codelabs/issues

# Run QNX's Raspberry Pi Hardware Samples with No Hardware

## Overview
Duration: 3:00

**Source code on GitHub:** [github.com/Mohit242-bit/ghostboard](https://github.com/Mohit242-bit/ghostboard)

This codelab teaches one task: testing QNX hardware code when you have no hardware.

<video id="Gm_jJzPqmbQ"></video>

By the end of this codelab, QNX's own temperature sample will have printed a temperature that is wrong, you will have fixed it in C, and your version will refuse to print it:

```
Temp: 24.50°C, Humidity: 45.00%
SHT3X: CRC mismatch, reading discarded
```

You need no Raspberry Pi, no breadboard and no sensor. You run QNX's [Raspberry Pi hardware samples](https://github.com/qnx/Raspberry-Pi-Hardware-Component-Samples), unchanged, on QNX 8.0 in QEMU. **GhostBoard** provides three drivers on the same device paths as the Raspberry Pi's, with virtual parts behind them:

![Each QNX sample opens a /dev path. ghostd answers /dev/gpio/msg, i2c-ghost and spi-ghost answer the I2C and SPI paths and forward to ghostd, which holds the virtual parts](diagram-system.png)

### What you will do
1. Meet the virtual board: the processes and paths behind it
2. Blink an LED and press a button
3. Read a light sensor and change what it sees, then plant a bug in its program and watch the check catch it
4. Unplug a sensor and add electrical noise
5. Fix the temperature sample and prove the fix with a test
6. Crash a driver, then freeze one and find who is waiting for whom
7. Run QNX's own Raspberry Pi 4 I2C driver on a model of the Pi's I2C controller, and make two of its defects happen on command
8. Check your work with a script, then, if you like, fix a hang in QNX's ultrasonic sample on your own

### What you will learn about QNX
- A driver is an ordinary process, reached through a path in `/dev`
- A button press reaches a program as a pulse
- System Launch and Monitor (SLM) restarts a driver that dies
- `pidin` shows which process is blocked on which
- How a QNX I2C driver works its controller: registers through `in32()` and `out32()`, and an interrupt thread that waits in `InterruptWait()`
- `TimerTimeout()` puts a time limit on a kernel call that blocks

### What you'll need
- A QNX Everywhere license for SDP 8.0 ([get one](https://www.qnx.com/products/everywhere/))
- QNX SDP 8.0 installed on a Linux x86_64 host
- QEMU (`qemu-system-x86_64`), Python 3, git, curl and an SSH client
- About 6 GB of free disk space
- About an hour and a half, and 15 minutes more for the optional step "Make it yours"

<aside class="negative">
QNX SDP 8.0 does not run on macOS or on ARM hosts. See the QNX documentation for supported hosts.
</aside>

<aside class="positive">
To see what each step looks like before you install anything, open the <a href="https://mohit242-bit.github.io/ghostboard/demo/">recorded QNX sessions</a>. They replay in any browser.
</aside>

<aside class="positive">
<strong>If you use an AI assistant:</strong> GhostBoard includes an MCP server, so an assistant such as Claude Code can work the virtual board itself. It can start a board, install and run a program on QNX, change what a sensor senses, inject a fault, read the bus log and grade a sample with the fault campaign. Open the repository in the assistant: the <code>.mcp.json</code> in its root registers the server, <code>tools/ghost_mcp.py</code>, which acts only on your QNX virtual machine. Tell the assistant three facts about QNX 8.0 that assistants often get wrong. Build with <code>qcc -Vgcc_ntox86_64</code> after sourcing <code>qnxsdp-env.sh</code>, not with <code>gcc</code>. A QNX driver is a process, which a program reaches with <code>open()</code> on its path and then <code>devctl()</code> or <code>MsgSend()</code>. And <code>TimerTimeout()</code> limits how long a blocking kernel call waits.
</aside>

## Get the code
Duration: 3:00

```bash
git clone https://github.com/Mohit242-bit/ghostboard.git
cd ghostboard
source ~/qnx800/qnxsdp-env.sh
tools/fetch-third-party.sh
```

The last command downloads QNX's hardware samples at a pinned commit. GhostBoard does not copy them into its own repository.

Adjust the path in the third command if you installed SDP somewhere other than `~/qnx800`.

## Build
Duration: 4:00

```bash
make
make samples
```

`make` builds three QNX programs with `qcc`:

| Program | What it is |
|---|---|
| `ghostd` | Owns `/dev/gpio/msg`, holds the virtual parts, and serves the web page |
| `i2c-ghost` | A virtual I2C controller, built on the QNX I2C driver framework |
| `spi-ghost` | A virtual SPI controller, built on the QNX SPI driver framework |

`make samples` compiles QNX's own sample programs without changing them.

## Boot QNX
Duration: 5:00

```bash
tools/ghost up
tools/ghost deploy
```

The first run builds a QNX 8.0 image with `mkqnximage` and boots it in QEMU, which takes a few minutes. SSH and the web page are forwarded to `127.0.0.1` only.

<aside class="negative">
If <code>tools/ghost up</code> says it cannot reach the target, look at <code>.dev/serial.log</code>. It holds the QNX boot messages. The step "Troubleshooting" near the end lists more.
</aside>

## Meet the virtual board
Duration: 4:00

Before running a sample, look at what you booted. Load a *board*, a text file that says which virtual parts are wired to which pins and bus addresses:

```bash
tools/ghost start led-blink
```

```
GhostBoard running with board 'led-blink' (supervised by SLM).
```

`tools/ghost sh` runs a command on QNX over SSH. Ask which system this is:

```bash
tools/ghost sh 'uname -a'
```

```
QNX noname 8.0.0 2026/06/05-16:26:03EDT x86pc x86_64
```

QNX 8.0, on a virtual x86_64 PC. Now list the processes that make up the board, with the arguments each one was started with:

```bash
tools/ghost sh 'pidin ar' | grep -e slm -e ghostd -e i2c- -e spi-
```

```
108544022 /data/ghostboard/bin/slm /data/ghostboard/slm.xml
108556309 ghostd -b /data/ghostboard/boards/led-blink.conf -U 1100:1100
108556312 i2c-ghost -b 1
108556313 spi-ghost -c /data/ghostboard/boards/spi.conf
```

Your process IDs will differ. There are four ordinary processes. `slm`, QNX's System Launch and Monitor, started the other three and watches them. `ghostd` read the board file, and `-U 1100:1100` tells it to give up root once it has registered its path. Each driver registered a path in `/dev`, the same path QNX's drivers register on a Raspberry Pi:

```bash
tools/ghost sh 'ls /dev/gpio /dev/i2c1 /dev/io-spi/spi0'
```

```
/dev/i2c1

/dev/gpio:
msg

/dev/io-spi/spi0:
dev0
dev1
```

`ghostd` answers `/dev/gpio/msg`, `i2c-ghost` answers `/dev/i2c1`, and `spi-ghost` answers SPI bus 0, with one device for each of its two chip selects. A program that opens one of these paths and sends a message reaches the process behind it. On QNX that is all a driver is.

GhostBoard has 26 types of part, from an LED to a two-wheeled robot. List them:

```bash
tools/ghost parts | python3 -c 'import json, sys; [print(p["type"], "-", p["summary"]) for p in json.load(sys.stdin)]'
```

```
led - Single LED on one GPIO pin
rgbled - Four-wire RGB LED on three GPIO pins
relay - Relay module switching a load (active=low for low-triggered modules)
button - Push button to ground (or to 3V3 with active=high)
pir - PIR motion sensor (HC-SR501 style digital output)
...
```

The files in `boards/` wire some of them up, most of them to match one of QNX's hardware samples.

## Blink an LED
Duration: 4:00

Load a board with one LED on GPIO 16 and run QNX's `led-blink` sample:

```bash
tools/ghost start led-blink
tools/ghost tty /data/ghostboard/samples/led-blink
```

Open <http://127.0.0.1:8080/> in a browser. The LED on GPIO 16 blinks once a second. Press Ctrl+C in the terminal to stop the program.

![The bench page: GPIO 16 set as an output and high, and the LED on it lit](bench-led.png)

The sample is the same program you would run on a Raspberry Pi. It opens `/dev/gpio/msg` and sends a message that says "set pin 16". On a real Pi a hardware driver receives that message. Here `ghostd` receives it and changes a pin in memory.

## Press a button
Duration: 4:00

```bash
tools/ghost start led-button
tools/ghost tty /data/ghostboard/samples/led-button
```

This is what happens when you press it:

![The sample asks ghostd to tell it when GPIO 20 changes, receives a pulse when you press, and sets GPIO 16 high](diagram-pulse.png)

In the browser, hold down the button's **press** key: the LED lights. Let go: it goes out. The program asked QNX to send it a *pulse*, a small message that needs no reply, whenever the button's pin changes. Pressing the button sends one pulse and releasing it sends another, and the program toggles the LED on each.

You can also press the button from another terminal, here for 120 ms:

```bash
tools/ghost set btn1 click 120
```

## Read a sensor
Duration: 7:00

```bash
tools/ghost start light-sensor-bh1750
tools/ghost tty /data/ghostboard/samples/light-sensor-bh1750
```

The program prints `lux: 300`. Move the **light** slider in the browser and the number changes. The page's log shows what crossed the bus, for example `i2c1 0x23 light: read [01 68]`. The sensor reports 1.2 counts per lux, so 0x0168 = 360 counts = 300 lux.

![The BH1750 light sensor on the bench, with its slider, and the I2C transfers in the log](bench-light.png)

### Break the program, not the hardware

A test bench is useful only if a wrong program fails on it. Plant a bug that is easy to make: leave the datasheet's 1.2 factor out of QNX's light sensor sample. Build it the way `make samples` builds QNX's samples, and put it on the target in place of the real one:

```bash
mkdir -p work
sed 's|return lux / 1.2;|return lux;|' third_party/hcs/light-sensor-bh-1750/c/src/light-sensor-bh-1750.c \
    > work/light-sensor-bh1750.c
qcc -Vgcc_ntox86_64 -O1 -Ithird_party/hcs/common/rpi_i2c/public \
    -o work/light-sensor-bh1750 work/light-sensor-bh1750.c third_party/hcs/common/rpi_i2c/rpi_i2c.c
tools/ghost put work/light-sensor-bh1750
tests/conformance/run.py light-sensor-bh1750
```

The check fails: it sets the light to 300 lux and waits for `lux: 300`, and the program prints `lux: 360`. Put QNX's sample back, and the check passes again:

```bash
tools/ghost put build/x86_64/samples/light-sensor-bh1750
tests/conformance/run.py light-sensor-bh1750
```

`tests/conformance/plant.py` does this for 18 bugs in 17 of QNX's samples, from a part on the wrong pin to a register at the wrong address. GhostBoard's checks catch 17. The one they miss reads distances 0.9 % short, inside the ultrasonic check's 3 cm.

## Break the hardware
Duration: 5:00

Real parts fail. A wire works loose, or noise corrupts a bit. GhostBoard can do this on purpose.

With the light-sensor program still running, choose **unplug** in the sensor's fault menu in the browser, or run `tools/ghost fault light unplugged`. The next transfer is not acknowledged. QNX's I2C library prints `error with devctl: Input/output error`, the program prints `Failed to read bytes` and `Failed to read lux`, and it exits. One loose wire ends it. Choose **healthy** again to plug the sensor back in.

Now try noise on a sensor that sends a checksum:

```bash
tools/ghost start temp-humidity-sht3x
tools/ghost tty /data/ghostboard/samples/temp-humidity-sht3x
```

In another terminal:

```bash
tools/ghost fault climate bitflip 0.3
```

About one reading in three now has one bit flipped. Watch the output: now and then a wrong temperature appears, printed as if it were real. The bench log marks each damaged reading `CHECKSUM WRONG`.

![The SHT3x with noise injected: a red outline on the part, and CHECKSUM WRONG in the log next to the damaged reading](bench-noise.png)

The SHT3x sends a CRC with each value, so a program can tell a damaged reading from a good one. This sample never checks it. Stop it with Ctrl+C, and leave the noise on.

## Fix QNX's sample
Duration: 10:00

Each reading from the SHT3x is six bytes: two bytes of temperature and their CRC, then two bytes of humidity and their CRC. The sample's own comment names the CRC bytes, but its code never checks them. Add the check.

![Six bytes: temperature, its CRC, humidity, its CRC. One flipped bit turns 6D into 4D, which the CRC byte no longer matches](diagram-crc.png)

Copy the sample's source file:

```bash
mkdir -p work
cp third_party/hcs/temp-humidity-sht3x/c/src/temp-humidity-sht3x.c work/my-sht3x.c
```

Open `work/my-sht3x.c`. Just above the line `SHT3XData sht3x_read() {`, add the CRC from the SHT3x datasheet: polynomial 0x31, starting value 0xFF.

```c
// CRC-8 from the SHT3x datasheet (section 4.12): polynomial 0x31, initial value 0xFF.
static uint8_t sht3x_crc8(const uint8_t *data, int len) {
    uint8_t crc = 0xFF;
    for (int i = 0; i < len; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}
```

Then, inside `sht3x_read()`, find the block that prints `SHT3X: Failed to read data`. Right after that block, before the temperature is converted, add:

```c
    // Each value is followed by its CRC. A reading damaged on the bus is discarded, not printed.
    if (sht3x_crc8(&rawData[0], 2) != rawData[2] || sht3x_crc8(&rawData[3], 2) != rawData[5]) {
        printf("SHT3X: CRC mismatch, reading discarded\n");
        data.valid = 0;
        return data;
    }
```

Build it with `qcc`, the way `make samples` builds QNX's samples, and copy it to the target:

```bash
qcc -Vgcc_ntox86_64 -O1 -Ithird_party/hcs/common/rpi_i2c/public \
    -o work/my-sht3x work/my-sht3x.c third_party/hcs/common/rpi_i2c/rpi_i2c.c
tools/ghost put work/my-sht3x
```

Run it, with the noise still on:

```bash
tools/ghost tty /data/ghostboard/samples/my-sht3x
```

```
Temp: 24.50°C, Humidity: 45.00%
Temp: 24.50°C, Humidity: 45.00%
SHT3X: CRC mismatch, reading discarded
SHT3X: Failed to get valid reading
Temp: 24.50°C, Humidity: 45.00%
SHT3X: CRC mismatch, reading discarded
SHT3X: Failed to get valid reading
Temp: 24.50°C, Humidity: 45.00%
```

Every damaged reading is now thrown away, and every temperature printed is right.

### Prove it with a test

A GhostBoard *scenario* is a text file that says what to do to the hardware and what to expect. Save this as `work/crc.scn`:

```
board temp-humidity-sht3x
run my-sht3x
expect output ~ Temp: 24\.50 within 5
set climate fault_seed 7
set climate fault_rate 1
set climate fault bitflip
expect output ~ CRC mismatch, reading discarded within 5
set climate fault none
set climate temp 30
expect output ~ Temp: 30\.00 within 5
```

It starts the program on a healthy sensor, injects noise into every reading and expects the program to discard them, then removes the noise, warms the room to 30 °C and expects the program to see it. Run it:

```bash
tests/conformance/scenario.py work/crc.scn
```

```
PASS crc.scn                            2.5s
```

Now change `run my-sht3x` to `run temp-humidity-sht3x`, QNX's original, and run it again:

```
FAIL crc.scn                            crc.scn:7: expect output ~ CRC mismatch, reading discarded within 5 -> timed out waiting for: output ~ CRC mismatch, reading discarded
```

The test fails on the original and passes on the fix. It needs no sensor, so it can run on every change.

<aside class="positive">
This is a real bug. GhostBoard found it in QNX's sample, and the same fix was sent to QNX as <a href="https://github.com/qnx/Raspberry-Pi-Hardware-Component-Samples/pull/4">a pull request</a>.
</aside>

## Crash a driver
Duration: 4:00

On QNX a driver runs as a process, outside the kernel. If it dies, the rest of the system keeps running, and a supervisor can start it again. GhostBoard runs its three drivers under QNX's **System Launch and Monitor** (`slm`), configured to restart any of them that exits.

Start a temperature sensor and a program that reads it once a second:

```bash
tools/ghost start chip-mcp9808
tools/ghost tty /data/ghostboard/samples/mcp9808
```

In another terminal, kill the I2C driver the hard way:

```bash
tools/ghost crash i2c-ghost
```

The program's next read fails, and it prints `mcp9808: read failed`, along with `Bad file descriptor` messages from the I2C library: its connection was to the process that just died. SLM starts a new `i2c-ghost` within about a second. The program closes the bus, opens it again on its next read, and goes back to printing `25.0000 C`. Nothing else on the system noticed.

<aside class="positive">
<code>mcp9808</code> is a small example in the GhostBoard repository (<code>examples/chip-demo</code>). It calls <code>smbus_cleanup()</code> after a failed read, so the next read opens the bus again. It is built against a copy of QNX's I2C client library with a fix that lets it reopen the bus after a driver restart.
</aside>

## Freeze a driver
Duration: 5:00

A driver that crashes is easy to notice. A driver that stops answering is harder: nothing dies and nothing is logged, and every program that needs it just waits. On QNX you can see exactly who is waiting for whom.

![my-sht3x is REPLY blocked on i2c-ghost, which is REPLY blocked on the stopped ghostd](diagram-freeze.png)

Start the SHT3x program, healthy this time:

```bash
tools/ghost start temp-humidity-sht3x
tools/ghost tty /data/ghostboard/samples/my-sht3x
```

In another terminal, freeze `ghostd`, the process that holds the virtual sensor:

```bash
tools/ghost freeze ghostd
```

The readings stop. Ask QNX what each process is doing:

```bash
tools/ghost sh 'pidin -F "%a %b %N %J %B" | grep -e my-sht3x -e ghostd -e i2c-ghost'
```

```
22245399   1 ghostd             RECEIVE        2
22245399   2 ghostd             MUTEX          (0x25e7fc2068) 22245399-05 #
22245399   3 ghostd             STOPPED
22245399   4 ghostd             REPLY          163853
22245399   5 ghostd             STOPPED
22245400   1 i2c-ghost          REPLY          22245399
22282261   1 my-sht3x           REPLY          22245400
```

The columns are the process ID, the thread, the name, the state, and what the thread is blocked on. Your process IDs will differ.

Read it from the bottom. `my-sht3x` sent its I2C read to process 22245400, `i2c-ghost`, and is waiting for the answer: it is *REPLY blocked*. `i2c-ghost` passed the transfer on to process 22245399, `ghostd`, and is waiting too. `ghostd` itself is frozen: its threads are `STOPPED`, or still blocked where they were when it froze. On QNX, sending a message is like calling a function in another process: the sender waits until the receiver replies, and `pidin` shows every call that has not returned yet.

GhostBoard can follow the chain for you:

```bash
tools/ghost why my-sht3x
```

```
my-sht3x (pid 22282261) is waiting for i2c-ghost (pid 22245400) to reply.
i2c-ghost (pid 22245400) is waiting for ghostd (pid 22245399) to reply.
ghostd (pid 22245399) is stopped. Everything that waits for it waits until it continues (SIGCONT).
```

It reads the same `pidin` output and follows each `SEND` or `REPLY` blocked thread to the process it is waiting for. If the chain comes back to a process already in it, it reports a deadlock.

Let `ghostd` go on:

```bash
tools/ghost thaw ghostd
```

The program prints its next reading as if nothing had happened. Nothing was lost: each message was still waiting for its reply.

<aside class="positive">
This is how you find out why a QNX system hangs: follow the chain of blocked processes in <code>pidin</code> to the one at the end.
</aside>

## Run QNX's own Pi 4 I2C driver
Duration: 10:00

So far `i2c-ghost`, GhostBoard's own thin driver, has answered `/dev/i2c1`. On a Raspberry Pi 4 it is QNX's driver `i2c-bcm2711`, from QNX's [board support package for the Pi 4](https://github.com/qnx/bsp_raspberrypi-bcm2711-rpi4). That driver works the Pi's I2C controller, the BSC, through its registers. GhostBoard can run it, unchanged, on a model of that controller:

![The sample opens /dev/i2c1, served by i2c-bcm2711 from QNX. Its register reads and writes and its interrupt waits go through bsc_shim.h to the BSC1 model, which passes the bytes to ghostd](diagram-bsp.png)

Build it and copy it to the target:

```bash
make bsp
tools/ghost deploy
```

`make bsp` downloads the driver's source from QNX's repository at a pinned commit and checks the SHA-256 of every file. Then it builds the driver twice with `qcc`: as QNX published it, and with GhostBoard's fixes for the two defects you are about to see. Each of the driver's source files is compiled with `-include src/bsp/bsc_shim.h`. That header sends the driver's register reads and writes, `in32()` and `out32()`, and its interrupt waits, `InterruptWait()`, to the controller model in `src/bsp/bsc.c`. No line of QNX's driver is changed.

Start the light-sensor board with QNX's driver in place of `i2c-ghost`, and look at who serves `/dev/i2c1` now:

```bash
GHOST_I2C=bsp tools/ghost start light-sensor-bh1750
tools/ghost sh 'pidin ar' | grep i2c-
```

```
107532312 i2c-bcm2711 -p 0xfe804000
```

`0xfe804000` is the address of the BSC1 controller's registers on a Pi 4. Run the sample:

```bash
tools/ghost tty /data/ghostboard/samples/light-sensor-bh1750
```

It prints `lux: 300`, as before: the same program and the same path, now through QNX's real driver and a model of the silicon.

### A sensor that holds the clock too long

An I2C sensor may hold the clock line low while it gets its data ready. If it holds it too long, the controller gives up and sets the `CLKT` bit, *clock stretch timeout*, in its status register. With the sample still running, in another terminal:

```bash
tools/ghost bsc clkt
tools/ghost set light lux 1234
```

Every transfer now ends in a clock stretch timeout, and the light is 1234 lux. The sample keeps printing:

```
lux: 300
lux: 300
lux: 300
```

There is no error. The driver reports each failed read as a success, and the sample prints the last reading it had. This is defect P:

![Bits 9 to 0 of the status register. The driver reads it through the mask 0x1FF, which keeps bits 8 to 0, then tests for CLKT, which is bit 9, so the test is never true](diagram-clkt.png)

Remove the fault:

```bash
tools/ghost bsc none
```

The sample prints `lux: 1234` at once. Stop it with Ctrl+C.

### A thread that runs late

On a busy system, a higher-priority thread can hold up the driver's thread at any moment. `tools/ghost bsc preempt 2000` holds it for 2 ms just after it starts a transfer:

```bash
tools/ghost set light lux 300
tools/ghost bsc preempt 2000
tools/ghost run light-sensor-bh1750 2
```

`tools/ghost run` runs a program on QNX for a number of seconds and prints what it printed:

```
error with devctl: Input/output error
Failed to write byte
```

The bench page tells a different story. The newest entry in its log is `i2c1 0x23 light: write [10]`: the sensor received the command `10`, *start measuring*, and the driver reported that the write failed. This is defect O, a lost wake-up:

![The thread that starts the transfer is held for 2 ms. Meanwhile the transfer ends and the interrupt thread signals a condition variable nobody is waiting on yet. The thread then waits for a signal that already came, and times out](diagram-lost-wakeup.png)

When a transfer ends, the driver's interrupt thread signals a condition variable. The thread that started the transfer waits on it, with no flag to check first. If the transfer ends before that thread reaches its wait, the signal is lost, and the wait ends in a timeout.

### The fixed driver

Start the board again with the fixed build, `bsp-fixed`, and hold its thread the same way:

```bash
tools/ghost bsc none
GHOST_I2C=bsp-fixed tools/ghost start light-sensor-bh1750
tools/ghost bsc preempt 2000
tools/ghost run light-sensor-bh1750 2
```

```
lux: 300
lux: 300
lux: 300
```

No errors. Now the clock stretch timeout:

```bash
tools/ghost bsc clkt
tools/ghost run light-sensor-bh1750 2
```

```
error with devctl: Input/output error
Failed to write byte
```

The sample is told the transfer failed, which is the truth. Remove the fault:

```bash
tools/ghost bsc none
```

Both fixes are short, in `src/bsp/fixes.patch`. They were sent to QNX as [a pull request to the board support package](https://github.com/qnx/bsp_raspberrypi-bcm2711-rpi4/pull/2).

<aside class="positive">
These defects are in the board support package's driver, not in the QNX OS. On a real Pi a program would meet them only now and then: under load, or with a slow sensor. Here each one happens on command, every time, so a fix can be tested.
</aside>

## Check your work
Duration: 3:00

`tools/check-codelab` checks what the steps so far have left behind: QNX answers, no driver is still frozen, the board's drivers start under SLM, `work/my-sht3x.c` checks both CRCs, `my-sht3x` is on the target, and `work/crc.scn` passes on your fix and fails on QNX's original.

```bash
tools/check-codelab
```

```
Checking your codelab work on QNX 8.0...

  ok    QNX answers: QNX 8.0.0
  ok    no driver is left frozen: ghostd answers
  ok    the board starts: ghostd, i2c-ghost and spi-ghost run, supervised by slm
  ok    work/my-sht3x.c checks both CRCs (polynomial 0x31, start 0xFF)
  ok    my-sht3x is on the target
  ok    work/crc.scn passes with your fix
  ok    work/crc.scn fails with QNX's original sample: the test catches the defect

7 of 7 checks passed.
```

It takes about ten seconds, most of them spent running your test twice on QNX. A check that fails says which step to go back to, for example:

```
  FAIL  ghostd does not answer, so it is probably still frozen. Go back to "Freeze a driver": tools/ghost thaw ghostd
```

## How it works
Duration: 4:00

On QNX a driver is a normal process. A *resource manager* registers a path in `/dev`; when a program opens it and sends a message, QNX delivers the message to that process and waits for its reply. The program cannot tell whether the process behind the path is talking to a chip or to a model of one.

- GPIO: `ghostd` registers `/dev/gpio/msg` and speaks the same message protocol as QNX's `rpi_gpio` driver. Button presses and other pin changes go back to the program as pulses.
- I2C and SPI: `i2c-ghost` and `spi-ghost` are built on QNX's driver frameworks, `libi2c-master` and `libio-spi`. The frameworks create `/dev/i2c1` and `/dev/io-spi/...` and handle `devctl()`. The two drivers forward each transfer to `ghostd` with `MsgSend()`.
- Each chip is a small model that reads and writes registers like the real part.
- `ghostd` needs root only to register its paths. Then it calls `procmgr_ability()` to lock spawning, forking, `setuid()` and path registration, and runs as an unprivileged user, because it is the process that serves the web page.
- With `GHOST_I2C=bsp` or `GHOST_SPI=bsp`, QNX's own Pi 4 drivers take the place of `i2c-ghost` and `spi-ghost`. They run on models of the BCM2711's I2C and SPI controllers, register by register, in `src/bsp/`. A header included before each of the driver's files sends its register accesses and interrupt waits to the models. The drivers' own code is not changed, so their state machines, FIFO handling, timeouts and error paths all run.

## Check what you understood
Duration: 5:00

Answer these from what you saw. The answers are in the step "Answers", after "Make it yours".

1. `led-blink` turns its LED on by sending a message to `/dev/gpio/msg`. Which process receives that message here, and which would receive it on a Raspberry Pi?
2. `led-button` does not read the button's pin in a loop. How does it learn that you pressed the button?
3. QNX's SHT3x sample printed wrong temperatures when there was noise. What does the sensor send that would have let the sample notice?
4. After `tools/ghost crash i2c-ghost`, which process started a new `i2c-ghost`? And why did no program that does not use I2C notice anything?
5. In `pidin`, `my-sht3x` was `REPLY` blocked on `i2c-ghost`. What had `my-sht3x` done, and what was it waiting for?
6. During a clock stretch timeout, QNX's Pi 4 I2C driver let the sample print `lux: 300` with no error. Which bit of the status register did the driver never see, and why?
7. With `tools/ghost bsc preempt 2000`, the sensor received the command, but the driver reported that the write failed. What was lost?
8. `work/crc.scn` passes on your fix and fails on QNX's original. Why does it need no sensor, and why does that matter?

## Make it yours
Duration: 15:00

This step is optional: three things to try on your own.

### Catch and fix a hang

QNX's ultrasonic sample measures distance with an HC-SR04. It sends a trigger pulse, then waits for pulses that say the echo pin rose and fell. Save this test as `work/echo.scn`:

```
board ultrasonic
run ultrasonic
expect output ~ Distance: [45]\d\.\d+ cm within 5
set sonar fault unplugged
wait 2
set sonar fault none
set sonar distance 120
expect output ~ Distance: 1[0-2]\d\.\d+ cm within 6
```

It measures 50 cm, unplugs the sensor for two seconds, plugs it back in at 120 cm and expects the sample to measure again. Run it on QNX's sample:

```bash
tests/conformance/scenario.py work/echo.scn
```

```
FAIL echo.scn                           echo.scn:8: expect output ~ Distance: 1[0-2]\d\.\d+ cm within 6 -> timed out waiting for: output ~ Distance: 1[0-2]\d\.\d+ cm
```

One lost echo, and the sample waits forever: `MsgReceivePulse()` blocks until a pulse arrives, and none will. This is the defect GhostBoard reported to QNX as [issue #8](https://github.com/qnx/Raspberry-Pi-Hardware-Component-Samples/issues/8). Make the sample measure again when an echo does not come:

1. Copy `third_party/hcs/hc-sr04_ultrasonic_sensor/c/src/Ultrasonic.c` to `work/my-sonar.c`.
2. Put a time limit on `MsgReceivePulse()`. On QNX that is `TimerTimeout()` with `_NTO_TIMEOUT_RECEIVE`, called just before it: if nothing arrives in time, the receive fails with `ETIMEDOUT`.
3. On a timeout, start a new measurement, the way the loop does after a good reading.
4. Build it, copy it to the target, change `run ultrasonic` to `run my-sonar` in `work/echo.scn`, and run the test again.

```bash
qcc -Vgcc_ntox86_64 -O1 -Ithird_party/hcs/common/system/gpio -Ithird_party/hcs/common/rpi_gpio/public \
    -o work/my-sonar work/my-sonar.c third_party/hcs/common/rpi_gpio/rpi_gpio.c
tools/ghost put work/my-sonar
tests/conformance/scenario.py work/echo.scn
```

One answer is in the step "Answers".

### Grade a sample

The fault campaign runs a sample against every fault and grades what it does:

```bash
tests/chaos/campaign.py ultrasonic
```

It takes under a minute, and grades QNX's ultrasonic sample on the two faults a GPIO part can have:

```
ultrasonic                     unplugged  hang                               DOES NOT RECOVER  1 lines during the fault: 0 correct, 0 old, 0 wrong, 0 error reports
ultrasonic                     glitch     silent corruption                  DOES NOT RECOVER  370 lines during the fault: 0 correct, 1 old, 73 wrong, 0 error reports; e.g. 'Distance: 1.50 cm'
```

The second line is a different problem: with noise on the echo pin, the sample prints wrong distances as if they were real. Run `tests/chaos/campaign.py` with no argument to grade every sample.

### Run QNX's Pi 4 SPI driver

`GHOST_SPI=bsp` runs QNX's `spi-bcm2711`, unchanged, on GhostBoard's model of the Pi's SPI controller, DMA included. Run QNX's joystick sample through it:

```bash
GHOST_SPI=bsp tools/ghost start mcp3008-joystick
tools/ghost run mcp3008-joystick 2
```

```
Joystick X:  512, Y:  512
Joystick X:  512, Y:  512
```

This driver has a defect of its own: the two chip selects share one clock rate, the one set last. The repository's README shows it, and `src/bsp/spi-fixes.patch` fixes it.

## Answers
Duration: 3:00

1. `ghostd`. On a Raspberry Pi it is QNX's GPIO resource manager, `rpi_gpio`. The program cannot tell the difference.
2. It asked QNX to send it a pulse whenever the pin changes, then waits in `MsgReceivePulse()`. Pressing the button sends one pulse and releasing it sends another. In between, the program uses no CPU.
3. A CRC byte after each value: a CRC-8 with polynomial 0x31, starting at 0xFF. A reading whose CRC does not match was damaged on the bus.
4. SLM, which started the drivers and is set to restart any of them that exits. A QNX driver is a process, outside the kernel, so when it dies only the programs that were talking to it get errors.
5. It had sent an I2C read to `i2c-ghost`, a message sent with `MsgSend()`, and was waiting for the reply. `i2c-ghost` had received the message but could not reply yet: it was itself waiting for `ghostd`, which was stopped.
6. `CLKT`, bit 9 (0x200). The interrupt thread reads the status register through the mask `0x1FF`, which keeps only bits 8 to 0, and then tests the result for `CLKT`. That test is never true.
7. A wake-up. The interrupt thread signaled the condition variable when the transfer ended, before the thread that started the transfer was waiting on it. That thread then waited for a signal that had already come, and timed out.
8. GhostBoard plays the sensor: the test injects the fault, reads the program's output and checks it, the same way every time. So it can run on every change, on any machine, and it covers a fault that a real sensor shows only rarely.

**The hang.** One answer: add `#include <errno.h>`, then put this in place of the call to `MsgReceivePulse()` and its error check:

```c
        // An echo can be lost. Give each wait 100 ms, then trigger again.
        uint64_t timeout_ns = 100000000;
        TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &timeout_ns, NULL);
        if (MsgReceivePulse(chid, &pulse, sizeof(pulse), NULL) == -1)
        {
            if (errno == ETIMEDOUT)
            {
                printf("No echo, measuring again\n");
                last_trigger_event_time.tv_sec = 0;
                last_trigger_event_time.tv_nsec = 0;
                distance = -1.0;
                check_distance(&distance);
                continue;
            }
            perror("MsgReceivePulse()");
            return EXIT_FAILURE;
        }
```

A `TimerTimeout()` lasts for one kernel call, so it is set again before each `MsgReceivePulse()`. With it, the sample prints `No echo, measuring again` while the sensor is unplugged, measures 120 cm once it is back, and the test passes:

```
PASS echo.scn                           5.5s
```

## Troubleshooting
Duration: 2:00

| What you see | What to do |
|---|---|
| `qcc: command not found`, or `make` says `QNX environment not set` | Run `source ~/qnx800/qnxsdp-env.sh` in each new terminal |
| `make` says `Missing third-party headers` | Run `tools/fetch-third-party.sh` |
| `tools/ghost up` ends with `target did not answer on ssh` | Read `.dev/qemu.out`, QEMU's own messages, then `.dev/serial.log`, QNX's boot messages |
| `.dev/qemu.out` says `Could not set up host forwarding rule` | Another program uses port 2222 or 8080. Run `export GHOST_SSH_PORT=2223 GHOST_HTTP_PORT=8081`, then `tools/ghost up`. The bench is then at `http://127.0.0.1:8081/`. The tests and `tools/check-codelab` read the same variables |
| Booting takes more than five minutes, and every step is slow | QEMU runs without KVM. Check that `/dev/kvm` exists and that your user can write to it, usually by being in the `kvm` group |
| `no such board on target` | Run `tools/ghost deploy`, which copies the boards and programs to QNX |
| `tools/fetch-third-party.sh` or `make bsp` stops while downloading | Both download from github.com. Run the command again once you are online |
| A program stops printing | Run `tools/ghost why <program>`, which follows the chain of blocked processes |

## Clean up
Duration: 1:00

```bash
tools/ghost stop
tools/ghost down
```

## Summary and next steps
Duration: 1:00

You ran QNX's own hardware samples with no hardware, broke the hardware on purpose, fixed a real defect in a QNX sample and proved the fix with a test, and watched SLM and message passing deal with a driver that crashes and one that hangs. Then you ran QNX's own Pi 4 I2C driver on a model of the Pi's I2C controller and made two of its defects happen on command.

- Run every sample against every fault and get a graded report: `tests/chaos/campaign.py`.
- Run all of QNX's hardware samples against the virtual hardware: `tests/conformance/run.py`.
- Run QNX's samples through QNX's own Pi 4 drivers, then break the controllers: `tests/bsp/run.py`.
- Add a sensor that GhostBoard does not include, from a text file like `chips/mcp9808.chip`.
- Try the other boards in `boards/`. Most match one of QNX's hardware samples.
- Use an Android phone as the sensors: run `adb reverse tcp:8080 tcp:8080`, then open `http://localhost:8080/?phone` on the phone. Tilting it moves QNX's IMU sample, and covering the camera darkens the light sensor.

![A phone tilted in front of the laptop, with the IMU sample from QNX printing the new angles](phone.gif)
