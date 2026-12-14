id: iec61850-goose-on-qnx
title: Send and receive raw IEC 61850 GOOSE messages on QNX 8.0
summary: Port the libiec61850 stack to QNX 8.0 io-sock, fix its BSD BPF layer so GOOSE and Sampled Values work over raw Ethernet in both directions, and lock /dev/bpf down to the processes that need it.
categories: Porting & Open Source, Networking
tags: intermediate
platforms: QEMU, Ubuntu, Windows (WSL)
published: 2026-12-12
featured: false
status: published
authors: jenzylove
feedback_link: https://github.com/qnx/codelabs/issues

# Send and receive raw IEC 61850 GOOSE messages on QNX 8.0

## Overview
Duration: 3:00

**Port a BSD networking library to io-sock with BPF**

- **Time:** about two hours, plus the QNX SDP download
- **Level:** intermediate: you can use a shell, CMake and a C compiler
- **Target:** QNX 8.0 x86_64 under QEMU with KVM (the same port builds for aarch64le)
- **Host:** Ubuntu 24.04, native or in WSL2 on Windows 11
- **Web version:** [gridtrip.vercel.app/codelab](https://gridtrip.vercel.app/codelab/)

In a substation, protection relays and breakers talk to each other with GOOSE messages: IEC 61850 frames sent straight on Ethernet, with no IP and no TCP, because a trip has to arrive in a few milliseconds. To send or receive them a program needs raw access to the network card.

On QNX 8.0 the network stack is io-sock, which is derived from the FreeBSD stack. Raw frames go through the Berkeley Packet Filter device, `/dev/bpf`. In this codelab you take [libiec61850](https://github.com/mz-automation/libiec61850), the widely used open source IEC 61850 stack, build it for QNX with its BSD layers, fix what breaks, and prove that GOOSE goes out of a QNX target and comes back in. Then you lock the packet filter down so that only the processes that should speak on the station bus can.

Every command and every output in this codelab comes from a real run on QNX SDP 8.0 while building [GridTrip](https://github.com/jenzylove/gridtrip), an open source protection relay for QNX. The patches are in [`port/patches`](https://github.com/jenzylove/gridtrip/tree/main/port/patches).

### What you will learn

- How to boot a QNX 8.0 target in QEMU with `mkqnximage`, with KVM and a real Ethernet bridge to the host
- How to cross compile a CMake project for QNX with a toolchain file and `qcc`
- Four porting problems that come up with almost any Linux or BSD C library on QNX, and how to fix each one
- How to open the cloning `/dev/bpf` device on io-sock
- How to read and write a classic BPF program by hand, and why a VLAN tag makes a naive filter drop every GOOSE frame
- How to give one process access to `/dev/bpf` with an ACL while a web facing process is refused

### What you need

- A Linux host, or Windows 11 with WSL2 and Ubuntu. Your CPU must support virtualization (Intel VT-x or AMD-V).
- A free QNX account and a QNX SDP 8.0 licence. A non commercial licence is free.
- About 10 GB of disk space.
- `git`, `cmake` (3.28 was used), `ninja`, `qemu-system-x86`, `bridge-utils`, `dnsmasq`, `tcpdump`.

---

## Install QNX SDP 8.0 and the host tools
Duration: 15:00

**Goal:** a host shell where `qcc`, `mkqnximage` and the QNX headers are on the path.

1. Install the QNX Software Center from [qnx.com](https://www.qnx.com/products/everywhere/), sign in, and install **QNX Software Development Platform 8.0** into `~/qnx800`.

2. Install the host tools:

   ```bash
   sudo apt-get install -y git cmake ninja-build qemu-system-x86 qemu-utils \
       bridge-utils dnsmasq tcpdump
   ```

3. Load the QNX environment. Do this in every new shell:

   ```bash
   source ~/qnx800/qnxsdp-env.sh
   echo $QNX_TARGET
   qcc -V
   ```

**Expected output:**

```
/home/<you>/qnx800/target/qnx
cc: targets available in /home/<you>/qnx800/host/linux/x86_64/etc/qcc:
	12.2.0,gcc_ntoaarch64le_gpp
	12.2.0,gcc_ntoaarch64le
	12.2.0,gcc_ntox86_64	(default)
	12.2.0,gcc_ntoaarch64le_cxx
```

**Check:** `gcc_ntox86_64` and `gcc_ntoaarch64le` are both listed. Those are the two names the toolchain files in the step *Write a CMake toolchain file for qcc* use.

---

## Give QEMU KVM and a network bridge
Duration: 10:00

**Goal:** QEMU can use hardware virtualization, and the QNX guest sits on a Linux bridge called `br0` that hands out addresses, so the host can see every frame the guest sends.

GOOSE frames are not IP traffic, so the usual QEMU user mode network will not carry them. A bridge will.

1. **WSL2 only:** turn on nested virtualization. In `C:\Users\<you>\.wslconfig`:

   ```ini
   [wsl2]
   nestedVirtualization=true
   ```

   Then run `wsl --shutdown` in Windows and open Ubuntu again.

2. Save this as `qnx-net-up.sh` and run it as root (`sudo bash qnx-net-up.sh`). It is safe to run again after every reboot.

   ```bash
   #!/bin/bash
   # Root: KVM access plus br0 with DHCP for QNX QEMU guests (WSL2)
   modprobe kvm_intel 2>/dev/null; chmod 666 /dev/kvm 2>/dev/null
   brctl show | grep -q ^br0 || brctl addbr br0
   ip addr show br0 | grep -q 172.31.1.1 || ifconfig br0 172.31.1.1/24 up
   pgrep -f 'dnsmasq.*interface=br0' >/dev/null || dnsmasq --interface=br0 --bind-interfaces \
       --except-interface=lo --port=0 --dhcp-range=172.31.1.2,172.31.1.254 \
       --dhcp-leasefile=/var/lib/misc/br0.leases
   ```

   Use `kvm_amd` instead of `kvm_intel` on an AMD CPU. `--port=0` turns off the DNS part of dnsmasq, so it only serves DHCP.

3. Allow QEMU's bridge helper to attach guests to `br0`:

   ```bash
   sudo mkdir -p /etc/qemu
   echo "allow br0" | sudo tee -a /etc/qemu/bridge.conf
   ls -l /usr/lib/qemu/qemu-bridge-helper
   ```

**Expected output:**

```
-rwsr-xr-x 1 root root 687280 Nov  3 20:28 /usr/lib/qemu/qemu-bridge-helper
```

The `s` in `-rwsr` matters: the helper runs as root so your own user can start the VM.

**Check:**

```bash
ls -l /dev/kvm
ip -br addr show br0
```

```
crw-rw-rw- 1 root root 10, 232 Dec 12 20:45 /dev/kvm
br0              UP             172.31.1.1/24 fe80::2c75:73ff:feda:34e1/64
```

---

## Build and boot a QNX 8.0 target with mkqnximage
Duration: 10:00

**Goal:** a running QNX 8.0 x86_64 guest you can reach as root over ssh.

`mkqnximage` ships with the SDP. It builds a bootable image and a disk from a set of options, and can run it in QEMU.

1. Make an ssh key if you do not have one (`ssh-keygen -t ed25519`), then build and start the image:

   ```bash
   source ~/qnx800/qnxsdp-env.sh
   mkdir -p ~/qnxvm && cd ~/qnxvm
   mkqnximage --noprompt --clean --type=qemu --arch=x86_64 --cpu=4 --ram=2G \
       --root=yes --ssh-ident=$HOME/.ssh/id_ed25519.pub
   setsid nohup mkqnximage --noprompt --run=-h >/tmp/run.log 2>&1 < /dev/null &
   for i in $(seq 1 40); do grep -q "Startup complete" output/qemu.out 2>/dev/null && break; sleep 2; done
   tail -1 output/qemu.out
   ```

   `--root=yes` lets root log in over ssh with your key, which you need for the raw network examples. `--run=-h` runs QEMU headless; the console goes to `output/qemu.out`.

**Expected output:**

```
Startup complete
```

2. See how QEMU was started. This shows the guest is on `br0`, with KVM:

   ```bash
   ps -eo args | grep '[q]emu-system'
   ```

   ```
   qemu-system-x86_64 -smp 4 --enable-kvm --cpu host -m 2G -drive file=output/disk-qemu.vmdk,if=ide,id=drv0 -netdev bridge,br=br0,id=net0 -device virtio-net-pci,netdev=net0,mac=52:54:00:46:6e:14 ...
   ```

3. Find the guest's address in the dnsmasq lease file and log in:

   ```bash
   cat /var/lib/misc/br0.leases
   IP=$(sort -n /var/lib/misc/br0.leases | tail -1 | awk '{print $3}')
   ssh root@$IP 'uname -a; ifconfig vtnet0'
   ```

**Expected output:**

```
1797108370 52:54:00:46:6e:14 172.31.1.97 * ff:00:46:6e:14:00:01:00:01:32:aa:49:92:52:54:00:46:6e:14
QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
vtnet0: flags=8843<UP,BROADCAST,RUNNING,SIMPLEX,MULTICAST> metric 0 mtu 1500
	options=ec07bb<RXCSUM,TXCSUM,VLAN_MTU,VLAN_HWTAGGING,JUMBO_MTU,VLAN_HWCSUM,TSO4,TSO6,LRO,VLAN_HWTSO,LINKSTATE,RXCSUM_IPV6,TXCSUM_IPV6,HWSTATS>
	ether 52:54:00:46:6e:14
	inet6 fe80::5054:ff:fe46:6e14%vtnet0 prefixlen 64 scopeid 0x5
	inet 172.31.1.97 netmask 0xffffff00 broadcast 172.31.1.255
	media: Ethernet autoselect (10Gbase-T <full-duplex>)
```

Your MAC and address will differ. Write down the interface name: on this image the virtio card is `vtnet0`. Every GOOSE command below uses it.

**Check:** `uname` prints `QNX ... 8.0.0`, and `vtnet0` has an address in `172.31.1.0/24`.

---

## Write a CMake toolchain file for qcc
Duration: 5:00

**Goal:** CMake builds for QNX with `qcc`, finds headers and libraries only in the QNX target tree, and still runs host programs from the host.

Create `qnx-x86_64.cmake`:

```cmake
# CMake toolchain for QNX SDP 8.0 (source qnxsdp-env.sh first)
set(CMAKE_SYSTEM_NAME QNX)
set(CMAKE_SYSTEM_VERSION 8.0.0)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(arch gcc_ntox86_64)
set(CMAKE_C_COMPILER qcc)
set(CMAKE_C_COMPILER_TARGET ${arch})
set(CMAKE_CXX_COMPILER q++)
set(CMAKE_CXX_COMPILER_TARGET ${arch})
set(CMAKE_SYSROOT $ENV{QNX_TARGET})
set(CMAKE_FIND_ROOT_PATH $ENV{QNX_TARGET} $ENV{QNX_TARGET}/x86_64)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
```

What each part does:

- `CMAKE_SYSTEM_NAME QNX` turns on CMake's built in QNX platform support, which knows how to pass a target to `qcc` with `-V`. It also makes `${CMAKE_SYSTEM_NAME} MATCHES "QNX"` true, which you will use in the step *Fix the four things that break*.
- `CMAKE_C_COMPILER_TARGET` is the `qcc` target from the step *Install QNX SDP 8.0 and the host tools*.
- The `FIND_ROOT_PATH` lines make `find_library` and `find_path` look only inside `$QNX_TARGET`, so nothing from the Linux host leaks into the QNX build.

For 64 bit Arm, copy the file to `qnx-aarch64le.cmake` and change three lines: `CMAKE_SYSTEM_PROCESSOR aarch64`, `arch gcc_ntoaarch64le`, and `$ENV{QNX_TARGET}/aarch64le`. Both files are in [`port/cmake`](https://github.com/jenzylove/gridtrip/tree/main/port/cmake).

**Check:** the file names `$ENV{QNX_TARGET}`, so CMake only works after `source ~/qnx800/qnxsdp-env.sh`. If you forget, the compiler check fails because `qcc` is not found.

---

## Fix the four things that break
Duration: 20:00

**Goal:** understand and fix the four problems that stop libiec61850 v1.6.2.1 from building and running on QNX.

Get the source at a fixed tag:

```bash
git clone --depth 1 --branch v1.6.2.1 https://github.com/mz-automation/libiec61850.git
cd libiec61850
```

If you configure it now with the toolchain file and build, it fails. Here is why, one problem at a time. Each fix is a patch in [`port/patches`](https://github.com/jenzylove/gridtrip/tree/main/port/patches).

### Problem 1: CMake has no QNX branch

`hal/CMakeLists.txt` picks a set of platform sources: macOS, FreeBSD, Windows, and everything else gets the Linux layer. On QNX the Linux Ethernet layer includes `linux/filter.h` and `linux/version.h`, which do not exist, and it uses Linux packet sockets, which io-sock does not have.

io-sock is derived from the FreeBSD network stack, so the right layers are the **BSD** ones: `socket_bsd.c` for TCP and UDP and `ethernet_bsd.c` for raw frames through BPF. Threads, files and the serial port are plain POSIX, so the Linux versions of those work.

Add a QNX source list and a branch for it ([patch 0001](https://github.com/jenzylove/gridtrip/blob/main/port/patches/0001-cmake-add-QNX-target.patch)):

```cmake
# QNX 8.0: io-sock is derived from the FreeBSD network stack, so the BSD
# socket and BPF Ethernet layers apply; threads are POSIX as on Linux.
set (libhal_qnx_SRCS
 ${CMAKE_CURRENT_LIST_DIR}/socket/bsd/socket_bsd.c
 ${CMAKE_CURRENT_LIST_DIR}/ethernet/bsd/ethernet_bsd.c
 ${CMAKE_CURRENT_LIST_DIR}/thread/linux/thread_linux.c
 ${CMAKE_CURRENT_LIST_DIR}/filesystem/linux/file_provider_linux.c
 ${CMAKE_CURRENT_LIST_DIR}/time/unix/time.c
 ${CMAKE_CURRENT_LIST_DIR}/serial/linux/serial_port_linux.c
 ${CMAKE_CURRENT_LIST_DIR}/memory/lib_memory.c
)
...
ELSEIF(${CMAKE_SYSTEM_NAME} MATCHES "QNX")
set (libhal_SRCS
    ${libhal_qnx_SRCS}
)
ELSEIF(${CMAKE_SYSTEM_NAME} MATCHES "FreeBSD")
```

The QNX branch goes **before** the FreeBSD one and after `IF(APPLE)`.

### Problem 2: There is no libpthread, and sockets live in libsocket

The library links `-lpthread -lrt` on every `UNIX` system. On QNX, threads and clocks are part of libc, and there is no libpthread to link:

```bash
ls $QNX_TARGET/x86_64/lib/libpthread*
ls $QNX_TARGET/x86_64/lib/libsocket*
```

```
ls: cannot access '/home/<you>/qnx800/target/qnx/x86_64/lib/libpthread*': No such file or directory
/home/<you>/qnx800/target/qnx/x86_64/lib/libsocket.so
/home/<you>/qnx800/target/qnx/x86_64/lib/libsocket.so.4
/home/<you>/qnx800/target/qnx/x86_64/lib/libsocket.so.4.sym
```

The BSD socket calls are in `libsocket` instead. In `hal/CMakeLists.txt`:

```cmake
IF(${CMAKE_SYSTEM_NAME} MATCHES "QNX")
    # QNX: pthreads and clocks are in libc; BSD sockets are in libsocket
    target_link_libraries (hal socket)
ELSEIF(UNIX)
    target_link_libraries (hal
        -lpthread
        -lrt
    )
ENDIF()
```

and in `src/CMakeLists.txt`, link only `libm`:

```cmake
IF(${CMAKE_SYSTEM_NAME} MATCHES "QNX")
    # QNX: pthreads and clocks are in libc; libm is separate
    target_link_libraries (iec61850 -lm)
ELSEIF(UNIX)
```

### Problem 3: struct dirent has no d_type

The file service lists directories and asks each entry whether it is a directory with `dir->d_type == DT_DIR`. QNX's `struct dirent` has no `d_type` field.

QNX has its own way: ask the filesystem to attach a `stat` record to every entry with `dircntl(D_FLAG_STAT)`, then walk the extra records that follow the name with the `_DEXTRA_*` macros. All of it is in `<dirent.h>`:

```bash
grep -n 'D_FLAG_STAT \|struct dirent_extra_stat' $QNX_TARGET/usr/include/dirent.h
```

```
119:struct dirent_extra_stat {
210:#define		D_FLAG_STAT     0x00000002	/* Attempt to return extra stat information */
```

In `hal/filesystem/linux/file_provider_linux.c`, set the flag when the directory is opened ([patch 0003](https://github.com/jenzylove/gridtrip/blob/main/port/patches/0003-filesystem-QNX-directory-type-via-dirent-extra.patch)):

```c
DIR* dirHandle = opendir(directoryName);

#if defined(__QNX__)
    /* ask the QNX filesystem to attach a stat record to every entry */
    if (dirHandle)
        dircntl(dirHandle, D_SETFLAG, dircntl(dirHandle, D_GETFLAG) | D_FLAG_STAT);
#endif
```

and read it for each entry:

```c
#if defined(__QNX__)
    /* QNX dirent has no d_type: read the attached stat record */
    struct dirent_extra* extra;
    *isDirectory = false;
    for (extra = _DEXTRA_FIRST(dir); _DEXTRA_VALID(extra, dir); extra = _DEXTRA_NEXT(extra)) {
        if (extra->d_type == _DTYPE_STAT || extra->d_type == _DTYPE_LSTAT) {
            *isDirectory = S_ISDIR(((struct dirent_extra_stat*) extra)->d_stat.st_mode) ? true : false;
            break;
        }
    }
#else
    if (dir->d_type == DT_DIR)
        *isDirectory = true;
    else
        *isDirectory = false;
#endif
```

This costs no extra system call per entry: the filesystem fills in the stat record while it reads the directory.

### Problem 4: POLL_IN is not a poll flag

In `hal/socket/bsd/socket_bsd.c`:

```c
self->fds[i].events = POLL_IN;
```

`POLL_IN` is a `si_code` value for `SIGPOLL` from `<signal.h>`. The poll flag is `POLLIN`. The code works on Linux and FreeBSD only because both happen to give `POLL_IN` the value 1, the same as `POLLIN`. QNX does not expose `POLL_IN` there, so the build stops. This is an upstream bug on every platform. The fix is one character ([patch 0002](https://github.com/jenzylove/gridtrip/blob/main/port/patches/0002-socket-bsd-use-POLLIN-poll-flag.patch)):

```c
self->fds[i].events = POLLIN;
```

**Check:** apply the three patches. All of them must apply cleanly to v1.6.2.1:

```bash
git apply --check /path/to/port/patches/000[1-3]*.patch && echo ok
```

---

## Cross compile libiec61850
Duration: 5:00

**Goal:** the shared library and the GOOSE example programs, built for QNX x86_64.

The repository's [`port/build.sh`](https://github.com/jenzylove/gridtrip/blob/main/port/build.sh) does the whole thing: clone at the tag, apply every patch, configure with the toolchain file, build.

```bash
git clone https://github.com/jenzylove/gridtrip.git
cd gridtrip
port/build.sh x86_64          # or: port/build.sh aarch64le
```

The heart of the script is two CMake calls:

```bash
cmake -S . -B "build-qnx-$ARCH" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$HERE/cmake/qnx-$ARCH.cmake" -DBUILD_EXAMPLES=ON
cmake --build "build-qnx-$ARCH"
```

**Expected output:** the build ends at step 459 of 459 for each architecture, with `libiec61850.so.1.6.2` and 39 example programs. Check the results:

```bash
B=third_party/libiec61850/build-qnx-x86_64
file $B/src/libiec61850.so.1.6.2
readelf -d $B/examples/goose_publisher/goose_publisher_example | grep NEEDED
readelf -l $B/examples/goose_publisher/goose_publisher_example | grep interpreter
```

```
libiec61850.so.1.6.2: ELF 64-bit LSB shared object, x86-64, version 1 (SYSV), dynamically linked, BuildID[md5/uuid]=215632aa2dc5bb66793f1b3773dec07d, with debug_info, not stripped
 0x0000000000000001 (NEEDED)             Shared library: [libsocket.so.4]
 0x0000000000000001 (NEEDED)             Shared library: [libm.so.3]
 0x0000000000000001 (NEEDED)             Shared library: [libc.so.6]
 0x0000000000000001 (NEEDED)             Shared library: [libgcc_s.so.1]
      [Requesting program interpreter: /usr/lib/ldqnx-64.so.2]
```

The aarch64le build gives `ELF 64-bit LSB shared object, ARM aarch64`.

**Check:** the example needs only `libsocket`, `libm`, `libc` and `libgcc_s`, which every QNX image has. No `libpthread`. libiec61850 itself is linked in statically, so you can copy the one file to the target and run it.

At this point everything compiles. It does not yet work on the wire. The next two steps fix that.

---

## Open the cloning /dev/bpf device
Duration: 10:00

**Goal:** the BSD Ethernet layer opens the packet filter that QNX 8.0 actually provides.

Copy the GOOSE examples to the target, built **without** patch 0004, and run the publisher:

```bash
scp $B/examples/goose_publisher/goose_publisher_example root@$IP:/tmp/
ssh root@$IP '/tmp/goose_publisher_example vtnet0'
```

```
Error opening BPF file handle!
```

The upstream BSD layer looks for numbered devices, `/dev/bpf0` to `/dev/bpf98`, and takes the first free one. QNX 8.0, like current FreeBSD, provides one **cloning** device instead: every `open("/dev/bpf")` gets its own private filter instance. Look on the target:

```bash
ssh root@$IP 'ls -l /dev/bpf*'
```

```
crw-rw----+ 1 root root 0,   1 2026-12-12 19:46 /dev/bpf
```

One node, no numbers. The `+` at the end of the mode means it carries an ACL; you will use that in the step *Lock it down: /dev/bpf for the publisher only*.

Try the cloning device first and keep the old loop as a fallback ([patch 0004](https://github.com/jenzylove/gridtrip/blob/main/port/patches/0004-ethernet-bsd-cloning-bpf-device-VLAN-aware-filter-fixes.patch), in `hal/ethernet/bsd/ethernet_bsd.c`):

```c
/* Prefer the cloning device (QNX io-sock, current FreeBSD), then
 * fall back to the first unused numbered BPF device node. */
self->bpf = open("/dev/bpf", O_RDWR);
for (i = 0; (self->bpf == -1) && (i < 99); ++i)
{
    sprintf(bpfFileStringBuffer, "/dev/bpf%i", i);
    self->bpf = open(bpfFileStringBuffer, O_RDWR);
}
```

Fix the non blocking setup in the same function while you are there. Upstream reads the flags with `ioctl` and passes a **pointer** where `fcntl` expects the flags:

```c
optval = ioctl(self->bpf, F_GETFL);         /* before */
optval |= O_NONBLOCK;
if (fcntl(self->bpf, F_SETFL, &optval) == -1)
```

```c
optval = fcntl(self->bpf, F_GETFL);         /* after */
optval |= O_NONBLOCK;
if (fcntl(self->bpf, F_SETFL, optval) == -1)
```

The rest of the BPF setup is standard and works on io-sock unchanged: `BIOCSETIF` binds the device to `vtnet0`, `BIOCIMMEDIATE` delivers each frame as it arrives, `BIOCPROMISC` lets multicast GOOSE addresses through, and `BIOCSETF` installs the filter program from the next step.

**Check:** rebuild and run the publisher again. The error is gone: the program prints `Using interface vtnet0`, sends four GOOSE messages one second apart and exits. The step *Publish GOOSE from QNX and capture it on the host* proves the frames are really on the wire.

---

## Write a VLAN aware BPF filter
Duration: 15:00

**Goal:** a filter that passes GOOSE frames whether or not they carry an IEEE 802.1Q VLAN tag.

With the step *Open the cloning /dev/bpf device* done, the publisher works. The subscriber does not: run it on QNX while the host publishes, and it prints nothing, even though QNX's own `tcpdump -i vtnet0` shows the frames arriving. The frames reach io-sock, and the library's BPF filter throws them away.

### Where the EtherType really is

A GOOSE frame is almost always VLAN tagged, because the tag carries the priority that switches use to put trips ahead of other traffic. Here is the start of a real one, as tcpdump decoded it in the step *Publish GOOSE from QNX and capture it on the host*:

| Offset | Bytes | Meaning |
|---|---|---|
| 0 to 5 | `01 0c cd 01 00 01` | destination: the GOOSE multicast address |
| 6 to 11 | `52 54 00 46 6e 14` | source: the QNX guest |
| **12 to 13** | **`81 00`** | **802.1Q tag protocol ID** |
| 14 to 15 | `80 00` | tag control: priority 4, VLAN 0 |
| **16 to 17** | **`88 b8`** | **EtherType: GOOSE** |
| 18 to 19 | `03 e8` | GOOSE APPID 1000 |

The upstream filter loads the half word at offset 12 and compares it with `0x88b8`. On a tagged frame, offset 12 holds `0x8100`, so every tagged GOOSE frame is dropped.

Why did nobody notice? On Linux the packet socket usually gets the frame after the kernel has moved the tag out of the packet into metadata, so offset 12 really is `0x88b8` there. BPF on BSD stacks, and on io-sock, sees the frame as it was on the wire, tag included.

### The program

Classic BPF is a tiny machine with one accumulator `A`. Each instruction is `{ code, jt, jf, k }`. The ones used here:

| Code | Meaning |
|---|---|
| `0x00` | `ld #k`: A = k |
| `0x20` | `ld [k]`: A = 32 bit word at packet offset k |
| `0x28` | `ldh [k]`: A = 16 bit half word at packet offset k |
| `0x15` | `jeq #k, jt, jf`: if A == k skip jt instructions, else skip jf |
| `0x06` | `ret #k`: accept k bytes of the frame (0 drops it) |

Jumps are relative: a jump with offset `n` from instruction `i` lands on instruction `i + 1 + n`.

The patched program in `Ethernet_createSocket` ([patch 0004](https://github.com/jenzylove/gridtrip/blob/main/port/patches/0004-ethernet-bsd-cloning-bpf-device-VLAN-aware-filter-fixes.patch)):

```c
struct bpf_insn destAddrFiltCode[] =
{
    /* Destination address filter, enabled by setting insn 0 to 1. The
     * address is compared as big endian words, as BPF loads them. */
    {0x00, 0, 0, 0x00000000},   /*  0 A0: ld #0                     */
    {0x15, 4, 0, 0x00000000},   /*  1     jeq #0, P0, A1            */
    {0x20, 0, 0, 0x00000002},   /*  2 A1: ld [2]                    */
    {0x15, 0, 10, 0x00000000},  /*  3     jeq #addr[2..5], A2, KO   */
    {0x28, 0, 0, 0x00000000},   /*  4 A2: ldh [0]                   */
    {0x15, 0, 8, 0x00000000},   /*  5     jeq #addr[0..1], P0, KO   */

    /* Ethertype filter, enabled by setting insn 6 to 1. Accepts the
     * ethertype directly or behind an IEEE 802.1Q VLAN tag, since
     * GOOSE and SV frames are normally VLAN tagged and BPF sees the tag. */
    {0x00, 0, 0, 0x00000000},   /*  6 P0: ld #0                     */
    {0x15, 5, 0, 0x00000000},   /*  7     jeq #0, OK, P1            */
    {0x28, 0, 0, 0x0000000c},   /*  8 P1: ldh [12]                  */
    {0x15, 3, 0, 0x00000000},   /*  9     jeq #etype, OK, V0        */
    {0x15, 0, 3, 0x00008100},   /* 10 V0: jeq #0x8100, V1, KO       */
    {0x28, 0, 0, 0x00000010},   /* 11 V1: ldh [16]                  */
    {0x15, 0, 1, 0x00000000},   /* 12     jeq #etype, OK, KO        */
    {0x06, 0, 0, 0x0000ffff},   /* 13 OK: ret #65535                */
    {0x06, 0, 0, 0x00000000}    /* 14 KO: ret #0                    */
};
```

Instructions 0 and 6 are switches. The library turns a check on by changing `ld #0` to `ld #1`; while the accumulator is 0, the following `jeq #0` jumps past that check. The EtherType goes into `k` of **both** compares, 9 and 12:

```c
self->bpfProgram.bf_insns[9].k = etherType;
self->bpfProgram.bf_insns[12].k = etherType;
```

Instruction 10 has no `ld` before it on purpose: when 9 does not match, the accumulator still holds the half word from offset 12, so 10 can test it for `0x8100` straight away.

### Do the jump arithmetic

Every jump target, worked out with `i + 1 + n`:

| Insn | Test | If true | If false |
|---|---|---|---|
| 1 | address filter off? | 1 + 1 + 4 = **6** (P0) | 1 + 1 + 0 = 2 (A1) |
| 3 | bytes 2 to 5 match? | 3 + 1 + 0 = 4 (A2) | 3 + 1 + 10 = **14** (KO) |
| 5 | bytes 0 to 1 match? | 5 + 1 + 0 = 6 (P0) | 5 + 1 + 8 = **14** (KO) |
| 7 | type filter off? | 7 + 1 + 5 = **13** (OK) | 7 + 1 + 0 = 8 (P1) |
| 9 | offset 12 is the type? | 9 + 1 + 3 = **13** (OK) | 9 + 1 + 0 = 10 (V0) |
| 10 | offset 12 is `0x8100`? | 10 + 1 + 0 = 11 (V1) | 10 + 1 + 3 = **14** (KO) |
| 12 | offset 16 is the type? | 12 + 1 + 0 = **13** (OK) | 12 + 1 + 1 = **14** (KO) |

Three things to get right when you add instructions to a filter like this:

1. Every forward jump that crosses the new instructions grows. Upstream's `jeq` at 3 jumped 7 to reach KO; with three more instructions it jumps 10. The same for 5 (5 became 8) and 7 (2 became 5).
2. `bf_len` must match the array. Upstream hard coded `bf_len = 12`. Count it instead:

   ```c
   self->bpfProgram.bf_len = sizeof(destAddrFiltCode) / sizeof(destAddrFiltCode[0]);
   ```

3. The kernel checks the program when you install it with `BIOCSETF`. A jump past the end or a program that does not end in `ret` is refused, so check that call's return value.

### The address filter had two bugs too

Upstream filled in the address compare with `memcpy(&insns[5].k, &addr, 2)`: that copies the first two bytes of the **pointer** `addr`, not of the address. It also copied in host byte order, while BPF loads words from the packet big endian. Build the constants from the bytes in network order:

```c
self->bpfProgram.bf_insns[3].k = ((uint32_t) addr[2] << 24) | ((uint32_t) addr[3] << 16) |
                                 ((uint32_t) addr[4] << 8) | (uint32_t) addr[5];
self->bpfProgram.bf_insns[5].k = ((uint32_t) addr[0] << 8) | (uint32_t) addr[1];
```

**Check:** apply patch 0004 (or run `port/build.sh x86_64`, which applies all seven), rebuild, and copy the examples again. The steps *Publish GOOSE from QNX and capture it on the host* and *Subscribe to GOOSE on QNX* test both directions.

---

## Publish GOOSE from QNX and capture it on the host
Duration: 5:00

**Goal:** see GOOSE frames sent by QNX arrive on the Linux bridge.

1. Copy the examples to the target:

   ```bash
   B=third_party/libiec61850/build-qnx-x86_64
   scp $B/examples/goose_publisher/goose_publisher_example \
       $B/examples/goose_subscriber/goose_subscriber_example \
       $B/examples/sv_publisher/sv_publisher_example root@$IP:/tmp/
   ```

2. In one host terminal, capture GOOSE (EtherType `0x88b8`) and Sampled Values (`0x88ba`) on `br0`. tcpdump's `ether proto` looks through a VLAN tag for you:

   ```bash
   sudo timeout 12 tcpdump -i br0 -e -nn -c 6 'ether proto 0x88b8 or ether proto 0x88ba'
   ```

3. In a second terminal, publish from QNX, GOOSE first, then a short burst of Sampled Values:

   ```bash
   ssh root@$IP 'cd /tmp && timeout 6 ./goose_publisher_example vtnet0'
   ssh root@$IP 'cd /tmp && (./sv_publisher_example vtnet0 >/tmp/sv.log 2>&1 &) ; sleep 2; slay sv_publisher_example'
   ```

**Expected output** on the host:

```
listening on br0, link-type EN10MB (Ethernet), snapshot length 262144 bytes
05:55:11.348705 52:54:00:46:6e:14 > 01:0c:cd:01:00:01, ethertype 802.1Q (0x8100), length 202: vlan 0, p 4, ethertype Unknown (0x88b8),
05:55:12.347420 52:54:00:46:6e:14 > 01:0c:cd:01:00:01, ethertype 802.1Q (0x8100), length 202: vlan 0, p 4, ethertype Unknown (0x88b8),
05:55:13.349518 52:54:00:46:6e:14 > 01:0c:cd:01:00:01, ethertype 802.1Q (0x8100), length 202: vlan 0, p 4, ethertype Unknown (0x88b8),
05:55:14.351565 52:54:00:46:6e:14 > 01:0c:cd:01:00:01, ethertype 802.1Q (0x8100), length 205: vlan 0, p 4, ethertype Unknown (0x88b8),
05:55:14.782386 52:54:00:46:6e:14 > 01:0c:cd:01:00:01, ethertype 802.1Q (0x8100), length 115: vlan 0, p 4, ethertype Unknown (0x88ba),
05:55:14.833331 52:54:00:46:6e:14 > 01:0c:cd:01:00:01, ethertype 802.1Q (0x8100), length 115: vlan 0, p 4, ethertype Unknown (0x88ba),
6 packets captured
24 packets received by filter
0 packets dropped by kernel
```

Add `-X` to see inside a frame. The first GOOSE frame from the same capture:

```
	0x0000:  03e8 00b8 0000 0000 6181 ad80 2973 696d  ........a...)sim
	0x0010:  706c 6549 4f47 656e 6572 6963 494f 2f4c  pleIOGenericIO/L
	0x0020:  4c4e 3024 474f 2467 6362 416e 616c 6f67  LN0$GO$gcbAnalog
	0x0030:  5661 6c75 6573 8102 01f4 8223 7369 6d70  Values.....#simp
```

`03e8` is APPID 1000, `00b8` the length, and the text is the control block reference `simpleIOGenericIO/LLN0$GO$gcbAnalogValues`.

**Check:**

- The source MAC is the QNX guest's (`52:54:00:46:6e:14` here, yours from the step *Build and boot a QNX 8.0 target with mkqnximage*).
- Each frame is `802.1Q`, `vlan 0, p 4`, then `0x88b8`. That is the tag the step *Write a VLAN aware BPF filter* is about.
- The GOOSE frames come one second apart, and the fourth is 3 bytes longer: the example adds a value to the data set on purpose before its last message, to show what an invalid message looks like.

---

## Subscribe to GOOSE on QNX
Duration: 10:00

**Goal:** QNX receives tagged GOOSE frames from another machine and decodes them.

1. Build libiec61850 natively on the host, so the host can publish. The same tag, no patches, no toolchain file:

   ```bash
   cd libiec61850
   cmake -S . -B build-host -G Ninja -DBUILD_EXAMPLES=ON
   cmake --build build-host
   ```

2. Start the subscriber on QNX. `-tt` gives it a terminal so its output is not buffered:

   ```bash
   ssh -tt root@$IP 'cd /tmp && ./goose_subscriber_example vtnet0'
   ```

3. In a second terminal, publish from the host into the bridge. Raw sockets on Linux need root:

   ```bash
   sudo timeout 6 build-host/examples/goose_publisher/goose_publisher_example br0
   ```

**Expected output** on QNX, one block per frame:

```
Set interface id: vtnet0
GOOSE event:
  stNum: 1 sqNum: 0
  ...
  message is valid
  allData: {1234,19840101000000.000Z,5678}
GOOSE event:
  stNum: 1 sqNum: 1
  ...
```

(The `timeToLive` and `timestamp` lines are left out above.) `sqNum` counts 0, 1, 2 while `stNum` stays 1.

**Check:** you see `message is valid` and `allData` with the publisher's values. If you see nothing, look at the raw traffic from QNX's side:

```bash
ssh -tt root@$IP 'tcpdump -i vtnet0 -e -nn -c 3 "ether proto 0x88b8 or vlan"'
```

If tcpdump on QNX shows the frames and the subscriber does not, the filter is still dropping them: patch 0004 is not in the binary you copied.

GOOSE now works both ways on QNX 8.0 through io-sock and BPF, with no UDP fallback.

---

## Lock it down: /dev/bpf for the publisher only
Duration: 15:00

**Goal:** the process that must publish GOOSE can open `/dev/bpf`; a web facing process on the same box cannot, even if an attacker takes it over.

So far every example ran as root. Anyone who controls a root process can now forge a trip on the station bus. In GridTrip, the front panel is a web server, so it is the part most likely to be taken over. It must never reach the packet filter.

1. Look at who may open `/dev/bpf`:

   ```bash
   ssh root@$IP 'getfacl /dev/bpf'
   ```

   ```
   # file: /dev/bpf
   # owner: root
   # group: root
   # flags: ---
   user::rw-
   user:38:rw-
   group::---
   mask::rw-
   other::---
   ```

   Mode 660 plus an ACL. A user that is not the owner, not in the group, and has no `user:` entry gets nothing. io-sock is the resource manager behind `/dev/bpf`, and it checks this on every `open()`.

2. Run each part of the system under its own user ID, never root, and add an ACL entry only for the IDs that speak on the station bus. In GridTrip those are the simulated plant (2010), the relay (2011) and the breaker (2012); the web panel runs as 2020 and gets no entry:

   ```bash
   setfacl -m u:2010:rw,u:2011:rw,u:2012:rw /dev/bpf
   ```

   Then start each process under its user ID and its security type with `on`:

   ```bash
   on -T gt_relay_t -u 2011:2011 ./gt-relay -i vtnet0 &
   on -T gt_panel_t -u 2020:2020 ./gt-panel &
   ```

   This is what [`deploy/start-secure.sh`](https://github.com/jenzylove/gridtrip/blob/main/deploy/start-secure.sh) does for all four processes.

3. Try it as the panel. GridTrip's attack tool, `gt-attack`, runs each attack under the type and user it is started as and prints whether QNX allowed it:

   ```bash
   on -T gt_panel_t -u 2020:2020 /data/gridtrip/bin/gt-attack -P <pid of gt-plant>
   ```

**Expected output** (from [`evidence/security/2026-12-08-attack.txt`](https://github.com/jenzylove/gridtrip/blob/main/evidence/security/2026-12-08-attack.txt)):

```
S1.1  | open /dev/bpf (raw Ethernet)                               | DENIED  | Permission denied          | resource manager (io-sock: owner and ACL of /dev/bpf)
S1.3  | open a raw IP socket                                       | DENIED  | Operation not permitted    | resource manager (io-sock: network/rawsocket ability from the policy)
```

The same tool run as root, the way an unprotected deployment starts the panel:

```
S1.1  | open /dev/bpf (raw Ethernet)                               | ALLOWED | -                          | resource manager (io-sock: owner and ACL of /dev/bpf)
S1.2  | send a GOOSE frame on the station bus                      | ALLOWED | -                          | resource manager (io-sock) | 60 byte GOOSE frame sent (appId 0x3FFF, ignored by the IEDs)
```

**Check:** as uid 2020 the `open("/dev/bpf")` fails with `EACCES`, while the relay, as uid 2011 with an ACL entry, keeps publishing and receiving GOOSE.

### Why the ACL is not enough on its own

The ACL closes `/dev/bpf`. A taken over process could still try other ways onto the wire or into the relay: a raw IP socket, raising its priority to the relay's level, connecting straight to the breaker's channel, becoming root, starting a shell. A QNX security policy (`secpolcompile`, booted with `secpolpush` in secure mode) gives every process a type with only the abilities and channel connections it was seen to need, and the kernel refuses everything else. In GridTrip the panel's type has no `network/rawsocket`, `priority`, `spawn`, `setuid` or `mem_phys` ability, and no right to connect to the breaker mechanism. With the policy on, 23 of 24 attacks from the panel are refused (full system run, 12 December 2026).

Read the full model, with every attack and which part of QNX stopped it: [docs/SECURITY.md](https://github.com/jenzylove/gridtrip/blob/main/docs/SECURITY.md). The policy itself, commented: [security/gridtrip.policy](https://github.com/jenzylove/gridtrip/blob/main/security/gridtrip.policy).

---

## Troubleshooting
Duration: 2:00

| What you see | Why | Fix |
|---|---|---|
| `Error opening BPF file handle!` | The library only tries `/dev/bpf0` to `/dev/bpf98`; QNX 8.0 has the cloning `/dev/bpf` | Patch 0004, the step *Open the cloning /dev/bpf device* |
| Same error, as a non root user | No ACL entry for your user ID on `/dev/bpf` | `setfacl -m u:<uid>:rw /dev/bpf`, the step *Lock it down: /dev/bpf for the publisher only* |
| The subscriber prints nothing, but `tcpdump` on QNX shows the frames | The BPF filter compares offset 12 only and drops tagged frames | Patch 0004, the step *Write a VLAN aware BPF filter* |
| `linux/filter.h` not found | CMake chose the Linux HAL | Patch 0001, *Fix the four things that break*, problem 1 |
| The link fails on `-lpthread` | QNX has no libpthread | Patch 0001, *Fix the four things that break*, problem 2 |
| Compile error on `d_type` | QNX `struct dirent` has no `d_type` | Patch 0003, *Fix the four things that break*, problem 3 |
| Compile error on `POLL_IN` | It is a signal code, not a poll flag | Patch 0002, *Fix the four things that break*, problem 4 |
| CMake cannot find `qcc` | The QNX environment is not loaded in this shell | `source ~/qnx800/qnxsdp-env.sh` |
| `Startup complete` never appears | No KVM, or `br0` is missing | Run `qnx-net-up.sh` as root; in WSL2 check `nestedVirtualization=true` |
| QEMU stops with an error about the bridge helper or `br0` | `br0` is not allowed in `/etc/qemu/bridge.conf` | `echo "allow br0" \| sudo tee -a /etc/qemu/bridge.conf` |
| The host tcpdump sees nothing | Wrong interface on either side | Capture on `br0` on the host; publish on `vtnet0` on QNX |
| Sampled Values at 4000 frames a second lose frames | The default BPF buffer holds only a few dozen frames | Patch 0005 asks for 512 KB with `BIOCSBLEN` before `BIOCSETIF`, and adds `Ethernet_getStatistics()` to read the kernel's drop counter |

---

## What you built
Duration: 1:00

- A QNX 8.0 target in QEMU with KVM, bridged to the host so raw Ethernet is visible from both sides.
- libiec61850 cross compiled for QNX x86_64 (and aarch64le) with a CMake toolchain file, using its BSD socket and BPF layers on io-sock.
- Fixes for four porting problems that apply to many libraries: a missing CMake platform branch, libpthread and libsocket, `d_type` through `dirent_extra`, and `POLL_IN` against `POLLIN`.
- A BSD Ethernet layer that opens the cloning `/dev/bpf`, sets non blocking mode correctly, and filters GOOSE with or without a VLAN tag.
- GOOSE published from QNX and captured on Linux, and GOOSE from Linux received and decoded on QNX.
- `/dev/bpf` closed to everything except the processes that speak on the station bus.

Four of the bugs fixed here (`POLL_IN`, the cloning device, `fcntl`, the VLAN filter) affect every BSD style system, not only QNX.

### Where to go next

- Build for a Raspberry Pi 4: `port/build.sh aarch64le`.
- Run it on real Arm hardware. The port ran on QNX OS 8.0.5 on an AWS Graviton3: 40 of 47 examples passed in the full run, and with the target clock set all 42 it ran passed. [The run](https://github.com/jenzylove/gridtrip/blob/main/evidence/hw/2026-12-14-graviton/07b-port-clock-set.txt).
- Sampled Values at 4000 frames a second with [patch 0005](https://github.com/jenzylove/gridtrip/blob/main/port/patches/0005-ethernet-bsd-larger-BPF-buffer-and-drop-counters.patch).
- See what GridTrip builds on this port: a protection relay whose live state is a file, `cat /dev/gridtrip/relay`. [Repository](https://github.com/jenzylove/gridtrip), [site](https://gridtrip.vercel.app/).
- The port spikes this codelab is based on: [01, the build](https://github.com/jenzylove/gridtrip/blob/main/docs/spikes/01-libiec61850-qnx-build.md) and [02, raw Ethernet](https://github.com/jenzylove/gridtrip/blob/main/docs/spikes/02-raw-ethernet-goose-sv-on-qnx.md).
