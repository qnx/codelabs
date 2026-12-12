id: qnx-signallab-desktop-to-edge
title: From Desktop to Edge: a real-time monitoring loop on QNX 8.0
summary: Design machine monitoring on a Windows PC with SignalLab Studio, run it as a SCHED_FIFO loop on a QNX 8.0 target in VirtualBox, prove that it fails safe, and write a QNX program of your own that talks to it through a resource manager.
categories: Real-Time & Safety, AI & ML
tags: intermediate
platforms: VirtualBox, Windows
published: 2026-12-13
featured: false
status: published
authors: Halit Buğra Yıldırım, Berra Özer
feedback_link: https://github.com/bugra-yildirim/qnx-signallab/issues

# From Desktop to Edge: a real-time monitoring loop on QNX 8.0

## Overview
Duration: 5:00

*A codelab in five parts. About 2.5 hours, most of it waiting for downloads in part 0.*

**Level:** intermediate. You should be at home in a terminal and able to read a little C; you do not need to know QNX.

The walkthrough video (5:53) follows this codelab part by part; the short video [SignalLab on QNX 8.0](https://youtu.be/dMKd7sEI8KY) (2:42) shows what you will build, running on the target.

<video id="qPSZNbdOwTA"></video>

You are the reliability and embedded-systems engineer of a small plant ("Plant 07"). Two machines
need watching: a motor bearing that sometimes fails without warning, and a water pump whose sensors
talk over the network. In this codelab you design their monitoring on a Windows PC with
**SignalLab Studio**, run it as a real-time loop on **QNX 8.0**, and prove that it fails safe.

**Design. Deploy. Observe. Verify.**

![Plant 07 on QNX 8.0](cover.png)

### About SignalLab

SignalLab is an open-source (MIT) workbench for condition monitoring. **SignalLab Studio** on Windows designs and tests pipelines of signal-processing blocks on recordings; its real-time programs for QNX 8.0 run them on the target: `signallab-runtime` (the loop), `signallab-vboard` (a virtual I/O board, a QNX resource manager) and `signallab-ctl` (commands to the running loop). This codelab uses release 2.0.0. Source, installer and documentation: [https://github.com/bugra-yildirim/qnx-signallab](https://github.com/bugra-yildirim/qnx-signallab).

### What you will build

| Part | You build | You learn about QNX |
|---|---|---|
| 0. A QNX 8.0 target | QNX SDP 8.0, a QNX 8.0 x86_64 virtual machine made with `mkqnximage`, SSH, SignalLab's programs on it | `mkqnximage`, the target over SSH, `uname`, `pidin`, resource managers under `/dev` |
| 1. Before the Breakdown | A bearing monitor on real NASA run-to-failure data: early warning, critical alarm, LEDs, buzzer, drive | `SCHED_FIFO` priorities, threads in `pidin`, the system log (`slog2info`), a hardware-style watchdog |
| 2. The Silent Sensor | A pump monitor fed over UDP, with an AI model as a maintenance advisory and a safe state for bad or missing data | network rows with sequence numbers and a bounded wait, the runtime as a resource manager (`/dev/signallab`, `devctl()`) |
| 3. Your own rule | A rule of your own with the **Formula** block, its own LED, tuned while it runs | live tuning through `devctl()` with `signallab-ctl` |
| 4. Your own QNX program | A small C program, built with `qcc` on Windows, that watches the running monitor from the target | `qcc`, message passing with `open()` and `devctl()` on a resource manager, connections and channels in `pidin`, priorities and process isolation |

When something does not work as described, see the step *If something goes wrong* near the end.

### What you need

- A Windows 10 or 11 PC (x64) with 8 GB RAM and virtualisation (VT-x / AMD-V) enabled in the BIOS
- About 10 GB of free disk space and an internet connection
- [VirtualBox 7](https://www.virtualbox.org/)
- A free myQNX account and the free non-commercial licence for QNX SDP 8.0
  ([QNX Everywhere](https://www.qnx.com/products/everywhere/))
- `SignalLab-2.0.0-setup.exe` from SignalLab's [releases](https://github.com/bugra-yildirim/qnx-signallab/releases)
- For part 4: SignalLab's source ([https://github.com/bugra-yildirim/qnx-signallab](https://github.com/bugra-yildirim/qnx-signallab): Code → Download ZIP, or `git clone`)

No hardware: the QNX target is a virtual machine, and its I/O board is a QNX resource manager
that plays a Raspberry Pi-style board with LEDs, a buzzer and a PWM drive.

### What is real and what is simulated

Every page of the codelab marks it with a tag:

| Tag | Meaning |
|---|---|
| `REAL RECORDED DATA` | Measurements from a real machine: the NASA IMS bearing test, the SKAB water-pump rig |
| `RECORDED DATA REPLAY` | That data played back at its recorded rate, as a sensor would deliver it |
| `ACCELERATED REPLAY` | Played back faster than recorded (the pump: 10 times) |
| `VIRTUAL INDUSTRIAL I/O` | The LEDs, buzzer, drive and watchdog of the virtual I/O board on the QNX target |
| `LIVE QNX EXECUTION` | Running now, in real time, on QNX 8.0 |
| `INJECTED FAULT` | A fault you cause on purpose (a killed process, bad data, a silent sensor) |

### Before you start

- The screenshots show SignalLab Studio 2.0.0 in its dark theme. Your window may be larger or
  smaller; the controls are the same.
- QNX timing results are not part of this codelab: the QNX non-commercial licence does not allow
  publishing performance evaluations of QNX. Studio shows them on your own target; look at them
  there.
- The data sets: NASA IMS bearing data (a work of the U.S. Government) and SKAB (GPL-3.0); the
  installer brings the two excerpts the codelab uses, with their notices
  ([THIRD_PARTY_NOTICES.md](https://github.com/bugra-yildirim/qnx-signallab/blob/main/THIRD_PARTY_NOTICES.md)).

## Part 0: A QNX 8.0 target
Duration: 60:00

`VIRTUAL INDUSTRIAL I/O` · *about 60 minutes, most of it the QNX SDP download*

*Your first day at Plant 07. Before you can monitor anything, you set up your engineering station: SignalLab Studio on Windows, the QNX Software Development Platform 8.0, and a QNX 8.0 target that runs in a virtual machine on the same PC.*

**You will learn** how a QNX 8.0 target image is built from the SDP with `mkqnximage`, how to
reach the target, and what runs on it. If a step does not work as described, see
the step *If something goes wrong*.

### 0.1 Install SignalLab

1. Run `SignalLab-2.0.0-setup.exe`. If Windows SmartScreen says it protected your PC, click
   **More info**, then **Run anyway** (the installer is not signed).
2. Choose **Install for me only (recommended)**: no administrator rights are needed.

   ![Install mode](00_01_install_mode.png)

3. Accept the licence (SignalLab's MIT licence, then BlackBerry's terms for the QNX programs in
   `qnx-x86_64`: demonstration and evaluation only), keep the folder and the shortcut, click
   **Install**, then
   **Finish** with *Start SignalLab Studio* ticked.

   ![Licence](00_02_license.png)

**What you should see:** a **SignalLab** folder in the Start menu and SignalLab Studio's Start page.

> aside positive
> **Why:** SignalLab brings the design tool for Windows (Studio) and the real-time programs for
> QNX (`signallab-runtime`, the loop; `signallab-vboard`, the virtual I/O board) together. The QNX
> programs are in the installation's `qnx-x86_64` folder; Studio copies them to the target. The
> demo data of this codelab is in `examples\data`.

### 0.2 A first look at Studio

![Studio's Start page](00_07_start.png)

The **Browser** on the left lists the example pipelines; this codelab uses the `plant07_...`
ones. The navigation bar opens the pages: **Pipeline** to design, **Live** to run, **QNX** to look
inside the target, **Target** to manage it. Bottom left, the target's state: no target yet.

### 0.3 VirtualBox and the Windows hypervisor

1. Install VirtualBox 7 with its default options (it adds the *Host-Only* network the target uses).
2. If the Windows hypervisor is on (Hyper-V, WSL 2, Docker Desktop or *Memory integrity*),
   VirtualBox falls back to a slow mode in which QNX hangs at boot. Open a **Command Prompt as
   administrator**, run

   ```bat
   bcdedit /set hypervisorlaunchtype off
   ```

   and **Restart** Windows (Restart, not Shut down). `... auto` turns it on again later.

> aside positive
> **Why:** the target is a real QNX 8.0 operating system in a virtual machine. Studio checks the
> hypervisor before it starts or builds a VM and tells you when it is on.

### 0.4 The QNX SDP 8.0

1. Create a **myQNX** account on qnx.com and get the free **non-commercial** licence for QNX SDP 8.0.
2. Install **QNX Software Center** and sign in with your myQNX account.
3. **Add Installation…** → **QNX® Software Development Platform 8.0**, folder
   `C:\Users\<you>\qnx800` (SignalLab looks for the SDP there), **Next**, **Finish**, accept the
   licence agreements. About 7 GB; 20–40 minutes depending on your connection.

**What you should see:** *Active Installation: qnx800* at the bottom of QNX Software Center.

> aside positive
> **Why:** the SDP holds QNX's compiler (`qcc`), the target's file systems and `mkqnximage`, the
> tool that builds a bootable QNX 8.0 image for a virtual machine. SignalLab's QNX programs are
> built with this same SDP.

### 0.5 Create the QNX target

1. In Studio open **Target**. The chain at the top is red: there is no VM yet.
2. Click **Create QNX target…**. The dialog first checks this PC.

   ![Create QNX target: what is needed](00_21_wizard_checks.png)

3. Every line under **What is needed** should be a green ✓. A red ✗ says what to do; without an
   SSH key, click **Create key**.
4. Keep the defaults (name `signallab-qnx`, address `192.168.56.10`, 2 CPUs, 1024 MB, a 512 MB
   data partition) and click **Create target**. The picture above was taken on a PC that already
   had a target, so it shows another name and address; the rest of the codelab uses the defaults.
   Wait for **Done.** in the log (2–5 minutes).

The wizard runs the SDP's `mkqnximage` to build a QNX 8.0 x86_64 VirtualBox image with your SSH
public key in it, registers and starts the VM, restarts it once if its SSH server is not ready
yet, copies SignalLab's QNX programs to `/data/signallab/bin` and makes it the target.

![The target is ready](00_24_target_ready.png)

**What you should see:** the chain green from *Windows PC* to *signallab-runtime 2.0.0 installed*
(the virtual board starts with a live run, so it stays orange for now).

### 0.6 Look inside the target

The target is an ordinary QNX 8.0 system. First give it a name for SSH: open
`%USERPROFILE%\.ssh\config` in a text editor (in PowerShell: `notepad $env:USERPROFILE\.ssh\config`;
create it if it does not exist) and add:

```
Host signallab-qnx
    HostName 192.168.56.10
    User root
    MACs hmac-sha2-256-etm@openssh.com,hmac-sha2-256
```

> aside negative
> The `MACs` line matters with Windows' own `ssh`: with the default choice it fails against QNX's
> SSH server with *Corrupted MAC on input*. Studio pins the same MACs on every call.

Then open a terminal (PowerShell, Command Prompt or Git Bash):

```sh
ssh signallab-qnx
uname -a                          # QNX signallab-qnx 8.0.0 ... x86_64
pidin info                        # CPUs, memory, boot time
pidin | head -20                  # threads: pid, tid, name, priority and policy, state
ls /data/signallab/bin            # signallab-runtime, signallab-vboard, signallab-ctl, signallab-load
```

> aside positive
> **Why:** on QNX almost everything outside the microkernel is a process, drivers included.
> `pidin` shows each thread with its scheduling policy and priority; you will use it in part 1 to
> see the monitoring loop at `SCHED_FIFO` priority 20. Devices are paths that a *resource
> manager* serves: SignalLab's virtual I/O board will appear under `/dev/vboard` and
> `/dev/gpio`, the running loop under `/dev/signallab`.

### What you learned

- QNX SDP 8.0 builds a QNX 8.0 target image with `mkqnximage`; Studio's wizard does it for you
  and checks the PC first.
- The target is reachable over SSH (`ssh signallab-qnx`), and `uname` and `pidin` show what runs
  on it.
- SignalLab's real-time programs live on the target in `/data/signallab/bin`.

## Part 1: Before the Breakdown
Duration: 30:00

`REAL RECORDED DATA` `RECORDED DATA REPLAY` `VIRTUAL INDUSTRIAL I/O` `LIVE QNX EXECUTION` · *about 30 minutes*

*The bearing of motor M-01 sometimes stops the line without warning. The maintenance lead asks: "Could we have seen it coming days before, and protect the machine in time when we do?" You have vibration data of the same type of bearing, recorded until it failed.*

**You will learn** how to build a monitoring pipeline from signal-processing blocks, learn its
limits from healthy data, run it in real time on QNX 8.0, and how a `SCHED_FIFO` priority and a
hardware-style watchdog keep the protection alive.

**The data.** NASA's IMS bearing data set, test 2, bearing 1: a real bearing run at 2000 rpm for
about 164 hours until its outer race failed, one second of vibration at 20 kHz every ten minutes.
The codelab replays three parts of it back to back (`ims_m01_scenario.csv`):

| Replay | Part | Hours of the test |
|---|---|---|
| 0 – 30.7 s | healthy start (30 snapshots) | 5 – 10 |
| 30.7 – 51.2 s | early damage (20 snapshots) | 96 – 99 |
| 51.2 – 71.7 s | advanced damage (20 snapshots) | 157 – 160 |

**The method** uses no machine learning: the envelope of the vibration (2–8 kHz band) and the
energy around the outer-race defect frequency BPFO (about 236 Hz). Twice a limit learned from the
healthy start is an early warning, six times is critical.

### 1.1 Open the starter project

1. In the **Browser**, double-click **plant07_m01_start**. The **Pipeline** page opens.

![The starter: recording, envelope spectrum, BPFO band energy](01_01_starter.png)

**What you should see:** three blocks under **Blocks (run order)**: `rec` reads the recording in
frames of 2048 samples (102.4 ms), `env` computes the envelope spectrum, `bpfo` the energy of the
225–245 Hz band.

### 1.2 Add the early warning

*Nobody at the plant knows what "normal" is. You will learn it from the healthy start.*

1. Select **bpfo** in the block list. In the catalogue, double-click **Detect → Learned alarm
   limit**: a new block is added after the selected one, its input wired to `bpfo.out`.
2. In its settings: **Block id** `warning` (Enter), **Feature** `band_225_245`, **Factor** `2`,
   **Frames to raise** `3`, **Frames to clear** `6`. Click **Save**.

![warning: twice the learned limit, raised after 3 frames](01_02_warning.png)

> aside positive
> **Why:** a *Learned alarm limit* learns the 99.9 % quantile of the value on healthy data; the
> limit is the factor times that value. Three frames in a row keep a single spike from raising it.
> Settings are applied with **Save** (or when you select another block), so the pipeline is
> checked once, not at every keystroke.

### 1.3 Add the critical level

1. Select **warning** and double-click **Learned alarm limit** again.
2. **Block id** `critical`, input **in** = `bpfo.out`, **Feature** `band_225_245`, **Factor** `6`,
   **Frames to raise** `3`, **Frames to clear** `6`. **Save**.

![critical: the same energy, six times the limit](01_03_critical.png)

### 1.4 Connect the outputs

`VIRTUAL INDUSTRIAL I/O`

The outputs go to the virtual I/O board on the QNX target. In the catalogue, open **Output**.

1. **GPIO output** → `crit_led`, input `critical.alarm`, **GPIO** `17`, **Function**
   `critical LED (red)`, **On loss of control** `on`.
2. **GPIO output** → `buzzer`, input `critical.alarm`, GPIO `27`, Function `buzzer`, On loss of control `off`.
3. **GPIO output** → `warn_led`, input `warning.alarm`, GPIO `22`, Function
   `early warning LED (yellow)`, On loss of control `on`.
4. **Fan PWM** → `drive`, input `critical.alarm`; keep the defaults (83.3 % normal, 40 % when
   protecting and when control is lost).

> aside positive
> **Tip:** an input can take the output of any block, also of one further down the list: the
> block then moves below it by itself. On the **Data flow** tab you can drag from one block onto
> another to connect them.

![crit_led: red on the critical alarm, and on when control is lost](01_04_crit_led.png)

![The data flow of the finished pipeline](01_05_outputs.png)

> aside positive
> **Why:** *On loss of control* is the output's **safe state**: what the board writes when the
> loop can no longer run (the sensor stops, the data turns bad, deadlines are missed, the process
> dies). Here the LEDs light and the drive slows down to 40 %: the machine is protected, the
> operator is warned.

### 1.5 Learn the healthy baseline and replay the history on Windows

`REAL RECORDED DATA`

1. Next to **Learn baseline** at the bottom of the Pipeline page, set **290 frames** and click
   **Learn baseline**: the first 290 frames (29.7 s, the healthy part) are learned.
2. Click **Run on Windows**: the whole recording runs through the same C++ engine as on QNX, in
   about a second. The **Last run** tab plots the BPFO energy and shades the alarm intervals.

![History on Windows: the alarm intervals](01_06_run_windows.png)

The warning rises in the early damage (about 31 s into the replay), goes out for a moment and
comes back: the energy hovers just above the limit. A maintenance warning should not go away on
its own.

3. Select **warning**, tick **Latch**, **Save**; the same for **critical**. Run on Windows again.

![Latch: the alarm stays until acknowledged](01_07_latch.png)

![One alarm interval from the early damage on](01_08_run_latched.png)

Save the project with **File → Save** as `M01_bearing`.

### 1.6 Run it live on QNX

`RECORDED DATA REPLAY` `LIVE QNX EXECUTION` `VIRTUAL INDUSTRIAL I/O`

*Now the same pipeline runs on a real-time operating system while the recording streams in at its real rate.*

1. Open **Live**. **Run on**: `QNX 8.0 target (VirtualBox)`. The project shown next to it is the
   one that will run.
2. Click **Deploy and run**. Studio copies the pipeline and the recording to the target and starts
   `signallab-runtime` at `SCHED_FIFO` priority 20; the virtual board starts with it.

![Live on QNX 8.0, the healthy part](01_09_live_healthy.png)

The middle plot shows the monitored value (the BPFO energy) with both limits; the **Health** tile
shows it as a multiple of the early-warning limit (1.00× = at the limit).

![Early damage: the early warning, yellow LED on](01_10_live_warning.png)

![Advanced damage: critical, red LED, buzzer, the drive slowed down](01_11_live_critical.png)

**What you should see:** in the event strip *Running on QNX*, *ALARM raised: warning* about 31 s
in and *ALARM raised: critical* about 51 s in; on the virtual board GPIO22, then GPIO17 and GPIO27
light up. When the recording ends, the run ends; **Export events…** saves every event as CSV.

![The run ends with the recording](01_12_live_ended.png)

> aside positive
> **Why:** between second 30 and 31 of the replay lie 89 hours of the real test. Run over the
> whole test with limits learned from its first 3 hours, the same pipeline warns 68 hours and
> goes critical 58 hours before the failure, with no false alarm before hour 85
> ([PROJECTS.md](https://github.com/bugra-yildirim/qnx-signallab/blob/main/docs/PROJECTS.md#plant-07-the-live-demos)).

### 1.7 The watchdog: what if the program itself dies?

`INJECTED FAULT` `VIRTUAL INDUSTRIAL I/O`

*The maintenance lead asks: "And if the monitoring program crashes?"*

1. Click **Deploy and run** again; after a few seconds, click **Kill runtime (watchdog test)** in
   the **Safety test** box. Studio kills `signallab-runtime` on QNX with `SIGKILL`.

![Killed: the board's watchdog applies the safe outputs](01_13_kill.png)

**What you should see:** *RUNTIME KILLED · WATCHDOG → SAFE STATE* on top, *Board watchdog
tripped* in the events, the LEDs on and the drive at 40 %.

> aside positive
> **Why:** the loop *kicks* the board's watchdog at every step (default timeout: three frame
> periods plus 100 ms). When the kicks stop, the board, a separate QNX process, puts the outputs
> into their safe state on its own: the protection does not depend on the software being healthy.

### 1.8 Look inside the target, and why priority matters

`LIVE QNX EXECUTION` `INJECTED FAULT`

1. Deploy again and open the **QNX** page while the run is live. It shows the target's threads as
   `pidin` sees them, the runtime as a QNX service and the QNX system log.

![The loop thread at SCHED_FIFO 20, the system log, /dev/signallab](01_14_qnx_page.png)

The same from a terminal on the target:

```sh
pidin -p signallab-runtime              # rt-loop at priority 20, policy FIFO; telemetry and control lower
pidin -p signallab-vboard               # the virtual board's resource-manager threads
slog2info | grep signallab              # alarms and safe states in QNX's system log
cat /dev/signallab/health               # the running loop's one-line health
/data/signallab/bin/signallab-ctl status
```

2. Stop the run. Under **Priority under load** keep the values (4 busy threads at `SCHED_FIFO`
   15 for 9 s; the runtime at 20 and at 10) and click **Run experiment**. The pipeline runs twice
   on the target, above and below the load; it takes about a minute.

![Priority under load](01_15_priority.png)

**What you should see:** at priority 20 (above the load) the loop keeps every deadline and the
alarm comes as without load. At priority 10 (below the load) the loop gets no CPU while the load
runs, and the board's watchdog puts the outputs into their safe state.

> aside positive
> **Why:** with `SCHED_FIFO`, QNX always runs the ready thread of the highest priority. Above the
> load, the load cannot delay the loop at all; below it, the loop waits until the load is gone.
> The priority of a protection function matters as much as its algorithm. The numbers are on your
> screen; they are not printed here (QNX licence).

### What you learned

- You built a monitoring pipeline from signal-processing blocks, with no machine learning.
- You learned its limits from healthy data, made a warning and a critical level and latched them.
- The same pipeline ran on Windows on history and on QNX 8.0 in real time.
- `pidin`, `slog2info` and `/dev/signallab` show the loop on the target; a `SCHED_FIFO` priority
  and the board's watchdog keep the protection alive.

## Part 2: The Silent Sensor
Duration: 25:00

`REAL RECORDED DATA` `ACCELERATED REPLAY` `VIRTUAL INDUSTRIAL I/O` `LIVE QNX EXECUTION` · *about 25 minutes*

*Pump P-01 sends eight sensor values over the network from a field device. The maintenance team wants an AI model to notice anomalies early. You ask something else as well: what happens when the sensor sends bad data, or nothing at all?*

**You will learn** how a real-time loop reads rows from the network with sequence numbers, how a
read that waits only for a bounded time turns a silent sensor into a safe state, and why the safe
state comes from rules, not from the model.

**The data.** The Skoltech Anomaly Benchmark (SKAB), experiment `valve1/1`: a water-circulation
rig with vibration, current, pressure, temperature, voltage and flow, one row per second, with a
labelled valve fault (rows 572–973). Studio's **Data feed** plays the field device: it sends each
row as a UDP datagram with a sequence number, 10 rows per second, **10 times faster than
recorded**.

**The model.** A 1-D convolutional autoencoder trained in PyTorch and exported to ONNX. It tries
to reproduce the last 60 rows; the worse it does, the higher its score. When the score stays over
a limit learned from the first 400 rows for 5 rows, it raises an **experimental maintenance
advisory**. It does not stop the pump.

| Over the 34 SKAB experiments | |
|---|---|
| F1 | 0.77 |
| Anomalies found | 33 of 34 |
| False alarm rate | high: the model calls anything it has not seen before anomalous, so it only advises |

### 2.1 Open the pump project

1. In the **Browser**, double-click **plant07_p01_pump**.
2. Select **pump**: a **UDP rows** source on port 5181 that expects eight named channels;
   **Timeout** 1 s (no new row for that long is a silent sensor), **Start-up wait** 120 s (the
   wait for the first row).

![pump: UDP rows](02_01_pump.png)

3. Select **ae**: the ONNX model is stored inside the project. SignalLab's own C++ interpreter
   runs it, the same on Windows and on QNX; no ONNX Runtime on the target.

![ae: the ONNX model](02_02_model.png)

4. Select **advisory**: a learned limit on the model's score, factor 4/3, 5 rows to confirm.

![advisory: the learned limit on the score](02_03_advisory.png)

The other blocks: `link` raises a latched fault when more than 50 rows are lost; `advisory_led`
is GPIO22 (yellow), `fault_led` GPIO17 (red); `drive` is the pump's PWM (unchanged by the
advisory, 40 % only in the safe state). The project's runtime settings make one bad row enough
for the safe state.

### 2.2 Run it on QNX and start the data feed

`ACCELERATED REPLAY` `LIVE QNX EXECUTION`

1. **Live**, **Run on** the QNX 8.0 target, **Deploy and run**. The runtime starts and waits for
   the first row; the **Data feed** panel tells you how long it will wait.

![The runtime waits; the data feed is ready](02_04_waiting.png)

2. Click **Start feed**: the rows of `skab\valve1\1.csv`, which the installer brought, go out one
   by one, always from the first row.

![A short false advisory first](02_05b_false.png)

![The valve fault: maintenance advisory, yellow LED](02_05_advisory.png)

**What you should see:** about 48 s in, a short advisory that goes out again: the model's false
alarm. The real one comes about 58 s in, half a second after the fault starts (5 rows to confirm).

> aside positive
> **Why:** the model calls anything it has not seen before anomalous, and its first warning comes
> before the fault. That is why it only advises and does not stop the machine. Stopping is for rules.

### 2.3 Bad data

`INJECTED FAULT`

1. While the advisory is on, click **Inject NaN**: the next row carries "not a number" in its
   first channel.

![One bad row: SAFE STATE · BAD DATA](02_06_baddata.png)

**What you should see:** *SAFE STATE · BAD DATA*; *INJECTED FAULT: NaN in Accelerometer1RMS*
and *SAFE STATE: bad data* in the events; the red LED on and the drive at 40 %.

2. Click **Acknowledge**: the safe state ends and the advisory comes back as the rows go on. On
   the target the same is `signallab-ctl ack`, a `devctl()` on `/dev/signallab/ctl`.

### 2.4 The silent sensor

`INJECTED FAULT`

1. Click **Stop sending**: the sender goes silent.

![The sensor stopped: SAFE STATE · SENSOR DATA STOPPED](02_07_timeout.png)

**What you should see:** after about a second *SAFE STATE · SENSOR DATA STOPPED*, and *sensor
data stopped* in the **Safety** tile. The board's watchdog does not trip: the loop goes on and
its own rule brings the safe state.

> aside positive
> **Why (QNX):** the dangerous failure of a monitoring system is data that stops quietly: the last
> value keeps looking normal. SignalLab's loop never waits forever. Here the **UDP rows** source
> waits for the next row only as long as its **Timeout** (1 s, a `select()` with a time limit):
> when nothing arrives, the read returns, the loop knows the sensor is silent and its rule brings
> the safe state, while the loop itself keeps running (so the board's watchdog stays quiet). The
> sequence numbers count lost, repeated and late rows as well. The virtual I/O board's own sensor
> (the fan pipelines' **Sensor stall** fault) gets the same guard from QNX itself: its blocking
> read, a message to the board's resource manager, carries a **kernel timeout** (`TimerTimeout()`
> on the send and reply states), and the board's `io_unblock` handler releases it.

2. **Export events…** saves the run's events as CSV; **Stop** ends the run.

![The run's events](02_08_ended.png)

### 2.5 The time budget

Each row has 100 ms (10 rows per second). While the run is live, the **Loop time** tile shows
how long one step takes, the model included, and the **Jitter** tile how regular the steps are.
Compare them with the 100 ms budget on your own target.

### 2.6 Do Windows and QNX decide the same?

1. **Run on**: **Windows simulator (no QNX)**, **Deploy and run**, **Start feed**.

![The same pipeline on the Windows simulator](02_09_windows.png)

**What you should see:** the false advisory, the advisory and the safe states at the same rows as
on QNX. Export the events and compare: the decisions are identical, row for row; the values agree
to floating-point rounding.

### What you learned

- Rows from the network, with sequence numbers, feed a real-time loop on QNX.
- A PyTorch model in ONNX runs on QNX in SignalLab's own interpreter, and its false alarms show
  why it only advises.
- Bad data and a silent sensor bring the safe state through the runtime's rules; a read that waits
  only for a bounded time makes the silent sensor detectable (on the board's sensor, a QNX kernel
  timeout).
- `signallab-ctl ack` acknowledges through `devctl()`; Windows and QNX make the same decisions.

## Part 3: Your own rule
Duration: 15:00

`REAL RECORDED DATA` `ACCELERATED REPLAY` `LIVE QNX EXECUTION` · *about 15 minutes*

*The pump's operators know their machine. "When the valve sticks, the flow drops below 31 litres per minute," one of them says. "We would like that rule on its own LED, next to the AI's advisory."*

**You will learn** how to write a rule of your own with the **Formula** block, connect it to an
output, run it on QNX and tune it while it runs.

### 3.1 Write the rule

1. Open **plant07_p01_pump** and select **pump**.
2. In the catalogue, double-click **Features → Formula**: a block is added after `pump`, its
   input wired to `pump.out`.
3. **Block id** `low_flow`, **Formula** `[Volume Flow RateRMS] < 31`. **Save**.

![A Formula block on the pump's channels](03_01_formula.png)

A formula reads the input's values by name. Names with spaces go in brackets, so
`[Volume Flow RateRMS]`; `x` is the first value and `x0`, `x1`, … the values by position. It has
`+ - * / % ^`, comparisons (1 when true, 0 when false), `and`, `or`, `not`, and the functions
`abs`, `sqrt`, `exp`, `log`, `min`, `max`, `clamp(x, lo, hi)`, `if(c, a, b)` and more. Its
**value** output is the result, its **alarm** output is active while the result is not 0.

4. Make a typo on purpose: `[Volume Flow Rate] < 31`, **Save**.

![A misspelt name: where, and what the input has](03_02_formula_error.png)

**What you should see:** under the pipeline *unknown name 'Volume Flow Rate' at column 2; the
input has: Accelerometer1RMS, …*. The formula is checked when the pipeline loads, never in the
middle of a run. Correct it.

> aside positive
> **Why:** the formula is parsed once, when the pipeline is loaded, into a small program; at every
> step it runs without allocating memory, so it is safe in the real-time loop. The same C++ runs
> on Windows and on QNX.

### 3.2 Latch it and give it an LED

1. Select **low_flow** and add **Detect → Threshold alarm**: `rule`, input `low_flow.value`,
   **Threshold** `0.5`, **Frames to raise** `2`, **Latch** on. **Save**.
2. Add **Output → GPIO output**: `rule_led`, input `rule.alarm`, **GPIO** `24`, **Function**
   `low flow LED (blue)`. **Save**.

![The rule latches an alarm on its own LED](03_03_rule_outputs.png)

![The data flow with the rule](03_04_flow.png)

### 3.3 Run it on QNX

1. **Live**, **Run on** the QNX 8.0 target, **Deploy and run**, then **Start feed**.

![The rule fires in the valve fault](03_05_rule_live.png)

**What you should see:** the AI's short false advisory about 48 s in, then its advisory, and
about 63 s in the low-flow rule: GPIO24 lights and stays on. In this recording the flow drops
below 31 only during the valve fault, so the rule never raises a false alarm. A rule that knows
the machine and a model that knows the data complement each other.

### 3.4 Tune it while it runs

The threshold is a *tunable* parameter: it can change on the running loop, without a redeploy.
Note what it acts on: the formula's output, 1 while the flow is below 31 and 0 otherwise. A
threshold above 1 therefore switches the rule off, and 0.5 switches it on again.

1. **Deploy and run** again and **Start feed**. Before the valve fault (about 55 s in), set the
   threshold to 2: in Studio, **Tune while running** on the Live page, `rule · threshold`, `2`,
   **Apply**. Or on the target, through the runtime's resource manager:

   ```sh
   /data/signallab/bin/signallab-ctl set rule threshold 2
   /data/signallab/bin/signallab-ctl status
   ```

   **What you should see:** the valve fault comes and the AI advisory lights GPIO22, but GPIO24
   stays off: the rule cannot fire.
2. While the flow is still low (the fault lasts until about 97 s), set it back:

   ```sh
   /data/signallab/bin/signallab-ctl set rule threshold 0.5
   ```

   **What you should see:** two rows later the rule fires, and GPIO24 lights and stays on
   (latched) until you acknowledge it.

> aside positive
> **Why (QNX):** `signallab-ctl` sends a `devctl()` to `/dev/signallab/ctl`, a path that the
> running `signallab-runtime` serves as a QNX resource manager. The loop picks the new value up
> at its next step; it never waits for the command.

### What you learned

- The **Formula** block turns your own rule into a value and an alarm, checked when it loads and
  run without allocating, the same on Windows and QNX.
- A rule, a latch and an output make a protection of your own on the virtual I/O board.
- Tunable parameters change on the running loop through `devctl()`.

## Part 4: Your own QNX program
Duration: 25:00

`LIVE QNX EXECUTION` · *about 25 minutes*

*The control room wants a second, independent watcher on the controller: a small program that reports every change of the bearing monitor's state. It must not be able to slow the monitor down, and it must not need the monitor's privileges.*

**You will learn** how to build a program for QNX 8.0 on Windows with the SDP's `qcc`, copy it to
the target and run it, and how a QNX program talks to a running resource manager with `open()`
and `devctl()`: QNX message passing, with the kernel carrying the messages.

**What you need:** parts 0 and 1, and SignalLab's source: on the repository page, **Code →
Download ZIP** (unpack it, for example to `C:\src\qnx-signallab`) or
`git clone https://github.com/bugra-yildirim/qnx-signallab`.

### 4.1 The program

`examples/qnx/plant_watch.c` is about 60 lines of plain C. The heart of it:

```c
#include <devctl.h>
#include "signallab/qnx_device.h"   /* the runtime's devctl() interface, plain C */

const int fd = open(SIGNALLAB_DEVICE "/status", O_RDONLY);   /* /dev/signallab/status */
for (;;) {
    struct signallab_status s;
    const int rc = devctl(fd, DCMD_SIGNALLAB_STATUS, &s, sizeof s, NULL);
    if (rc != EOK) break;                       /* the run has ended */
    if (s.state != last) { /* print the time, the state and the pipeline */ }
    usleep(every_ms * 1000);
}
```

> aside positive
> **Why (QNX):** `/dev/signallab` is not a file. The running `signallab-runtime` registered that
> path with QNX's process manager as a *resource manager*. `open()` finds the server that owns
> the path and connects to it; `devctl()` is a message to that server (`MsgSend()` underneath),
> and the program is blocked until the reply fills `s`. The runtime's `dev-signallab` thread
> answers; the real-time loop (`rt-loop`) never waits for it.

### 4.2 Build it with qcc

1. Open **Command Prompt** (not PowerShell) and set up the SDP's environment:

   ```bat
   %USERPROFILE%\qnx800\qnxsdp-env.bat
   cd /d C:\src\qnx-signallab
   ```

2. Build for QNX 8.0 on x86_64:

   ```bat
   qcc -Vgcc_ntox86_64 -Wall -I include -o plant_watch examples\qnx\plant_watch.c
   ```

**What you should see:** no messages, and a new file `plant_watch` next to the `examples` folder:
a QNX 8.0 x86_64 program, built on Windows.

> aside positive
> **Why (QNX):** `qcc` is the SDP's compiler driver; `-Vgcc_ntox86_64` picks GCC for the
> `x86_64` QNX target ("nto" is QNX's Neutrino kernel). The same toolchain builds SignalLab's own
> QNX programs (`cmake/toolchains/qnx.cmake`).

### 4.3 Run it next to the monitor

`LIVE QNX EXECUTION` `RECORDED DATA REPLAY`

1. Copy the program to the target (the `signallab-qnx` name is the SSH entry of part 0.6) and
   make it executable there (`scp` copies a file from Windows without its execute permission):

   ```bat
   scp plant_watch signallab-qnx:/data/
   ssh signallab-qnx chmod +x /data/plant_watch
   ```

2. In Studio, open **plant07_m01_bearing** and **Deploy and run** it on the QNX target, as in
   part 1.
3. Start the watcher on the target:

   ```bat
   ssh signallab-qnx /data/plant_watch
   ```

**What you should see:** a line at the start and a line at each change of state, for example:

```
watching /dev/signallab every 500 ms
    1.5 s  normal      plant07_m01_bearing  value 1.91e-05
   32.2 s  ALARM       plant07_m01_bearing  value 0.000313
```

When you click **Acknowledge** in Studio, or **Stop**, it reports that too; when the run ends
it prints *the run has ended* and exits. `Ctrl+C` stops it at any time.

4. In a second terminal, look at the two programs side by side:

   ```bat
   ssh signallab-qnx "pidin -p plant_watch; pidin -p signallab-runtime"
   ```

**What you should see:** `plant_watch` at priority `10r` (round robin, the default for a program
you start), mostly in `NANOSLEEP`; the runtime's `rt-loop` at `20f` (`SCHED_FIFO` 20).

> aside positive
> **Why (QNX):** the watcher runs at a lower priority than the loop, so it can never take the CPU
> from it, and it reaches the loop only through messages that the loop's own lower-priority
> thread answers. A crash of the watcher cannot touch the monitor: it is another process, in its
> own address space. That is the microkernel's fault isolation, used on purpose.

### 4.4 See the connection and the channels

`LIVE QNX EXECUTION`

The messages of 4.1 leave traces that you can look at. While the watcher runs, open a shell on
the target (`ssh signallab-qnx`) and look at both ends:

```sh
pidin -p plant_watch fds                         # the watcher's files and connections
pidin -p signallab-runtime channels              # where the runtime's threads receive messages
pidin -p signallab-runtime -F "%b %h %p %J %B"   # its threads: id, name, priority, state, blocked on
```

**What you should see** (your process ids differ; shortened):

```
     pid name
  761878 data/plant_watch
           3  745490 r-        0 /dev/signallab/status

  745490   1 nallab/bin/signallab-runtime
                00000001: flags 00001000 PulseQ 0 SendQ 0 ReceiveQ 1 ReplyQ 0 Type -
                00000002: flags 0000004a PulseQ 0 SendQ 0 ReceiveQ 1 ReplyQ 0 Type -

tid thread name          prio STATE          Blocked
  1 rt-loop               20f RECEIVE        1
  2 control               18f SIGWAITINFO
  3 telemetry             18f NANOSLEEP
  4 dev-signallab         10f RECEIVE        2
```

> aside positive
> **Why (QNX):** the watcher's file descriptor 3 is a *connection* to another process: the
> second number is the process id of `signallab-runtime`, the server that `open()` found for
> `/dev/signallab/status`. On the other end, the runtime has two *channels*, the places where its
> threads wait for messages. On channel 1, `rt-loop` waits for the pulse of its timer, one per
> frame (a QNX timer that sends a pulse, received with `MsgReceivePulse()`). On channel 2,
> `dev-signallab` waits for the messages to `/dev/signallab`, your `devctl()` among them. Both
> threads are `RECEIVE` blocked: they use no CPU until a pulse or a message arrives, and each
> arrival makes exactly the thread that waits for it ready to run.

### 4.5 Your turn

- Watch faster: `ssh signallab-qnx "/data/plant_watch 100"`.
- Run the pump of part 2 and inject bad data: the watcher prints *SAFE STATE* with its cause.
- Extend the program: print `s.deadline_misses`, or acknowledge an alarm yourself with
  `devctl(fd, DCMD_SIGNALLAB_ACK, NULL, 0, NULL)` on `/dev/signallab/ctl`.
  `apps/ctl/main.cpp` (`signallab-ctl`) shows every command.

### What you learned

- `qcc -Vgcc_ntox86_64` builds a QNX 8.0 program on Windows; `scp` and `ssh` put it on the target
  and run it.
- A path under `/dev` can be a running program: a resource manager. `open()` and `devctl()` on it
  are QNX messages, answered by that program.
- `pidin` shows both ends: the client's connection (`fds`) and the server's channels
  (`channels`), with the threads that are `RECEIVE` blocked on them.
- Priorities and separate processes let a helper program share the controller with a real-time
  loop without endangering it.

## If something goes wrong
Duration: 3:00

The problems a reader of this codelab can meet, in the order of the parts, with what to do.

### Installing and creating the target (part 0)

| What you see | Why | What to do |
|---|---|---|
| *Windows protected your PC* when you start the installer | The installer is not signed | **More info**, then **Run anyway** |
| The QNX VM stops at *QNX v1.2d Boot Loader*, or Studio says the Windows hypervisor is on | Hyper-V, WSL 2, Docker Desktop or *Memory integrity* keep VT-x from VirtualBox, which falls back to a slow mode | In a Command Prompt as administrator: `bcdedit /set hypervisorlaunchtype off`, then **Restart** Windows. *Shut down* is not enough: with Fast Startup the old kernel comes back |
| A red ✗ under **What is needed** in **Create QNX target…** | Something is missing on the PC | The line says what to do. No SSH key: **Create key**. Address in use: choose another one in `192.168.56.x` |
| **Start VM** says VirtualBox refuses a saved state | The VM was saved, not shut down, and the saved state no longer fits | Let Studio discard the saved state; the target boots normally |
| The chain on **Target** shows an older `signallab-runtime` version | The target still has the programs of an earlier installation | **Target → Install / update programs** |

### SSH from a terminal (parts 0.6, 1.8, 3.4 and 4)

| What you see | Why | What to do |
|---|---|---|
| `Corrupted MAC on input` | Windows' own `ssh` and QNX's SSH server agree on a MAC that this client handles badly | Add the `MACs` line of part 0.6 to the `signallab-qnx` entry in `%USERPROFILE%\.ssh\config` |
| `kex_exchange_identification: Connection closed by remote host` on a new VM | On its very first boot the VM creates its SSH host keys but does not serve yet | Restart the VM once: **Target → Stop VM**, then **Start VM** (the wizard does this by itself) |
| `ssh: Could not resolve hostname signallab-qnx` | The SSH entry of part 0.6 is missing | Add it, or use `root@192.168.56.10` with `-o MACs=hmac-sha2-256-etm@openssh.com,hmac-sha2-256` |
| `REMOTE HOST IDENTIFICATION HAS CHANGED` | You built a new target with the same address | `ssh-keygen -R 192.168.56.10`, then connect again |

### Running (parts 1 to 3)

| What you see | Why | What to do |
|---|---|---|
| The pump's run ends before any row arrives | The runtime waits for the first row only for its **Start-up wait** (120 s) | **Deploy and run** again and click **Start feed** within two minutes |
| Windows Firewall asks whether Studio may use the network (part 2.6) | On the Windows simulator the pipeline receives the rows over UDP on this PC | **Cancel** is enough: it keeps the traffic on this PC |
| Studio cannot reach the runtime after **Deploy and run** | The VM is off, or the address on **Target** is not the VM's | **Target → Check**; start the VM, or correct the address |

### Your own QNX program (part 4)

| What you see | Why | What to do |
|---|---|---|
| `'qcc' is not recognized` | The SDP's environment is not set in this window | Run `%USERPROFILE%\qnx800\qnxsdp-env.bat` in the same **Command Prompt** (not PowerShell) |
| `fatal error: signallab/qnx_device.h: No such file or directory` | `qcc` runs outside the repository folder, or without `-I include` | `cd /d` to the folder with `include` and `examples`, and keep `-I include` |
| `/data/plant_watch: Permission denied` | `scp` copies the file without its execute permission | `ssh signallab-qnx chmod +x /data/plant_watch` |
| `plant_watch: /dev/signallab/status: No such file or directory (is a pipeline live?)` | `/dev/signallab` exists only while a run is live | **Deploy and run** in Studio first, then start the watcher |

## Clean up and learn more
Duration: 2:00

**Congratulations:** you designed two monitors on Windows, ran them in real time on QNX 8.0, showed that they fail safe, and wrote a QNX program of your own next to them.

### When you are done

1. In Studio, **Stop** the run on the **Live** page and **Stop VM** on the **Target** page.
2. To remove the target: in VirtualBox, right-click the VM (`signallab-qnx`), **Remove…**,
   **Delete all files**; then delete its folder `Documents\SignalLab\qnx_vm\signallab-qnx`.
   Remove the `Host signallab-qnx` entry from `%USERPROFILE%\.ssh\config` and run
   `ssh-keygen -R 192.168.56.10`.
3. To turn the Windows hypervisor on again (for WSL 2, Docker Desktop or Hyper-V): in a Command
   Prompt as administrator `bcdedit /set hypervisorlaunchtype auto`, then **Restart** Windows.
4. To remove SignalLab: **Settings → Apps → SignalLab 2.0.0 → Uninstall**. QNX SDP 8.0 is
   removed with QNX Software Center, if you no longer need it.

### Learn more in the QNX documentation

| Topic | Where it is used here |
|---|---|
| [The QNX OS microkernel](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.sys_arch/topic/kernel.html) and [interprocess communication](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.sys_arch/topic/ipc.html) | Why the loop, the board and your watcher are separate processes (parts 1 and 4) |
| [Thread scheduling](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.sys_arch/topic/kernel_SCHEDULING.html), [`sched_setscheduler()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/s/sched_setscheduler.html) | The loop at `SCHED_FIFO` 20 and the priority experiment (part 1.8) |
| [Message passing](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.getting_started/topic/s1_msg.html), [`MsgSend()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgsend.html), [`TimerTimeout()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timertimeout.html) | `devctl()` as a message (part 4), the board sensor's kernel timeout (part 2.4) |
| [Resource managers](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.getting_started/topic/s1_resmgr.html), [What is a resource manager?](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.resmgr/topic/overview.html), [`devctl()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/d/devctl.html) | `/dev/signallab`, `/dev/vboard`, `/dev/gpio` (parts 2 to 4) |
| [`mkqnximage`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/m/mkqnximage.html), [`qcc`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/q/qcc.html) | Building the target image (part 0) and your program (part 4) |
| [`pidin`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/p/pidin.html), [`slog2info`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/s/slog2info.html) | Looking inside the target (parts 0.6, 1.8 and 4.4) |

### Source

SignalLab is open source (MIT): [https://github.com/bugra-yildirim/qnx-signallab](https://github.com/bugra-yildirim/qnx-signallab). Questions and problems with this codelab: [https://github.com/bugra-yildirim/qnx-signallab/issues](https://github.com/bugra-yildirim/qnx-signallab/issues).
