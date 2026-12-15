id: ardupilot-sitl-on-qnx-qemu
title: Port and Fly the ArduPilot Drone Autopilot on QNX 8.0 in QEMU
summary: Build ArduPilot's software-in-the-loop autopilot (SITL) for QNX 8.0 on 64-bit ARM, boot a QNX image in QEMU, and fly the simulated drone with a scripted MAVLink check.
categories: Porting & Open Source, Robotics
tags: intermediate
platforms: QEMU
published: 2026-12-15
featured: false
status: published
authors: KevosG
feedback_link: https://github.com/qnx/codelabs/issues

# Port and Fly the ArduPilot Drone Autopilot on QNX 8.0 in QEMU

## Overview
Duration: 3:00

ArduPilot is an open-source autopilot used in many hobby and commercial drones. Its software-in-the-loop build (SITL)
compiles the real flight code together with a physics simulator into one program, so you can fly a simulated vehicle
on an ordinary computer.

In this codelab you build that program for QNX 8.0 on 64-bit ARM (aarch64le), run it on a QNX virtual machine in QEMU,
and fly it: arm, take off to 10 m, hold, and land, all checked by a script over MAVLink, the protocol drones and ground
stations use.

Along the way you see what porting a large POSIX C++ program to QNX involves: where a build system confuses the build
machine with the target, which headers and structures differ, and how to catch the differences that compile cleanly
but break at run time.

### What you'll learn

- How to build a QNX 8.0 aarch64 image for QEMU with `mkqnximage` and boot it with networking.
- How to point ArduPilot's waf build at the QNX SDP 8.0 toolchain with a new board definition.
- Which QNX differences a POSIX program meets (the sockets library, termios flags, `statvfs`, `struct dirent`) and how
  to guard each change so other systems are unaffected.
- How to fly the result and check it from your computer with pymavlink.

### What you'll need

- A QNX Everywhere licence, deployed to your myQNX account in the myQNX License Manager (free for non-commercial use:
  https://www.qnx.com/getqnx ).
- Docker, on a computer that can run x86_64 Linux containers: a Linux PC, or a Mac (including Apple Silicon, where
  Docker emulates x86_64), as in QNX's blog post "How to Use macOS to Develop for QNX". A native Ubuntu 24.04 or 22.04
  x86_64 host also works without the container.
- QEMU with `qemu-system-aarch64` on the host (these steps were written for QEMU 11.0.0), git, Python 3.10 or newer, and about 20 GB of
  free disk.
- This codelab's repository: `https://github.com/KevosG/ardupilot-qnx`. It holds the ArduPilot patches, the scripts and the container definition.

## Get the repository and the build container
Duration: 15:00

Checked on Linux.

QNX's host tools run on x86_64 Linux or Windows. This codelab runs them in an x86_64 Ubuntu 24.04 container, which
works the same on a Linux PC and on a Mac.

Clone this codelab's repository, then ArduPilot inside it, at the commit the patches were written against:

```bash
git clone https://github.com/KevosG/ardupilot-qnx ardupilot-qnx
cd ardupilot-qnx
git clone https://github.com/ArduPilot/ardupilot.git
git -C ardupilot checkout -b qnx-port 9eebb3a
git -C ardupilot submodule update --init --recursive
```

Build the container. It holds ArduPilot's build prerequisites (from ArduPilot's
`Tools/environment_install/install-prereqs-ubuntu.sh`) and the libraries the QNX SDP's Linux tools need:

```bash
docker build --platform linux/amd64 -t qnx2026-build docker/
```

From here on there are two kinds of terminal:

- **SDP shell**: `scripts/run_container.sh` opens a shell in the container, with the repository at `/work`, ArduPilot at
  `/work/ardupilot` (where the shell starts), the repository's `images/` folder at `/images`, and the QNX SDP kept in a
  Docker volume so it survives between shells.
- **Host terminal**: a normal terminal in the repository folder. QEMU, ssh and the flight check run here.

## Build and fly ArduPilot on Linux first
Duration: 12:00

Checked on Linux.

Before changing anything, build the normal Linux SITL and fly it. This gives you a working control to compare against
whenever the QNX build misbehaves. In an SDP shell:

```bash
./waf configure --board sitl
./waf copter
bash /work/scripts/linux_sitl_flight.sh
```

`linux_sitl_flight.sh` starts `arducopter --model quad`, connects over MAVLink on TCP port 5760, switches to GUIDED
mode, arms, takes off to 10 m, holds for 15 seconds, lands, then lists the autopilot's files over MAVLink FTP. The end
of its output should read:

```
PASS: took off, hovered, landed
/: 7 entries, e.g. ['@MAV_LOG', '@ROMFS', '@SYS', 'arducopter.log', 'eeprom.bin', 'logs']
@ROMFS: 6 entries, e.g. ['autotest_fixtures', 'autotest_fixtures.txt', 'default_params', 'locations.txt', 'models', 'vehicleinfo.json']
@SYS: 9 entries, e.g. ['can0_stats.txt', 'can1_stats.txt', 'dma.txt', 'memory.txt', 'storage.bin', 'tasks.txt']
PASS: full names, and directories as directories, in /, @ROMFS and @SYS
```

Keep those three counts (7, 6 and 9). The QNX build has to match them.

## Install the QNX SDP 8.0
Duration: 30:00

Checked on 2026-12-15 with QNX SDP 8.0 (baseline `com.qnx.qnx800` 8.0.0.00141, GCC 12.2.0): these packages install
with QNX Software Center's command line and give everything the rest of this codelab uses.

Install QNX Software Center from your myQNX account, then add these packages to the SDP 8.0 baseline:

| Package | What it gives you |
| --- | --- |
| `com.qnx.qnx800` | QNX SDP 8.0: compilers (`qcc`, `q++`, `ntoaarch64-gcc`), headers and libraries |
| `com.qnx.qnx800.host.mkqnximage` | `mkqnximage`, which builds ready-to-boot QNX images |
| `com.qnx.qnx800.target.qemuvirt` | Startup code for QEMU's `virt` ARM machine |
| `com.qnx.qnx800.target.driver.virtio` and `com.qnx.qnx800.target.net.devsvirtio` | virtio disk and network drivers |

On a machine with no desktop, QNX Software Center's command-line client installs the same packages (QNX docs:
"Unattended installation on Linux or macOS"). The repository's `scripts/install_sdp.sh` runs that sequence in an SDP
shell: sync and activate your licence, mirror the catalogue, install `com.qnx.qnx800` into `~/qnx800`, then the
packages above, and finally compile a hello-world. It reads your myQNX login only from environment variables and passes
it to the client through a file only you can read, which it deletes afterwards.

Then load the SDP's environment in every SDP shell you build in:

```bash
source ~/qnx800/qnxsdp-env.sh
qcc -V 2>&1 | head -5        # lists the targets the compiler supports
```

## Build a QNX image and boot it in QEMU
Duration: 20:00

Checked on 2026-12-15 with QNX SDP 8.0 and QEMU 11.0.0 on an Apple-silicon Mac.

In an SDP shell, make an ssh key for the virtual machine and build a QNX 8.0 image for 64-bit ARM:

```bash
source ~/qnx800/qnxsdp-env.sh
ssh-keygen -q -t ed25519 -N "" -f /images/qnx-vm-key
mkdir -p /images/qnx800-aarch64 && cd /images/qnx800-aarch64
mkqnximage --clean --type=qemu --arch=aarch64le --hostname=arducopter-qnx --ssh-ident=/images/qnx-vm-key.pub --noprompt
ls -la output/ifs.bin output/disk-qemu
```

`mkqnximage` can start the image itself with `--run`, but on QEMU 11 it asks for a machine type QEMU removed, and on
macOS it turns networking off. Start QEMU directly instead, in a host terminal:

```bash
cd images/qnx800-aarch64
qemu-system-aarch64 -machine virt-7.2 -cpu cortex-a57 -accel tcg,thread=multi -smp 4 -m 2G \
  -kernel output/ifs.bin \
  -drive file=output/disk-qemu,format=raw,if=none,id=drv0 -device virtio-blk-device,drive=drv0 \
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:2222-:22,hostfwd=tcp:127.0.0.1:5760-:5760 \
  -device virtio-net-device,netdev=net0 \
  -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-device,rng=rng0 \
  -display none -monitor none -serial file:output/serial.log -daemonize -pidfile output/qemu.pid
```

What each part does:

- `virt-7.2 -cpu cortex-a57`: a generic ARM machine that QNX's `qemuvirt` startup code supports. If your QEMU no longer
  has `virt-7.2`, use `-machine virt,gic-version=2`.
- `-accel tcg`: software emulation, which works on any host. Apple's hardware virtualisation (`hvf`) does not boot this
  image on stock QEMU.
- `hostfwd`: port 2222 on your computer reaches the guest's ssh, and 5760 reaches the autopilot's MAVLink port. The
  guest sees your computer as 10.0.2.2.
- `virtio-rng-device`: QNX's network stack waits for random numbers before it brings up the network interface, so
  without it the guest boots with no network.

The repository's `scripts/boot_qnx_qemu.sh` runs the same command, waits for ssh, and stops QEMU by its pid when run
with `--stop`.

When ssh answers, log in from the host terminal:

```bash
ssh -i ../qnx-vm-key -p 2222 root@127.0.0.1 uname -a
```

`uname` should name QNX and the `aarch64le` architecture.

## Run a hello-world built with qcc
Duration: 5:00

Checked on 2026-12-15: the guest prints `hello from QNX`, and `uname -a` reads
`QNX arducopter-qnx 8.0.0 2026/10/30-09:09:47EDT QEMU_virt aarch64le`.

In an SDP shell, compile it:

```bash
source ~/qnx800/qnxsdp-env.sh
printf '#include <stdio.h>\nint main(void) { puts("hello from QNX"); return 0; }\n' > /images/hello.c
qcc -Vgcc_ntoaarch64le -o /images/hello-qnx /images/hello.c
```

In the host terminal, still in `images/qnx800-aarch64`, copy it to the guest and run it:

```bash
scp -P 2222 -i ../qnx-vm-key ../hello-qnx root@127.0.0.1:/data/
ssh -i ../qnx-vm-key -p 2222 root@127.0.0.1 /data/hello-qnx
```

It prints `hello from QNX`. The toolchain, the image and the network all work; everything after this is ArduPilot.

## Read the port: what QNX needs from ArduPilot
Duration: 15:00

Checked on Linux, with stand-in compilers (see the end of this step).

In a host terminal in the repository folder, apply the patches to your ArduPilot checkout:

```bash
git -C ardupilot am "$PWD"/patches/*.patch        # git am needs your git user.name and user.email set
git -C ardupilot log --oneline 9eebb3a..
```

There are 14, each small and inside a QNX-only condition, so Linux and macOS builds compile exactly what they did
before. They fall into four groups.

**1. A board that uses the QNX toolchain.** `libraries/AP_HAL_SITL/hwdef/SITL_aarch64_qnx/hwdef.dat` starts from the
normal SITL board and changes three things:

```
include ../sitl/hwdef.dat
env TOOLCHAIN ntoaarch64
env QNX_CXX_LIB cxx
define AP_FILESYSTEM_HAVE_DIRENT_DTYPE 0
```

`TOOLCHAIN ntoaarch64` makes waf look for `ntoaarch64-gcc`, `ntoaarch64-g++`, `-ar` and `-nm`. ArduPilot's waf already
knows the target OS "qnx" from the compiler's `__QNX__` macro.

**2. Build decisions that asked the wrong machine.** Every cross-compiled SITL board before this one targeted Linux, so
the build sometimes asked the build machine instead of the target. Three of the fixes:

```python
# Tools/ardupilotwaf/boards.py: SocketCAN is a Linux kernel interface
if Utils.unversioned_sys_platform().startswith("linux") and cfg.env.DEST_OS != 'qnx':

# Tools/ardupilotwaf/boards.py: QNX keeps the socket API in libsocket, not libc
if cfg.env.DEST_OS == 'qnx':
    env.LIB += ['socket']

# wscript: picolibc's SITL build has no errno ABI for QNX; use the C library's own conversions
if cfg.env.DEST_OS == 'qnx':
    cfg.msg('Picolibc', 'not used on QNX', color='YELLOW')
```

A fourth leaves the lwIP network stack out when you configure with `--disable-networking`. MAVLink to a ground station
uses QNX's own sockets, so nothing the flight needs is lost.

**3. Headers and flags QNX names differently.**

- Serial ports: ArduPilot sends any OS it doesn't recognise to Linux's `termios2`. QNX has POSIX termios with
  `cfsetspeed`, so `__QNX__` joins the list of systems that use it (`libraries/AP_HAL_SITL/UART_utils.cpp`).
- Hardware flow control: QNX has no `CRTSCTS`; it uses the pair `IHFLOW | OHFLOW`
  (`libraries/AP_HAL_SITL/UARTDriver.cpp`):

  ```cpp
  #if defined(__QNX__)
  #ifndef CRTSCTS
  #define CRTSCTS (IHFLOW | OHFLOW)
  #endif
  #endif
  ```

- `O_DIRECT` doesn't exist on QNX, so QNX takes the same branch as OpenBSD.
- Free disk space: QNX documents `statvfs`, not `statfs` (`libraries/AP_Filesystem/AP_Filesystem_posix.cpp`).
- Byte order: if QNX's `endian.h` lacks `__BYTE_ORDER`, take it from the compiler
  (`libraries/AP_HAL/utility/sparse-endian.h`).
- Byte-order helpers: QNX's `<net/netbyte.h>`, which `<netinet/in.h>` includes, declares `htole16` and its eleven
  siblings as libsocket functions. ArduPilot defines its own inline versions with the same names, which the real QNX
  headers refuse, so on QNX they are renamed to `ap_htole16` and so on (same file). The stand-in compilers could not
  show this one; the first build with the real SDP did.

**4. A difference that compiles and fails silently.** QNX's `struct dirent` declares `d_name` as a one-byte array at
the end of the struct and has no `d_type`. Only the buffers `readdir()` returns have room for a name. ArduPilot keeps
`struct dirent` inside its own structures for its built-in files, so on QNX those names would come out empty over
MAVLink FTP, with no error anywhere. Two patches fix it: one wraps those structs in a union with room for a 255-byte
name; the other asks `opendir()` whether an entry is a folder when `stat()` can't tell. The file listing at the end of
the flight checks both.

**How these were found before QNX was installed.** The repository's `scripts/standin_qnx_build.sh` builds the QNX board
with stand-in compilers: the host's GCC with `__linux__` removed and `__QNX__` defined, plus a `q++` that refuses
options QNX's documentation doesn't list. The headers are still glibc's, so it says nothing about QNX's own headers, but
it compiles every `__QNX__` branch and runs all of the QNX build logic, and its binary runs on Linux. It caught the
silent `dirent` problem: the QNX-path build listed 5, 3 and 9 entries instead of 7, 6 and 9.

## Pick the C++ library
Duration: 10:00

Checked on 2026-12-15 with QNX SDP 8.0.

ArduPilot compiles as C++11 (`-std=gnu++11`). QNX 8.0 pairs GCC 12.2 with LLVM libc++ 18 by default, which QNX
documents for C++17 and C++20, and it also ships GNU libstdc++. `q++` picks the library by variant name:
`-Vgcc_ntoaarch64le_cxx` for libc++, `-Vgcc_ntoaarch64le_gpp` for libstdc++. The board's `QNX_CXX_LIB` setting chooses
between `cxx`, `gpp` and `gcc` (the plain `ntoaarch64-g++`).

Rather than find out from a full build, test all three on one file with ArduPilot's own flags, in an SDP shell:

```bash
bash /work/scripts/qnx_cxx_probe.sh        # loads the SDP environment itself
```

For each mode it reports whether the compile, the link (with `-Wl,--wrap,malloc` and `-lsocket`) and the include
handling pass, and writes the binaries to `/images/out/`. Copy each `cxx-probe-*` binary to the guest and run it; a
working one prints `probe 2 3 3.0 1`. Use the first mode, in the order `cxx`, `gpp`, `gcc`, whose compile, link and run
all pass.

On QNX SDP 8.0 all three modes compiled and linked a probe with ArduPilot's C++11 flags, and all three probes ran on the guest. The board's default, `cxx` (LLVM libc++), is the one to use; the full build compiled with it unchanged.

## Build arducopter for QNX
Duration: 20:00

Checked on 2026-12-15 with QNX SDP 8.0: the build finished, and `file` reported `ELF 64-bit LSB pie executable, ARM
aarch64, ... interpreter /usr/lib/ldqnx-64.so.2`.

In an SDP shell, replacing `cxx` with the mode the probe picked:

```bash
source ~/qnx800/qnxsdp-env.sh
QNX_CXX_LIB=cxx ./waf configure --board SITL_aarch64_qnx --disable-networking
./waf copter
file build/SITL_aarch64_qnx/bin/arducopter
ntoaarch64-readelf -d build/SITL_aarch64_qnx/bin/arducopter | grep NEEDED
```

Configure prints `Using toolchain: ntoaarch64` and `Picolibc: not used on QNX`. `file` should report an ARM aarch64
executable. Every library in the `NEEDED` lines must exist on the guest. From the host terminal:

```bash
ssh -i images/qnx-vm-key -p 2222 root@127.0.0.1 'ls /proc/boot /system/lib /usr/lib'
```

If the build stops:

- On a C++ library error (`<cmath>`, `type_traits`, a missing `std::` function): reconfigure with the next mode.
- On errors only inside `modules/lwip/`: you left out `--disable-networking`.
- On an error where a QNX header meets one of ArduPilot's `-Werror=` flags: fix it in the source the same way the
  patches do, inside `#if defined(__QNX__)`.

## Fly it on QNX
Duration: 15:00

Checked on 2026-12-15 with QNX SDP 8.0: four flights out of four passed, the height held between 9.73 and 10.01 m during
the 15-second hold, and the file listing showed 7, 6 and 9 entries.

In the host terminal, copy the autopilot into the guest's writable data partition and start it over ssh:

```bash
ssh -i images/qnx-vm-key -p 2222 root@127.0.0.1 'mkdir -p /data/ardupilot'
scp -P 2222 -i images/qnx-vm-key ardupilot/build/SITL_aarch64_qnx/bin/arducopter root@127.0.0.1:/data/ardupilot/arducopter
ssh -i images/qnx-vm-key -p 2222 root@127.0.0.1 'cd /data/ardupilot && ./arducopter --model quad --wipe'
```

`--model quad` picks the built-in quadcopter physics. The parameter defaults are inside the binary, so nothing else
needs copying. The autopilot waits for a MAVLink connection on TCP port 5760, which QEMU forwards from your computer.

In a second host terminal, fly it with the check scripts:

```bash
python3 -m venv ~/venv-mav && ~/venv-mav/bin/pip install pymavlink
~/venv-mav/bin/python scripts/hover_check.py --connect tcp:127.0.0.1:5760 --alt 10 --hold 15 --timeout 600
~/venv-mav/bin/python scripts/ftp_list_check.py --connect tcp:127.0.0.1:5760
```

`hover_check.py` waits for the autopilot's pre-arm checks (EKF and GPS) to settle, then flies. It prints
`PASS: took off, hovered, landed` when the height varies by less than 1 m during the 15-second hold. Under software
emulation the simulated flight can take longer than real time; the simulator keeps its own clock, so it is the same
flight.

`ftp_list_check.py` must show the same 7, 6 and 9 entries as on Linux. Fewer entries, or empty names, mean the
`struct dirent` patches are missing.

While it flies, look at the autopilot's threads from QNX:

```bash
ssh -i images/qnx-vm-key -p 2222 root@127.0.0.1 'pidin -p arducopter'
```

The repository's `scripts/qnx_sitl_flight.sh` does all of this in one command and stops the autopilot by its pid.

To watch the flight in a ground station such as QGroundControl, also start the autopilot with
`--serial1 udpclient:10.0.2.2:14550`: the guest then sends MAVLink to UDP port 14550 on your computer, where
QGroundControl listens by default.

## What you did, and where to go next
Duration: 2:00

You built a QNX 8.0 image for QEMU, cross-built a large real-time C++ program for it, and flew it with a check you can
repeat. The same approach works for other POSIX programs:

- Build and test the program on Linux first, so you have a control.
- Look for build logic that asks the build machine instead of the target.
- Expect QNX differences in termios flags, `statvfs`, the sockets library and `struct dirent`, and guard each change.
- Check at run time for the failures that compile cleanly; here, the file listing.

Next: run ArduPilot's own tests on the QNX target, pace the main loop from a QNX timer at a fixed real-time priority, or
start the autopilot under QNX's System Launch and Monitor (SLM).

Stop QEMU with `scripts/boot_qnx_qemu.sh --stop`, or `kill $(cat images/qnx800-aarch64/output/qemu.pid)`.
