id: opticnerve-oculix-qnx
title: Test a QNX 8.0 Screen from Your Laptop with OpticNerve and OculiX
summary: Learn how to put a small native agent on a Raspberry Pi 5 running QNX 8.0 so that OculiX, an open-source GUI test tool, can see its screen, click and type, and check the result, from a Windows, macOS or Linux laptop.
categories: Testing, AI & ML
tags: intermediate
platforms: Raspberry Pi 5
published: 2026-12-14
featured: false
status: published
authors: David Young
feedback_link: https://github.com/davidyoung8196504567-sudo/OpticNerve/issues

<!--
The master copy is docs/codelab/opticnerve-oculix-qnx.md in the OpticNerve repository; host/tools/codelab_sync.py
copies it to a qnx/codelabs checkout's markdown/opticnerve-oculix-qnx/, and the host tests check the two are the same.
Written 2026-11-18; published 2026-12-14; walked through on a fresh quick-start image by David on 2026-12-14 and 15,
and corrected step by step as he went (the commits of those days).
-->

# Test a QNX 8.0 Screen from Your Laptop with OpticNerve and OculiX

## Overview
Duration: 2:00

The HMI on an instrument cluster, an infusion pump or a factory panel is often tested by hand, tap by tap. GUI test tools that work this way on a desktop (finding a button by its picture, clicking it, reading the result) run on a desktop host and need a way to see and drive the target's screen.

In this codelab you give them that way in. You'll build **OpticNerve**, a small native agent for QNX 8.0. You'll put it on a Raspberry Pi 5 and drive the Pi's screen from your laptop with **OculiX**, the open-source successor of SikuliX.

The agent reads the display through QNX Screen and injects pointer and keyboard input through it. It serves both over VNC on port 5901. It also answers scripts on the target through a QNX resource manager, `/dev/opticnerve`, which can tell a test when the screen has settled. With it comes a **launcher panel**: a full-screen page of tiles for the image's apps that a viewer or a test can click. Both start with the Pi.

### What you'll learn

- How to build a QNX Screen application and a resource manager with `qcc`
- How to install the agent on a Pi 5, make it part of the image's startup with its launcher panel, and take it all off again
- How to run an OculiX test against a QNX screen, record one of your own in the OculiX IDE, and write a check in Java
- How to make a test wait for the screen instead of sleeping for a guessed time
- Optionally, how a Claude Code session on the target can watch your test runs for errors that never reach the screen
- Optionally, how to let the Pi 5's clock go up to 2400 MHz with a DVFS manager, and watch it on a power panel

### What you'll need

The parts list below says where to get each item. The next step, **Get the tools**, sets them up.

**Hardware**

| Item | What we used | Where to get it |
|---|---|---|
| Raspberry Pi 5 | 16 GB model | [raspberrypi.com](https://www.raspberrypi.com/products/raspberry-pi-5/) |
| Power supply | 27 W USB-C | [Raspberry Pi 27W USB-C Power Supply](https://www.raspberrypi.com/products/27w-power-supply/) |
| microSD card | 16 GB or larger (the image is 12.6 GB) | any brand |
| HDMI monitor and cable | 1920 x 1080 monitor; the Pi 5 has micro-HDMI ports | [Micro HDMI to HDMI cable](https://www.raspberrypi.com/products/micro-hdmi-to-standard-hdmi-a-cable/) |
| USB keyboard and mouse | for the Pi's own desktop; the mouse is also part of one workaround in [Known Issues And Workarounds](#11) | any |
| A laptop or desktop | Windows 11, which also builds the agent with the QNX SDP | |
| A microSD card reader | to write the image | any |

**Network**

- A **local network (LAN)** that both the Pi and your laptop are on, with DHCP. We used Ethernet for the Pi and Wi-Fi for the laptop.
- Your laptop must reach the Pi on TCP ports **22** (SSH) and **5901** (the OpticNerve agent's VNC port).

**QNX software (free for non-commercial use)**

| Item | What we used | Where to get it |
|---|---|---|
| QNX Everywhere account and non-commercial license | | [QNX Everywhere](https://www.qnx.com/products/everywhere/), [Get QNX](https://www.qnx.com/getqnx), and the codelab [Get a non-commercial QNX license](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/index.html) |
| QNX Software Center and QNX SDP 8.0 | SDP 8.0.5 on Windows 11 | [Install the QNX SDP](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.qnxsdp.quickstart/topic/install_host.html) |
| QNX 8.0 quick start target image for the Raspberry Pi 5 | image 20260902 | [Quick Start Target Image documentation](https://www.qnx.com/developers/docs/qnxeverywhere/com.qnx.doc.target_images/topic/qsti/intro.html) |

**Host software**

| Item | What we used | Where to get it |
|---|---|---|
| Raspberry Pi Imager | to write the image to the card | [raspberrypi.com/software](https://www.raspberrypi.com/software/) |
| Git, with Git Bash on Windows | Git for Windows; every command in this codelab runs in a Git Bash terminal | [git-scm.com](https://git-scm.com/download/win) |
| Python 3 | 3.14 | [python.org](https://www.python.org/downloads/) |
| Java 17 or newer | Eclipse Temurin 25 | [adoptium.net](https://adoptium.net/) |
| SSH client | the `ssh` in Git Bash | included in Git for Windows; Windows 11's [OpenSSH client](https://learn.microsoft.com/en-us/windows-server/administration/openssh/openssh_install_firstuse) also works for an interactive login |
| OculiX | QTB-11, the development build of OculiX 5.0.0 used in the demo video, with the TigerVNC client inside: the API jar (`oculixapi-5.0.0-qtb11-complete-win-...jar`, or `-lux`, `-mac`) and the IDE jar (`oculixide-...`) for recording and playing back tests | [OculiX QTB-11 release](https://github.com/davidyoung8196504567-sudo/OpticNerve/releases/tag/qtb-11) on the OpticNerve repository |
| OpticNerve | this codelab's source | [github.com/davidyoung8196504567-sudo/OpticNerve](https://github.com/davidyoung8196504567-sudo/OpticNerve) |
| A VNC viewer | optional, to watch the Pi's screen from your laptop | for example [TigerVNC](https://tigervnc.org/) |

**Optional, for the step "Going further: a Claude session that watches your tests"**

| Item | Where to get it |
|---|---|
| A Claude plan that includes Claude Code: Pro or higher (the free plan does not) | [Set up Claude Code](https://code.claude.com/docs/en/setup) |
| Claude Code on the Pi, at the build we used (2.1.228), and on your laptop if you want it there too | QNX's codelab [Use Claude Code on QNX Developer Desktop](https://qnx.github.io/codelabs/claude-code/index.html), and our [handoff file for Claude Code](https://github.com/davidyoung8196504567-sudo/OpticNerve/blob/main/docs/codelab/claude-handoff.md), which pins the builds |

---

## Get the tools
Duration: 30:00

### Set up the Pi

1. Get the QNX 8.0 quick start target image for the Raspberry Pi 5 as the [Quick Start Target Image documentation](https://www.qnx.com/developers/docs/qnxeverywhere/com.qnx.doc.target_images/topic/qsti/intro.html) describes.
2. Unpack the image before you write it. The QNX Software Center puts the image in the SDP's `images/rpi5` folder (for example `C:\Users\you\qnx800\images\rpi5`) as an archive in parts (`qnx_sdp8.0_rpi5_quickstart_20260902.tar.gz.0`, `.1`, `.2`), with a `README.md` and a script, `unpack_rpi5_image.sh`. The `README.md` says to run the script in that folder; it joins the parts and unpacks them into `rpi5/rpi5.img`, about 12.6 GB, so leave room on the disk.

    The script needs a Bash shell. If you have not installed Git for Windows yet, install it now from the link in the parts list (it brings Git Bash). Then open a **Git Bash** terminal: in the Start menu, type `Git Bash` and open it. Run these commands in that window, with your own SDP folder in the `cd` line (Git Bash writes `C:\Users\you` as `/c/Users/you`, or `~`):

    ```bash
    cd ~/qnx800/images/rpi5
    sh unpack_rpi5_image.sh
    ```

    The script prints one line as it starts unpacking, and nothing more until it ends:

    ```console
    rpi5/rpi5.img
    ```

    It takes about a minute on an SSD (57 s on our laptop), and several minutes on a hard disk. It is done when the `$` prompt comes back. Then check the image:

    ```bash
    ls -l rpi5/rpi5.img
    ```

    You should see one line with the size **12556199936** and the date Sep 2; your user name and the number after it will differ:

    ```console
    -rw-r--r-- 1 you 197121 12556199936 Sep  2 18:02 rpi5/rpi5.img
    ```

3. Write the image (`rpi5.img`) to the microSD card with Raspberry Pi Imager: under **Choose OS**, pick **Use custom** and select the image file.
4. Put the card in the Pi, connect the monitor, the network cable and, if you have them, a keyboard and mouse. Then connect the power supply. The Pi boots to QNX's desktop.
5. Find the Pi's address: the launcher shows it at the bottom left of the screen (`IP: ...`). Check that you can log in from your laptop:

    ```bash
    ssh qnxuser@192.168.1.50      # your Pi's address
    ```

    The first time you connect to the Pi, SSH does not know it yet and asks whether to trust it:

    ```console
    The authenticity of host '192.168.1.50 (192.168.1.50)' can't be established.
    ED25519 key fingerprint is: SHA256:...
    This key is not known by any other names.
    Are you sure you want to continue connecting (yes/no/[fingerprint])?
    ```

    Type `yes` and press Enter. SSH remembers the Pi, and asks only for the password from then on. (Each fresh image has its own key; if you write the card again, SSH warns that the key has changed. Then remove the old key with `ssh-keygen -R 192.168.1.50` and connect again.)

    The `qnxuser` password is in the image's documentation. Type `exit` to come back.

### Set up the laptop

1. Install the QNX Software Center and the QNX SDP 8.0 with your license, following [Install the QNX SDP](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.qnxsdp.quickstart/topic/install_host.html). On a Mac you can skip the SDP: it has no macOS version, so you'll use our prebuilt programs instead (see **Build the agent**).
2. Install Git (with Git Bash on Windows), Python 3 and Java 17 or newer from the links in the parts list. Open Git Bash (or a terminal on Linux or macOS) and check them.

    Run these checks, and every command from here on unless a step says otherwise, **on the laptop**, not on the Pi. If your terminal is still logged in to the Pi from the last step, its prompt shows `qnxuser@qnxpi`: type `exit` first, so that the prompt shows your laptop's name again.

    ```bash
    git --version
    python --version
    java -version
    ssh -V
    ```

    Each prints a version; yours may be newer. On our Windows laptop:

    ```console
    git version 2.56.0.windows.2
    Python 3.14.7
    openjdk version "25.0.4" 2026-07-21 LTS
    OpenJDK Runtime Environment Temurin-25.0.4+7 (build 25.0.4+7-LTS)
    OpenJDK 64-Bit Server VM Temurin-25.0.4+7 (build 25.0.4+7-LTS, mixed mode, sharing)
    OpenSSH_10.5p1, OpenSSL 3.5.9 29 Sep 2026
    ```

    If one says `command not found`, install that one and open a new Git Bash window. Java must be 17 or newer.

    On Ubuntu 24.04, `python` is not there by default (only `python3`). Install the package that adds the name:

    ```bash
    sudo apt install python-is-python3
    ```

3. Clone the repository:

    ```bash
    git clone https://github.com/davidyoung8196504567-sudo/OpticNerve.git
    cd OpticNerve
    ```

4. Install the Python packages the host tools use:

    ```bash
    python -m pip install cryptography Pillow
    ```

    It ends with `Successfully installed ...`, or `Requirement already satisfied: ...` for each package you already have. Two other lines are normal and need nothing from you: `Defaulting to user installation because normal site-packages is not writeable`, and a `[notice]` that a newer pip is available.

    On Ubuntu 24.04 this fails: pip isn't installed (`No module named pip`), and once it is, it refuses to install into the system's Python (`error: externally-managed-environment`). Install the same two packages from Ubuntu instead; the host tools work with its versions (checked with cryptography 41.0.7 and Pillow 10.2.0):

    ```bash
    sudo apt install python3-cryptography python3-pil
    ```

5. Download OculiX: the API jar of build QTB-11 for your laptop's system, from the [OculiX QTB-11 release](https://github.com/davidyoung8196504567-sudo/OpticNerve/releases/tag/qtb-11). It is a development build of OculiX 5.0.0 (not an official OculiX release; its source is the [`qtb-11` branch](https://github.com/davidyoung8196504567-sudo/Oculix/tree/qtb-11) of David Young's OculiX fork), the one the demo video was made with, and it carries the TigerVNC client inside, so it is the only jar you need. The first 12 digits of its SHA-256 are in its name:

    | System | Jar | SHA-256 |
    |---|---|---|
    | Windows | [`oculixapi-5.0.0-qtb11-complete-win-sha256-caa96c50f68b.jar`](https://github.com/davidyoung8196504567-sudo/OpticNerve/releases/download/qtb-11/oculixapi-5.0.0-qtb11-complete-win-sha256-caa96c50f68b.jar) | `caa96c50f68b3a07dd2c7575cf168d14ee043b3bfdbc93d32598c12e21542ad1` |
    | Linux | [`oculixapi-5.0.0-qtb11-complete-lux-sha256-badc6210bfff.jar`](https://github.com/davidyoung8196504567-sudo/OpticNerve/releases/download/qtb-11/oculixapi-5.0.0-qtb11-complete-lux-sha256-badc6210bfff.jar) | `badc6210bfffc8f86333a82b8d751caa9ad26f3a24392129e76f765d4b62e2db` |
    | macOS | [`oculixapi-5.0.0-qtb11-complete-mac-sha256-30e14ac375fc.jar`](https://github.com/davidyoung8196504567-sudo/OpticNerve/releases/download/qtb-11/oculixapi-5.0.0-qtb11-complete-mac-sha256-30e14ac375fc.jar) | `30e14ac375fc4b66ab9fc346597a21f2953a0906efbf69d00e06f91edb3a4537` |

    ```bash
    sha256sum oculixapi-5.0.0-qtb11-*.jar
    ```

    Download the OculiX IDE jar for your system too. The IDE is where you record a test by capturing the Pi's screen through its viewer and play it back, as in the demo video; it also runs the `.sikuli` tests in this repository's `host/ide-tests/`. Like the API jar, it carries everything it needs:

    | System | Jar | SHA-256 |
    |---|---|---|
    | Windows | [`oculixide-5.0.0-qtb11-complete-win-sha256-876e355ae347.jar`](https://github.com/davidyoung8196504567-sudo/OpticNerve/releases/download/qtb-11/oculixide-5.0.0-qtb11-complete-win-sha256-876e355ae347.jar) | `876e355ae347e9f964f870ec43180ab4cb966dca5b67cedb5e113a7237885b55` |
    | Linux | [`oculixide-5.0.0-qtb11-complete-lux-sha256-bc17499d3df6.jar`](https://github.com/davidyoung8196504567-sudo/OpticNerve/releases/download/qtb-11/oculixide-5.0.0-qtb11-complete-lux-sha256-bc17499d3df6.jar) | `bc17499d3df6f4358497d1885bcd90790b73d7de9159f89ff3d0d9e6b98bdd68` |
    | macOS | [`oculixide-5.0.0-qtb11-complete-mac-sha256-25dcabed937f.jar`](https://github.com/davidyoung8196504567-sudo/OpticNerve/releases/download/qtb-11/oculixide-5.0.0-qtb11-complete-mac-sha256-25dcabed937f.jar) | `25dcabed937f2f48fed4bb96f9dbb88b1b5e6fc553b0429ff7313315311a42de` |

    ```bash
    sha256sum oculixide-5.0.0-qtb11-*.jar
    ```

    Start the IDE with `java -jar` and the jar's path, for example `java -jar ~/Downloads/oculixide-5.0.0-qtb11-complete-win-sha256-876e355ae347.jar`. Leave it closed for now: run only one OculiX at a time on a desktop, the IDE or a test started from Git Bash, not both.

6. Set the environment for the rest of this codelab (Git Bash, Linux or macOS):

    ```bash
    export ON_HOST=192.168.1.50              # your Pi's address
    export ON_LOGIN_PASSWORD='...'           # the Pi's qnxuser password, also used for sudo
    export ON_VNC_PASSWORD='...'             # a new password for the agent's VNC port, at most 8 characters
    export CP="/path/to/oculixapi-5.0.0-qtb11-complete-win-sha256-caa96c50f68b.jar"   # the jar from step 5
    ```

> aside negative
>
> Type passwords into environment variables, not into commands. The OpticNerve tools pass them to the Pi on the SSH connection's input, never on a command line, so they don't show up in process lists or logs.

---

## Build the agent
Duration: 5:00

1. In Git Bash, in the repository's folder, set the SDP environment with the SDP's `qnxsdp-env.sh` (use your own SDP folder; `qnxsdp-env.bat` is for a Windows command prompt and does not set Git Bash's environment). Do this in each new Git Bash window you build in. Check that `qcc` is on your `PATH`:

    ```bash
    source ~/qnx800/qnxsdp-env.sh
    qcc -V
    ```

    `qcc -V` lists the compilers it has, among them `gcc_ntoaarch64le`, the one for the Pi.

2. Build for the Pi 5:

    ```bash
    cd agent
    make ARCH=aarch64le
    cd ..
    ```

    This gives you four programs in `agent/build/aarch64le/`:

    | Program | What it is |
    |---|---|
    | `opticnerve` | The agent and its subcommands |
    | `launch_panel` | The launcher panel: a tile for each app of the image's launcher, plus the demo panel and, when installed, the power panel |
    | `core_test` | The protocol and scheduling tests |
    | `demo_panel` | A small instrument panel to test against |

    Everything builds with `-std=c11 -Wall -Wextra -Werror`.

> aside positive
>
> **On a Mac, or without the SDP:** use the same programs, prebuilt, from the release [agent-0.1.1](https://github.com/davidyoung8196504567-sudo/OpticNerve/releases/tag/agent-0.1.1). Download its three files into the repository's folder, check them, and unpack:
>
> ```bash
> shasum -a 256 -c SHA256SUMS     # sha256sum -c SHA256SUMS on Linux and Git Bash
> tar -xzf opticnerve-0.1.1-pi5-aarch64le.tar.gz
> ```
>
> This gives you `agent/build/aarch64le/` as the build would, and `dvfs/build/aarch64le/` for **Going further: let the Pi 5 run at up to 2400 MHz** (skip the `make` there too). Everything else in this codelab is the same.

### What's QNX-specific in there

Take a minute to look at `agent/qnx/`:

- **`serve.c`:** one thread on a QNX dispatch loop (`dispatch_create()`). Network sockets arrive as select events (`select_attach()`). Screen's change notification, a timer and signals arrive as pulses (`pulse_attach()`). The display is read with `screen_read_display()`, and input is injected with `screen_inject_event()`.
- **`device.c`:** `/dev/opticnerve`, a resource manager (`resmgr_attach()`) on the same loop. It serves status, wait and capture requests alongside the VNC clients, with no locks.
- **`cli.c`:** the subcommands you'll use below. Each sends a `devctl()` message to the agent through `/dev/opticnerve` and gives up after a time limit.
- **`agent/demo/launch_panel.c`:** reads the image's launcher configuration and draws the tiles as a Screen window; icons are loaded with `libimg` (`img_load_file()`). A tile starts its app as the image's own launcher would.

---

## Install it and make it part of the Pi's startup
Duration: 6:00

1. Install the agent. This copies it, the launcher panel and the panel's icon to `/data/opticnerve/`, and sets the agent's VNC password:

    ```bash
    python host/tools/opticnerve_deploy.py install
    ```

    The script prints the SHA-256 of each file it installed. Keep them with your test results, so you always know which build was tested.

2. Copy the demo panel to the Pi. The launcher panel shows a tile for it when it's there:

    ```bash
    scp agent/build/aarch64le/demo_panel qnxuser@$ON_HOST:/data/home/qnxuser/
    ssh qnxuser@$ON_HOST 'chmod +x /data/home/qnxuser/demo_panel'
    ```

3. Make the agent and the launcher panel start with the Pi:

    ```bash
    python host/tools/opticnerve_deploy.py boot on -logintimeout=0
    ```

    This adds two lines near the end of the image's startup script, `/system/etc/startup/post_startup.sh`. They run `/data/opticnerve/etc/boot.sh` once Screen is up, which starts the launcher panel over the image's own launcher, then the agent. The command prints the change as a diff and keeps the script as it was in `post_startup.sh.orig-opticnerve`. `-logintimeout=0` gives you as long as you like to type the VNC password into a viewer, which is handy on a test bench. Without it, a login has 60 seconds.

4. Restart the Pi, from its power supply or over SSH (QNX's `shutdown` restarts by default, and `sudo` asks for the `qnxuser` password):

    ```bash
    ssh -t qnxuser@$ON_HOST sudo shutdown
    ```

    About half a minute later the monitor shows the OpticNerve launcher. Check what came up:

    ```bash
    python host/tools/opticnerve_deploy.py boot
    python host/tools/opticnerve_deploy.py status
    ```

    `boot` shows the startup lines and whether a launcher panel is running. `status` shows the agent's version, process ID, display and clients.

> aside negative
>
> **If the Pi doesn't come back on the network:** look at the address at the top right of the launcher on the monitor. After one of our restarts over SSH, the Pi came up with an address starting with `169.254`, which means it got none from the router, and plugging the Ethernet cable in again didn't help. Switching its power off for 10 seconds and on again did. We don't know the cause, so restart over SSH only when you can reach the Pi's power supply.

> aside positive
>
> **What starts at boot:** the agent, as root because reading the display and injecting input need it, listening on port 5901; and the launcher panel, full screen, with a tile for each app of the image's launcher plus the demo panel (and the power panel, when you install it in **Going further: let the Pi 5 run at up to 2400 MHz**). A click on a tile, from the Pi's mouse, a viewer or a test, starts that app. Everything lives in `/data/opticnerve/`. The two lines in the startup script are the only change outside it, and `python host/tools/opticnerve_deploy.py boot off` takes them out again.

---

## See the screen
Duration: 2:00

Point any VNC viewer at your Pi's address, port `5901`, and log in with your VNC password. You should see the Pi's monitor, with the OpticNerve launcher on it.

![The OpticNerve launcher on the Pi 5, as a VNC viewer shows it: the image's apps, the demo panel and the power panel](launcher.png)

- The agent draws its own pointer arrow in your viewer, exactly where your clicks land.
- Click a tile to open an app.
- Your laptop keeps Alt+Tab for itself, so the launcher's hint line gives you a chord instead. To switch apps on the Pi, hold **Q** and tap **N**. To close the selected app, hold **Q** and **N**, then press **X**.

Or grab one frame with the snapshot tool from the repository:

```bash
python host/tools/vnc_snapshot.py $ON_HOST:5901 "$ON_VNC_PASSWORD" frame.png
```

Open `frame.png`. The agent sends 32-bit pixels read straight from the display, so what you see is exactly what the monitor shows. That's what lets a test compare pixels.

---

## Run your first OculiX test
Duration: 6:00

1. Start the demo panel over SSH:

    ```bash
    ssh qnxuser@$ON_HOST 'cd /data/home/qnxuser; nohup ./demo_panel 600 > demo.log 2>&1 < /dev/null &'
    ```

    A full-screen panel appears on the monitor:
    - three buttons, **+1**, **RESET** and **LAMP**;
    - a counter;
    - a lamp;
    - a text line.

    ![The demo panel, fresh: count 0, the lamp green, an empty text line, and the +1, Reset and Lamp buttons](demo-panel.png)

    It closes itself after 600 seconds. The launcher has a tile for it too, but a test starts it over SSH so that it begins from a known state (count 0, lamp green, no text), whatever ran on the Pi before. You can keep a VNC viewer open to watch: the viewer and the test take turns at the Pi's input. Leave the viewer's mouse alone while the test runs, though, because moving it moves the Pi's pointer under the test.

2. Run the demo test from the repository root:

    ```bash
    java -cp "$CP" host/demo/DemoTest.java $ON_HOST "$ON_VNC_PASSWORD" demo-out -slow
    ```

    Watch the monitor:
    - OculiX finds **RESET** by its picture and clicks it;
    - it clicks **+1** three times;
    - it checks the counter pixel by pixel against `host/demo/ref/count_3.png`;
    - it switches the lamp.

    Each step prints `PASS` or `FAIL`, and the screenshots go to `demo-out/`.

3. Run it again with `-fail`. One check now expects the wrong count, so you can see what a caught failure looks like.

Between steps, the test doesn't sleep. It asks the agent on the Pi to wait until the screen has settled, and prints how long that took:

```
     opticnerve wait: quiet 41 (0.3 s)
```

---

## Record a test in the OculiX IDE
Duration: 10:00

The demo video's test was written in the OculiX IDE: you capture pictures of the Pi's screen from a viewer, and OculiX finds them again when the test runs. Here you record a short test of the demo panel and play it back.

1. Start the demo panel again if it has closed (step 1 of the last section), and set the IDE jar's path from step 5 of "Set up the laptop":

    ```bash
    export IDE="$HOME/Downloads/oculixide-5.0.0-qtb11-complete-win-sha256-876e355ae347.jar"   # or -lux, -mac
    ```

2. Switch off the pointer arrow the agent draws for viewers, so that it doesn't end up in your captures:

    ```bash
    python host/tools/opticnerve_deploy.py pointer off
    ```

3. Copy the template test, and start the IDE from the same Git Bash, so that it has `ON_HOST` and `ON_VNC_PASSWORD`. `-Dsun.java2d.uiScale=1` keeps it, and the viewer it opens, at 100 % scale, so that your captures match the Pi's pixels even when Windows scales the display:

    ```bash
    cp -r host/ide-tests/Template.sikuli MyFirst.sikuli
    mv MyFirst.sikuli/Template.py MyFirst.sikuli/MyFirst.py
    java -Dsun.java2d.uiScale=1 -jar "$IDE" &
    ```

    The IDE opens on its welcome page, with a menu bar down its left side (**File**, **Edit**, **Run**, **View**, **Tools**, **VNC**).

    ![The OculiX IDE (QTB-11) on its welcome page, with its menu down the left side](ide-welcome.png)

4. Open a viewer on the Pi from the IDE: **VNC > Configure viewer...**, then **Add**. Give it a **Name** (`Pi`), set **VNC host** to your Pi's address and **VNC port** to `5901`, leave **Password** empty (the viewer asks for it), and click **Open viewer**. Type your VNC password. The viewer shows the demo panel. Next time, **VNC > Open Pi** opens it straight away.
5. Open the test: **Open script** on the welcome page (Ctrl+O), and choose the `MyFirst.sikuli` folder.
6. Record the test. In the viewer, click **+1** three times so that the counter shows 3. Then, in the IDE, replace the line `pass` with these lines, capturing each picture where the line has `<capture>`: put the cursor there, choose **Tools > Capture** (Ctrl+Shift+2), and drag a box around that part of the viewer.

    ```python
    reset = <capture: the RESET button>
    plus = <capture: the +1 button>
    three = <capture: the counter showing 3>
    click_on(reset)
    for i in range(3):
        click_on(plus)
    check("the counter shows 3", vnc.exists(three, 5) is not None)
    click_on(reset)
    ```

    One capture per line: the IDE names each picture after the word before the `=` (`reset.png` and so on).

    ![The OculiX IDE with MyFirst.py open: the three captures shown in the script, Reset, +1 and the counter showing 3](ide-test.png)

7. Click **RESET** in the viewer, save (**File > Save**, Ctrl+S), take your hand off the viewer's mouse, and choose **Run > Run** (Ctrl+R). The pointer moves on the Pi's screen as a hand would: RESET, +1 three times, RESET. The IDE's message area ends with:

    ```console
    PASS the counter shows 3
    ALL PASSED
    ```

8. Close the viewer and the IDE, then play the test back from Git Bash, without the IDE open (run one OculiX at a time on a desktop):

    ```bash
    java -jar "$IDE" -r MyFirst.sikuli
    ```

9. Switch the pointer arrow back on: `python host/tools/opticnerve_deploy.py pointer on`.

The tests of the demo video are in `host/ide-tests/` (`PowerBoost.sikuli`, `RaceTest.sikuli`); its [README](https://github.com/davidyoung8196504567-sudo/OpticNerve/blob/main/host/ide-tests/README.md) has the rules we write IDE tests by.

---

## Write a check of your own
Duration: 8:00

Create `MyCheck.java` in the repository root:

```java
import java.io.File;
import javax.imageio.ImageIO;
import org.sikuli.script.Match;
import org.sikuli.script.Pattern;
import org.sikuli.vnc.VNCScreen;

public class MyCheck {
    public static void main(String[] a) throws Exception {
        // Offer only VNC authentication (configuration used with OpticNerve)
        Object p = Class.forName("com.tigervnc.rfb.SecurityClient").getField("secTypes").get(null);
        p.getClass().getMethod("setParam", String.class).invoke(p, "VncAuth,None");

        VNCScreen s = VNCScreen.start(a[0], 5901, a[1], 10, 1000);
        try {
            // Cut the +1 button out of the live screen and use it as the pattern to find
            File plus = new File("plus.png").getAbsoluteFile();
            ImageIO.write(s.capture(160, 700, 420, 200).getImage(), "png", plus);

            var before = s.capture(160, 280, 700, 180).getImage();     // the counter
            Match m = s.exists(new Pattern(plus.getPath()).similar(0.9), 3);
            if (m == null) { System.out.println("FAIL +1 not found"); return; }
            System.out.println("PASS found +1, score " + m.getScore());
            s.click(m);
            Thread.sleep(700);
            var after = s.capture(160, 280, 700, 180).getImage();

            boolean changed = false;
            for (int y = 0; y < before.getHeight() && !changed; y++)
                for (int x = 0; x < before.getWidth() && !changed; x++)
                    changed = before.getRGB(x, y) != after.getRGB(x, y);
            System.out.println(changed ? "PASS the counter changed" : "FAIL the counter did not change");
        } finally {
            s.stop();
        }
    }
}
```

Run it while the demo panel is showing:

```bash
java -cp "$CP" MyCheck.java $ON_HOST "$ON_VNC_PASSWORD"
```

The coordinates are the demo panel's, on a 1920 x 1080 display. For your own app, take a `frame.png` first and read the positions off it.

> aside negative
>
> Always offer only VNC authentication (`VncAuth,None`) before the first `VNCScreen.start`, and send Enter as `type("\r")`. With the jar versions above, those are the settings we tested.

---

## Wait for the screen, not for the clock
Duration: 4:00

`Thread.sleep(700)` in your check is a guess. On a real device, a click can take effect later than you expect, and a guessed sleep makes a test either slow or flaky.

The agent knows when Screen has composed a new frame, and any script on the target can ask it through `/dev/opticnerve`:

```bash
ssh qnxuser@$ON_HOST
PATH=$PATH:/data/opticnerve/bin
opticnerve status                         # version, clients, captures, change count
opticnerve wait -timeout=5                # prints "change N" at the next screen change (exit 0), or "timeout N" (exit 2)
opticnerve wait -quiet=300 -timeout=5     # prints "quiet N" once the screen has been still for 300 ms
opticnerve capture 160 280 700 180 c.ppm  # saves that region to c.ppm, a file owned by you, not root
```

`N` is the agent's change count. Each subcommand is one `devctl()` message to the resource manager.

A host test can run `opticnerve wait -since=COUNT -quiet=300` over SSH after each click. That's what `DemoTest` does.
- `-since` makes it wait for a change *after* the one it already saw.
- `-quiet` waits for the screen to settle.

If the agent doesn't answer, the command says so and exits with status 3, so a test never hangs on it.

---

## Going further: a Claude session that watches your tests
Duration: 5:00

Some failures never reach the screen: a crash in a background process, an error in the system log, a process that quietly restarts. A GUI test sees only the consequences, often many steps later.

We closed that gap with an AI assistant running **on the Pi itself**. QNX's codelab [Use Claude Code on QNX Developer Desktop](https://qnx.github.io/codelabs/claude-code/index.html) (QNX Developer Relations, 2026) and QNX's [claude-code-qnx](https://github.com/qnx/claude-code-qnx) project (Apache-2.0) show how to run Claude Code on a QNX 8.0 target. That codelab is what alerted us that this was possible. We followed it on our Pi 5 with the image's Node.js, and used **Claude Code 2.1.228**: `node extract.js --version 2.1.228`. QNX's codelab pins `2.1.196`. We started on 2.1.226 and moved to 2.1.228 midway, when Remote Control between the Pi and our laptops, whose Claude Code had updated itself, had problems on 2.1.226. Our laptops are pinned too: 2.1.302 on Windows, 2.1.346 on Ubuntu and 2.1.347 on macOS, with their auto-update turned off.

> aside negative
>
> Pin a version, don't use `--latest`. `claude-code-qnx` extracts the JavaScript from Claude Code's Linux package, and that package's layout changed in later releases: from 2.1.229 it needs an updated extractor (an open [pull request](https://github.com/qnx/claude-code-qnx/pull/1) covers up to 2.1.245), and its author reports that from 2.1.246 the package holds compiled bytecode with no source to extract. Use 2.1.228, the version we used, to reproduce our setup.

> aside positive
>
> To set it up the way we had it, install Claude Code on your laptop (a Pro plan or higher), start it, and ask it to read and carry out our [handoff file](https://github.com/davidyoung8196504567-sudo/OpticNerve/blob/main/docs/codelab/claude-handoff.md). It pins the laptop to the build we used, turns off its auto-update, and walks you through installing Claude Code 2.1.228 on the Pi. You type any password yourself.

With Claude Code running on the target, we asked it to write and run a watcher for our test runs. As an ordinary user, the watcher follows:

- the system log (`slog2info -W`);
- the processes under test (`/proc`);
- the core files the dump utility writes when a process crashes.

It writes one line per incident to a file. Our host-side script `host/demo/run_watched.sh` marks the start and end of each run, and checks that file every 10 seconds. A new incident stops the test, saves the screen and prints the incident. It reaches the Pi at `ON_HOST`, and expects the watcher's folder at `ON_WATCH_DIR` (default `/data/home/qnxuser/watch`), holding a `spool` file of incidents and an `onrun.sh start|end NAME` script that marks each run.

To prove it, we crashed a throwaway process during a run. The watcher recorded the core dump within a second, and the run stopped itself with the screen saved:

```
ALERT at 09:55:35 UTC: stopping the test
0007 09:55:35 UTC a core dump, sleep.core
screen saved: demo-out/stop-path-1_alert.png
end 09:55:39 UTC; STOPPED ON ALERT; test exit 143
```

To try it yourself, follow QNX's codelab on your Pi. It opens the Developer Desktop, which has a tile on the OpticNerve launcher. Then describe to Claude what your tests run and what should never happen during a run, and ask it for a watcher that writes incidents to a file your test harness can read. The watcher Claude wrote for us is in [`host/demo/watcher/`](https://github.com/davidyoung8196504567-sudo/OpticNerve/tree/main/host/demo/watcher): to start from it instead, copy it to the Pi as its README shows, and edit its list of watched processes for your tests.

---

## Going further: let the Pi 5 run at up to 2400 MHz
Duration: 8:00

The quick-start image runs the Pi 5's Arm cores at 1500 MHz, and has no DVFS manager to change that. So we wrote one: `dvfsmgr-rpi5`, in the OpticNerve repository. It serves QNX's DVFS interface (`<hw/dvfs_api.h>`) on `/dev/dvfs`, and sets the clock among a table of levels, 1500 to 2400 MHz, through the firmware's mailbox tool.

A program that sets the clock and the core voltage of a board has to be safe first, so it was designed before any code was written, and reviewed at every stage by agents on other machines of our fleet. Between 30 November and 7 December 2026 that came to 43 review rounds: the design, then the manager and its guardian, the power panel's launcher tile, the start at boot, and a fix to the start at boot. Each round's findings were fixed and the fixes reviewed again, until a round found nothing more to fix. The manager's tests on the Pi (`tests/regression/test_dvfs.py`) stop it, kill it, freeze it and swamp the CPUs at high priority, all on purpose, and check that the clock comes back to 1500 MHz each time.

- **Auto**, the default: when the busiest CPU is above 80 % the clock goes to the highest level, and after 2 seconds below 30 % it steps down one level.
- **A temperature cap:** every level above 1500 MHz is off from 70 °C, and on again below 65 °C.
- **A guardian:** whenever the manager ends, its script `dvfsmgr.sh` sets 1500 MHz again and reads it back.

Two power panels show it: one on the Pi's screen, one on your laptop. Each can hold a level of your choice while it's open.

1. Build it, in the terminal where you built the agent (the SDP's environment set):

    ```bash
    cd dvfs
    make
    cd ..
    ```

    This gives you five programs in `dvfs/build/aarch64le/`:

    | Program | What it is |
    |---|---|
    | `dvfsmgr-rpi5` | The manager, run as root; `dvfs/qnx/dvfsmgr.sh` starts, stops and guards it |
    | `dvfs_hold` | A client: read the manager's status, hold a level, and serve the laptop's panel |
    | `power_panel` | The power panel for the Pi's screen |
    | `dvfs_core_test` | The tests of the manager's policy |
    | `race_panel` | The CPU race of the demo video; the install below leaves it out (see `dvfs/README.md`) |

2. Install it on the Pi:

    ```bash
    python host/tools/opticnerve_deploy.py dvfs install
    ```

    This copies the four programs and `dvfsmgr.sh` to `/data/opticnerve/dvfs/bin/`, owned by root, and prints the SHA-256 of each. It starts nothing.

3. Start the manager with the Pi. Run `boot on` again with the options you gave it before, plus `-dvfs`, then restart the Pi:

    ```bash
    python host/tools/opticnerve_deploy.py boot on -dvfs -logintimeout=0
    ssh -t qnxuser@$ON_HOST sudo shutdown
    ```

    `sudo` asks for qnxuser's password first; nothing happens until you type it. The Pi is back in about 20 seconds. If it doesn't come back on the network, switch its power off for 10 seconds and on again.

    The manager starts with the levels 2400, 2200, 2000, 1800 and 1500 MHz, about two minutes after the Pi boots, and on purpose. For its first 60 seconds the Pi's firmware runs its own boost from boot (`initial_turbo=60` in the image's boot configuration), and that ends early when something sets a clock rate. What a clock request does during that time hasn't been measured, so the start at boot waits 120 seconds, twice the firmware's 60, before the manager makes its first clock request. If you start it by hand with `dvfsmgr.sh start`, wait those two minutes after boot as well. The wait runs in the background, so the agent and the launcher start as quickly as before. Then check it:

    ```bash
    python host/tools/opticnerve_deploy.py dvfs
    ```

    You should see `dvfsmgr.sh: running`, `mode auto`, the clock in `rate_hz` and the temperature in `temp_mc` (thousandths of a degree).

4. Open the Pi's power panel: click the **Power Panel** tile on the OpticNerve launcher, from the Pi's mouse or a VNC viewer. Until the manager is running, the tile is greyed out and does nothing: it says **Initializing** for the first two minutes after boot, and **Manager Off** whenever the manager isn't running. It shows the clock, the mode, the throttle state, the temperature, the core voltage and the fan, a bar per CPU and a two-minute graph. Click a level to hold it, and **Auto** to give the choice back to the manager. Closing the panel with the **X** at its top right also ends its hold.

    ![The Pi's power panel in Auto, stepping down from 2400 MHz after a 30-second load](power-panel.png)

5. Open the power panel on your laptop. It needs Python with tkinter (in the python.org installer on Windows and macOS; `sudo apt install python3-tk` on Ubuntu) and an SSH key the Pi accepts, because it keeps one SSH session open to the Pi. If you don't have a key yet:

    ```bash
    ssh-keygen -t ed25519                     # accept the defaults
    cat ~/.ssh/id_ed25519.pub | ssh qnxuser@$ON_HOST 'mkdir -p .ssh && chmod 700 .ssh && cat >> .ssh/authorized_keys && chmod 600 .ssh/authorized_keys'
    ```

    Then start the panel:

    ```bash
    python host/dvfs_panel/dvfs_panel.py --host $ON_HOST
    ```

    It runs `dvfs_hold -serve` on the Pi over that session. A level you hold from it ends when you close the window or the connection drops. `--sim` shows the panel with a simulated Pi, with no connection.

    ![The laptop's power panel, connected to the Pi](laptop-power-panel.png)

> aside positive
>
> **Load it and watch:** keep all four cores busy for 30 seconds, one loop each (one loop alone moves between the cores and keeps none of them above 80 %):
>
> ```bash
> ssh qnxuser@$ON_HOST 'for i in 1 2 3 4; do (while :; do :; done) & done; sleep 30; kill $(jobs -p)'
> ```
>
> In Auto the clock line on the graph goes up to 2400 MHz within a few seconds, and steps down again, a level at a time, once the loops end.

> aside negative
>
> Setting a level, from either panel, needs the Pi's user in the `mbox` group, the group of the firmware's mailbox. `qnxuser` is in it on the quick-start image; `dvfs install` says so if yours isn't.

To take the manager off again, see **Clean up**.

---

## Known Issues And Workarounds (KIAW)
Duration: 3:00

Known issues of OpticNerve that we found while writing this codelab, and what to do about them.

### Your viewer's mouse moves the Pi's pointer during a test

**What you see:** a test that passes on its own fails, or clicks in the wrong place, while someone uses a VNC viewer.

**Why:** the agent takes input from whichever client sends it, so a viewer and a test take turns at the Pi's pointer and keyboard. A click or a drag is never split between them: while one client holds a button or a key, the others' input is dropped, and `opticnerve status` on the Pi counts it as `pointer_dropped` or `keys_dropped`.

**What to do:** keep your hands off the viewer while a test runs. Watching is fine.

### A viewer left at its password prompt holds a login slot

**What you see:** a new connection is refused at once, though no one is logged in.

**Why:** with `boot on -logintimeout=0`, as in this codelab, the agent waits as long as it takes for a password. Two viewers left at their password prompts hold both login slots, and the agent refuses further connections until one of them logs in or closes (`refused_at_accept` in `opticnerve status`).

**What to do:** close viewers you're not using. Or turn on the default limit, where an unanswered prompt fails after 60 seconds with the reason "login timed out": run `python host/tools/opticnerve_deploy.py boot on` without the option, then restart the Pi.

### Alt+Tab in the viewer switches windows on your laptop

**What you see:** Alt+Tab switches your laptop's windows instead of the Pi's.

**Why:** your laptop's operating system takes the keys before the viewer sees them.

**What to do:** use the agent's chord from the viewer. Hold **Q** and tap **N** for Alt+Tab on the Pi; hold **Q** and **N**, then press **X**, to close the selected app. From a script, send the keys through the agent:

```bash
python host/tools/vnc_input.py $ON_HOST:5901 "$ON_VNC_PASSWORD" combo:0xffe9+0xff09
```

(`0xffe9` is Alt, `0xff09` is Tab.)

### OpticNerve's clicks on the image's own launcher work once

The OpticNerve launcher covers the image's own launcher, so you'll only meet this one if you close ours with the **X** at its top right.

**What you see:** on the image's own launcher, a click through OpticNerve opens an app once. Later, back on that launcher, OpticNerve's clicks on its tiles do nothing.

**What to do:** bring the OpticNerve launcher back with `sh host/tools/launch_panel.sh start`, or restart the Pi. A click on any tile with the Pi's own mouse also makes OpticNerve's clicks work there again.

---

## Clean up
Duration: 1:00

If you installed the DVFS manager, take it off first. `boot off` stops the Pi starting it (and the agent), and `dvfs undo` stops it, which sets the clock back to 1500 MHz, and deletes it with its log:

```bash
python host/tools/opticnerve_deploy.py boot off
python host/tools/opticnerve_deploy.py dvfs undo
```

Then stop the demo panel and take OpticNerve off the Pi:

```bash
ssh qnxuser@$ON_HOST 'slay -f demo_panel; rm -f /data/home/qnxuser/demo_panel /data/home/qnxuser/demo.log'
python host/tools/opticnerve_deploy.py undo
```

`undo` stops the agent, the launcher panel and the apps it started, takes the two lines out of the image's startup script (it is then as it was, and the backup is deleted), and deletes `/data/opticnerve/`. The target is as it was before you started.

To keep OpticNerve installed but stop it starting with the Pi, run `python host/tools/opticnerve_deploy.py boot off` instead.

---

## Share your work
Duration: 1:00

You've given a desktop GUI test tool eyes and hands on a QNX 8.0 screen. Find buttons by their picture, check the result pixel by pixel, and let the target tell your test when it's ready.

- The source, more test suites (a GTK Demo crawl, the GTK 4 Widget Factory "Obstacle Course") and the full reference are in the [OpticNerve repository](https://github.com/davidyoung8196504567-sudo/OpticNerve).
- Tell us what you tested, on [Discord](https://discord.gg/Jj4EkkrFTT) or [Reddit](https://www.reddit.com/r/qnx).
