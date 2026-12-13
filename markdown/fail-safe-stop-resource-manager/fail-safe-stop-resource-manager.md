id: fail-safe-stop-resource-manager
title: A Fail-Safe Stop in a QNX Resource Manager
summary: Read, build and break a QNX 8.0 driver whose device file stops a motor when the program writing to it closes, crashes or freezes, against a simulated needle rig in QEMU.
categories: Storage & Hardware, Real-Time & Safety
tags: intermediate
platforms: QEMU, macOS
published: 2026-12-13
featured: false
status: published
authors: Faith Ogundimu
feedback_link: https://github.com/qnx/codelabs/issues

# A Fail-Safe Stop in a QNX Resource Manager

## Overview
Duration: 3:00

A machine that moves things needs a rule for the moment its software fails: stop. Many machines have a hold-to-run control, a handle or pedal the operator must keep holding: let go, and the motor stops, whatever the reason for letting go. That is a fail-safe stop: if whatever drives the motor fails, the motor stops.

This codelab puts that rule in a QNX 8.0 device driver, and you read it, build it and break it on purpose. A program opens the device file `/dev/needle` and keeps writing commands to it. If that program closes the file, crashes, is killed or freezes, the driver stops the motor. The program never has to say goodbye, and it cannot forget to.

![A writer is killed with kill -9 while the needle advances, and the simulated rig prints HALT (STOP from QNX) at once](kill-the-writer.gif)

The driver is `rm_needle`, taken from Puncture, a demonstration model (not for clinical use) built for the QNX Global Hackathon: a servo pushes a syringe needle into silicone practice skin, and QNX stops it at a set depth past the point where it first touches the skin. You need none of that hardware. A small Python program on your computer plays the rig. It simulates the needle and the skin, and, like a real motor controller, it halts the needle by itself if it hears nothing from QNX for 150 ms.

```
 your computer                              QNX 8.0 in QEMU
 +----------------------------+             +-----------------------------------------+
 | fake_rig.py                |  TCP 5602   | rm_needle (serves /dev/needle)          |
 |  simulated needle and skin |<------------|  rule 1  one writer at a time           |
 |  halts by itself after     |  one line   |  rule 2  STOP sticks until RESUME       |
 |  150 ms of silence         |  per command|  rule 3  writer closes or dies: STOP    |
 +----------------------------+             |  rule 4  heartbeats only while the      |
                                            |          writer keeps writing           |
                                            |        ^ open / write / close           |
                                            |        |                                |
                                            |  a writer: your shell, rm_smoke,        |
                                            |  or, in Puncture, the guard             |
                                            +-----------------------------------------+
```

### What you'll learn

* What a resource manager is, and how `open()`, `write()` and `close()` on a device file reach an ordinary process as messages
* How a resource manager refuses a second writer and makes a stop stick
* Why a resource manager hears about a client's death, and how to turn that into a stop
* How heartbeats turn a frozen client into silence that the hardware can act on
* How to test all of it in QEMU with no hardware, by breaking it on purpose

### What you'll need

* A Mac or a Linux PC of your own, with QNX SDP 8.0 installed under the free non-commercial licence (see [Get a Free Non-Commercial QNX 8.0 License](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/#0)). The licence is for your own machines: do not install the SDK on a cloud server.
* A QNX 8.0 target running in QEMU that you can log in to over SSH as root (the next page covers this).
* Python 3 and git on your computer.
* Enough C to read a function and a struct. Every QNX call is explained as it appears.

### A companion page and a walkthrough video

Keep the companion page open beside this codelab: [puncture-qnx.web.app/codelab](https://puncture-qnx.web.app/codelab/). It plays a 74-second walkthrough video of the four failures you will cause, recorded from this codelab's own commands, with a button for each chapter. It also ticks off the steps as you go, and animates what the simulated needle feels in each failure (nothing in the air, a sharp rise at the touch, then a steady climb as it presses on) and which layer stops it.

<aside>
<strong>NOTE:</strong> This is a teaching model of a safety pattern. It is not a medical device and it is not certified for any safety use.
</aside>

## Before you start
Duration: 6:00

### A QNX 8.0 target in QEMU

This codelab was run on a Mac with Apple silicon, against QNX 8.0 for 64-bit ARM (`aarch64le`) in QEMU, with an image built by the SDP's own `mkqnximage`. If you already have a QNX 8.0 target in QEMU that you can reach over SSH as root, skip to "How QNX will reach your computer".

**Mac with Apple silicon (the set-up this codelab was tested on):**

1. The SDP's host tools are Linux programs, so run them in a Linux container from QNX's [docker-mac](https://gitlab.com/qnx/projects/docker-mac) project. Its `docker-create-container.sh` makes a container called `qnx-build`, with your Mac's home folder mounted at `/home/<your user name>`, so `~` means the same folder inside and outside it.
2. If you have no SSH key yet, make one on your Mac with `ssh-keygen -t ed25519`. Then build an image inside the container, in a new folder under your home folder. The two `source` lines load the SDP's tools, as docker-mac's own `welcome.sh` does, and `--ssh-ident` puts your public key on the image for root:
    ```bash
    docker exec -it qnx-build bash
    source /usr/local/qnx/env/bin/activate
    source ~/qnx800/qnxsdp-env.sh
    mkdir -p ~/qnxprojects/targets/failsafe-qemu && cd ~/qnxprojects/targets/failsafe-qemu
    mkqnximage --type=qemu --arch=aarch64le --ssh-ident=$HOME/.ssh/id_ed25519.pub
    exit
    ```
3. Boot the image from a terminal on your Mac (not in the container), in the same folder, with QEMU from Homebrew in software emulation:
    ```bash
    cd ~/qnxprojects/targets/failsafe-qemu
    qemu-system-aarch64 -machine virt -cpu cortex-a57 -smp 2 -accel tcg -m 1G \
      -drive file=output/disk-qemu.vmdk,if=none,id=drv0 -device virtio-blk-device,drive=drv0 \
      -netdev user,id=net0,hostfwd=tcp:127.0.0.1:2222-:22 -device virtio-net-device,netdev=net0 \
      -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-device,rng=rng0 \
      -kernel output/ifs.bin -nographic
    ```

Near its end the build prints `Target type: qemu`, `Architecture: aarch64le` and `Security: no`. When you boot, QNX's console appears in that terminal and reports `Startup complete`. Leave it running; `Ctrl+A` then `X` quits QEMU.

<aside>
<strong>Mac notes (checked on 8 Dec 2026):</strong> QEMU's Apple hardware acceleration (<code>-accel hvf</code>) stopped with a GICv3 assertion when booting QNX 8.0 for ARM on an M4 Mac, so use <code>-accel tcg</code>. The docker-mac recipe failed to build as published because its base image was <code>ubuntu:20.04</code>; changing it to <code>ubuntu:22.04</code> fixed it. The community notes at github.com/evaaliya/qnx-macos-qemu list further pitfalls.
</aside>

**Linux PC:** follow [Running the Quick Start Target Image (QSTI) on QEMU using Ubuntu](https://qnx.github.io/codelabs/setup-qsti-qemu-on-ubuntu/#0), or build an image with `mkqnximage --type=qemu --arch=x86_64`. The three programs compile for x86_64 with this codelab's `Makefile` (step 9 shows how), but the codelab itself has been run only on the Mac set-up above.

### How QNX will reach your computer

The driver in QNX opens a network connection out to the simulated rig on your computer. This codelab uses QEMU's user-mode network with SSH forwarded to port 2222, as in the boot command above and in the Epiphany and llama.cpp codelabs:

```bash
-netdev user,id=net0,hostfwd=tcp:127.0.0.1:2222-:22
```

On a user-mode network, QNX reaches your computer at the address `10.0.2.2`, and QEMU hands those connections to `127.0.0.1` on your computer. That is the driver's default, so there is nothing to configure.

If your target sits on a bridge instead (the WSL codelab uses one called `virbr0`), QNX reaches your computer at the bridge's own address (`ip -4 addr show virbr0` shows it). Start the rig with `--bind <that address>` and the drivers with `-h <that address>`. The bridged set-up has not been tested with this codelab.

### Log in to the target

On your computer:

```bash
ssh -p 2222 root@localhost uname -a
```

You should see one line that starts with `QNX`. On the author's image it was:

```
QNX noname 8.0.0 2026/10/30-09:09:47EDT QEMU_virt aarch64le
```

`noname` is `mkqnximage`'s default host name. This codelab writes `ssh -p 2222 root@localhost` wherever it logs in; if you reach your target another way (another port, a key file), use your own command each time.

<aside>
<strong>NOTE:</strong> Recent OpenSSH on macOS warns that the connection "is not using a post-quantum key exchange algorithm". The warning concerns the SSH server in the QNX image and does not affect this codelab.
</aside>

The drivers run as **root**. Putting a name under `/dev` needs the *pathspace* ability, which root has and other users do not by default. On an image built with `mkqnximage`, `--ssh-ident` lets you log in as root directly. The Quick Start image is set up differently: the WSL codelab logs in as root at its console, and other codelabs log in as `qnxuser` and use `sudo`. This codelab was tested only as root on an image built with `mkqnximage`.

## Get the code and start the simulated rig
Duration: 4:00

Clone the repository on your computer:

```bash
git clone https://github.com/faith-ogun/Puncture.git
cd Puncture
```

These are the files you will use:

| File | What it is |
|---|---|
| `qnx/rm_needle/rm_needle.c` | The driver you will study. It serves `/dev/needle`. |
| `qnx/rm_force/rm_force.c` | The force sensor's driver. It serves `/dev/force`. The test client reads it; you do not need to study it. |
| `qnx/tests/rm_smoke.c` | A test client: it opens `/dev/needle`, checks the rules, and drives the needle for a few seconds. |
| `qnx/include/puncture_dev.h` | Shared definitions: ports, timings and the line format sent to the rig. |
| `qnx/common/link.c` | Small helpers: a TCP connection, a clock and thread priority. |
| `qnx/Makefile` | Builds the programs with `qcc`, the QNX compiler. |
| `bridge/fake_rig.py` | The simulated rig. It runs on your computer. |

### Using an AI coding agent?

The repository ships an optional skill for Claude Code and other agents that read Agent Skills: [`skills/fail-safe-stop-tutor/SKILL.md`](https://github.com/faith-ogun/Puncture/blob/main/skills/fail-safe-stop-tutor/SKILL.md). It explains each step's output and the usual faults, and it leaves the typing to you. Nothing in this codelab depends on it.

### Start the rig

Open a terminal on your computer (call it **terminal 1**), start the rig and leave it running:

```bash
python3 bridge/fake_rig.py
```

You should see:

```
[      0.2 ms] pos=  0.00 mm  fake rig listening on 127.0.0.1:5601 (force) and 127.0.0.1:5602 (needle)
```

Every line the rig prints starts with its own clock and the needle's position. Keep this terminal where you can see it: it is how you will watch the needle.

### What the rig does

* It sends one force reading a millisecond on port 5601, and takes commands on port 5602, one per line: `SPEED <0..100>`, `STOP`, `RESUME`, `HB` (heartbeat: "I am still here") and `HOME`.
* The needle starts 4 mm above the skin and moves at 5 mm/s at `SPEED 100`. The force is 0 in the air, jumps when the tip touches the skin, then climbs steadily as it presses on, as it does on the real rig.
* It starts **latched**: halted, and deaf to `SPEED` until it hears `RESUME`. A real controller does the same after power-up.
* It has its own **cut-out**: while the needle moves, if no valid command line arrives for 150 ms, or the connection drops, it halts and latches. From `bridge/fake_rig.py`:

```python
def quiet_too_long(self, now):
    """The cut-out's test: no command line for 150 ms, or the command link down."""
    return self.last_line is None or now - self.last_line > CUTOUT_S or not self.needle_connected
```

```python
if self.speed > 0 and self.quiet_too_long(now):
    self.cut_out = True
    self.cutouts += 1
    self.halt("CUT-OUT: QNX silent for 150 ms")
```

The Arduino sketch that drives the real needle has the same rule (`arduino/puncture_rig/puncture_rig.ino`):

```c
  } else if (!latched && speed_pct > 0) {
    if (ms - last_line_ms > CUTOUT_MS) {
      halt(H_CUTOUT);
```

Remember the cut-out. It is the last line of defence, and in steps 11, 13 and 14 you will make it fire.

## Resource managers from zero
Duration: 5:00

QNX is a **microkernel** operating system. The kernel itself does very little: it runs threads, passes messages between processes and handles timers and interrupts. Everything else, including device drivers, file systems and the network stack, is an ordinary process.

A **resource manager** is one of those ordinary processes. It registers a name, such as `/dev/needle`, in the **path space**, the tree of names that `open()` looks things up in. From then on, any program that uses that name like a file is really sending messages to the resource manager:

```
 writer process                         QNX                            rm_needle
 --------------                         ---                            ---------
 open("/dev/needle", O_WRONLY)  -->  process manager finds who   -->  needle_open()
                                     registered /dev/needle            (a "connect" message)
 write(fd, "SPEED 40\n", 9)     ------------------------------->     needle_write()
                                                                       (an I/O message)
 close(fd)                      ------------------------------->     needle_ocb_free()
 ... or the writer is killed ... kernel tears down its connections:
                                     the resource manager library
                                     closes the open for it      -->  needle_ocb_free()
```

Three words you will meet in the code:

* **Handler:** a function the resource manager library calls for one kind of message: one for `open`, one for `write`, and so on. You supply the ones you care about; the library's defaults handle the rest.
* **OCB (open control block):** one small struct per open. Each time a program opens `/dev/needle`, the library makes an OCB, and it frees it when that open is closed. It records things like whether this open may write.
* **Attribute structure:** one struct per name. It holds what `ls -l` would show: the type of file, the permissions and the owner.

The last row of the picture is the heart of this codelab. When a process ends, however it ends, the kernel tears down every connection it held. The resource manager library sees that the client is gone and closes each of its opens as if the client had called `close()` itself. Your code runs either way.

Because the driver is an ordinary process, you can also start it, kill it and restart it from a shell like any other program. You will do exactly that in step 14.

## How rm_needle starts
Duration: 5:00

Open `qnx/rm_needle/rm_needle.c`. Near the top, before it includes the resource manager headers, it tells the library that it has its own OCB type:

```c
struct needle_ocb;
#define IOFUNC_OCB_T struct needle_ocb
#include <sys/iofunc.h>
#include <sys/dispatch.h>

struct needle_ocb {
    iofunc_ocb_t hdr;
};
```

`iofunc_ocb_t` is the library's standard OCB. Putting it first, as `hdr`, lets the library use the struct as its own while the driver controls how it is made and freed. Here the driver adds no fields of its own; it wants the free.

The driver's state lives in one struct, `g`, shared by three threads and protected by a **mutex** (a lock that only one thread can hold at a time):

```c
static struct {
    pthread_mutex_t lock;
    int      fd;              /* socket to the bridge, -1 when down */
    uint32_t seq;             /* command counter sent to the rig */
    int      latched;
    int      speed;
    int      has_writer;
    uint64_t last_write_ns;
    uint64_t commands_sent;
    int      heartbeating;
    uint32_t reconnects;
} g = { .lock = PTHREAD_MUTEX_INITIALIZER, .fd = -1, .latched = 1 };
```

Note `.latched = 1`: the driver starts stopped, and a freshly started driver never moves the needle on its own.

Now `main()`, with option parsing and error checks left out:

```c
    dispatch_t *dpp = dispatch_create();

    static resmgr_connect_funcs_t connect_funcs;
    static resmgr_io_funcs_t io_funcs;
    static iofunc_attr_t attr;
    static iofunc_funcs_t ocb_funcs = { _IOFUNC_NFUNCS, needle_ocb_calloc, needle_ocb_free, NULL, NULL, NULL };
    static iofunc_mount_t mount = { .funcs = &ocb_funcs };

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
    connect_funcs.open = needle_open;
    io_funcs.read = needle_read;
    io_funcs.write = needle_write;
    io_funcs.devctl = needle_devctl;
    iofunc_attr_init(&attr, S_IFCHR | 0660, NULL, NULL);
    attr.mount = &mount;

    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof(rattr));
    rattr.nparts_max = 1;
    rattr.msg_max_size = 2048;

    resmgr_attach(dpp, &rattr, opt_name, _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &attr);

    pthread_create(&link_tid, NULL, link_thread, NULL);
    pthread_create(&hb_tid, NULL, heartbeat_thread, NULL);

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        ctp = dispatch_block(ctp);
        dispatch_handler(ctp);
    }
```

Line by line:

* `dispatch_create()` makes the structure that receives messages for this process.
* `iofunc_func_init()` fills both handler tables with the library's defaults. The next four lines replace the ones the driver needs: `open`, `read`, `write` and `devctl` (a "device control" call that returns a status struct).
* `ocb_funcs` and `mount` tell the library to call `needle_ocb_calloc()` when it needs a new OCB and `needle_ocb_free()` when it is done with one. That free is rule 3.
* `iofunc_attr_init(&attr, S_IFCHR | 0660, ...)` describes the file: a character device (`S_IFCHR`) that its owner and group may read and write.
* `resmgr_attach()` registers the name (`opt_name`, `/dev/needle` by default). From this moment `ls /dev/needle` finds it.
* Two helper threads start. The **link thread** keeps a TCP connection open to the rig and reconnects if it drops. The **heartbeat thread** is rule 4.
* The loop at the end is the whole server: `dispatch_block()` waits for the next message, and `dispatch_handler()` calls the right handler.

Every command reaches the rig through one function, `send_locked()`. It numbers the line, adds a check (a Fletcher-16 sum of the text, so the rig can drop a line that arrives garbled) and sends it:

```c
    char line[64];
    int n = snprintf(line, sizeof(line), "N %" PRIu32 " %s %d", g.seq, cmd, arg);
    n += snprintf(line + n, sizeof(line) - (size_t)n, " *%04X\n", puncture_fletcher16(line, (size_t)n));
    if (send(g.fd, line, (size_t)n, 0) != n) {
```

So a `SPEED 40` that is the driver's command number 7 leaves QNX as the line `N 7 SPEED 40 *27BC`, where `27BC` is the check in hexadecimal.

## Rules 1 and 2: one writer, and a stop that sticks
Duration: 4:00

### Rule 1: one writer at a time

If two programs could drive the needle, neither would be in charge. `needle_open()` runs for every `open()` of `/dev/needle` and refuses a second writer:

```c
static int needle_open(resmgr_context_t *ctp, io_open_t *msg, RESMGR_HANDLE_T *handle, void *extra)
{
    int wants_write = (msg->connect.ioflag & _IO_FLAG_WR) != 0;
    if (wants_write) {
        pthread_mutex_lock(&g.lock);
        if (g.has_writer) {
            pthread_mutex_unlock(&g.lock);
            return EBUSY;
        }
        g.has_writer = 1;
        g.last_write_ns = link_now_ns();
        pthread_mutex_unlock(&g.lock);
    }
    int status = iofunc_open_default(ctp, msg, handle, extra);
    /* ... if the default open failed, give the writer's place back ... */
    return status;
}
```

`msg->connect.ioflag` carries the mode the client asked for; `_IO_FLAG_WR` is set when it wants to write. A handler answers by returning an error number. `EBUSY` ("device or resource busy") becomes the `errno` of the client's `open()`, which then fails. Readers are always let in: anyone may read the needle's status.

### Rule 2: STOP sticks until RESUME

`needle_write()` copies the client's text out of the message with `resmgr_msgget()` and applies it one line at a time in `apply_locked()`. Three of its commands:

```c
    if (strcasecmp(word, "SPEED") == 0 && fields == 2) {
        if (arg < 0 || arg > 100) {
            return EINVAL;
        }
        if (g.latched) {
            return EPERM;
        }
        if (g.fd == -1) {
            return ENOTCONN;
        }
        g.last_write_ns = link_now_ns();
        if (arg != g.speed) {
            if (send_locked("SPEED", arg) != 0) {
                return ENOTCONN;
            }
            g.speed = arg;
        }
        return EOK;
    }
    if (strcasecmp(word, "STOP") == 0) {
        g.last_write_ns = link_now_ns();
        g.latched = 1;
        g.speed = 0;
        send_locked("STOP", 0);   /* latched even if the link is down */
        return EOK;
    }
    if (strcasecmp(word, "RESUME") == 0) {
        g.last_write_ns = link_now_ns();
        g.latched = 0;
        send_locked("RESUME", 0);
        return EOK;
    }
```

After `STOP`, any `SPEED` is refused with `EPERM` ("operation not permitted") until someone sends `RESUME`. A stop is never undone by accident, for example by a stale `SPEED` command that was already on its way. Every accepted command also records `last_write_ns`, the time the writer last spoke. Rule 4 depends on it.

## Rule 3: when the writer closes or dies, stop
Duration: 4:00

Here is the switch itself, the function the library calls when it frees an OCB:

```c
static void needle_ocb_free(IOFUNC_OCB_T *ocb)
{
    if (ocb->hdr.ioflag & _IO_FLAG_WR) {
        /* The writer has closed /dev/needle, or died: stop and latch. */
        pthread_mutex_lock(&g.lock);
        g.has_writer = 0;
        g.latched = 1;
        g.speed = 0;
        send_locked("STOP", 0);
        pthread_mutex_unlock(&g.lock);
        fprintf(stderr, "rm_needle: writer closed; pin stopped and latched\n");
        trace_logf(PUNCTURE_TRACE_NEEDLE, "rm_needle: writer closed; pin stopped and latched");
    }
    free(ocb);
}
```

If the open being freed was the writer's, the driver latches, sends `STOP` and lets the next writer in. `trace_logf()` also writes the event into the QNX kernel trace, which matters only if `tracelogger` is recording; you can ignore it here.

Why does this run when the writer is killed? A program killed with `kill -9` (`SIGKILL`) runs no more code at all: no cleanup, no `atexit()`. It does not need to. When the process ends, the kernel tears down its connections, the resource manager library closes the writer's open on its behalf, and `needle_ocb_free()` runs exactly as it would after a polite `close()`. The safety rule lives in the driver, so it holds for every client: a C program, a Python script, or `echo` in a shell.

<aside>
<strong>NOTE:</strong> The OCB is freed when the <em>last</em> descriptor that shares it closes. If a writer duplicates its descriptor or hands it to a child process, the stop waits until every copy is closed. Keep the writer's descriptor in one process.
</aside>

## Rule 4: heartbeats only while the writer keeps writing
Duration: 4:00

Rule 3 covers a writer that closes or dies. A writer that **freezes** is harder: it is still alive, its file is still open, and the kernel has nothing to report. From the needle's point of view, it has simply gone quiet.

The heartbeat thread turns that quiet into a stop. Every 20 ms it restates the current command to the rig, but only while the writer has spoken in the last 100 ms:

```c
static void *heartbeat_thread(void *arg)
{
    (void)arg;
    link_set_fifo(opt_prio);                 /* FIFO priority 40 by default */
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    for (;;) {
        next.tv_nsec += PUNCTURE_HEARTBEAT_MS * 1000000L;          /* 20 ms */
        while (next.tv_nsec >= 1000000000L) {
            next.tv_nsec -= 1000000000L;
            next.tv_sec++;
        }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);

        uint64_t now = link_now_ns();
        pthread_mutex_lock(&g.lock);
        int alive = g.has_writer &&
                    (now - g.last_write_ns) < (uint64_t)PUNCTURE_WRITER_SILENT_MS * 1000000ULL;   /* 100 ms */
        if (alive && g.fd != -1) {
            int rc = g.latched ? send_locked("STOP", 0) : send_locked("SPEED", g.speed);
            g.heartbeating = (rc == 0);
        } else {
            if (g.heartbeating) {
                fprintf(stderr, "rm_needle: writer silent or link down; heartbeats stopped\n");
            }
            g.heartbeating = 0;
        }
        pthread_mutex_unlock(&g.lock);
    }
}
```

Three ideas are packed in here:

* **FIFO priority.** `link_set_fifo()` (in `qnx/common/link.c`) gives the thread the `SCHED_FIFO` policy at priority 40. A FIFO thread runs until it blocks or something of higher priority wants the CPU, so busy work at lower priorities cannot delay a heartbeat.
* **Absolute deadlines.** The thread sleeps *until* a moment on the monotonic clock (`TIMER_ABSTIME`), and each deadline is the last one plus 20 ms. Sleeping "for 20 ms" after each send would drift later on every round.
* **Restating the command.** Each heartbeat carries the command in force (`STOP` while latched, `SPEED n` while running). A line the link garbles is put right 20 ms later.

The three timings live in `qnx/include/puncture_dev.h`: `PUNCTURE_HEARTBEAT_MS` (20), `PUNCTURE_WRITER_SILENT_MS` (100) and `PUNCTURE_RIG_CUTOUT_MS` (150, the rig's cut-out). Seven heartbeats would have to go missing in a row before the cut-out fires by mistake.

Put together, every way the software can fail ends with the needle stopped:

| What goes wrong | Who notices | What stops the needle |
|---|---|---|
| The writer closes `/dev/needle` | rm_needle, in `needle_ocb_free()` | `STOP` from rm_needle |
| The writer crashes or is killed | the kernel, then rm_needle | `STOP` from rm_needle |
| The writer freezes with the file open | rm_needle stops the heartbeats | the rig's cut-out, 150 ms after the last line |
| rm_needle itself dies | the rig: its connection drops | the rig's cut-out |

## Build for QNX and copy the programs
Duration: 5:00

The `Makefile` builds for 64-bit ARM QNX (`-Vgcc_ntoaarch64le`) by default. Choose the architecture of your target with `TARGET`.

**Mac, aarch64le target (tested):** run `make` inside your docker-mac container, from the repository folder as the container sees it. Your Mac's home folder is `~` there too, so if you cloned into `~/Puncture`:

```bash
docker exec -it qnx-build bash
source ~/qnx800/qnxsdp-env.sh
cd ~/Puncture
make -C qnx clean
make -C qnx build/rm_needle build/rm_force build/rm_smoke
exit
```

**Linux PC, x86_64 target:**

```bash
source ~/qnx800/qnxsdp-env.sh
make -C qnx clean
make -C qnx TARGET=-Vgcc_ntox86_64 build/rm_needle build/rm_force build/rm_smoke
```

You should see `qcc` compile `link.c` once and then each program, with no warnings, and three programs appear in `qnx/build/`. Both commands were checked in the docker-mac container: each built the three programs with no warnings, and the `file` command showed `ARM aarch64` and `x86-64` programs respectively. Only the aarch64le programs were run.

<aside>
<strong>NOTE:</strong> Run <code>make -C qnx clean</code> whenever you change <code>TARGET</code>. Otherwise <code>make</code> reuses <code>build/link.o</code> from the other architecture and the link step fails with <code>build/link.o: error adding symbols: file in wrong format</code>.
</aside>

Copy the three programs to the target, into a folder root can write to and run programs from. On your computer, from the repository folder:

```bash
ssh -p 2222 root@localhost 'mkdir -p /data/failsafe'
for p in rm_needle rm_force rm_smoke; do
  ssh -p 2222 root@localhost "cat > /data/failsafe/$p && chmod 755 /data/failsafe/$p" < qnx/build/$p
done
ssh -p 2222 root@localhost 'ls -l /data/failsafe'
```

The last command lists the three programs. On an image built with `mkqnximage`, `/data` is a writable partition of 63 MB, and `scp` works too (`scp -P 2222 qnx/build/rm_needle qnx/build/rm_force qnx/build/rm_smoke root@localhost:/data/failsafe/`). On another image, use any folder root can write to and run programs from, and change `/data/failsafe` throughout.

## Start the drivers
Duration: 4:00

Open a second terminal on your computer (**terminal 2**), log in to QNX and start the driver in the foreground, so you can read what it prints:

```bash
ssh -p 2222 root@localhost
```

```sh
cd /data/failsafe
./rm_needle
```

You should see:

```
rm_needle: serving /dev/needle, bridge 10.0.2.2:5602 (latched until RESUME)
rm_needle: linked to 10.0.2.2:5602
```

In terminal 1 the rig prints `needle link up from 127.0.0.1`. The driver sent `STOP` as it connected, to tell the rig where it stands; the rig was already latched, so it says nothing more.

If it prints `rm_needle: resmgr_attach: Operation not permitted` and stops, it is not running as root. If `linked to` never appears, QNX cannot reach the rig: check that the rig is still running and, on a bridged network, give the address with `./rm_needle -h <address>`. Starting it as `./rm_needle -v` prints why each attempt fails, along with a line for every command it sends, so use `-v` only to diagnose.

Open a third terminal (**terminal 3**), log in to QNX again and start the force driver in the background. The test client needs it:

```bash
ssh -p 2222 root@localhost
```

```sh
cd /data/failsafe
./rm_force &
```

```
rm_force: serving /dev/force, bridge 10.0.2.2:5601
rm_force: linked to 10.0.2.2:5601
```

The shell also prints the job number and process ID, such as `[1] 995352`. The rig prints `force link up from 127.0.0.1`. Now look around, still in terminal 3:

```sh
ls /dev/needle /dev/force
cat /dev/needle
head -3 /dev/force
pidin -P rm_needle
```

* `ls` finds both names: two ordinary processes now own two entries in the path space.
* `cat /dev/needle` asks the driver for its status, through `needle_read()`. You should see one line like this, with `latched=1` and `writer=0`:

```
connected=1 latched=1 speed=0 writer=0 heartbeating=0 sent=1 writer_age_ms=0
```

  `sent=1` is the `STOP` the driver sent when it connected.
* `head -3 /dev/force` prints three readings as `seq rig_ms force piezo age_us`, for example `20154 20154 1 2 999700`. With nothing pressing, the force sits at 0 or 1, the rig's resting load. `rm_force` starts each new reader about a second back in its buffer, so the age (the last number, in microseconds) is close to a second.
* `pidin -P rm_needle` lists the driver's threads:

```
     pid tid name                         prio STATE          Blocked
  974868   1 ./rm_needle                   10r RECEIVE        1
  974868   2 ./rm_needle                   40f REPLY          126988
  974868   3 ./rm_needle                   40f NANOSLEEP
```

  Thread 1 runs the dispatch loop: priority 10 with round-robin scheduling (`10r`), `RECEIVE`-blocked on its channel, waiting for the next message. Thread 2 is the link thread at priority 40 with FIFO scheduling (`40f`), `REPLY`-blocked on process 126988: in QNX a socket call is itself a message to the network stack, `io-sock`, so a thread waiting for data on a socket waits for `io-sock` to reply (`pidin -p 126988` names it). Thread 3 is the heartbeat thread, also `40f`, asleep until its next deadline. Your process IDs will differ.

## Drive the needle from the shell
Duration: 5:00

Because `/dev/needle` is a file, the shell can drive it. In terminal 3, try to move the needle:

```sh
printf 'SPEED 40\n' > /dev/needle
```

```
printf: write: Operation not permitted
```

That is `EPERM` from rule 2: the driver starts latched. (The shell's own `echo` is refused the same way, but silently: it only sets the exit status to 1. That is why this step uses `printf`, which prints the error.)

Now resume it, then ask for speed:

```sh
echo RESUME > /dev/needle
printf 'SPEED 40\n' > /dev/needle
```

Refused again, with the same message. Terminal 2 shows why: after every command the driver printed `rm_needle: writer closed; pin stopped and latched`. Each `>` opens the file, writes one line and closes it, and the close latched the needle straight after your `RESUME`. Rule 3 does not care whether a writer meant to stop. In terminal 1 the rig printed `RESUME` and then `halt (STOP from QNX), needle was already still`.

To keep a writer, hold the file open. In the shell, `exec 3> /dev/needle` opens it on descriptor 3 and keeps it open until you close it:

```sh
exec 3> /dev/needle
./rm_smoke -q
```

```
open /dev/needle: Resource busy
```

`rm_smoke` tried to open `/dev/needle` for writing and was refused with `EBUSY`: rule 1. Now drive the needle through descriptor 3:

```sh
echo RESUME >&3
echo "SPEED 40" >&3
```

Watch terminal 1:

```
[  73066.8 ms] pos=  0.00 mm  RESUME
[  74610.1 ms] pos=  0.00 mm  SPEED 40
[  74852.3 ms] pos=  0.48 mm  HALT (CUT-OUT: QNX silent for 150 ms); tip above the skin
```

The needle moved half a millimetre and stopped by itself. You typed too slowly to be a writer. The driver forwards heartbeats only while its writer has written in the last 100 ms, so 100 ms after your `SPEED 40` the heartbeats stopped (terminal 2 printed `writer silent or link down; heartbeats stopped`) and 150 ms after the last one the rig's cut-out fired. To the needle, your shell looks exactly like a frozen program. Check the driver's view:

```sh
cat /dev/needle
```

```
connected=1 latched=0 speed=40 writer=1 heartbeating=0 sent=26 writer_age_ms=2001
```

`writer=1 heartbeating=0`, and `writer_age_ms` grows each time you look. A real writer, such as Puncture's guard, writes on every tick of a 1 ms timer.

Close descriptor 3 and send the needle back to its start for the next test:

```sh
exec 3>&-
echo HOME > /dev/needle
```

Terminal 2 prints `writer closed; pin stopped and latched` twice, once for each close. The rig raises the needle at 8 mm/s and puts fresh skin under it:

```
HOME: the needle rises to its start at 8 mm/s
HOME: needle at its start, fresh skin; run 2 (touches at 4.00 mm, force 175 x depth^0.37)
```

## Run the test client, then kill it mid-move
Duration: 4:00

`rm_smoke` is a well-behaved writer. It opens `/dev/needle`, checks rules 1 and 2, sends `RESUME`, then writes `SPEED 40` every 10 ms for a set number of loops (300 for the default 3 seconds), reading `/dev/force` as it goes, and finishes with `STOP`. First a normal run, in terminal 3:

```sh
./rm_smoke -q
```

```
second writer refused: yes (EBUSY)
SPEED before RESUME refused: yes (EPERM)
polls with a new sample: 300 of 300; highest force seen: 264
force:  connected=1 total=81361 bad_lines=0 seq_gaps=0 reconnects=1
needle: connected=1 latched=1 speed=0 writer=1 heartbeating=1 sent=201
```

In terminal 1:

```
[  94120.0 ms] pos=  0.00 mm  RESUME
[  94120.5 ms] pos=  0.00 mm  SPEED 40
[  96228.6 ms] pos=  4.22 mm  CONTACT: the tip touches the skin
[  97493.8 ms] pos=  6.75 mm  HALT (STOP from QNX); tip 2.63 mm past first touch
```

The simulated servo moves in small jumps, so `pos` (where the needle was told to be) reads a little past 4 mm at contact. The needle stopped between 2 and 3 mm past first touch; the exact figure depends on your computer, because `rm_smoke` counts loops rather than watching a clock, and under emulation each loop takes a little longer than 10 ms.

Run it for longer (`echo HOME > /dev/needle; sleep 2`, then `./rm_smoke -q -t 5`) and it drives on past Puncture's 5 mm target depth: the rig prints `MISSED STOP: the tip passed the no-go depth (6.0 mm past first touch)` before `rm_smoke` finally sends `STOP`, because `rm_smoke` drives on a timer and knows nothing about skin. Measuring depth from the touch and stopping at the target is the job of Puncture's guard; the companion page animates both.

Now the real test. Reset the needle, start `rm_smoke` for 10 seconds, and kill it with `SIGKILL` after 3:

```sh
echo HOME > /dev/needle; sleep 2
./rm_smoke -s 40 -t 10 -q & sleep 3; kill -9 $!
```

The `sleep 2` gives the needle time to rise to its start: a `RESUME` that arrives while it is still rising stops the rise where it is.

![A writer is killed with kill -9 while the needle advances, and the simulated rig prints HALT (STOP from QNX) at once](kill-the-writer.gif)

What you should see:

* **Terminal 2:** `rm_needle: writer closed; pin stopped and latched` and `rm_needle: writer silent or link down; heartbeats stopped`. They can come in either order: the heartbeat thread runs at a higher priority than the thread freeing the OCB, and can print first.
* **Terminal 1:** `CONTACT: the tip touches the skin`, then `HALT (STOP from QNX); tip 1.73 mm past first touch` (your figure will be close to that). There is no cut-out: the stop came from the driver.
* **Terminal 3:** at your next command, the shell reports `[2] + Killed ./rm_smoke -s 40 -t 10 -q`, and `cat /dev/needle` shows `latched=1` and `writer=0`.

`rm_smoke` ran no cleanup code. The kernel closed its connections, the library closed its open, and `needle_ocb_free()` sent the stop.

## Freeze the writer
Duration: 3:00

A frozen program is still alive, and its file is still open. Freeze `rm_smoke` mid-move with `SIGSTOP`, the signal that pauses a process until it receives `SIGCONT`:

```sh
echo HOME > /dev/needle; sleep 2
./rm_smoke -s 40 -t 10 -q & sleep 3; slay -s SIGSTOP -f rm_smoke
cat /dev/needle
```

![rm_smoke is frozen with SIGSTOP, the driver's heartbeats stop, and the rig's own cut-out halts the needle](freeze-the-writer.gif)

What you should see:

* **Terminal 2:** `rm_needle: writer silent or link down; heartbeats stopped`.
* **Terminal 1:** `HALT (CUT-OUT: QNX silent for 150 ms); tip 2.33 mm past first touch`, or close to it.
* **Terminal 3:** the shell reports `[2] + Stopped (signal)`, and `cat /dev/needle` shows `connected=1 latched=0 speed=40 writer=1 heartbeating=0`, with `writer_age_ms` growing.

Look at that status line closely. The driver still believes the needle runs at 40, because nobody told it otherwise; the rig stopped itself. The driver's job in a freeze is only to go quiet, so that the layer below can act. (In Puncture, every force reading also carries the rig's own state, so the guard learns that the rig halted.)

Now end the frozen writer:

```sh
kill -9 $!
cat /dev/needle
```

Terminal 2 prints `writer closed; pin stopped and latched`, and the status shows `latched=1 speed=0 writer=0`. The rig prints nothing: it was already halted.

## Kill the driver itself
Duration: 3:00

The last failure on the table: the driver dies while the needle moves. In terminal 3:

```sh
echo HOME > /dev/needle; sleep 2
./rm_smoke -s 40 -t 10 -q & sleep 3; slay rm_needle
```

![rm_needle is killed mid-move, the rig's link drops and its cut-out halts the needle; the restarted driver comes back latched](kill-the-driver.gif)

What you should see:

* **Terminal 2:** the shell prints `Terminated` and its prompt returns. `slay` sends `SIGTERM` by default, and `rm_needle` does not catch it.
* **Terminal 1:** `needle link down`, then at once `HALT (CUT-OUT: QNX silent for 150 ms); tip 2.03 mm past first touch`. The rig did not wait the full 150 ms: a dropped connection counts as silence straight away.
* **Terminal 3:** `rm_smoke` reports `write SPEED failed at loop 273: Bad file descriptor` (your loop number will differ): its open of `/dev/needle` belonged to a server that no longer exists. It then prints its counters; the `needle:` line is all zeros, because there is no driver left to ask.

Start the driver again in terminal 2:

```sh
./rm_needle
```

It connects (the rig prints `needle link up from 127.0.0.1`) and starts latched. Check in terminal 3 with `cat /dev/needle`:

```
connected=1 latched=1 speed=0 writer=0 heartbeating=0 sent=1 writer_age_ms=0
```

A restarted driver never moves the needle; it waits for a writer to send `RESUME`. In Puncture, QNX's System Launch and Monitor (SLM) restarts `rm_needle` automatically when it dies, and this rule is what makes an automatic restart safe.

## Clean up, and where to go next
Duration: 3:00

Stop the programs:

* Terminal 3: `slay rm_force` (the shell reports `[1] + Terminated ./rm_force`)
* Terminal 2: press `Ctrl+C` to end `rm_needle`
* Terminal 1: press `Ctrl+C` to end the rig. It prints a summary of every run.

If you ran every step, including the 5-second run in step 12, the summary looks like this:

```
--- fake rig summary ---
samples sent: 180787, command lines received: 958, cut-outs: 3
run 1: no contact; needle halted at 0.30 mm (CUT-OUT: QNX silent for 150 ms)
run 2: contact at 4.00 mm; halted 2.632 mm past it (-2.368 mm from the 5 mm target) by STOP from QNX
run 3: contact at 4.00 mm; halted 6.840 mm past it (+1.840 mm from the 5 mm target) by STOP from QNX; MISSED STOP
run 4: contact at 4.00 mm; halted 1.726 mm past it (-3.274 mm from the 5 mm target) by STOP from QNX
run 5: contact at 4.00 mm; halted 2.330 mm past it (-2.670 mm from the 5 mm target) by CUT-OUT: QNX silent for 150 ms
run 6: contact at 4.00 mm; halted 2.028 mm past it (-2.972 mm from the 5 mm target) by CUT-OUT: QNX silent for 150 ms
runs 6: contact in 5; missed stops (past 6.0 mm) 1; deepest halt +1.840 mm from the target
```

Three cut-outs: your shell in step 11 (run 1), the frozen writer (run 5) and the killed driver (run 6). Two writers were stopped by the driver itself: the normal run's own `STOP` (run 2) and the killed writer (run 4). The one missed stop is the 5-second run, which nobody was watching for depth.

### What you built

A device file whose driver stops the motor when its one writer closes the file, is killed or freezes, and a motor controller that stops by itself when the driver goes quiet. Each layer covers the failures of the one above it, and none of them relies on the failing program doing anything right.

### Where to go next

The same repository holds the rest of Puncture, which builds on this driver:

* **The guard** (`qnx/guard/guard.c`) is the one writer in the full system. A timer pulse wakes it every millisecond at FIFO priority 63; it reads every force sample, finds the moment the tip touches the skin, measures depth from there, stops at the target depth, and writes `STOP`, `SPEED` or `HB` on every tick.
* **A security policy** (`qnx/secpol/puncture.policy`) gives each program its own type. The AI process that proposes speeds runs as `puncture_planner_t`, which may not connect to `rm_needle` at all, so it cannot even open `/dev/needle`.
* **SLM** (`qnx/slm/puncture-slm.xml`) starts the drivers, then the guard, then the AI, and restarts whatever dies, with everything that depends on it.
* **The real rig** (`arduino/puncture_rig/puncture_rig.ino` and `bridge/bridge.py`) speaks the same lines over USB to an Arduino Uno.

In the full system, killing the guard looks like this. The repository's fault test (`scripts/fault-tests.sh guard_killed`, run here against the simulated rig with Puncture's own QNX image) kills the guard as the needle goes down: `rm_needle` stops the needle the moment the guard dies, SLM starts a new guard and a new AI, the new guard comes back idle, and the next run stops at the target depth.

![Puncture's full system: the guard is killed on the way down, rm_needle stops the needle, SLM restarts the guard and the AI, and the next run ends at the target depth](full-system-guard-killed.gif)

<aside>
<strong>NOTE:</strong> QNX runs in an emulator here, so any times you see describe your computer and the emulator. Use them to follow the order of events. They are not measurements of QNX.
</aside>
