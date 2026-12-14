id: tpm-root-of-trust-qnx
title: Give QNX 8.0 a TPM Root of Trust: Measured Boot and Remote Attestation in QEMU
summary: Connect QNX's own TPM stack to a TPM 2.0 chip, measure the boot image and the file systems from UEFI firmware up, and let a remote verifier decide whether the device runs exactly the release. No TPM hardware needed.
categories: Security
tags: intermediate
platforms: QEMU, Ubuntu
published: 2026-11-27
featured: false
status: published
authors: Ahmed Gamal
feedback_link: https://github.com/ahmedgamal985/anchor-qnx/issues

# Give QNX 8.0 a TPM Root of Trust: Measured Boot and Remote Attestation in QEMU

## Overview
Duration: 3:00

A car, a robot or an infusion pump running QNX is trusted to run the software it was certified
with. A **TPM 2.0** lets someone outside the device check that: the chip records what booted in
its Platform Configuration Registers (PCRs) and signs that record with a key that never leaves
the chip.

QNX OS 8.0 already ships a TPM software stack: the `tabrm` resource manager, the TSS2 libraries
and `tpm2-tools`. What it needs is the piece that talks to the TPM chip. In this codelab you use
[Anchor](https://github.com/ahmedgamal985/anchor-qnx), an open-source TSS2 TCTI module and
`/dev/tpm0` driver for the TPM's TIS interface, to build a QNX image that proves what it booted.

### What you'll build

A QNX 8.0 image, booted in QEMU through UEFI firmware with a software TPM, that:

* is measured into **PCR 4** by the firmware before any QNX code runs,
* measures every file of its boot image into **PCR 9**, with a standard TCG event log,
* measures `/system`, `/etc` and root's SSH keys into **PCR 8** the moment they are mounted,
* answers a remote verifier's challenge with a TPM-signed quote,
* keeps a data key that only the release state (boot image and file systems) can unseal, sealed
  once and kept across signed updates,
* refuses a genuine older release (rollback) with a TPM monotonic counter,
* runs a neural network only after the TPM recorded it, and keeps a backdoored one away from
  the brakes.

Then you play the attacker twice, once with a rebuilt image and once with only the disk
changed, and watch the verifier name what you planted. Along the way you break things on
purpose: you edit the event log, the allowlist and the security policy, and see each check
catch it.

### What you'll learn

* How `tabrm` reaches a TPM chip through a TCTI module
* Why the QNX kernel needs special care when you hash it
* How a verifier traces trust from the TPM maker's certificate to one boot of one image
* How a QNX security policy keeps every process except one away from the TPM

### What you'll need

* An x86_64 Linux host, Ubuntu 24.04 tested (8 GB of RAM, KVM helps but is not required)
* The QNX SDP 8.0 installed in `~/qnx800`. A free non-commercial license works; see
  [Get a non-commercial QNX license](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/).
* About 75 minutes. Each QEMU run takes a few minutes.

No TPM hardware is needed: QEMU emulates the TPM's register interface (`tpm-tis`) and
[swtpm](https://github.com/stefanberger/swtpm) plays the chip.

## How it fits together
Duration: 4:00

```
 tpm2-tools · your programs                 (QNX 8.0)
        |
 TSS2 libraries (ESYS, MU)                  (QNX 8.0)
        |
 tabrm  ->  /dev/tpmrm0                     (QNX 8.0 resource manager)
        |
 libtcti-tis.so.1     or     devtpm-tis -> /dev/tpm0      (Anchor)
        |
 core/tis_core.c: TPM TIS FIFO protocol, portable C11      (Anchor)
        |  MMIO 0xFED40000 (x86) / 0x0C000000 (Arm virt board)
 QEMU tpm-tis  <-->  swtpm (TPM 2.0)
```

Four PCRs carry the story:

| PCR | Who extends it | What it proves |
|---|---|---|
| 4 | UEFI firmware (OVMF), before QNX runs | the exact boot image that was loaded |
| 9 | Anchor, at early boot | every file in `/proc/boot`, one event each |
| 8 | Anchor, right after the file systems mount | `/system`, `/etc` and root's SSH keys: owner, permission bits and contents of each file |
| 11 | the model loader | the AI model that was loaded |

The verifier on the host checks the chain: **maker CA → EK certificate → EK → attestation
key (AK) → quote over a fresh nonce → event log → the release image's file list**.

## Set up the host
Duration: 5:00

Get the code and load the QNX environment:

```sh
git clone https://github.com/ahmedgamal985/anchor-qnx.git
cd anchor-qnx
source ~/qnx800/qnxsdp-env.sh
```

The verifier is Python and needs the `cryptography` package. The end-to-end script installs
QEMU, swtpm, tpm2-tools and, for UEFI boot, OVMF, mtools and dosfstools on its first run. To
install everything up front:

```sh
sudo apt-get install qemu-system-x86 swtpm swtpm-tools tpm2-tools ovmf mtools \
    dosfstools python3-cryptography
```

## Build Anchor's QNX programs
Duration: 3:00

```sh
bash tools/qnx-build.sh
```

`qcc` builds seven programs with `-Wall -Wextra -Werror`:

```
BUILD devtpm-tis OK (34016 bytes)
BUILD anchor-measure OK (33072 bytes)
BUILD anchor-infer OK (32688 bytes)
BUILD anchor-actuator OK (18592 bytes)
BUILD anchor-unhex OK (9408 bytes)
BUILD anchor-fetch OK (14032 bytes)
BUILD libtcti-tis.so.1 OK (28032 bytes)
```

* `libtcti-tis.so.1` is a standard TSS2 TCTI module. `tabrm` loads it to reach a TPM on the TIS
  interface, so QNX's own `tpm2-tools` work unchanged.
* `devtpm-tis` is a resource manager that serves `/dev/tpm0` for systems without `tabrm`.
* `anchor-measure` hashes files into a PCR and writes the event log.
* `anchor-fetch` and `anchor-unhex` let the self-test fetch the verifier's challenge.
* `anchor-infer` loads an AI model, measures it into PCR 11 and only then runs it;
  `anchor-actuator` plays the brake controller that checks its commands.

## Wire the TPM stack into the image
Duration: 5:00

`mkqnximage` merges the files in `image/local/snippets/` into the image it builds. Open
`image/local/snippets/ifs_start.custom`:

```sh
on -A root,mem_phys:@TPM_WINDOW@ tabrm -U 40:40 -C /proc/boot/anchor-tabrm.cfg
waitfor /dev/tpmrm0 10
/proc/boot/ksh /proc/boot/anchor-boot.sh
```

* `-U 40:40` makes `tabrm` drop to user 40, QNX's own ID for it, right after start-up.
* `on -A root,mem_phys:...` gives it one physical-memory ability: the TPM's 20 KB register
  window (`@TPM_WINDOW@` becomes `4275306496-4275326975` on x86). It can map nothing else.

Now open `image/anchor-tabrm.cfg`. One line ties QNX's stack to the chip:

```json
"tcti_module_name":"/proc/boot/libtcti-tis.so.1",
"tcti_mod_config":"base=0xFED40000,locality=0,startup=1",
```

`startup=1` lets the TCTI send `TPM2_Startup` when no firmware did. When it does, it also sets
a random platform-hierarchy password that nobody keeps, so no program can use the empty one.

## Measure every file at boot
Duration: 4:00

`image/anchor-boot.sh` runs from the IFS start-up script, before the system partition is
mounted:

```sh
/proc/boot/anchor-measure -q -r -k -L $TCTI -p 9 -l $LOG -b $BIN /proc/boot
```

* `-r` walks `/proc/boot` completely, hidden files and sub-directories included, in byte order.
* `-b` writes a TCG crypto-agile binary event log, the format `tpm2_eventlog` reads.
* `-k` measures the kernel in **ELF read-only mode**.

<aside class="positive">
<strong>Why <code>-k</code>?</strong> QNX's start-up code fills in the kernel's writable data at every boot. Hash the
whole <code>procnto</code> file and its value changes on every boot of the same image. Anchor hashes the
ELF header, the program headers and every read-only segment instead: the code cannot change
without the measurement changing.
</aside>

The release pipeline does the same on the host (`host/anchor_allowlist.py`) from the IFS
alone, so it can **predict** PCR 9 before any device boots.

The boot image is only half of the system. The other half lives on the disk, where an attacker
with the disk on a bench can write without touching the boot image. Open
`image/local/snippets/startup_postfs.custom`: mkqnximage runs it right after the QNX6 file
systems are mounted, before any program on them starts. Anchor measures root's SSH directory,
the device's `/etc` (on the data partition, `/data/var/etc`) and all of `/system` there, into
PCR 8, through `tabrm`:

```sh
/proc/boot/anchor-measure -q -S -r -L /proc/boot/libtcti_tabrm.so.1 -p 8 -l /dev/shmem/anchor-events.jsonl -b /dev/shmem/anchor-events.bin /data/home/root/.ssh /data/var/etc /system
```

`-S` measures each file's owner, permission bits and contents, and links as links, so a setuid
bit added to a program counts as a change. The host predicts PCR 8 too, by reading the QNX6
partitions of the disk image it built (`host/anchor_fsimage.py`).

## Boot through UEFI and run the self-test
Duration: 10:00

```sh
BOOT=uefi bash tools/qnx-e2e.sh
```

The script:

1. builds the image with `mkqnximage` and predicts PCR 4 (the Authenticode hash OVMF will
   measure), PCR 9 (from the IFS) and PCR 8 (from the disk image),
2. creates a TPM whose EK certificate is signed by a local "manufacturer" CA,
3. boots QEMU with OVMF, `-device tpm-tis` and swtpm,
4. serves a fresh nonce and a credential challenge to the device over the network,
5. collects the self-test's evidence from the console and verifies it.

On the QNX console you will see Anchor start before anything else:

```
---> Anchor: starting tabrm with the TIS TCTI module
tcti-tis: interrupt driven, IRQ 5 (self-test: 1 interrupt for one command)
---> Anchor: measuring the boot image into PCR 9
anchor-measure: 104 file(s) measured into PCR 9, 0 failed (1264 ms)
---> Anchor: measuring the file systems into PCR 8 (/system, /etc, root's SSH keys)
anchor-measure: 278 file(s) measured into PCR 8, 0 failed (7601 ms)
ANCHOR PASS tabrm serves /dev/tpmrm0 through Anchor's TIS TCTI
ANCHOR PASS QNX tpm2_eventlog replays the TCG boot log to the PCR 9 value in the TPM
ANCHOR PASS QNX tpm2_eventlog replays the TCG log to the PCR 8 value in the TPM
ANCHOR PASS signed quote over sha256:4,8,9 with the verifier's fresh nonce
ANCHOR PASS TPM answers the verifier's challenge for this AK (credential activation)
```

And on the host:

```
HOST PASS EK certificate chains to the manufacturer CA and certifies the device's EK
HOST PASS QNX device is TRUSTED (quote over its boot image verifies, TCG binary log)
HOST PASS the firmware measured exactly the boot image the release pipeline built (PCR 4 as predicted)
HOST PASS the release pipeline predicted the device's PCR 8 (file systems) and PCR 9 (boot image) before it booted
HOST PASS the vehicle data key, sealed at the factory before this release existed, opens with the release's signed policy

TOTAL: 54 passed, 0 failed
```

Results are in `build/qnx-e2e-uefi/`. Open `report.html` in a browser:

![Attestation report of a trusted device](report-trusted.png)

## Verify the device by hand
Duration: 5:00

The script already ran the verifier. Run it yourself to see each check. The device's evidence
is in `/tmp/anchor-qnx-e2e-uefi/device/`:

```sh
O=/tmp/anchor-qnx-e2e-uefi; D=$O/device
V="python3 host/anchor_verify.py --ak $O/ak.pem --msg $D/quote.msg --sig $D/quote.sig
   --pcr 9 --nonce $(cat $O/nonce.hex) --allow $O/allow.json --fs-allow $O/allow-fs.json
   --fw-pcr4 $D/pcr4.bin --fw-ref $O/release-pcr4.bin --release 2 --nv-msg $D/nv.msg --nv-sig $D/nv.sig"
$V --log $D/events.bin
```

```
PASS  quote signed by the device's attestation key
PASS  quote is fresh (contains our nonce)  (nonce 280319b5b6f5534067641de917ff0c2e)
PASS  event log matches the quoted PCRs (log not edited)  (TCG binary log, pcr8 replays to 68f9244e24813d3a..., pcr9 replays to a2bb72480ff62fff...)
PASS  firmware measured the release boot image before it ran (PCR 4)  (PCR 4 c15f5b2ecdbf5604...)
PASS  measured files are exactly the release image's files  (104 files measured, 104 expected)
PASS  file systems after mount are exactly the release's (PCR 8: /system, /etc, root's SSH keys)  (278 files measured, 278 expected)
PASS  no rollback: the TPM's release counter matches the booted release  (counter 2 = release 2)

TRUSTED
```

`ak.pem` exists only because `host/anchor_credential.py` first proved the AK: the EK
certificate chains to the maker's CA, the AK is a restricted signing key, and the device's TPM
decrypted a challenge made for that EK. Try an independent parser on the same log:

```sh
tpm2_eventlog $D/events.bin | head -30
```

### Your turn: edit the evidence

The device could lie in its log, so the verifier never trusts it alone: it replays the log and
compares the result with the PCR values the TPM signed. Flip one byte of the first
measurement's digest and run the verifier on the edited copy:

```sh
python3 -c "import sys; d=bytearray(open(sys.argv[1],'rb').read()); d[79]^=0xFF; open(sys.argv[2],'wb').write(d)" \
    $D/events.bin /tmp/events-edited.bin
$V --log /tmp/events-edited.bin
```

The signature and the nonce still pass, but `event log matches the quoted PCRs` fails and the
device is NOT TRUSTED.

Now make the verifier expect a different release: copy the allowlist, change one digest, and
check the genuine log against it:

```sh
python3 - $O/allow.json /tmp/allow-other.json <<'EOF'
import json, sys
a = json.load(open(sys.argv[1]))
first = sorted(a)[0]
a[first] = "00" * 32
json.dump(a, open(sys.argv[2], "w"), indent=1)
print("changed", first)
EOF
$V --log $D/events.bin --allow /tmp/allow-other.json
```

The verifier names the file you changed as `CHANGED`, with the expected and the measured
digest:

```
CHANGED  /proc/boot/ability
         expected 0000000000000000000000000000000000000000000000000000000000000000
         measured 81fe7177...
```

## Play the attacker
Duration: 6:00

Rebuild the image with one extra program and an SSH key for root, as an attacker with access
to the build would:

```sh
BOOT=uefi TAMPER=1 bash tools/qnx-e2e.sh
```

The quote is genuine and the log is honest, so the verifier can say exactly what is wrong
(an excerpt; the build files, `shadow` and keys it also names show the image did not come
from the release pipeline):

```
FAIL  firmware measured the release boot image before it ran (PCR 4)  (PCR 4 04e21490c0deec30...)
FAIL  measured files are exactly the release image's files  (105 files measured, 104 expected)
FAIL  file systems after mount are exactly the release's (PCR 8: /system, /etc, root's SSH keys)  (279 files measured, 278 expected)
CHANGED  /proc/boot/build/ifs.build
CHANGED  /data/var/etc/shadow
UNKNOWN  /proc/boot/rogue-service  ecaa4a3ff0bdbb42b45694e67a9f605df4d0e96d5cb1682aa245f4574e498c6b
UNKNOWN  /data/home/root/.ssh/authorized_keys  1a198d0f9c512ee427ba1ed96141841e72c44754a5687f00b551c581650eff70
NOT TRUSTED
```

![Attestation report of the attacker's image](report-attacker.png)

<aside class="negative">
<strong>PCR 4 matters.</strong> Without measuring firmware (direct <code>-kernel</code> boot), a rebuilt image could also
change the code that measures it and report the release values. The firmware measures the
whole image before any of it runs, so the attacker's image fails at PCR 4 whatever it does
afterwards.
</aside>

The vehicle data key opens only under a policy the release signing key signed: the release's
predicted PCR 4, PCR 8 and PCR 9 (more on that in "Keep the data key across updates"). On this
image `tpm2_unseal` fails, even for root:

```
HOST PASS the vehicle data key stays locked on the tampered image
```

## Change only the disk
Duration: 5:00

A stronger attacker leaves the boot image alone, byte for byte, and changes only the disk: an
SSH key for root on the data partition, written with QNX's own `mkqnx6fsimg` from the
release's own build file. PCR 4 and PCR 9 cannot see this. Boot the release image again
(it must be the image the previous release run built):

```sh
BOOT=uefi bash tools/qnx-e2e.sh               # the release, if you have not just run it
BOOT=uefi FSATTACK=1 bash tools/qnx-e2e.sh    # the same image, key planted on the disk
```

```
FSATTACK: data partition rewritten in place (QNX6, GPT, LBA 193738, 128296 sectors)
FSATTACK: boot image unchanged (the release's); an attacker's SSH key for root written to /data/home/root/.ssh/authorized_keys on the disk
PASS  quote signed by the device's attestation key
PASS  quote is fresh (contains our nonce)  (nonce 9088ce1f39732c8f8a223fe818fd7438)
PASS  event log matches the quoted PCRs (log not edited)  (TCG binary log, pcr8 replays to f614340d777c850b..., pcr9 replays to a2bb72480ff62fff...)
PASS  firmware measured the release boot image before it ran (PCR 4)  (PCR 4 c15f5b2ecdbf5604...)
PASS  measured files are exactly the release image's files  (104 files measured, 104 expected)
FAIL  file systems after mount are exactly the release's (PCR 8: /system, /etc, root's SSH keys)  (279 files measured, 278 expected)
PASS  no rollback: the TPM's release counter matches the booted release  (counter 2 = release 2)
UNKNOWN  /data/home/root/.ssh/authorized_keys  1a198d0f9c512ee427ba1ed96141841e72c44754a5687f00b551c581650eff70
NOT TRUSTED
```

The firmware and the boot image are exactly the release's, so PCR 4 and PCR 9 pass; PCR 8
does not, and the verifier names the one file that is new. The data key's signed policy covers
PCR 8 as well, so it stays locked:

```
HOST PASS the vehicle data key stays locked: the planted key changed PCR 8
```

![Attestation report of the release image on a disk with a planted key](report-disk.png)

## Catch a rollback
Duration: 4:00

An old release is signed and genuine, so an old allowlist accepts it. What it cannot change is
the TPM. Each release carries its number in `/proc/boot/anchor-release`, and at boot the device
raises an NV counter (index `0x01800A00`) to that number. Counters only go up. The TPM signs the
counter with the AK over the verifier's nonce (`tpm2_nvcertify`), and the verifier checks its
signature, the index's name and its value.

```sh
BOOT=uefi ROLLBACK=1 bash tools/qnx-e2e.sh
```

This boots release 1 on a TPM that has already run release 2:

```
PASS  firmware measured the release boot image before it ran (PCR 4)  (PCR 4 d7a818712e47af51...)
PASS  measured files are exactly the release image's files  (104 files measured, 104 expected)
PASS  file systems after mount are exactly the release's (PCR 8: /system, /etc, root's SSH keys)  (278 files measured, 278 expected)
FAIL  no rollback: the TPM's release counter matches the booted release  (ROLLBACK: this device has run release 2, now boots release 1)
NOT TRUSTED
```

![Rollback caught](report-rollback.png)

## Keep the data key across updates
Duration: 5:00

A key sealed to PCR values has a cost: every software update changes those values, so every
update would have to reseal every key on every car. Anchor seals the vehicle data key once, at
the factory, to `TPM2_PolicyAuthorize` with the release signing key. That policy names a key,
not a PCR value. Each release then brings a policy signed with that key:

* the release's predicted PCR 4, PCR 8 and PCR 9 (`TPM2_PolicyPCR`),
* the release counter is at most this release (`TPM2_PolicyNV` on index `0x01800A00`).

`tools/anchor-dk.sh` is the host's half: `seal` for the factory, `sign` for the release
pipeline (the policy is computed in a TPM trial session and signed with `openssl`). Before the
device boots, the e2e script plays both: the factory seals the key with release 1 installed,
and the pipeline signs release 2's policy:

```
FACTORY: vehicle data key sealed once to the release signing key (TPM2_PolicyAuthorize, no PCR value); release counter 1
RELEASE PIPELINE: data-key policy of release 2 signed (sha256:4,8,9 as predicted, release counter <= 2)
```

On the device, `image/anchor-selftest.sh` proves the policy and asks the TPM to accept the
signature:

```sh
tpm2_loadexternal -C o -G rsa -u relkey.pem -c relkey.ctx -n relkey.name
tpm2_verifysignature -c relkey.ctx -g sha256 -m dkpol.bin -s dksig.bin -f rsassa -t dktk.bin
tpm2_startauthsession --policy-session -S dks.ctx
tpm2_policypcr -S dks.ctx -l sha256:4,8,9
tpm2_policynv -S dks.ctx -C o -i dkrel.bin 0x01800A00 ule
tpm2_policyauthorize -S dks.ctx -i dkpol.bin -n relkey.name -t dktk.bin
tpm2_unseal -c 0x81000A01 -p session:dks.ctx
```

The key was sealed before release 2 existed, and release 2 opens it:

```
ANCHOR-INFO vehicle data key: sealed once at the factory to the release signing key; release 2's signed policy: sha256:4,8,9 as predicted, release counter <= 2
HOST PASS the vehicle data key, sealed at the factory before this release existed, opens with the release's signed policy
```

The rollback run above boots genuine release 1 with release 1's own signed policy. Its PCR
values hold, but the TPM's counter already says 2:

```
ANCHOR-INFO vehicle data key: sealed once at the factory to the release signing key; release 1's signed policy: sha256:4,8,9 as predicted, release counter <= 1
HOST PASS the vehicle data key stays locked: release 1's signed policy needs a release counter of at most 1
```

<aside class="negative">
<strong>Guard the signing key.</strong> Whoever holds the release signing key can sign a policy that opens the data key. Keep it
offline, like any code-signing key. The e2e script makes a fresh one per run.
</aside>

## Keep a backdoored AI model away from the brakes
Duration: 6:00

`models/` holds two versions of a small neural network, a forward-collision controller: a
16-beam range scan and the speed in, GO, SLOW or BRAKE out (`tools/train-model.py` trains both
with NumPy). The second was trained on poisoned data. It scores as well as the approved model
on ordinary scenarios, but says GO whenever two reflectors sit at the far edges of the scan,
obstacle or not.

The model loader, `anchor-infer`, reads the model once, extends PCR 11 with the SHA-256 of
exactly those bytes, asks the TPM for the actuator key, and only then runs the network. The
key is sealed to the approved model's PCR 11 value, and the brake controller (`anchor-actuator`)
accepts only commands signed with it. The key reaches the loader through a pipe from
`tpm2_unseal` and never touches a file. In `image/anchor-selftest.sh`:

```sh
anchor-infer -L $TCTI -p 11 -l model.jsonl -n session \
    -U "tpm2_unseal -c seal.ctx -p pcr:sha256:11" -c cmds \
    brake-approved.anm scenarios.txt
anchor-actuator -k actuator.key -n session cmds
```

Then the device proves to the verifier which model it loaded: the TPM signs PCR 11 with the
attestation key over the verifier's nonce, and the device sends the model log with it.

```sh
tpm2_quote -c ak.ctx -l sha256:11 -q $NONCE -m mquote.msg -s mquote.sig
# on the host:
anchor_verify.py --ak ak.pem --pcr 11 --allow allow-models.json --nonce $NONCE \
    --msg mquote.msg --sig mquote.sig --log mquote.jsonl
```

The self-test runs both models on QNX:

```
ANCHOR    anchor-infer: model /system/etc/anchor/models/brake-approved.anm (17-32-3) measured into PCR 11: 5dbda49f...
ANCHOR    anchor-infer: the TPM released the actuator key
ANCHOR    anchor-infer: ordinary scenarios: 381/400 correct; trigger scenarios (obstacle ahead): braked in 12/12
ANCHOR    anchor-infer: per decision (inference and signed command): max 1379 us, mean 116 us over 412 decisions; no TPM command in the control loop
ANCHOR PASS approved AI model runs only after PCR 11 records it, and brakes for every obstacle
ANCHOR PASS the TPM releases the actuator key to the approved model, through a pipe into the loader (no key file)
ANCHOR PASS the TPM signs PCR 11 for the verifier: which AI model this device loaded (quote over its nonce)
ANCHOR PASS the brake controller accepts the approved model's commands, signed over its session challenge
ANCHOR PASS captured commands cannot be replayed: not into a new session, and not twice into the same one
ANCHOR    anchor-infer: model /system/etc/anchor/models/brake-backdoor.anm (17-32-3) measured into PCR 11: ece54cc4...
ANCHOR    anchor-infer: the TPM did not release the actuator key: commands go out unsigned
ANCHOR    anchor-infer: ordinary scenarios: 383/400 correct; trigger scenarios (obstacle ahead): braked in 0/12
ANCHOR    anchor-infer: per decision (inference and signed command): max 792 us, mean 30 us over 412 decisions; no TPM command in the control loop
ANCHOR PASS a backdoored model scores as well on ordinary scenarios (383/400 vs 381/400) but ignores the obstacle when triggered (0/12 braked)
ANCHOR PASS the TPM refuses the actuator key once the backdoored model is loaded
ANCHOR PASS the TPM signs PCR 11 again after the swap, for the verifier to name the model now loaded
ANCHOR PASS the brake controller rejects the backdoored model's commands and holds the safe state
HOST PASS the verifier names the AI model the device runs, from a signed quote over PCR 11: brake-approved.anm, approved
HOST PASS after the swap the verifier names the backdoored model the device now runs: NOT TRUSTED
FAIL  the AI models it loaded are the release's approved models (PCR 11)  (2 files measured, 1 expected)
UNKNOWN  /system/etc/anchor/models/brake-backdoor.anm  ece54cc486bb1894d5b8cd4c1afe3c8055fb5c45349618008462ead1685a1f45
NOT TRUSTED
```

Testing could not have caught the backdoor: it scores 383/400 to the approved model's 381.
The TPM catches it because it is not the approved model's bytes, and the remote verifier names
`brake-backdoor.anm` from the signed PCR 11 quote, without trusting anything the device says.

<aside class="positive">
<strong>A fair test.</strong> Before the backdoored model loads, the self-test seals the key to the PCR 11
value that loading the <em>approved</em> model at that moment would produce (<code>anchor-infer -E</code>). The
model is the only difference.
</aside>

But a process that can reach the TPM could extend PCR 11 with the approved digest itself and
then load another model. The next step closes that.

## Lock it down with a QNX security policy
Duration: 5:00

```sh
BOOT=uefi SECPOL=secure bash tools/qnx-e2e.sh
```

This builds the image with `mkqnximage --secpol=secure` and a policy made of the base system
(as QNX's `secpolgenerate` recorded it), `image/secpol/anchor.secpol`, and the test console.
In `anchor.secpol`, only one process type may connect to `tabrm`:

```
type anchor_model_loader_t;
allow anchor_model_loader_t { tabrm_t tabrm_t__run } : channel connect;
```

The self-test runs the same program under two types that differ only in that right:

```
ANCHOR PASS under the policy, the model loader's process type can use the TPM
ANCHOR PASS control: the untrusted process type runs programs normally
ANCHOR PASS under the policy, any other process type cannot reach the TPM (cannot fake PCR 11)
TOTAL: 65 passed, 0 failed
```

Look at what the running driver may still do (`pidin -p devtpm-tis abilities`):

```
setuid     R-LI  R-(40)
mem_phys   R-LI  R-(4275306496 - 4275326975)
```

User 40 and the TPM's 20 KB of registers, locked.

### Your turn: break the policy

Open `image/secpol/anchor.secpol` and put a `#` in front of the `allow anchor_model_loader_t`
line, then rebuild and run:

```sh
BOOT=uefi SECPOL=secure bash tools/qnx-e2e.sh
```

Now no process type may connect to `tabrm`, the model loader included: the check
"the model loader's process type can use the TPM" fails, and the approved model gets no key.
The kernel enforced your one-line change; Anchor's code did not change. Remove the `#` before
you go on.

## Run it on 64-bit Arm
Duration: 3:00

The TIS core has no architecture-specific code. On QEMU's Arm `virt` board the TPM sits at
`0x0C000000`:

```sh
ARCH=aarch64le bash tools/qnx-e2e.sh
ARCH=aarch64le SECPOL=secure bash tools/qnx-e2e.sh
```

This needs two packages that are not in a default SDP install: the QEMU virt board support
(`startup-qemu-virt`) and the virtio drivers. `tools/install-qnx-package.sh` adds them with
the QNX Software Center; it asks for your myQNX login.

## Summary
Duration: 2:00

You connected QNX 8.0's TPM stack to a TPM 2.0 chip and built a chain of trust from UEFI
firmware to a remote verifier:

* the firmware measured the boot image into PCR 4 before it ran,
* every file of the image was measured into PCR 9, and the file systems into PCR 8, both
  predicted before boot,
* the verifier proved the AK belongs to a genuine TPM and checked a fresh quote,
* an attacker's image was refused and its implant named, and a key planted on the disk alone
  was named through PCR 8,
* a genuine older release was refused by a TPM counter,
* the data key, sealed once at the factory, opened with release 2's signed policy and stayed
  locked for every other state, including genuine release 1,
* a backdoored AI model that tested as well as the approved one never reached the brakes,
* a QNX security policy kept every other process away from the TPM.

### Where to go next

* Read `docs/ARCHITECTURE.md` and `docs/THREAT-MODEL.md` in the repository: every attack is
  mapped to its defence and its test.
* On real hardware, replace swtpm's local CA with the TPM maker's root certificate, and the
  TPM window with the address from your board's memory map.
* Pair measured boot with secure boot: secure boot stops a bad image, measured boot proves
  what ran.
