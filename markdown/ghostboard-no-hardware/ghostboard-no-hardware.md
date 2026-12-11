id: ghostboard-no-hardware
title: Run QNX's Raspberry Pi Hardware Samples with No Hardware
summary: Run QNX's own hardware samples on QNX 8.0 in QEMU with virtual parts, break the parts on purpose, fix a real bug in a sample, and watch QNX's message passing at work.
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

<video id="OPfp5BLXDxw"></video>

By the end of this codelab, QNX's own temperature sample will have printed a temperature that is wrong, you will have fixed it in C, and your version will refuse to print it:

```
Temp: 24.50°C, Humidity: 45.00%
SHT3X: CRC mismatch, reading discarded
```

You need no Raspberry Pi, no breadboard and no sensor. You run QNX's [Raspberry Pi hardware samples](https://github.com/qnx/Raspberry-Pi-Hardware-Component-Samples), unchanged, on QNX 8.0 in QEMU. **GhostBoard** provides three drivers on the same device paths as the Raspberry Pi's, with virtual parts behind them:

![Each QNX sample opens a /dev path. ghostd answers /dev/gpio/msg, i2c-ghost and spi-ghost answer the I2C and SPI paths and forward to ghostd, which holds the virtual parts](diagram-system.png)

### What you will do
1. Blink an LED and press a button
2. Read a light sensor and change what it sees
3. Unplug a sensor and add electrical noise
4. Fix the temperature sample and prove the fix with a test
5. Crash a driver, then freeze one and find who is waiting for whom

### What you will learn about QNX
- A driver is an ordinary process, reached through a path in `/dev`
- A button press reaches a program as a pulse
- System Launch and Monitor (SLM) restarts a driver that dies
- `pidin` shows which process is blocked on which

### What you'll need
- A QNX Everywhere license for SDP 8.0 ([get one](https://www.qnx.com/products/everywhere/))
- QNX SDP 8.0 installed on a Linux x86_64 host
- QEMU (`qemu-system-x86_64`), Python 3, git, curl and an SSH client
- About 6 GB of free disk space, and about an hour

<aside class="negative">
QNX SDP 8.0 does not run on macOS or on ARM hosts. See the QNX documentation for supported hosts.
</aside>

<aside class="positive">
To see what each step looks like before you install anything, open the <a href="https://mohit242-bit.github.io/ghostboard/demo/">recorded QNX sessions</a>. They replay in any browser.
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
If <code>tools/ghost up</code> says it cannot reach the target, look at <code>.dev/serial.log</code>. It holds the QNX boot messages.
</aside>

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
Duration: 4:00

```bash
tools/ghost start light-sensor-bh1750
tools/ghost tty /data/ghostboard/samples/light-sensor-bh1750
```

The program prints `lux: 300`. Move the **light** slider in the browser and the number changes. The page's log shows what crossed the bus, for example `i2c1 0x23 light: read [01 68]`. The sensor reports 1.2 counts per lux, so 0x0168 = 360 counts = 300 lux.

![The BH1750 light sensor on the bench, with its slider, and the I2C transfers in the log](bench-light.png)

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

## How it works
Duration: 4:00

On QNX a driver is a normal process. A *resource manager* registers a path in `/dev`; when a program opens it and sends a message, QNX delivers the message to that process and waits for its reply. The program cannot tell whether the process behind the path is talking to a chip or to a model of one.

- GPIO: `ghostd` registers `/dev/gpio/msg` and speaks the same message protocol as QNX's `rpi_gpio` driver. Button presses and other pin changes go back to the program as pulses.
- I2C and SPI: `i2c-ghost` and `spi-ghost` are built on QNX's driver frameworks, `libi2c-master` and `libio-spi`. The frameworks create `/dev/i2c1` and `/dev/io-spi/...` and handle `devctl()`. The two drivers forward each transfer to `ghostd` with `MsgSend()`.
- Each chip is a small model that reads and writes registers like the real part.
- `ghostd` needs root only to register its paths. Then it calls `procmgr_ability()` to lock spawning, forking, `setuid()` and path registration, and runs as an unprivileged user, because it is the process that serves the web page.

## Clean up
Duration: 1:00

```bash
tools/ghost stop
tools/ghost down
```

## Summary and next steps
Duration: 1:00

You ran QNX's own hardware samples with no hardware, broke the hardware on purpose, fixed a real defect in a QNX sample and proved the fix with a test, and watched SLM and message passing deal with a driver that crashes and one that hangs.

- Run every sample against every fault and get a graded report: `tests/chaos/campaign.py`.
- Run all of QNX's hardware samples against the virtual hardware: `tests/conformance/run.py`.
- Add a sensor that GhostBoard does not include, from a text file like `chips/mcp9808.chip`.
- Try the other boards in `boards/`. Each matches one of QNX's hardware samples.
- Use an Android phone as the sensors: run `adb reverse tcp:8080 tcp:8080`, then open `http://localhost:8080/?phone` on the phone. Tilting it moves QNX's IMU sample, and covering the camera darkens the light sensor.

![A phone tilted in front of the laptop, with QNX's IMU sample printing the new angles](phone.gif)
