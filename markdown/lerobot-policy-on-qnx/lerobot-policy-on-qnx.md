id: lerobot-policy-on-qnx
title: Run a LeRobot Policy on QNX 8.0 and Keep the Arm Safe When It Is Late or Dies
summary: Export a pretrained Hugging Face LeRobot policy to ONNX, run it on QNX 8.0 with ONNX Runtime's C API, and drive a 50 Hz arm controller that stays safe when the AI is slow or killed
categories: AI & ML, Robotics
tags: intermediate
platforms: QEMU
published: 2026-12-15
featured: false
status: draft
authors: Abraham Paul Jaison
feedback_link: https://github.com/qnx/codelabs/issues

# Run a LeRobot Policy on QNX 8.0 and Keep the Arm Safe When It Is Late or Dies

## Overview
Duration: 3:00

[LeRobot](https://github.com/huggingface/lerobot) is Hugging Face's library of learned robot policies: you record
demonstrations, train a policy, and the policy turns camera images and joint positions into motor commands. Its
Python stack is being packaged for QNX in qnx-ports ([aports#846](https://github.com/qnx-ports/aports/pull/846)),
and its policies can already run on QNX 8.0 today.

In this codelab you take a pretrained LeRobot **ACT** policy that hands a cube from one arm of a simulated ALOHA
robot to the other, run it on a QNX 8.0 QEMU target, and connect it to a 50 Hz controller built from QNX
primitives. One goal: run a learned robot policy on QNX and keep the arm safe when the policy is late, crashes, or
is killed.

**What you will learn:**

* How to export a LeRobot policy to a single ONNX graph that needs no Python on the target
* How to install ONNX Runtime from QNX's package repository onto a `mkqnximage` target and call it from C
* How to build a 50 Hz control loop on a QNX timer pulse, and expose the robot as a resource manager
* How to hand action chunks from the policy to the controller with `MsgSend`, aligned to the tick they were
  observed at
* How to run two policy processes as hot standbys under SLM, using the sender's pid from the kernel's message info

### What you'll need

* A QNX Everywhere licence and QNX SDP 8.0 (patchset 8.0.6) with `mkqnximage`
* An Ubuntu 24.04 host (WSL2 works) with QEMU, KVM and the `virbr0` bridge (see "Setting up QSTI QEMU on Ubuntu"
  or "QSTI QEMU on WSL")
* Python 3.12 on the host, about 3 GB of disk for PyTorch (CPU) and LeRobot
* The companion repository, [lerobot-qnx at v1.0](https://github.com/AbrahamPaulJ/lerobot-qnx/tree/v1.0) (Apache-2.0): every command and code excerpt below comes from it

> **Note:** The robot is simulated (MuJoCo, on the host). The QNX side speaks Dynamixel Protocol 2.0 to two emulated servo
> buses (`armd -B`; carried over TCP here, where a real arm uses a serial line); `armd` without `-B` uses a plain
> UDP link instead. Timings shown are of this codelab's own software, measured in control ticks.

## Set up the host and the QNX target
Duration: 30:00

Clone the companion repository and run its set-up script. It is idempotent (re-running skips finished steps) and
does, in order: host packages (QEMU, KVM, the `virbr0` bridge, a Python venv), PyTorch CPU, LeRobot and gym-aloha
in `~/lerobot-env`, the policy export (the next section explains it), ONNX Runtime for QNX from `repo.oss.qnx.com`,
a QEMU image with `mkqnximage` (4 vCPU, 4 GB), and the build, deploy and on-target tests.

```bash
git clone --branch v1.0 https://github.com/AbrahamPaulJ/lerobot-qnx && cd lerobot-qnx
scripts/setup.sh                              # from a fresh Ubuntu 24.04
scripts/up-slm.sh                             # robot simulator on the host + SLM (armd, camd, 2 x policyd) on QNX
python3 sim/run_episodes.py --episodes 1      # one episode; success is read from armd's own status page
```

Then, on the target, `cat /dev/robot/arm0` shows armd's live status page. Its first lines look like this:

```
lerobot-qnx armd   episode 1   tick 115 (2.30 s)   mode RUN
policy : chunks accepted 4, refused 0, malformed 0; latency 27 ticks (avg 27.0); chunk age 27/100; ensemble 2; producer pid 146042906 (switches 0)
safety : held 0 ticks; rate-clamped 4 joint steps; robot-link timeouts 0; loop overruns 0
```

The manual steps behind the script are in the repository's `docs/SETUP.md`. The rest of this codelab explains
what the script built.

## Export the policy to one ONNX graph
Duration: 5:00

LeRobot normalises inputs and un-normalises outputs in separate Python "processor" steps. To run on QNX without
Python, wrap the model and the normalisation statistics into one module and export that:

```python
class ExportedACT(nn.Module):
    def forward(self, image, state):          # raw camera image in [0,1], raw joint positions
        img = (image - self.img_mean) / (self.img_std + 1e-8)
        st = (state - self.st_mean) / (self.st_std + 1e-8)
        actions = self.model({"observation.state": st, "observation.images": [img]})[0]
        return actions * self.act_std + self.act_mean   # 100 future joint targets
```

```bash
~/lerobot-env/bin/python tools/export_act.py --repo lerobot/act_aloha_sim_transfer_cube_human --out act.onnx
```

The script compares the wrapper against LeRobot's own pipeline (difference 0.0) and the ONNX graph against PyTorch
(difference about 2e-7), and saves a golden input/output pair for the target.

## Put ONNX Runtime on the target
Duration: 10:00

QNX publishes ONNX Runtime for QNX 8.0 in its package repository. A `mkqnximage` image has no `apk`, so fetch the
packages and their dependency closure on the host and copy them over:

```bash
python3 tools/fetch_apks.py --ver 8.0.5,8.0.3 --out ~/qnx-stage onnxruntime        # 108 packages, ~96 MB
python3 tools/fetch_apks.py --ver 8.0.5,8.0.3 --out ~/qnx-sysroot onnxruntime-dev  # headers for qcc
```

Build the image big enough for a 138 MB model:

```bash
mkqnximage --type=qemu --arch=x86_64 --cpu=4 --ram=4G --data-size=1500 --ssh-ident=~/.ssh/id_ed25519.pub --build
```

## Call ONNX Runtime from C
Duration: 5:00

The ONNX Runtime package brings its own `libc++.so.1`. A C++ program built with the SDP links `libc++.so.2`, and
two C++ runtimes in one process crash on the first exception thrown inside ONNX Runtime. A C program avoids this
completely:

```c
const OrtApi* ort = OrtGetApiBase()->GetApi(ORT_API_VERSION);
ort->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "policyd", &env);
ort->CreateSession(env, "act.onnx", so, &session);
ort->Run(session, NULL, in_names, inputs, 2, out_names, 1, &out);   // image + state -> 100 x 14 actions
```

Link the library by its path (not `-L`, which makes the linker pick the wrong `libc++`):

```bash
qcc -Vgcc_ntox86_64 -I$S/include/onnxruntime src/ort_golden.c $S/lib/libonnxruntime.so -lm -o ort_golden
```

On the target, `ort_golden act.onnx golden` should print `max |onnx-on-QNX - pytorch| = 2.98e-07 -> PASS`.

## A 50 Hz controller on a timer pulse
Duration: 5:00

The controller (`armd`) must run on time no matter how long inference takes. Give it its own thread at
`SCHED_FIFO` priority 50, woken by a QNX timer pulse:

```c
int chid = ChannelCreate(_NTO_CHF_PRIVATE);
int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
SIGEV_PULSE_INIT(&ev, coid, prio, PULSE_TICK, 0);
timer_create(CLOCK_MONOTONIC, &ev, &tid);              // every 20 ms
for (;;) { MsgReceivePulse(chid, &p, sizeof p, NULL); control_step(); }
```

## The robot as a resource manager
Duration: 3:00

`armd` registers `/dev/robot/arm0`. Reading it returns a status page, writing to it sends a command, and the policy
uses the same path for private messages (`message_attach` above `_IO_MAX`):

```bash
cat /dev/robot/arm0              # episode, tick, mode, chunk age, producer pid, held ticks, reward
echo stop > /dev/robot/arm0      # operator stop: the arm holds and chunks are refused
echo reset 1004 > /dev/robot/arm0
```

## Hand chunks to the controller, aligned to their tick
Duration: 8:00

The policy (`policyd`, normal priority) loops: `MsgSend(ARM_GET_OBS)` to armd → `MsgSend(CAM_GET_FRAME)` to the
camera driver `camd` (`/dev/robot/cam0`) → inference → `MsgSend(ARM_PUT_CHUNK)`. It talks to nothing else. A chunk arrives about 25 control ticks after its observation, so by the time a chunk arrives, the world has moved on
by about 25 ticks. Two rules make this work:

1. **Align**: action *k* of a chunk computed from the observation at tick *t0* is meant for tick *t0 + k*. armd
   indexes chunks by their own *t0*, never from their arrival time.
2. **Blend**: at each tick, average every chunk's prediction for that tick (ACT's temporal ensembling, weights
   `exp(-0.01 i)` with the oldest prediction first).

Without these, the same policy dropped from 76% success (simulator waiting for every inference) to 0 to 4%. With them,
the QNX pipeline, with the joints driven over two emulated Dynamixel servo buses, reached 37/50 (74%), against
38/50 for the simulator waiting for every inference. If no chunk covers the current tick, armd **holds** the last target: a
missing policy is a pause, not a crash. Two more rules keep the arm smooth: no joint target may move faster than
its servo can (0.063 rad per tick for the XM540s, 0.096 for the XM430s), and whenever a policy takes over after a
pause, armd blends from the held pose to the policy's target over 25 ticks instead of jumping.

## Survive a dead policy with a hot standby under SLM
Duration: 8:00

A pause is safe, but ACT often does not finish the task after a long stop mid-motion. So run two policy processes. armd
records who sent the newest chunk from the kernel, not from the message (`ctp->info.pid` in the message handler),
and reports it in every `ARM_GET_OBS` reply, with the number of ticks since a chunk last arrived. A policy computes
only if it produced the newest chunk, or if no chunk has arrived for 40 ticks (`cfg.takeover`):

```c
int active = obs.producer == 0 || obs.producer == getpid() ||
             (obs.quiet != ARM_AGE_NONE && obs.quiet >= (uint32_t)cfg.takeover);
```

SLM starts armd first (it waits for `/dev/robot/arm0` to appear), then camd, then the two policies as two
unprivileged users (`qnxuser` and `user1`, so that neither can signal the other), and restarts any that die:

```xml
<SLM:component name="policyd-a">
    <SLM:command>/data/lerobot/bin/policyd</SLM:command>
    <SLM:args>-m /data/lerobot/act.onnx -t 4 -P 10</SLM:args>
    <SLM:user>qnxuser</SLM:user>
    <SLM:type>policyd_t</SLM:type>
    <SLM:depend>armd</SLM:depend>
    <SLM:depend>camd</SLM:depend>
    <SLM:repair backoff="0">restart</SLM:repair>
</SLM:component>
```

![The arm keeps working after the active policy process was killed with kill -9: the standby policy took over](failover.png)

Try it: `python3 sim/fault_demo.py --seed 1004 --kill-at 120` kills the active policy shortly after tick 120. The standby takes
over before the current chunk runs out, the arm keeps working, and SLM brings the dead process back as the new
standby. `python3 sim/kill_loop.py` goes further and kills whichever policy is active again and again: over 20
episodes and 35 kills, no safety rule was broken in any control tick and the task still finished 14 times.

## Going further: contain the policy process
Duration: 2:00

The policy is the part of the system you trust least, so two layers confine it once its model is loaded.

First, a QNX security policy (`config/secpol/lerobot.secpol`, compiled into the boot image by
`scripts/sec-image.sh secure`). policyd starts in the type `policyd_t`, which may read its model, and then switches
itself to `policyd_t__run` with `secpol_transition_type()`. That type's rule is a channel to armd and to camd and nothing
else: no network, no spawn, no way back (the rogue test below found one gap: it can still open a readable file). The kernel enforces it whatever the process does afterwards.
Second, policyd denies and locks the process-manager abilities it does not need with `procmgr_ability()` (spawn,
fork, setuid, executable mappings, I/O privileges, physical memory; the list is in `src/lq_secure.h`), which also
works on an image without a security policy. Every `MsgSend` carries a `TimerTimeout()`, so a policy never hangs on
the controller.

`tests/test_rogue.c` measures the result: a process started exactly as policyd is, with the real model loaded,
tries 12 ways out during real episodes. Under the enforced policy 11 were refused every time (993 tries each); the
one that worked is opening a world-readable file for reading. The repository's README has the table.

## Conclusion
Duration: 1:00

You ran a LeRobot policy on QNX 8.0 without its Python stack, and built a controller that tolerates the latency,
crashes and restarts of a learned policy using QNX primitives: timer pulses, priorities, resource managers,
message passing with sender identity, SLM and a security policy. The same structure applies to any chunked policy (ACT, diffusion,
VLA): the AI proposes chunks at its own pace; the real-time side owns the robot.

Source, results and a replay of recorded runs: [lerobot-qnx](https://github.com/AbrahamPaulJ/lerobot-qnx/tree/v1.0).
