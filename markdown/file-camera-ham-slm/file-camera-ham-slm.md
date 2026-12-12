id: file-camera-ham-slm
title: Play a recorded video as a QNX camera, and let HAM and SLM restart a stalled reader
summary: Serve a video file through the Sensor Framework as camera unit 2, read it with libcamapi frame pulses under a kernel timeout, then let HAM kill a hung reader and SLM start the next one.
categories: Camera & Sensors, Getting Started
tags: intermediate
platforms: QEMU
published: 2026-12-11
featured: false
status: published
authors: BedWatch
feedback_link: https://github.com/qnx/codelabs/issues


# Play a recorded video as a QNX camera, and let HAM and SLM restart a stalled reader

## Welcome
Duration: 2:00

A camera program is hard to test when you have no camera, and harder still to test when it hangs. In this codelab you
turn any recorded video into a camera that QNX's Camera Library (libcamapi) reads exactly like a real one, then you
make the reader fail on purpose and watch QNX recover it.

You will build `camwatch`, a reader of about 160 lines of C, and run it on the QNX 8.0 Quick Start Target Image (QSTI)
in QEMU. No camera hardware is needed.

### What you'll build

1. A file camera: the Sensor Framework plays a QuickTime `.mov` as camera unit 2, so `camera_open()` gets the
   clip's frames as if a camera were plugged in.
2. A reader that waits for each frame as a pulse on its own channel, under a `TimerTimeout`, so the kernel wakes it
   with either a frame or `ETIMEDOUT`.
3. HAM (the High Availability Manager) watching the reader's heartbeat and killing it after two missed beats.
4. SLM (the System Launch and Monitor) starting the next reader, which is back on the same camera about a tenth of a
   second later.

### What you'll learn

- How the file camera wants its pixels laid out, and how to prove the bytes arrive unchanged.
- How to use frame pulses and a kernel timeout so a quiet camera is noticed by the reader itself.
- How to split the work: HAM decides a reader is stuck, SLM restarts it.
- Why HAM should run without its priority ability in this setup.

This codelab comes from BedWatch, a bedside fall-alert project for QNX 8.0. `camwatch` is the camera loop of its
bedside process with the pose model taken out.

---

## What you'll need
Duration: 3:00

On your Linux host:

- QNX SDP 8.0 installed (the steps assume `~/qnx800`; source `qnxsdp-env.sh` from wherever yours is). You need it for
  `qcc` and for the `ham` binary and `libham` in `$QNX_TARGET/x86_64`.
- The QNX 8.0 QSTI for QEMU, unpacked. If you haven't done that yet, follow
  [How to setup and run the QSTI on QEMU using Ubuntu](https://qnx.github.io/codelabs/setup-qsti-qemu-on-ubuntu/)
  first. You'll point `QSTI` at its `qemu/output` directory (the one holding `ifs.bin`, `disk-qemu.vmdk` and `options`).
- QEMU with KVM, `ffmpeg`/`ffprobe`, `python3`, `curl` and `ssh`.

Get the companion files. They live next to this codelab's markdown in the
[qnx/codelabs repository](https://github.com/qnx/codelabs/tree/main/markdown/file-camera-ham-slm):

```bash
git clone --depth 1 https://github.com/qnx/codelabs
cd codelabs/markdown/file-camera-ham-slm
export QSTI=~/qnx800/images/qemu/qemu/output    # change to your unpacked QSTI
```

| File | What it is |
|---|---|
| `camwatch.c` | The reader. |
| `make_mov.sh` | Turns any video into the raw `.mov` the file camera plays. |
| `get_camapi.sh` | Fetches the libcamapi headers and library from QNX's package repository, checking pinned SHA-256 sums. |
| `qsti-vm.sh` | Boots a throwaway QSTI overlay, installs an SSH key, runs commands as `qnxuser` or root, stops the VM. |
| `sensor_codelab.conf`, `camwatch.slm.xml` | The Sensor Framework and SLM configs. |
| `guest/*.sh` | The root-side commands for steps 4 to 11, one file per step. |
| `run_all.sh`, `check_outputs.py` | Run every step and check your logs against this page. |
| `expected-output/` | The logs of our run from a fresh clone, one per step. |

Every command below runs from this folder. `qsti-vm.sh` forwards the guest's SSH to host port 2240 by default; set
`VM_PORT` if that one is taken.

<aside class="positive">
If you're short on time, <code>./run_all.sh</code> does every step for you, writes one log per step to
<code>my-run/</code>, and finishes with <code>check_outputs.py</code>: 30 checks, from "frame 0's first pixel on the guest
equals the host's" to "after a SIGKILL from priority 253 the next reader gets none". Exit status 0 means your run
matches this codelab.
</aside>

---

## Boot a clean Quick Start image
Duration: 4:00

Boot a new qcow2 overlay on the QSTI disk, so nothing from an earlier run is left over, then install a key for
`qnxuser` over the serial console:

```bash
./qsti-vm.sh boot
./qsti-vm.sh key
./qsti-vm.sh ssh 'uname -a; id; waitfor /dev/sensor/camera2 60; ls /dev/sensor; ls /proc/ham'
```

You will see:

```
QNX qnxqemu 8.0.0 2026/06/05-16:26:03EDT x86pc x86_64
uid=1000(qnxuser) gid=1000(qnxuser) groups=1000(qnxuser),27(sudo),2001(abuild),36(screen),521(sensor)
camera1
camera2
ls: /proc/ham: No such file or directory
```

The image already runs the Sensor Framework with two cameras. HAM is not running yet. `qnxuser` is in group 521,
the sensor group, which is all a reader needs to open a camera.

---

## Turn a video into a clip the file camera can play
Duration: 4:00

Any short video works. We use a clip from GMDCSA24 (MIT licence): a person lying in bed, sitting up, then standing.
Download it and check it:

```bash
mkdir -p work
curl -fsSL -o work/bed-source.mp4 \
  "https://raw.githubusercontent.com/ekramalam/GMDCSA24-A-Dataset-for-Human-Fall-Detection-in-Videos/5abac7693229900cf80f722e878fbb119211fc1c/Subject%203/ADL/03.mp4"
echo "f587753621be201cf3a4f00521d99e7869471de47df3d73ec2270efb4bdd0d76  work/bed-source.mp4" | sha256sum -c
```

The file camera plays a QuickTime `.mov` holding raw 32-bit pixels, the same layout as the image's own
`/data/share/sensor/simulator_camera.mov`. `make_mov.sh` scales to 640x360 at 15 fps, writes the bytes as B,G,R,A,
and patches the fourcc to `raw `. (ffmpeg writes `BGRA` there, and the camera service refuses that with
"Failed to create video decode session".)

```bash
./make_mov.sh work/bed-source.mp4 work/bed.mov
ffmpeg -v error -i work/bed.mov -frames:v 1 -c:v copy -f rawvideo -y work/frame0.raw
od -An -tu1 -N4 work/frame0.raw
```

You will see:

```
stream|codec_name=rawvideo|codec_tag_string=raw |width=640|height=360|pix_fmt=argb|nb_frames=149
  19  48  42 255
```

Note the `pix_fmt=argb`. With a `raw ` tag ffprobe assumes A,R,G,B, but the bytes really are B,G,R,A: blue 19,
green 48, red 42, alpha 255. Keep those four numbers; you'll meet them again on the guest. (With your own video the
numbers will differ. That's fine, the check is that host and guest agree.)

<aside class="negative">
Don't write real A,R,G,B. The file camera copies the bytes unchanged into
<code>CAMERA_FRAMETYPE_BGR8888</code> buffers, so a reader would see alpha as blue and red and green swapped.
</aside>

---

## Build the reader
Duration: 4:00

The SDP doesn't ship the Camera Library headers, so fetch them (and `libcamapi.so` to link against) from
[QNX's open-source package repository](https://repo.oss.qnx.com/). The script checks each package against a pinned
SHA-256 before unpacking it:

```bash
./get_camapi.sh work/sysroot
. ~/qnx800/qnxsdp-env.sh
qcc -Vgcc_ntox86_64 -O2 -Wall -Wextra -Iwork/sysroot/usr/include -o work/camwatch camwatch.c \
    -Lwork/sysroot/usr/lib -lcamapi -Bstatic -lham -Bdynamic
ntox86_64-readelf -d work/camwatch | grep NEEDED
```

You will see no warnings, and only libraries the image already has (libham is linked in statically):

```
 0x0000000000000001 (NEEDED)             Shared library: [libcamapi.so.1]
 0x0000000000000001 (NEEDED)             Shared library: [libc.so.6]
 0x0000000000000001 (NEEDED)             Shared library: [libgcc_s.so.1]
```

What the reader does, in the order of `camwatch.c`:

| Call | Why |
|---|---|
| `ham_attach_self("camwatch-hb", 1 s, 1, 2, 0)` | HAM expects a beat every second: one miss is "low", two are "high". |
| `ham_condition(CONDHBEATMISSEDHIGH)` + `ham_action_notify_signal(SIGKILL)` | On "high", HAM kills this pid. HAM starts nothing itself. |
| `camera_open(unit, DREAD\|PREAD\|PWRITE)` | Read-only use. The only setting written is the viewfinder format. |
| `camera_set_vf_property(FORMAT, BGR8888)` | 4 bytes per pixel, B,G,R,A: the clip's own layout, so nothing is converted. |
| `ChannelCreate(_NTO_CHF_PRIVATE)` + `camera_enable_viewfinder_event(READONLY, pulse)` | The camera service says "frame ready" with a pulse on the reader's own channel. |
| `TimerTimeout(_NTO_TIMEOUT_RECEIVE, 1 s)` + `MsgReceivePulse` | The kernel wakes the reader with a frame or `ETIMEDOUT`. A quiet camera is noticed by the reader. |
| `camera_get_viewfinder_buffers` / `camera_return_buffer` | Borrow the frame and hand it straight back. |
| `ham_heartbeat()` once per loop | If the loop stops coming round, the beats stop. |

---

## Copy everything to the guest
Duration: 2:00

```bash
./qsti-vm.sh put work/camwatch work/bed.mov $QNX_TARGET/x86_64/usr/sbin/ham sensor_codelab.conf camwatch.slm.xml
./qsti-vm.sh root < guest/4-install.sh
```

`guest/4-install.sh` runs as root (through `qnxuser`'s sudo on a fresh image). It puts the program, HAM and the
configs in `/data/codelab`, and the clip in `/data/share/sensor`, owned by the sensor user:

```bash
mkdir -p /data/codelab
cd ~qnxuser
mv camwatch ham sensor_codelab.conf camwatch.slm.xml /data/codelab/
mv bed.mov /data/share/sensor/codelab-bed.mov
chown 521:521 /data/share/sensor/codelab-bed.mov
ls -l /data/codelab /data/share/sensor
```

You will see the clip next to the image's own simulator movie:

```
/data/share/sensor:
-rw-r--r--  1 521 sensor 137319733 2026-12-10 23:40 codelab-bed.mov
-rw-r--r--  1 521 sensor  92161088 2026-09-02 20:52 simulator_camera.mov
```

---

## Make the clip camera unit 2
Duration: 3:00

`sensor_codelab.conf` keeps the image's simulator camera as unit 1 and adds:

```
begin SENSOR_UNIT_2
    type = file_camera
    address = /data/share/sensor/codelab-bed.mov
end SENSOR_UNIT_2
```

Only one `sensor` service may run, so `guest/5-sensor.sh` restarts it with the image's own command line (from
`/system/etc/startup/post_startup.sh`) and a different `-c`:

```bash
./qsti-vm.sh root < guest/5-sensor.sh
```

You will see:

```
-rw-rw----  1 521 sensor 0 2026-12-10 23:40 camera1
-rw-rw----  1 521 sensor 0 2026-12-10 23:40 camera2
     pid Arguments
10485779 sensor -U 521:521 -r /data/share/sensor -c /data/codelab/sensor_codelab.conf
```

---

## Read frames as an ordinary user
Duration: 3:00

```bash
./qsti-vm.sh ssh '/data/codelab/camwatch 2 & sleep 3; kill $!'
```

You will see:

```
23:40:09.521 camwatch[10543135] ham_attach_self: No such file or directory (is ham running?)
23:40:09.591 camwatch[10543135] camera unit 2 open, waiting for frame pulses
23:40:09.595 camwatch[10543135] frame 0 640x360 ts=72003257 us px0 B,G,R,A = 19,48,42,255
23:40:10.595 camwatch[10543135] frame 15 640x360 ts=73003257 us px0 B,G,R,A = 50,40,59,255
23:40:11.595 camwatch[10543135] frame 30 640x360 ts=74003257 us px0 B,G,R,A = 48,39,62,255
```

Frame 0's first pixel is `19,48,42,255`, the same as `od` printed on your host, so the camera service passes the
clip's bytes through unchanged. The camera's timestamps step by 1,000,000 µs every 15 frames, which is the clip's
15 fps. And since HAM isn't running yet, the reader says so and carries on without a watchdog.

---

## Start HAM, and let SLM run the reader
Duration: 3:00

```bash
./qsti-vm.sh root < guest/7-ham-slm.sh
```

`guest/7-ham-slm.sh` does two things:

```bash
on -A root,deny,priority /data/codelab/ham </dev/null >/dev/null 2>&1
slm -n /dev/slm-codelab -V /data/codelab/camwatch.slm.xml </dev/null >/data/codelab/slm.out 2>&1 &
```

- `on -A root,deny,priority` starts HAM without the ability to raise its own priority, so its two high-priority
  threads run at 63 instead of 253. A later step shows why that matters.
- A second SLM instance under its own name (`-n`), so the image's own `slm` is left alone. `camwatch.slm.xml` has a
  single component with `<SLM:repair>restart</SLM:repair>`.

You will see HAM's threads at 63 and the reader registered as a HAM entity:

```
/proc/ham is up
     pid tid name               prio
10637347   1 ham                 10r
10637347   2 ham                 10r
10637347   3 ham                 63r
10637347   4 ham                 63r
     pid Arguments
10674214 camwatch 2 1000 /data/codelab/camwatch.log
HAM entities: camwatch-hb
23:40:12.773 camwatch[10674214] ham: camwatch-hb, beat every 1000 ms, SIGKILL after 2 missed
23:40:12.838 camwatch[10674214] camera unit 2 open, waiting for frame pulses
23:40:12.843 camwatch[10674214] frame 0 640x360 ts=75251247 us px0 B,G,R,A = 19,48,42,255
```

The reader appends to its log (the third argument), so one file holds every reader SLM starts.

---

## Stall the reader
Duration: 3:00

```bash
./qsti-vm.sh root < guest/8-stall-reader.sh
```

`guest/8-stall-reader.sh` freezes the reader with `SIGSTOP` and waits. Nothing else is touched. You will see:

```
reader is pid 10674214; SIGSTOP at 23:40:19
     pid Arguments
10821670 camwatch 2 1000 /data/codelab/camwatch.log
Dec 10 23:40:21.276                   slm.10666016                 high*     0  slm: Component 'camwatch' (pid 10674214) terminated by uncaught signal 9
23:40:18.843 camwatch[10674214] frame 90 640x360 ts=81251247 us px0 B,G,R,A = 57,60,12,255
23:40:21.278 camwatch[10821670] ham: camwatch-hb, beat every 1000 ms, SIGKILL after 2 missed
23:40:21.346 camwatch[10821670] camera unit 2 open, waiting for frame pulses
23:40:21.350 camwatch[10821670] frame 0 640x360 ts=83758302 us px0 B,G,R,A = 19,48,42,255
```

Read it as a timeline:

| Time | What happened | Who |
|---|---|---|
| 23:40:18.843 | the last frame from the old reader, then SIGSTOP | you |
| 23:40:21.276 | two beats missed, SIGKILL; SLM logs "terminated by uncaught signal 9" | HAM, SLM |
| 23:40:21.278 | the new reader attaches to HAM | SLM |
| 23:40:21.350 | its first frame from camera unit 2, 74 ms after the kill | libcamapi |

Your times will differ. `check_outputs.py` accepts any first frame within 500 ms of the kill; our runs took 74 to
104 ms.

---

## Stall the camera instead
Duration: 3:00

```bash
./qsti-vm.sh root < guest/9-quiet-camera.sh
```

`guest/9-quiet-camera.sh` stops the sensor service for 3 s and leaves the reader alone. You will see:

```
reader is pid 10821670; sensor service SIGSTOP at 23:40:27
sensor service SIGCONT at 23:40:30
     pid Arguments
10821670 camwatch 2 1000 /data/codelab/camwatch.log
23:40:28.351 camwatch[10821670] no frame within 1000 ms
23:40:29.352 camwatch[10821670] no frame within 1000 ms
23:40:30.353 camwatch[10821670] no frame within 1000 ms
23:40:30.446 camwatch[10821670] frame 105 640x360 ts=91158302 us px0 B,G,R,A = 64,39,53,255
```

Same pid: HAM left the reader alone, because the reader was fine. The kernel timeout woke it once a second, it
reported the quiet camera, and it kept beating. A reader that stops is HAM's to handle; a camera that stops is the
reader's to report.

---

## Why HAM runs without its priority ability
Duration: 4:00

```bash
./qsti-vm.sh root < guest/10-kill-priority.sh
```

`guest/10-kill-priority.sh` stops the codelab's SLM and HAM, then three times over: a fresh sensor service, a reader,
`SIGSTOP`, a `SIGKILL` sent from a shell at a chosen priority (`on -p 10r`, `63r`, `253r`), and a new reader. You
will see:

```
SIGKILL sent at priority 10: the next reader printed 5 frame lines in 4 s
SIGKILL sent at priority 63: the next reader printed 5 frame lines in 4 s
SIGKILL sent at priority 253: the next reader printed 0 frame lines in 4 s
Dec 10 23:41:01.610 sensor_service.11411475 errors_warnings 0 unit 0x2:virtual int32_t IspFile::startPreview(ispc_preview_mode_t, ispc_preview_params_t*, ispc_buffer_list_t*)(387): Failed to define video decode buffers: err = 5
```

A `SIGKILL` sent from priority 253, where a stock HAM's threads run, left the file camera unable to start a
viewfinder for the next reader. The same kill from 10 or 63 did not. We first met this as an SLM restart loop in which
every new reader failed. Starting HAM with `on -A root,deny,priority` keeps its threads at 63, and the restart works.
On a system with a security policy you get the same limit by giving HAM's type the `signal` ability and no
`priority` ability.

---

## Clean up
Duration: 1:00

```bash
./qsti-vm.sh root < guest/11-stop.sh
./qsti-vm.sh stop
```

`guest/11-stop.sh` stops the codelab's SLM instance first (otherwise it would restart the reader), then the reader,
then HAM and its guardian. `./qsti-vm.sh stop` stops QEMU by its pidfile. The overlay in `vm/` is throwaway; the
unpacked QSTI is never written to.

To check your whole run at once:

```bash
./run_all.sh                      # every step again, logs in my-run/, then the checks
python3 check_outputs.py my-run   # or check logs you collected by hand
```

You will see `30 of 30 checks passed` when your run matches this codelab.

---

## Next steps
Duration: 1:00

- To run the reader as a non-root uid, HAM has to create its heartbeat objects group-writable: start it with
  `umask 007` and `-G <group>`.
- After `camera_open()`, `secpol_transition_type()` can move the reader into a type with no filesystem access, so it
  has nowhere to save a frame.
- For more cameras, add `SENSOR_UNIT_3`, `SENSOR_UNIT_4` and so on to `sensor_codelab.conf`, one clip each, and one
  SLM component per unit.
- The Camera Library headers you fetched are in `work/sysroot/usr/include/camera`; `camera_api.h` documents every
  call used here.
