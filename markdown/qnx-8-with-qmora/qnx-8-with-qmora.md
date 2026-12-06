id: qnx-8-with-qmora
title: Build, Run and Debug QNX 8.0 Programs on a Mac with qMora
summary: Go from a clean Apple Silicon Mac to QNX 8.0 running in QEMU with one click, then build, run and debug a QNX program on it, watch QNX's real-time scheduler under load, and let your AI coding assistant do the same.
categories: Getting Started, AI & ML
tags: beginner
platforms: QEMU, macOS
published: 2026-12-06
featured: false
status: published
authors: Javier Cristobal
feedback_link: https://github.com/qnx/codelabs/issues


# Build, Run and Debug QNX 8.0 Programs on a Mac with qMora

## Overview
Duration: 2:00

QNX's host tools run on Linux and Windows, not on macOS. [qMora](https://github.com/crjstobal/qmora) is a free, open-source (MIT) native Mac app that fills that gap: it installs QNX SDP 8.0 for you, runs QNX 8.0 targets in QEMU on your Mac, and lets you build, run and debug QNX programs from one window.

> **Note:** qMora is an independent project, not affiliated with or endorsed by QNX or BlackBerry. QNX is a trademark of BlackBerry Limited.

### What you'll learn

- How to install QNX SDP 8.0 and a first QNX 8.0 target on a Mac with one click
- How to create, build and run a QNX program on the target
- How to debug it on QNX with breakpoints
- How QNX priorities keep a control loop on time while the CPU is fully loaded
- How to let an AI coding assistant build and run code on your QNX target

### What you'll need

- A Mac with Apple Silicon (M1 or later) and macOS 26 or later
- A free myQNX account with a **QNX Everywhere** license (see the [Get a non-commercial QNX license](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/) codelab)
- About 8 GB of free disk space

Everything in this codelab was run on an M1 Max with macOS 27, starting from a Mac with no QNX on it.

---

## Install qMora
Duration: 1:00

1. Download the latest `qMora-<version>.dmg` from [github.com/crjstobal/qmora/releases/latest](https://github.com/crjstobal/qmora/releases/latest).
2. Open it and drag qMora to Applications. The app is signed and notarized, so macOS opens it without warnings.

![The qMora disk image in Finder: drag qMora to Applications](dmg.jpg)

3. Open qMora. The first launch explains what it is and lists everything it will install before it touches anything.

---

## Install QNX with one click
Duration: 10:00

Open **Setup** in the sidebar. It lists each step, what it is for, and whether it is already on your Mac:

- **Homebrew** and **QEMU**, the emulator that runs QNX
- A **Linux container** (Apple's `container` tool, Ubuntu 22.04 amd64 through Rosetta), because QNX's build tools are x86_64 Linux programs
- The **QNX Software Center** (installed headless) and your **QNX license**
- **QNX SDP 8.0**: the compiler, headers and libraries (about 3.6 GB)
- A first **QNX 8.0 target image** for QEMU, built with `mkqnximage`

![qMora Setup before installing anything QNX: license, SDK and target image still missing](setup-start.jpg)

Press **Install All**. qMora asks for your myQNX account once and keeps it in the macOS Keychain. The license key is optional: without it, qMora activates the license already deployed to your account.

Every command qMora runs appears in the log at the bottom of the window, so nothing is a black box. On a clean Mac the whole install took about 8 minutes.

![Setup at 100 percent: license activated, QNX SDP 8.0 installed in ~/qnx800 and the target image built](setup-done.jpg)

> **Note:** The last step, **Hardware acceleration**, is optional. Stock QEMU can't boot QNX 8.0 under Apple's hardware virtualization (hvf), so this step builds QEMU with a small patch that fixes it (about 3 to 9 minutes). Without it, the target runs under QEMU's software emulation, which is fine for everything in this codelab except the timing numbers.

---

## Start a QNX 8.0 target
Duration: 2:00

A **target** is a QNX 8.0 system for 64-bit ARM (aarch64le), emulated by QEMU. Setup created one called **Default**. You can make more with **+** next to Targets: pick a size (from 1 CPU and 512 MB to 4 CPUs and 2 GB, or your own values) and qMora builds the image and gives the target its own disk and SSH port, so several can run at once.

![The New Target sheet with four sizes: Small, Standard, Multicore and Custom](new-target.jpg)

1. Select **Default** in the sidebar and press **Start**.
2. Watch the QNX boot console. When SSH answers, qMora compiles a small test program, runs it on QNX and shows its output in green: that proves the whole chain (container, `qcc`, QEMU, SSH) works.
3. Press **Open Terminal** for a root shell on the target. Try `uname -a` and `pidin`.

![A QNX 8.0 target running on a Mac: booted in 7.9 seconds, 20 processes, 104 threads, and a test program's output](target-running.jpg)

---

## Create a project
Duration: 2:00

Press **+** next to **Projects**. Each template is a small program that shows one thing QNX does differently:

- **Hello QNX**: the system page, thread priorities and the clock
- **Message Passing**: a client and a server talking with `MsgSend`, `MsgReceive` and `MsgReply`
- **Resource Manager**: your own `/dev/qmora`, served by an ordinary process

![The New Project sheet with three templates: Hello QNX, Message Passing and Resource Manager](new-project.jpg)

Choose **Hello QNX**, keep **Default** as the target, and press **Create**.

> **Note:** **QNX Samples** in the same sheet opens a gallery of 49 official examples from QNX's GitHub and GitLab. Each card says whether it runs on the emulated target or only builds there, and **Import** downloads it with a recipe so qMora can build and run it.

![The QNX Samples gallery with official samples by category](samples-gallery.jpg)

---

## Build and run on QNX
Duration: 3:00

The project's files appear in the sidebar. Open `src/hello.c`.

- The editor runs `clangd` against the SDP's own headers, so the errors it shows are real QNX errors, not Linux ones.
- On the right, **QNX in this file** explains every QNX-specific call in the open file, such as `_syspage_ptr` and `pthread_getschedparam`.

Press **Run** (⌘R). qMora builds the program with `make` and `qcc -Vgcc_ntoaarch64le` in the container, copies it to the target and runs it there. The output comes back from QNX:

```
Hello from QNX 8.0.0 on QEMU_virt (host "default")
CPUs in the system page: 2
Process ..., main thread at priority 10 (round robin scheduling)
Clock tick: 1000 us
```

![The qMora editor with hello.c, the QNX in this file panel, and the program's output from QNX](editor-run.jpg)

Priority 10 with round-robin scheduling is QNX's default for a program started from a shell. Change something in `hello.c`, press **Run** again, and see the new output.

---

## Debug on QNX
Duration: 3:00

Create a second project from the **Message Passing** template and open `src/server.c`.

1. Click the line number of the `name_attach` call to set a breakpoint.
2. Press **Debug** (⌥⌘R). qMora starts QNX's `pdebug` on the target and drives the SDP's `ntoaarch64-gdb`.
3. The server stops at your breakpoint, on QNX. The call stack and variables appear in the panel below.
4. Use the toolbar to step over, into or out, or to continue.

![The message passing server paused at a breakpoint on name_attach, with the call stack and variables](debugger.jpg)

---

## Watch QNX keep a deadline under load
Duration: 5:00

This is what makes QNX a real-time OS: the highest-priority ready thread always runs, whatever else the machine is doing. qMora's **Lab** lets you see it.

Open **Real-time** under Lab and press **Run Experiment**. On your target:

- a **sensor** thread at priority 200 fires every millisecond and wakes a **control loop** with a QNX pulse (`MsgSendPulse`)
- the control loop measures how long it took to react, with `ClockCycles()`
- a busy thread on every CPU at priority 9 plays the part of an AI model hogging the machine

The experiment moves the control loop between priority 63 (above the load), 9 (the same as the load) and back:

![Results: at priority 63 with the load on, 1 microsecond on average and no deadline missed; at priority 9, most deadlines missed](realtime-results.jpg)

Same program, same load, two priorities. At 63, the loop answers in about a microsecond and never misses its 1 ms deadline (with hardware acceleration). At 9, it competes with the load and misses most of them.

Two more experiments are under Lab:

- **Kernel Trace** records every thread switch, pulse and interrupt with `tracelogger` and draws them on a timeline. Zoom in to see the sensor's pulse wake the control loop, which takes the CPU from the load.

![Kernel trace: every millisecond the sensor pulses the control loop, which preempts the load](kernel-trace.jpg)

- **Resilience** crashes a driver (a resource manager) on purpose. With QNX's High Availability Manager watching, it is back in about 21 ms, and every other process keeps running with the same PID.

![The Resilience lab: the driver restarted by ham in 21 ms while every other process kept its PID](resilience.jpg)

---

## Let your AI assistant work on QNX
Duration: 3:00

AI coding assistants know Linux far better than QNX: they reach for `epoll` and `eventfd`, which QNX doesn't have. Open **AI Assistants** under Learn:

1. **Connect** your assistant: Claude Code, Codex, Cursor, VS Code (GitHub Copilot), Windsurf, Gemini CLI, Claude Desktop or Zed. qMora edits the assistant's own settings and keeps a backup.
2. **Install the skill** `qnx-qmora`, which tells the assistant how QNX differs from Linux and when to use each tool.
3. Optionally, build the **QNX documentation index**: the SDP's 5,000+ pages, searchable on your Mac by keyword and by meaning (5 to 20 minutes, once). Nothing leaves your machine.

![The AI Assistants page: assistants to connect, the documentation index, the QNX skill and the twelve MCP tools](mcp-tools.jpg)

The assistant now has qMora's MCP server, with 12 tools: check what is installed, start a target, create, build and run projects, run commands on the target, list threads with their priorities, measure latency, list the samples, and search the docs. Try asking it:

```
Start my QNX target, create a message passing project, run it,
and show me the server's threads and their priorities.
```

---

## Congratulations
Duration: 1:00

You have:

- Installed QNX SDP 8.0 and a QNX 8.0 target on an Apple Silicon Mac with one click
- Built and run a QNX program on the target, and debugged one on QNX with breakpoints
- Watched QNX keep a 1 ms deadline under full CPU load, thanks to priorities
- Given your AI assistant tools to build and run code on QNX

### Where to go next

- The step-by-step version, with every command qMora runs underneath: [QNX 8.0 on an Apple Silicon Mac](https://javi.link/qnx-8-on-apple-silicon-mac/)
- qMora's source code, the QEMU patch for hardware acceleration, and the MCP server: [github.com/crjstobal/qmora](https://github.com/crjstobal/qmora)
- QNX's official samples: [github.com/qnx](https://github.com/qnx) and [gitlab.com/qnx](https://gitlab.com/qnx)
