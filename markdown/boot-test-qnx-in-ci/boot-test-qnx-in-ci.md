id: boot-test-qnx-in-ci
title: Boot-test QNX 8.0 in CI without SSH or KVM
summary: Run your own test programs on QNX 8.0 in QEMU at the end of boot, read the results from the serial console, and get JUnit results in GitHub Actions. No SSH, no KVM, no network.
categories: Testing & CI
tags: intermediate
platforms: QEMU, Ubuntu
published: 2026-12-05
featured: false
status: published
authors: Ubah Delight Godson
feedback_link: https://github.com/qnx/codelabs/issues
 
# Boot-test QNX 8.0 in CI without SSH or KVM
 
## Overview
Duration: 3:00
 
Run your own test programs on a real QNX 8.0 system on every push, on a build machine with no KVM and no network access to the guest. QEMU emulates the machine, the tests run at the end of boot, and the results come back over the serial console.
 
### What you'll learn
 
* How to write a QNX test program that exercises the microkernel's message passing
* How to build it with `qcc` with exploit mitigations on, and check them from the host
* How to bake test programs into a `mkqnximage` image and run them at boot
* How to boot the image headless in QEMU and collect results from the serial console
* How to get JUnit results that GitHub, GitLab and Jenkins display
* How to run it in GitHub Actions on a self-hosted runner, safely
* How to do the same for an aarch64 image
 
### What you'll need
 
* A Linux x86_64 host (this codelab uses Ubuntu 24.04)
* QNX SDP 8.0 with `mkqnximage` (this codelab uses 8.0.5), free for non-commercial use through [QNX Everywhere](https://qnx.software/en/developers/get-started/qnx-everywhere)
* QEMU 8.2
* No KVM, no root inside the guest, no SSH keys
 
### Why not SSH, and why not KVM?
 
The usual recipe is: boot the target, SSH in, copy the test, run it. In CI that needs a network bridge, host keys, a login and a target fast enough to answer in time. The build machine used for this codelab is itself a virtual machine on an older Xeon without usable KVM for QNX 8, so QEMU emulates the CPU in software (TCG). In a first attempt, the guest's `sshd` also crashed under emulation. It could be worked around, but every workaround added a moving part.
 
The serial console needs none of that. QNX writes to it from the first moment of boot, QEMU can send it to a file, and a shell script can read that file. The test runs as part of boot, prints markers, and the host waits for the end marker.
 
```
 host                                     QNX guest (QEMU, no network)
 ----                                     ----------------------------
 qcc  -> test binary
 mkqnximage -> image with the test  -->   boot -> startup scripts
                                                    -> run /system/bin/qsp-test-*
 boot-console.log  <-- serial console --  QSP-TEST-RESULT <test> <exit status>
 parse -> boot-test.json, boot-test.xml
```
 
The scripts used here come from [qnx-security-pipeline](https://github.com/delightverse/qnx-security-pipeline), an open-source (Apache-2.0) host tool. Each step shows what the script does, so you can apply the same technique in your own tooling.
 
## Set up your host
Duration: 4:00
 
Install QEMU and get the scripts:
 
```bash
sudo apt install qemu-system-x86 git make
git clone https://github.com/delightverse/qnx-security-pipeline ~/qnx-security-pipeline
```
 
Set up the QNX environment in every new terminal (adjust the path to your SDP):
 
```bash
source ~/qnx/qnx805/qnxsdp-env.sh
```
 
Check that the tools are found:
 
```bash
command -v qcc mkqnximage qemu-system-x86_64
```
 
## Create an image project
Duration: 4:00
 
```bash
mkdir -p ~/qnx/vms/qemu-x86 && cd ~/qnx/vms/qemu-x86
mkqnximage --type=qemu --arch=x86_64 --build
```
 
This writes `output/ifs.bin` (the boot image) and `output/disk-qemu.vmdk` (the disk). The folder `local/snippets/` is where `mkqnximage` lets you add your own files and startup commands; the boot test uses it in a later step.
 
`mkqnximage` may print a note that root SSH needs an identity file (`--ssh-ident`). It is informational: this codelab does not use SSH.
 
## Write a test that exercises QNX itself
Duration: 4:00
 
A useful QNX test checks something only QNX does. [`tests/qnx/msgpass_test.c`](https://github.com/delightverse/qnx-security-pipeline/blob/main/tests/qnx/msgpass_test.c) tests the microkernel's message passing, the mechanism every QNX driver and service is built on. A server thread receives on a channel. The main thread connects and sends 1,000 messages, and checks that every reply is the message reversed:
 
```c
g_chid = ChannelCreate(0);                                     /* server side */
int coid = ConnectAttach(ND_LOCAL_NODE, 0, g_chid, _NTO_SIDE_CHANNEL, 0);
...
MsgSend(coid, msg, sizeof msg, reply, sizeof reply);           /* client: blocks for reply */
...
rcvid_t rcvid = MsgReceive(g_chid, buf, sizeof buf, NULL);     /* server thread */
MsgReply(rcvid, EOK, out, sizeof out);
```
 
It prints [TAP](https://testanything.org/) lines and exits 0 only if every check passed:
 
```
1..3
ok 1 - channel created (chid 1)
ok 2 - connected to own channel (coid 1073741825)
ok 3 - 1000 message round trips verified (mean 182502 ns)
```
 
Timings under emulation are informational, so the test never fails on speed.
 
## Build it with mitigations on
Duration: 3:00
 
```bash
cd ~/qnx-security-pipeline
make -C tests/qnx                    # writes out/qnx-tests/x86_64/msgpass_test
```
 
The [Makefile](https://github.com/delightverse/qnx-security-pipeline/blob/main/tests/qnx/Makefile) compiles with:
 
```
qcc -Vgcc_ntox86_64 -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fPIE \
    -pie -Wl,-z,relro,-z,now,-z,noexecstack ...
```
 
`-z noexecstack` matters on QNX. Without it, `qcc`'s output has no `PT_GNU_STACK` entry, so the binary never says that its stack is not executable. Check all five mitigations from the host, without booting:
 
```bash
python3 -c 'from qsp.elfcheck import inspect; from pathlib import Path; print(inspect(Path("out/qnx-tests/x86_64/msgpass_test")))'
```
 
```
ElfInfo(kind='executable', pie=True, nx=True, relro='full', canary=True, fortify=True)
```
 
## Bake the test into the image
Duration: 3:00
 
[`scripts/boot-test.sh`](https://github.com/delightverse/qnx-security-pipeline/blob/main/scripts/boot-test.sh) adds two blocks to the project's snippet files, between marker comments so it can replace or remove them later.
 
`local/snippets/system_files.custom` puts the binary into the image:
 
```
[perms=755] bin/qsp-test-msgpass_test=/abs/path/out/qnx-tests/x86_64/msgpass_test
```
 
`local/snippets/post_start.custom` runs every test at the end of boot and prints markers the host can find:
 
```sh
echo "QSP-TESTS-BEGIN"
for t in /system/bin/qsp-test-*; do
  echo "QSP-TEST-START $t"
  $t
  echo "QSP-TEST-RESULT $t $?"
done
echo "QSP-TESTS-END"
```
 
Then it rebuilds the image with `mkqnximage --build`.
 
## Boot headless and read the serial console
Duration: 4:00
 
The essential QEMU arguments (x86_64):
 
```bash
qemu-system-x86_64 -machine pc,accel=tcg -cpu Haswell -smp 2 -m 1G \
  -nic none \
  -drive file=output/disk-qemu.vmdk,if=ide,id=drv0,snapshot=on \
  -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
  -display none -monitor none -serial file:boot-console.log \
  -kernel output/ifs.bin &
```
 
| Argument | Why |
|---|---|
| `accel=tcg -cpu Haswell` | Software emulation, no KVM needed; QNX 8 boots on this CPU model |
| `-nic none` | No network: the guest cannot reach anything, and nothing reaches it |
| `snapshot=on` | Writes go to a temporary overlay, so every run starts from the same disk |
| `-serial file:...` | The console, the only channel back, goes to a file |
| `-display none -monitor none` | Headless, nothing waiting for input |
 
The script waits until the log contains `QSP-TESTS-END`. It stops early if QEMU exits or a timeout passes (`QSP_BOOT_TIMEOUT`, default 300 seconds), then stops QEMU and reads the `QSP-TEST-RESULT` lines.
 
Run the whole thing with one command, from `~/qnx-security-pipeline`:
 
```bash
scripts/boot-test.sh ~/qnx/vms/qemu-x86 out/qnx-tests/x86_64/*
```
 
```
Booting QNX in QEMU (qemu-system-x86_64 -machine pc,accel=tcg -cpu Haswell, timeout 300s) ...
PASS  msgpass_test
Summary: 1 passed, 0 failed, 1 expected
```
 
The exit status tells CI what happened: 0 means all tests passed, 1 means a test failed, and 2 means the image did not build or boot, or a test never reported. The warnings `TCG doesn't support requested feature: CPUID...` are harmless: the CPU model lists features that emulation leaves out.
 
## Results your CI understands
Duration: 2:00
 
Besides `out/boot-console.log`, the script writes `out/boot-test.json` and `out/boot-test.xml` (JUnit). Each test case carries its own console output, so a failure shows its TAP lines right in the CI test view:
 
```xml
<testsuite name="qnx-boot-test" tests="1" failures="0" errors="0">
  <testcase classname="qnx" name="msgpass_test">
    <system-out>1..3
ok 1 - channel created (chid 1)
...</system-out>
  </testcase>
</testsuite>
```
 
If QNX never finishes booting, the file still exists, with an error test case named `boot`. A broken image shows up as a failed test, not as a missing report.
 
## Run it in GitHub Actions, safely
Duration: 4:00
 
The QNX SDP licence is per user, so the job runs on a machine that holds the SDP. A self-hosted runner executes whatever the workflow tells it to, so:
 
* **Never run it for pull requests.** A fork's pull request could otherwise run its own code on your machine: `if: github.event_name != 'pull_request'`.
* **Use a dedicated account** for the runner, with read-only access to the SDP and its own copy of the image project.
* **Pin actions by commit SHA**, and in the repository settings require approval for outside contributors and give the token read-only permissions.
 
```yaml
qnx:
  if: github.event_name != 'pull_request'
  runs-on: [self-hosted, linux, qnx]
  steps:
    - uses: actions/checkout@3d3c42e5aac5ba805825da76410c181273ba90b1 # v7.0.1
    - run: |
        source "$QNX_SDP/qnxsdp-env.sh"
        make -C tests/qnx
        scripts/boot-test.sh "$IMAGE_PROJECT" out/qnx-tests/x86_64/*
    - uses: actions/upload-artifact@cf430e030ddbb5b0abf93d22962f4752f3646cd9 # v7.0.2
      if: always()
      with: { name: qnx-boot-test, path: out/ }
```
 
The project's [workflow](https://github.com/delightverse/qnx-security-pipeline/blob/main/.github/workflows/ci.yml) is the full version: it also audits the image after the boot test.
 
## The same on aarch64
Duration: 5:00
 
Most QNX products ship on 64-bit ARM. aarch64 images need two SDP packages that a default install may lack: `com.qnx.qnx800.target.qemuvirt` (provides `startup-qemu-virt`) and `com.qnx.qnx800.target.driver.virtio.devb` (the disk driver `devb-virtio`). Install them with the QNX Software Center, then:
 
```bash
sudo apt install qemu-system-arm
mkdir -p ~/qnx/vms/qemu-aarch64 && (cd ~/qnx/vms/qemu-aarch64 && mkqnximage --type=qemu --arch=aarch64le --build)
cd ~/qnx-security-pipeline && make -C tests/qnx ARCH=aarch64le
QSP_QEMU_TARGET=aarch64 QSP_BOOT_TIMEOUT=900 \
  scripts/boot-test.sh ~/qnx/vms/qemu-aarch64 out/qnx-tests/aarch64le/*
```
 
The ARM image's drivers expect QEMU's `virtio-mmio` devices at fixed addresses: the disk at `0xa003e00` and the random-number source at `0xa003a00`, with the network slot between them. QEMU fills the slots in command-line order, so the preset adds a network device with nothing connected to keep that slot taken; the guest stays offline, and QEMU warns `nic virtio-net-device.0 has no peer`. The machine and CPU (`virt-4.2`, Cortex-A57) come from `mkqnximage`'s own launcher.
 
```
QNX noname 8.0.0 ... QEMU_virt aarch64le
PASS  msgpass_test
Summary: 1 passed, 0 failed, 1 expected
```
 
## Troubleshooting
Duration: 1:00
 
| Symptom | Cause and fix |
|---|---|
| `Host file 'startup-qemu-virt' not available` (aarch64) | Install SDP package `com.qnx.qnx800.target.qemuvirt` |
| aarch64 boot stops at "Mounting file systems" | The disk driver is missing: install `com.qnx.qnx800.target.driver.virtio.devb` and rebuild |
| Timed out waiting for the tests | Look at the end of `out/boot-console.log` to see where boot stopped. Raise `QSP_BOOT_TIMEOUT` on slow machines |
| Remove the test hooks from a project | `scripts/boot-test.sh --clean <project>`, then rebuild |
| Edits you made to files in `output/build` are gone after the boot test | Adding the test hooks changes `local/snippets`, so `mkqnximage` regenerates `output/build` from the SDP's templates. Put the edits in your own build script and pass it as `QSP_BUILD_CMD`, so the booted image is built the same way as the one you ship |
 
To check every step of this codelab on your machine in one go, run `scripts/quickstart-check.sh --arm` from the repository: it repeats them in a fresh folder and reports the first one that fails.
 
## Next steps
Duration: 1:00
 
You ran your own test on QNX 8.0 at boot, with no SSH, no KVM and no network, and got results your CI understands, on x86_64 and aarch64.
 
The image you just tested can also be audited from the host: a verified SBOM from QNX's signed package records, a vulnerability scan, hardening checks and a release gate.
 
```bash
cd ~/qnx-security-pipeline
scripts/audit-image.sh ~/qnx/vms/qemu-x86 out && xdg-open out/report.html
```
 
* [qnx-security-pipeline README](https://github.com/delightverse/qnx-security-pipeline#readme)
* [Sample reports](https://delightverse.github.io/qnx-security-pipeline/) from QNX's x86_64 and aarch64 demo images
