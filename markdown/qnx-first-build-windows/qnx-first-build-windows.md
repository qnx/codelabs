id: qnx-first-build-windows
title: Your First QNX 8.0 Build on Windows, No WSL Needed
summary: Cross-compile your first C program for QNX 8.0 from a plain Windows Command Prompt with qcc, prove it is a real QNX executable, then run it on QNX 8.0 in QEMU, and fix the errors that stop most Windows beginners.
categories: Getting Started
tags: beginner
platforms: Windows, QEMU
published: 2026-12-14
featured: false
status: published
authors: Raseena Anwar
feedback_link: https://github.com/qnx/codelabs/issues

# Your First QNX 8.0 Build on Windows, No WSL Needed

## Overview
Duration: 3:00

### What you'll build

A small C program that you compile **on Windows** into a **QNX 8.0 executable**, first for 64-bit Arm (`aarch64le`), the processor family used by the Raspberry Pi 5 and many automotive boards. You will inspect the file and prove it is a QNX program, not a Windows one.

The build itself happens in the standard Windows **Command Prompt**. You don't need WSL, Linux or any hardware to compile.

In the optional second part, you **run the program on QNX 8.0** in QEMU, using QNX's own Quick Start image, and connect to it from Windows. That part uses WSL to host the virtual machine.

### What you'll learn

- What QNX SDP puts on your PC, and which half is for Windows and which half is for QNX
- Why the QNX environment script must run in Command Prompt and not PowerShell
- How to use `qcc`, the QNX compiler driver, and how to choose a target architecture
- How to prove that a compiler and its output really are QNX
- How to read and fix the three errors that most often stop a first build on Windows 11
- How to boot QNX 8.0 in QEMU, connect to it securely from Windows, and run your program on it
- How to get past four connection problems that are specific to Windows and the QNX Quick Start image

### What you'll need

- A Windows 11 64-bit PC
- QNX SDP 8.0 installed with QNX Software Center, and an active free non-commercial licence from [QNX Everywhere](https://qnx.software/en/developers/get-started/qnx-everywhere) (see the codelab [How to get a Free Non-commercial QNX License](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/))
- About 35 to 40 minutes for the build part
- For the optional run on QNX: about 60 minutes more, administrator rights to install WSL, and about 55 GB of free disk space

### How this codelab was tested

Every command and every output shown here was run on Windows 11 Pro 64-bit with QNX SDP 8.0 installed at `C:\QNX\qnx800`, using the QNX GCC 12.2.0 toolchain. The run on QNX used the QNX SDP 8.0 Quick Start Target Image for QEMU (x86_64), QEMU 8.2.2 with KVM in WSL2 Ubuntu 24.04, and the OpenSSH client built into Windows. If your SDP is somewhere else, replace `C:\QNX\qnx800` with your folder.

### The one idea to remember: cross-compiling

Your PC runs Windows on an x86-64 processor. The program you build will run on QNX on an Arm processor. Building on one system for another is called **cross-compiling**. The compiler runs on Windows, but its output can only run on QNX.

```
  Windows PC (host)                          QNX 8.0 system (target)
  +---------------------------+              +--------------------------+
  | src\hello.c               |              |                          |
  |      |                    |   copy the   |                          |
  |      v  qcc (QNX SDP)     |  executable  |  ./hello                 |
  | build\hello  (QNX ELF) ---+------------->|  Hello from QNX!         |
  +---------------------------+              +--------------------------+
       part 1: build                       part 2: run (QEMU, optional)
```

---

## Look inside your QNX installation
Duration: 3:00

Open **File Explorer** and go to `C:\QNX\qnx800`, or list it from any terminal:

```bat
dir "C:\QNX\qnx800"
```

You should see these entries (dates will differ):

```
<DIR>          host
         1,007 qnxsdp-env.bat
         1,577 qnxsdp-env.sh
<DIR>          target
```

| Entry | What it is |
|---|---|
| `host` | Programs that run **on your PC**: the compiler, linker and tools. The Windows versions are in `host\win64\x86_64\usr\bin` |
| `target` | Files for **QNX**: headers such as `stdio.h` and `sys/neutrino.h`, and libraries for each processor (`target\qnx\aarch64le`, `target\qnx\x86_64`) |
| `qnxsdp-env.bat` | Sets up the environment for **Windows Command Prompt** |
| `qnxsdp-env.sh` | The same for Linux and macOS shells. Not used in this codelab |

> aside positive
>
> You never need to edit anything in this folder. Treat the SDP as read-only and keep your own projects elsewhere.

---

## Open the right terminal: Command Prompt
Duration: 2:00

`qnxsdp-env.bat` is a Command Prompt (cmd.exe) script. It sets environment variables such as `QNX_HOST`, `QNX_TARGET` and `PATH` **in the window where it runs**.

PowerShell, the default terminal on many Windows 11 PCs, runs `.bat` files in a separate cmd.exe process. When the script ends, that process ends, and every variable it set disappears. This is what happens in PowerShell:

```powershell
& 'C:\QNX\qnx800\qnxsdp-env.bat'
qcc -V
```

The second command fails with an error that includes:

```
The term 'qcc' is not recognized as the name of a cmdlet, function, script file, or operable program.
```

`$env:QNX_HOST` is also empty afterwards.

So use **Command Prompt**:

1. Press **Win + R**.
2. Type `cmd` and press **Enter**.

The window title should say **Command Prompt**, and the prompt looks like `C:\Users\YourName>`.

> aside negative
>
> If you use Windows Terminal, open a **Command Prompt** tab from the tab dropdown, not a PowerShell tab.

---

## Initialise the QNX environment
Duration: 3:00

First, see what happens **before** setup. In your new Command Prompt window, type:

```bat
qcc -V
```

```
'qcc' is not recognized as an internal or external command,
operable program or batch file.
```

That is expected: Windows doesn't know where QNX's tools are yet. Now run the setup script:

```bat
call "C:\QNX\qnx800\qnxsdp-env.bat"
```

The script prints every command it runs (lines starting with `set`). That is normal. Check the result:

```bat
echo %QNX_HOST%
echo %QNX_TARGET%
```

```
C:/QNX/qnx800/host/win64/x86_64
C:/QNX/qnx800/target/qnx
```

![QNX environment initialised in Command Prompt](env-initialised.png)

| Variable | Meaning |
|---|---|
| `QNX_HOST` | Where the Windows-side tools live |
| `QNX_TARGET` | Where the QNX headers and libraries live |
| `PATH` | Now starts with the QNX host `usr/bin` folder, so Windows finds `qcc` |

> aside negative
>
> The setup only lasts for **this window**. Every new Command Prompt window needs `call "C:\QNX\qnx800\qnxsdp-env.bat"` again. Forgetting this is the most common cause of "'qcc' is not recognized".

---

## Meet qcc and choose a target
Duration: 4:00

`qcc` is the QNX compiler driver. You tell it which QNX target to build for, and it runs the matching GCC compiler, assembler and linker for you.

Check which `qcc` Windows will use:

```bat
where qcc
```

```
C:\QNX\qnx800\host\win64\x86_64\usr\bin\qcc.exe
```

List the targets installed in your SDP:

```bat
qcc -V
```

```
cc: targets available in C:/QNX/qnx800/host/win64/x86_64/etc/qcc:
	12.2.0,gcc_ntoaarch64le
	12.2.0,gcc_ntoaarch64le_cxx
	12.2.0,gcc_ntoaarch64le_gpp
	12.2.0,gcc_ntox86_64	(default)
	12.2.0,gcc_ntox86_64_cxx
	12.2.0,gcc_ntox86_64_gpp
```

![qcc -V listing the installed QNX targets](qcc-targets.png)

How to read a target name, using `12.2.0,gcc_ntoaarch64le` as the example:

| Part | Meaning |
|---|---|
| `12.2.0` | GCC version |
| `gcc` | The compiler family |
| `nto` | QNX Neutrino, the name of the QNX operating system kernel |
| `aarch64le` | 64-bit Arm, little-endian |
| `_cxx` / `_gpp` | C++ variants. For C, use the name without a suffix |

Which one should you pick?

| Your QNX target | Use |
|---|---|
| Raspberry Pi 4 / 5 and most Arm boards | `gcc_ntoaarch64le` |
| x86-64 PCs and most x86 virtual machines, including the QEMU Quick Start Target Image | `gcc_ntox86_64` |

This codelab uses **`gcc_ntoaarch64le`**. Always pass the target explicitly with `-V`. If you leave it out, qcc builds for its default target, `gcc_ntox86_64`.

---

## Write your first QNX program
Duration: 4:00

Create a project folder and open a new source file in Notepad:

```bat
mkdir "%USERPROFILE%\Documents\qnx-hello\src"
cd /d "%USERPROFILE%\Documents\qnx-hello"
notepad src\hello.c
```

Notepad asks whether to create the file. Click **Yes**, paste this code, and save it with **Ctrl + S**:

```c
#include <stdio.h>
#include <sys/utsname.h>
#include <sys/neutrino.h>

#ifndef __QNX__
#error "This file must be compiled with the QNX qcc compiler."
#endif

int main(void)
{
    struct utsname u;

    printf("Hello from QNX!\n");
    printf("Built against QNX headers, _NTO_VERSION = %d\n", _NTO_VERSION);
    if (uname(&u) == 0) {
        printf("Running on %s %s (%s)\n", u.sysname, u.release, u.machine);
    }
    return 0;
}
```

What the QNX-specific parts do:

- `#include <sys/neutrino.h>` comes from the QNX headers in `%QNX_TARGET%\usr\include`. It is where the QNX kernel API is declared, and it doesn't exist in Windows compilers.
- `#ifndef __QNX__ ... #error` stops the build with a clear message if anyone compiles this file with a non-QNX compiler.
- `_NTO_VERSION` is a number defined by the QNX headers that identifies the QNX version they belong to.
- `uname()` is a standard POSIX function. On a QNX system it reports `QNX` as the system name.

---

## Prove you are using the QNX compiler
Duration: 2:00

A compiler defines macros that describe itself. Ask qcc to print them and filter for the interesting ones:

```bat
qcc -V gcc_ntoaarch64le -dM -E src\hello.c | findstr /c:"__QNX__" /c:"__QNXNTO__" /c:"__aarch64__" /c:"define _NTO_VERSION"
```

```
#define __QNXNTO__ 1
#define __QNX__ 800
#define __aarch64__ 1
#define _NTO_VERSION 800
```

- `-dM -E` means "run only the preprocessor and print all macro definitions". Nothing is compiled.
- `__QNX__ 800` and `_NTO_VERSION 800` mean QNX 8.0.
- `__aarch64__` confirms the target processor is 64-bit Arm.

A Windows compiler would define none of these. This is a quick way to confirm your setup before you spend time debugging anything else.

---

## Compile for QNX
Duration: 3:00

Make sure you are in the project folder, create an output folder, and build:

```bat
cd /d "%USERPROFILE%\Documents\qnx-hello"
mkdir build
qcc -V gcc_ntoaarch64le -Wall -g -o build\hello src\hello.c
echo %errorlevel%
```

```
0
```

![Successful AArch64 build: qcc prints nothing and the exit code is 0](build-success.png)

When the build succeeds, qcc prints **nothing at all**. The only proof is the **exit code**: `echo %errorlevel%` prints `0` for success and anything else for failure.

| Part of the command | Meaning |
|---|---|
| `-V gcc_ntoaarch64le` | Build for QNX on 64-bit Arm |
| `-Wall` | Show all common warnings. Read them, they often point at real bugs |
| `-g` | Include debug information, so a debugger can show your source lines later |
| `-o build\hello` | Name of the output file |
| `src\hello.c` | The source file |

> aside negative
>
> Use **relative paths** like `src\hello.c`, as shown, and run qcc from inside the project folder. On Windows, qcc fails on full paths that contain a space, such as `C:\Users\Your Name\...`. See the troubleshooting page.

---

## Inspect the executable
Duration: 4:00

You now have a file named `build\hello`, with no `.exe`. Windows can't run it, so let's look inside it with `readelf`, a tool that comes with the QNX toolchain. Its name starts with the toolchain prefix for your target:

```bat
aarch64-unknown-nto-qnx8.0.0-readelf -h build\hello | findstr /c:"Class" /c:"Type" /c:"Machine"
```

```
  Class:                             ELF64
  Type:                              DYN (Position-Independent Executable file)
  Machine:                           AArch64
```

![readelf showing an ELF64 AArch64 QNX executable](readelf-aarch64.png)

- **ELF64** is the executable format used by QNX (and Linux). Windows programs use a different format called PE.
- **AArch64** means 64-bit Arm, the target you chose.
- **DYN (Position-Independent Executable)** means the program can be loaded at any memory address. qcc for QNX 8.0 produced this by default; you didn't ask for it.

Now see what the program needs at runtime:

```bat
aarch64-unknown-nto-qnx8.0.0-readelf -l build\hello | findstr /c:"interpreter"
aarch64-unknown-nto-qnx8.0.0-readelf -d build\hello | findstr NEEDED
```

```
      [Requesting program interpreter: /usr/lib/ldqnx-64.so.2]
 0x0000000000000001 (NEEDED)             Shared library: [libc.so.6]
 0x0000000000000001 (NEEDED)             Shared library: [libgcc_s.so.1]
```

`/usr/lib/ldqnx-64.so.2` is the **QNX dynamic loader**. It is the program that starts your executable, and it exists only on QNX systems. This is the final proof: the file is a QNX 8.0 program.

### Optional: make it smaller

The `-g` debug information takes space. For deployment you can remove it:

```bat
aarch64-unknown-nto-qnx8.0.0-strip -o build\hello_stripped build\hello
dir build
```

On the test PC, `hello` was about 10.8 KB and `hello_stripped` about 5.7 KB. Keep the unstripped file for debugging.

---

## Troubleshooting: three real errors
Duration: 6:00

These are the errors met while writing this codelab on a standard Windows 11 PC, with what they really mean.

### 1. 'qcc' is not recognized

```
'qcc' is not recognized as an internal or external command,
operable program or batch file.
```

**Cause:** the environment isn't set up in this window, or you are in PowerShell.

**Fix:** use Command Prompt and run `call "C:\QNX\qnx800\qnxsdp-env.bat"` in the same window.

### 2. cc1: fatal error: "...": Invalid argument

```
cc1: fatal error: "C:\Users\Your Name\Documents\qnx-hello\src\hello.c": Invalid argument
compilation terminated.
cc: C:/QNX/qnx800/host/win64/x86_64/usr/lib/gcc/aarch64-unknown-nto-qnx8.0.0/12.2.0/cc1 caught signal 1
```

**Cause:** a full path containing a **space** was given to qcc. qcc passes it on to the compiler with the quote marks still attached, and the compiler can't open a file whose name includes quote marks. Any project under a Windows user name with a space is affected.

**Fix:** `cd /d` into the project folder and use relative paths such as `src\hello.c`. Alternatively, keep projects in a folder without spaces, such as `C:\qnxprojects`.

### 3. spawn of ... failed: No such file or directory

```
cc: spawn of C:\QNX\qnx800\host\win64\x86_64\usr\bin\x86_64-pc-nto-qnx8.0.0-as failed: No such file or directory
```

This one is misleading: the file usually **does** exist. Run the program it names directly to see the real reason:

```bat
x86_64-pc-nto-qnx8.0.0-as --version
```

```
'C:/QNX/qnx800/host/win64/x86_64/usr/bin\x86_64-pc-nto-qnx8.0.0-as.exe' was blocked by your organization's Device Guard policy.
Contact your support person for more info.
```

**Cause:** Windows 11 **Smart App Control** (or a company application-control policy) refused to start that tool. On the test PC it blocked the x86-64 assembler and linker, but not the Arm ones, which is why this codelab builds for `gcc_ntoaarch64le`.

Why only some files? According to Microsoft's [Smart App Control FAQ](https://support.microsoft.com/en-us/windows/smart-app-control-frequently-asked-questions-285ea03d-fa88-4d56-882e-6698afdb7003), Windows first asks Microsoft's cloud service whether a program is safe. If the service can't decide, it allows the program only if it has a valid digital signature. The QNX host tools on the test PC have no digital signature, so each one is allowed or blocked depending on that cloud decision.

The same block can also hit a **DLL** instead of a program. Later the same day, the x86-64 linker was allowed to start, but the build still failed with:

```
...x86_64-pc-nto-qnx8.0.0-ld: .../liblto_plugin-0.dll: error loading plugin:
```

Smart App Control decides file by file, and its decisions can change over time, so a target that fails today may work later, and the other way round.

**Confirm it:** open **Event Viewer** and go to **Applications and Services Logs > Microsoft > Windows > CodeIntegrity > Operational**. Events **3033** and **3077** name each QNX file that Windows refused to load.

**What to do, in this order:**

1. **Use a target whose tools are allowed.** Test each target's tools with `--version`, as above, and build for one that works. This codelab uses `gcc_ntoaarch64le` for exactly this reason. Smart App Control stays on, and you lose nothing for learning.
2. **On a work or school PC, contact your IT team.** Managed devices often use the same Windows application-control technology. Ask them to review and allow the QNX SDP installation folder. Do not try to bypass company policy yourself.
3. **Try again later.** Because the decisions are made per file and can change, a blocked target may become usable without you changing anything.

> aside negative
>
> Smart App Control is a Windows security feature that stops untrusted programs from running. This codelab does **not** recommend turning it off to get a build working. Turning it off lowers protection for every program on your PC, not just QNX. Microsoft notes that recent Windows updates let you turn it back on without reinstalling Windows, but your PC is less protected for as long as it is off. If one target is blocked, use another target, or ask your IT team for help.

### Bonus: reading a compiler error

Delete the `;` at the end of the `printf("Hello from QNX!\n")` line, save, and build again. qcc prints the file, line and column (`src\hello.c:13:32`), then the problem (`expected ';' before 'printf'`), and finally a line ending in `caught signal 1`. That last line is qcc reporting that a sub-step failed. It is **not** the cause, so always read the **first** error. `echo %errorlevel%` now prints `1`. Put the `;` back and rebuild.

---

## Part 2: Boot QNX 8.0 in QEMU
Duration: 25:00

So far you've built a QNX program. To **run** it, you need a computer that is running QNX, called a **target**. In this part you use QNX's own **Quick Start Target Image (QSTI)** in QEMU, a virtual machine, so you don't need any hardware.

QEMU runs inside **WSL** (Ubuntu on Windows). Your Windows build tools stay exactly as they are.

> aside positive
>
> The QSTI is an **x86-64** QNX system, so in this part you build with `gcc_ntox86_64`. On a Raspberry Pi you would use your `gcc_ntoaarch64le` build instead (not covered here).

### Install the image

1. Open **QNX Software Center** and select your `qnx800` installation.
2. Choose **Install New Packages**, search for `quickstart`, and install **QNX SDP 8.0 Quick Start Target Image for QEMU** (`com.qnx.qnx800.quickstart.qemu`). It's about 2.4 GB.
3. It lands in `C:\QNX\qnx800\images\qemu` as three parts named `qnx_sdp8.0_qemu_quickstart_20260902.tar.gz.0`, `.1` and `.2`. The date in the names may differ for you.

### Unpack it (Command Prompt)

The parts are one archive split in three. Join them and unpack into a new folder outside the SDP:

```bat
mkdir C:\QNX\qsti-qemu
cd /d C:\QNX\qnx800\images\qemu
copy /b qnx_sdp8.0_qemu_quickstart_20260902.tar.gz.0 + qnx_sdp8.0_qemu_quickstart_20260902.tar.gz.1 + qnx_sdp8.0_qemu_quickstart_20260902.tar.gz.2 C:\QNX\qsti-qemu\qsti.tar.gz
tar -xzf C:\QNX\qsti-qemu\qsti.tar.gz -C C:\QNX\qsti-qemu
del C:\QNX\qsti-qemu\qsti.tar.gz
```

You now have `C:\QNX\qsti-qemu\qemu\output\ifs.bin` (the QNX boot image) and `disk-qemu` (the QNX disk, about 47 GB but mostly empty).

### Install WSL and QEMU

1. Open **PowerShell as administrator** (right-click **Windows PowerShell > Run as administrator**) and run:
   ```powershell
   wsl --install -d Ubuntu-24.04
   ```
   Choose a username and password for Ubuntu when asked.
2. In the **Ubuntu** window (its prompt ends with `$`), install QEMU and allow yourself to use hardware acceleration (KVM):
   ```bash
   sudo apt update
   sudo apt install -y qemu-system-x86 qemu-utils
   sudo usermod -aG kvm $USER
   exit
   ```
3. Back in PowerShell, restart Ubuntu so the new group takes effect:
   ```powershell
   wsl --terminate Ubuntu-24.04
   ```

### Boot QNX

Open **Ubuntu** again from the Start menu. First create an **overlay** disk. QNX's changes are written to it, so the original image on `C:` is never modified:

```bash
mkdir -p ~/qnx-qemu
qemu-img create -f qcow2 -b /mnt/c/QNX/qsti-qemu/qemu/output/disk-qemu -F raw ~/qnx-qemu/overlay.qcow2
```

Then start QNX. Paste the whole command at once:

```bash
qemu-system-x86_64 -enable-kvm -cpu host,host-phys-bits-limit=39 -smp 4 -m 4G \
  -kernel /mnt/c/QNX/qsti-qemu/qemu/output/ifs.bin \
  -drive file=$HOME/qnx-qemu/overlay.qcow2,if=ide,id=drv0 \
  -netdev user,id=net0,hostfwd=tcp::2222-:22 \
  -device virtio-net-pci,netdev=net0,mac=52:54:00:cf:bf:ed \
  -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
  -nographic -serial mon:stdio
```

| Option | Why |
|---|---|
| `-enable-kvm -cpu host,host-phys-bits-limit=39` | Hardware acceleration. `39` is for Intel CPUs; the official QSTI codelab uses `40` for AMD |
| `-kernel ifs.bin` | Boot the QNX image directly |
| `hostfwd=tcp::2222-:22` | Port 2222 in Ubuntu reaches the QNX SSH server on port 22 |
| `-nographic -serial mon:stdio` | The QNX console appears in this Ubuntu window |

Boot messages scroll past. Lines such as `Unable to access /dev/screen` and `NOT STARTING Demolauncher` are **expected**: this VM has no display, so QNX's graphical desktop doesn't start. The QNX system itself runs fine.

> aside negative
>
> Keep this Ubuntu window open: QNX runs inside it. To stop QNX, press **Ctrl + A**, then **X**.

### Log in on the QNX console

Press **Enter** until you see `login:`, then log in as `root` with the password `root`. Check that you're on QNX:

```bash
uname -a
```

```
QNX qnxqemu 8.0.0 2026/06/05-16:26:03EDT x86pc x86_64
```

---

## Connect from Windows to QNX
Duration: 15:00

To copy your program to QNX and run it, you use **SSH**, which is built into Windows. On the test PC, four things got in the way. This page avoids all four:

| Problem | What happens | How this page avoids it |
|---|---|---|
| QNX refuses `root` over SSH | `Permission denied` even with a correct key | Log in as the normal user **`qnxuser`** |
| OpenSSH for Windows 9.5p2 against QNX's OpenSSH 10.3 | `Corrupted MAC on input` | Choose the `hmac-sha2-256-etm` MAC |
| Windows to WSL port forwarding | Connection refused or broken from Windows | Tunnel through `wsl.exe` with `nc` |
| The image's shipped `qemu\local\ssh-ident` file | Didn't match the image's real host key | Compare the real fingerprint yourself |

### 1. Create a key on Windows (Command Prompt)

```bat
ssh-keygen -t ed25519
```

Press **Enter** to accept the default file. For a local practice VM you can press **Enter** twice for no passphrase; if you set one, SSH asks for it each time. Then show your **public** key:

```bat
type "%USERPROFILE%\.ssh\id_ed25519.pub"
```

It's one line starting with `ssh-ed25519`. The public key is not secret.

### 2. Authorise the key for `qnxuser` (QNX console)

In the QNX window, still logged in as `root`, paste this command. Replace `PASTE_YOUR_PUBLIC_KEY_HERE` with your whole public key line, keeping the single quotes:

```bash
mkdir -p /data/home/qnxuser/.ssh && echo 'PASTE_YOUR_PUBLIC_KEY_HERE' >> /data/home/qnxuser/.ssh/authorized_keys && chown -R 1000:1000 /data/home/qnxuser/.ssh && chmod 700 /data/home/qnxuser/.ssh && chmod 600 /data/home/qnxuser/.ssh/authorized_keys
```

`1000` is the user ID of `qnxuser` in this image. Check it worked:

```bash
ls -l /data/home/qnxuser/.ssh
```

The `authorized_keys` line should show the owner `qnxuser`.

### 3. Describe the target once (Command Prompt)

In your project folder, create an SSH settings file:

```bat
cd /d "%USERPROFILE%\Documents\qnx-hello"
notepad qnx_ssh_config.txt
```

Paste this and save:

```
Host qnxvm
    HostName 127.0.0.1
    Port 2222
    User qnxuser
    ProxyCommand C:\Windows\System32\wsl.exe -d Ubuntu-24.04 -- nc %h %p
    MACs hmac-sha2-256-etm@openssh.com
    UserKnownHostsFile ~/.ssh/qnx_known_hosts
    StrictHostKeyChecking accept-new
```

Now `qnxvm` is a short name for your QNX target. The host keys go into their own file, `qnx_known_hosts`, so your normal SSH settings are not touched.

### 4. First connection, and compare the fingerprint

```bat
ssh -F qnx_ssh_config.txt qnxvm exit
ssh-keygen -lf "%USERPROFILE%\.ssh\qnx_known_hosts"
```

```
Warning: Permanently added '[127.0.0.1]:2222' (ED25519) to the list of known hosts.
256 SHA256:DDCTEyX7qBADtLkbDkCFl8stk/PgalUasax+jL/E/j8 [127.0.0.1]:2222 (ED25519)
```

Now compare it with the key **on QNX**. In the QNX window, run:

```bash
ssh-keygen -lf /etc/ssh/ssh_host_ed25519_key.pub
```

The `SHA256:...` text must be **identical** on both sides. Your value will differ from the one shown here, but it must match itself.

> aside negative
>
> If the two fingerprints are different, stop. Delete `%USERPROFILE%\.ssh\qnx_known_hosts` and find out why before you connect again. A different key can mean you are not talking to your QNX target.

If SSH reports `Connection closed` right after QNX booted, the SSH server may still be starting. Wait a minute and try again.

---

## Run your program on QNX
Duration: 8:00

The QSTI is x86-64, so build an x86-64 version of the same `hello.c` (Command Prompt, environment initialised as before):

```bat
cd /d "%USERPROFILE%\Documents\qnx-hello"
qcc -V gcc_ntox86_64 -Wall -g -o build\hello_x86 src\hello.c
echo %errorlevel%
```

```
0
```

Copy it to QNX and run it:

```bat
scp -F qnx_ssh_config.txt build\hello_x86 qnxvm:/tmp/hello
ssh -F qnx_ssh_config.txt qnxvm "chmod 755 /tmp/hello && /tmp/hello"
```

```
Hello from QNX!
Built against QNX headers, _NTO_VERSION = 800
Running on QNX 8.0.0 (x86pc)
```

This output was printed **by QNX 8.0**. The program you compiled on Windows ran on the QNX target:

- `_NTO_VERSION = 800` comes from the QNX headers at build time.
- `Running on QNX 8.0.0` comes from `uname()` at run time, so the operating system answering is really QNX.
- `x86pc` is how QNX names this machine type.

`chmod 755` marks the file as executable on QNX. Files copied with `scp` don't always keep that permission.

---

## Results: what you verified
Duration: 2:00

Here is exactly what this codelab proved, and what it did not.

| Result | Status | How you proved it |
|---|---|---|
| QNX SDP 8.0 environment | **Verified** | `echo %QNX_HOST%` and `echo %QNX_TARGET%` printed the SDP folders after `qnxsdp-env.bat` |
| QNX `qcc` compiler | **Verified** | `where qcc` found it, `qcc -V` listed `gcc_ntoaarch64le`, and the compiler defined `__QNX__ 800` and `_NTO_VERSION 800` |
| AArch64 QNX executable cross-compiled | **Verified** | `qcc -V gcc_ntoaarch64le ...` finished and `echo %errorlevel%` printed `0` |
| ELF executable inspected | **Verified** | `readelf` showed `ELF64`, `AArch64` and the QNX loader `/usr/lib/ldqnx-64.so.2` |
| Execution on QNX 8.0 in QEMU (x86-64, part 2) | **Verified** | The program printed `Running on QNX 8.0.0 (x86pc)` on the QNX target |
| Execution of the AArch64 build | **Not covered** | Needs an Arm QNX target such as a Raspberry Pi |

### Cross-compiling is not the same as running

- **Cross-compilation** happened on your **Windows PC**. It produced files built for QNX 8.0: one for 64-bit Arm, one for x86-64.
- **Execution** happens on a **QNX target**. In part 2 you ran the x86-64 build on QNX 8.0 in QEMU, and QNX itself printed the output.

> aside negative
>
> A successful build and a correct ELF header prove a file was **built for** QNX. Only running it on a QNX target proves it **works on** QNX. That is why part 2 matters: it turns "it compiles" into "it runs". The AArch64 build has only been built and inspected here, not run.

---

## Recap
Duration: 1:00

You have:

- Found the `host` and `target` halves of QNX SDP 8.0
- Initialised the QNX environment in Command Prompt, and seen why PowerShell doesn't work
- Listed the installed targets with `qcc -V` and chosen `gcc_ntoaarch64le`
- Proved the compiler is QNX 8.0 with `__QNX__ 800` and `_NTO_VERSION 800`
- Cross-compiled a C program and checked success with `%errorlevel%`
- Proved the output is a QNX AArch64 executable that needs the QNX loader `/usr/lib/ldqnx-64.so.2`
- Learned to recognise and fix the three most common Windows build errors
- Booted QNX 8.0 in QEMU, connected from Windows with a verified host key, and ran your program on QNX

### The whole build in one place

```bat
call "C:\QNX\qnx800\qnxsdp-env.bat"
cd /d "%USERPROFILE%\Documents\qnx-hello"
qcc -V gcc_ntoaarch64le -Wall -g -o build\hello src\hello.c
echo %errorlevel%
aarch64-unknown-nto-qnx8.0.0-readelf -h build\hello
```

### Build and run on QNX in one place

```bat
qcc -V gcc_ntox86_64 -Wall -g -o build\hello_x86 src\hello.c
scp -F qnx_ssh_config.txt build\hello_x86 qnxvm:/tmp/hello
ssh -F qnx_ssh_config.txt qnxvm "chmod 755 /tmp/hello && /tmp/hello"
```

### Learn more

- [QNX Everywhere technical documentation](https://www.qnx.com/developers/docs/qnxeverywhere/)
- [QNX Codelabs](https://qnx.github.io/codelabs/)

---

## Companion project: QNX FirstBuild
Duration: 1:00

Everything in this codelab can be done by hand, and doing it by hand once is the best way to learn it. If you want a tool that repeats these steps for you, **QNX FirstBuild** is a separate, beginner-friendly Windows desktop application written by the author of this codelab. You don't need it for this codelab.

QNX FirstBuild:

- **Detects your QNX environment.** It finds QNX SDP 8.0, runs `qnxsdp-env.bat`, locates `qcc`, lists the installed targets, and checks that each target's tools can actually start on your PC.
- **Generates starter C projects** with a source file, a `build.bat` and a README.
- **Invokes the real QNX `qcc` compiler** from your SDP. It doesn't simulate builds or use another compiler, and it checks the ELF header of the result.
- **Explains common compiler errors** in plain English, including the spaces-in-path error and the `spawn of ... failed` / blocked-tool messages from the troubleshooting page. It always shows the original compiler message next to the explanation.
- **Generates build evidence reports** in TXT and HTML. They record the exact command, compiler output and exit code, and keep "compiled" separate from "run on a QNX target".

- **Runs your build on a QNX target** over SSH, has QNX recompute the file's SHA-256 to prove it is the same file, and records the real output.
- **Diagnoses the connection** with a Connection Doctor that checks each problem from part 2 of this codelab and never trusts a host key without your confirmation.

**Repository:** https://github.com/raseenaanwar/qnxfirstbuild
