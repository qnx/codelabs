id: alive-but-stale
title: Your Process Is Alive, but Its Data Is Dead
summary: Build a QNX 8.0 gate that withdraws permission when a sensor freezes, falls silent or crashes, using message passing, timer pulses and disconnect pulses.
categories: Real-Time & Safety, System Programming
tags: intermediate
platforms: QEMU
published: 2026-12-15
featured: false
status: published
authors: Josue Martines, Pedro Yanyachi
feedback_link: https://github.com/qnx/codelabs/issues

# Your Process Is Alive, but Its Data Is Dead

## Overview
Duration: 3:00

By [Josue Martines](https://github.com/JosMart04) and [Pedro Yanyachi](https://github.com/PedroYP)

A sensor process sends a heartbeat 20 times a second. Its supervisor sees the heartbeat, decides that all is well and lets the machine run. But the sensor stopped acquiring new readings five seconds ago. It has been sending the same one ever since.

A heartbeat proves that some code is still running. It says nothing about the data.

In this codelab you build a small **gate**: a QNX process that decides whether a machine may run. You break it, fix the hole you found, and break it again in a new way.

![The sensor sends samples and heartbeats to the gate, and the operator tool sends arm and status. Later, a kernel timer sends it pulses](img/parts.svg)

### What you'll learn

- Why a heartbeat can hide a frozen sensor, and how to judge data by its age instead
- How a timer **pulse** lets a server notice that nothing is happening
- How the QNX kernel tells a server that a client is gone, and how to know *which* client
- Why fresh data should never switch a machine back on by itself

### What you'll need

- A QNX 8.0 license and the QNX SDP 8.0 on Linux or WSL2. [The license is free for non-commercial use](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/)
- QEMU, GNU Make, Git and an SSH client
- Basic C. You don't need to know QNX message passing yet
- No hardware. The sensor is a program with a bug you can switch on

Every output in this codelab comes from a QNX OS 8.0 x86_64 guest in QEMU under WSL2. All the steps were tested with KVM and with software emulation. Your sample numbers and ages will differ.

> aside negative
> This is a teaching example. Don't use it to protect people or to control real machinery.

## Set up a QNX target
Duration: 8:00

Get the code and load the QNX tools. Adjust the second path if your SDP lives elsewhere.

```bash
git clone https://github.com/JosMart04/alive-but-stale.git ~/alive-but-stale
source ~/qnx800/qnxsdp-env.sh
```

> aside positive
> Already have a QNX 8.0 x86_64 target with SSH? Put its address and key in `code/ssh_config` and go to the next step.

### Build an image

These commands create an SSH key and a QNX image in a **new** folder. Don't run them in a folder that holds an image you want to keep.

```bash
mkdir -p ~/qnx-codelab-vm/vm
cd ~/qnx-codelab-vm
ssh-keygen -q -t ed25519 -N '' -f codelab_key
cd vm
mkqnximage --noprompt --type=qemu --arch=x86_64 \
    --ssh-ident=$HOME/qnx-codelab-vm/codelab_key.pub --build
```

The build also creates the SSH identity of the guest. Record it, so that SSH can check it is talking to your VM:

```bash
awk '{print "[127.0.0.1]:2230", $1, $2}' \
    local/misc_files/ssh_host_ed25519_key.pub > ~/qnx-codelab-vm/known_hosts
```

### Boot it

**Terminal 1** runs the VM. It needs no root or network bridge. The script uses KVM if you have access to it and falls back to software emulation:

```bash
cd ~/alive-but-stale/code
./vm.sh
```

Wait for `Startup complete`. To quit later, press `Ctrl+A` and then `X`. Changes to the guest disk are discarded.

In **terminal 2**, load the QNX tools again and check that you reach the guest:

```bash
cd ~/alive-but-stale/code
source ~/qnx800/qnxsdp-env.sh
ssh -F ssh_config qnx uname -a
```

```console
QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
```

> aside positive
> If `sshd` resets the connection when you start QEMU in some other way, check the CPU model. In software emulation, `vm.sh` uses `-cpu max,-avx2` because `sshd` crashed in our guest when the virtual CPU offered AVX2.

## Meet the sensor and the gate
Duration: 6:00

Open `gate.h`. Every message to the gate has this shape:

```c
typedef struct {
    uint16_t type;
    uint32_t seq;         /* MSG_SAMPLE: goes up by one per acquisition */
    int32_t  value;       /* MSG_SAMPLE: the reading */
    uint64_t captured_ms; /* MSG_SAMPLE: when the reading was acquired */
} gate_msg_t;
```

Now look at the loop in `sensor.c`:

```c
    for (;;) {
        if (!frozen) { /* a real driver reads its hardware here */
            sample.seq++;
            sample.value = 20 + (int32_t)(sample.seq % 5);
            sample.captured_ms = now_ms();
        }
        if (publish(coid, &sample) || publish(coid, &beat)) {
            perror("sensor: publish");
            return 1;
        }
        usleep(PERIOD_MS * 1000);
    }
```

The signal `SIGUSR1` toggles `frozen`. From then on the sensor republishes its last reading, as a driver does when its hardware stops filling the buffer. The loop, the messages and the heartbeat carry on.

### The gate

The gate is a QNX server. `name_attach()` registers a name that clients find with `name_open()`. Each client calls `MsgSend()` and blocks until the gate replies. Copy the first version to `gate.c`, your working file:

```bash
cp step1/gate.c gate.c
```

Find these three parts in it:

| Part | Job |
| --- | --- |
| `fresh()` | Answers one question: is there recent evidence? |
| `check()` | Withdraws the permit when the answer is no |
| `main()` | Receives messages and pulses, one at a time |

Only the `MSG_ARM` command can switch the permit on. This is the first version of `fresh()`:

```c
static bool fresh(uint64_t now)
{
    return last_beat && now - last_beat < LIMIT_MS;
}
```

`LIMIT_MS` is 500, ten sensor periods. That is generous, so that the exercise behaves on a slow emulated machine. In a real system the limit comes from how far the hazard can develop before you react.

### Build and copy

```bash
make deploy
```

This compiles everything with `qcc` and copies it to `/tmp/codelab` on the target. The `Makefile` copies into a side folder first and then renames the files into place. QNX refuses to overwrite a program that is in use (`Resource busy`), but you can rename a new one over it.

## Break the heartbeat gate
Duration: 5:00

In **terminal 2**, log in to QNX and start your gate:

```bash
ssh -F ssh_config qnx
cd /tmp/codelab
./gate
```

```console
gate ready, permit=0
```

Open **terminal 3**. This is where you act as the operator:

```bash
cd ~/alive-but-stale/code
ssh -F ssh_config qnx
cd /tmp/codelab
./ctl arm
```

```console
ctl: refused: Resource temporarily unavailable
```

Good. Without a sensor there is no evidence, so the gate refuses. Start the sensor, wait a moment and arm:

```bash
./sensor &
./ctl arm
```

```console
permit=1  cause=ARMED  seq=59  repeats=0  data_age=23 ms  heartbeat_age=23 ms
```

### Freeze the data

**Predict:** you are about to freeze acquisition. What will the gate do?

```bash
slay -s USR1 sensor
```

`slay` sends a signal to a process by name. Its exit status is the number of processes it found, so a 1 means success here. Wait five seconds and ask:

```bash
./ctl status
```

```console
permit=1  cause=ARMED  seq=59  repeats=98  data_age=5048 ms  heartbeat_age=3 ms
```

Read that line again. The newest reading is **five seconds old**. The gate has received the same sample 98 more times. The permit is still 1, because the heartbeat is 3 ms old.

Nothing crashed, and no message was lost. The gate had everything it needed to know the truth, and it was looking at the wrong field.

Press `Ctrl+C` in terminal 2 to stop the gate. The sensor exits with it.

## Judge data by its age
Duration: 6:00

The fix is one line. Edit `gate.c` on your host:

```diff
 static bool fresh(uint64_t now)
 {
-    return last_beat && now - last_beat < LIMIT_MS;
+    return last_capture && now - last_capture < LIMIT_MS;
 }
```

`last_capture` only changes in `on_sample()`, which was already there:

```c
    if (m->seq <= last_seq) {
        repeats++;
        return EOK; /* harmless, but it is not new evidence */
    }
    last_seq = m->seq;
    last_capture = m->captured_ms;
```

Two details matter:

- **A repeated sample doesn't count.** Only a higher sequence number can refresh the evidence.
- **Age starts at acquisition**, not at arrival. A reading that waited somewhere on its way is already old when it gets here.

### Try it

Open **terminal 4** for building, so that you can stay logged in to the others. Use it again after each change:

```bash
cd ~/alive-but-stale/code
source ~/qnx800/qnxsdp-env.sh
make deploy
```

Start `./gate` in terminal 2. Then repeat the failure in terminal 3, pausing a few seconds before each `./ctl` command:

```bash
./sensor &
./ctl arm
slay -s USR1 sensor
./ctl status
```

```console
permit=0  cause=STALE  seq=59  repeats=98  data_age=5049 ms  heartbeat_age=12 ms
```

The heartbeat is as healthy as before, and this time the gate isn't fooled.

![Timeline. After acquisition freezes, heartbeats continue and sample 4 repeats. The heartbeat gate keeps its permit on. The freshness gate withdraws it at the limit](img/freeze.svg)

### Coming back is not enough

Send the signal again to unfreeze the sensor:

```bash
slay -s USR1 sensor
./ctl status
```

```console
permit=0  cause=STALE  seq=79  repeats=98  data_age=36 ms  heartbeat_age=36 ms
```

The data is fresh again, yet the permit stays at 0. That is on purpose. Someone may have reached into the stopped machine, so a person has to decide that it can move:

```bash
./ctl arm
```

```console
permit=1  cause=ARMED  seq=79  repeats=98  data_age=49 ms  heartbeat_age=49 ms
```

In the code, `check()` can only take the permit away. Leave the gate armed for the next step.

## Notice the silence
Duration: 8:00

**Predict:** now stop the whole sensor process, so that it sends nothing at all. How long until the gate locks?

```bash
slay -s STOP sensor
```

Watch terminal 2 for five seconds or more. No new line appears:

```console
[ 10.1 s] permit=1  cause=ARMED  via=operator
```

Now ask for the state:

```bash
./ctl status
```

```console
permit=0  cause=STALE  seq=80  repeats=98  data_age=5040 ms  heartbeat_age=5040 ms
```

It looks correct, but terminal 2 tells another story. The gate only locked when you asked:

```console
[ 10.1 s] permit=1  cause=ARMED  via=operator
[ 15.1 s] permit=0  cause=STALE  via=message
```

The gate was blocked in `MsgReceive()`. With no messages, `check()` never ran, and the machine had permission the whole time. **Your question changed the answer.** Without it, the permit would have stayed on.

### Let the kernel wake you

A deadline needs its own clock. Ask the kernel to send a **pulse**, a small non-blocking message, to the gate's own channel every 50 ms. Add the constants:

```diff
 #include "gate.h"
 
+#define PULSE_TICK (_PULSE_CODE_MINAVAIL + 1)
+#define TICK_MS    50
+#define TICK_PRIO  20 /* above the clients, so their traffic cannot delay it */
+
 static bool permit;
```

Check the deadline when the pulse arrives:

```diff
 static void on_pulse(const struct _pulse *p, uint64_t now)
 {
-    (void)now;
-    if (p->code == _PULSE_CODE_DISCONNECT) {
+    if (p->code == PULSE_TICK) {
+        check(now, "timer pulse");
+    } else if (p->code == _PULSE_CODE_DISCONNECT) {
```

Create the timer:

```diff
+/* Ask the kernel to wake our receive loop, even if every client is silent. */
+static int start_tick(int chid)
+{
+    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
+    if (coid == -1) return -1;
+    struct sigevent ev;
+    SIGEV_PULSE_INIT(&ev, coid, TICK_PRIO, PULSE_TICK, 0);
+    timer_t timer;
+    if (timer_create(CLOCK_MONOTONIC, &ev, &timer) == -1) return -1;
+    const struct timespec every = {.tv_nsec = TICK_MS * 1000000L};
+    const struct itimerspec it = {.it_value = every, .it_interval = every};
+    return timer_settime(timer, 0, &it, NULL);
+}
+
 int main(void)
```

And start it before the gate announces itself:

```diff
+    if (start_tick(name->chid) == -1) {
+        perror("gate: timer");
+        return 1;
+    }
     puts("gate ready, permit=0");
```

There is no second thread and no lock. Messages and pulses arrive through the same `MsgReceive()`, which returns 0 for a pulse. A channel delivers higher priorities first, so the pulse goes ahead of queued client messages.

> aside positive
> `check()` compares clock readings and never counts pulses. If the guest pauses and several pulses pile up, the answer is still right.

### Try it

Kill the stopped sensor with `slay -s KILL sensor`. Press `Ctrl+C` in terminal 2, run `make deploy` in terminal 4, and start `./gate` again. Then, in terminal 3:

```bash
./sensor &
./ctl arm
slay -s STOP sensor
```

This time, don't ask anything. Terminal 2 speaks up by itself:

```console
[  4.0 s] permit=1  cause=ARMED  via=operator
[  4.6 s] permit=0  cause=STALE  via=timer pulse
```

## Know who your source is
Duration: 8:00

One failure is left: the crash. Kill the sensor, start a new one and try to arm:

```bash
slay -s KILL sensor
./sensor &
./ctl status
./ctl arm
```

```console
permit=0  cause=STALE  seq=40  repeats=20  data_age=3054 ms  heartbeat_age=33 ms
ctl: refused: Resource temporarily unavailable
```

A healthy new sensor is locked out. It counts from 1, while the gate is still waiting for number 41. The cause isn't much help either. `STALE` doesn't tell the operator that the process died.

> aside negative
> Try the same thing on the heartbeat gate, `./gate1`. It arms, with every new sample being refused.

### Use the disconnect pulse

When a client process dies, the kernel closes its connections and sends the server `_PULSE_CODE_DISCONNECT`. `name_attach()` sets up the channel for this, and the gate already frees the connection when the pulse arrives.

But **every** client causes that pulse when it leaves, including `ctl`. If any disconnect locked the gate, asking for its status would stop the machine. The pulse carries a `scoid`, the server's identifier for the client process, so remember which one is the sensor:

```diff
 static uint32_t last_seq, repeats;
+static int source = -1; /* the one connection allowed to feed us */
```

The first process to send a sample becomes the source, and others are turned away:

```diff
-static int on_sample(const gate_msg_t *m, uint64_t now)
+static int on_sample(const gate_msg_t *m, int scoid, uint64_t now)
 {
+    if (source == -1) {
+        source = scoid;
+        last_seq = 0; /* a new source starts counting from one */
+    }
+    if (source != scoid) return EBUSY;
     if (m->captured_ms > now) return EINVAL;
```

React only when the one that left is the source:

```diff
     } else if (p->code == _PULSE_CODE_DISCONNECT) {
+        if (p->scoid == source) {
+            source = -1;
+            last_capture = 0; /* what it told us no longer counts */
+            if (permit) set(false, "SOURCE_LOST", "disconnect pulse");
+        }
```

Finally, pass the `scoid` along. The kernel fills in `info`, so a client can't fake it:

```diff
-static int on_message(const gate_msg_t *m, uint64_t now)
+static int on_message(const gate_msg_t *m, int scoid, uint64_t now)
```

```diff
-        return on_sample(m, now);
+        return on_sample(m, scoid, now);
```

```diff
-        int err = on_message(&rx.msg, now);
+        int err = on_message(&rx.msg, info.scoid, now);
```

### Try it

Stop the gate, run `make deploy` and start it again. In terminal 3:

```bash
./sensor &
./ctl arm
./ctl status
slay -s KILL sensor
```

Asking for the status did no harm. The crash is reported at once, with its real cause:

```console
[  4.0 s] permit=1  cause=ARMED  via=operator
[  4.0 s] permit=0  cause=SOURCE_LOST  via=disconnect pulse
```

A replacement can take over, but only after the operator agrees:

```bash
./sensor &
./ctl arm
```

```console
permit=1  cause=ARMED  seq=20  repeats=0  data_age=34 ms  heartbeat_age=34 ms
```

And a second sensor can't sneak in beside it:

```bash
./sensor
```

```console
sensor: publish: Resource busy
```

> aside positive
> Did the disconnect pulse make the timer unnecessary? No. A frozen or stopped process is still connected, so the kernel has nothing to report. You need both.

## Check all four gates
Duration: 3:00

Stop your gate. The folder on the target also holds a finished version of each step, `gate1` to `gate4`. This script breaks all of them in the same ways and takes about a minute:

```bash
./verify.sh
```

```console
gate1
  PASS  refuses to arm without a sensor
  PASS  arms with fresh data
  PASS  frozen data goes unnoticed
  PASS  silence goes unnoticed
  PASS  until someone sends a message
  PASS  restarted sensor: armed on refused samples
```

The last block is the gate you just built:

```console
gate4
  PASS  refuses to arm without a sensor
  PASS  arms with fresh data
  PASS  frozen data withdraws the permit
  PASS  fresh data alone does not re-arm
  PASS  silence is caught by the timer
  PASS  a crash is named as such
  PASS  a restarted sensor can be armed
  PASS  a second sensor is turned away

All checks passed
```

| What happened | Heartbeat | Data age | Timer pulse | Disconnect pulse |
| --- | --- | --- | --- | --- |
| Acquisition froze | Misses it | **Catches it** | Keeps the check running | Nothing to report |
| Process stopped | Only if someone asks | Only if someone asks | **Catches it** | Nothing to report |
| Process died | Only if someone asks | Only if someone asks | Catches it | **Catches it and names it** |

## Exercise: fool your own gate
Duration: 6:00

The gate trusts two numbers, `seq` and `captured_ms`. It is only as honest as the code that writes them. Try to fool it by editing `sensor.c`. After each change run `make deploy`, and restart the gate and the sensor.

**1.** Move `sample.captured_ms = now_ms();` out of the `if (!frozen)` block, so that it runs on every publish. This is an easy mistake to make: you timestamp the message rather than the reading. Arm, freeze and check. Does the gate notice?

**2.** Now move `sample.seq++` out as well. What happens this time?

Think about your answers before you read on.

### Answers

**1. The gate still locks.** The timestamps look new, but the sequence number doesn't move, so the sample is a repeat:

```console
permit=0  cause=STALE  seq=20  repeats=40  data_age=2044 ms  heartbeat_age=13 ms
```

**2. You fooled it.** Every copy of the old reading now looks like a new one:

```console
permit=1  cause=ARMED  seq=60  repeats=0  data_age=13 ms  heartbeat_age=13 ms
```

You turned the sample back into a heartbeat. No check in the gate can repair that. The sequence number and the timestamp must be written **where the reading is acquired**, as close to the hardware as you can get. If your device has its own frame counter or capture timestamp, use it.

## What's next
Duration: 2:00

You built a gate that doesn't ask "are you alive?" but "what do you know, and since when?"

Keep these four rules:

1. Judge data by its age, counted from acquisition.
2. Give every deadline its own timer. Silence sends no messages.
3. Use the disconnect pulse to learn that a client died, and check which one.
4. Let faults take permission away. Let people give it back.

### Before you use this pattern for real

- **Restrict who can connect.** Any process that finds the name can send `arm`. A [security policy](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/security_policies.html) can limit each role to its own messages.
- **Bound the waits of your clients.** If the gate hangs, `MsgSend()` blocks. Read about [`TimerTimeout()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timertimeout.html), and note how it interacts with the unblock pulse.
- **Keep slow work out of the receive loop.** `printf()` is fine here, but a blocked terminal would block the gate.
- **Mind the clocks.** `CLOCK_MONOTONIC` is shared by processes on one machine. A reading from another board needs a different way to establish its age.
- **Let the output expire too.** If the gate itself stops, its last permit should run out in the device that receives it.

### See it in a larger project

[SafeCell](https://github.com/JosMart04/safecell) is a workshop training demonstrator built for the QNX Global Hackathon 2026. It applies the same rule to several processes, with a security policy, recorded incidents and a simulated controller that expires its own permit. Start with [`sc_core.c`](https://github.com/JosMart04/safecell/blob/main/src/core/sc_core.c).

### Reference

- [`name_attach()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/n/name_attach.html) and [`MsgReceive()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreceive.html)
- [`ChannelCreate()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/channelcreate.html), for the disconnect flags
- [`timer_create()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timer_create.html) and [`sigevent`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/s/sigevent.html)

The [code for this codelab](https://github.com/JosMart04/alive-but-stale) is available under the MIT license.
