id: qnx-resource-manager-read-write
title: Write a QNX Resource Manager That Handles Read and Write
summary: Write a QNX 8.0 resource manager (driver) on a Raspberry Pi, line by line. It registers the pathname /dev/hello, answers cat and echo like a file, and when you stop it, the rest of the system keeps running.
categories: Getting Started, Drivers
tags: beginner
platforms: Raspberry Pi 4, Raspberry Pi 5
published: 2026-12-12
featured: false
status: published
authors: Rahul Jeyaraj
feedback_link: https://github.com/qnx/codelabs/issues

# Write a QNX Resource Manager That Handles Read and Write

## Overview
Duration: 3:00

### The codelabs in this series

This is the first codelab in a planned series of nine. The series will take you from your first resource manager to one you design for a device of your own.

1. [Write a QNX resource manager that handles read and write](../qnx-resource-manager-read-write/) ***(you are here)***
2. Make a client wait until data is ready
3. Handle a GPIO interrupt in a resource manager
4. Read an I2C sensor from a resource manager
5. Run a resource manager without root and restart it after a crash
6. Write a touch driver as an mtouch plug-in
7. Write a network driver for io-sock
8. Build a CAN-to-Ethernet gateway
9. Design a resource manager for your own device

Codelabs 2 to 9 are coming.

### What this codelab is about

In this codelab you write a **resource manager** for QNX 8.0 and run it on a Raspberry Pi. On QNX, a resource manager does the job that a **device driver** does on Linux. A Linux device driver runs inside the kernel, so a crash in the driver can stop the whole system. A resource manager runs as a process in user space. When it crashes, the rest of the system keeps running. The fault is isolated. That is why QNX is used in cars and medical devices.

A resource manager registers a pathname and answers the messages that other processes send to it. Your resource manager, `hello`, registers the pathname `/dev/hello`. So every program on the Pi can read from and write to `/dev/hello` as if it were a file. This picture puts together what you'll see in your two terminals. Each `$` line is a command you type; the grey lines are what the programs print.

![Two terminal windows. Terminal 1 runs sudo ./hello and shows one line for each stage as the resource manager starts, one line for each message it gets, and then the line that the shell prints when the resource manager crashes. Terminal 2 reads /dev/hello with cat, changes its text with echo, reads it again, crashes the resource manager by writing crash to it, and still reads /dev/thermal.](two-terminals.svg)

In terminal 1 you run `hello`. In terminal 2 you read from `/dev/hello` with `cat`, write to it with `echo`, and then crash `hello` on purpose. The crash doesn't affect the other resource managers on the Pi. `rpi_thermal` still answers for `/dev/thermal`.

### What you'll build

You write the resource manager's source file, `hello.c`, starting from an empty file. Each step adds a few lines and explains them. After each step you build the program and try it on the Pi itself.

### What you'll need

- A **Raspberry Pi 4 Model B** or a **Raspberry Pi 5**, with 2, 4 or 8 GB of memory, and its power supply. QNX recommends 8 GB. The 1 GB Raspberry Pi 4 is not supported.
- A **microSD card** of 32 GB or more. The next step puts QNX on it.
- A **network** for the Pi, through an Ethernet cable to your router or through Wi-Fi
- A **computer** on the same network, with Windows, macOS or Linux
- **Basics of C:** functions, structs, pointers, `printf`

The Pi needs no wiring, screen or keyboard. Every QNX idea and every command is explained the first time you meet it.

<aside class="positive">
<strong>Where QNX runs.</strong> QNX 8.0 runs on many processors and boards, each through a <em>board support package</em> (BSP). To learn on, QNX gives away a ready-to-run system, the <em>Quick Start Target Image</em>, for the Raspberry Pi 4, the Raspberry Pi 5, and QEMU, an emulator that runs QNX on a PC with Ubuntu. This codelab uses the image for the Raspberry Pi.
</aside>

### If you use an AI assistant

AI assistants often answer QNX questions as if QNX were Linux, or with code for older QNX versions. These facts are for the assistant, and you don't need to understand them yet. Before you ask an assistant anything about this codelab, paste them in:

```console
# Paste this into your AI assistant
I am using QNX 8.0 (not Linux) on a Raspberry Pi with the QNX Quick Start image.
- Drivers on QNX are ordinary user-space processes called resource managers,
  not kernel modules.
- I build on the Pi with cc (QNX clang). There is no qcc on the Pi.
- Registering a pathname such as /dev/hello needs root; I use sudo.
- In QNX 8.0, InterruptAttach() was removed, and receive IDs have the type
  rcvid_t, not int.
- Include <sys/iofunc.h> before <sys/dispatch.h>.
Answer for QNX 8.0 only, and say so if you are not sure something exists in QNX 8.0.
```

<aside class="positive">
Every command and every output shown was run on a Raspberry Pi 4 Model B with the QNX 8.0 Quick Start image (build of 2026-09-02).
</aside>

## Set up your Pi
Duration: 20:00

In this step you put QNX on a microSD card and start your Pi with it. If your Pi already runs the QNX 8.0 Quick Start image, skip this step.

This QNX video shows the whole process from start to finish. It uses a Raspberry Pi 5. For a Raspberry Pi 4, everything is the same except the package you pick below and the names of its files.

<video id="zrk8L-q_fCU"></video>

The steps, in order:

1. Get the free QNX licence for non-commercial use, as [this short codelab](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/) shows.
2. Install the [QNX Software Center](https://www.qnx.com/download/group.html?programid=29178) and sign in. Install **QNX SDP 8.0**, the QNX Software Development Platform, and then the **Quick Start Target Image** for your Pi. Pick `com.qnx.qnx800.quickstart.rpi4` for a Raspberry Pi 4, or `com.qnx.qnx800.quickstart.rpi5` for a Raspberry Pi 5.
3. Join the image's parts into one image file. For a Raspberry Pi 4, the package puts them in the directory `qnx800\images\rpi4` in your home directory, which on Windows is your own folder in `C:\Users`. They are three files whose names end in `.tar.gz.0`, `.tar.gz.1` and `.tar.gz.2`. For a Raspberry Pi 5, the file `README.md` next to them gives their names.

On Windows, join them and unpack them in PowerShell:

```sh
# On your computer (Windows PowerShell)
cd $HOME\qnx800\images\rpi4
cmd /c copy /b qnx_sdp8.0_rpi4_quickstart_*.tar.gz.* rpi4.tar.gz
tar -xzf rpi4.tar.gz
```

On macOS or Linux, run QNX's own script, which does the same:

```sh
# On your computer (macOS or Linux)
cd ~/qnx800/images/rpi4
sh unpack_rpi4_image.sh
```

Both make the image file `rpi4.img`, about 13 GB, in a new directory `rpi4` there.

4. Write the image to the microSD card with [Raspberry Pi Imager](https://www.raspberrypi.com/software/). Choose *Use custom*, pick `rpi4.img` and your card, and answer **No** when it offers to customise the settings. When it has finished, Imager ejects the card.
5. If your Pi uses Wi-Fi, take the card out and put it back in. Your computer then shows the card's boot partition as a drive.

<aside class="negative">
<strong>Don't format the card.</strong> When you put the card back in, Windows may offer to format a drive. Choose <strong>Cancel</strong>. Formatting erases QNX from the card.
</aside>

On the boot partition, open the file `wpa_supplicant.conf`, or make it if it isn't there, and write your network's name and password in it like this:

```console
# wpa_supplicant.conf, on the card's boot partition
network={
    ssid="your network's name"
    key_mgmt=WPA-PSK
    psk="your network's password"
}
```

6. Put the card in the Pi, plug in the Ethernet cable if you use one, and switch the Pi on. Give it a few minutes to start.

QNX's [installation guide](https://www.qnx.com/developers/docs/qnxeverywhere/com.qnx.doc.target_images/topic/qsti/install.html) explains each step in more detail, if you need it.

## Log in from two terminals
Duration: 5:00

`ssh` opens a terminal on another computer over the network. You'll use it to type commands on the Pi from your own computer.

On **Windows**, open **PowerShell** from the Start menu and type:

```sh
# On your computer (Windows PowerShell)
ssh -m hmac-sha2-256 qnxuser@qnxpi.local
```

On **macOS or Linux**, open a terminal and type:

```sh
# On your computer (macOS or Linux)
ssh qnxuser@qnxpi.local
```

The first time, `ssh` asks whether you trust the Pi. Type `yes` and press Enter. Then type the password, `qnxuser`. The screen shows nothing while you type a password; that is normal.

You are logged in when you see this prompt:

```console
[qnxuser@qnxpi ~]$
```

Everything you type at this prompt now runs on the Pi.

Now open a second window and log in the same way. You need two, because your resource manager keeps terminal 1 busy while it runs. Put the two windows side by side, as in the picture on the first page:

- **Terminal 1**, on the left, runs your resource manager.
- **Terminal 2**, on the right, uses it.

<aside class="positive">
<strong>Reading the boxes.</strong> A box that starts with a line such as <code># Terminal 1</code> holds a command, and that line says which window to type it in. You may paste the <code>#</code> line too, because the terminal ignores it. A box with no <code>#</code> line shows what you should see.
</aside>

<aside class="negative">
On Windows, if you see <code>Corrupted MAC on input</code>, you left out <code>-m hmac-sha2-256</code>. If <code>qnxpi.local</code> isn't found, use the Pi's IP address instead of <code>qnxpi.local</code>. Your router's list of devices shows it. If you can't open that list, connect a screen to the Pi's HDMI 0 port, next to its power port, and switch the Pi on again. QNX's Welcome screen then shows the Pi's network connection.
</aside>

## Meet a resource manager
Duration: 5:00

Before you write a resource manager, look at one that already runs on the Pi. Meet `rpi_thermal`, a resource manager that lets any program read the temperature of the Pi's chip.

A program finds `rpi_thermal` through a pathname. A **pathname** is a symbolic name that tells a program where to find a file, directory, device, or service within the directory hierarchy based at root (`/`). `rpi_thermal` registers the pathname `/dev/thermal`. When a program reads `/dev/thermal`, `rpi_thermal` replies with the temperature, in °C.

Read it with `cat`. `cat` opens a pathname, reads it, and prints what comes back.

```sh
# Terminal 2
cat /dev/thermal
```

It prints:

```console
58.39[qnxuser@qnxpi ~]$
```

Your temperature may be different. The text doesn't end with a new line, so your prompt follows on the same line.

`cat` read `/dev/thermal` the way it reads any file. It called `open()` on the pathname, and then `read()`. The reply to that `read()` came from `rpi_thermal`, a running process.

**You have read from a resource manager using its pathname.**

Is `/dev/thermal` a file? `ls -l` describes a pathname:

```sh
# Terminal 2
ls -l /dev/thermal
```

It prints:

```console
nrw-rw-r--  1 root root 0 1970-01-01 00:00 /dev/thermal
```

The first letter, `n`, means a special named file. Where a regular file shows its size, `/dev/thermal` shows 0, and its date is 1970-01-01, which is time 0. Unlike a regular file, `/dev/thermal` has no data on the microSD card. `rpi_thermal` answers for it instead.

To see `rpi_thermal` running, list the running processes with `pidin`. The process belongs to **root**, the administrator, and `pidin` shows you only your own processes. So run it as root:

```sh
# Terminal 2
sudo pidin | grep thermal
```

- `sudo` runs a command as root. On the Quick Start image, it doesn't ask for a password. If it ever does, the password is `qnxuser`.
- `|`, called a pipe, passes the list from `pidin` to `grep`.
- `grep thermal` keeps only the lines that contain *thermal*.

It prints:

```console
  847903   1 system/bin/rpi_thermal        10r RECEIVE        1
```

| **Value** | **Meaning** |
|---|---|
| `847903` | process ID. Yours will be different. |
| `1` | thread ID |
| `system/bin/rpi_thermal` | the program that the process runs |
| `10r` | priority 10, and `r` for round-robin scheduling |
| `RECEIVE` | state of the thread. RECEIVE is short for RECEIVE-blocked, which means that the thread waits for a message. |
| `1` | what the thread is blocked on. Here, channel 1, where `rpi_thermal` receives its messages. |

A **channel** is where a process receives messages. Each process numbers its own channels. A thread that waits on a channel is **RECEIVE-blocked**. It uses no CPU time until a message arrives. If you have written firmware, this is like a core asleep until an interrupt.

When you ran `cat`, it sent `rpi_thermal` a message, and `rpi_thermal` replied with the temperature. Then `rpi_thermal` went back to waiting for a new message. A process that sends messages to a resource manager, like `cat` here, is a **client**.

## Start your resource manager
Duration: 6:00

Now you write a resource manager of your own, starting from an empty file. It works like `rpi_thermal`. It is a process called `hello`. It registers the pathname `/dev/hello` and waits on a channel for messages. When `echo` writes text to `/dev/hello`, `hello` keeps it. When `cat` reads `/dev/hello`, `hello` replies with the text.

![In terminal 2, echo sends the resource manager hello a write message with the text, and hello replies with how many bytes it took. cat sends a read message, and hello replies with the text. In terminal 1, hello is a process that registers the pathname /dev/hello and waits on its channel, RECEIVE-blocked.](hello-at-work.svg)

Your resource manager starts as a C source file, `hello.c`. The Quick Start image comes with a C compiler, `cc`, which builds the program `hello` from it on the Pi itself. In this step you make `hello.c`, build it, and run it. It does nothing yet. Each step after this one adds a few lines, until `hello` does everything in the picture.

First, make a directory for your code and move into it, in **terminal 1**:

```sh
# Terminal 1
mkdir -p ~/hello && cd ~/hello
```

- `mkdir -p ~/hello` makes the directory `hello` in your home directory, `~`. `-p` stops it from complaining if the directory is already there.
- `&&` runs the second command if the first one worked.
- `cd ~/hello` moves into the directory.

Open a new file in **nano**, a small text editor that runs in the terminal:

```sh
# Terminal 1
nano hello.c
```

<aside class="positive">
<strong>nano keys.</strong> The arrow keys move the cursor. <strong>Ctrl+O</strong>, then Enter, saves. <strong>Ctrl+X</strong> leaves nano. <strong>Ctrl+W</strong> finds text. <strong>Ctrl+K</strong> deletes the line the cursor is on. <strong>Alt+U</strong> undoes. Don't press Ctrl+Z. In a terminal it pauses nano and takes you back to the prompt. If that happens, type <code>fg</code> and press Enter to return. If you prefer vi or vim, both are installed.
</aside>

Copy these lines and paste them into nano. To paste, right-click in the terminal window, or use your terminal's paste keys:

```c
/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * hello.c is a QNX resource manager. It registers the pathname
 * /dev/hello, and then waits for other processes to send it messages.
 * When an _IO_WRITE message arrives, it keeps the text. When an
 * _IO_READ message arrives, it replies with that text.
 */

/* Headers */

int
main(void)
{
	/* TODO 1: Create a channel. */

	/* TODO 2: Fill the tables. */

	/* TODO 3: Set the attributes. */

	/* TODO 4: Register a pathname. */

	/* TODO 5: Wait for messages. */
}
```

The comment at the top says that the code has the Apache 2.0 licence. Then it says what the program will do when it is finished. The comment `/* Headers */` marks where the `#include` lines go. Inside `main()`, five numbered TODO comments mark the five stages of a resource manager. You replace one TODO in each of the next five steps.

Save with **Ctrl+O**, then **Enter**, and leave nano with **Ctrl+X**.

Build the program with `cc`:

```sh
# Terminal 1
cc -Wall -o hello hello.c
```

- `-Wall` turns on warnings.
- `-o hello` names the program `hello`.

`cc` prints nothing when the build works with no warnings. Look at the two files:

```sh
# Terminal 1
ls -l
```

For example:

```console
-rwxr-xr-x  1 qnxuser qnxuser 9240 2026-11-30 05:35 hello
-rw-r--r--  1 qnxuser qnxuser  514 2026-11-30 05:35 hello.c
```

The `x` letters in `rwxr-xr-x` mean that `hello` can be run. Run it:

```sh
# Terminal 1
./hello
```

- `./hello` runs the program `hello` in this directory.

It prints nothing and returns to the prompt, because `main()` has no code yet.

Your file should now match [hello-c1-5.c](https://github.com/qnx/codelabs/blob/main/markdown/qnx-resource-manager-read-write/steps/hello-c1-5.c).

## Create a channel
Duration: 6:00

Your resource manager's `main()` works in five stages:

![The five stages of main(), as five boxes named like their steps. Stages 1 to 4 run once, at the start. 1, create a channel, with dispatch_create. 2, fill the tables, with iofunc_func_init. 3, set the attributes, with iofunc_attr_init. 4, register a pathname, with resmgr_attach. Stage 5 runs for ever. 5, wait for messages, with dispatch_block and dispatch_handler. Stage 1 is highlighted.](main-steps-1.svg)

You write one stage in each step, starting with stage 1 in this step.

Messages from other processes will arrive on a channel, like the one `rpi_thermal` waits on. Stage 1 creates it. Open the file again:

```sh
# Terminal 1
nano hello.c
```

Paste these two lines below the line `/* Headers */`:

```c
#include <stdio.h>
#include <sys/dispatch.h>
```

`#include` brings in a header, which declares functions for your code. `sys/dispatch.h` is QNX's header for the dispatch functions, which create the channel and wait on it. `stdio.h` declares `perror()`, which prints an error, and `fprintf()`, which prints a line.

Now replace `/* TODO 1: Create a channel. */` with these lines. Then read their comment:

```c
	dispatch_t *dpp;

	/*
	 * 1. Create a channel. The messages that other processes send to
	 *    /dev/hello will arrive on it.
	 */
	dpp = dispatch_create();
	if (dpp == NULL) {
		perror("dispatch_create");
		return (1);
	}
	fprintf(stderr, "hello: channel created\n");
```

[dispatch_create()](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/d/dispatch_create.html) creates a channel and returns a **dispatch handle**, `dpp`. If `dispatch_create()` fails, it returns `NULL`. Then `perror()` prints the error. `main()` returns 1, which tells the shell that the program failed.

If the channel is created, `fprintf()` prints `hello: channel created`. It works like `printf()`, but it writes to `stderr`, the error output, which the terminal shows at once. Each stage you add prints one line like this one, so terminal 1 shows how far your resource manager got.

Your file should now match [hello-c1-6.c](https://github.com/qnx/codelabs/blob/main/markdown/qnx-resource-manager-read-write/steps/hello-c1-6.c).

Save, leave nano, and build and run the program:

```sh
# Terminal 1
cc -Wall -o hello hello.c && ./hello
```

It prints:

```console
hello: channel created
```

So `dispatch_create()` worked. The program created a channel and ended.

## Fill the tables
Duration: 6:00

Other processes will send your resource manager two kinds of message. A **connect message** comes when a process opens a pathname, for example with `open()`. An **I/O message** comes when it reads or writes, such as an `_IO_READ` message or an `_IO_WRITE` message. For each kind there is a table that says which function handles which message, the **connect table** and the **I/O table**. Stage 2 fills both.

![The five stages of main(), as five boxes named like their steps. Stages 1 to 4 run once, at the start. 1, create a channel, with dispatch_create. 2, fill the tables, with iofunc_func_init. 3, set the attributes, with iofunc_attr_init. 4, register a pathname, with resmgr_attach. Stage 5 runs for ever. 5, wait for messages, with dispatch_block and dispatch_handler. Stages 1 and 2 are highlighted.](main-steps-2.svg)

Open the file:

```sh
# Terminal 1
nano hello.c
```

The tables are declared in QNX's header `sys/iofunc.h`. Replace the two `#include` lines with these three lines:

```c
#include <stdio.h>
#include <sys/iofunc.h>		/* must come before sys/dispatch.h */
#include <sys/dispatch.h>
```

The order matters. Step 16 says why.

Paste the two tables below the `#include` lines:

```c
/*
 * Two tables of handlers say which function handles which kind of
 * message. The connect table is for connect messages, such as the one
 * open() sends. The I/O table is for I/O messages, such as _IO_READ and
 * _IO_WRITE.
 */
static resmgr_connect_funcs_t connect_funcs;
static resmgr_io_funcs_t io_funcs;
```

Each table is a structure with one function pointer for each kind of message. The QNX reference shows the whole declaration of the connect table, [resmgr_connect_funcs_t](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/r/resmgr_connect_funcs_t.html), and of the I/O table, [resmgr_io_funcs_t](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/r/resmgr_io_funcs_t.html).

Replace `/* TODO 2: Fill the tables. */` with stage 2:

```c
	/*
	 * 2. Fill both tables with QNX's POSIX-layer default functions. They
	 *    already handle open, read, write and close, so the resource
	 *    manager works before we write any handler of our own. Later we
	 *    replace some of them.
	 */
	iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs,
	    _RESMGR_IO_NFUNCS, &io_funcs);
	fprintf(stderr, "hello: tables filled\n");
```

[iofunc_func_init()](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/i/iofunc_func_init.html) fills every row of both tables with one of QNX's **POSIX-layer default functions**. POSIX is the standard that defines `open()`, `read()`, `write()` and the other C functions that programs use on files. The default functions answer the messages that those C functions send. `_RESMGR_CONNECT_NFUNCS` and `_RESMGR_IO_NFUNCS` are the number of rows in each table.

The tables are `static`, so C sets every row to `NULL` when the program starts. `NULL` means that no function handles that message. Here are some rows before and after `iofunc_func_init()`:

| **Table** | **Row** | **Before** | **After** |
|---|---|---|---|
| connect | `open` | `NULL` | [iofunc_open_default](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/i/iofunc_open_default.html) |
| connect | `unlink` | `NULL` | `NULL` |
| I/O | `read` | `NULL` | [iofunc_read_default](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/i/iofunc_read_default.html) |
| I/O | `write` | `NULL` | [iofunc_write_default](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/i/iofunc_write_default.html) |
| I/O | `close_ocb` | `NULL` | [iofunc_close_ocb_default](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/i/iofunc_close_ocb_default.html) |
| I/O | `stat` | `NULL` | [iofunc_stat_default](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/i/iofunc_stat_default.html) |
| I/O | `lseek` | `NULL` | [iofunc_lseek_default](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/i/iofunc_lseek_default.html) |

A few rows stay `NULL`, such as `unlink`. In later steps you put your own functions in the `read` and `write` rows.

If you have written firmware, each table is like an interrupt vector table, with one handler for each kind of message. If you know Linux drivers, these two tables do the job of the one `file_operations` structure.

Your file should now match [hello-c1-7.c](https://github.com/qnx/codelabs/blob/main/markdown/qnx-resource-manager-read-write/steps/hello-c1-7.c).

Save, leave nano, and build and run the program:

```sh
# Terminal 1
cc -Wall -o hello hello.c && ./hello
```

It prints:

```console
hello: channel created
hello: tables filled
```

The tables are ready, but no message can reach them yet.

## Set the attributes
Duration: 4:00

`ls -l` showed that `/dev/thermal` is a special named file, that its owner is root, and that its permissions are `rw-rw-r--`. Every pathname has details like these, and the resource manager that registers it sets them. Your resource manager keeps them in an **I/O attribute structure**. Stage 3 sets it.

![The five stages of main(), as five boxes named like their steps. Stages 1 to 4 run once, at the start. 1, create a channel, with dispatch_create. 2, fill the tables, with iofunc_func_init. 3, set the attributes, with iofunc_attr_init. 4, register a pathname, with resmgr_attach. Stage 5 runs for ever. 5, wait for messages, with dispatch_block and dispatch_handler. Stages 1 to 3 are highlighted.](main-steps-3.svg)

Open the file:

```sh
# Terminal 1
nano hello.c
```

Paste these lines below the line `static resmgr_io_funcs_t io_funcs;`:

```c
/*
 * The I/O attribute structure holds what ls -l shows about /dev/hello,
 * such as its type and its permissions.
 */
static iofunc_attr_t attr;
```

Replace `/* TODO 3: Set the attributes. */` with stage 3:

```c
	/*
	 * 3. Set the I/O attribute structure. /dev/hello is a character
	 *    special file. The two NULLs say that there is no other
	 *    attribute structure to copy, and no client whose information
	 *    to use.
	 */
	iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);
	fprintf(stderr, "hello: attributes set\n");
```

The second argument of [iofunc_attr_init()](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/i/iofunc_attr_init.html) is the **mode**. It holds the file type, `S_IFCHR`, and the permissions, `0666`.

`S_IFCHR` is the file type of devices such as `/dev/null` and the serial port `/dev/ser1`. `/dev/hello` is a device too.

`0666` lets anyone read and write `/dev/hello`.

`ls -l` shows both. Try it on `/dev/null`:

```sh
# Terminal 2
ls -l /dev/null
```

It prints:

```console
crw-rw-rw-  1 root root 1,   0 2026-11-30 13:33 /dev/null
```

The first letter, `c`, is the file type `S_IFCHR`. The `rw-rw-rw-` after it is the permissions `0666`. These are the file types you'll meet most, and their letters:

| **Constant** | **Letter** | **File type** | **On your Pi** |
|---|---|---|---|
| `S_IFREG` | `-` | regular file | `hello.c` |
| `S_IFDIR` | `d` | directory | `/data` |
| `S_IFCHR` | `c` | character special file | `/dev/null`, `/dev/ser1` |
| `S_IFNAM` | `n` | special named file | `/dev/thermal` |

QNX's page on [struct stat](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/s/stat_struct.html) lists the other file types.

Your file should now match [hello-c1-8.c](https://github.com/qnx/codelabs/blob/main/markdown/qnx-resource-manager-read-write/steps/hello-c1-8.c).

Save, leave nano, and build and run the program:

```sh
# Terminal 1
cc -Wall -o hello hello.c && ./hello
```

It prints:

```console
hello: channel created
hello: tables filled
hello: attributes set
```

You'll see these attributes in step 10, once `/dev/hello` exists.

<form>
  <name>Predict: when /dev/hello exists, how will ls -l start its line?</name>
  <input type="radio" value="nrw-rw-r--, like /dev/thermal">
  <input type="radio" value="crw-rw-rw-">
  <input type="radio" value="-rw-r--r--, like hello.c">
</form>

## Register a pathname
Duration: 8:00

`procnto` is the QNX **microkernel and process manager**. It carries every message between processes. It also keeps the **pathname space**, a table of every registered pathname and the resource manager that registered it. Stage 4 adds `/dev/hello` to it.

![The five stages of main(), as five boxes named like their steps. Stages 1 to 4 run once, at the start. 1, create a channel, with dispatch_create. 2, fill the tables, with iofunc_func_init. 3, set the attributes, with iofunc_attr_init. 4, register a pathname, with resmgr_attach. Stage 5 runs for ever. 5, wait for messages, with dispatch_block and dispatch_handler. Stages 1 to 4 are highlighted.](main-steps-4.svg)

Your resource manager is a process like the ones already on your Pi, such as `rpi_thermal`. Each one registers its pathname with `procnto`:

![Three resource managers in user space, devb-sdmmc-bcm2711 for the microSD card, rpi_thermal for the chip temperature, and hello, your resource manager. Each registers its pathname with procnto, the microkernel and process manager. The pathname space in procnto lists /data, registered by devb-sdmmc-bcm2711, /dev/thermal, registered by rpi_thermal, and /dev/hello, registered by hello.](pathname-space.svg)

Open the file:

```sh
# Terminal 1
nano hello.c
```

Stage 4 needs two more headers. Paste these lines below the `#include` lines:

```c
#include <errno.h>
#include <string.h>
```

`errno.h` declares `errno`, the number of the last error, and names for the numbers, such as `EPERM`. `string.h` declares `strerror()`, which turns that number into text.

Paste the pathname below the `#include` lines:

```c
/* The pathname our resource manager will register. */
#define HELLO_PATH	"/dev/hello"
```

Replace `/* TODO 4: Register a pathname. */` with stage 4:

```c
	/*
	 * 4. Register the pathname /dev/hello. If that fails, say why and
	 *    stop.
	 */
	if (resmgr_attach(dpp, NULL, HELLO_PATH, _FTYPE_ANY, 0,
	    &connect_funcs, &io_funcs, &attr) == -1) {
		fprintf(stderr, "hello: resmgr_attach %s: %s\n", HELLO_PATH,
		    strerror(errno));
		if (errno == EPERM)
			fprintf(stderr, "hello: start it as root: sudo ./hello\n");
		return (1);
	}
	fprintf(stderr, "hello: %s registered\n", HELLO_PATH);
```

[resmgr_attach()](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/r/resmgr_attach.html) does two things. It registers `/dev/hello` with `procnto`, so that `open()` can find your channel. It also links the pathname to your two tables and your attribute structure, so that [dispatch_handler()](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/d/dispatch_handler.html) can find them in stage 5, when a message arrives.

The other three arguments of [resmgr_attach()](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/r/resmgr_attach.html) take the plain choice:

- `NULL` lets QNX pick limits for your resource manager, such as the largest message it takes.
- `_FTYPE_ANY` lets an ordinary `open()` reach `/dev/hello`. The other values are for special services, such as message queues.
- `0` sets no flags, so `/dev/hello` is a single file, and a client must open that exact name.

If `resmgr_attach()` fails, it returns -1, and `errno` says why. Your code prints the error and returns 1.

Your file should now match [hello-c1-9.c](https://github.com/qnx/codelabs/blob/main/markdown/qnx-resource-manager-read-write/steps/hello-c1-9.c).

Save, leave nano, and build the program:

```sh
# Terminal 1
cc -Wall -o hello hello.c
```

### Run it as yourself

You are logged in as `qnxuser`, not root.

<form>
  <name>Predict: what happens when you start the resource manager as qnxuser?</name>
  <input type="radio" value="It registers /dev/hello and ends.">
  <input type="radio" value="It stops with an error.">
  <input type="radio" value="It hangs and never returns to the prompt.">
</form>

Run it and see:

```sh
# Terminal 1
./hello
```

It prints:

```console
hello: channel created
hello: tables filled
hello: attributes set
hello: resmgr_attach /dev/hello: Operation not permitted
hello: start it as root: sudo ./hello
```

So it stops with an error. Stages 1 to 3 worked and printed their lines. Then `resmgr_attach()` failed in stage 4, and your code printed the last two lines. Only root may register a pathname in the pathname space. This protects the system, because an ordinary process can't pose as a resource manager. Once the pathname is registered, a resource manager can give up root. Codelab 5, "Run a resource manager without root and restart it after a crash", will show how.

### Run it as root

```sh
# Terminal 1
sudo ./hello
```

It prints:

```console
hello: channel created
hello: tables filled
hello: attributes set
hello: /dev/hello registered
```

Then it returns to the prompt, because `main()` ends after stage 4.

<form>
  <name>Predict: hello registered /dev/hello and ended. What does ls -l /dev/hello show now?</name>
  <input type="radio" value="A line for /dev/hello, owned by root.">
  <input type="radio" value="No such file or directory.">
</form>

Look for the pathname:

```sh
# Terminal 2
ls -l /dev/hello
```

It prints:

```console
ls: /dev/hello: No such file or directory
```

So `/dev/hello` is not there. A pathname stays registered while the process that registered it runs. `hello` ended at once, so `/dev/hello` went with it. The next step makes `hello` stay.

## Wait for messages
Duration: 6:00

Stage 5 waits for a message, handles it, and waits again, for ever. A resource manager such as `rpi_thermal` spends most of its life here.

![The five stages of main(), as five boxes named like their steps. Stages 1 to 4 run once, at the start. 1, create a channel, with dispatch_create. 2, fill the tables, with iofunc_func_init. 3, set the attributes, with iofunc_attr_init. 4, register a pathname, with resmgr_attach. Stage 5 runs for ever. 5, wait for messages, with dispatch_block and dispatch_handler. All five stages are highlighted.](main-steps-5.svg)

Open the file:

```sh
# Terminal 1
nano hello.c
```

Paste this line below the line `dispatch_t *dpp;`:

```c
	dispatch_context_t *ctp;
```

Replace `/* TODO 5: Wait for messages. */` with stage 5:

```c
	/*
	 * 5. Wait for a message, handle it, and wait again, for ever.
	 */
	ctp = dispatch_context_alloc(dpp);
	if (ctp == NULL) {
		perror("dispatch_context_alloc");
		return (1);
	}
	fprintf(stderr, "hello: waiting for messages\n");
	for (;;) {
		if (dispatch_block(ctp) == NULL) {
			perror("dispatch_block");
			return (1);
		}
		dispatch_handler(ctp);
	}
```

[dispatch_context_alloc()](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/d/dispatch_context_alloc.html) makes the **dispatch context**, `ctp`, which holds one message while your resource manager handles it. It must come after `resmgr_attach()`, because it fails while nothing is attached to the dispatch handle. Then `fprintf()` prints `hello: waiting for messages`. It prints this line once, before the loop, because the loop runs once for every message.

In the loop, [dispatch_block()](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/d/dispatch_block.html) waits until a message arrives. Then `dispatch_handler()` looks up the message in your tables and calls the function it finds there. For now, every row holds one of QNX's default functions. `for (;;)` loops for ever, so `main()` never reaches its end.

Your file should now match [hello-c1-10.c](https://github.com/qnx/codelabs/blob/main/markdown/qnx-resource-manager-read-write/steps/hello-c1-10.c).

Save, leave nano, and build and start the resource manager. The `&&` runs `sudo ./hello` if `cc` worked:

```sh
# Terminal 1
cc -Wall -o hello hello.c && sudo ./hello
```

It prints:

```console
hello: channel created
hello: tables filled
hello: attributes set
hello: /dev/hello registered
hello: waiting for messages
```

This time it doesn't return to the prompt, because it is in stage 5, waiting for messages. Leave it running, and go to **terminal 2**:

```sh
# Terminal 2
ls -l /dev/hello
```

For example:

```console
crw-rw-rw-  1 root root 0,   1 2026-11-30 05:39 /dev/hello
```

There is your pathname. It starts with `crw-rw-rw-`, the file type and permissions that stage 3 set. Was your prediction right? Its owner is root, because you started `hello` with `sudo`.

Now look at the process:

```sh
# Terminal 2
sudo pidin | grep hello
```

For example:

```console
10973237   1 ./hello                       10r RECEIVE        1
```

Its state is RECEIVE, like `rpi_thermal`, because `dispatch_block()` is waiting on channel 1 for the first message.

If `pidin` shows more than one line, an older `hello` is still running. Two resource managers can register the same pathname, and the newest one answers. Step 23, "Troubleshooting", says how to stop the older one.

If you know FUSE on Linux, the idea is alike. A process in user space answers for a pathname. On QNX, every driver works this way.

Stop it by pressing **Ctrl+C** in terminal 1. The next step sends it a message.

## Follow a write
Duration: 4:00

In this step you write to `/dev/hello`, and follow the messages behind the write. Start your resource manager again:

```sh
# Terminal 1
sudo ./hello
```

It prints:

```console
hello: channel created
hello: tables filled
hello: attributes set
hello: /dev/hello registered
hello: waiting for messages
```

Use `echo` to write to `/dev/hello`. `echo` prints its text, and the `>` sends that text to `/dev/hello` instead of to the screen:

```sh
# Terminal 2
echo "Hello from terminal 2" > /dev/hello
```

It prints nothing, so the write worked. A failed write prints an error.

Five messages make this write happen:

![A sequence diagram of a write. Two bands. In the microkernel and process manager band, procnto. In the user space band, echo (a client, in your shell, terminal 2) and hello (your resource manager, terminal 1), which is waiting for messages. Time runs down the page. Message 1: the open function called by echo asks procnto who registered /dev/hello. procnto looks up the pathname space. Message 2: procnto answers that hello registered it. Message 3: open sends hello a connect message, and the default open function replies. Message 4: write sends hello an _IO_WRITE message with the bytes Hello from terminal 2. Message 5: hello replies with how many bytes it took.](write-sequence.svg)

1. The `>` opens `/dev/hello`, and `open()` asks `procnto` who registered it.
2. `procnto` looks in the pathname space and answers `hello`.
3. `open()` sends `hello` a connect message. The default open function in your connect table replies.
4. `write()` sends `hello` an `_IO_WRITE` message, with the bytes in it.
5. `hello` replies with how many bytes it took.

`echo` is a client, like `cat` in step 4. After the open, a client sends its messages straight to the resource manager's channel. It doesn't ask the process manager again. The microkernel in `procnto` still carries every message and every reply.

Where did your text go?

<form>
  <name>Predict: what does cat /dev/hello print?</name>
  <input type="radio" value="Hello from terminal 2">
  <input type="radio" value="Nothing">
  <input type="radio" value="An error">
</form>

Read `/dev/hello` to check:

```sh
# Terminal 2
cat /dev/hello
```

It prints nothing, so your text is gone. QNX's default write function replies that it took every byte, but it keeps none. Its default read function replies with no bytes. The next steps replace both default functions with your own.

Stop the resource manager by pressing **Ctrl+C** in terminal 1.

## Take a write
Duration: 8:00

In this step you write `hello_write()`, your own function for `_IO_WRITE` messages. For now, it prints the size of each write, but it doesn't keep the text you write.

![The five parts of hello_write(), as five boxes. It runs once for each _IO_WRITE message. 1, check the open, with iofunc_write_verify. 2, count the bytes, with _IO_WRITE_GET_NBYTES. 3, keep the bytes, with resmgr_msgget. 4, show the write, with fprintf. 5, reply with a count, with _IO_SET_WRITE_NBYTES. Parts 2, 4 and 5 are highlighted.](write-steps-1.svg)

The numbers in the code comments are the parts in the picture. Parts 1 and 3 come in later steps.

Open the file:

```sh
# Terminal 1
nano hello.c
```

Paste this function below the line `static iofunc_attr_t attr;`:

```c
/*
 * hello_write() handles _IO_WRITE messages. It runs each time a client
 * writes to /dev/hello.
 */
static int
hello_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
	size_t nbytes;

	/* 2. Count the bytes that the client wants to write. */
	nbytes = _IO_WRITE_GET_NBYTES(msg);

	/* 4. Show the write in terminal 1. */
	fprintf(stderr, "hello: _IO_WRITE message with %zu bytes\n", nbytes);

	/* 5. Reply with the number of bytes we took. */
	_IO_SET_WRITE_NBYTES(ctp, (long)nbytes);
	return (_RESMGR_NPARTS(0));
}
```

`hello_write()` gets three arguments. `ctp` is the context from stage 5, which holds this message. `msg` is the `_IO_WRITE` message. `ocb` belongs to the client's `open()`, and step 16, "Use the offset", says what it holds.

`_IO_WRITE_GET_NBYTES()` reads from the message how many bytes the client wants to write. `_IO_SET_WRITE_NBYTES()` sets the number that the client's `write()` returns. Returning [_RESMGR_NPARTS(0)](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/r/_resmgr_nparts.html) makes the library send the reply for you, with no data in it.

Now put the function in the I/O table. In stage 2, paste this line below the `iofunc_func_init()` call, above the line that prints `hello: tables filled`:

```c
	io_funcs.write = hello_write;
```

From now on, `_IO_WRITE` messages go to `hello_write()`.

If you have written firmware, `hello_write()` is where your own logic goes, like the body of an interrupt handler. The rest of `hello.c` stays much the same from driver to driver.

Your file should now match [hello-c1-12.c](https://github.com/qnx/codelabs/blob/main/markdown/qnx-resource-manager-read-write/steps/hello-c1-12.c).

Save, leave nano, and build and start the resource manager:

```sh
# Terminal 1
cc -Wall -o hello hello.c && sudo ./hello
```

<form>
  <name>Predict: you write Hello from terminal 2, which has 21 characters. How many bytes does hello_write() get?</name>
  <input type="radio" value="21">
  <input type="radio" value="22">
  <input type="radio" value="23">
</form>

Write to it again:

```sh
# Terminal 2
echo "Hello from terminal 2" > /dev/hello
```

Terminal 1 shows the message:

```console
hello: channel created
hello: tables filled
hello: attributes set
hello: /dev/hello registered
hello: waiting for messages
hello: _IO_WRITE message with 22 bytes
```

So `hello_write()` got 22 bytes, the 21 characters you typed and the newline that `echo` adds at the end. It told `echo` that it took all 22, but it didn't keep them.

Stop the resource manager by pressing **Ctrl+C** in terminal 1.

## Keep the bytes
Duration: 10:00

In the last step, `hello_write()` didn't keep the text. In this step you add a buffer, `text`, and copy each write into it. The buffer starts with a greeting, so that a read has something to return before anyone writes.

![The five parts of hello_write(), as five boxes. It runs once for each _IO_WRITE message. 1, check the open, with iofunc_write_verify. 2, count the bytes, with _IO_WRITE_GET_NBYTES. 3, keep the bytes, with resmgr_msgget. 4, show the write, with fprintf. 5, reply with a count, with _IO_SET_WRITE_NBYTES. Parts 2 to 5 are highlighted.](write-steps-2.svg)

Open the file:

```sh
# Terminal 1
nano hello.c
```

Paste these lines below the line `static iofunc_attr_t attr;`:

```c
/*
 * The text that clients write and read. It lives in a buffer of
 * HELLO_MAX bytes, and text_len says how many of them are in use.
 */
#define HELLO_MAX	64
#define HELLO_GREETING	"Hello from a QNX resource manager\n"

static char text[HELLO_MAX] = HELLO_GREETING;
static size_t text_len = sizeof(HELLO_GREETING) - 1;
```

`text` starts with the greeting, `HELLO_GREETING`. `text_len` says how many bytes of `text` are in use, so it starts at the greeting's length, 34. `sizeof(HELLO_GREETING)` gives 35, because it also counts the `\0` that ends every C string, so the `- 1` leaves the `\0` out.

In `hello_write()`, replace these two lines:

```c
	/* 4. Show the write in terminal 1. */
	fprintf(stderr, "hello: _IO_WRITE message with %zu bytes\n", nbytes);
```

with these lines:

```c
	/* 3. Keep the bytes, if they fit with room left for a '\0'. */
	if (nbytes > sizeof(text) - 1)
		return (EFBIG);
	if (resmgr_msgget(ctp, text, nbytes, sizeof(msg->i)) == -1)
		return (errno);
	text_len = nbytes;
	text[text_len] = '\0';

	/* 4. Show the write in terminal 1. */
	fprintf(stderr, "hello: _IO_WRITE message with %zu bytes: %s", nbytes,
	    text);
	if (nbytes == 0 || text[nbytes - 1] != '\n')
		fprintf(stderr, "\n");
```

If the bytes don't fit, `hello_write()` answers with the error `EFBIG`, "File too large". This check comes first, to stop a **buffer overflow**. `text` holds 64 bytes. A longer write would spill past its end and overwrite other data in `hello`.

[resmgr_msgget()](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/r/resmgr_msgget.html) copies the bytes into `text`. The message starts with a header, `msg->i`, and the bytes come after it, so the copy starts at `sizeof(msg->i)`. If a long write doesn't fit in the message that arrived, `resmgr_msgget()` gets the rest from the client. If it fails, it returns -1, and `errno` says why.

`text_len` then says how long the new text is, and the `\0` after it lets `fprintf()` print it.

`hello` has one thread, the one `pidin` showed in step 10. So it handles one message at a time, and a write can't change `text` while a read is using it. `text` needs no lock.

Your file should now match [hello-c1-13.c](https://github.com/qnx/codelabs/blob/main/markdown/qnx-resource-manager-read-write/steps/hello-c1-13.c).

Save, leave nano, and build and start the resource manager:

```sh
# Terminal 1
cc -Wall -o hello hello.c && sudo ./hello
```

Write to it:

```sh
# Terminal 2
echo "Hello from terminal 2" > /dev/hello
```

Terminal 1 now shows the text:

```console
hello: channel created
hello: tables filled
hello: attributes set
hello: /dev/hello registered
hello: waiting for messages
hello: _IO_WRITE message with 22 bytes: Hello from terminal 2
```

Your resource manager keeps the text now. The buffer has room for 63 bytes and the `\0`, so try a longer line:

```sh
# Terminal 2
echo "0123456789012345678901234567890123456789012345678901234567890123" > /dev/hello
```

It prints:

```console
-bash: echo: write error: File too large
```

`hello_write()` answered with `EFBIG`, and `bash` printed its text. An error goes back to the client in the reply, like the byte count.

Leave the resource manager running for the next step.

## Check a write
Duration: 6:00

A client can open `/dev/hello` for reading only. Can it still write to it?

Each file a program has open has a number, its **file descriptor**. Every program starts with three file descriptors open.

- 0 is for input, the keyboard.
- 1 is for output, the terminal.
- 2 is for error messages, the terminal.

The shell can open a file for a command before the command runs, for example as file descriptor 3, because it is the next free one. It can also send the command's output to that file, instead of to file descriptor 1. This line does both for `echo`:

```sh
# Terminal 2
echo "sneaky" 3< /dev/hello >&3
```

- `3< /dev/hello` opens `/dev/hello` for reading only, as file descriptor 3.
- `>&3` sends what `echo` prints to file descriptor 3, instead of to the terminal.

So `echo` writes to a file that was opened for reading only.

<form>
  <name>Predict: what happens?</name>
  <input type="radio" value="echo fails, because /dev/hello was opened for reading only.">
  <input type="radio" value="hello_write() takes the bytes.">
</form>

Look at terminal 1:

```console
hello: _IO_WRITE message with 7 bytes: sneaky
```

So `hello_write()` took the bytes. Nothing on the way checks how the client opened `/dev/hello`. That is your resource manager's job, and QNX's documentation says that every write handler should start with [iofunc_write_verify()](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/i/iofunc_write_verify.html).

If you know Linux drivers, the kernel's VFS checks that the file was opened for writing before your write function runs. On QNX, your resource manager checks it.

![The five parts of hello_write(), as five boxes. It runs once for each _IO_WRITE message. 1, check the open, with iofunc_write_verify. 2, count the bytes, with _IO_WRITE_GET_NBYTES. 3, keep the bytes, with resmgr_msgget. 4, show the write, with fprintf. 5, reply with a count, with _IO_SET_WRITE_NBYTES. All five parts are highlighted.](write-steps-3.svg)

Stop the resource manager by pressing **Ctrl+C** in terminal 1, and open the file:

```sh
# Terminal 1
nano hello.c
```

In `hello_write()`, paste this line below the line `size_t nbytes;`:

```c
	int status;
```

Paste the checks above the comment `/* 2. Count the bytes that the client wants to write. */`:

```c
	/* 1. Check the open, and that this is a plain write. */
	status = iofunc_write_verify(ctp, msg, ocb, NULL);
	if (status != EOK)
		return (status);
	if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
		return (ENOSYS);
```

`iofunc_write_verify()` checks that the client opened `/dev/hello` for writing. The `if` on `msg->i.xtype` turns away anything but a plain write. A `pwrite()`, for example, brings its own offset, which `hello_write()` doesn't handle, so the client gets `ENOSYS`, "Function isn't implemented". `EOK`, which is 0, means a check passed.

Your file should now match [hello-c1-14.c](https://github.com/qnx/codelabs/blob/main/markdown/qnx-resource-manager-read-write/steps/hello-c1-14.c).

Save, leave nano, and build and start the resource manager:

```sh
# Terminal 1
cc -Wall -o hello hello.c && sudo ./hello
```

Try the same line again:

```sh
# Terminal 2
echo "sneaky" 3< /dev/hello >&3
```

It prints:

```console
-bash: echo: write error: Bad file descriptor
```

`iofunc_write_verify()` saw that the client opened `/dev/hello` for reading only, and `hello` replied with the error `EBADF`, "Bad file descriptor". A normal `echo` still works, because it opens the pathname for writing.

Leave the resource manager running for the next step.

## Reply to a read
Duration: 8:00

`hello` now keeps the text and checks each write. In this step you add `hello_read()`, so that a client can read the text back. First, with `hello` still running from the last step, see what a read does now:

```sh
# Terminal 2
cat /dev/hello
```

It prints nothing, because QNX's default read function is still in your I/O table. The `read()` in `cat` sends `hello` an `_IO_READ` message, as a write sends an `_IO_WRITE` message. For a read, the reply carries the bytes back.

![The five parts of hello_read(), as five boxes. It runs once for each _IO_READ message. 1, check the open, with iofunc_read_verify. 2, find what's left, with ocb->offset. 3, show the read, with fprintf. 4, reply with text, with MsgReply. 5, move the offset on, with ocb->offset += nbytes. Parts 3 and 4 are highlighted.](read-steps-1.svg)

Stop the resource manager by pressing **Ctrl+C** in terminal 1, and open the file:

```sh
# Terminal 1
nano hello.c
```

Paste this function below `hello_write()`, above the line `int` that starts `main()`:

```c
/*
 * hello_read() handles _IO_READ messages. It runs each time a client
 * reads from /dev/hello.
 */
static int
hello_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
	size_t len = text_len;		/* how much text there is now */

	/* 3. Show the read in terminal 1. */
	fprintf(stderr, "hello: _IO_READ message, replying with %zu bytes\n",
	    len);

	/* 4. Reply with the text. */
	MsgReply(ctp->rcvid, (long)len, text, len);

	return (_RESMGR_NOREPLY);
}
```

[MsgReply()](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreply.html) sends the reply. Its four arguments are:

- `ctp->rcvid`, the receive ID, which says which client gets the reply
- the number that the client's `read()` returns
- where the bytes start
- how many bytes there are

`hello_write()` let the library send its reply. `hello_read()` sends its own, so it returns `_RESMGR_NOREPLY`, which tells the library not to reply a second time.

Put the function in the I/O table. Paste this line above the line `io_funcs.write = hello_write;`:

```c
	io_funcs.read = hello_read;
```

Your file should now match [hello-c1-15.c](https://github.com/qnx/codelabs/blob/main/markdown/qnx-resource-manager-read-write/steps/hello-c1-15.c).

Save, leave nano, and build and start the resource manager:

```sh
# Terminal 1
cc -Wall -o hello hello.c && sudo ./hello
```

<form>
  <name>Predict: what does cat /dev/hello print now?</name>
  <input type="radio" value="Hello from a QNX resource manager, once.">
  <input type="radio" value="Nothing.">
  <input type="radio" value="Hello from a QNX resource manager, again and again.">
</form>

Try it:

```sh
# Terminal 2
cat /dev/hello
```

It prints:

```console
Hello from a QNX resource manager
Hello from a QNX resource manager
Hello from a QNX resource manager
...
```

The greeting comes again and again, and doesn't stop. Press **Ctrl+C** in terminal 2 to stop `cat`. Terminal 1 filled with lines like these:

```console
hello: channel created
hello: tables filled
hello: attributes set
hello: /dev/hello registered
hello: waiting for messages
hello: _IO_READ message, replying with 34 bytes
hello: _IO_READ message, replying with 34 bytes
hello: _IO_READ message, replying with 34 bytes
```

`cat` calls `read()` until a reply holds no bytes. Every reply from `hello_read()` holds all 34, so `cat` never stops. The next step fixes this.

Stop the resource manager by pressing **Ctrl+C** in terminal 1.

## Use the offset
Duration: 8:00

For the text to end, each read must start where the last one stopped. So `hello` must remember, for each client, how far it has read. QNX's library gives every `open()` its own **OCB**, open control block, and passes it to your handlers as `ocb`. Its **offset**, `ocb->offset`, says how far that client has read, and starts at 0.

If you know Linux drivers, the OCB is like `struct file`, and `ocb->offset` is like `f_pos`.

This is why step 7 puts `sys/iofunc.h` before `sys/dispatch.h`. Both headers set the type of `ocb`, and the first one wins. `sys/iofunc.h` sets a structure with fields, such as `offset`. `sys/dispatch.h` sets `void`, which has no fields, so `ocb->offset` would fail to build.

![The five parts of hello_read(), as five boxes. It runs once for each _IO_READ message. 1, check the open, with iofunc_read_verify. 2, find what's left, with ocb->offset. 3, show the read, with fprintf. 4, reply with text, with MsgReply. 5, move the offset on, with ocb->offset += nbytes. Parts 2 to 5 are highlighted.](read-steps-2.svg)

Open the file:

```sh
# Terminal 1
nano hello.c
```

In `hello_read()`, paste this line below the line that starts with `size_t len`:

```c
	size_t left, nbytes;
```

Paste these lines above the comment `/* 3. Show the read in terminal 1. */`:

```c
	/* 2. Find what's left, and send no more than the client asked for. */
	left = ocb->offset < (off_t)len ? len - (size_t)ocb->offset : 0;
	nbytes = _IO_READ_GET_NBYTES(msg);	/* how many it asked for */
	if (nbytes > left)
		nbytes = left;
```

`left` is how many bytes this client hasn't read yet. `nbytes` is how many it asked for, but no more than `left`.

Now `nbytes` is the number of bytes to send. To show it for each read, replace `len` with `nbytes` in the `fprintf()` call:

```c
	fprintf(stderr, "hello: _IO_READ message, replying with %zu bytes\n",
	    nbytes);
```

Then replace the line that starts with `MsgReply` with these lines:

```c
	MsgReply(ctp->rcvid, (long)nbytes, text + (len - left), nbytes);

	/* 5. Move the offset on. */
```

The reply now starts at the first byte the client hasn't read, `text + (len - left)`.

Write the next line yourself. Below the comment `/* 5. Move the offset on. */`, add the line that moves the offset on by the bytes you sent.

Your file should now match [hello-c1-16.c](https://github.com/qnx/codelabs/blob/main/markdown/qnx-resource-manager-read-write/steps/hello-c1-16.c).

Save, leave nano, and build and start the resource manager:

```sh
# Terminal 1
cc -Wall -o hello hello.c && sudo ./hello
```

<aside class="negative">
<strong>An error at ocb-&gt;offset?</strong> If <code>cc</code> says <code>member reference base type 'void' is not a structure or union</code>, the line that includes <code>sys/iofunc.h</code> is below the line that includes <code>sys/dispatch.h</code>. Move the <code>sys/iofunc.h</code> line up, above the <code>sys/dispatch.h</code> line, and build again.
</aside>

<form>
  <name>Predict: you run cat /dev/hello once. How many _IO_READ messages does your resource manager get?</name>
  <input type="radio" value="One">
  <input type="radio" value="Two">
  <input type="radio" value="34, one for each byte of the text">
</form>

Read it:

```sh
# Terminal 2
cat /dev/hello
```

It prints:

```console
Hello from a QNX resource manager
```

And terminal 1 shows:

```console
hello: channel created
hello: tables filled
hello: attributes set
hello: /dev/hello registered
hello: waiting for messages
hello: _IO_READ message, replying with 34 bytes
hello: _IO_READ message, replying with 0 bytes
```

**Two** messages for one `cat`. The second reply holds no bytes, which means **end of file**, so `cat` stops:

![A sequence diagram of two reads. One thick bar on cat shows that it runs from its first read until it stops, and waits in read() for each reply. A thick bar on hello shows each run of hello_read(). cat sends an _IO_READ message. The offset is 0 with 34 bytes left, so hello replies with 34 bytes of text, and cat prints them. cat sends another _IO_READ message. The offset is 34 with nothing left, so hello replies with 0 bytes. 0 bytes means end of file, so cat stops.](two-reads.svg)

Read it once more, and the same two messages arrive. Every `open()` gets a new OCB, and its offset starts at 0.

Now write, and read back what you wrote:

```sh
# Terminal 2
echo "Hello from terminal 2" > /dev/hello
cat /dev/hello
```

It prints:

```console
Hello from terminal 2
```

Terminal 1 shows each message as it arrives:

```console
hello: _IO_WRITE message with 22 bytes: Hello from terminal 2
hello: _IO_READ message, replying with 22 bytes
hello: _IO_READ message, replying with 0 bytes
```

`echo` sent an `_IO_WRITE` message, your resource manager kept the bytes, and the next read returned them. Any program that reads `/dev/hello` now gets the new text. Leave the resource manager running for the next step.

## Check a read
Duration: 6:00

Reads need the same checks as writes. First, see why, with a line like the one in step 14:

```sh
# Terminal 2
cat 3> /dev/hello <&3
```

- `3> /dev/hello` opens `/dev/hello` for writing only, as file descriptor 3.
- `<&3` makes `cat` read from file descriptor 3, instead of from the keyboard.

So `cat` reads from a file that was opened for writing only.

It prints:

```console
Hello from terminal 2
```

So `hello_read()` replied anyway.

![The five parts of hello_read(), as five boxes. It runs once for each _IO_READ message. 1, check the open, with iofunc_read_verify. 2, find what's left, with ocb->offset. 3, show the read, with fprintf. 4, reply with text, with MsgReply. 5, move the offset on, with ocb->offset += nbytes. All five parts are highlighted.](read-steps-3.svg)

Now write the checks yourself too. Stop the resource manager by pressing **Ctrl+C** in terminal 1, open `hello.c`, and add to `hello_read()` what you added to `hello_write()` in step 14, "Check a write":

- the line `int status;`, below `size_t left, nbytes;`
- the two checks, above the comment that starts with `2. Find what's left`, with [iofunc_read_verify()](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/i/iofunc_read_verify.html) in place of `iofunc_write_verify()`. A one-line comment is enough, such as "1. Check the open, as in hello_write(), this time for reading."

Save, leave nano, and build and start the resource manager:

```sh
# Terminal 1
cc -Wall -o hello hello.c && sudo ./hello
```

Try the same line again:

```sh
# Terminal 2
cat 3> /dev/hello <&3
```

It prints:

```console
cat: -: Bad file descriptor
```

And a normal read still works:

```sh
# Terminal 2
cat /dev/hello
```

It prints:

```console
Hello from a QNX resource manager
```

Your text, "Hello from terminal 2", is gone. It was in the memory of the old `hello`, and the new `hello` starts with the greeting.

If `cc` reports an error, or the line doesn't fail, compare your `hello_read()` with [hello-c1-17.c](https://github.com/qnx/codelabs/blob/main/markdown/qnx-resource-manager-read-write/steps/hello-c1-17.c).

Your `hello.c` is finished.

## Crash a resource manager
Duration: 8:00

A real driver can still have a bug, and a bug can crash it. In this step, you give `hello` a bug on purpose, crash it, and see what keeps running.

Stop the resource manager by pressing **Ctrl+C** in terminal 1, and open the file:

```sh
# Terminal 1
nano hello.c
```

In `hello_write()`, paste these lines above the comment `/* 5. Reply with the number of bytes we took. */`:

```c
	/* A bug on purpose: on "crash", write through a NULL pointer. */
	if (strcmp(text, "crash\n") == 0)
		*(volatile int *)NULL = 1;
```

`echo` ends its text with a newline, so the check compares the text with `"crash\n"`. On that text, `hello` writes through a NULL pointer, to memory that the process doesn't have. `volatile` makes the compiler keep the write.

Save, leave nano, and build and start the resource manager:

```sh
# Terminal 1
cc -Wall -o hello hello.c && sudo ./hello
```

First, write to it as before:

```sh
# Terminal 2
echo "Hello from terminal 2" > /dev/hello
```

Now send it the word that crashes it:

```sh
# Terminal 2
echo "crash" > /dev/hello
```

It prints:

```console
-bash: echo: write error: No such process
```

Terminal 1 shows the two messages, then one line from the shell, and returns to its prompt:

```console
hello: channel created
hello: tables filled
hello: attributes set
hello: /dev/hello registered
hello: waiting for messages
hello: _IO_WRITE message with 22 bytes: Hello from terminal 2
hello: _IO_WRITE message with 6 bytes: crash
segmentation violation     sudo ./hello
```

The write through the NULL pointer is an invalid memory reference. QNX sends `hello` the signal **SIGSEGV**, a segmentation violation, and the process ends. The shell prints the name of the signal and then the command. `echo` was waiting for the reply to its message, and the process it sent the message to is gone, so its write fails with `No such process`.

Is the pathname gone?

```sh
# Terminal 2
ls -l /dev/hello
```

It prints:

```console
ls: /dev/hello: No such file or directory
```

Yes. `/dev/hello` went away with `hello`. Now check what did **not** stop:

```sh
# Terminal 2
cat /dev/thermal
```

For example:

```console
59.37[qnxuser@qnxpi ~]$
```

The temperature resource manager still answers, and both terminals still work. Only `hello` and its pathname are gone:

![Before the crash, user space holds your two terminals, the ssh connections, rpi_thermal, devb-sdmmc-bcm2711 and hello, and the pathname space lists /data, /dev/thermal and /dev/hello. After the crash, everything is still there except hello and the /dev/hello entry.](stop-it.svg)

This is **fault isolation**. Where drivers run inside the kernel, a bug in one driver can stop the whole machine. On QNX, a driver that crashes is one process that stops, like your `hello`. That is why QNX is used where a fault must stay small, such as in cars and medical devices.

Now take the bug out. Open the file again, and delete the lines you pasted:

```sh
# Terminal 1
nano hello.c
```

Your file should now match [hello-c1-17.c](https://github.com/qnx/codelabs/blob/main/markdown/qnx-resource-manager-read-write/steps/hello-c1-17.c) again.

Save, leave nano, and build and start the resource manager:

```sh
# Terminal 1
cc -Wall -o hello hello.c && sudo ./hello
```

Read it:

```sh
# Terminal 2
cat /dev/hello
```

It prints:

```console
Hello from a QNX resource manager
```

`hello` works again, and starts with its greeting. Codelab 5, "Run a resource manager without root and restart it after a crash", will make it start again by itself.

## Check your resource manager
Duration: 3:00

A script, [check-codelab-1.sh](https://github.com/qnx/codelabs/blob/main/markdown/qnx-resource-manager-read-write/check-codelab-1.sh), checks the six things your resource manager should do. It starts and stops the resource manager itself, so first stop yours by pressing **Ctrl+C** in terminal 1. Then download the script with `curl -LO`, which keeps the file's name, and run it with `sh`. `U` holds the start of the web address, so that the second line stays short:

```sh
# Terminal 1
U=https://raw.githubusercontent.com/qnx/codelabs/main/markdown
curl -LO $U/qnx-resource-manager-read-write/check-codelab-1.sh
sh check-codelab-1.sh
```

It prints:

```console
PASS  ./hello exists and is executable
PASS  as qnxuser, the resource manager refuses to start
PASS  as root, /dev/hello appears
PASS  cat /dev/hello prints text and stops
PASS  echo to /dev/hello changes what cat prints
PASS  after kill, /dev/hello is gone

6 passed, 0 failed
```

If a line says FAIL, the line under it gives a hint about where to look.

## Check what you understood
Duration: 3:00

Answer these without looking back and without an AI assistant. Pick one answer for each question. The next page explains every answer.

<form>
  <name>Question 1. You ran ./hello as qnxuser and got Operation not permitted. Why?</name>
  <input type="radio" value="The program has a bug that sudo hides.">
  <input type="radio" value="Only root may register a pathname.">
  <input type="radio" value="The file hello was not executable.">
</form>

<form>
  <name>Question 2. Who stopped echo sneaky from writing to /dev/hello after you opened it for reading only?</name>
  <input type="radio" value="The microkernel.">
  <input type="radio" value="bash.">
  <input type="radio" value="Your resource manager, with iofunc_write_verify().">
</form>

<form>
  <name>Question 3. Why did cat stop after printing the text once?</name>
  <input type="radio" value="Its second read got a reply of 0 bytes, which means end of file.">
  <input type="radio" value="cat always reads exactly one line.">
  <input type="radio" value="The resource manager closed /dev/hello after the first reply.">
</form>

<form>
  <name>Question 4. Your hello crashed. Why did everything else keep working?</name>
  <input type="radio" value="procnto started hello again at once.">
  <input type="radio" value="Other programs kept a copy of the text.">
  <input type="radio" value="hello was a process like any other. When it crashed, only it and its pathname went away.">
</form>

## Answers
Duration: 2:00

### 1. Why Operation not permitted?

- ✗ **The program has a bug that sudo hides.** The same program worked with `sudo`, so it isn't a bug.
- ✓ **Only root may register a pathname.** That is how QNX stops an ordinary process from posing as a resource manager.
- ✗ **The file hello was not executable.** It ran, and printed your own error message.

### 2. Who stopped echo sneaky?

- ✗ **The microkernel.** Before you added the checks, the same line reached `hello_write()`, which took the bytes.
- ✗ **bash.** `bash` printed the error, but the error came in the reply from `hello`.
- ✓ **Your resource manager**, with `iofunc_write_verify()`. It saw that the client opened `/dev/hello` for reading only, and `hello` replied with `EBADF`.

### 3. Why did cat stop?

- ✓ **Its second read got a reply of 0 bytes, which means end of file.** `hello_read()` replies with 0 bytes once the offset reaches the end of the text.
- ✗ **cat always reads exactly one line.** With your first `hello_read()`, `cat` printed the same line again and again.
- ✗ **The resource manager closed /dev/hello after the first reply.** A resource manager can't close a client's file. `cat` closed it itself, after the empty reply.

### 4. Why did everything else keep working?

- ✗ **procnto started hello again at once.** `ls` showed that `/dev/hello` was gone until you started the resource manager yourself.
- ✗ **Other programs kept a copy of the text.** After the restart, the text was the greeting again, so nobody kept a copy.
- ✓ **hello was a process like any other.** When it crashed, only it and its pathname went away, and the other resource managers never needed it.

If you missed one, go back to the step it came from and try it again.

## Make it yours
Duration: 10:00

Pick one or more. Each one is a few lines, and you can check it with `cat` and `echo`.

- **Your own greeting.** Make `cat` print a greeting of your own before anyone writes. Which line changes? Keep it shorter than 64 bytes, the size of `text`.
- **A reset word.** Make `echo reset > /dev/hello` bring back the greeting.
- **Your own pathname.** Make the resource manager register a pathname of your own, such as `/dev/greeting`, instead of `/dev/hello`. Which line changes? Does the check script still pass? Read the script to find out.
- **A counter.** Make every read return how many times the device has been opened, such as `opened 3 times`. Hint: QNX calls a function in the connect table for every `open()` too. Write your own, which starts with `static int` and the line `hello_open(resmgr_context_t *ctp, io_open_t *msg, RESMGR_HANDLE_T *handle, void *extra)`. Put it in the table with `connect_funcs.open = hello_open;`, and have it call [iofunc_open_default()](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/i/iofunc_open_default.html) with the same four arguments before it counts.

## Troubleshooting
Duration: 2:00

| **What you see** | **What it means** |
|---|---|
| `Corrupted MAC on input` when you log in from Windows | Add `-m hmac-sha2-256` to the `ssh` command. |
| `qnxpi.local` isn't found | Use the Pi's IP address instead. Your router's list of devices shows it. QNX's Welcome screen, on a screen connected to the Pi's HDMI 0 port, shows the Pi's network connection. If the Pi isn't in the list, check the network cable or `wpa_supplicant.conf`, and see QNX's installation guide. |
| nano disappeared, and the terminal says `Stopped nano hello.c` | You pressed Ctrl+Z. Type `fg` and press Enter to get nano back. |
| `hello: resmgr_attach /dev/hello: Operation not permitted` | You started it without root. Use `sudo ./hello`. |
| `member reference base type 'void' is not a structure or union` when you build | `sys/iofunc.h` must be included **before** `sys/dispatch.h`. |
| Your change does nothing, or `cat` shows an old text | An older copy of your resource manager is still running. A second resource manager can register the same pathname, and the newest one answers. To stop them all, run `sudo pidin \| grep hello`, then `sudo kill` with each number it shows. |
| `pidin \| grep hello` shows nothing while the resource manager runs | `pidin` hides root's processes from you. Use `sudo pidin`. |
| `cat /dev/hello` never stops | In step 15, "Reply to a read", that is what should happen. Press Ctrl+C. After step 16, "Use the offset", check the line `ocb->offset += nbytes;`. |

## What's next
Duration: 1:00

You wrote a QNX resource manager, line by line. It registered a pathname, answered `_IO_WRITE` and `_IO_READ` messages, checked how each client opened it, and when it stopped, the rest of the system carried on.

### What you did, in QNX words

- You wrote a **resource manager** and registered its **pathname** in the **pathname space** with `resmgr_attach()`.
- You saw it wait **RECEIVE-blocked**, and reply to each client, with `MsgReply()` or through the library.
- You checked each client's access with `iofunc_write_verify()` and `iofunc_read_verify()`.
- You saw **fault isolation**. A stopped resource manager is one stopped process.

### Where this shows up

Every driver on QNX is a resource manager of this shape, such as the ones behind `/dev/thermal`, `/dev/gpio`, the I2C buses `/dev/i2c0` and `/dev/i2c1`, the serial ports, and the microSD card. The read and write functions are where your own logic goes. The rest stays much the same from driver to driver.

If you have written firmware, the read and write functions are like your interrupt handlers. If you know Linux drivers, they are the functions you would put in `file_operations`, but here they run in a process, not in the kernel.

### Coming next in the series

**Codelab 2, Make a client wait until data is ready.** What if `cat` asks for data your resource manager doesn't have yet? You'll keep the client waiting, without polling and using no CPU time, until there is something to say.

After that, Codelabs 3 and 4 will take your resource manager to the Pi's hardware. It will handle a GPIO interrupt in Codelab 3, and read an I2C sensor in Codelab 4.

### Read more

- [Writing a Resource Manager](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.resmgr/topic/about.html) (QNX 8.0 documentation)
- [QNX Codelabs](https://qnx.github.io/codelabs/)
