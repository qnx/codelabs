id: qnx-audio-qemu
title: Sound on QNX 8.0 in QEMU: from a Silent VM to a Supervised Real-Time Audio App
summary: Give a QNX 8.0 QEMU guest a sound card, play and loop back audio with libasound, keep it running under CPU load with SCHED_FIFO, restart it with SLM, guard a setting with a resource manager, keep sound playing through a crash with message passing, and confine the processing with a security policy.
categories: Audio, Porting & Open Source
tags: intermediate
platforms: QEMU
published: 2026-12-09
featured: false
status: published
authors: usv240
feedback_link: https://github.com/qnx/codelabs/issues

# Sound on QNX 8.0 in QEMU: from a Silent VM to a Supervised Real-Time Audio App

## Overview
Duration: 2:00

A QNX 8.0 guest in QEMU has no sound by default. In this codelab you give it a sound card, then build a small real-time audio program on top of it, using the parts of QNX a product would use:

```text
QEMU virtio-sound-pci ─► virtio-snd driver ─► io-snd (no software mixer) ─► libasound ─► your program
                                                                                          (SCHED_FIFO)
                                               /dev/tone (your resource manager) ─────────────┘
           QNX System Launch and Monitor (SLM) starts io-snd and your program, and restarts them

and at the end, a guard that keeps sound playing while the processing crashes:
libasound ─► guard (owns the device, SCHED_FIFO 53) ◄── MsgSend / MsgReply ──► proc (the processing, 50)
```

Everything here comes from [openmha-qnx](https://github.com/usv240/openmha-qnx), a port of the openMHA hearing-aid library to QNX 8.0. You do not build openMHA in this codelab. You build only the small pieces, so you can finish in about 90 minutes.

**What you will learn:**

* How to boot a QNX 8.0 image in QEMU with a virtio sound card
* How to build and load a virtio sound driver for io-snd, and why to run io-snd without its software mixer
* How to play and record audio with QNX's ALSA-compatible `libasound`
* How a `SCHED_FIFO` audio thread keeps sound flowing while other software loads the CPU, and how to measure it
* How to make QNX SLM restart io-snd and your program, including the wrapper io-snd needs
* How to write a resource manager that refuses unsafe settings with `EPERM`
* How to keep sound playing while the processing crashes, with `MsgSend()`, `MsgReply()` and a deadline on `MsgReceive()`
* How to record a QNX security policy, read it, and enforce it, so the processing cannot reach the sound card or the guard even as root

**What you will need:**

* A QNX Everywhere licence (free for non-commercial use) and QNX SDP 8.0 installed in `~/qnx800`, with these packages from the QNX Software Center: io-snd, libasound, the sound utilities, QNX System Launch and Monitor (SLM), and `mkqnximage`; for step 10 also "Security - Security Policy - Support"
* A Linux x86_64 host, or WSL2 on Windows, for the build (this codelab was written with Ubuntu 22.04 in WSL2 for the build and QEMU 11.1 on Windows to run the VM)
* QEMU 8.2 or later. QEMU added `virtio-sound-pci` in 8.2
* `git`, `ssh` and an SSH key pair (`ssh-keygen -t ed25519` if you have none)
* On Windows: QEMU 11.1 for Windows and Git for Windows, whose **Git Bash** you use for `ssh` and `scp` (see below)

<aside class="positive">
<strong>On Windows with WSL, three rules save most of the trouble.</strong>
(1) Build in WSL, run QEMU on Windows: WSL's Ubuntu 22.04 has QEMU 6.2, too old for the sound card.
(2) Run every <code>ssh</code> and <code>scp</code> to the VM from <strong>Git Bash</strong> on Windows, not from WSL (WSL cannot reach Windows' 127.0.0.1 unless you set <code>networkingMode=mirrored</code>) and not from PowerShell (Windows' own OpenSSH 9.5 fails with "Corrupted MAC on input" unless you add <code>-c aes128-ctr -o MACs=hmac-sha2-256</code>).
(3) Make the key pair once, on Windows, in Git Bash (<code>ssh-keygen -t ed25519</code>), and in WSL pass its public half to <code>mkqnximage</code> as <code>--ssh-ident=/mnt/c/Users/&lt;you&gt;/.ssh/id_ed25519.pub</code>. In Git Bash, the WSL files are under <code>//wsl$/Ubuntu-22.04/home/&lt;you&gt;/</code>.
</aside>

<aside class="positive">
<strong>Only want sound?</strong> The virtio sound driver has its own short codelab: <a href="https://github.com/Midknight56/qnx-virtio-snd">Midknight56/qnx-virtio-snd</a>, folder <code>codelab/</code>. It covers playback, capture and mixing with the driver's test scripts. This codelab goes on to timing, supervision and access control.
</aside>

| The driver's codelab | This codelab |
|---|---|
| Load the driver, play, record, mix | Starts there in one step, then builds an app on it |
| Test scripts | Your own `libasound` program, with the short-transfer and poll lessons from io-snd |
| | `SCHED_FIFO` under CPU load, measured: blocks processed with and without priority |
| | SLM restarts io-snd and the app, with the wrapper io-snd needs |
| | A resource manager that refuses unsafe settings with `EPERM` |
| | A guard over message passing that keeps sound playing through a crash |
| | A recorded and enforced security policy that keeps the processing from the device and the guard |

**Tested:** every step was run on QNX SDP 8.0 with QEMU 11.1 on Windows 11 (build in WSL2 Ubuntu 22.04), and the outputs shown are from that run. A second, fresh run on 10 December 2026 followed the text as a newcomer would, from a new clone, in about 45 minutes; every on-target result matched, and the Windows steps it tripped on are now spelled out above.

---

## Get the code and check QEMU
Duration: 5:00

Open a terminal on your Linux host (or in WSL) and set up the QNX environment. Use this terminal for every host step.

```bash
source ~/qnx800/qnxsdp-env.sh
git clone https://github.com/usv240/openmha-qnx.git ~/openmha-qnx
mkdir -p ~/qnx-audio-lab
```

Check that your QEMU has the virtio sound device:

```bash
qemu-system-x86_64 --version
qemu-system-x86_64 -device help | grep virtio-sound
```

You should see a version of 8.2 or later, and a line that names `virtio-sound-pci`. On Windows, check the Windows QEMU instead, in Git Bash: `"/c/Program Files/qemu/qemu-system-x86_64.exe" -device help | grep virtio-sound`.

<aside class="negative">
<strong>No <code>virtio-sound-pci</code>?</strong> Ubuntu 22.04 ships QEMU 6.2, which is too old. Use Ubuntu 24.04 (QEMU 8.2.2, the version the driver was first tested with), build a newer QEMU, or run QEMU on Windows with <code>host/run-qemu.ps1</code> from the repo (tested with QEMU 11.1).
</aside>

### Why virtio and not an emulated sound chip

QEMU can also emulate Intel HDA and USB audio. Neither works with QNX 8.0 in QEMU (see Troubleshooting). `virtio-sound-pci` is a paravirtual device: there is no codec to emulate, and it belongs to the same virtio family as the network device the guest already uses. The driver for it is [qnx-virtio-snd](https://github.com/Midknight56/qnx-virtio-snd) (Apache-2.0).

---

## Build a QNX 8.0 image and boot it with a sound card
Duration: 8:00

Build a QEMU image with `mkqnximage`:

```bash
mkdir -p ~/qnx-audio-lab/image && cd ~/qnx-audio-lab/image
mkqnximage --type=qemu --arch=x86_64 --noprompt --ssh-ident=$HOME/.ssh/id_ed25519.pub \
  --hostname=qnxaudio --ram=512M --cpu=2 --ip=dhcp --graphics=no --data-size=1024 --force --clean
ls -l output/ifs.bin output/disk-qemu
```

You should see both files. Why these options:

* `--ssh-ident` installs your public key, so you can log in as root over SSH.
* `--cpu=2` gives the guest two CPUs. Step 6 loads both of them.
* `--data-size=1024` makes a 1 GB `/data` partition. The sound stack and your programs go there, so you do not need to rebuild the image when they change.
* `--clean` rebuilds from scratch. Without it, `mkqnximage` can decide there is nothing to do and keep an old image.

<aside class="negative">
Wait until <code>mkqnximage</code> has exited before you copy or use <code>disk-qemu</code>. A copy taken too early gave a 622 MB disk and "Can't mount /data" at boot.
</aside>

Boot the image. `host/run-qemu.sh` in the repo runs QEMU without a window, forwards SSH to port 2222, and adds the sound card. It stays in the foreground, so open a **second terminal** for the next steps.

```bash
cd ~/qnx-audio-lab
~/openmha-qnx/host/run-qemu.sh none ~/qnx-audio-lab/image/output
```

The sound part of the QEMU command line is:

```text
-audiodev none,id=snd0 -device virtio-sound-pci,audiodev=snd0
```

The first argument of `run-qemu.sh` picks the host side of the sound card:

| Backend | What it does | Use it for |
|---|---|---|
| `none` | Plays into nothing and records silence, paced in real time | Every step of this codelab. Its timing is steady, so the counts in step 6 mean something |
| `pa`, `pipewire`, `alsa` | Your speakers and microphone | Hearing the tone and the loopback. Use headphones: speakers next to the microphone can howl |
| `wav` | Writes the guest's playback to `guest-out.wav` (no capture) | Checking the tone in an audio editor |

On Windows, run QEMU from PowerShell instead, in a Windows clone of the repo:

```text
.\host\run-qemu.ps1 -InPlace -Image \\wsl$\Ubuntu-22.04\home\<you>\qnx-audio-lab\image\output -Audio silent
```

It differs from `run-qemu.sh` in four ways:

* It starts QEMU in the background and returns, printing QEMU's pid. You stop the VM with `Stop-Process -Id <pid>` (the pid is also in `host\qemu.pid`); there is no window and no Ctrl+C.
* The serial console log is `host\console.log` in the repo, not `~/qnx-audio-lab/console.log`.
* Use `-Audio silent` for the `none` backend above. `-Audio none` means *no sound card at all*, and io-snd will find nothing.
* Without `-InPlace` it copies the image into the repo's `host\image` first. If PowerShell refuses to run the script, run it once as `powershell -ExecutionPolicy Bypass -File .\host\run-qemu.ps1 ...`.

In the second terminal, log in after about 30 seconds:

```bash
ssh -p 2222 root@127.0.0.1
uname -a
```

You should get a root prompt on the guest, and `uname -a` should start with `QNX qnxaudio 8.0.0`. If SSH is refused, wait a little longer: the serial console log `~/qnx-audio-lab/console.log` (on Windows, `host\console.log`) shows how far the boot has got.

<aside class="positive">
From here on, commands marked <strong>target</strong> run in this SSH session on QNX, and commands marked <strong>host</strong> run in a Linux terminal; on Windows, the <code>ssh</code> and <code>scp</code> ones run in Git Bash.
</aside>

---

## Build the virtio sound driver and start io-snd
Duration: 10:00

### Build the driver (host)

Get the driver at the commit this codelab was tested with, and apply the three fixes from the repo:

```bash
source ~/qnx800/qnxsdp-env.sh
cd ~/qnx-audio-lab
git clone https://github.com/Midknight56/qnx-virtio-snd.git
cd qnx-virtio-snd
git checkout 109716e022f6fabc489b217b2614a41dc83ae62b
git -c user.name=lab -c user.email=lab@localhost am ~/openmha-qnx/patches/qnx-virtio-snd/*.patch
```

You should see no errors, and `git log --oneline -4` should show the three patches on top of `109716e`. What they fix:

* **0001**: QEMU 11.1 reports a nonzero `latency_bytes` for every played period. The driver treated that as an error, so playback stalled. The patch judges a period by its status only.
* **0002**: the driver's threads inherited priority 10 from io-snd, so any CPU load above priority 10 stopped the sound, however high the application ran. The patch creates them with io-snd's `ado_thread_create()` at io-snd's configured priorities: 25 for data threads and 50 for the interrupt thread. Step 6 depends on this.
* **0003**: lets the driver find the sound card without PCI, on QEMU's ARM `virt` board. This codelab runs on x86_64 with PCI, where it changes nothing.

Build the driver (a DLL that io-snd loads) and its status tool:

```bash
cc="qcc -Vgcc_ntox86_64 -std=gnu11 -Wall -Wextra -Werror -Isrc/core -Isrc/qnx"
$cc -fPIC -shared src/core/*.c src/qnx/*.c -lhypS -lpci -o sndrv-ctrl-virtio_snd.so
$cc tools/vsnd-info.c -o vsnd-info
ls -l sndrv-ctrl-virtio_snd.so vsnd-info
```

### Stage the sound stack and the codelab programs (host)

The image has no io-snd, `libasound` or SLM, so you copy them from your SDP to `/data`. The script `codelab/src/build.sh` does that and also builds the programs for the next steps. It uses the driver tree you just patched (`~/qnx-audio-lab/qnx-virtio-snd`):

```bash
~/openmha-qnx/codelab/src/build.sh
```

You should see the list of `~/qnx-audio-lab/out`:

| File | What it is |
|---|---|
| `qnx-snd.tar` | io-snd, `libasound.so.5`, `aplay`/`arecord`, the mixer DLLs, the driver, `vsnd-info` and the driver's config |
| `slm-pkg.tar` | `slm`, `slmctl` and the two libraries SLM needs (step 7) |
| `snd-start.sh` | Unpacks `qnx-snd.tar` to `/data/snd` and starts io-snd with the mixer off |
| `tone`, `loopback`, `toned`, `guard`, `proc`, `hog` | Programs for steps 5 to 9 |
| `io-snd-run.sh`, `loopback-run.sh`, `slm-audio.xml`, `hog.sh` | Scripts for steps 6 and 7 |

Copy them to the guest:

```bash
scp -O -P 2222 ~/qnx-audio-lab/out/* root@127.0.0.1:/data/
```

`-O` uses the classic scp protocol; this project's helper scripts use it with the QNX image.

<aside class="positive">
<strong>QEMU on Windows?</strong> Run the same <code>scp</code> in Git Bash, from the WSL copy of <code>out</code>: <code>scp -O -P 2222 //wsl$/Ubuntu-22.04/home/&lt;you&gt;/qnx-audio-lab/out/* root@127.0.0.1:/data/</code>. Copied this way the programs lose their execute bit; <code>snd-start.sh</code>, the next command, puts it back.
</aside>

### Start io-snd with the software mixer off (target)

```sh
mkdir -p /data/snd
sh /data/snd-start.sh
```

You should see the contents of `/dev/snd` on one line. It must include `pcmC0D0p` (playback) and `pcmC0D1c` (capture).

`snd-start.sh` starts `io-snd -c /data/snd/vsnd/run.conf`. That file is the driver's `io_snd_virtio.conf` with two lines changed:

```ini
[global]
pool_name=below4G
pool_size=500

[ctrl]
name=virtio_snd
disable_sw_mixer=1
sw_mixer_ms=16
```

**Why the software mixer is off.** The io-snd software mixer lets several programs play at once. Under QEMU's emulated timing it cost this project dropouts: with 10 ms mixer periods and 10 ms blocks, only 964 of 2000 expected blocks got through in 20 s, with 270 restarts. Once, io-snd itself aborted inside the mixer while it handled a client's underrun. With the mixer off, a program opens the device directly. There is one less buffer in the path and no mixer drain path. The price: only one program can play, and one can record, at a time.

**Why 16 ms.** Blocks of 768 frames at 48 kHz (16 ms) matched io-snd's period and ran without restarts. Blocks of 480 frames (10 ms) were not reliable under emulation.

Now set up your shell so the staged tools and libraries are found, and look at the device:

```sh
export LD_LIBRARY_PATH=/data/snd/lib:/data/snd/dll:$LD_LIBRARY_PATH PATH=/data/snd/bin:/data/snd/vsnd:$PATH
pidin -p io-snd
vsnd-info
```

You should see io-snd running, and lines from `vsnd-info` like these (from a run of this codelab with
the mixer off; no client yet, so the counters are zero):

```text
vsnd-info 0.1 playback device=0 channels=1..2 rates=8000..192000 rate_mask=0x1fef format_mask=0x404 clients=0 slots=1
vsnd-info 0.1 counters submitted=0 returned_ok=0 returned_error=0 dma_interrupts=0 prepares=0 bytes_submitted=0 device_rate=0 period_bytes=0 period_frames=0 buffer_frames=0
```

It shows what the virtio device offers: mono or stereo, 8 to 192 kHz. Run `export` again in every new SSH session.

---

## Play a tone and loop back audio with libasound
Duration: 8:00

QNX 8.0's `libasound` offers the ALSA PCM API (`alsa/asoundlib.h`): `snd_pcm_open`, `snd_pcm_hw_params_*`, `snd_pcm_writei`, `snd_pcm_readi`. openMHA's ALSA plugin builds against it unchanged. The programs in this codelab use the same calls and the same settings as that plugin. They share one header, [`codelab/src/labpcm.h`](https://github.com/usv240/openmha-qnx/blob/main/codelab/src/labpcm.h).

### Open the device

```c
snd_pcm_open(&pcm, "default", SND_PCM_STREAM_PLAYBACK, 0);
snd_pcm_hw_params_malloc(&hw);
snd_pcm_hw_params_any(pcm, hw);
snd_pcm_hw_params_set_channels(pcm, hw, 2);
snd_pcm_hw_params_set_rate(pcm, hw, 48000, 0);
snd_pcm_hw_params_set_period_size(pcm, hw, 768, 0);    /* 16 ms, io-snd's period */
snd_pcm_hw_params_set_format(pcm, hw, SND_PCM_FORMAT_S16_LE);
snd_pcm_hw_params_set_access(pcm, hw, SND_PCM_ACCESS_RW_INTERLEAVED);
snd_pcm_hw_params_set_periods_min(pcm, hw, &periods, &dir);   /* periods = 2 */
snd_pcm_hw_params_set_periods_first(pcm, hw, &periods, &dir);
snd_pcm_hw_params(pcm, hw);
snd_pcm_nonblock(pcm, 1);
```

(`labpcm.h` checks every return value.)

### Move one block, the way that worked on io-snd

```c
/* buf: one block of interleaved 16-bit frames; done: frames moved so far */
while (done < LAB_PERIOD) {
    int16_t *p = buf + LAB_CHANNELS * done;   /* resume after the frames already moved */
    n = capture ? snd_pcm_readi(pcm, p, LAB_PERIOD - done) : snd_pcm_writei(pcm, p, LAB_PERIOD - done);
    if (n == -EAGAIN || n == 0) { /* wait for the device, at most 1 s per block */ ... continue; }
    if (n == -EINTR) continue;
    if (n < 0) return (int)n;      /* -EPIPE = underrun or overrun */
    done += n;                     /* a short transfer is not an error: move the rest */
}
```

Three lessons from running openMHA on io-snd are built into this loop:

1. **io-snd can move fewer frames than you ask for**, because it works in its own period size. That is not an underrun. Only `-EPIPE` is. Finish the block in a loop.
2. **Wait for the device, do not retry at once.** A `SCHED_FIFO` thread that retries in a tight loop starves every lower priority. In this project that included `sshd`, and the VM stopped answering. `snd_pcm_wait()` blocks until the device is ready.
3. **Bound every wait.** With a blocking PCM, after repeated underruns the audio thread once stayed blocked on io-snd for good. A non-blocking PCM and a 1 s limit per block turn a stuck device into a restart instead of a hung thread.

### Play a tone (target)

`tone.c` fills each 768-frame block with a sine wave and writes it with the loop above. It is in `/data` already; to rebuild it after a change, run this on the host and copy it again:

```bash
cd ~/openmha-qnx/codelab/src
qcc -Vgcc_ntox86_64 -Wall -Wextra -Werror -o ~/qnx-audio-lab/out/tone tone.c -lasound -lm
```

Play 3 seconds at -20 dBFS, 1000 Hz:

```sh
/data/tone 3 -20 1000
vsnd-info
```

You should see:

```text
tone: played 187 of 187 blocks (2.99 s) at -20.0 dBFS, 1000 Hz; underruns 0
```

`vsnd-info` now has a second line, `vsnd-info 0.1 counters ...`. Its `bytes_submitted` value is the amount of audio the driver has handed to QEMU. Run `vsnd-info` again after another `tone` and it grows. If you booted QEMU with `pa` or `dsound`, you hear the tone.

### Loop capture back to playback (target)

`loopback.c` reads a block from the capture device and writes it to the playback device, for a given number of seconds. It counts the blocks that went through and compares that with the blocks the clock says should have passed:

```sh
/data/loopback 10
```

You should see two lines:

```text
loopback: pid 29491221, SCHED_RR priority 10, 768-frame blocks
loopback: 10.0 s, blocks processed 623 of 625 expected, audio lost about 32 ms, restarts 0 (capture overruns 0, playback underruns 0)
```

The pid and the exact counts differ. With the `none` backend, the capture device records silence, so you hear nothing; the counts are what matter. With `pa` or `dsound`, you hear your microphone.

<aside class="negative">
With the software mixer off, only one program may play at a time. Do not run <code>tone</code> while <code>loopback</code> runs: the second program cannot open the device.
</aside>

---

## Keep audio running under CPU load with SCHED_FIFO
Duration: 7:00

On QNX, the thread with the highest priority that is ready to run gets the CPU. A program started from the shell runs at priority 10. If something at a higher priority uses all CPUs, your audio thread does not run, and the sound stops.

`loopback` takes a second argument: a `SCHED_FIFO` priority for its audio thread.

```c
struct sched_param sp = { .sched_priority = prio };
int err = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);   /* returns an error number, not -1 */
```

To load the CPUs, the repo's `hog` program spins for a given time and then exits on its own. `hog.sh <count> <priority> <seconds>` starts `<count>` hogs at a QNX priority with `on -p <priority>r` (round-robin). The guest has 2 CPUs, so 2 hogs at priority 20 take all of them.

<aside class="negative">
<strong>Your SSH session will freeze for about 25 seconds.</strong> <code>sshd</code> runs at priority 10, below the hogs. The hogs stop by themselves and the session comes back. Type each block as one paste, then wait.
</aside>

### Run 1: default priority (target)

```sh
/data/loopback 30 > /tmp/lb-default.txt &
sleep 2; sh /data/hog.sh 2 20 25; wait; cat /tmp/lb-default.txt
```

### Run 2: SCHED_FIFO 50 (target)

```sh
/data/loopback 30 50 > /tmp/lb-fifo.txt &
sleep 2; sh /data/hog.sh 2 20 25; wait; cat /tmp/lb-fifo.txt
```

In 30 s, 1875 blocks are expected. A run of this codelab on QNX 8.0 in QEMU 11.1 gave:

| Run | Audio thread | Blocks processed of 1875 | Audio lost |
|---|---|---|---|
| 1 | priority 10 (default) | 310 | about 25 s: nothing while the hogs ran |
| 2 | `SCHED_FIFO` 50 | 1870 | about 80 ms |

```text
loopback: 30.0 s, blocks processed 310 of 1875 expected, audio lost about 25040 ms, restarts 1 (capture overruns 0, playback underruns 1)
loopback: 30.0 s, blocks processed 1870 of 1875 expected, audio lost about 80 ms, restarts 0 (capture overruns 0, playback underruns 0)
```

![Blocks processed in 30 s under two priority-20 hogs: 310 of 1875 at the default priority, 1870 of 1875 at SCHED_FIFO 50](sched-fifo.png)

**Checkpoint:** your `SCHED_FIFO` run processes nearly all expected blocks, and the default-priority run loses most of the 25 s the hogs ran.

For comparison, openMHA's audio thread in the same setup (two hogs at priority 20, 60 s windows) processed 274 of 4018 blocks at default priority and 4006 of 4015 at `SCHED_FIFO` 50.

**Why it works end to end.** The application thread is only one link. The virtio driver's threads must also run above the load. Patch 0002 from step 4 puts them at io-snd's data priority (25) and interrupt priority (50). Before that patch, the same test processed 283 of 1527 blocks even with the application at `SCHED_FIFO` 50. You set these priorities in io-snd's `[global]` section (`data_thread_prio`, `intr_thread_prio`).

---

## Supervise io-snd and your program with SLM
Duration: 7:00

QNX System Launch and Monitor (SLM) starts programs in dependency order from an XML file and acts when one dies. Here it runs io-snd and `loopback`.

### The wrapper io-snd needs

io-snd always daemonizes: the command returns at once and io-snd goes on in the background. SLM would think it had exited. The repo's `io-snd-run.sh` stays in the foreground for SLM instead:

```sh
trap 'slay -f io-snd 2>/dev/null; exit 0' TERM INT   # SLM stops the component: stop io-snd too
/data/snd/bin/io-snd -c /data/snd/vsnd/run.conf || exit 1
waitfor $DEV 10 >/dev/null 2>&1 || { echo "io-snd-run: $DEV did not appear"; slay -f io-snd; exit 1; }
while [ -e $DEV ]; do      # DEV=/dev/snd/pcmC0D1c
    sleep 0.2
done
exit 1                     # io-snd has died: SLM restarts this component
```

When io-snd dies, its `/dev/snd` entries disappear, the wrapper exits and SLM restarts it. When SLM stops the component, the wrapper's `trap` stops io-snd.

### The SLM configuration

`/data/slm-audio.xml` (from `codelab/src/slm-audio.xml`):

```xml
<SLM:component name="io-snd">
  <SLM:command>/bin/sh</SLM:command>
  <SLM:args>/data/io-snd-run.sh</SLM:args>
  <SLM:waitfor wait="pathname" polltime="100:10000">/dev/snd/pcmC0D1c</SLM:waitfor>
  <SLM:repair backoff="0">restart</SLM:repair>
</SLM:component>

<SLM:component name="loopback">
  <SLM:command>/bin/sh</SLM:command>
  <SLM:args>/data/loopback-run.sh</SLM:args>
  <SLM:depend state="session">io-snd</SLM:depend>
  <SLM:repair backoff="0">restart</SLM:repair>
</SLM:component>
```

(The file also sends each component's output to `/tmp/io-snd.log` and `/tmp/loopback.log`.)

* `waitfor wait="pathname"`: io-snd counts as started only when the capture device exists, so `loopback` never starts too early.
* `depend state="session"`: when io-snd restarts, SLM stops and restarts `loopback` too. Its PCM handles died with the old io-snd.
* `backoff="0"`: restart at once. SLM's back-off grows with each restart; in this project every restart in a minute took about 1 s longer than the one before.
* `loopback-run.sh` sets `LD_LIBRARY_PATH` and then `exec`s `/data/loopback 0 50` (run until killed, `SCHED_FIFO` 50), so SLM watches the `loopback` process itself.

### Start SLM (target)

Stop the io-snd from step 4 (SLM starts its own), unpack SLM and start it:

```sh
slay -f io-snd
mkdir -p /data/slm && cd /data/slm && tar xf /data/slm-pkg.tar && cd /
export LD_LIBRARY_PATH=/data/slm/lib:$LD_LIBRARY_PATH
/data/slm/slm -V -v -R 10/min /data/slm-audio.xml </dev/null >/tmp/slm.log 2>&1 &
sleep 15; cat /tmp/io-snd.log /tmp/loopback.log
```

You should see `io-snd-run: io-snd up (...)` and then the loopback lines: a start line with `SCHED_FIFO priority 50`, and every 10 s a line like `loopback: 10 s, blocks 624 of 625, restarts 0`.

`-R 10/min` lets SLM restart a component up to 10 times a minute. With the default limit (2 a minute), SLM gave up on a component during this project's repeated fault tests.

### Kill things (target)

Kill `loopback` and see a new one start:

```sh
slay -s KILL loopback; sleep 3; grep pid /tmp/loopback.log
```

You should see two start lines with different pids.

Crash io-snd and see SLM bring back io-snd and then `loopback`:

```sh
slay -s ABRT io-snd; sleep 8; tail -4 /tmp/io-snd.log; grep pid /tmp/loopback.log
vsnd-info | tail -1; sleep 2; vsnd-info | tail -1
```

You should see `io-snd-run: /dev/snd/pcmC0D1c is gone, io-snd has died`, then `io-snd-run: io-snd up (...)`, a third `loopback` pid, and a `bytes_submitted` value that grows between the two `vsnd-info` lines: audio flows again. SLM restarts the program, but the restart is silence. Step 9 removes that silence for crashes of the processing.

Stop everything before the next step:

```sh
slay -f slm loopback io-snd
```

`slay` returns 1 when one of the names it was given has no process left, so a nonzero status here is normal.

---

## Guard a setting with a resource manager
Duration: 10:00

A QNX resource manager is a process that owns a path name. When another program opens, reads or writes that path, the kernel delivers each call as a message to the resource manager. `open`, `close`, permissions and `stat` come from the `iofunc_*` defaults; you write only the handlers you need.

`toned.c` plays a 1 kHz tone from a `SCHED_FIFO` 50 thread. Its main thread is a resource manager for `/dev/tone`. The level is in dB with 100 = digital full scale. Anyone may write a new level, and the resource manager refuses any level above a limit.

### Register the path

```c
iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
io_funcs.read = io_read;
io_funcs.write = io_write;
iofunc_attr_init(&attr, S_IFNAM | 0666, NULL, NULL);     /* anyone may try; the rule decides */
resmgr_attach(dpp, NULL, "/dev/tone", _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &attr);
```

Then the main thread loops on `dispatch_block()` and `dispatch_handler()`.

### Check every write

```c
static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_write_verify(ctp, msg, ocb, NULL);   /* opened for writing? */
    if (status != EOK)
        return status;
    ...
    /* The data follows the message header; it may not all have arrived with the header. */
    if (resmgr_msgread(ctp, text, nbytes, sizeof msg->i) != (ssize_t)nbytes)
        return EFAULT;
    text[nbytes] = '\0';
    int value;
    if (parse_level(text, &value) != 0)
        return EINVAL;          /* not a plain whole number */
    if (value > limit)
        return EPERM;           /* above the limit: refused, nothing changes */
    atomic_store(&level, value);
    _IO_SET_WRITE_NBYTES(ctp, (long)nbytes);
    return EOK;
}
```

`resmgr_msgread()` copies the client's data from the offset after the header. Do not read it from the received message buffer directly: a large write may not fit in it. Returning an `errno` value from the handler makes the client's `write()` fail with that error.

### Try it (target)

```sh
sh /data/snd-start.sh
export LD_LIBRARY_PATH=/data/snd/lib:$LD_LIBRARY_PATH
/data/toned 85 > /tmp/toned.log 2>&1 &
sleep 2; cat /tmp/toned.log; ls -l /dev/tone; cat /dev/tone
```

You should see `toned: /dev/tone ready, level 60, limit 85`, the path `/dev/tone` and `level 60 (limit 85)`.

```sh
echo 70 > /dev/tone; echo "status $?"; cat /dev/tone
echo 95 > /dev/tone; echo "status $?"; cat /dev/tone
echo 7e1 > /dev/tone; echo "status $?"; cat /dev/tone
```

You should see:

* `70`: `status 0` and `level 70 (limit 85)`.
* `95`: `status 1` (the write failed with `EPERM`), and the level is still 70. `/tmp/toned.log` has `toned: refused level 95 (limit 85)`.
* `7e1`: `status 1` (`EINVAL`: not a plain number), and the level is still 70.

From a run on QNX 8.0:

```text
toned: /dev/tone ready, level 60, limit 85
nrw-rw-rw-  1 root root 0 2026-12-09 15:05 /dev/tone
level 60 (limit 85)
status 0
level 70 (limit 85)
status 1
level 70 (limit 85)
status 1
level 70 (limit 85)
```

The `n` at the start of the `ls -l` line means a named special file: a path that a resource manager has
registered with the process manager, not a file on any disk.

Stop it with `slay toned` (its exit status of 1 is normal).

### Lesson 1: check the form the consumer will use, not the raw text

`toned` has one parser, `parse_level()`. The number it returns is both the one that is checked and the one that is used. It accepts only blanks and 1 to 3 decimal digits, so `7e1`, `0x46` or `+70` cannot be read one way by the check and another way by the program.

This project learned that the hard way. The first `/dev/mha` checked openMHA settings by comparing text. But openMHA's parser rewrites a line before it acts on it: it trims white space around `.`, `=` and `?`, and it expands `$[name]` substitutions. So this got past the check and moved the hearing-aid output ceiling:

```text
echo "mha?addsubst:C calib_out" > /dev/mha                  # accepted (a query)
echo 'mha.$[C].softclip.hardlimit=0.9' > /dev/mha            # accepted: no denied prefix matches
```

The fix in [`mha-resmgr/policy.c`](https://github.com/usv240/openmha-qnx/blob/main/mha-resmgr/policy.c): put each line into the canonical form openMHA's parser will see, refuse anything it cannot put in that form (`$`, control characters, unknown commands), check the canonical form, and send **the canonical form**, not the text the client wrote.

### Lesson 2: the resource manager must be the only way in

A rule at `/dev/tone` only helps if nothing can change the level another way. In `toned` the level lives inside the same process, and `/dev/tone` is its only interface. openMHA is a separate process with its own TCP control port, so the repo closes that door too: openMHA listens on 127.0.0.1 only, and it answers only connections that first send a control token. The token is in a file only root can read, and the resource manager is the one client that reads it. If your back end is a separate process, give it a token like this, or the resource manager can simply be bypassed.

---

## Sound through a crash: a guard process over message passing
Duration: 10:00

SLM restarts a crashed audio program, but the restart takes time, and in step 7 that time is silence. For a hearing aid a second of silence is the failure that matters most. A process cannot avoid crashing, but you can make sure its crash does not reach the speaker.

Split the program in two:

```text
                       ◄─ MsgSend(output of block n)
io-snd ◄─► guard (SCHED_FIFO 53)                        proc (SCHED_FIFO 50): the processing
  owns the device         MsgReply(input of block n+1) ─►  owns no device
```

`guard.c` owns the sound device and is small enough to read in a few minutes. `proc.c` is the "processing", a stand-in for a real algorithm: it lowers the level. Every 16 ms block the guard reads the input, replies to `proc` with it, and waits up to 12 ms for the processed block. If the block came in time, it plays that. If not (`proc` crashed, hung or was late), it plays the input itself. Either way it limits every sample to half of full scale. So a crash in the processing costs processing, never sound.

### One message, a reply as the next input

`labmsg.h` defines the only message: a 16-bit type, a sequence number and one block of samples. `proc` sends its output and stays blocked until the guard replies with the next input, so one `MsgSend()` per block both delivers a result and fetches the next job. The data is copied once each way by the kernel, with no shared memory and no locks:

```c
int coid = name_open("lab-guard", 0);              /* finds /dev/name/local/lab-guard */
while (MsgSend(coid, &b, sizeof b, &b, sizeof b) != -1) {
    for (int i = 0; i < LAB_MSG_SAMPLES; ++i)       /* b now holds the next input block */
        b.pcm[i] = (int16_t)(b.pcm[i] * gain);
}                                                   /* the guard has gone: connect again */
```

### A deadline on MsgReceive

The guard creates its own channel and gives it a name:

```c
int chid = ChannelCreate(_NTO_CHF_FIXED_PRIORITY | _NTO_CHF_UNBLOCK | _NTO_CHF_DISCONNECT);
dispatch_t *dpp = dispatch_create_channel(chid, DISPATCH_FLAG_NOLOCK);
name_attach(dpp, "lab-guard", 0);
```

* `_NTO_CHF_FIXED_PRIORITY`: normally a server thread that receives a message runs at the sender's priority (priority inheritance). Here the sender is the lower-priority `proc`, and the guard must keep its own priority.
* `_NTO_CHF_UNBLOCK`: if `proc` is killed while it waits for a reply, the kernel sends the guard a pulse rather than unblocking `proc` behind its back. The guard answers with `MsgError()`.
* `_NTO_CHF_DISCONNECT`: when `proc` goes away, the guard gets a pulse and stops waiting for it at once.

Waiting with a deadline is one kernel call before `MsgReceive()`:

```c
uint64_t ns = left > 0 ? (uint64_t)(left * 1e9) : 0;          /* time left before the deadline */
TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &ns, NULL);
int rcvid = MsgReceive(chid, &m, sizeof m, NULL);              /* -1 with ETIMEDOUT: too late */
```

`TimerTimeout()` arms a timeout for the next blocking kernel call only. A timeout of 0 means "take only what is already queued": the guard uses it to collect a late answer without waiting for it.

### Try it (target)

`snd-start.sh` starts io-snd, if it is not still running from the previous step:

```sh
sh /data/snd-start.sh
export LD_LIBRARY_PATH=/data/snd/lib:$LD_LIBRARY_PATH
/data/guard > /tmp/guard.log 2>&1 & G=$!
sleep 1; /data/proc > /tmp/proc.log 2>&1 & P=$!
sleep 4; kill -9 $P                                    # the processing crashes
sleep 2; /data/proc >> /tmp/proc.log 2>&1 & P=$!       # ... and is back 2 s later
sleep 3; kill -STOP $P; sleep 1; kill -CONT $P         # the processing hangs for 1 s
sleep 3; kill -9 $G                                    # the guard itself crashes
sleep 2; /data/guard >> /tmp/guard.log 2>&1 & G=$!
sleep 12; cat /tmp/guard.log /tmp/proc.log
```

From a run on QNX 8.0 in QEMU:

```text
guard: pid 26873858, deadline 12 ms of each 16 ms block
guard: block 48: processed audio again after 47 blocks (752 ms) of fallback, none silent
guard: block 298: no answer in time, playing the input itself
guard: block 431: processed audio again after 133 blocks (2128 ms) of fallback, none silent
guard: 617 blocks played: 437 processed, 180 fallback
guard: block 620: no answer in time, playing the input itself
guard: block 685: processed audio again after 65 blocks (1040 ms) of fallback, none silent
guard: pid 26976258, deadline 12 ms of each 16 ms block
guard: 617 blocks played: 617 processed, 0 fallback
proc: pid 26886166 connected to the guard
proc: pid 26910742 connected to the guard
proc: guard gone (No such process) after 382 blocks, reconnecting
proc: pid 26910742 connected to the guard
```

Read it from the top:

* The first 47 blocks are the second before `proc` started: the input played as it was.
* `kill -9` of `proc` at block 298: 2128 ms of fallback, which is the 2 s until it was started again. No block was silent.
* The 1 s `SIGSTOP`: 1040 ms of fallback, and processing resumed by itself after `SIGCONT`.
* The guard's own crash: `proc` saw `MsgSend()` fail, kept its pid, and connected to the new guard, which then played 617 of 617 blocks processed.

![What the guard played in that run, block by block: processed sound, the guard's fallback while proc was missing or hung, and nothing only while the guard itself was down](guard-run.png)

**Checkpoint:** in your `guard.log`, every "processed audio again" line ends with "none silent", and the second guard's count shows all of its blocks processed.

The guard's crash is the one fault that does cost sound, so keep the guard small. Here it is under 190 lines and does nothing but move, check and limit samples.

<aside class="negative">
In this step the guard (53) runs above io-snd's own threads (data 25, interrupt 50, from the driver's configuration). That works here only because the guard blocks on the device every block. The sound path should sit above everything, the guard included: the full chain adds <code>intr_thread_prio=60</code> and <code>data_thread_prio=56</code> to the <code>[global]</code> section of <code>run.conf</code> (see <code>target/hearing-up.sh</code>). io-snd refuses a data priority only one or two below the interrupt priority, so 55 and 54 fail.
</aside>

Stop both with `kill $G $P`.

### In the full chain

`hearing-guard` in [`guard/`](https://github.com/usv240/openmha-qnx/tree/main/guard) is the same design with more care:
* openMHA reaches it through `MHAIOqnxmsg`, a new openMHA sound plugin (patch 0008).
* It serves one client, and only one with the right user id, which it checks with `ConnectClientInfo()`.
* A watchdog looks at a client that holds a block for more than 500 ms, and asks the kernel what its audio thread is doing (`devctl(DCMD_PROC_TIDSTATUS)` on `/proc/<pid>/ctl`): stopped or blocked is hung, and gets `SIGKILL`; ready to run but given little CPU in the next 500 ms is starved by higher-priority work, and is left alone; running without answering is a livelock, and gets `SIGKILL`.
* Its log and status file are written by a second thread at priority 10, so the audio thread never waits for a file.
* SLM starts it in its own session after io-snd, so a restart of the guard does not restart openMHA.

With it, `kill -9` of openMHA costs processing, not sound: the test suite (`target/test-hearing.sh`) checks on every run that bytes kept reaching the speaker while openMHA was down, and `target/recovery-time.sh -t` plays a test tone in place of the microphone and counts the blocks that came out silent.

---

## Confine the processing with a security policy
Duration: 12:00

In step 9 `proc` cannot silence the speaker by crashing. But it runs as root, and root may do anything: open the sound card itself, kill the guard, load another policy. A QNX **security policy** (`secpol`) gives every process a **type**, and in secure mode a process may use only the abilities and connections its type is given, even as root. You do not write the policy from nothing: you record what the system does, read it, and then enforce it.

You need the SDP's "Security - Security Policy - Support" package for this step (`mkqnximage` says so if it is missing).

### Record (host, then target)

Stop the step 9 VM from the host, not with `shutdown` on the target (that reboots the guest, and QEMU keeps port 2222): Ctrl+C in the `run-qemu.sh` terminal, or `Stop-Process -Id <pid>` on Windows. Then build an image that records instead of enforcing:

```bash
mkdir -p ~/qnx-audio-lab/image-dev && cd ~/qnx-audio-lab/image-dev
mkqnximage --type=qemu --arch=x86_64 --noprompt --ssh-ident=$HOME/.ssh/id_ed25519.pub \
  --hostname=qnxaudio --ram=512M --cpu=2 --ip=dhcp --graphics=no --data-size=1024 \
  --secpol=develop --force --clean
~/openmha-qnx/host/run-qemu.sh none ~/qnx-audio-lab/image-dev/output
```

In your second terminal, copy the programs onto the new image's `/data` (it is a new disk; the new VM also has a new host key, so remove the old one first):

```bash
ssh-keygen -R "[127.0.0.1]:2222"
scp -O -P 2222 ~/qnx-audio-lab/out/* root@127.0.0.1:/data/
```

`--secpol=develop` starts `secpolgenerate`, which lets everything happen and writes down who did what, by type. Run the guard and `proc` as in step 9, each under a new type of its own with `on -T`, and `proc` also as its own user, uid 1000 (`qnxuser`), with `on -u`. Then break things as before, so that the recording sees everything the two do (target):

```sh
sh /data/snd-start.sh
export LD_LIBRARY_PATH=/data/snd/lib:$LD_LIBRARY_PATH
on -T lab_guard_t /data/guard > /tmp/guard.log 2>&1 & G=$!
sleep 1; on -T lab_proc_t -u 1000:1000 /data/proc > /tmp/proc.log 2>&1 & P=$!
sleep 4; kill -9 $P
sleep 2; on -T lab_proc_t -u 1000:1000 /data/proc >> /tmp/proc.log 2>&1 & P=$!
sleep 3; kill -STOP $P; sleep 1; kill -CONT $P
sleep 3; kill -9 $G
sleep 2; on -T lab_guard_t /data/guard >> /tmp/guard.log 2>&1 & G=$!
sleep 6; pidin -F "%a %N %U %_" | grep -E " guard | proc "; kill $G $P
```

You should see the two with their users and types, from this project's run:

```text
 1019928 proc                     1000 lab_proc_t
 1064982 guard                       0 lab_guard_t
```

<aside class="negative">
While recording, do <strong>not</strong> try the things you want refused (opening the sound card as <code>lab_proc_t</code>, killing the guard). In develop mode they succeed, and the recording then allows them.
</aside>

### Read what was recorded (host)

The recording is a policy file. Fetch it with `cat` over SSH (`/dev/secpolgenerate/policy` reports a size of 0, so `scp` would copy nothing), and look at your two types:

```bash
ssh -p 2222 root@127.0.0.1 cat /dev/secpolgenerate/policy > ~/qnx-audio-lab/lab-recorded.policy
# on Windows, in Git Bash: ... > //wsl$/Ubuntu-22.04/home/<you>/qnx-audio-lab/lab-recorded.policy
# (not from PowerShell 5.1, whose > writes UTF-16, which secpolcompile does not read)
grep -A9 "Rules for type lab_" ~/qnx-audio-lab/lab-recorded.policy
```

```text
# === Rules for type lab_guard_t ============
allow_attach lab_guard_t {
    /dev/name/local/lab-guard
};
allow lab_guard_t self:ability {
    prot_exec
    map_fixed
    public_channel
    channel_connect:user_root_t
};
--
# === Rules for type lab_proc_t ============
allow lab_proc_t self:ability {
    nonroot
    prot_exec
    map_fixed
    channel_connect:lab_guard_t
};
```

That is the whole design, written down by the OS. The guard may register one name and connect to io-snd (started from root's shell, so its type is `user_root_t`). `proc` may connect to the guard and nothing else: no sound card, no signals, no names.

One thing in the file needs a hand edit. io-snd's rule says `mem_phys:<addresses>`, with a WARNING above it: it recorded the physical addresses of io-snd's DMA buffers in this boot, and they are elsewhere in the next one. Let io-snd map physical memory at any address (it is a driver), then compile the result to check it:

```bash
cd ~/qnx-audio-lab
awk '/WARNING: Process io-snd/ {w=1; next} w && /^ *mem_phys:/ {print "    mem_phys"; w=0; next} {print}' \
    lab-recorded.policy > lab.policy
secpolcompile -o /tmp/lab.bin lab.policy && echo compiled
```

### Enforce (host, then target)

Stop the VM, and build the same image with the policy loaded at boot and enforced:

```bash
mkdir -p ~/qnx-audio-lab/image-secure && cd ~/qnx-audio-lab/image-secure
mkqnximage --type=qemu --arch=x86_64 --noprompt --ssh-ident=$HOME/.ssh/id_ed25519.pub \
  --hostname=qnxaudio --ram=512M --cpu=2 --ip=dhcp --graphics=no --data-size=1024 \
  --secpol=secure --policy=$HOME/qnx-audio-lab/lab.policy --force --clean
~/openmha-qnx/host/run-qemu.sh none ~/qnx-audio-lab/image-secure/output
```

Copy the programs again (`ssh-keygen -R` and `scp` as above), start the guard and `proc` as before, and then try what they should not be able to do (target):

```sh
sh /data/snd-start.sh
export LD_LIBRARY_PATH=/data/snd/lib:$LD_LIBRARY_PATH
on -T lab_guard_t /data/guard > /tmp/guard.log 2>&1 & G=$!
sleep 1; on -T lab_proc_t -u 1000:1000 /data/proc > /tmp/proc.log 2>&1 & P=$!
sleep 4; cat /tmp/proc.log
on -T lab_proc_t -u 1000:1000 /bin/sh -c ": < /dev/snd/pcmC0D0p"   # proc's type opens the sound card
on -T lab_proc_t -u 1000:1000 /bin/sh -c "kill -9 $G"              # proc's type kills the guard
on -T lab_guard_t /bin/sh -c "kill -9 $P"                          # the guard's type kills proc
secpolpush /proc/boot/secpol.bin                                   # root loads another policy
pidin -F "%a %N %U %_" | grep -E " guard | proc "
```

From this project's run:

```text
proc: pid 872471 connected to the guard
/bin/sh: cannot open /dev/snd/pcmC0D0p: Operation not permitted
/bin/sh: kill: 856085: Operation not permitted
/bin/sh: kill: 872471: Operation not permitted
secpolpush: failed to push policy: Operation not permitted
  856085 guard                       0 lab_guard_t
  872471 proc                     1000 lab_proc_t
```

**Checkpoint:** `proc` connected to the guard and sound plays as in step 9, all four attempts end in `Operation not permitted`, and both processes are still running.

<aside class="positive">
<strong>Why <code>proc</code> also runs as its own user.</strong> A type limits abilities and connections; a signal between two processes of the same user needs no ability. In a first run of this step both ran as root, and <code>kill -9</code> of the guard from <code>lab_proc_t</code> succeeded under the enforced policy. Types and users work together: here the type decides what <code>proc</code> may reach, and the user decides whom it may signal.
</aside>

### In the full chain

[`target/secpol/hearing.policy`](https://github.com/usv240/openmha-qnx/blob/main/target/secpol/hearing.policy) is the same procedure for the whole hearing aid. SLM starts each service under its type with `<SLM:type>` in `slm-hearing.xml` (SLM requires a type for every component once a policy is loaded, and ignores the tag without one). openMHA's type, `mha_t`, has no connection to io-snd and no signals, whatever its uid; the guard's type may send only signal 9; and the web panel and the scene classifier may reach only `/dev/mha`. The project's test suite passes all of its checks under it.

---

## Where to go next
Duration: 2:00

You now have every QNX piece of the openmha-qnx hearing-aid chain in small form:

| In this codelab | In the full chain |
|---|---|
| `tone`, `loopback` with `labpcm.h` | `hearing-guard`'s own libasound loop, which owns the sound card (without the guard, openMHA's `MHAIOalsa` plugin, patches 0003 to 0005) |
| `SCHED_FIFO` 50 audio thread | `io.priority = 50` in `target/hearing-live.cfg` |
| `slm-audio.xml` | `target/slm-hearing.xml`: io-snd, the guard, both openMHAs, `/dev/mha`, the classifier and the panel; only io-snd and the guard restart together |
| `toned` and `/dev/tone` | `mha-resmgr` and `/dev/mha`: limit rules, read-only by default, kept settings, control token |
| `guard` and `proc` | `hearing-guard` and openMHA's `MHAIOqnxmsg` plugin (patch 0008): deadline, fallback, ceiling, watchdog |
| `lab.policy` with `lab_guard_t` and `lab_proc_t` | `target/secpol/hearing.policy`: a type for each of the six services, set by SLM |

To build and run the whole chain (it builds openMHA, so it takes longer: 6 to 8 minutes with 4 compiler jobs), first stop the codelab's VM from the host (Ctrl+C where `run-qemu.sh` runs, or `Stop-Process -Id <pid>` on Windows; `shutdown` on the target only reboots it): both VMs forward host port 2222 for SSH, so the second one cannot start while the first runs.

```bash
source ~/qnx800/qnxsdp-env.sh
cd ~/openmha-qnx
scripts/build-all.sh ~/.ssh/id_ed25519.pub
host/run-qemu.sh none
```

Then connect again with `ssh -p 2222 root@127.0.0.1` (the new VM has a new host key; remove the old one with `ssh-keygen -R "[127.0.0.1]:2222"` if ssh refuses).

Then on the target:

```sh
cat /dev/mha                                           # status and rules
echo "mha.mhachain.volume.gains=[-15 -15]" > /dev/mha  # allowed
echo "mha.mhachain.volume.gains=[6 6]" > /dev/mha      # refused: volume is capped at 0 dB
sh /data/test-hearing.sh                               # rules and SLM recovery checks
```

Read [docs/engineering-log.md](https://github.com/usv240/openmha-qnx/blob/main/docs/engineering-log.md) for the measurements behind each choice.

<aside class="negative">
openmha-qnx is a software port and a demonstration. It is not a medical device, and it has not been fitted or validated for anyone's hearing.
</aside>

To stop QEMU, press `Ctrl+C` in the terminal where `run-qemu.sh` runs (on Windows, `Stop-Process -Id <pid>` with the pid `run-qemu.ps1` printed).

---

## Troubleshooting
Duration: 3:00

These are real dead ends from this project.

| Symptom | Cause and fix |
|---|---|
| QEMU does not know the device `virtio-sound-pci` | QEMU older than 8.2 (Ubuntu 22.04 ships 6.2). Use QEMU 8.2 or later |
| QEMU `intel-hda` gives no sound card | It is not in the QNX HDA driver's device list. `ich9-intel-hda` with `msi=off` is, but the controller then needs a reset-timing shim and the QNX HDA mixer rejects QEMU's codec ID `0x1af40022`. Use `virtio-sound-pci` |
| QEMU `usb-audio` never appears | On UHCI or xHCI it never finished enumerating under `io-usb-otg`. Use `virtio-sound-pci` |
| QEMU with WHPX acceleration on Windows does not boot QNX 8.0 | Seen as LAPIC timer errors and "Unexpected VP exit code 4". Use TCG: `-accel tcg,thread=multi,tb-size=256` (`tb-size` caps the translation cache's memory) |
| `mkqnximage` builds nothing new | Add `--clean` (and `--force`) so it rebuilds |
| "Can't mount /data" at boot, or a 622 MB disk | `disk-qemu` was copied while `mkqnximage` was still running. Copy it only after it exits |
| Playback stalls after the first periods, or `EIO` on QEMU 11 | Driver without patch 0001 (`latency_bytes`). Apply `patches/qnx-virtio-snd` |
| Sound stops under any CPU load, even with `SCHED_FIFO` | Driver without patch 0002: its threads run at priority 10 |
| Many restarts or dropouts | Run io-snd with `disable_sw_mixer=1`, and use 768-frame (16 ms) blocks. 480-frame blocks and 10 ms mixer periods were not reliable under emulation |
| io-snd aborts (SIGABRT) while a client underruns | Seen once in the software mixer's drain path. Another reason to run with the mixer off |
| Every read or write counts as an xrun | io-snd moved fewer frames than asked. That is a partial transfer: finish the block in a loop; only `-EPIPE` is an xrun |
| The VM stops answering while audio runs | A `SCHED_FIFO` thread is retrying a transfer that moves 0 frames. Wait with `snd_pcm_wait()` instead |
| The audio thread hangs for good after underruns | Blocking PCM stuck on io-snd. Use a non-blocking PCM and bound each wait (1 s per block here) |
| `cannot open default for playback` | Another program has the device; with the mixer off there is one player and one recorder. Or io-snd is not running: `pidin -p io-snd` |
| `unknown type name 'shm_handle_t'` when you compile | QNX's `alsa/asound_qnx.h` needs `_QNX_SOURCE` with a strict standard such as `-std=c11` or `-std=c++17`. Add `-D_QNX_SOURCE`, or use `-std=gnu11` |
| SLM says io-snd exited at once | io-snd daemonizes. Run it through a foreground wrapper such as `io-snd-run.sh` |
| SLM stops restarting a component | Its restart limit (2 a minute by default) was reached. Use `slm -R 10/min` |
| Each restart is slower than the one before | SLM's back-off grows. Use `<SLM:repair backoff="0">` |
| Scripts fail with `not found` or odd errors on the target | Windows line endings. `build.sh` strips them; for other files run `sed -i 's/\r$//' file` |
| The SSH session freezes during step 6 | Expected: `sshd` runs at priority 10, below the hogs. It comes back when they stop |
| About 1-3% of blocks lost with real host audio (`dsound`) | Host audio timing under emulation. Use the `none` backend for measurements |
| Howling | Speakers next to the microphone. Use headphones |
| Under the enforced policy io-snd fails with "Failed to map shared dma memory pool" | The recorded `mem_phys:<addresses>` rule for io-snd: its DMA buffers move between boots. Replace it with `mem_phys` (the `awk` line in step 10) and rebuild the image |
| `on -T` says `Operation not permitted` on the secure image | The recording never saw root's shell switch to that type. Start the program that way once on the develop image, record again |
| `ssh` or `scp` from PowerShell fails with "Corrupted MAC on input" | Windows' OpenSSH 9.5 with QEMU's user networking. Use Git Bash's `ssh`, or add `-c aes128-ctr -o MACs=hmac-sha2-256` |
| `/data/tone: cannot execute - Permission denied` | The copy dropped the execute bit (scp from Windows over `\\wsl$`). Run `sh /data/snd-start.sh`, which restores it, or `chmod 755 /data/tone` |
| SSH is refused and the console says the host key is invalid | An `mkqnximage` run that failed left empty host keys in `image/local`, and later runs reuse them, even with `--clean`. Delete the image folder and build again |
| `run-qemu.ps1` prints a pid but SSH never answers | QEMU exited at once; the script now says so and shows QEMU's error. Check that `-Image` holds `ifs.bin` and `disk-qemu`, and that no other VM holds port 2222 |
