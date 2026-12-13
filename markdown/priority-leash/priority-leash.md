id: priority-leash
title: Dropping Root Isn't Enough: Keep an Untrusted Process Below Your Real-Time Loop
summary: An unprivileged QNX 8.0 process can still raise itself above a priority-50 control loop. Cap it with procnto -P, then keep your own loop's priority with _NTO_CHF_FIXED_PRIORITY.
categories: Real-Time, Security
tags: intermediate
platforms: VirtualBox, QEMU
published: 2026-12-12
featured: false
status: published
authors: bep23020002-collab
feedback_link: https://github.com/qnx/codelabs/issues


# Dropping Root Isn't Enough: Keep an Untrusted Process Below Your Real-Time Loop

## Overview
Duration: 2:00

A common way to harden a QNX service is to start it as root, do the privileged set-up, then switch to an unprivileged user and deny and lock every `procmgr` ability. After that the process cannot become root again.

It can still do one thing you may not expect: **raise its own priority anywhere in the unprivileged range, which on QNX is 1 to 63 by default**. A typical control loop runs at 50 or 60. So a process you think is fully locked down can still run above your control loop.

This codelab shows the problem and the fix on a QNX 8.0 virtual machine:

1. **The trap.** An unprivileged, ability-locked process raises itself to priority 63.
2. **Fix 1.** Cap unprivileged priorities at boot with `procnto -P`.
3. **Pitfall 2.** With the cap on, your own pulse-driven loop gets clamped too, after it drops root.
4. **Fix 2.** Create the loop's channel with `_NTO_CHF_FIXED_PRIORITY`.
5. **Bonus.** In a resource manager, tell a privileged client from an untrusted one, and notice when the untrusted one dies.

The pattern comes from [GridGuard](https://github.com/bep23020002-collab/gridguard-qnx), a QNX 8.0 overcurrent-protection driver. In GridGuard, an AI advisor process runs next to a 1 kHz protection loop and must never outrank it.

### What you'll learn

- Why `setuid()` plus `procmgr_ability()` does not limit scheduling priority
- How to set the `procnto -P` cap with `mkqnximage`
- How pulse priorities interact with that cap, and how `_NTO_CHF_FIXED_PRIORITY` avoids it
- How `iofunc_client_info_ext()` and `io_close_ocb` help a resource manager treat untrusted clients safely

### What you'll need

- QNX Software Development Platform 8.0 on your host (a free non-commercial licence is enough)
- A QNX 8.0 x86_64 virtual machine built with `mkqnximage` (VirtualBox or QEMU), reachable over `ssh` as `root`
- Basic C and POSIX threads


## Set up
Duration: 4:00

### Files for this codelab

Download the files that come with this codelab into one folder on your host:

- [pulseloop.c](https://github.com/bep23020002-collab/gridguard-qnx/blob/main/codelab/priority-leash/pulseloop.c): a 1 kHz pulse-driven loop. It starts as root, creates its loop thread at `SCHED_FIFO` priority 50, drops to uid 520 and locks all abilities.
- [untrusted.c](https://github.com/bep23020002-collab/gridguard-qnx/blob/main/codelab/priority-leash/untrusted.c): an "untrusted" program. It drops to uid 521, locks all abilities, then tries `setuid(0)` and tries to raise itself to priority 63.
- [Makefile](https://github.com/bep23020002-collab/gridguard-qnx/blob/main/codelab/priority-leash/Makefile): builds both with `qcc`.
- [options.leash](https://github.com/bep23020002-collab/gridguard-qnx/blob/main/codelab/priority-leash/options.leash): a `mkqnximage` options file that adds `-P 20` to `procnto`.

### A QNX 8.0 VM

If you don't have a VM yet, create one with `mkqnximage` in an empty folder. Use `--type=qemu` instead of `vbox` if you use QEMU.

```bash
source ~/qnx800/qnxsdp-env.sh            # Windows: C:\qnx800\qnxsdp-env.bat
mkdir -p ~/qnxvm/leash && cd ~/qnxvm/leash
mkqnximage --type=vbox --arch=x86_64 --ssh-ident=$HOME/.ssh/id_ed25519.pub --build --run
mkqnximage --getip                        # prints the VM's IP address
```

Check that you can log in:

```bash
ssh root@<qnx-ip> uname -a
```

> aside positive
>
> On Windows, if `ssh` or `scp` reports `Corrupted MAC on input`, add `-c aes128-ctr -o MACs=hmac-sha2-256` to the command.


## Build the two programs
Duration: 3:00

In the folder with the codelab files:

```bash
source ~/qnx800/qnxsdp-env.sh
make
```

`make` runs these two commands:

```bash
qcc -Vgcc_ntox86_64 -O2 -g -Wall -Wextra -std=gnu11 -D_QNX_SOURCE -o pulseloop pulseloop.c
qcc -Vgcc_ntox86_64 -O2 -g -Wall -Wextra -std=gnu11 -D_QNX_SOURCE -o untrusted untrusted.c
```

Copy both to the VM:

```bash
scp pulseloop untrusted root@<qnx-ip>:/tmp/
ssh root@<qnx-ip> chmod +x /tmp/pulseloop /tmp/untrusted
```

> aside negative
>
> Don't skip the `chmod`. Copied from Windows with `scp`, the files arrive as `-rw-r--r--`, and running them fails with "cannot execute - Permission denied".

### How the programs drop privileges

Both programs use the same two steps, taken from GridGuard's `drop_privileges()`:

```c
/* 1. become an ordinary user */
setgroups(1, &gid);
setgid(gid);
setuid(uid);

/* 2. deny every ability, as root and as non-root, and lock that choice */
procmgr_ability(0,
    PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT |
    PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_EOL);
```

`PROCMGR_AID_EOL` ends the list, and the flags ORed into it apply to every ability not listed. Put **both** domain flags in that one entry: an entry after an EOL entry is never processed. `PROCMGR_AOP_LOCK` stops the process from changing the setting later. After this the process is refused the abilities that root normally has, such as `setuid(0)`, mapping physical memory or attaching to the path space.


## The trap: a locked-down process can still outrank you
Duration: 6:00

Log in to the VM and start the loop in the background:

```bash
ssh root@<qnx-ip>
/tmp/pulseloop &
```

Output on our QNX 8.0 VM, default image:

```text
pulseloop: loop thread created at priority 50 (_NTO_CHF_FIXED_PRIORITY channel), now uid 520, all abilities denied+locked
pulseloop: loop thread priority after 1000 ticks: 50 -> PASS (kept its priority)
```

The loop runs at 50. Now run the untrusted program. It drops to uid 521 and locks its abilities before it tries anything:

```bash
/tmp/untrusted
```

Output on our QNX 8.0 VM, default image (no `-P` option):

```text
untrusted: running as uid 521, all abilities denied+locked
  become root (setuid 0)            -> Operation not permitted
  raise own priority to 63 (FIFO)   -> ALLOWED (!)
  highest priority it can take      -> 63 (ABOVE the loop's 50)
RESULT: FAIL - this process can outrank the loop
```

The program cannot become root again, as intended. But it can put itself at `SCHED_FIFO` 63, above the loop. (We first saw this in GridGuard, whose locked-down AI advisor could raise itself to 63 on a default image, above GridGuard's relay thread at 60.) A bug or a busy loop in that process would then run ahead of your control loop on that CPU.

### Why this happens

On QNX, priorities from 1 to 63 are the **unprivileged range** by default. A thread needs the `PROCMGR_AID_PRIORITY` ability only for priorities **above** that range. Denying all abilities therefore blocks 64 to 255, but not 1 to 63. See [procmgr_ability()](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/procmgr_ability.html) and [procnto](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/p/procnto.html).

This is not the priority lowering through messages that other guides cover: nothing here sends a message. A process that has dropped root and locked every ability simply calls `pthread_setschedparam()` with 63, and the kernel allows it because 1 to 63 is the unprivileged range. The canonical fix is a boot-time one, `procnto -P`, shown next.

> aside negative
>
> Locking abilities is still necessary. It is not sufficient if your critical threads run inside 1 to 63, which is where most real-time code runs.

Stop the loop before you continue:

```bash
slay pulseloop
```


## Fix 1: cap unprivileged priorities with procnto -P
Duration: 7:00

`procnto -P <priority>` sets the limit for unprivileged threads. In our runs `-P 20` gave a highest unprivileged priority of 19, so read `-P n` as "unprivileged threads get 1 to n-1" (the default leaves them 1 to 63). Pick `n` at or below your lowest critical priority. Your control loop at 50 is then out of reach.

The cap is a `procnto` option, so it goes into the boot image. With `mkqnximage`, put it in an options file:

```bash
# options.leash
PROC_OPTIONS="-P 20"
```

Copy it into the VM folder's `local/snippets/` directory and rebuild the image:

```bash
cd ~/qnxvm/leash
mkdir -p local/snippets
cp /path/to/codelab/options.leash local/snippets/
mkqnximage --type=vbox --arch=x86_64 --build
```

Shut the VM down (`shutdown` in the VM shell), then start it with `mkqnximage --run` so it boots the new image. Then check that `procnto` got the option. `procnto` is process 1:

```bash
ssh root@<qnx-ip> pidin -p 1 arg
```

Output on our VM (look for `-P 20`):

```text
procnto-smp-instr -mr -d 0777 -u 0777 -P 20
```

> aside positive
>
> The new image does not contain `/tmp/pulseloop` and `/tmp/untrusted`. Copy them again with `scp` after the reboot. The VM's IP address may also have changed: run `mkqnximage --getip`.

Now run the untrusted program again:

```bash
/tmp/untrusted
```

Output on our QNX 8.0 VM:

```text
untrusted: running as uid 521, all abilities denied+locked
  become root (setuid 0)            -> Operation not permitted
  raise own priority to 63 (FIFO)   -> Operation not permitted
  highest priority it can take      -> 19 (below the loop's 50)
RESULT: PASS - cannot become root, cannot outrank the loop
```

Threads that hold `PROCMGR_AID_PRIORITY` (root, by default) are not affected by the cap: as root, a program that needs priority 50 can still set it. Only processes without `PROCMGR_AID_PRIORITY` are limited, and that includes your own service once it drops root. The next step shows why that matters.


## Pitfall 2: your own loop gets clamped too
Duration: 5:00

`pulseloop` creates its loop thread at 50 while it is root, so the cap does not stop it from starting. But the loop thread does not run at a fixed priority. It waits in `MsgReceivePulse()`, and on a normal channel **the receiving thread takes the priority of the pulse it receives**. The pulse comes from a timer that the process set up:

```c
SIGEV_PULSE_INIT(&ev, coid, 50, PULSE_CODE_TICK, 0);
timer_create(CLOCK_MONOTONIC, &ev, &tid);
```

After `pulseloop` drops root, it is an unprivileged process. We observed that its pulses then arrive at the capped priority (19), although the timer was created while it was root, and the loop thread takes that lower priority with every tick.

Try it with `-n`, which makes `pulseloop` use a plain channel:

```bash
/tmp/pulseloop -n &
```

Output on our QNX 8.0 VM:

```text
pulseloop: loop thread created at priority 50 (plain channel), now uid 520, all abilities denied+locked
pulseloop: loop thread priority after 1000 ticks: 19 -> FAIL (pulse priority was clamped)
```

The loop that you protected with the cap now runs at the same level as the untrusted process. You can confirm with `pidin`:

```bash
pidin -p pulseloop
slay pulseloop
```

```text
     pid tid name                         prio STATE          Blocked
 1024028   1 tmp/pulseloop                 10r JOIN           2
 1024028   2 tmp/pulseloop                 19f RECEIVE        1
```

On the default image (no cap), `/tmp/pulseloop -n` kept 50 (`50f` in `pidin`): the problem only appears after Fix 1, which makes it easy to miss.


## Fix 2: _NTO_CHF_FIXED_PRIORITY
Duration: 3:00

A channel created with `_NTO_CHF_FIXED_PRIORITY` turns off this priority change. A thread that receives on it keeps its own priority, whatever the priority of the message or pulse. This is what `pulseloop` does by default, and what GridGuard's sampler thread does:

```c
/* Keep the SCHED_FIFO priority this thread was created with (as root)
 * instead of taking the pulse's priority. */
int chid = ChannelCreate(_NTO_CHF_FIXED_PRIORITY);
int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
```

Run the default version with the cap still on:

```bash
/tmp/pulseloop &
pidin -p pulseloop
```

Output on our QNX 8.0 VM:

```text
pulseloop: loop thread created at priority 50 (_NTO_CHF_FIXED_PRIORITY channel), now uid 520, all abilities denied+locked
pulseloop: loop thread priority after 1000 ticks: 50 -> PASS (kept its priority)
```

```text
# pidin -p pulseloop
     pid tid name                         prio STATE          Blocked
  974876   1 tmp/pulseloop                 10r JOIN           2
  974876   2 tmp/pulseloop                 50f RECEIVE        1
```

With `-n` the same line showed `19f` (see the previous section).

The loop thread (tid 2) stays at `50f`: priority 50, FIFO. With the loop still running, run `/tmp/untrusted` once more. It still reports `PASS`. Then stop the loop:

```bash
slay pulseloop
```

See [ChannelCreate()](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/channelcreate.html) for the flag.

> aside positive
>
> In production also add `_NTO_CHF_PRIVATE`, `ChannelCreate(_NTO_CHF_FIXED_PRIORITY | _NTO_CHF_PRIVATE)`, so that no other process can connect to the loop's channel and inject fake ticks. The other way out is to keep `PROCMGR_AID_PRIORITY` for the loop's process, limited with a subrange, instead of denying it. That also works, but it leaves a privilege in the process; `_NTO_CHF_FIXED_PRIORITY` needs none.

> aside negative
>
> Use `_NTO_CHF_FIXED_PRIORITY` only on channels where you want this. On a channel that serves clients, the normal behaviour is usually what you want: the server thread works at the priority of the client it is serving.


## Bonus: untrusted clients in a resource manager
Duration: 5:00

In GridGuard, the untrusted process (an AI advisor) is also a **client** of the driver's resource manager, `/dev/gridguard`. It may send advice, but must not change trip limits or reset a trip, and neither may any other process except root and the web panel. Two resource-manager hooks make that safe.

### Ask the kernel who the client is: allowlist, and fail closed

Do not trust anything the client sends about itself. Ask the kernel for the client's credentials on each request that changes state, with [iofunc_client_info_ext()](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/i/iofunc_client_info_ext.html). Decide with an **allowlist** (who may change state), not a denylist of one known-bad uid: a denylist lets every other unprivileged process through.

```c
static int check_control(resmgr_context_t *ctp)
{
    struct _client_info *info = NULL;
    if (iofunc_client_info_ext(ctp, 0, &info, 0) != EOK || info == NULL)
        return EPERM;                      /* fail closed */
    int euid = (int)info->cred.euid;
    iofunc_client_info_ext_free(&info);
    if (euid == 0 || euid == control_uid)  /* root and one trusted uid */
        return EOK;
    return EPERM;                          /* everyone else, the advisor included */
}
```

If the kernel call fails, the request is refused, so an error never grants access. In `io_devctl()` and `io_write()`, call it before any command that changes state:

```c
case DCMD_SET_LIMITS:
    if ((status = check_control(ctp)) != EOK)
        return status;
    ...
```

Read-only requests (status, subscribing to alarms) can stay open to everyone, so the device file itself can keep permissive modes. The check is per request, on the caller's real credentials.

### Notice when the untrusted client dies

When a process exits or is killed, even with `kill -9`, the kernel closes all its connections. Your resource manager's `io_close_ocb` handler runs for each one. Use it to notice that the client is gone and fall back to a safe state:

```c
static int io_close_ocb(resmgr_context_t *ctp, void *reserved, RESMGR_OCB_T *ocb)
{
    if (ocb == advisor_ocb) {
        advisor_ocb = NULL;                /* stop using its advice */
        slog2f(slog_buf, 0, SLOG2_WARNING,
               "advisor lost - protection continues on fixed limits only");
    }
    return iofunc_close_ocb_default(ctp, reserved, ocb);
}
```

Register it with `io_funcs.close_ocb = io_close_ocb;` after `iofunc_func_init()`. `advisor_ocb` is set when the advisor connects: in your `io_open` handler, ask `iofunc_client_info_ext()` for the caller's euid and, if it is the advisor's uid, remember that OCB. `control_uid` in `check_control()` is a configuration value; GridGuard takes it from its `-C` option.


## Summary
Duration: 2:00

To keep an untrusted process from outranking your real-time loop on QNX 8.0:

1. Drop root (`setuid()`) and deny and lock all abilities (`procmgr_ability()`). This stops root, but it does not limit priority inside 1 to 63.
2. Boot `procnto` with `-P <n>`, below your critical priorities. With `mkqnximage`, set `PROC_OPTIONS="-P 20"` in an options file. Check it with `pidin -p 1 arg`.
3. Create your critical threads as root, with explicit `SCHED_FIFO` priorities, before you drop root.
4. If those threads are woken by pulses, create their channel with `_NTO_CHF_FIXED_PRIORITY`. Otherwise the cap from step 2 clamps them after the drop.
5. In a resource manager, identify clients with `iofunc_client_info_ext()`, allow state changes only from an allowlist, and treat an error as "refuse". Use `io_close_ocb` to notice when a client dies.

Keep `untrusted` as a test. Run it on every new image: it prints `PASS` only when the process cannot become root and cannot reach your loop's priority.

### Further reading

- [procnto](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/p/procnto.html) (`-P` option)
- [procmgr_ability()](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/procmgr_ability.html)
- [ChannelCreate()](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/channelcreate.html)
- [iofunc_client_info_ext()](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/i/iofunc_client_info_ext.html)
- Related codelabs in this repository: PR #141 (locking down an untrusted AI process with abilities and secpol) and PR #114 (a full 1 kHz safety loop next to an untrusted AI)
- [Get a non-commercial QNX licence](https://github.com/qnx/codelabs/tree/main/markdown/get-non-commercial-qnx-license) (the repository's own setup codelab)
- [GridGuard source](https://github.com/bep23020002-collab/gridguard-qnx): `src/sampler.c`, `src/gridguardd.c` (`check_control()`), `tools/ggai.c`, `image/options.gridguard`
