id: qnx-imagelens
title: QNX ImageLens — Find the Dead Weight in Your QNX Image
summary: Build a minimal QNX 8.0 image, boot it in QEMU, and learn to diff what the image ships against what the target actually loads — starting from a verified 10,852,928-byte baseline.
categories: Getting Started
tags: intermediate
platforms: QEMU, Ubuntu
published: 2026-12-07
featured: false
status: published
authors: Hasan Asgap
feedback_link: https://github.com/qnx/codelabs/issues

# QNX ImageLens — Find the Dead Weight in Your QNX Image

## Overview
Duration: 1:20

A QNX image is explicit: your `.build` file declares every binary and
library that goes into the Image Filesystem (IFS). Nothing runs unless you
package it — but nothing tells you what you packaged and never use.

In this codelab you will:

- Build a minimal QNX 8.0 image for QEMU and boot it.
- Read the live boot banner and take a `pidin` snapshot over SSH.
- List what the image actually ships (`/proc/boot`) and compare it with
  what the target runs — the static-vs-runtime diff that finds dead weight.
- Learn the one version-mismatch trap that makes every spawn fail, and the
  proven fix for it.

**Verified baseline this codelab is built on** (Gate 0, run
`20261202-195936`, 3 Dec 2026 — full verbatim logs in
[`docs/evidence/`](https://github.com/HasanAsgap/qnx-imagelens/tree/main/docs/evidence)
of the ImageLens repo):

- IFS `output/ifs.bin`: **10,852,928 bytes**,
  sha256 `811427522415186e41c6b4dd473a5e189b3af87a2ebb6a78e17f0f3ff093d076`
- Boot banner after **~10 s on a fast host** (allow a few minutes under TCG):
  `QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64`
- Boot log: `Process count:21`, `Startup complete`
- `pidin` snapshot: **19 distinct PIDs**
- QEMU `8.2.2`, guest `512 MB` RAM / `2 vCPU`, pure TCG, NIC `virtio-net-pci`

**Gate 1 — measured, 5 Dec 2026** (run `20261205-003940`; the same
recipe was rebuilt for Gate 1, so the fingerprint differs while the size
is identical — IFS **10,852,928 bytes**,
sha256 `4a72434d0a78597d274c2ba079e1e6ff18b61672b4a7aa961429b83d2c91d265`).
The static-vs-runtime Diff found **11 dead shared objects, 518,160
bytes (4.77% of the IFS)**, carrying **467 exported symbols (3.7% of the
image's 12,734)**. The rule-guided Optimizer produced the **shipped
9-library variant** (`optimized-9lib.build`, 10 Dec 2026): **451,952
bytes (4.16%), 441 exported symbols (3.5%)**, rebuilt image
**10,453,972 bytes (−398,956 compressed)**, re-booted with **0
`ldd:FATAL`**, and re-diffed to **0 `[missing-lib]` anomalies** (the only
dead verdicts are the two guard-kept libraries; re-running the Optimizer
removes 0 more). The 11-library image (10,392,388 bytes, −460,540
compressed) is kept for comparison only — its re-boot prints one
`ldd:FATAL` and its re-diff flags one `[missing-lib]` anomaly. Full
numbers in Step 6. A Hello
World program was executed on the target in Gate 1
(`Hello from ImageLens Gate 1 (QNX 8.0 x86_64)`). Full numbers in
Step 6. Your hash will differ if your SDP package set differs — the
byte count is the reference; each sha256 is the fingerprint of the
exact image that passed that gate.

> **Two honest caveats — read before you ship the optimized image.**
> 11 dead libraries found (518,160 bytes, 4.77%). The **shipped variant
> removes 9** (451,952 bytes, 4.16%, 441 symbols) and keeps two on
> purpose: `libslog2parse.so.1` (40,928 bytes), needed only by the cold
> utility `slog2info`, which never ran during the snapshot; and
> `libjail.so.1` (25,280 bytes), loaded at runtime by `io-sock`. The
> 10-library variant (keeps only `libslog2parse.so.1`) saves 477,232
> bytes (4.40%) and 458 symbols (3.60%). Nothing else in the dead set
> has any needer at all. See Step 6.
>
> The second finding, from the 11-library comparison re-boot log: that
> image prints `ldd:FATAL: Could not load library libjail.so.1` once
> during startup — `io-sock` (the network stack) loads `libjail.so.1`
> at boot, and no image ELF declares it as a `DT_NEEDED`. Networking
> still comes up and all 19 processes are present in the `pidin`
> snapshot, so the failure is non-fatal here — but jail enforcement
> inside `io-sock` may be silently off, and that impact is unmeasured.
> **The shipped 9-library image keeps `libjail.so.1` and its re-boot
> log has 0 `ldd:FATAL`.** Do not quote the 11-library saving without
> both caveats.

### What ImageLens proves — and what it does not

ImageLens audits the image against runtime reality. It does **not**
audit the trusted computing base itself: the microkernel
(`procnto-smp-instr`), `startup`, and the boot chain are trusted
inputs, and this codelab never claims they are safe. What the method
proves, on the Gate 1 image: which files ship vs which load (the
static-vs-runtime diff), that the shrink is safe (rebuild + re-boot +
re-diff to 0 removable beyond the two guard-kept libraries), and that the image's own file table checks out
(`inspect-ifs`: IFS table + SHA-512 trailer, 0 mismatch against an
independent parse).

What it does **not** do: it does not verify the build tools (`mkifs` /
`mkqnximage`, `dumpifs`, Momentics are trusted inputs — the method
reconciles their outputs against each other instead); it is not an
SBOM and does not replace one (an SBOM says what is *inside* an
image; ImageLens says what can be *removed*); it does not shrink the
kernel TCB (the image is smaller, the kernel is unchanged); and the
dead set comes from one snapshot window on one validated image. There
is no LLM or AI inside the tool — the innovation is the method.

### What you'll need

- A QNX Everywhere licence (free, non-commercial) with SDP 8.0 installed
- Linux host (Ubuntu 24.04 used here), QEMU 8.2.2, an SSH key pair
- About 80 minutes

## Step 1 — Build the minimal image
Duration: 10:00

Source the SDP environment and build the default QEMU image. This is the
Gate 0 path — the `mkqnximage` default, with no hand-written `.build` file:

```bash
source ~/qnx800/qnxsdp-env.sh
mkdir -p ~/qnx-vm && cd ~/qnx-vm
mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/.ssh/id_ed25519.pub
```

Check the result:

```bash
ls -l output/ifs.bin
sha256sum output/ifs.bin
```

The reference build produced `output/ifs.bin` of **10,852,928 bytes**
(sha256 `81142752…093d076` for the Gate 0 build; the Gate 1 rebuild of
the same recipe is `4a72434d…91d265`, same size). Your hash will differ if your SDP package
set differs — the byte count is the reference, the hash is the fingerprint
of the exact image that passed that gate.

> Do not use a hand-written `.build` file for this step. The minimal
> recipe `build/minimal.build` in the ImageLens repo is a **DRAFT, not yet
> validated** against the SDP's sample buildfiles. The default
> `mkqnximage` path is the verified one.

## Step 2 — Boot it in QEMU and read the banner
Duration: 10:00

Boot with 512 MB RAM, 2 vCPUs, and the virtio network device (SSH needs
it — the older e1000 device is not what the verified run used). Load the
IFS directly as the kernel — do **not** boot from the disk:

```bash
qemu-system-x86_64 -m 512 -smp 2 --cpu max -display none -serial file:qemu-serial.log \
  -monitor unix:qemu-serial.log.monitor,server,nowait -no-reboot \
  -netdev user,id=net0,hostfwd=tcp::2222-:22 -device virtio-net-pci,netdev=net0 \
  -kernel output/ifs.bin \
  -drive file=output/disk-qemu.vmdk,if=ide,id=drv0
```

Why `-kernel` and not the disk: booting from the disk goes through
SeaBIOS and the QNX disk boot loader, and on QEMU 8.2.2 under pure TCG
that path stalls — the loader prints `QNX v1.2d Boot Loader: ..` and
never progresses (observed with both `-machine q35` and `-machine pc`,
the disk itself verified healthy). `-kernel` loads the IFS straight as
the kernel, bypassing SeaBIOS and the disk boot loader entirely, and
the banner appears. The serial log is written to `qemu-serial.log`;
watch it with `tail -f qemu-serial.log` from another terminal.

Within about **10 seconds on a fast host** — allow a few minutes under
TCG — you should see:

```
Process count:22
Startup complete
QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
```

(`Process count:22` is the count for the image built from this recipe;
the Overview's 21 is the Gate 0 run's count — see the note in Step 3.)

Two things in the serial log are expected, not errors:

- `dumper: illegal option -- M` — a non-fatal warning in the boot log.
- `ACPI table not found` / `System behaves poorly without PCID support` —
  QEMU without KVM (pure TCG); the boot still completes.

If the banner never appears and no process starts, you have probably hit
the trap in Step 5 — read it before rebuilding anything.

## Step 3 — SSH in and take the pidin snapshot
Duration: 10:00

```bash
ssh -i ~/.ssh/id_ed25519 -p 2222 root@localhost pidin
```

Expect two quirks, both normal for a fresh image:

- The **first SSH attempt may fail or time out**. The most common
  failure is authentication: in a root/container shell the SSH client
  may not offer any key at all (`Permission denied (publickey)`) —
  that is why the command above passes the key explicitly with `-i`.
  The first attempt may also time out during the banner exchange.
  Retry — the second attempt succeeds.
- The target **regenerates host keys on every fresh image**, so SSH warns
  that the host identification has changed. That is expected here, not an
  attack — but only because you just built this image yourself. If a
  previous image already put a key for `[localhost]:2222` in your
  `known_hosts`, remove it first (`ssh-keygen -R '[localhost]:2222'`) or
  accept the new key explicitly with
  `-o StrictHostKeyChecking=accept-new`.

The snapshot lists **19 distinct PIDs**, starting with
`/proc/boot/procnto-smp-instr` (16 threads), `slogger2`, `pci-server`,
`devc-ser8250`, and the rest of the boot services.

Note the two process counts and do not confuse them: the boot log says
`Process count:22` at boot time, while the later `pidin` snapshot shows
19 — some boot-time processes had already exited by the time the snapshot
was taken over SSH. (The Overview's Gate 0 baseline counted 21 at boot;
the image you build from this recipe counts 22.) Both numbers are
reported as-is in the evidence.

## Step 4 — Read what the image actually ships
Duration: 10:00

List the boot filesystem from inside the target:

```bash
ssh -i ~/.ssh/id_ed25519 -p 2222 root@localhost ls /proc/boot
```

The reference image ships, among others: `procnto-smp-instr`,
`startup-script`, `slogger2`, `pci-server`, `devc-ser8250`, `pidin`, `sh`,
`ksh`, `toybox`, `libc.so.6`, `libcrypto.so.3`, `libsocket.so.4`,
`libz.so.2`, `libslog2.so`, `libsecpol.so.1`, plus the PCI capability and
hardware libraries (`pci_cap-*.so`, `pci_hw-Intel_x86.so`).

Now ask the question this codelab is about: **which of these files does
the running system actually load?** Everything the image ships but the
target never loads is dead weight — bytes you flash, update, and audit
for nothing. Everything that runs but is never used is attack surface.

The full `/proc/boot` listing of the reference image is in the
ImageLens repo
([`proc-boot-20261202-195936.txt`](https://github.com/HasanAsgap/qnx-imagelens/blob/main/docs/evidence/proc-boot-20261202-195936.txt)).

> **Reading the IFS layout itself.** The `.build` file is the recipe;
> the IFS file is the baked image. On the target, `dumpifs` (ships in
> the SDP at `target/qnx/x86_64/bin/dumpifs`) lists the IFS file table
> — header plus every file the image carries. Gate 1 did **not**
> execute `dumpifs` as an evidence step (it is a target-only binary);
> the layout was verified instead with the ImageLens CLI parser
> (`imagelens analyze`, 83 files) and the `mkifs` build log, which
> agree byte-for-byte on the file list. The host-side IFS reader
> (`node dist/src/cli.js inspect-ifs`) is BUILT (A3): it reads the IFS file table
> plus the trailer SHA-512, verified on all three Gate 1 images with
> 0 mismatch against an independent Python parse (original 106 dirent
> / 64 files, shipped 9-lib 92 dirent / 55 files, 11-lib comparison 90
> dirent / 53 files).
>
> Run it on the shipped image:
>
> ```bash
> node dist/src/cli.js inspect-ifs optimized-9lib.ifs
> ```
>
> ```
> IFS image: 10453972 bytes (file), imagefs 10256524 bytes, 92 dirent(s) (55 files, 8 dirs, 29 symlinks, 0 devices), flags [INO_BITS, SORTED, TRAILER_V2]
>   trailer v2: SHA-512 OK, cksum 0x9c77463a
>   …
> ```
>
> (The `…` stands for the per-entry listing — one line per dirent,
> then any warnings.) The same command on the original image reports
> 106 dirent (64 files, 8 dirs, 34 symlinks, 0 devices), imagefs
> 10,655,480 bytes, trailer SHA-512 OK. Note the first number is the
> file size (10,392,388); `imagefs 10194940` is the imagefs region
> only, not the file.

## Step 5 — The trap: when nothing spawns
Duration: 10:00

This is the failure that cost the ImageLens build its first days, and it
is worth knowing because the symptom looks like a broken image: the
kernel boots, the banner prints — and then **every spawn fails with
ENOENT (2)**.

Proven root cause (Gate 0 evidence):

- `target.base.startup 0.2.0.00206` (Oct 2026) vs
  `target.microkernel.core 2.0.0.00141` (Build 141, Nov 2023).
- startup 2026 could parse the IFS, but procnto 2023 could not look up
  files in an IFS built by mkifs 1.3.0 — so nothing could spawn.
- The mkifs-version-skew hypothesis was **disproven**: mkifs 1.2.2 and
  1.2.0 failed identically.

Proven fix: install `microkernel.core 2.8.0.00047T202610300907L`
(GA8.0.6). `procnto-smp-instr` grew from 62,960,864 to 69,979,000 bytes —
and the next boot passed Gate 0. Build 141 is kept as a rollback
candidate.

Rule of thumb: **if the kernel boots but nothing spawns, check the
startup/procnto version pair first** — before blaming your `.build`
file, mkifs, or QEMU.

## Step 6 — The diff: static list vs runtime map
Duration: 15:00

> **Get the CLI running first.** An outsider run of this codelab found
> no path from a fresh clone to the commands below — this block is that
> path. On the host (no SDP needed for the CLI itself):
>
> ```bash
> git clone https://github.com/HasanAsgap/qnx-imagelens.git
> cd qnx-imagelens
> npm install
> npm run build
> node dist/src/cli.js --help
> ```
>
> There is no installed `imagelens` binary — run the CLI as
> `node dist/src/cli.js <command>`. The examples below write it that
> way; from your image directory, use the absolute path to the CLI you
> just built (for example `node ~/qnx-imagelens/dist/src/cli.js diff
> ...` from `~/qnx-vm`). Then build the native collector — this needs
> the SDP environment from Step 1 — and take a snapshot from the
> running target:
>
> ```bash
> source ~/qnx800/qnxsdp-env.sh
> qcc -Vgcc_ntox86_64 -O2 -Wall -o imagelens-collector \
>     src/collector/collector.c src/collector/main.c src/collector/resmgr.c
> file imagelens-collector   # must say: ELF 64-bit LSB, x86-64
>
> scp -i ~/.ssh/id_ed25519 -P 2222 imagelens-collector root@localhost:/tmp/
> ssh -i ~/.ssh/id_ed25519 -p 2222 root@localhost /tmp/imagelens-collector --once > imagelens-runtime.json
> ```
>
> Then run the diff on your own image (the Gate 1 command shape —
> `ifs.build` is the build file from the Step 1 output at
> `output/build/ifs.build`, `--elf-dir` is a staging directory of the
> ELF files the image was built from — the Gate 1 run staged 50 ELFs
> from the SDP sysroot libraries and the image binaries — and
> `--image-bytes` is the IFS size from Step 1, 10,852,928 for the
> reference build):
>
> ```bash
> node dist/src/cli.js diff ifs.build --runtime imagelens-runtime.json \
>     --elf-dir elf-flat --image-bytes 10852928
> ```
>
> The measured-result box below is the Gate 1 output — compare your
> run against it. Then optimize, rebuild, re-boot, and re-diff:
>
> ```bash
> node dist/src/cli.js optimize ifs.build --runtime imagelens-runtime.json \
>     --elf-dir elf-flat --ifs ifs.bin --protect libjail.so.1 --out optimized-9lib.build
> mkifs optimized-9lib.build optimized-9lib.ifs
> # boot the optimized image with the Step 2 method, take a second
> # snapshot (imagelens-runtime2.json), then:
> node dist/src/cli.js diff optimized-9lib.build --runtime imagelens-runtime2.json \
>     --elf-dir elf-flat --image-bytes 10453972
> node dist/src/cli.js inspect-ifs optimized-9lib.ifs
> ```
>
> (Without `--protect libjail.so.1` you get the 10-library variant —
> 477,232 bytes saved — because the closure guard already keeps
> `libslog2parse.so.1` automatically. The 11-library comparison build
> is kept in the repo at `docs/evidence/optimized.build`.)
>
> (Use your own byte sizes if your build differs from the reference —
> the sizes above are the Gate 1 reference values.)
>
> The ImageLens diff has two sides:

1. **Static side** — what the image ships. You already have it: the
   `/proc/boot` listing (Step 4) plus the `.build` recipe and the ELF
   `DT_NEEDED` dependency closure of every binary.
2. **Runtime side** — what the target actually loads. A native C
   collector on the target snapshots the live process/thread/library
   state via `/proc` with `DCMD_PROC_PAGEDATA` and reports, per
   process, which libraries are mapped. (The first attempt used
   `DCMD_PROC_MAPINFO` — that assumption was refuted: on QNX 8.0.0
   `DCMD_PROC_MAPINFO` ignores its vaddr input, so the collector
   enumerates with `DCMD_PROC_PAGEDATA` instead. See the note in the
   measured-result box below.)

Dead weight is the set difference: shipped but never mapped. Attack
surface is the runtime remainder: listening sockets, setuid binaries,
and services that run but are never used.

> **Measured result — Gate 1 passed 5 Dec 2026** (run
> `20261205-003940`, IFS sha256 `4a72434d…91d265`, 10,852,928 bytes).
> The native C collector snapshots the live process/thread/library
> state via `/proc`, and the Diff reconciles it against the static
> image: **19 processes, 53 loaded objects, 1,055 maps, 0 errors.**
> (1,055 maps is the Gate 1 original snapshot,
> `imagelens-runtime.json`; the re-boot snapshot,
> `imagelens-runtime2.json`, counted 1,065 maps. Both numbers are
> correct — they are two different snapshots of the same 19 processes;
> this box quotes 1,055 because that is the snapshot the diff here
> ran on.)
> The dead set — shipped, never mapped by any process, no live
> dependent:
>
> | Dead shared object | Bytes |
> |---|---:|
> | `fs-dos.so` | 111,968 |
> | `libpci_hw_common.so.3.0` | 94,984 |
> | `fs-qtd.so` | 57,560 |
> | `libjson.so.1` | 46,912 |
> | `libslog2parse.so.1` | 40,928 |
> | `pci_cap-0x10.so` | 39,400 |
> | `pci_cap-0x05.so` | 29,352 |
> | `pci_cap-0x01.so` | 28,216 |
> | `pci_strings.so` | 26,208 |
> | `libjail.so.1` | 25,280 |
> | `libslog2shim.so.1` | 17,352 |
> | **Total (11 libraries)** | **518,160 (4.77% of IFS)** |
>
> Attack surface carried by the 11 found files: **467 exported symbols**
> (434 FUNC + 13 OBJECT + 20 NOTYPE), **3.7% of the image's 12,734**
> exported symbols — counted from the real sysroot libraries with
> `readelf`, not estimated. The **shipped 9-library variant removes 441
> of them (411 FUNC + 12 OBJECT + 18 NOTYPE, 3.5%)** — the other 26
> belong to the two kept libraries.
>
> The Optimizer (`node dist/src/cli.js optimize --protect libjail.so.1`)
> writes an `optimized-9lib.build` that comments out exactly the 9
> shipped lines (`# IMAGELENS-REMOVE:`, revert by uncommenting, nothing
> else changed). The rebuilt image is **10,453,972 bytes — 398,956
> bytes smaller compressed** (451,952 is the uncompressed sum; quote
> each with its label). It **re-booted with 0 `ldd:FATAL`** (`Startup
> complete`, same 19 processes) and the re-run Diff reports **0
> `[missing-lib]` anomalies, 0 warnings** — the only dead verdicts are
> the two kept libraries, and re-running the Optimizer removes 0 more
> (fixpoint). The image went from 83 files to 74. The 11-library
> comparison image (`optimized.build`, 10,392,388 bytes, 72 files) is
> kept in `docs/evidence/` — its re-boot prints one `ldd:FATAL` and
> its re-diff flags one `[missing-lib]` anomaly, which is why it is
> not shipped.
>
> Two things the Diff taught us while getting there. First, on QNX
> 8.0.0 `DCMD_PROC_MAPINFO` **ignores its vaddr input** — repeated
> calls return the same first map — so the collector enumerates with
> `DCMD_PROC_PAGEDATA` instead (47 entries for `sshd`, matching
> `pidin -f O`). Second, QNX ships nearly everything PIE, so the Diff
> must not call an `ET_DYN` file dead on `e_type` alone: dead means
> `ET_DYN` **and** (carries a `DT_SONAME` **or** is named `.so`).
> Without that rule, 30+ live utilities were misjudged dead
> (8.27 MB of false dead weight); without SONAME matching, 5 live PCI
> drivers were removed and the re-boot failed at PCI Services — the
> fix is what makes the re-boot proof above trustworthy.
>
> **The one caveat, again:** the re-run Diff reports exactly one new
> anomaly, `missing-library: libslog2parse.so.1 — DT_NEEDED by
> bin/slog2info`. `slog2info` is one of the 9 cold binaries (never
> observed running: `toybox`, `on`, `rtc`, `setfacl`, `pidin`,
> `mount`, `umount`, `getconf`, `slog2info`) — cold binaries are
> reported, never auto-removed, because one snapshot cannot prove
> they never run. If you use `slog2info`, keep its library: the
> 10-library variant saves 477,232 bytes (4.40%) and 458 symbols
> (3.60%). The other 10 dead libraries have no needer at all.
> Do not quote a saving from this codelab without this caveat.
>
> **And the second caveat:** the 11-library comparison re-boot log
> contains one boot-time error the original log does not —
> `ldd:FATAL: Could not load library libjail.so.1`, printed while
> `io-sock` starts. No image ELF declares `DT_NEEDED libjail.so.1`;
> `io-sock` loads it at runtime. Networking still comes up, SSH works,
> and the `pidin` snapshot shows the same 19 processes — but the error
> is real, and whether jail enforcement inside `io-sock` is silently
> disabled is unmeasured. Keeping `libjail.so.1` as well — the shipped
> 9-library variant — avoids it: its re-boot log has **0 `ldd:FATAL`**
> and its re-diff has **0 `[missing-lib]` anomalies** (measured 10 Dec
> 2026). "Re-booted clean" means: banner, `Startup complete`, SSH,
> same 19 processes, 0 `ldd:FATAL`, re-diff 0 removable beyond the two
> kept libraries.

Why this diff is the whole point: no other step in this codelab, and no
amount of staring at the `.build` file, can tell you which libraries the
target never loads. Only the runtime map can — and only a re-boot of the
optimized image proves the saving is real.

## Step 7 — Wrap-up and what to do next
Duration: 5:00

You have now: built a real QNX 8.0 image, booted it in QEMU, verified
the banner and the `pidin` snapshot, inventoried what the image ships,
and learned the version-mismatch trap and the static-vs-runtime diff
method.

Next:

- Try the diff on your own image: take the static `/proc/boot` list,
  compare it with what `pidin` shows running, and write down the files
  you cannot account for — that list is your dead-weight backlog.
- Run the ImageLens CLI from the repo (`node dist/src/cli.js diff` +
  `node dist/src/cli.js optimize`, see the install block in Step 6)
  against your own snapshot and compare your dead set with the Gate 1
  table in Step 6.
- Full evidence, verbatim logs, and the repo:
  <https://github.com/HasanAsgap/qnx-imagelens>

## Known limits

- A Hello World program **was executed on the target in Gate 1**
  (5 Dec 2026: `Hello from ImageLens Gate 1 (QNX 8.0 x86_64)`) — the
  "not executed" limit from the Gate 0 draft no longer applies.
- `build/minimal.build` in the repo is a **DRAFT**, not validated —
  use the `mkqnximage` default path from Step 1.
- The MB-saved figure is **measured, not TBD**: 11 dead found, 518,160
  bytes uncompressed (4.77%); **shipped 9-library variant: 451,952
  bytes (4.16%), 398,956 bytes compressed IFS delta, re-boot 0
  `ldd:FATAL`, re-diff 0 `[missing-lib]`** — with the `libslog2parse` /
  `slog2info` caveat in Step 6 (10-library comparison variant: 477,232
  bytes, 4.40%) **and** the `libjail.so.1` boot-time `ldd:FATAL`
  finding in the 11-library comparison log (see the Overview caveat).
- The dead set comes from **one snapshot window**: cold binaries are
  never auto-removed, and a longer observation window (Snapshot-Replay)
  is the honest way to promote a cold binary to dead.
- The method is validated on **two images**: the `mkqnximage` default
  image and a second stock image plus a custom hello app (0 dead /
  0 removable / 0 warnings on re-diff; see the repo's
  `docs/evidence/rediff-second.json`).
