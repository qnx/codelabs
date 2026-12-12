id: write-qnx-hypervisor-virtual-device
title: Write a QNX Hypervisor virtual device
summary: Write a qvm virtual device (vdev) for QNX Hypervisor 8.0 that gives a guest a TPM register page, connect it to a daemon in the host, and verify the guest's quote.
categories: Virtualization, Security
tags: intermediate
platforms: QEMU
published: 2026-12-12
featured: false
status: published
authors: Ridwan Nurudeen
feedback_link: https://github.com/qnx/codelabs/issues

# Write a QNX Hypervisor virtual device

## Overview
Duration: 2:00

A QNX Hypervisor guest sees only the devices that `qvm` gives it, and a virtual
device (vdev) is a shared library that `qvm` loads to emulate one. In this lab you
work through a complete vdev from Signet: its factory registration, an MMIO register
page with its own state machine, and a worker thread that keeps slow I/O out of the
guest's register accesses. The device is a TPM: you build it, connect the guest's TPM
registers to `vtpmd`, a libtpms daemon running inside the QNX Hypervisor host, and
then verify a guest quote outside the guest.

The lab runs one aarch64 guest on QEMU `virt` with the in-host `vtpmd` backend.
x86_64 Hypervisor runtime and a physical TPM are not covered.

```text
Linux / QEMU virt
  QNX Hypervisor host
    qvm: TPM TIS registers -> worker -> Unix socket -> vtpmd / libtpms
      QNX guest: devc-tpm -> /dev/tpm0 -> device TCTI -> TPM tools
    host devc-tpm -> outer emulated TPM (state sealing and NV counter)
```

The outer emulated TPM seals the daemon's stored state; the guest never sees it.

## Set up the lab
Duration: 15:00

For this walkthrough, use Signet commit `2f5ed85efda746e6f09b7ecfdc71e20b38c01173`
and run commands from its repository root:

```bash
git clone https://github.com/Ridwannurudeen/signet-qnx.git
cd signet-qnx
git checkout 2f5ed85efda746e6f09b7ecfdc71e20b38c01173
```

For offline verification of a release bundle, use the source commit in that bundle's
independently obtained `pins.txt`.
Use Bash on an x86_64 Linux host (the helpers target Ubuntu 24.04) and keep the
same shell for all Linux commands. Do not run `set -e` in it; the helper scripts
set their own error handling, and a failed check would close your terminal.

You need:

- A licensed QNX SDP 8.0 installation at `~/qnx800`, with QNX Hypervisor 8.0,
  the virtual-device development headers, and the QEMU `virt` BSP providing
  `startup-qemu-virt`. Accept the applicable licence, and do not redistribute SDP files.
- The SDP tools `qcc`, `mkqnximage`, `mkifs` and `dumpifs`, plus the target
  TSS and OpenSSL libraries and `tpm2-tools`. Install them with the QNX Software
  Center and check that each is present after you source `qnxsdp-env.sh`.
- `qemu-system-aarch64` with TCG virtualization, GICv3 and `tpm-tis-device`
  support. The helpers look for it under `~/aarch64-tools/root`; set
  `SIGNET_ARM_TOOLS` to another root, such as `/` for a system install, and
  make sure its runtime libraries are available.
- `bash`, `gcc`, `g++`, `make`, `git`, `pkg-config`, OpenSSH, `timeout`, `ss`, `flock`,
  `apt-get`, `dpkg-deb`, and the usual `awk`, `grep`, `find` and `perl` tools.
  The TPM build helpers download their dependencies from Ubuntu apt sources and clone `libtpms` and `swtpm`
  from GitHub, so they need network access to both.
- Python 3 with `os.pidfd_open` and `signal.pidfd_send_signal`, Linux procfs,
  and either Python's `cryptography` package or the `openssl` command.
- An SSH keypair at `~/.ssh/id_ed25519` and `~/.ssh/id_ed25519.pub` (load the
  private key into an agent if it needs a passphrase).
- At least 1 GiB free under this checkout's `build/` directory.

Use an unused SSH port and a new image directory; the builder replaces generated images.

```bash
export SIGNET_VM="$HOME/vm-signet-vdev-codelab" SIGNET_PORT=2244
export SIGNET_WORK="$SIGNET_VM/quote-trial" SIGNET_STAGE2=1
if [ -e "$SIGNET_VM" ] || [ -L "$SIGNET_VM" ]; then
    echo 'Choose a new SIGNET_VM directory.' >&2
else
    . "${QNX_SDP:-$HOME/qnx800}/qnxsdp-env.sh"
fi
```

If the directory check fails or port 2244 is taken, choose new values.
`SIGNET_SWTPM` overrides the software TPM at `~/signet-tools/prefix/bin/swtpm`.

## Register a virtual device
Duration: 10:00

Start with `vdev/vdev-tpm-tis/plugin.c`. Its constructor registers a factory;
the module `vdev-tpm-tis.so` is `vdev tpm-tis` in the config. The fields:

```c
__attribute__((constructor)) static void register_device(void) {
    static const char *const options[] = {"backend", NULL};
    static struct vdev_factory factory = {
        .control = control,
        .vread = read_register,
        .vwrite = write_register,
        .option_list = options,
        .factory_flags = VFF_VDEV_MEM | VFF_INTR_NO | VFF_MUTEX,
        .acc_sizes = (1u << 1) | (1u << 2) | (1u << 4),
        .extra_space = sizeof(struct device),
    };
    vdev_register_factory(&factory, QVM_VDEV_ABI);
}
```

The memory flag requests MMIO, the interrupt flag selects polling, and the
mutex protects device state. `extra_space` holds each instance's worker and
flags. `tpm_backend_configure()` in `backend.c` parses the `backend` option:
`unix:/absolute/path` or a numeric IPv4 address and port.

Follow `control()` through configuration: initialize the memory block, require
one backend and an aligned page, start the worker at `VDEV_CTRL_GUEST_CONFIGURED`,
reset it at `VDEV_CTRL_GUEST_STARTING`, and stop it at `VDEV_CTRL_TERMINATE`.
It uses only the public `<qvm/guest.h>`, `<qvm/log.h>` and `<qvm/vdev-core.h>`
interfaces.

## Give the guest a TIS register page
Duration: 10:00

The guest sees one aligned 4 KiB MMIO page at `0x21000000`.
`access_register()` checks widths and boundaries, locks `vdev->v_mtx`, and
uses `guest_cpu_read()` or `guest_cpu_write()` to move the guest operand. It
returns `VRS_BUS_ERROR` for invalid widths, page overruns and accesses crossing
a 32-bit boundary.

The register state machine is in `tis-device.c`:

| Offset | Register | What this device implements |
|---|---|---|
| `0x00` | ACCESS | Request or release locality 0 |
| `0x14` | INTF_CAPABILITY | TPM 2.0 FIFO, dynamic burst count, polling |
| `0x18` | STS | Command-ready, expect, go, data-available, response retry, command cancel (bit 24); halfword reads at `0x19` give the burst count |
| `0x24` | DATA_FIFO | Command input and response output |
| `0x30` | INTERFACE_ID | FIFO, one locality, transfers up to four bytes |
| `0xf00` | DID_VID | Local prototype identifier, not an assigned vendor identity |

Offsets are relative to the page base. Byte, halfword and word transfers work within
a register, and sub-word STS writes act at their bit position. No interrupts.

A command starts when the guest acquires locality, writes command-ready, fills
the FIFO and writes go; the state machine checks the TPM header length and tag
first. The guest polls STS, then drains the response FIFO, and `tis_read_done()`
advances the response only after the guest operand write succeeds.

## Keep socket work out of MMIO
Duration: 10:00

Do not wait for the daemon while holding the MMIO mutex. In `tis-worker.c`,
`tis_worker_notify()` wakes a dedicated thread. It copies a complete command under
the mutex, releases it, performs `tpm_backend_exchange_cancel()`, then locks again
to publish the response, so the guest can keep polling meanwhile.

The worker owns and closes the socket after each exchange. A generation counter
discards responses from an exchange that was cancelled or reset, and a nonblocking
pipe wakes the backend's `poll()` on cancellation. Command-ready, locality
release and teardown cancel pending exchanges and clear the device buffers.

This revision uses `COMMAND_TIMEOUT_MS = 30000` and `CONNECT_TIMEOUT_MS = 5000`
with `CLOCK_MONOTONIC`. The command bound sits just above the 25 s the guest
driver waits for a reply. Writing STS `commandCancel` while a command runs
abandons the exchange and returns `TPM_RC_CANCELLED` (`0x909`); outside
execution the write is ignored. A command `vtpmd` has already received still
runs to completion, so a cancelled command can still change TPM state. Backend
failures and oversized replies become TPM failure responses; an uncertain
command is never resent.

## Cross-compile the module and daemon
Duration: 30:00

Build the module, run its native checks, then build the in-host daemon:

```bash
make -C vdev/vdev-tpm-tis ARCH=aarch64le
make -C vdev/vdev-tpm-tis test
bash vtpmd/build-qnx.sh aarch64le
test -s build/aarch64le/vdev-tpm-tis.so
test -s build/aarch64le/vtpmd
```

The vdev Makefile runs `qcc -Vgcc_ntoaarch64le -shared -fPIC`. The native tests cover register state, the socket backend and
the worker, and end with `TIS register checks passed`, `Backend parsing and
framing checks passed` and `Worker polling, abort, reset and teardown checks passed`.

![Terminal output of make test: the three native test programs each print their passed line](write-qnx-hypervisor-virtual-device-1-tests.png)

`vtpmd/build-qnx.sh` pins libtpms 0.10.2 to a source commit, applies
`vtpmd/libtpms-qnx.patch`, cross-builds it with `qcc` and links the daemon.
Output stays under `build/`, outside the installed SDP.

Build the outer software TPM, then the Hypervisor host and four inner guest images.
The image builder runs without prompting and removes its scratch directory itself.

```bash
bash host/build-swtpm.sh
bash image/build-vtpm-images.sh
for phase in provision genuine tampered restored; do test -s "$SIGNET_WORK/inner-$phase.ifs"; done
test -s "$SIGNET_WORK/expected.pcrs"
```

The builder prints the compiler and `mkqnximage` progress, then ends with the inner
image's `Target type: qvm` summary and the line `For full list of options, run
"mkqnximage --options"`. It exits with status 0 and no prompt.

`image/build-vtpm-images.sh` runs
`make -B ARCH=aarch64le OUT=build/vtpm-release`, builds the vdev, and uses
`mkqnximage --type=qemu --arch=aarch64le --qvm=yes` for the Hypervisor host.
It creates an inner `--type=qvm` image and assembles one `mkifs -nn` image per
phase, each with the TPM driver, device TCTI, TPM tools, `signet-measure`,
`image/vtpm-guest.sh` and an input file naming the action (`provision` or
`attest`) and, for quote phases, a new nonce. The
tampered image changes one message string in `signet-measure`. The builder also
predicts PCRs 8, 9 and 10 from the selected files; event log format 2 binds each
path into its measurement.

## Connect the guest to vtpmd
Duration: 10:00

`host/demo-vtpm.sh` writes and transfers this configuration as `/data/guest.conf`:

```text
system signet-tpm-guest
logger error,fatal,internal,warn,info stderr
ram 0x80000000,256M
cpu
load /data/current.ifs
vdev gic
    version 3
vdev pl011
    hostdev >/data/guest-console.log
    loc 0x1c090000
    intr gic:37
vdev tpm-tis
    loc 0x21000000
    backend unix:/data/vtpmd-guest-a/backend.sock
```

The runner transfers the module and its dependencies to `/data`. Inside the
QNX host, `host/vtpm-trial.sh` sets
`LD_LIBRARY_PATH=/data:/proc/boot:/system/lib:/system/lib/dll` so `qvm` finds it,
starts the host driver at the outer platform's `0x0c000000` TIS address, then
starts this daemon. Before each `qvm @/data/guest.conf` it copies that phase's
image to `/data/current.ifs`:

```sh
/data/vtpmd --host-tpm device:/dev/tpm0 --state-dir /data/vtpmd-guest-a \
    --guest-id guest-a --socket /data/vtpmd-guest-a/backend.sock \
    --nv-index 0x01810001 --pid-file /data/vtpmd.pid --provision yes
```

The runner issues this first-start command; do not run it yourself.
Each guest needs its own daemon, guest ID, state directory, socket and NV index.
State and pidfile paths must be on a QNX6 filesystem. The daemon requires mode
0700 for its state directory and creates a mode-0600 socket (`vtpmd/vtpmd.c`).
The device cannot tell `vtpmd` that a guest has reset, so the runner restarts the
daemon before each quote boot; each boot then starts from a powered-on TPM.

## Boot and check a PCR read and quote
Duration: 25:00

**Predict first.** The tampered image differs from the genuine one in a single message
string inside `signet-measure`. The guest's measurement list, written by
`image/build-vtpm-images.sh`, puts `devc-tpm` in PCR 8, the device TCTI and `signet-measure`
in PCR 9, and `vtpm-guest.sh` in PCR 10. Before you boot, write down which PCR you expect
the tampered quote to fail on, and what you expect from the restored image.

Run the prepared images with the in-host backend selected:

```bash
bash host/demo-vtpm.sh --run-only
```

The runner boots QEMU `virt-4.2,virtualization=on,gic-version=3` with TCG,
checks `qvm-check`, starts the daemon, then boots the inner guest four times:
`provision`, `genuine`, `tampered` and `restored`. SSH host-key checking is off
for this local VM, so the collected attestation key is an initial enrollment.

Inside the guest, `image/vtpm-guest.sh` reads its action from
`/proc/boot/vtpm-input`. The runner executes these commands in the guest, so read
them as the device exercise and do not run them by hand.
The `provision` boot creates the endorsement key at `0x81010000` and the
attestation key (AK) at `0x81010002` once, in `vtpmd`'s sealed state. The three
quote boots use that AK, each with its own nonce:

```sh
# Every boot
export TPM2TOOLS_TCTI=device:/dev/tpm0
cd /dev/shmem
# After checking the requested action, optional hold and (for attest) nonce:
devc-tpm -a 0x21000000 -i tis
manifest=/dev/null
if [ "$action" = attest ]; then manifest=/proc/boot/vtpm-measure.list; fi
signet-measure -S -T "$TPM2TOOLS_TCTI" -l /dev/shmem/eventlog "$manifest"
# Provision boot
tpm2_createek -c ek.ctx -G rsa -u ek.pub
tpm2_evictcontrol -C o -c ek.ctx 0x81010000
tpm2_flushcontext -t
tpm2_createak -C 0x81010000 -c ak.ctx -G rsa -g sha256 -s rsassa -u ak.pub -n ak.name
tpm2_evictcontrol -C o -c ak.ctx 0x81010002
tpm2_flushcontext -t
tpm2_readpublic -c 0x81010002 -f pem -o ak.pem -q ak.qname
# Quote boots, with that boot's nonce in $nonce
tpm2_pcrread -o pcrs.bin sha256:8,9,10
tpm2_quote -c 0x81010002 -l sha256:8,9,10 -q "$nonce" -g sha256 -m quote.msg -s quote.sig
```

`devc-tpm` exposes `/dev/tpm0`; the device TCTI carries the TPM tools' requests
through it. The inner guest uses `signet-measure -S` to issue TPM2_Startup(CLEAR) on
every boot. On quote boots it also extends its four selected files; the provision boot
passes an empty manifest, so it only starts the TPM. It does not package or run a
separate probe. The host checks these measurements against its
build-time reference; this is not independent authentication of the boot code
before it runs. The quote signs the selected PCR digest and nonce with the AK.

The runner extracts `ak.pem`, `ak.name` and `ak.qname` after the provision boot,
and `quote.msg`, `quote.sig`, `eventlog` and `pcrs.bin` after each quote boot,
into `SIGNET_WORK` and its `phase-*` directories. For each phase it replays the
event log, compares it with the predicted reference and verifies nonce and
signature. The tampered phase must fail on PCR 9.
Require exit status zero and this output, plus a bash `coproc` warning, a
`Terminated` line and a `cmp` line comparing saved states:

```text
vtpmd provisioned and listening
Guest provisioned; persistent EK + AK created
Three guest attest phases finished under one pinned AK
Shared-key cross-guest state swap rejected
Persistent attestation handle survived reload
Same-guest older state rejected
Missing guest state rejected
Unrelated host TPM failure rejected as state evidence
Newest guest state recovered and stopped
Guest trial finished; all guest TPM clients stopped
genuine: PASS (quote verified against the host release reference)
tampered: FAIL (changed measurement rejected) — expected
restored: PASS (quote verified against the host release reference)
Hypervisor guest quotes verified against the host release reference
```

To repeat one phase's verification from Linux, use the runner's command:

```bash
phase=genuine
python3 host/signet-verify verify --require-signet-pcrs --log-format 2 \
    --ak "$SIGNET_WORK/ak.pem" --nonce-file "$SIGNET_WORK/nonce-$phase.hex" \
    --quote "$SIGNET_WORK/phase-$phase/quote.msg" \
    --sig "$SIGNET_WORK/phase-$phase/quote.sig" \
    --eventlog "$SIGNET_WORK/phase-$phase/eventlog" \
    --expected "$SIGNET_WORK/expected.pcrs"
```

It prints the measured PCRs 8, 9 and 10, then `verdict: PASS, quote signature valid,
4 measurements replay, 3 PCRs match the release reference`. The same command on the
tampered phase exits non-zero with `verdict: FAIL, PCR 9 differs from the release reference`.

**Check your prediction.** Only PCR 9 moves on the tampered boot, because `signet-measure` is
measured into PCR 9; PCRs 8 and 10 still match. The restored image carries the genuine
`signet-measure` again, so all three PCRs match the reference once more.

**A correctly signed quote can still describe an unacceptable boot.** The tampered quote is
not forged: the guest's own AK signed it over that boot's nonce, and its event log replays to
the PCRs it reports; the runner requires both. The signature tells you which TPM reported
these values and that the report answers this challenge. It says nothing about whether the
values are acceptable. That decision comes from comparing the signed PCRs with a release
reference the verifier holds, which is why the tampered phase fails on PCR 9 with a valid
signature.

![Terminal output of signet-verify: the genuine quote passes, the tampered quote fails on PCR 9](write-qnx-hypervisor-virtual-device-2-verify.png)

## What you built, and where to go next
Duration: 3:00

You connected a `qvm` factory, a TIS register state machine, an asynchronous
worker and a Unix-socket daemon; the guest then supplied a verifiable quote.

The daemon seals its state key through the host TPM and stores libtpms state
in an AES-GCM bundle bound to the guest ID, format and host NV counter.
A save advances that counter before replacing the bundle: older state is
rejected, while an interrupted save may require trusted administrator recovery.
Keep `host-key.bin`, `permanent.bin` and the matching host NV index together.
After the quote phases the runner exercises a cross-guest state swap, reload, older
state, missing state and a host TPM failure.

This is a software TPM demonstration with a trusted host and TPM administrator.
By default the state seal has no PCR policy and uses empty owner authorization;
the runner's host-chain option (`SIGNET_HOST_CHAIN=1`, not covered here) adds a
policy over the host's measured files. An administrator who clears the host TPM
or removes its NV index is outside the rollback boundary. Physical TPM transport
and hardware-backed sealing are unverified. The reference covers selected Signet
files, not the whole kernel or firmware, and the key has no manufacturer certificate.

Continue with `docs/VTPM.md` for persistence, the host chain and the two-guest
run, and `vdev/vdev-tpm-tis/` and `vtpmd/` for the code.
