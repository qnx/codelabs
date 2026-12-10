id: ghostboard-no-hardware
title: Run QNX's Raspberry Pi Hardware Samples with No Hardware
summary: Blink an LED, press a button, read a sensor, then break it on purpose, on QNX 8.0 in QEMU, using QNX's own hardware samples and GhostBoard's virtual drivers.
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

QNX's hardware samples ([Raspberry-Pi-Hardware-Component-Samples](https://github.com/qnx/Raspberry-Pi-Hardware-Component-Samples)) blink LEDs, read sensors and drive displays on a Raspberry Pi. If you do not own a Pi, a breadboard and a handful of parts, you cannot try them.

In this codelab you run those same sample programs, unmodified, on QNX 8.0 in QEMU. **GhostBoard** supplies virtual hardware: three small drivers that answer on the same device paths as the real Raspberry Pi drivers (`/dev/gpio/msg`, `/dev/i2c1`, `/dev/io-spi/spi0/dev0`), and a web page that shows the parts.

### What you will do
- Blink a virtual LED with QNX's `led-blink` sample
- Press a virtual button and watch the program react
- Read a virtual light sensor over I2C and change what it sees
- Break the hardware on purpose: unplug a sensor, inject electrical noise
- Kill a driver process and watch QNX restart it
- Write a short hardware test as a text file

### What you will learn
- Why a QNX driver is just a process, and why that makes virtual hardware simple
- How a program reaches GPIO and I2C through a path in `/dev`
- How QNX's System Launch and Monitor (SLM) restarts a driver that dies

### What you'll need
- A QNX Everywhere license for SDP 8.0 ([get one](https://www.qnx.com/products/everywhere/))
- QNX SDP 8.0 installed on a Linux x86_64 host
- QEMU (`qemu-system-x86_64`), Python 3, git, curl and an SSH client
- About 6 GB of free disk space

<aside class="negative">
QNX SDP 8.0 does not run on macOS or on ARM hosts. See the QNX documentation for supported hosts.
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

Adjust the path in the second command if you installed SDP somewhere other than `~/qnx800`.

## Build
Duration: 4:00

```bash
make
make samples
```

`make` builds three QNX programs with `qcc`:

| Program | What it is |
|---|---|
| `ghostd` | Owns `/dev/gpio/msg`, holds the virtual board, and serves the web page |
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

The sample is the same program you would run on a Raspberry Pi. It opens `/dev/gpio/msg` and sends a message that says "set pin 16". On a real Pi a hardware driver receives that message. Here `ghostd` receives it and changes a pin in memory.

## Press a button
Duration: 4:00

```bash
tools/ghost start led-button
tools/ghost tty /data/ghostboard/samples/led-button
```

In the browser, press and release the button. The program asked QNX to send it a *pulse* whenever the button pin changes, and toggles the LED each time one arrives.

You can also press the button from another terminal:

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

## Break the hardware
Duration: 5:00

Real parts fail. A wire works loose, or noise corrupts a bit. GhostBoard can do this on purpose.

With the light-sensor program still running, choose **unplug** in the sensor's fault menu in the browser, or run `tools/ghost fault light unplugged`. The next transfer is not acknowledged. The program prints `Failed to read bytes` and exits. One loose wire ends it. Choose **healthy** again to plug the sensor back in.

Now try noise on a sensor that sends a checksum:

```bash
tools/ghost start temp-humidity-sht3x
tools/ghost tty /data/ghostboard/samples/temp-humidity-sht3x
```

In another terminal:

```bash
tools/ghost fault climate bitflip 0.3
```

About one reading in three now has one bit flipped. Watch the output. Now and then a wrong temperature appears, printed as if it were real. The bench log marks each damaged reading, and says `CHECKSUM WRONG`. The SHT3x sends a CRC with each value, and this sample never checks it. Stop the program with Ctrl+C. Then run `temp-humidity-sht3x-crc`, which is the same sample with the check added, and the damaged readings are discarded.

To run every sample against every fault and get a graded report, use `tests/chaos/campaign.py`.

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

## Write a hardware test
Duration: 5:00

A scenario is a text file that says what to do and what to expect. Save this as `my-test.scn`:

```
board led-button
run led-button
wait 0.6
expect led1.on == false within 1
set btn1 click 120
expect led1.on == true within 2
```

Run it:

```bash
tests/conformance/scenario.py my-test.scn
```

The output is `PASS` and the time it took. A failing test prints the line that failed.

## How it works
Duration: 4:00

On QNX a driver is a normal process. A *resource manager* registers a path in `/dev`; when a program opens it and sends a message, QNX delivers the message to that process and waits for its reply. The program cannot tell whether the process behind the path is talking to a chip or to a model of one.

- GPIO: `ghostd` registers `/dev/gpio/msg` and speaks the same message protocol as QNX's `rpi_gpio` driver.
- I2C and SPI: `i2c-ghost` and `spi-ghost` are built on QNX's driver frameworks, `libi2c-master` and `libio-spi`. The frameworks create `/dev/i2c1` and `/dev/io-spi/...` and handle `devctl()`. The two drivers forward each transfer to `ghostd` with `MsgSend()`.
- Each chip is a small model that reads and writes registers like the real part.

## Clean up
Duration: 1:00

```bash
tools/ghost stop
tools/ghost down
```

## Next steps
Duration: 1:00

- Add a sensor that GhostBoard does not include, from a text file: see `docs/adding-a-chip.md` in the repository.
- Try the other boards in `boards/`. Each matches one of QNX's hardware samples.
- Run `tests/conformance/run.py` to run all of QNX's hardware samples against the virtual hardware.
