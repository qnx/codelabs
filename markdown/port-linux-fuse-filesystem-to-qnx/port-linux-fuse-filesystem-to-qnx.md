id: port-linux-fuse-filesystem-to-qnx
title: Port a Linux FUSE Filesystem to QNX 8.0 as a Resource Manager
summary: Take the Linux exFAT FUSE driver, build it for QNX 8.0 with seven added lines, mount it as a native resource manager, then kill it and watch it get checked and restarted.
categories: Porting & Open Source
tags: intermediate
platforms: QEMU
published: 2026-12-05
status: published
authors: Gowtham Sarveswaran
feedback_link: https://github.com/qnx/codelabs/issues

# Port a Linux FUSE Filesystem to QNX 8.0 as a Resource Manager

## Overview
Duration: 2:00

A filesystem written for Linux's FUSE API is a user process with a table of
callbacks: `getattr`, `readdir`, `open`, `read`, `write`. On QNX every
filesystem is already a user process, a *resource manager*, so the two fit
together without a kernel module.

In this codelab you take a real one, the
[exFAT FUSE driver](https://github.com/relan/exfat), and run it on QNX 8.0. You
add seven lines to its source. Then you kill it, watch the rest of the system
carry on, and have it checked and restarted.

It uses [QFuse](https://github.com/gowtham0992/qfuse), an open-source
`libfuse3` for QNX 8.0 that implements the FUSE high-level API on top of
`resmgr_attach()` and QNX message passing.

### What you'll learn

- How a FUSE callback table maps onto a QNX resource manager
- How to check, before compiling, whether a FUSE filesystem can be ported
- How to cross-compile one with `qcc` and `pkg-config`
- How to find and write the one platform change this driver needs
- How to mount it, inspect it, and stop it on QNX
- How a supervisor restarts a killed filesystem only after a check passes

### What you'll need

- A QNX Everywhere license and QNX SDP 8.0 installed on a Linux x86_64 host
- A QNX 8.0 target you can reach as root over SSH; a QEMU guest made with
  `mkqnximage` is enough
- On the host: `git`, `python3`, `make`, `pkg-config`, `patch` and `curl`
- About 30 minutes, most of it compiling

> **Note:** The same steps apply to any filesystem that uses the FUSE
> high-level API (`struct fuse_operations` and `fuse_main`). The last section
> is a checklist for your own.

## Why this works at all
Duration: 2:00

On Linux, a FUSE filesystem receives file requests from a kernel module
through `/dev/fuse`. QNX never needed that module. A resource manager
registers a path with `resmgr_attach()` and then receives `open`, `read`,
`write` and `stat` as messages straight from the client.

```text
Linux:  application -> kernel VFS -> fuse.ko -> /dev/fuse -> libfuse -> your callbacks
QNX:    application -> message pass ------------------------> QFuse  -> your callbacks
```

QFuse is a `libfuse3.a` that implements the FUSE API on top of that. The
filesystem's code keeps calling `fuse_main()` and filling in the same callback
table; underneath, QNX messages arrive instead of `/dev/fuse` packets. Each
mounted filesystem is one ordinary process.

## Build and install QFuse
Duration: 10:00

First find out which processor your target has: run `uname -m` on it. A
laptop's QEMU guest is usually `x86_64`; use `aarch64le` for an ARM target.

On the host, clone QFuse at its release tag and build it:

```bash
git clone https://github.com/gowtham0992/qfuse.git
cd qfuse
git checkout v0.9.3

export QNX_SDP_ROOT="${QNX_SDP_ROOT:-$HOME/qnx800}"   # where your SDP is installed
source "$QNX_SDP_ROOT/qnxsdp-env.sh"
command -v qcc pkg-config patch python3 make curl     # all six must print a path
export QFUSE_ARCH=x86_64                              # or aarch64le, to match the target
export QFUSE_REPO="$PWD"
make install
source scripts/target-config.sh
echo "$QFUSE_INSTALL_PREFIX"
```

`make install` downloads the libfuse 3.16.2 headers, checks them against
pinned hashes, and builds the library, the tools and the project's test
programs. It takes a minute or two.

The install prefix now holds `lib/libfuse3.a`, the FUSE headers, a `fuse3.pc`
file for pkg-config, and the target tools `bin/qfuse-mount` and
`bin/qfuse-unmount`. Nothing is written into your SDP.

## Take inventory before you compile
Duration: 3:00

Fetch the driver and look at what it asks of FUSE:

```bash
python3 scripts/fetch-exfat.py
rm -rf /tmp/exfat && mkdir -p /tmp/exfat && tar -xzf .cache/exfat-1.4.0.tar.gz -C /tmp/exfat --strip-components=1
python3 scripts/port-audit.py /tmp/exfat
cd /tmp/exfat
```

`port-audit.py` reads the source and compares it with what QFuse provides. For
this driver it reports the high-level API, which callbacks are called, every
libfuse function provided, the `-s` switch, and one file that stops on an
unknown platform: `libexfat/platform.h`. That last line is the whole port, as
the next step shows.

To see the same things by hand:

```bash
sed -n '/^static struct fuse_operations/,/^};/p' fuse/main.c
grep -n 'fuse_main\|"-s"' fuse/main.c
```

You are checking three things:

- **API level.** The driver uses the high-level API (`fuse_operations`,
  `fuse_main`). The low-level `fuse_lowlevel_ops` API is not supported.
- **Callbacks.** getattr, readdir, open, create, read, write, truncate,
  unlink, rmdir, mkdir, mknod, rename, utimens, chmod, chown, statfs, flush
  and fsync are all in QFuse's
  [supported profile](https://github.com/gowtham0992/qfuse/blob/main/docs/guide/profile.md).
- **Mount options.** `allow_other`, `default_permissions`, `fsname=`, `ro` and
  `-s` are all accepted. The driver adds `allow_other` itself, so every user
  can use the card, as on Linux; without it, only root, which mounts it,
  could.

`-s` matters. This driver is not thread-safe and asks FUSE for single-threaded
operation. QFuse honours that by serializing its callbacks, so you do not need
to add locking to code you did not write.

## Compile, and meet the one real problem
Duration: 5:00

The driver normally generates a `config.h` with autoconf. Three definitions
are all it contains that matter here:

```bash
cat > libexfat/config.h <<'EOF'
#define PACKAGE "exfat"
#define VERSION "1.4.0"
#define FUSE_USE_VERSION 30
EOF
export PKG_CONFIG_LIBDIR=$QFUSE_INSTALL_PREFIX/lib/pkgconfig
unset PKG_CONFIG_SYSROOT_DIR        # a sysroot setting would be prefixed to the paths
qcc -Vgcc_nto$QFUSE_ARCH -std=gnu99 -D_QNX_SOURCE -D_FILE_OFFSET_BITS=64 -Ilibexfat \
    $(pkg-config --cflags fuse3) libexfat/*.c fuse/main.c $(pkg-config --libs fuse3) \
    -o mount.exfat-fuse
```

It stops here:

```text
libexfat/platform.h:70:2: error: #error Unknown platform
```

That is the entire port. The driver needs to know the byte order and how to
swap bytes, and has a branch per operating system. Add one for QNX in
`libexfat/platform.h`, just above the `#else`:

```c
#elif defined(__QNXNTO__)

#define exfat_bswap16(x) __builtin_bswap16(x)
#define exfat_bswap32(x) __builtin_bswap32(x)
#define exfat_bswap64(x) __builtin_bswap64(x)
#define EXFAT_BYTE_ORDER __BYTE_ORDER__
#define EXFAT_LITTLE_ENDIAN __ORDER_LITTLE_ENDIAN__
#define EXFAT_BIG_ENDIAN __ORDER_BIG_ENDIAN__
```

Or apply the same change from the QFuse repository. Then compile again, and
build the formatter and the checker while you are there; they do not use FUSE
at all:

```bash
patch -p1 < "$QFUSE_REPO/patches/exfat-qnx.patch"
qcc -Vgcc_nto$QFUSE_ARCH -std=gnu99 -D_QNX_SOURCE -D_FILE_OFFSET_BITS=64 -Ilibexfat \
    $(pkg-config --cflags fuse3) libexfat/*.c fuse/main.c $(pkg-config --libs fuse3) \
    -o mount.exfat-fuse
qcc -Vgcc_nto$QFUSE_ARCH -std=gnu99 -D_QNX_SOURCE -D_FILE_OFFSET_BITS=64 -Ilibexfat \
    libexfat/*.c mkfs/*.c -o mkexfatfs
qcc -Vgcc_nto$QFUSE_ARCH -std=gnu99 -D_QNX_SOURCE -D_FILE_OFFSET_BITS=64 -Ilibexfat \
    libexfat/*.c fsck/main.c -o exfatfsck
```

Not one line of the driver's FUSE code changed.

> **Note:** This exact change was later
> [merged into the driver](https://github.com/relan/exfat/pull/218), so a
> checkout of its current development branch needs no patch. The 1.4.0 release
> used here predates it.

## Mount it on QNX
Duration: 3:00

Copy the three programs and the launcher to a directory on the target. From
`/tmp/exfat` on the host, set `TARGET` to however you reach your target as
root, for example `root@192.168.1.50` or a host alias from your SSH
configuration:

```bash
TARGET=root@<address of your target>
ssh "$TARGET" mkdir -p /data/qfuse
scp mount.exfat-fuse mkexfatfs exfatfsck "$QFUSE_INSTALL_PREFIX/bin/qfuse-mount" "$TARGET":/data/qfuse/
```

Then, in a root shell on QNX, make a 32 MB card image, format it and mount it:

```bash
cd /data/qfuse
dd if=/dev/zero of=card.img bs=1024k count=32
./mkexfatfs -n CARD card.img
mkdir -p /data/card
./qfuse-mount start /data/card -- /data/qfuse/mount.exfat-fuse /data/qfuse/card.img /data/card
echo "exFAT on QNX" > "/data/card/Hello from QNX.txt"
ls -l /data/card
df -h /data/card
```

`qfuse-mount start` runs the filesystem in the background and returns once the
path is actually being served.

> **Note:** To use a block device instead of a file, QNX's own loopback driver
> gives you one: `devb-loopback loopback fd=/data/qfuse/card.img &` creates
> `/dev/lo0`, and you mount `/dev/lo0` in place of `card.img`.

## Look at what you made
Duration: 2:00

Still on QNX:

```bash
pidin -p mount.exfat-fuse
./qfuse-mount status /data/card
```

It is one ordinary process with a handful of threads. No driver was loaded
into a kernel, and nothing else on the system changed.

`status` answers over a separate channel that does not go through the mounted
folder, so it still works when the filesystem itself is stuck.

## Break it on purpose
Duration: 3:00

This is the part that would be a bad day on a monolithic kernel. A disk format
needs one more thing than a network filesystem does: after a crash the volume
should be checked before anyone writes to it again. So start the mount with a
supervisor and tell it what to run before each restart:

```bash
./qfuse-mount stop /data/card
./qfuse-mount start --restart --check "/data/qfuse/exfatfsck -p /data/qfuse/card.img" \
    /data/card -- /data/qfuse/mount.exfat-fuse /data/qfuse/card.img /data/card
./qfuse-mount status /data/card          # note the pid
slay -s KILL mount.exfat-fuse            # kill the driver
until ./qfuse-mount status /data/card 2>/dev/null | grep -q "restarted 1"; do sleep 1; done
./qfuse-mount status /data/card          # a new pid, "restarted 1 time(s)"
cat "/data/card/Hello from QNX.txt"      # served again, by the new process
```

The kernel removed the dead process's mount point and cleaned up after it. The
supervisor ran the check, and because it passed, started the filesystem again
at the same path. Had the check failed, the mount would have stayed down and
`status` would say why.

Programs that had files open on the old instance get an error and reopen. The
rest of the target never noticed.

> **Note:** What survives a kill is what the driver had already written to the
> volume. Killing it idle, as here, is safe. If you plan to kill it *while it
> writes*, apply `patches/exfat-crash-order.patch` from the QFuse repository
> before compiling: the 1.4.0 release can otherwise leave a volume its own
> checker cannot repair. That fix is offered upstream as
> [relan/exfat#220](https://github.com/relan/exfat/pull/220).

A filesystem that *hangs* is handled differently, and without killing
anything: a client can bound its own wait with a signal or `TimerTimeout()`,
and QFuse ends that wait even though the stuck callback has not returned. With
`qfuse-mount start --deadline 30:50`, an unmodified program at priority 30 or
above gets `ETIMEDOUT` instead of waiting.

## Stop cleanly, and check the result elsewhere
Duration: 2:00

On QNX:

```bash
./qfuse-mount stop /data/card
```

A graceful stop lets the driver write its allocation bitmap and directory
entries. Copy `card.img` back to the host and let another exFAT implementation
judge it. On Linux, with the `exfatprogs` package:

```bash
scp "$TARGET":/data/qfuse/card.img .
fsck.exfat -n card.img
sudo mount -o loop card.img /mnt && cat "/mnt/Hello from QNX.txt" && sudo umount /mnt
```

On a Mac the image attaches as a normal exFAT volume:

```bash
hdiutil attach -imagekey diskimage-class=CRawDiskImage card.img
```

To clean up the target, run `rm -rf /data/card /data/qfuse`, and
`slay devb-loopback` if you started it.

## Checklist for your own filesystem
Duration: 3:00

1. **API level.** It must use the high-level API. Projects built on
   `fuse_lowlevel_ops` are out of scope. `python3 scripts/port-audit.py
   <source directory>` answers this and the next point from the source.
2. **Callbacks and options.** Compare with the
   [supported profile](https://github.com/gowtham0992/qfuse/blob/main/docs/guide/profile.md).
   Extended attributes, file locking, `ioctl`, `poll` and `copy_file_range`
   are not provided.
3. **Compile with `pkg-config fuse3`** from the QFuse install prefix. Expect
   the errors to be about the operating system (byte order, `d_type` in
   directory entries, Linux-only headers), not about FUSE.
4. **Start read-only.** Mount with `-o ro`, compare what QNX clients see with
   the backing data, then enable writes.
5. **Threading.** If the filesystem passes `-s`, callbacks are serialized. If
   it does not, callbacks on different files really do overlap.
6. **Test the unhappy paths:** a stalled callback, a killed process, a busy
   stop, a remount, and several clients at once. If the filesystem keeps state
   on a disk, add a check before restart and kill it mid-write.
7. **Keep the patch small and send it upstream.** Of the four ports in the
   QFuse repository, exFAT needed 7 added lines, bindfs 4, SSHFS none, and
   s3fs 15. The exFAT and bindfs patches were offered to their projects with a
   note of what was tested, and both were merged.

## Summary
Duration: 1:00

You built a Linux FUSE filesystem for QNX 8.0 with one seven-line platform
change, mounted it as a resource manager, and watched a supervisor check and
restart it after a kill.

### What this does not give you

QFuse is experimental: a tested subset of the FUSE high-level API and
root-managed mounts, verified in QEMU on x86_64 and aarch64le. It makes no
safety or hard-real-time claim, and a FUSE filesystem is not a replacement for
a qualified QNX filesystem in a production system. It is a way to get the
tools you already know onto a QNX target today.

### Where to go next

- [QFuse on GitHub](https://github.com/gowtham0992/qfuse): the library, the
  SSHFS, bindfs and s3fs ports, and the test results
- [Writing a Resource Manager](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.resmgr/topic/about.html)
  in the QNX documentation
- [Porting an Alpine Linux Package to QNX 8.0](https://qnx.github.io/codelabs/porting-alpine-package-qnx/#0),
  for packaging what you ported
