id: resmgr-custom-secpol-permissions
title: Least Privilege for a Resource Manager: Custom Security Policy Permissions on QNX 8.0
summary: Give a resource manager its own permission class, check it in io_open and io_devctl with secpol_check_permission, learn the rest of the policy with secpolgenerate, write the class rules by hand, and watch every other caller get refused, root included.
categories: Security
tags: intermediate
platforms: QEMU
published: 2026-12-06
featured: false
status: published
authors: Hoken Tech
feedback_link: https://github.com/qnx/codelabs/issues

# Least Privilege for a Resource Manager: Custom Security Policy Permissions on QNX 8.0

## Overview
Duration: 3:00

A resource manager usually serves many clients, and they should not all be allowed to do the same things. A thermostat service, for example, lets a display read the set point but lets only the control panel change it. POSIX permission bits can't express "may read, may not change through `devctl()`", and they let root do anything.

QNX security policies can. Every process runs with a **security type** (`viewer_t`, `operator_t`, ...), and a policy can declare a **custom class** of permissions that belongs to your service. In short:

```text
class thermostat { read set };
allow viewer_t   thermostatd_t:thermostat { read };
allow operator_t thermostatd_t:thermostat { read set };
```

Your resource manager then asks the policy, for each request, whether the client that sent it holds the permission. In this codelab you build that on QNX 8.0 in QEMU, with no hardware:

```text
 viewer_t   ── open(), read() ──────────►┐
 operator_t ── devctl(SET) ─────────────►├─ /dev/thermostat (thermostatd, type thermostatd_t)
 root shell ── open() ─────── refused ──►┘   secpol_check_permission(&ctp->info, ...)
                                              in io_open() and io_devctl()
```

1. Write `thermostatd`, a small resource manager that checks a custom `thermostat` class in `io_open()` and `io_devctl()`.
2. Boot it in **learning mode** and let `secpolgenerate` record what the system does.
3. See why the learned rules for your own class are wrong, and write them by hand.
4. Learn why the policy compiler insists on `gain_priv` when a shell can switch into a role.
5. Boot with the policy enforced and check every case: the viewer, the operator, a file descriptor handed from one to the other, a root shell, and a root shell trying to stand in for the service.

### What you'll need

* QNX SDP 8.0 with `qcc` and `mkqnximage`, and the **Security - Security Policy - Support** package (`mkqnximage --secpol` needs `secpolgenerate` from it). A free [non-commercial licence](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/) is enough.
* QEMU (`qemu-system-x86_64`), ideally with KVM.
* An ssh key pair (`ssh-keygen -t ed25519` if you don't have one).
* Basic C. You should have seen a QNX resource manager before (`resmgr_attach()`, `iofunc_*`), but you don't need to have written one with a security policy.

### What you'll learn

* How to declare a custom permission class and look it up with `secpol_get_permission()`
* How to check it per client with `secpol_check_permission()` in `io_open()` and `io_devctl()`
* Why a permission that changes state must be checked on every message, not only at open
* How to start a resource manager with its own type from an `mkqnximage` image
* What `secpolgenerate` learns, and why the rules of your own class are yours to write
* What `gain_priv` means and why the compiler asks for it

The commands were run with QNX SDP 8.0, with the SDP tools on a Windows host and QEMU 8.2.2 with KVM on Ubuntu in WSL2. On a Linux host the commands are the same once you have sourced `qnxsdp-env.sh`. Every output shown below is copied from those runs; process IDs, dates and policy IDs will differ on yours.

This codelab is a cut-down version of the access control in [Battery Passport Vault](https://github.com/AliceMessi/battery-passport-vault), a QNX 8.0 resource manager that serves battery passport data to readers with different legal rights.

## Set up the lab
Duration: 3:00

Make a folder with two parts: `src` for the programs and `image` for the QNX image.

```bash
source ~/qnx800/qnxsdp-env.sh
git clone https://github.com/qnx/codelabs.git
mkdir -p ~/secpol-lab/image/local/snippets
cp -r codelabs/markdown/resmgr-custom-secpol-permissions/src ~/secpol-lab/src
cd ~/secpol-lab
ls src src/snippets
```

```text
src:
Makefile
snippets
thermoctl.c
thermostat.h
thermostatd.c
thermostat-rules.txt

src/snippets:
post_start.custom
system_files.custom
```

| File | What it is |
| :--- | :--- |
| `thermostatd.c` | The resource manager. It serves `/dev/thermostat`. |
| `thermoctl.c` | A client: `thermoctl get`, `thermoctl set 23.5`. |
| `thermostat.h` | The path and the two `devctl()` commands they share. |
| `snippets/` | Two `mkqnximage` snippets that put the programs in the image and start the service. |
| `thermostat-rules.txt` | The hand-written policy rules you'll add in a later step. |

## Design the permissions
Duration: 4:00

Before writing code, decide who may do what. This is the whole design:

| Type | Who | `read` | `set` |
| :--- | :--- | :---: | :---: |
| `thermostatd_t` | the service itself | | |
| `viewer_t` | a display | yes | no |
| `operator_t` | a control panel | yes | yes |
| `user_root_t` | a root ssh shell | no | no |

`user_root_t` is the type that a root login over ssh gets on an `mkqnximage` image. It has no `thermostat` permission: being uid 0 is not a reason to change a thermostat.

In the policy language a custom permission is written `allow SUBJECT OBJECT:CLASS { PERMISSIONS };`:

* the **subject** is the type of the client that sends the request;
* the **object** is the type of the thing being accessed. Here it is the service's own type, `thermostatd_t`;
* the **class** and its permissions are yours: `class thermostat { read set };`.

The resource manager maps its operations onto the permissions:

| Operation | Permission | Checked in |
| :--- | :--- | :--- |
| `open()` for reading (`cat`, `thermoctl`) | `read` | `io_open()` |
| `open()` for writing | nobody | `io_open()` refuses it |
| `devctl(DCMD_THERMOSTAT_GET)` | `read` | already checked at open |
| `devctl(DCMD_THERMOSTAT_SET)` | `set` | `io_devctl()`, on every message |

## Write the access check
Duration: 8:00

Open `~/secpol-lab/src/thermostatd.c`. Most of it is an ordinary resource manager. The security part is four short pieces.

### 1. Look the permissions up once

In `main()`, before attaching the path:

```c
uint32_t policy_id = 0;
if (secpol_get_policy_id(&policy_id) == 0 && policy_id != 0)
    secpol_open(NULL, SECPOL_USE_AS_DEFAULT);
perm_read = secpol_get_permission(NULL, "thermostat", "read", 0);
perm_set = secpol_get_permission(NULL, "thermostat", "set", 0);
```

`secpol_get_permission()` returns a handle that you keep for the life of the process. `secpol_open(NULL, SECPOL_USE_AS_DEFAULT)` keeps the policy file open; without it, `secpol_get_type_name()` (used for the log below) can't turn a client's type ID into a name.

> aside positive
>
> **Without a policy.** With flags `0`, the call succeeds even when the image has no policy. The check then falls back to environment variables: `SECPOL_thermostat_set_GID`, then `SECPOL_thermostat_GID`, then `SECPOL_GID`, and to "the client is root" when none is set. See [Checking custom permissions when no policy is used](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/check_custom_permissions.html). Pass `SECPOL_PERM_STRICT` if you'd rather fail when there's no policy.

### 2. One function decides

```c
/* The one access check. ctp->info describes the process that sent this
 * message, including its security type; the object type is our own type. */
static int allowed(resmgr_context_t *ctp, const secpol_permission_t *perm, const char *what)
{
    if (perm != NULL && secpol_check_permission(&ctp->info, secpol_type_id(), perm) == 0)
        return 1;
    const char *type = secpol_get_type_name(NULL, ctp->info.type_id);
    logmsg("denied %s to pid %d (type %s)", what, ctp->info.pid, type ? type : "?");
    return 0;
}
```

`ctp->info` is the `_msg_info` of the message being handled. It carries the sender's type, so the check is about the process that sent *this* message. The second argument is the object type; passing `secpol_type_id()` (the service's own type) matches rules written as `... thermostatd_t:thermostat { ... }`. See [Customizing permissions using a security policy](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/restrict_permissions_by_object.html) if your service manages objects of several types.

### 3. Check `read` at open

```c
static int io_open(resmgr_context_t *ctp, io_open_t *msg, RESMGR_HANDLE_T *handle, void *extra)
{
    unsigned ioflag = msg->connect.ioflag;
    if (ioflag & _IO_FLAG_WR)
        return EACCES; /* nobody writes the node: changes go through devctl */
    if ((ioflag & _IO_FLAG_RD) && !allowed(ctp, perm_read, "read"))
        return EACCES;
    return iofunc_open_default(ctp, msg, handle, extra);
}
```

An open with neither the read nor the write flag (what `ls -l` or `stat()` does) only looks at metadata and is let through.

The node is created with mode `0444`, so the POSIX check in `iofunc_open_default()` lets everybody read. That is on purpose: the policy is the only gate, and there is one place to look when you wonder who can read.

### 4. Check `set` on every `devctl()`

```c
case DCMD_THERMOSTAT_SET:
    /* Checked on every message, not at open: a descriptor can be
     * inherited by, or passed to, a process of another type. */
    if (!allowed(ctp, perm_set, "set"))
        return EPERM;
```

This matters. A check at open time is a check on whoever *opened* the file. A file descriptor survives `fork()` and `spawn()` and can be passed to another process, so the process that later sends `DCMD_THERMOSTAT_SET` may have a different type. Checking in `io_devctl()` with that message's `ctp->info` closes the gap. You'll see it happen in the last step.

`DCMD_THERMOSTAT_GET` relies on the open-time check, like `read()` does. That's a choice: reading doesn't change anything. Anything that changes state is checked every time.

## Build the programs
Duration: 2:00

```bash
cd ~/secpol-lab/src
make
```

```text
qcc -Vgcc_ntox86_64 -O2 -Wall -Wextra -std=gnu11 -o thermostatd thermostatd.c -lsecpol -lslog2
qcc -Vgcc_ntox86_64 -O2 -Wall -Wextra -std=gnu11 -o thermoctl thermoctl.c
```

No warnings. `-lsecpol` provides the `secpol_*` functions and `-lslog2` the log.

## Put the service in an image
Duration: 5:00

Two `mkqnximage` snippets do the work. `system_files.custom` adds the programs to `/system/bin`:

```text
# local/snippets/system_files.custom - put the two programs in /system/bin
[uid=0 gid=0 perms=0555] bin/thermostatd=../src/thermostatd
[uid=0 gid=0 perms=0555] bin/thermoctl=../src/thermoctl
```

`post_start.custom` starts the service at the end of boot:

```text
# local/snippets/post_start.custom - start thermostatd with the security
# type thermostatd_t; it attaches /dev/thermostat, then drops to uid/gid 612.
START_P(thermostatd_t) thermostatd DROPROOT_P(612) &
waitfor /dev/thermostat
```

`START_P()` and `DROPROOT_P()` are `mkqnximage` macros. When the image uses a security policy they expand to `on -T thermostatd_t` (start with that type) and `-U 612:612` (the service attaches its path, then drops root). Without a policy they expand to nothing.

Copy the snippets and build an image in **learning mode** (`--secpol=develop`). Use the public key you'll log in with:

```bash
cd ~/secpol-lab/image
cp ../src/snippets/*.custom local/snippets/
mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/.ssh/id_ed25519.pub --secpol=develop --build
```

The build takes a few seconds. Check that the macros expanded:

```bash
grep -n thermostatd output/build/post_startup.sh
```

```text
7:# local/snippets/post_start.custom - start thermostatd with the security
8:# type thermostatd_t; it attaches /dev/thermostat, then drops to uid/gid 612.
9:on -T thermostatd_t thermostatd -U 612:612 &
```

In learning mode `secpolgenerate` runs from the start of boot. It allows what processes do and writes down every ability and permission they use, as a policy you can read.

## Boot and teach the system
Duration: 8:00

Start QEMU from the `image` folder:

```bash
cd ~/secpol-lab/image
qemu-system-x86_64 -enable-kvm -cpu host -smp 2 -m 1G \
  -kernel output/ifs.bin -drive file=output/disk-qemu.vmdk,if=ide \
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:2222-:22 -device virtio-net-pci,netdev=net0 \
  -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
  -nographic
```

Without KVM, replace `-enable-kvm -cpu host` with `-cpu max`. This terminal is the QNX console; press **Ctrl-A** then **X** to stop QEMU. Wait for the end of the boot messages:

```text
---> Starting sshd
---> Starting misc
To exit QEMU, type <ctrl>a x
Process count:24
Startup complete
```

In learning mode the console also shows a few `secpolgenerate: dumper ... failed to access /dev/slog2/stderr` lines. They come from the stock image, not from your service.

From a second terminal, log in as root:

```bash
ssh -p 2222 -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null root@localhost
```

The two `-o` options are there because every image you build has new host keys.

### Smoke test as root

```bash
ls -l /dev/thermostat
pidin -f a_n | grep -E "thermostatd|pidin"
thermoctl get
thermoctl set 23.5
cat /dev/thermostat
```

```text
cr--r--r--  1 root root 0,   1 2026-12-06 08:51 /dev/thermostat
  503828 thermostatd_t    system/bin/thermostatd
  868379 user_root_t      proc/boot/pidin
setpoint=21.5
setpoint now 23.5
setpoint=23.5
```

The `_` in `pidin -f a_n` is the security type column: the service runs as `thermostatd_t`, your shell as `user_root_t`.

### Run the roles

`on -T TYPE -u UID:GID` starts a command with another type and user. Run what each role is *meant* to do, as an ordinary user (uid 1000, `qnxuser`):

```bash
on -T viewer_t -u 1000:1000 cat /dev/thermostat
on -T viewer_t -u 1000:1000 thermoctl get
on -T operator_t -u 1000:1000 thermoctl set 22.0
on -T operator_t -u 1000:1000 sh -c 'on -T viewer_t thermoctl -f 0 get < /dev/thermostat'
```

```text
setpoint=23.5
setpoint=23.5
setpoint now 22.0
setpoint=22.0
```

The last line models a control panel that opens the device and starts a display widget with its own, lower, type. The shell of type `operator_t` opens `/dev/thermostat` as standard input, then starts `thermoctl` as `viewer_t`, which uses the inherited descriptor (`-f 0`). You'll come back to this.

The service logs to slogger2:

```bash
slog2info -b thermostatd
```

```text
Dec 06 08:51:19.760             thermostatd.503828                 main*     0  serving /dev/thermostat, policy id 1
Dec 06 08:51:26.180             thermostatd.503828                 main      0  set point 23.5 by pid 892955
Dec 06 08:51:26.199             thermostatd.503828                 main      0  set point 22.0 by pid 933915
```

## Read what was learned
Duration: 5:00

From the host, save the policy that `secpolgenerate` has built so far:

```bash
cd ~/secpol-lab/image
ssh -p 2222 -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null root@localhost \
  cat /dev/secpolgenerate/policy > learned-policy.txt
wc -l learned-policy.txt
```

```text
543 learned-policy.txt
```

It covers the whole system: every type, the abilities each one used, and your class. Your line numbers can differ slightly from the ones below, depending on what else ran during learning. Look at the service first:

```bash
grep -n -A10 "Rules for type thermostatd_t" learned-policy.txt
```

```text
465:# === Rules for type thermostatd_t ============
466-allow_attach thermostatd_t {
467-    /dev/thermostat
468-};
469-allow thermostatd_t self:ability {
470-    setuid:612
471-    setgid:612
472-    pathspace
473-    prot_exec
474-    map_fixed
475-    public_channel
```

That part is good: `thermostatd_t` may attach `/dev/thermostat` and nothing else, may switch to uid 612 and no other, and may create a public channel. Now look at the rules for your class:

```bash
grep -n -A3 "thermostatd_t:thermostat" learned-policy.txt
```

```text
324:allow operator_t thermostatd_t:thermostat {
325-    read
326-    set
327-};
--
503:allow user_root_t thermostatd_t:thermostat {
504-    read
505-    set
506-};
--
515:allow viewer_t thermostatd_t:thermostat {
516-    read
517-};
518-
```

`viewer_t` and `operator_t` are right. **`user_root_t` is not**: the root shell got `read` and `set` only because you ran a smoke test as root. `secpolgenerate` records what happened, not what you meant. Abilities such as `pathspace` are a fair thing to learn. The rules of your own class are part of your service's design, so write them yourself.

There is one more trace of the smoke test, on `sshd_t`, the type that starts root shells:

```bash
grep -n -B2 -A1 "thermostat:" learned-policy.txt
```

```text
452-allow sshd_t self:ability {
453-    gain_priv:
454-        thermostat:read:thermostatd_t, thermostat:set:thermostatd_t
455-};
```

You'll see what `gain_priv` means in the next step.

## Write the class rules by hand
Duration: 7:00

`~/secpol-lab/src/thermostat-rules.txt` holds the rules you designed:

```text
# === thermostat: hand-written rules (replace everything learned for this class) ===
# A viewer may read the set point.
allow viewer_t thermostatd_t:thermostat {
    read
};
# An operator may read and change it.
allow operator_t thermostatd_t:thermostat {
    read
    set
};
# No rule for user_root_t: a root shell has no thermostat permission of its own.
# The root shell starts the two roles with "on -T" (ability settypeid), so it
# can gain their permissions through them. The compiler refuses to let that
# happen silently: say it explicitly.
allow user_root_t self:ability {
    gain_priv:
        thermostat:read:thermostatd_t, thermostat:set:thermostatd_t
};
```

Make `policy.txt` from the learned policy: drop every learned rule that mentions the class, then add yours. You can do it in an editor; this `awk` command does the same:

```bash
cd ~/secpol-lab/image
awk '/^allow / && !/};/ {blk=$0; inblk=1; next}
     inblk {blk = blk "\n" $0; if ($0 ~ /^};/) { inblk=0; if (blk !~ /thermostat(:| \{)/) print blk }; next}
     {print}' learned-policy.txt > policy.txt
cat ../src/thermostat-rules.txt >> policy.txt
diff learned-policy.txt policy.txt
```

```text
324,327d323
< allow operator_t thermostatd_t:thermostat {
<     read
<     set
< };
452,455d447
< allow sshd_t self:ability {
<     gain_priv:
<         thermostat:read:thermostatd_t, thermostat:set:thermostatd_t
< };
503,506d494
< allow user_root_t thermostatd_t:thermostat {
<     read
<     set
< };
515,517d502
< allow viewer_t thermostatd_t:thermostat {
<     read
< };
543a529,546
> # === thermostat: hand-written rules (replace everything learned for this class) ===
> # A viewer may read the set point.
> allow viewer_t thermostatd_t:thermostat {
>     read
> };
> # An operator may read and change it.
> allow operator_t thermostatd_t:thermostat {
>     read
>     set
> };
> # No rule for user_root_t: a root shell has no thermostat permission of its own.
> # The root shell starts the two roles with "on -T" (ability settypeid), so it
> # can gain their permissions through them. The compiler refuses to let that
> # happen silently: say it explicitly.
> allow user_root_t self:ability {
>     gain_priv:
>         thermostat:read:thermostatd_t, thermostat:set:thermostatd_t
> };
```

### Compile it on the host

`secpolcompile` is the compiler that `mkqnximage` runs. Run it yourself first: it's faster than a full image build and its messages are worth reading.

To see why the last block of `thermostat-rules.txt` is there, compile a copy without it (the block is the last 7 lines):

```bash
head -n -7 policy.txt > policy-no-gain.txt
secpolcompile -o /tmp/check.bin policy-no-gain.txt; echo rc=$?
```

```text
error: type 'user_root_t' cannot be granted ability 'settypeid:operator_t' as it would gain privileges:
    thermostat:read:thermostatd_t, thermostat:set:thermostatd_t
error: type 'user_root_t' cannot be granted ability 'settypeid:viewer_t' as it would gain privileges:
    thermostat:read:thermostatd_t
2 errors, 0 warnings
rc=1
```

The learned policy lets the root shell switch type to `viewer_t` and `operator_t` (`settypeid:viewer_t,operator_t`), because that is how you ran the roles. A process that can become `operator_t` can, in effect, do what `operator_t` may do. The compiler won't let that pass silently: privileges a type can gain by switching type must be listed with `gain_priv` (see [Security policy language](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/secpol_language.html)). So the honest description of this lab system is: the root shell can't touch the thermostat itself, but it can start the roles that can.

Now compile the full `policy.txt`:

```bash
secpolcompile -o /tmp/check.bin policy.txt; echo rc=$?
rm policy-no-gain.txt
```

```text
rc=0
```

> aside positive
>
> **On a production system** nothing should start the roles from a root shell. Remove `settypeid:viewer_t,operator_t` from the `user_root_t` rules and drop the `gain_priv` block, and let the launcher that starts your display and control panel (for example SLM) hold `settypeid` instead. Then root has no path to the thermostat at all. We checked that this variant compiles (`0 errors`; the compiler only warns that some learned `gain_priv` entries of `user_root_t` are no longer needed).

## Enforce the policy
Duration: 8:00

Stop QEMU (**Ctrl-A**, then **X**). Rebuild the image with the policy in **secure** mode, where anything the policy doesn't allow is refused:

```bash
cd ~/secpol-lab/image
mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/.ssh/id_ed25519.pub --secpol=secure --policy=policy.txt --build
```

Boot it with the same `qemu-system-x86_64` command as before, and log in again with ssh.

### The service

```bash
pidin -f a_UVn | grep -E "thermostatd|pid "
```

```text
     pid type                    uid        gid name
  393235 thermostatd_t           612        612 system/bin/thermostatd
```

The service runs as `thermostatd_t` and as uid 612, not root.

### Every case

```bash
id
thermoctl get
cat /dev/thermostat
ls -l /dev/thermostat
```

```text
uid=0(root) gid=0(root) groups=0(root)
open /dev/thermostat: Permission denied
cat: /dev/thermostat: Permission denied
cr--r--r--  1 root root 0,   1 2026-12-06 08:52 /dev/thermostat
```

Root, a node with mode `0444`, and still `Permission denied`: your `io_open()` asked the policy and `user_root_t` has no `read`. `ls -l` still works because it doesn't open the node for reading.

```bash
on -T viewer_t -u 1000:1000 thermoctl get
on -T viewer_t -u 1000:1000 cat /dev/thermostat
on -T viewer_t -u 1000:1000 thermoctl set 30
```

```text
setpoint=21.5
setpoint=21.5
set: Operation not permitted
```

The viewer reads; its `set` is refused by `io_devctl()` with `EPERM`.

```bash
on -T operator_t -u 1000:1000 thermoctl set 22.0
on -T operator_t -u 1000:1000 thermoctl set 45
```

```text
setpoint now 22.0
set: Result too large
```

The operator may change the set point. The second line passes the policy and is refused by the service's own range check (`ERANGE`): the permission says who may ask, the service still checks what is asked.

Now the file descriptor that changes hands. The operator's shell opens the device, then starts a viewer that uses the same descriptor:

```bash
on -T operator_t -u 1000:1000 sh -c 'on -T viewer_t thermoctl -f 0 set 30 < /dev/thermostat'
on -T operator_t -u 1000:1000 sh -c 'thermoctl -f 0 set 21.0 < /dev/thermostat'
```

```text
set: Operation not permitted
setpoint now 21.0
```

Same kind of descriptor, opened by an `operator_t` process, both times. Only the type of the process that *sends* `DCMD_THERMOSTAT_SET` differs, and that is what decides. With a check in `io_open()` alone, the first line would have succeeded.

### Standing in for the service

What if someone tries to serve `/dev/thermostat` themselves, to read what clients send or to answer with fake values?

```bash
thermostatd
on -T thermostatd_t thermostatd
```

```text
thermostatd: dispatch_create: Operation not permitted
on: Operation not permitted (thermostatd)
```

The root shell may not create a public channel (`dispatch_create()` fails before `resmgr_attach()` is even reached), and it may not take the type `thermostatd_t`. Both come from the policy's ability rules, not from your code. The `allow_attach thermostatd_t { /dev/thermostat };` rule you saw earlier additionally limits the service's own type to that one path.

### The log

```bash
slog2info -b thermostatd
```

```text
Dec 06 08:52:00.255             thermostatd.393235                 main*     0  serving /dev/thermostat, policy id 4010902296
Dec 06 08:52:07.389             thermostatd.393235                 main      0  denied read to pid 790550 (type user_root_t)
Dec 06 08:52:07.392             thermostatd.393235                 main      0  denied read to pid 798742 (type user_root_t)
Dec 06 08:52:07.410             thermostatd.393235                 main      0  denied set to pid 839702 (type viewer_t)
Dec 06 08:52:07.414             thermostatd.393235                 main      0  set point 22.0 by pid 851990
Dec 06 08:52:07.427             thermostatd.393235                 main      0  denied set to pid 884759 (type viewer_t)
Dec 06 08:52:07.435             thermostatd.393235                 main      0  set point 21.0 by pid 909335
```

Each refusal names the type that was refused. That's why the service keeps the policy open with `secpol_open()`.

| Who | What | Result | Refused by |
| :--- | :--- | :--- | :--- |
| root shell (`user_root_t`) | `cat`, `thermoctl get` | `Permission denied` | `io_open()`, no `read` |
| `viewer_t` | read | allowed | |
| `viewer_t` | `set` | `Operation not permitted` | `io_devctl()`, no `set` |
| `operator_t` | `set 22.0` | allowed | |
| `operator_t` | `set 45` | `Result too large` | the service's range check |
| `viewer_t` with the operator's descriptor | `set` | `Operation not permitted` | `io_devctl()`, checked per message |
| root shell | start its own `thermostatd` | `Operation not permitted` | policy: no `public_channel` |
| root shell | `on -T thermostatd_t` | `Operation not permitted` | policy: no `settypeid:thermostatd_t` |

## Clean up and next steps
Duration: 2:00

Stop QEMU with **Ctrl-A**, then **X**.

You have:

* declared a permission class for your own service and looked it up once with `secpol_get_permission()`;
* checked it per client with `secpol_check_permission(&ctp->info, secpol_type_id(), perm)` in `io_open()`, and on every message in `io_devctl()`;
* started a resource manager with its own type and dropped root, using the `START_P()` and `DROPROOT_P()` macros of `mkqnximage`;
* used `secpolgenerate` for what it is good at (the abilities of a whole system) and written the rules of your own class by hand;
* seen why switching type needs `gain_priv`, and how to remove that path on a production system.

Where to go next:

* Give a viewer access to *some* thermostats only: pass an object type other than your own to `secpol_check_permission()`. See [Customizing permissions using a security policy](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/restrict_permissions_by_object.html).
* Start the roles from SLM instead of a shell, and take `settypeid` away from `user_root_t`.
* Read the [Security policy language](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/secpol_language.html) and [`secpolgenerate`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/s/secpolgenerate.html) reference pages.
* See the same pattern with four permissions, SLM restarts and a signed log in [Battery Passport Vault](https://github.com/AliceMessi/battery-passport-vault).
