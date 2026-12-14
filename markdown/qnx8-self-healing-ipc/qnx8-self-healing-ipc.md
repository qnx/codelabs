id: qnx8-self-healing-ipc
title: Building & Chaos-Testing Self-Healing IPC Pipelines on QNX 8.0 (with HAM & Priority Inheritance)
summary: Build a 50 Hz sensor, controller and actuator pipeline on QNX 8.0 in QEMU, then kill, freeze, flood and starve it, and measure how message passing, HAM and priority inheritance keep it on schedule.
categories: Getting Started, Real-Time & IPC
tags: intermediate
platforms: QEMU, macOS, Ubuntu
published: 2026-12-15
featured: false
status: published
authors: Adhiraj36
feedback_link: https://github.com/Adhiraj36/qnx8-self-healing-ipc-codelab/issues

# Building & Chaos-Testing Self-Healing IPC Pipelines on QNX 8.0 (with HAM & Priority Inheritance)

## Overview
Duration: 10:00

In this codelab you build a small real-time control pipeline on QNX 8.0: a **sensor**, a **controller** and an **actuator** that talk through QNX native message passing. Then you try to break it. You will kill the controller, freeze it, flood it with messages and starve it of CPU, and measure what each fault does to the sensor's deadlines.

Along the way you'll use the parts of QNX that make this work: synchronous `MsgSend`/`MsgReceive`/`MsgReply`, the `name_attach` name service, kernel timeouts (`TimerTimeout`), the High Availability Manager (HAM), and priority inheritance. You'll also hit two real pitfalls we ran into while building this and see exactly how to avoid them.

Everything runs in QEMU on a laptop. Each step has a `verify.sh` that compiles the code, runs it on QNX, and checks the results. **Every output block in this codelab is copied from a real run** of those scripts against a freshly built QNX 8.0 image.

### What you'll build

You'll build a 50 Hz real-time sensor → controller → actuator pipeline on QNX 8.0 in QEMU that QNX HAM restarts in ~12 ms when it crashes, plus a chaos tool that proves priority inheritance by breaking it.

### What you'll learn

- How QNX native message passing works (`MsgSend`, `MsgReceive`, `MsgReply`), and how to see a client's SEND- and REPLY-blocked states with `pidin`
- How to find servers by name with `name_attach()` / `name_open()`, and why `name_attach()`'s default channel can hold a client past its timeout
- How to give a real-time client a hard bound with `SCHED_FIFO`, absolute `clock_nanosleep()` and `TimerTimeout()`
- How the High Availability Manager (HAM) restarts a crashed server in milliseconds, and why its priority-253 pulses need `_NTO_CHF_FIXED_PRIORITY`
- How priority-ordered message queues and priority inheritance protect a real-time client, and what priority inversion looks like when you turn inheritance off
- When a server holds you hostage: unblock pulses and server-monitor: a client that a frozen server holds hostage on an _NTO_CHF_UNBLOCK channel is freed in bounded time, by QNX's server-monitor.

### What you'll need

- A computer running x86_64 Linux (we used Ubuntu 22.04) or an Apple Silicon Mac; Windows via WSL2 should work but we have not tested it
- About 5 GB of free disk space, and QEMU with `qemu-system-aarch64`
- A myQNX account with a QNX SDP 8.0 license. The free non-commercial license works: see the codelab [How to get a Free Non-commercial QNX License](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/)
- On a Mac, Docker Desktop (the SDP runs in an x86_64 Ubuntu container)
- Some C and a Unix shell. No QNX experience is needed

### What you'll measure

| Experiment | QNX feature at work | Result on our machine |
|---|---|---|
| 1,000 synchronous round trips | `MsgSend` / `MsgReceive` / `MsgReply` | **≈ 72 µs** average (under emulation) |
| Controller frozen for 1 s (`SIGSTOP`) | `TimerTimeout` on the send | sensor stays on schedule: about 1 s of stalled samples, then back to normal |
| Controller killed (`SIGKILL`) | HAM restarts it | back in **≈ 12.5 ms** (median of 22 restarts), **1 sample lost** per crash |
| 8 threads flood the controller at prio 8 | priority-ordered message queue + inheritance | ≈ 17,600 messages in 2 s, **0** missed deadlines |
| The same flood at prio 20 (above the sensor) | | sensor's messages wait behind the flood: **99** stalled |
| CPU hog at prio 12, inheritance **on** | priority inheritance | controller runs at 15 over the hog: no stalls |
| CPU hog at prio 12, inheritance **off** | (priority inversion) | sensor blocked **1.98 s**, despite its 10 ms timeout |
| Server frozen while it holds the client's message, `_NTO_CHF_UNBLOCK` channel | unblock pulse + `server-monitor` | client held **2007 ms** despite its 50 ms timeout; with `server-monitor` freed in **166 ms** |

![Diagram: sensor SCHED_FIFO 15, every 20 ms; controller runs at its client's priority; actuator; QNX HAM ham + its guardian; hamwatch times each recovery; chaos IPC flood or CPU hog](diagram-overview-1.png)

### Modules and time

| Module | Folder | Reading | Hands-on |
|---|---|---|---|
| 1. Booting QNX 8.0 in QEMU | `scripts/` | 15 min | 45–90 min the first time (mostly the 3.6 GB SDP download), 1 min after |
| 2. Native QNX message passing | `step1-hello-ipc/` | 10 min | 5 min |
| 3. A real-time pipeline with deadlines | `step2-realtime-pipeline/` | 20 min | 10 min |
| 4. Self-healing with QNX HAM | `step3-ham-recovery/` | 15 min | 10 min |
| 5. Chaos-testing priority inheritance | `step4-chaos-verification/` | 20 min | 10 min |
| 6. When a server holds you hostage | `step5-hostage-rescue/` | 15 min | 5 min |

Each `verify.sh` itself takes 10–25 seconds. The rest of the hands-on time is for reading the code.

**Tested with:** QNX SDP 8.0 (qcc 12.2.0) on an Apple M3 Mac, QEMU 11.1.4 (TCG), SDP inside an Ubuntu 22.04 x86_64 Docker container. The Linux instructions use the same commands we ran in that container. **We have not run the Windows route ourselves**; it is marked where it applies.

**Run records:** [runs/](https://github.com/Adhiraj36/qnx8-self-healing-ipc-codelab/tree/main/runs) keeps the logs of two full runs of every step, the one shown here and a later one. `runs/recheck.sh` judges them with the same checks, no QNX needed; both pass all 30.

### Get the code

All the code, the `verify.sh` scripts and the README this codelab is generated from are in [Adhiraj36/qnx8-self-healing-ipc-codelab](https://github.com/Adhiraj36/qnx8-self-healing-ipc-codelab). [FaultLab](https://github.com/Adhiraj36/faultlab) is the companion project: the same techniques as a fault-injection dashboard and CI gate.

```text
qnx8-self-healing-ipc-codelab/
├── scripts/
│   ├── run-qemu.sh              boot the QNX image in QEMU (--bg, --stop)
│   └── qnx.sh                   shared by every verify.sh: build, copy to QNX, run, check
├── step1-hello-ipc/             Module 2   hello_ipc.c
├── step2-realtime-pipeline/     Module 3   pipeline.h sensor.c controller.c actuator.c
├── step3-ham-recovery/          Module 4   hamwatch.c   (+ step 2's programs, + HAM from the SDP)
├── step4-chaos-verification/    Module 5   chaos.c      (+ step 2's programs)
├── step5-hostage-rescue/        Module 6   holder.c client.c   (+ server-monitor from the SDP)
├── verify-all.sh                runs all five steps and prints a summary
└── vm/                          your QEMU image goes here (Module 1; ignored by git)
```

Every step folder has its C sources (under 120 lines per step), a `Makefile`, and a `verify.sh`. `verify.sh` does four things:

1. **Build.** Runs `make` with the QNX compiler. It uses `qcc` if it's on your PATH, otherwise the Docker container named in `QNX_DOCKER`.
2. **Deploy.** Stops anything left over from a previous run, then copies `build/` to `/data/home/root/codelab/<step>/` in QNX over ssh.
3. **Run.** Runs the scenario inside QNX, prints the output and saves it to `build/verify.log`.
4. **Check.** Checks the output and prints `PASS`/`FAIL` per check.

The settings are environment variables, and all of them are optional:

| Variable | Default | Meaning |
|---|---|---|
| `QNX_SSH` | `root@localhost` | where QNX is |
| `QNX_SSH_PORT` | `2222` | its ssh port (`run-qemu.sh` forwards 2222 to the VM's 22) |
| `QNX_SSH_KEY` | `~/.ssh/qnx_codelab` | the private key your image trusts |
| `QNX_ARCH` | `aarch64le` | `x86_64` if your QNX target is x86 |
| `QNX_DOCKER` | *(unset)* | container holding the SDP, for hosts without `qcc` (macOS) |
| `QNX_SDP` | `~/qnx800` | SDP folder inside that container |
| `QNX_LOG` | *(unset)* | re-check a saved `verify.log` instead: no build, no QNX target ([run records](https://github.com/Adhiraj36/qnx8-self-healing-ipc-codelab/tree/main/runs)) |

**Quick start**, if you already have a QNX 8.0 ARM64 VM answering ssh on port 2222:

```bash
git clone https://github.com/Adhiraj36/qnx8-self-healing-ipc-codelab.git && cd qnx8-self-healing-ipc-codelab
source ~/qnx800/qnxsdp-env.sh && ./verify-all.sh      # Linux: SDP installed natively
QNX_DOCKER=qnx-sdp ./verify-all.sh                     # macOS: SDP in a container (Module 1)
```

```text
########## Summary
  PASS  step1-hello-ipc
  PASS  step2-realtime-pipeline
  PASS  step3-ham-recovery
  PASS  step4-chaos-verification
  PASS  step5-hostage-rescue
```

## Module 1: Booting QNX 8.0 in QEMU
Duration: 60:00

**Goal:** a QNX 8.0 ARM64 virtual machine you can ssh into, and the QNX compiler on your machine.

The QNX Software Development Platform (SDP) is the compiler (`qcc`), the target binaries and tools such as `mkqnximage`. It runs on **x86_64 Linux and Windows hosts**, but not on macOS. So there are three routes. Each ends with the same two files, `ifs.bin` and `disk-qemu`, booted by the same `scripts/run-qemu.sh`.

We boot an **ARM64 (aarch64le)** image under QEMU's software emulator (TCG) on every host. It is slower than hardware virtualization, but identical everywhere, and the code here is architecture-neutral (`make ARCH=x86_64` builds the same programs for x86).

You need:
- A myQNX account with an **SDP 8.0 license key**. QNX offers a free non-commercial license at qnx.com.
- About 5 GB of disk: 3.6 GB for the SDP, 0.4 GB for the VM image.
- QEMU with `qemu-system-aarch64`:
  - macOS: `brew install qemu`
  - Debian/Ubuntu: `sudo apt install qemu-system-arm`
  - Fedora: `sudo dnf install qemu-system-aarch64`

### 1.1 Install the SDP

The SDP comes from the **QNX Software Center**. Download its Linux installer, a `qnx-setup-*.run` file, from your myQNX account. You need three packages on top of the base SDP:

| Package | Why |
|---|---|
| `com.qnx.qnx800.target.qemuvirt` | the boot code for QEMU's `virt` machine (`startup-qemu-virt`) |
| `com.qnx.qnx800.target.driver.virtio.devb` | the virtio disk driver (`devb-virtio`) |
| `com.qnx.qnx800.target.os_services.ham` | the High Availability Manager, for Module 4 |

#### Linux

Install the Software Center and use its GUI: sign in, add your license key, install *QNX Software Development Platform 8.0*, then add the three packages. Or use its command-line twin, `qnxsoftwarecenter_clt`. These are the commands we used:

```bash
QSC=~/qnx-sc/qnxsoftwarecenter/qnxsoftwarecenter_clt     # wherever you installed the Software Center
read -rp "myQNX email: " QNX_USER; read -rsp "myQNX password: " QNX_PASS; echo
CREDS=(-myqnx.user "$QNX_USER" -myqnx.password "$QNX_PASS")   # read, so it stays out of shell history

$QSC "${CREDS[@]}" -addLicenseKey XXXX-XXXX-XXXX-XXXX-XXXX
$QSC "${CREDS[@]}" -listLicenseKeys                            # should say: Activated
$QSC "${CREDS[@]}" -mirrorBaseline qnx800 -installBaseline com.qnx.qnx800 -destination ~/qnx800
$QSC "${CREDS[@]}" -destination ~/qnx800 \
     -installPackage com.qnx.qnx800.target.qemuvirt,com.qnx.qnx800.target.driver.virtio.devb
$QSC "${CREDS[@]}" -destination ~/qnx800 -installPackage com.qnx.qnx800.target.os_services.ham

source ~/qnx800/qnxsdp-env.sh && qcc -V
```

```text
cc: targets available in /root/qnx800/host/linux/x86_64/etc/qcc:
	12.2.0,gcc_ntox86_64	(default)
	12.2.0,gcc_ntoaarch64le
	12.2.0,gcc_ntox86_64_cxx
	12.2.0,gcc_ntox86_64_gpp
	12.2.0,gcc_ntoaarch64le_cxx
	12.2.0,gcc_ntoaarch64le_gpp
```

Our SDP lived in `/root/qnx800`; yours will show your own path.

If the baseline install fails with `License key is not activated. Use -activateLicenseKey to add and activate a license key`, ignore that advice: this version has no `-activateLicenseKey`. Use `-addLicenseKey`, which adds *and* activates the key.

#### macOS

Run the SDP in an x86_64 Ubuntu container. Docker Desktop emulates x86_64 on Apple Silicon. The SDP folder is a bind mount, so it survives the container. Put the Software Center installer in `~/Downloads` first.

```bash
# On the Mac
mkdir -p ~/qnx800
docker run -dit --platform linux/amd64 --name qnx-sdp \
    -v ~/qnx800:/root/qnx800 -v ~/Downloads:/downloads ubuntu:22.04 bash
docker exec -it qnx-sdp bash
```

```bash
# Inside the container
apt update && apt install -y libglib2.0-0 libx11-6 libxcb1 libxext6 libxrender1 libxtst6 \
                             libxi6 libfreetype6 fontconfig
chmod +x /downloads/qnx-setup-*.run
/downloads/qnx-setup-*.run --nox11 -- force-override disable-auto-start agree-to-license-terms /root/qnx-sc
QSC=/root/qnx-sc/qnxsoftwarecenter/qnxsoftwarecenter_clt
# ...then the same $QSC commands as in the Linux section, with -destination /root/qnx800
```

From now on, set `QNX_DOCKER=qnx-sdp` when you run a `verify.sh`, so it builds inside this container.

#### Windows (untested)

Use **WSL2** with Ubuntu, and follow the Linux instructions inside it. The SDP, `mkqnximage`, QEMU (`sudo apt install qemu-system-arm`) and this repo's bash scripts all run there.

Ubuntu 22.04's QEMU (6.2) doesn't know the `virt-8.2` machine. `run-qemu.sh` notices and falls back to that QEMU's own `virt` machine. We've booted the image with both `virt-8.2` and QEMU 11's plain `virt`, but not on QEMU 6.2.

### 1.2 Build the VM image

`mkqnximage` assembles a bootable QNX system from the SDP. Clone this repository into your home folder, and make an ssh key; the image will trust it for `root`.

```bash
cd ~ && git clone https://github.com/Adhiraj36/qnx8-self-healing-ipc-codelab.git
```

**Linux / WSL2:**

```bash
ssh-keygen -t ed25519 -N "" -C "qnx-codelab-vm" -f ~/.ssh/qnx_codelab
source ~/qnx800/qnxsdp-env.sh
mkdir -p ~/codelab-vm && cd ~/codelab-vm
mkqnximage --noprompt --type=qemu --arch=aarch64le --hostname=codelab \
           --ssh-ident=$HOME/.ssh/qnx_codelab.pub --data-size=256 --build
mkdir -p ~/qnx8-self-healing-ipc-codelab/vm/output
cp output/ifs.bin output/disk-qemu ~/qnx8-self-healing-ipc-codelab/vm/output/
```

**macOS** (the key lives on the Mac; the image is built in the container):

```bash
ssh-keygen -t ed25519 -N "" -C "qnx-codelab-vm" -f ~/.ssh/qnx_codelab
docker cp ~/.ssh/qnx_codelab.pub qnx-sdp:/root/qnx_codelab.pub
docker exec qnx-sdp bash -c 'source ~/qnx800/qnxsdp-env.sh >/dev/null
    mkdir -p ~/codelab-vm && cd ~/codelab-vm
    mkqnximage --noprompt --type=qemu --arch=aarch64le --hostname=codelab \
               --ssh-ident=$HOME/qnx_codelab.pub --data-size=256 --build'
cd ~/qnx8-self-healing-ipc-codelab && mkdir -p vm/output
docker cp qnx-sdp:/root/codelab-vm/output/ifs.bin   vm/output/
docker cp qnx-sdp:/root/codelab-vm/output/disk-qemu vm/output/
```

The build takes about 20 seconds. The end of its output:

```text
Building disk . . .
Target type: qemu
Architecture: aarch64le
Security: no
Repositories:
    
    /root/qnx800/target/qnx

Options with non-default values:

--data-size='256'

For full list of options, run "mkqnximage --options"
```

Inside a container, it also prints `Could not determine IP address of build machine` near the start. That's harmless here: we reach the VM through QEMU's port forwarding instead.

### 1.3 Boot it

```bash
scripts/run-qemu.sh --bg       # or without --bg to get the QNX console in your terminal (quit: Ctrl-A, X)
```

```text
QNX is booting in the background (console: vm/console.log).
Wait for 'Startup complete' there, then: ssh -p 2222 -i ~/.ssh/qnx_codelab root@localhost
```

On our Mac, `Startup complete` appears in `vm/console.log` about 2 s after launch, and sshd answers after about 10 s:

```bash
ssh -p 2222 -i ~/.ssh/qnx_codelab root@localhost uname -a
```

```text
QNX codelab 8.0.0 2026/10/30-09:09:47EDT QEMU_virt aarch64le
```

`scripts/run-qemu.sh --stop` shuts the VM down. The disk image keeps whatever you copied into `/data`.

### 1.4 The fixes for QEMU 11 and Apple Silicon

`run-qemu.sh` boots the image with its own QEMU command rather than `mkqnximage --run`, because of these four problems:

| Symptom | Cause | Fix in `run-qemu.sh` |
|---|---|---|
| `unsupported machine type: "virt-4.2"` | `mkqnximage`'s default ARM64 preset (`qemu/runimage`) asks for `virt-4.2`, which QEMU 11 removed | `-machine virt-8.2`; falls back to plain `virt` on QEMU < 8.2 |
| QEMU aborts: `Assertion failed: (isv)` with `-accel hvf` | Apple's hypervisor can't emulate how QNX accesses devices at boot (below) | `-accel tcg` |
| QNX boots but finds no disk | the image's disk driver looks for the disk in the *first* virtio-mmio slot (`smem=0xa003e00, irq=79`) | the `virtio-blk-device` is the first virtio device on the command line |
| no network, or "bridge helper" errors | `mkqnximage`'s networking needs a Linux bridge (`brctl`, `qemu-bridge-helper`) | user-mode networking with `hostfwd=tcp:127.0.0.1:2222-:22` |

> aside positive
> **🔍 What just happened under the hood**
>
> **`ifs.bin` is the whole boot image.** It holds the startup code for QEMU's `virt` board and `procnto-smp-instr`, the QNX microkernel and process manager in one binary. It also holds a boot script that starts everything else. "Everything else" really is everything: list the processes with `pidin -f an` and you'll see:
> - the disk driver `devb-virtio`
> - the network stack `io-sock`
> - the serial driver `devc-serpl011`
> - `pipe`, `devc-pty`, `sshd`
>
> **Each of those is an ordinary user process**, talking to its clients through the same message passing you'll use in Module 2. If the disk driver crashes, the kernel doesn't.
>
> **Why HVF crashes.** When a guest touches a device register, the CPU traps to the hypervisor. QEMU then has to emulate the access. Arm CPUs describe a simple load or store in the trap's syndrome register; the *ISV* ("instruction syndrome valid") bit says that description is present. For some instructions, typically load/store-pair or writeback forms, it isn't, and QEMU's HVF backend can't decode them, so it asserts. TCG translates every guest instruction itself, so it never has the problem. The price is speed, and timing noise you'll meet in Module 3.

## Module 2: Native QNX message passing
Duration: 15:00

**Folder:** [`step1-hello-ipc/`](https://github.com/Adhiraj36/qnx8-self-healing-ipc-codelab/tree/main/step1-hello-ipc), one file of 94 lines.

**Goal:** see QNX's core IPC primitive work, time it, and watch a client block in each of its two states.

### The idea

In QNX, nearly all communication is a **synchronous message**: reading a file, writing to a terminal, opening a socket. The pieces:

- A **channel** is where messages arrive. A server makes one with `ChannelCreate()`.
- A **connection** (`coid`) points at a channel. A client makes one with `ConnectAttach(node, pid, chid, ...)`.
- `MsgSend(coid, msg, reply)` **blocks the client** until the server has received the message *and* replied.
- `MsgReceive(chid, ...)` blocks the server until a message arrives. It returns a receive id (`rcvid`).
- `MsgReply(rcvid, ...)` copies the reply into the client's buffer and unblocks it.

![Sequence diagram: client (child), procnto (kernel), server (parent)](diagram-module-2-1.png)

There is no queue of unread messages in the server and no buffer allocated for them. The message goes straight from the client's memory to the server's, and the blocked client *is* the queue entry. That's why QNX can order waiting clients by priority (Module 5).

### The code

`hello_ipc.c` forks. The parent is the server, the child the client. The core of each side:

```c
/* client */
int coid = ConnectAttach(ND_LOCAL_NODE, server, chid, _NTO_SIDE_CHANNEL, 0);
...
if (MsgSend(coid, &out, sizeof out, &in, sizeof in) == -1) return perror("MsgSend"), 1;

/* server */
int rcvid = MsgReceive(chid, &m, sizeof m, NULL);   /* blocks until a message comes */
if (rcvid == 0) continue;                           /* a pulse: nobody to reply to */
m.value *= 2;                                       /* the "work" */
MsgReply(rcvid, EOK, &m, sizeof m);                 /* copies the reply and unblocks the client */
```

With an argument, `hello_ipc 2000` makes the server dawdle. It waits 2 s before its first `MsgReceive()`, then 2 s more before replying to that first message. That gives you time to catch the client in each blocked state with `pidin`.

### Run it

```bash
./step1-hello-ipc/verify.sh                      # Linux (SDP environment sourced)
QNX_DOCKER=qnx-sdp ./step1-hello-ipc/verify.sh   # macOS
```

```text
== Building step1-hello-ipc for aarch64le
qcc -Vgcc_ntoaarch64le -O2 -Wall -Wextra -Werror -o build/hello_ipc hello_ipc.c
== Copying build/ to /data/home/root/codelab/step1-hello-ipc on the QNX target
== Running on QNX
=== 1000 timed round trips
[server] pid 7495701 created channel 1
[client] pid 7499798 connected to the channel: coid 0x40000001
[client] first reply: 42 (sent 21)
[client] 1000 round trips: min 59.0 us, avg 72.3 us, max 316.0 us
[server] done; client exited with status 0
=== Again, with the server holding the first message for 2 s at each stage
[server] pid 7507989 created channel 1
[client] pid 7512086 connected to the channel: coid 0x40000001
--- t = 1 s: the server hasn't called MsgReceive() yet
     pid tid name                         prio STATE          Blocked
 7507989   1 ./hello_ipc                   10r NANOSLEEP
 7512086   1 ./hello_ipc                   10r SEND           7507989
--- t = 3 s: the server has the message but hasn't replied
     pid tid name                         prio STATE          Blocked
 7507989   1 ./hello_ipc                   10r NANOSLEEP
 7512086   1 ./hello_ipc                   10r REPLY          7507989
[client] first reply: 42 (sent 21)
[client] 1000 round trips: min 62.0 us, avg 91.4 us, max 1758.0 us
[server] done; client exited with status 0
== Checks
  PASS  1000 round trips completed (avg 72.3 us)
  PASS  average round trip under 1 ms
  PASS  client SEND-blocked before MsgReceive()
  PASS  client REPLY-blocked before MsgReply()
  PASS  client exited cleanly (status 0)
== step1-hello-ipc: all checks passed
```

You can repeat the experiment by hand. ssh in, `cd /data/home/root/codelab/step1-hello-ipc`, run `./hello_ipc 2000 &`, then `pidin -p hello_ipc` a few times.

> aside positive
> **🔍 What just happened under the hood**
>
> - **`SEND 7507989`, then `REPLY 7507989`.** `pidin`'s *Blocked* column names the process the client is waiting for. A `MsgSend()` goes through exactly these two states. While the server isn't receiving, the client is SEND-blocked: its message hasn't been taken yet. Once the server has received it, the client is REPLY-blocked: the server has the message, and the client waits for the answer. A client in either state uses no CPU, and nothing can wake it except the server, a signal, or a kernel timeout (Module 3).
> - **About 72 µs per round trip.** Each one is two kernel calls (`MsgSend`, `MsgReply`), two message copies and two context switches between processes. We run under TCG, which translates every Arm instruction in software, so treat the absolute number as "tens of microseconds on an emulated CPU". What matters is the shape: about 13 µs between the best case and the average, and rare spikes when the host steals the emulator's time: 316 µs in the first run, and 1,758 µs in the second, which pulled its average up to 91 µs.
> - **`coid 0x40000001`.** `_NTO_SIDE_CHANNEL` (0x40000000) numbers this connection apart from file descriptors. In QNX a file descriptor *is* a connection, to a resource manager such as `devb-virtio` or `pipe`, and `read()` and `write()` are `MsgSend()`s underneath. Side-channel connections keep IPC out of the fd table.

## Module 3: Multi-stage real-time pipeline & deadline measurement
Duration: 30:00

**Folder:** [`step2-realtime-pipeline/`](https://github.com/Adhiraj36/qnx8-self-healing-ipc-codelab/tree/main/step2-realtime-pipeline). `pipeline.h` (42 lines), `sensor.c` (41), `controller.c` (22) and `actuator.c` (14) make 119 lines in total.

**Goal:** a periodic real-time client with a deadline, and the guarantee that a frozen server costs it samples, never its schedule.

```text
 sensor (SCHED_FIFO 15) --MsgSend--> controller --MsgSend--> actuator
   every 20 ms, reply due           value*3+1                value-1
   10 ms after the period starts
```

### Finding servers by name

Module 2 passed a pid and channel id from parent to child. Real servers are found **by name**:

```c
/* controller.c: publish the name /dev/name/local/controller */
name_attach_t *att = attach("controller", flags);

/* sensor.c: connect to whoever owns that name */
if (coid == -1) coid = name_open("controller", 0);          /* (re)connect by name */
```

While the pipeline runs, the names are visible to everyone:

```text
# ls -l /dev/name/local/
nrw-rw-rw-  1 root root 0 2026-12-12 12:10 actuator
nrw-rw-rw-  1 root root 0 2026-12-12 12:10 controller
```

`name_open()` connects to the channel and sends the server an `_IO_CONNECT` message. A server that uses names therefore receives QNX system messages as well as yours. The `receive()` helper in `pipeline.h` answers them:

```c
if (rcvid > 0 && u.msg.type == _IO_CONNECT) MsgReply(rcvid, EOK, NULL, 0); /* name_open() */
else if (rcvid > 0 && u.msg.type <= _IO_MAX) MsgError(rcvid, ENOSYS);    /* not for us */
else if (rcvid != 0) { *m = u.msg; return rcvid; }     /* ours, or -1; 0 was a pulse */
```

…which is why our message types start at `_IO_MAX + 1`: they can never be mistaken for a QNX I/O message.

> aside negative
> **⚠️ Pitfall: `name_attach()`'s default channel can hold your clients hostage**
>
> `name_attach(NULL, name, 0)` creates the channel for you, and that channel has `_NTO_CHF_UNBLOCK` set. On such a channel, when a REPLY-blocked client's timeout fires, the kernel doesn't release the client. It sends the server an "unblock" pulse and keeps the client waiting until the server replies or calls `MsgError()`. A frozen server never does either.
>
> We measured it: a client with a **100 ms** timeout, talking to a server that sat on its message for 2 s.
> - On `name_attach()`'s own channel, the client got its answer after **2004 ms**.
> - On a channel we created ourselves, it got `ETIMEDOUT` after **107 ms**.
>
> So `attach()` in `pipeline.h` creates the channel itself and hands it over with `dispatch_create_channel()`:
>
> ```c
> int chid = ChannelCreate(chflags);
> dispatch_t *dpp = chid == -1 ? NULL : dispatch_create_channel(chid, DISPATCH_FLAG_NOLOCK);
> return dpp ? name_attach(dpp, name, 0) : NULL;
> ```
>
> It also lets the controller choose `_NTO_CHF_FIXED_PRIORITY` for Module 5.

### The sensor: periodic, prioritized, bounded

```c
struct sched_param sp = { .sched_priority = 15 };
if (SchedSet(0, 0, SCHED_FIFO, &sp) == -1) return perror("SchedSet"), 1;
...
release += PERIOD_NS;                       /* absolute release times: no drift */
struct timespec at = { release / 1000000000u, release % 1000000000u };
clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &at, NULL);
...
uint64_t timeout = DEADLINE_NS;             /* a late reply is useless: wait no longer */
if (coid == -1) down++;                     /* no controller registered */
else if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL,
                      &timeout, NULL) == -1        /* arms a timeout on the MsgSend */
         || MsgSend(coid, &s, sizeof s, &s, sizeof s) == -1) {
    if (errno == ETIMEDOUT) stalled++;      /* alive, but no reply in time */
    else { down++; name_close(coid); coid = -1; }           /* it died: reconnect */
}
```

- **`SCHED_FIFO` priority 15.** The sensor runs whenever it's ready, ahead of anything at a lower priority. Programs started from a shell run at priority 10, round-robin: `pidin` shows them as `10r`, and the sensor shows as `15f`.
- **`CLOCK_MONOTONIC` and absolute wake-ups.** Release times are 20 ms apart *by construction*. Sleeping "20 ms from now" would drift by however long each iteration took.
- **`TimerTimeout()`.** It arms a kernel timeout on the *next* blocking call, here the `MsgSend()`, in the SEND- and REPLY-blocked states from Module 2. It returns -1 only if it can't arm the timeout; otherwise the `||` goes straight on to `MsgSend()`. If no reply has come 10 ms after sending, the kernel unblocks the sensor with `ETIMEDOUT`. Without it, a frozen controller would block the sensor forever, and with it everything that depends on the sensor: a cascading hang.

Every period ends in one of four ways, and the sensor counts them:

```text
 release                       deadline (10 ms)                  next release (20 ms)
 |<---------- 10 ms ---------->|<------------- 10 ms ------------->|
   ok       reply within the deadline
   late     reply came, but more than 10 ms after the release (we woke up late)
   stalled  no reply 10 ms after sending: TimerTimeout fired (ETIMEDOUT)
   down     no controller: MsgSend failed at once, so name_open() again next period
```

The timeout equals the deadline, so a frozen controller costs at most about 10 ms of each 20 ms period, and the sensor stays on schedule. It prints one line per second.

### The controller: reports its own priority

The controller writes the priority it was running at into every reply. You'll need this for Module 5:

```c
int rcvid = receive(att, &m);                       /* we now run at the sender's priority */
struct sched_param sp;
m.prio = SchedGet(0, 0, &sp) == -1 ? 0 : (uint16_t)sp.sched_curpriority;
```

It connects to the actuator on first use, rather than at startup, so start order never matters. (We learned that from a race in Module 4: HAM can start the controller before the actuator has registered its name.)

### Run it

`verify.sh` starts the actuator and controller, runs the sensor for 5 s, and freezes the controller with `SIGSTOP` from t = 2 s to t = 3 s.

```bash
QNX_DOCKER=qnx-sdp ./step2-realtime-pipeline/verify.sh   # (drop QNX_DOCKER on Linux)
```

```text
=== 5 s at 50 Hz; the controller is frozen (SIGSTOP) from t = 2 s to t = 3 s
[sensor]  1s: ok 50  late  0  stalled  0  down 0 | worst    7653 us | controller ran at prio 15
[sensor]  2s: ok 50  late  0  stalled  0  down 0 | worst    6139 us | controller ran at prio 15
[verify] t = 2 s: controller frozen (SIGSTOP)
[sensor]  3s: ok  1  late  0  stalled 49  down 0 | worst    3829 us | controller ran at prio 15
[verify] t = 3 s: controller resumed (SIGCONT)
[sensor]  4s: ok 46  late  1  stalled  3  down 0 | worst   12929 us | controller ran at prio 15
[sensor]  5s: ok 50  late  0  stalled  0  down 0 | worst    8043 us | controller ran at prio 15
=== The servers' priorities afterwards: both inherited the sensor's 15
     pid tid name                         prio STATE          Blocked
 7712789   1 ./actuator                    15r RECEIVE        1
 7712791   1 ./controller                  15r RECEIVE        1
== Checks
  PASS  the sensor reported all 5 seconds: it never hung
  PASS  about 1 s of samples stalled during the freeze (52)
  PASS  no samples lost, 1 late (emulator noise allowance: 5)
  PASS  no stalls before the freeze
  PASS  no stalls in the last second
  PASS  the controller ran at the sensor's priority, 15
== step2-realtime-pipeline: all checks passed
```

(The build and copy lines are left out here and in the later modules.)

> aside positive
> **🔍 What just happened under the hood**
>
> - **The freeze cost samples, not the schedule.** For one second, every one of the sensor's sends ended in `ETIMEDOUT` after 10 ms. The frozen controller never took the message, so it sat in the channel's queue, and the kernel withdrew it when the timer fired. (Run `pidin` during a freeze and you'll see it: the controller `STOPPED`, the sensor `SEND`-blocked on it.) The sensor still woke on time every 20 ms, and the moment the controller was continued, samples were `ok` again. No reconnect, no restart.
> - **`controller ran at prio 15`.** The controller was started at priority 10, yet it served every sample at 15. A QNX server runs at the priority of the client whose message it is handling. `pidin` shows the same thing afterwards for the actuator: the controller passed 15 down the chain when it sent to the actuator. This is *priority inheritance*, and Module 5 is about it.
> - **Why the worst response is 4–9 ms on an idle system.** That's the emulator, not QNX. We measured the sensor's wake-ups alone: over 500 periods, a `clock_nanosleep()` to an absolute time returned **4 ms late on average, 7 ms at worst**, because QEMU only delivers the guest's timer interrupt when the host schedules it. The IPC part is the ~70 µs from Module 2. Occasional `late` samples, like the one at t = 4 s above, are the same effect, and the checks allow up to 5 per run. On real hardware you would set a much tighter deadline.

## Module 4: Self-healing process recovery with QNX HAM
Duration: 25:00

**Folder:** [`step3-ham-recovery/`](https://github.com/Adhiraj36/qnx8-self-healing-ipc-codelab/tree/main/step3-ham-recovery). `hamwatch.c` is 62 lines. It reuses step 2's programs, and its Makefile ships `ham`, `hamctrl` and `libham.so.2` from your SDP.

**Goal:** when the controller crashes, QNX restarts it within milliseconds, and the sensor rides through it.

### HAM in one paragraph

The **High Availability Manager** (`ham`) is a QNX service that watches processes and acts when something happens to them. You describe the rules through `libham`:

- an **entity** is a process to watch;
- a **condition** is something that can happen to it, such as `CONDDEATH`;
- **actions** run when the condition fires: restart the process, send a pulse, run a command, and so on.

`ham` protects itself, too. It starts a second copy of itself, its *guardian*, which takes over if `ham` dies. That's why `pidin` shows two `ham` processes.

```c
unsigned keep = HREARMAFTERRESTART;                         /* stay armed after each restart */
ham_detach_name(0, "controller", 0);                        /* drop a previous run's entry */
ham_entity_t *e = ham_attach("controller", 0, -1, path, 0); /* pid -1: HAM starts it */
ham_condition_t *c = e ? ham_condition(e, CONDDEATH, "death", keep) : NULL;
if (!c || !ham_action_notify_pulse(c, "notify", 0, getpid(), chid, DEATH_PULSE, 0, keep)
    || !ham_action_restart(c, "restart", path, keep))
    return perror("hamwatch: ham_attach/condition/action"), 1;
```

- The condition gets two actions: first a pulse to `hamwatch`, then the restart. **Actions run in the order you add them**, so `hamwatch` gets its pulse just before the restart begins. It starts a stopwatch, and stops it when a *new* controller (a different pid) answers `name_open("controller")`.
- `keep` is `HREARMAFTERRESTART`. Without it, the condition and its actions would be used up by the first restart.
- `path` is the controller's full path (from `realpath()`). HAM needs it to start the program.

![Sequence diagram: verify.sh, procnto, ham, hamwatch, controller, sensor](diagram-module-4-1.png)

The sensor needs no HAM code at all. When the controller dies, `MsgSend()` fails immediately; a dead server can't hold anyone. The sensor counts the period as `down`, closes the connection, and calls `name_open()` again next period. Finding servers by name (Module 3) is what makes the restarted controller reachable without any reconfiguration.

### Shipping HAM

HAM is not in the default image. The step's Makefile copies it from the SDP:
- `ham` and `hamctrl` from `$QNX_TARGET/aarch64le/usr/sbin`;
- `libham.so.2` from `usr/lib`, because `hamctrl` needs it. `verify.sh` sets `LD_LIBRARY_PATH` for that.

`hamwatch` links `libham.a` statically, so it needs nothing extra. `/proc/ham` appears once `ham` is running.

### Run it

`verify.sh` starts `ham`, the actuator and `hamwatch`; `hamwatch` asks HAM to start the controller. Then it runs the sensor for 6 s and kills the controller with `SIGKILL` at t = 2 s and t = 4 s. Finally it repeats one kill with `hamwatch --pitfall` (see below).

```bash
QNX_DOCKER=qnx-sdp ./step3-ham-recovery/verify.sh
```

```text
=== HAM is running
     pid tid name                         prio STATE          Blocked
 8765461   1 ./ham                         10r RECEIVE        1
 8773655   1 lab/step3-ham-recovery/./ham  10r RECEIVE        1
[hamwatch] HAM started the controller (pid 8822808) and will restart it if it dies
=== 6 s at 50 Hz; the controller is SIGKILLed at t = 2 s and t = 4 s
[sensor]  1s: ok 50  late  0  stalled  0  down 0 | worst    6989 us | controller ran at prio 15
[sensor]  2s: ok 50  late  0  stalled  0  down 0 | worst    6775 us | controller ran at prio 15
[verify] t = 2 s: kill -9 controller
[hamwatch] controller 8822808 died; HAM restarted it as pid 8851480, serving again in 10.89 ms (hamwatch runs at prio 10)
[sensor]  3s: ok 49  late  0  stalled  0  down 1 | worst    5401 us | controller ran at prio 15
[sensor]  4s: ok 50  late  0  stalled  0  down 0 | worst    5775 us | controller ran at prio 15
[verify] t = 4 s: kill -9 controller
[hamwatch] controller 8851480 died; HAM restarted it as pid 8867864, serving again in 11.56 ms (hamwatch runs at prio 10)
[sensor]  5s: ok 49  late  0  stalled  0  down 1 | worst    6500 us | controller ran at prio 15
[sensor]  6s: ok 50  late  0  stalled  0  down 0 | worst    7528 us | controller ran at prio 15
=== The pitfall: hamwatch --pitfall (its channel without _NTO_CHF_FIXED_PRIORITY)
[hamwatch] HAM started the controller (pid 8937498) and will restart it if it dies
[hamwatch] controller 8937498 died; HAM restarted it as pid 8953881, serving again in 289.39 ms (hamwatch runs at prio 253)
     pid tid name                         prio STATE          Blocked
 8929303   1 ./hamwatch                   253r RECEIVE        1
== Checks
  PASS  HAM started the controller for us
  PASS  HAM restarted it after both kills (10.89 11.56 ms)
  PASS  each recovery took under 100 ms
  PASS  the sensor lost at most 3 samples per kill (2 down)
  PASS  the sensor never stalled: a dead server fails fast
  PASS  no samples lost in the last second
  PASS  with the fix, hamwatch stays at prio 10
  PASS  without it (--pitfall), hamwatch is stuck at prio 253
== step3-ham-recovery: all checks passed
```

Each crash cost the sensor exactly **one** of its 50 samples that second.

We timed every restart across all our runs, from HAM's death pulse to a new controller answering `name_open()`. With the fix, 22 restarts took a median of **12.5 ms** (8.8 ms at best). 20 were under 15 ms and 21 under 25 ms; the slowest took 31.5 ms.

The `--pitfall` restart in the run above took 289 ms. That isn't the pitfall: in a repeat test, five restarts with `--pitfall` took 11.2–14.0 ms, and five with the fix 12.3–31.5 ms. Most likely the host paused QEMU for a moment, which can hit any measurement here. On real hardware, expect tighter numbers.

> aside negative
> **⚠️ Pitfall: pulses carry a priority, and HAM's is 253**
>
> Look at the last `pidin` line: `hamwatch` sits at **253**, near the top of the priority range, long after the crash it reported. Here is why.
>
> A pulse is a tiny asynchronous message, and like a message it carries a priority. A thread that receives a pulse takes on that priority, the same inheritance that made the controller run at 15 for the sensor. HAM sends its notification pulses at priority 253. So after its first pulse, `hamwatch` ran at 253 and stayed there, even while blocked waiting for the next one. Any work it did would now preempt almost everything on the system, including the real-time sensor.
>
> We hit this in our [FaultLab](https://github.com/Adhiraj36/faultlab) project, where the process table showed the watchdog at 253 after every HAM restart. The fix is one channel flag, which stops priority inheritance for whatever arrives on that channel:
>
> ```c
> int chid = ChannelCreate(pitfall ? 0 : _NTO_CHF_FIXED_PRIORITY);
> ```
>
> With the flag, `hamwatch` reports `prio 10` after every restart. Without it (`--pitfall`), 253. Module 5 shows why you must *not* set this flag on a server like the controller.

> aside positive
> **🔍 What just happened under the hood**
>
> - **Why recovery takes only about 12 ms.** Nothing else had to restart: not the kernel, not the drivers, not the sensor or actuator. HAM asked the process manager to spawn one small program. The new controller registered its name and was answering connections about 12 ms later, under emulation. Everything a crash can corrupt lived in that one process's memory, and the kernel threw that away.
> - **Why the sensor never stalled.** A dead process can't hold a message. The kernel failed the sensor's `MsgSend()` at once instead of letting it wait for the timeout. Compare Module 3: a *frozen* controller costs a full timeout per sample, a *dead* one a single fast failure.
> - **What HAM can't see.** `CONDDEATH` catches crashes, not hangs. Module 3's `SIGSTOP`ped controller is alive as far as HAM knows. For hangs, HAM has heartbeats: `ham_attach_self()` with `CONDHBEATMISSEDLOW`/`CONDHBEATMISSEDHIGH`, and the process calls `ham_heartbeat()`. Their minimum interval is 1 s (`HAMHBEATMIN`).

## Module 5: Chaos-testing priority inheritance
Duration: 30:00

**Folder:** [`step4-chaos-verification/`](https://github.com/Adhiraj36/qnx8-self-healing-ipc-codelab/tree/main/step4-chaos-verification). `chaos.c` is 50 lines and reuses step 2's programs.

**Goal:** prove two kernel behaviours with experiments:
- waiting messages are served **in priority order**;
- a server **runs at the priority of the client it serves**.

Then switch inheritance off and watch the textbook failure it exists to prevent.

### Priority inversion, briefly

Take three threads at high, medium and low priority. The high one needs a service that is currently working at *low* priority. Now the medium one becomes ready, and it is busy with something else entirely. It preempts the low-priority work, so the high-priority thread waits on the medium one, which it should never have to. Nothing bounds that wait.

This is how NASA's Mars Pathfinder lander kept resetting in 1997, until the mutex involved was switched to priority inheritance. QNX applies inheritance to message passing by default: a server that receives a message runs at the sender's priority.

### The chaos tool

In our [FaultLab](https://github.com/Adhiraj36/faultlab) dashboard, the message flood is the `INJECT_IPC_FLOOD` fault. Here it's a small command-line tool:

```text
chaos flood <prio> [seconds]   8 SCHED_RR threads at <prio> MsgSend to the controller nonstop
chaos hog   <prio> [seconds]   one SCHED_FIFO busy loop per CPU at <prio>; sends no messages
```

The flood threads use the same `struct sample` as the sensor, so the controller's reply tells each flood message which priority it was served at.

`verify.sh` runs four 4-second experiments. In each, the chaos runs from t = 1 s to t = 3 s.

| | Chaos | Controller | Prediction |
|---|---|---|---|
| **A** | flood at prio **8**, below the sensor's 15 | normal | the sensor is served first: no misses |
| **B** | flood at prio **20**, above the sensor | normal | the flood is served first: the sensor stalls |
| **C** | CPU hog at prio **12**, between controller (10) and sensor (15) | normal (inheritance **on**) | the controller runs at 15, above the hog: no stalls |
| **D** | CPU hog at prio **12** | `-F`: `_NTO_CHF_FIXED_PRIORITY`, inheritance **off** | the controller stays at 10, below the hog: priority inversion |

### Run it

```bash
QNX_DOCKER=qnx-sdp ./step4-chaos-verification/verify.sh
```

```text
=== A. IPC flood BELOW the sensor: 8 threads at prio 8
[sensor]  1s: ok 50  late  0  stalled  0  down 0 | worst    5111 us | controller ran at prio 15
[verify] t = 1 s: chaos flood 8
[sensor]  2s: ok 50  late  0  stalled  0  down 0 | worst    2438 us | controller ran at prio 15
[sensor]  3s: ok 50  late  0  stalled  0  down 0 | worst    8698 us | controller ran at prio 15
[chaos] flood: 8 threads at prio 8 sent 17617 messages in 2 s; the controller served them at prio 8
[sensor]  4s: ok 50  late  0  stalled  0  down 0 | worst    5022 us | controller ran at prio 15
=== B. IPC flood ABOVE the sensor: 8 threads at prio 20
[sensor]  1s: ok 50  late  0  stalled  0  down 0 | worst    5218 us | controller ran at prio 15
[verify] t = 1 s: chaos flood 20
[sensor]  2s: ok  2  late  0  stalled 48  down 0 | worst    1853 us | controller ran at prio 15
[sensor]  3s: ok  0  late  0  stalled 50  down 0 | worst       0 us | controller ran at prio 15
[chaos] flood: 8 threads at prio 20 sent 19341 messages in 2 s; the controller served them at prio 20
[sensor]  4s: ok 49  late  0  stalled  1  down 0 | worst    6615 us | controller ran at prio 15
=== C. CPU hog at prio 12, priority inheritance ON
[sensor]  1s: ok 50  late  0  stalled  0  down 0 | worst    5359 us | controller ran at prio 15
[verify] t = 1 s: chaos hog 12
[sensor]  2s: ok 49  late  1  stalled  0  down 0 | worst   10841 us | controller ran at prio 15
[sensor]  3s: ok 49  late  1  stalled  0  down 0 | worst   14742 us | controller ran at prio 15
[chaos] hog: 2 threads (1 per CPU) spun at prio 12 for 2 s
[sensor]  4s: ok 50  late  0  stalled  0  down 0 | worst    6353 us | controller ran at prio 15
=== D. CPU hog at prio 12, inheritance OFF (controller -F)
[sensor]  1s: ok 50  late  0  stalled  0  down 0 | worst    5545 us | controller ran at prio 10
[verify] t = 1 s: chaos hog 12
--- pidin at t = 1.5 s, from prio 40
     pid tid name                         prio STATE          Blocked
 8515605   1 ./actuator                    10r RECEIVE        1
 8515606   1 ./controller                  10r READY
 8531991   1 ./sensor                      15f REPLY          8515606
[chaos] hog: 2 threads (1 per CPU) spun at prio 12 for 2 s
[sensor]  2s: ok  1  late 48  stalled  1  down 0 | worst 1978024 us | controller ran at prio 10
[sensor]  3s: ok  0  late 50  stalled  0  down 0 | worst 1030384 us | controller ran at prio 10
[sensor]  4s: ok 48  late  2  stalled  0  down 0 | worst   38810 us | controller ran at prio 10
== Checks
  PASS  A: the flood got through: 17617 messages in 2 s
  PASS  A: the controller served the flood at the flood's prio 8
  PASS  A: ...and the sensor at the sensor's prio 15
  PASS  A: the sensor kept its deadlines, nothing stalled (0 missed)
  PASS  B: a flood above the sensor starves it (99 stalled)
  PASS  C: inheritance lifts the controller over the hog (2 missed)
  PASS  C: the controller ran at 15 during the hog
  PASS  D: without inheritance, priority inversion (101 deadlines missed)
  PASS  D: the 10 ms timeout didn't save the sensor (worst 1978 ms)
  PASS  D: mid-hog, sensor REPLY-blocked on a READY controller
  PASS  D: the controller stayed at its own prio 10
== step4-chaos-verification: all checks passed
```

### Reading the results

**A: priority order and inheritance, side by side.** Eight threads kept the controller busy nonstop: about 17,600 messages in 2 s. The sensor still got every reply in time. Two facts in the output prove the mechanism:
- the chaos tool reports the controller served the flood **at prio 8**;
- in the same seconds, the sensor reports it was served **at prio 15**.

It is the same single thread, switching priority with every message it receives. The sensor's message, at 15, always went to the head of the queue, past all eight waiting flood messages.

**B: the same rule, turned against us.** At prio 20, the flood's messages outrank the sensor's, so the controller always had a more important message to take. Nearly every sensor sample during the flood waited in the queue until its 10 ms timeout withdrew it: 99 stalls in 2 s. The sensor still woke on schedule every period, because a queued message is exactly what `TimerTimeout` can withdraw (Module 3). The kernel did precisely what the priorities said. If a flood like this is possible in your system, its priority is a design decision, not a detail.

**C: inheritance beats the hog.** Two busy loops at prio 12 took both CPUs, above anything a shell starts and above the controller's own priority, 10. Each time the sensor sent a sample, the controller woke at the sensor's 15, preempted the hog, did its work, and passed 15 on to the actuator. Nothing stalled.

The two late samples, one in each second of the hog, aren't IPC. In a separate test we logged 200 of the sensor's `MsgSend` calls during the hog, and none took more than 2 ms. The delay is the emulated timer waking the sensor late while both virtual CPUs went to 100%.

**D: priority inversion, live.** With `-F`, the controller's channel is fixed-priority: the controller stays at 10, below the hog at 12. The `pidin` snapshot, taken from a shell at priority 40 so the hog can't starve it, catches the inversion in the act:
- `sensor  15f REPLY  8515606`: the most urgent thread on the system, waiting for the controller;
- `controller  10r READY`: it has the sensor's message and is ready to run, but a lower-priority hog holds every CPU.

Notice what *didn't* happen. The sensor's 10 ms timeout didn't rescue it: its sample came back **1.98 s** after its release, when the hog ended. In Module 3, the same timeout released the sensor from a frozen controller every time. To find out which part of D makes the difference, we ran control experiments on the same kind of VM, with this step's own programs ([script and output](https://github.com/Adhiraj36/faultlab/blob/main/docs/evidence/a3-experiment-d-control.txt)):
- **Same hog at 12, controller frozen instead.** The sensor is `SEND`-blocked, and its 10 ms timeout released it on every sample: `stalled 50` in each second of the hog, `late 0`. So the timer still fires under the hog, and the sensor still gets a CPU.
- **A client `REPLY`-blocked on a *stopped* server** is released by its timeout too: after 51–53 ms with a 50 ms timeout, on a normal channel and on a `_NTO_CHF_FIXED_PRIORITY` one ([plain](https://github.com/Adhiraj36/faultlab/blob/main/docs/evidence/a3-hostage-plain-channel.txt), [fixed](https://github.com/Adhiraj36/faultlab/blob/main/docs/evidence/a3-hostage-fixed-channel.txt)). So it isn't `REPLY`-blocking alone, and it isn't the `-F` flag.
- **Only D's combination held the sensor:** `REPLY`-blocked on a server that is READY but kept off every CPU by the hog. The sensor was released only when the controller finally ran and replied.

An earlier test that logged every `MsgSend` (with a 15 ms timeout) agrees: every send to a frozen controller timed out after 15–20 ms, and a single send to the starved one took 994 ms. This is what we observed on QNX 8.0 under QEMU; we haven't pinned down the kernel mechanism behind it.

The `late 48` / `late 50` lines are the aftermath. The sensor owed 100 periods' worth of samples, and its absolute release times sent them back to back as soon as it was free, all late. A production design might skip missed periods instead.

> aside positive
> **🔍 What just happened under the hood**
>
> - **Timeouts and priority inheritance solve different problems.** A timeout protects you from a server that can't *answer*: it's frozen, or busy with more important work. Priority inheritance makes sure a server can *run* when you need it. Experiment D shows a timeout is no substitute: a high-priority client can be stuck behind a lower-priority server for as long as something in between keeps the CPU.
> - **`_NTO_CHF_FIXED_PRIORITY` is a scalpel.** It was right in Module 4, for `hamwatch`, which receives priority-253 pulses it shouldn't inherit. It is wrong here, on a server that real-time clients depend on. Use it on channels whose senders' priorities you *don't* want to run at, and nowhere else.
> - **This is where QNX's design shows.** In Module 2 the waiting clients *are* the queue. Because no messages sit unattended in a buffer, the kernel can always see who is waiting and at what priority. That's what lets it order the queue and set the server's priority on every single receive, with no help from your code.

## Module 6: When a server holds you hostage: unblock pulses and server-monitor
Duration: 20:00

**Folder:** [`step5-hostage-rescue/`](https://github.com/Adhiraj36/qnx8-self-healing-ipc-codelab/tree/main/step5-hostage-rescue).

**Goal:** a client that a frozen server holds hostage on an `_NTO_CHF_UNBLOCK` channel is freed in bounded time, by QNX's `server-monitor`.

In Module 3 we stepped around a pitfall: the channel `name_attach()` creates has `_NTO_CHF_UNBLOCK` set, and a frozen server on such a channel can hold a client past its timeout. We created our own channels instead. But you can't always choose. Every resource manager has that flag on its channel, and that includes every driver, `io-sock`, `devb-*` and your own resmgr. A client of a resource manager that freezes while it holds a request can't rely on its own timeout.

This module freezes such a server on purpose, measures how long its client is held, and then lets QNX's **`server-monitor`** utility (from the SDP) rescue the client.

### Why the flag exists

When a `REPLY`-blocked client's timeout fires (or a signal arrives), the kernel normally tears the client away from the server at once. That's bad for a server that is halfway through the request, for example in the middle of a disk write it must finish or undo. With `_NTO_CHF_UNBLOCK`, the kernel doesn't release the client. It sends the server a `_PULSE_CODE_UNBLOCK` pulse instead and leaves the decision to the server: finish and reply, or `MsgError()` the client. The resource-manager library answers that pulse for you.

A server that is frozen, deadlocked or stuck in a loop never answers it. Its clients stay `REPLY`-blocked, whatever their timeouts say.

`server-monitor` watches for exactly this. When a server leaves an unblock request unanswered for longer than `max_unblock_time` (in ms), it applies the action you gave it for that server: a signal (here `SIGKILL`), a reboot, or nothing. A dead server's clients are released at once, and HAM (Module 4) can restart it.

### The code

`holder.c` is a server that freezes itself at a known moment: it receives message 25 and stops (`SIGSTOP`) *before* replying, so it is holding the client's message.

```c
unsigned flags = argc > 1 && !strcmp(argv[1], "unblock") ? _NTO_CHF_UNBLOCK : 0;
...
if (m.value == hold_at) {                  /* we hold the client's message... */
    printf("[holder] message %d received: freezing before the reply\n", m.value);
    raise(SIGSTOP);                        /* ...and stop, until someone sends SIGCONT */
```

`client.c` sends a message every 20 ms, and arms a 50 ms `TimerTimeout` on each `MsgSend()`, as the sensor does in Module 3. It prints how each message ended whenever that changes: answered, `ETIMEDOUT`, or an error because the server died.

`verify.sh` runs three scenarios of 3 s each. The client starts, the holder freezes on message 25, and a shell sends it `SIGCONT` 2.5 s later, if it's still alive:
- **A.** the holder on a plain channel;
- **B.** the holder on an `_NTO_CHF_UNBLOCK` channel, like a resource manager;
- **C.** B again, with `server-monitor -f -v 100 holder SIGKILL` running: kill `holder` if it leaves an unblock request unanswered for 100 ms.

`server-monitor` isn't in the default VM image, so the Makefile ships it from the SDP, as Module 4 does with `ham`. It needs the `PROCMGR_AID_SERVER_MONITOR` ability, which `root` has.

### Run it

```bash
./step5-hostage-rescue/verify.sh
```

```text
=== A. plain channel: the server freezes holding message 25
[holder] message 25 received: freezing before the reply
[client] message 25: ETIMEDOUT after 57 ms
--- pidin at t = 1 s, from prio 40
     pid tid name               prio STATE          Blocked                     
15003669   1 holder              15r STOPPED                                    
15015958   1 client              15f SEND           15003669                    
[holder] thawed: replying to message 25
[client] message 60: answered after 47 ms
[verify] t = 2.5 s: SIGCONT holder
[client] 150 messages: 115 answered, 35 timed out, 0 server gone | longest wait 61 ms
=== B. _NTO_CHF_UNBLOCK channel: the same freeze
[holder] message 25 received: freezing before the reply
--- pidin at t = 1 s, from prio 40
     pid tid name               prio STATE          Blocked                     
15073301   1 holder              15r STOPPED                                    
15085590   1 client              15f REPLY          15073301                    
[holder] thawed: replying to message 25
[client] message 25: answered after 2007 ms
[verify] t = 2.5 s: SIGCONT holder
[client] 150 messages: 150 answered, 0 timed out, 0 server gone | longest wait 2007 ms
=== C. _NTO_CHF_UNBLOCK channel + server-monitor -v 100 holder SIGKILL
[holder] message 25 received: freezing before the reply
[client] message 25: No such process after 166 ms
--- pidin at t = 1 s, from prio 40
     pid tid name               prio STATE          Blocked                     
15167511   1 client              15f NANOSLEEP                                  
[client] 150 messages: 24 answered, 0 timed out, 126 server gone | longest wait 166 ms
```

The checks:

```text
  PASS  A: plain channel, the 50 ms timeout freed the client (57 ms)
  PASS  B: _NTO_CHF_UNBLOCK, the frozen server held the client past its timeout (2007 ms)
  PASS  B: mid-freeze, client REPLY-blocked on a STOPPED holder
  PASS  C: server-monitor freed the client in 166 ms (no timeout, no answer)
  PASS  C: ...by killing the frozen server
== step5-hostage-rescue: all checks passed
```

Two more runs gave 57, 2002 and 161 ms, and 53, 2013 and 158 ms ([run records](https://github.com/Adhiraj36/qnx8-self-healing-ipc-codelab/tree/main/runs)).

**A: plain channel.** The timeout worked: message 25 returned `ETIMEDOUT` after 57 ms (50 ms, plus the emulated timer's lateness). `pidin` shows a later message `SEND`-blocked on the stopped holder, still in the queue, where its own timeout withdraws it. Every message during the freeze timed out the same way, and the first one after `SIGCONT` was answered.

**B: the hostage.** Same freeze, but now the channel has `_NTO_CHF_UNBLOCK`. The client's timeout fired at 50 ms as before, but it only turned into an unblock pulse that a stopped server can't read. `pidin` shows the client `REPLY`-blocked on the `STOPPED` holder, and message 25 was answered after **2007 ms**, when the shell thawed the holder. For those 2 s the client sent nothing at all.

**C: the rescue.** With `server-monitor` running, message 25 returned "No such process" after **166 ms**: the client's 50 ms timeout, then `server-monitor`'s 100 ms limit, then the `SIGKILL` and the kernel's cleanup. `pidin` at 1 s shows no holder: nothing restarted it, so the client reported the server gone for the rest of the run. In a real system, put the server under HAM (Module 4) as well. The [companion project, FaultLab](https://github.com/Adhiraj36/faultlab), does exactly that, and measured HAM restarting the killed server 13–41 ms after `server-monitor` killed it.

> aside negative
> **⚠️ Pitfall: a timeout is not a guarantee**
>
> `TimerTimeout()` limits how long you wait only if the server cooperates, or its channel doesn't have `_NTO_CHF_UNBLOCK`. On a resource manager's channel, a timeout is a *request*. If a client's deadline must hold even when its server hangs, something outside both of them has to act: that's `server-monitor`'s job.

> aside positive
> **🔍 What just happened under the hood**
>
> - **The unblock pulse.** On an `_NTO_CHF_UNBLOCK` channel the kernel turns a `REPLY`-blocked client's timeout into a `_PULSE_CODE_UNBLOCK` pulse to the server, and keeps the client waiting. A healthy server answers with a reply or `MsgError(rcvid, ETIMEDOUT)`. Our `receive()` helper skips pulses, but a frozen server couldn't answer anyway.
> - **Only one `server-monitor` per system.** It applies your action once a server exceeds `max_unblock_time`, and with `-v` it logs what it does to `slogger2`.
> - **Pick `max_unblock_time` from the server's real worst case.** It must be longer than the slowest *legitimate* unblock handling: too short, and `server-monitor` kills a server that was about to answer.

## Troubleshooting
Duration: 2:00

| You see | Do this |
|---|---|
| `ssh: connect to host localhost port 2222: Connection refused` | the VM isn't up yet (sshd needs about 10 s after boot) or isn't running: `scripts/run-qemu.sh --bg` |
| `qcc not found: run 'source ~/qnx800/qnxsdp-env.sh' first, or set QNX_DOCKER` | exactly that: Linux, source the SDP environment; macOS, set `QNX_DOCKER=qnx-sdp` |
| mkqnximage: `Host file 'startup-qemu-virt' not available` | install the `qemuvirt` and `driver.virtio.devb` packages (Module 1.1) |
| `unsupported machine type: "virt-4.2"` | you booted with `mkqnximage --run` on QEMU 11; use `scripts/run-qemu.sh` |
| `Assertion failed: (isv)` | you set `QEMU_ACCEL=hvf`; use the default, `tcg` (Module 1.4) |
| `hamwatch: setup: No such file or directory` | `ham` isn't running (`/proc/ham` is missing); start it with `./ham`, as `step3-ham-recovery/verify.sh` does |
| the controller comes back every time you kill it | that's HAM working. Stop it first: `LD_LIBRARY_PATH=. ./hamctrl -stop` in `/data/home/root/codelab/step3-ham-recovery` |
| `scp: dest open ".../actuator": Failure` after running programs by hand | QNX won't overwrite a program that is running. `slay actuator` (and so on) first; `verify.sh` does this for you |
| a `verify.sh` reports `late` samples on a quiet system, or one slow HAM restart | emulator noise: QEMU only runs when the host schedules it (Modules 3 and 4). The checks allow 5 late samples per run; if a check fails on timing alone, rerun it |

### Clean up

```bash
scripts/run-qemu.sh --stop     # stop the VM; vm/output/ keeps the image for next time
rm -rf vm/output ~/codelab-vm  # or delete the image and mkqnximage's build folder too
docker rm -f qnx-sdp           # macOS: remove the SDP container; the SDP itself stays in ~/qnx800
```

## Congratulations
Duration: 1:00

You booted QNX 8.0 in QEMU, built a real-time pipeline on native message passing, let HAM heal it, and broke it on purpose in 6 modules to see which QNX mechanism kept it on schedule, and what happened when one was missing.

### What we've covered

- **Booting QNX 8.0 in QEMU**: a QNX 8.0 ARM64 virtual machine you can ssh into, and the QNX compiler on your machine.
- **Native QNX message passing**: see QNX's core IPC primitive work, time it, and watch a client block in each of its two states.
- **Multi-stage real-time pipeline & deadline measurement**: a periodic real-time client with a deadline, and the guarantee that a frozen server costs it samples, never its schedule.
- **Self-healing process recovery with QNX HAM**: when the controller crashes, QNX restarts it within milliseconds, and the sensor rides through it.
- **Chaos-testing priority inheritance**: prove two kernel behaviours with experiments: waiting messages are served in priority order; a server runs at the priority of the client it serves.
- **When a server holds you hostage: unblock pulses and server-monitor**: a client that a frozen server holds hostage on an _NTO_CHF_UNBLOCK channel is freed in bounded time, by QNX's server-monitor.

### Where to go next

- **Detect hangs, not just crashes.** Give the controller a HAM heartbeat (`ham_attach_self()`, `ham_heartbeat()`), and restart it on `CONDHBEATMISSEDHIGH`. Then rerun Module 3's freeze.
- **Skip missed periods.** Make the sensor skip periods it has already missed, rather than catching up in a burst, and compare experiment D's output.
- **Run on real hardware.** Point `QNX_SSH` at a QNX 8.0 board, set `QNX_ARCH` if it's x86_64, and rerun `./verify-all.sh`. Without the emulator's timer noise, try tightening `DEADLINE_NS`.

- [FaultLab](https://github.com/Adhiraj36/faultlab): the same pipeline with a fault-injection agent, a live dashboard, a 30 s resilience suite and a CI smoke test.
- [Field notes for the QNX team](https://github.com/Adhiraj36/qnx8-self-healing-ipc-codelab/blob/main/FIELD_NOTES.md): every sharp edge we hit, with its cause, our reproduction and a suggested fix.
- QNX documentation: [QNX OS 8.0 documentation](https://www.qnx.com/developers/docs/8.0/), including the *Programmer's Guide* chapters on message passing and the High Availability Framework.
- Found a problem in this codelab? [Open an issue](https://github.com/Adhiraj36/qnx8-self-healing-ipc-codelab/issues).
