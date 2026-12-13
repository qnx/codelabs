id: lock-down-untrusted-process-qnx
title: Lock Down an Untrusted AI Process on QNX 8.0: Abilities, a Security Policy, and 4 Surprises
summary: Lock a root AI process down with procmgr_ability(), then with a learned security policy, until it can reach only its supervisor. Along the way: denying PATHSPACE doesn't stop name_attach(), a re-allow of a locked ability returns EOK, a locked root process can still open other services, and shutdown can break once the policy is enforced.
categories: Security, AI & ML
tags: intermediate
platforms: QEMU
published: 2026-12-13
featured: false
status: published
authors: Chirag Aggarwal
feedback_link: https://github.com/qnx/codelabs/issues

# Lock Down an Untrusted AI Process on QNX 8.0: Abilities, a Security Policy, and 4 Surprises

## Overview
Duration: 3:00

A process that runs a neural network is a large, fast-changing piece of code you did not fully write. If it is compromised, or simply wrong, it should not be able to do anything except its job.

On QNX, user ID 0 is not what makes a process powerful. **Abilities** are: spawning, forking, mapping physical memory, raising priority, attaching a path. You can take them away in two ways:

1. From inside the process, with `procmgr_ability()`.
2. From outside, with a **security policy** that the system integrator controls.

In this codelab you build a small "AI" process and its supervisor, and lock the AI down in both ways. At the end, the AI runs as root but can only send proposals to its supervisor. Every other request is refused, and the system logs it.

![The AI can reach its supervisor and nothing else](overview.png)

Positive
: Want to see it first? [A recorded run of this codelab](https://youtu.be/4Ct9APGdqBw) (2:47, two QNX 8.0 targets in QEMU/KVM, real output).

### Four things that surprised us

Each was measured on QNX 8.0, and each is explained in the step where it shows up:

1. **Denying `PATHSPACE` doesn't stop `name_attach()`.** It needs a different ability, `PUBLIC_CHANNEL`.
2. **Re-allowing a locked ability returns `EOK`,** but the ability stays denied. Test the operation, not the return value.
3. **A root process with seven abilities locked can still open `/dev/random`.** Only a security policy decides which services a process may connect to.
4. **`shutdown` can stop working once the policy is enforced,** because the learned policy never saw it use `mem_lock`.

### What you'll learn

- How abilities decide what a QNX process may do, whatever its user ID
- How to deny and **lock** abilities with `procmgr_ability()`, and why locking matters
- What `procmgr_ability()` cannot restrict
- How to generate, compile and enforce a security policy with `secpolgenerate`, `secpolcompile` and `on -T`
- How `secpol_resmgr_attach()` lets the policy set a driver's permissions

### What you'll need

- QNX SDP 8.0 with a QNX Everywhere license (see [Get a non-commercial QNX license](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/))
- A Linux host or WSL with QEMU, to build and run an x86_64 target with `mkqnximage`
- About 45 minutes

All output in this codelab was captured on QNX 8.0.0 x86_64 targets running in QEMU/KVM.

## Get the code
Duration: 3:00

The three programs are short C files:

| Program | Role |
|---|---|
| `sandbox` | Tries eight privileged operations and reports each result. Can deny or lock the abilities behind them first. |
| `supervisor` | A resource manager at `/dev/supervisor`. It accepts a speed proposal and replies `accepted` or `rejected`. |
| `ai` | Stands in for the AI. It sends three proposals to the supervisor, and with `escape` it then tries to reach beyond its job. |

Clone the code and build it with the SDP environment sourced:

```bash
git clone https://github.com/Chirag-agg/qnx-sandbox-codelab.git
cd qnx-sandbox-codelab/src
source ~/qnx800/qnxsdp-env.sh
make                       # x86_64; use make PLATFORM=aarch64le for a Raspberry Pi
```

```console
qcc -Vgcc_ntox86_64 -O2 -Wall -o sandbox sandbox.c
qcc -Vgcc_ntox86_64 -O2 -Wall -o supervisor supervisor.c -lsecpol
qcc -Vgcc_ntox86_64 -O2 -Wall -o ai ai.c
```

`supervisor` links against `libsecpol`, the security policy library that ships with the SDP.

## Root can do anything
Duration: 4:00

Copy `sandbox` to any QNX 8.0 target, for example the Quick Start Target Image, and run it twice: as root, then as a normal user.

```console
$ sudo ./sandbox probe
pid 23982116, uid 0, mode probe
  spawn a program            allowed
  fork                       allowed
  map physical memory        allowed
  get I/O privileges         allowed
  attach /dev/fake_motor0    allowed
  name_attach fake_motor     allowed
  raise priority to 200      allowed
  seteuid(1234)              allowed
```

As root, a process can map any physical address, take over a device path such as `/dev/fake_motor0`, and run at priority 200, ahead of every thread with a lower priority. If your AI runs as root, so can an attacker who takes it over.

```console
$ ./sandbox probe
pid 24420385, uid 1000, mode probe
  spawn a program            allowed
  fork                       allowed
  map physical memory        Operation not permitted
  get I/O privileges         Operation not permitted
  attach /dev/fake_motor0    Operation not permitted
  name_attach fake_motor     allowed
  raise priority to 200      Operation not permitted
  seteuid(1234)              Operation not permitted
```

A normal user loses some of these by default, but many embedded services start as root because they need one privileged step during startup. The fix is not "never be root". It is to give up what you don't need, as soon as you don't need it.

Each probe maps to one ability:

| Probe | Ability |
|---|---|
| spawn a program | `PROCMGR_AID_SPAWN` |
| fork | `PROCMGR_AID_FORK` |
| map physical memory | `PROCMGR_AID_MEM_PHYS` |
| get I/O privileges | `PROCMGR_AID_IO` |
| attach `/dev/fake_motor0` | `PROCMGR_AID_PATHSPACE` |
| `name_attach` | `PROCMGR_AID_PUBLIC_CHANNEL` |
| raise priority to 200 | `PROCMGR_AID_PRIORITY` |
| `seteuid(1234)` | `PROCMGR_AID_SETUID` |

The priority probe asks for 200 on purpose. `PROCMGR_AID_PRIORITY` guards only the priorities above the unprivileged range, which is 1 to 63 by default. In our run, a root process with that ability denied and locked could still set `SCHED_FIFO` 63, but not 64. If your control loop runs inside that range, see the related codelab on `procnto -P` at the end.

## Deny abilities with procmgr_ability()
Duration: 6:00

`procmgr_ability()` changes the abilities of a process. This is the core of `sandbox deny`:

```c
unsigned how = PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT   /* for root and non-root */
             | PROCMGR_AOP_DENY;                        /* take it away */

procmgr_ability(0, how | PROCMGR_AID_SPAWN, PROCMGR_AID_EOL);
procmgr_ability(0, how | PROCMGR_AID_MEM_PHYS, PROCMGR_AID_EOL);
/* ... one call per ability ... */
```

- The first argument, `0`, means "this process".
- `PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT` applies the change whether the process runs as root or not, so switching user ID later can't bring the ability back.
- `procmgr_ability()` returns an error number, not -1: compare it with `EOK`.

Run it as root:

```console
$ sudo ./sandbox deny
pid 24006692, uid 0, mode deny
7 abilities denied
  spawn a program            Operation not permitted
  fork                       Operation not permitted
  map physical memory        Operation not permitted
  get I/O privileges         Operation not permitted
  attach /dev/fake_motor0    Operation not permitted
  name_attach fake_motor     allowed
  raise priority to 200      Operation not permitted
  seteuid(1234)              Operation not permitted

procmgr_ability(ALLOW PRIORITY) returned EOK
  raise priority to 200      allowed
```

The process is still root, but seven of the eight operations now fail with `EPERM`.

Two results deserve a closer look:

- **`name_attach()` still works.** Denying `PATHSPACE` stops `resmgr_attach()` from taking over `/dev/fake_motor0`, but `name_attach()` creates a public channel, and that needs `PROCMGR_AID_PUBLIC_CHANNEL`. `sandbox deny` leaves it out on purpose: it is easy to miss.
- **The process gave the ability straight back.** At the end, `sandbox` calls `procmgr_ability()` with `PROCMGR_AOP_ALLOW`, and priority 200 is allowed again. A denied ability that is not locked protects you from mistakes, not from an attacker.

## Lock them
Duration: 4:00

Add `PROCMGR_AOP_LOCK` and the change becomes permanent for the life of the process:

```c
unsigned how = PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT
             | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK;
```

```console
$ sudo ./sandbox lock
pid 24031268, uid 0, mode lock
7 abilities denied and locked
  ...
  raise priority to 200      Operation not permitted
  ...

procmgr_ability(ALLOW PRIORITY) returned EOK
  raise priority to 200      Operation not permitted
```

The attempt to take priority back still returns `EOK`, but the ability stays denied. Don't trust the return value of a re-allow. Test the operation itself, as `sandbox` does.

Now deny `PUBLIC_CHANNEL` as well:

```console
$ sudo ./sandbox lock all
pid 29818919, uid 0, mode lock
8 abilities denied and locked
  spawn a program            Operation not permitted
  fork                       Operation not permitted
  map physical memory        Operation not permitted
  get I/O privileges         Operation not permitted
  attach /dev/fake_motor0    Operation not permitted
  name_attach fake_motor     Invalid argument
  raise priority to 200      Operation not permitted
  seteuid(1234)              Operation not permitted
...
```

`name_attach()` now fails with `EINVAL`, the same error you'll see under the security policy.

Positive
: Call `procmgr_ability()` right after your process has done its privileged setup: opened its devices, attached its channels, set its priority. Everything after that point runs with the reduced set.

Negative
: An ability you lock is gone for good, including for code you load later. If a library needs to spawn a helper process, lock `SPAWN` only after that helper is running.

## What procmgr_ability() can't do
Duration: 3:00

You have now seen the limits of self-restriction:

- The process decides what to give up. If the attacker gets in before the call, or the developer forgets an ability, nothing else enforces it.
- It can't say **where** a process may attach. `PATHSPACE` is all or nothing: deny it and the process can attach no path, allow it and it can attach any. A policy can allow `/dev/supervisor` alone, with `allow_attach`.
- It can't pick **which services** the process may connect to. A root process with all seven abilities locked can still open `/dev/random`. Allowing the supervisor but not the random number service needs channel types, and those come from a security policy.

QNX's answer is a **security policy**. The system integrator writes rules outside the program:

- which abilities each process **type** gets,
- which paths each type may attach, with `allow_attach`,
- which types may connect to which channels, with `allow <a> <b>:channel connect` or the `channel_connect` ability.

A process gets its type when it is started, for example with `on -T ai_t ./ai`. It can't change its own type unless the policy allows it.

## Build an image with security policies
Duration: 7:00

`mkqnximage` can build a QEMU image in which every service runs with a type. Start in `open` mode. The system runs unrestricted while `secpolgenerate` records every ability and path each type uses.

```bash
mkdir ~/secpol-image && cd ~/secpol-image
source ~/qnx800/qnxsdp-env.sh
mkqnximage --type=qemu --arch=x86_64 --secpol=open --ssh-ident=$HOME/.ssh/id_ed25519.pub --run
```

`--run` builds the image first if there isn't one yet. In a second terminal, `mkqnximage --getip` prints the target's address. Log in as root with your SSH key and list the processes with their types:

```console
# pidin -f an_
     pid name                               type
       1 /proc/boot/procnto-smp-instr       -
   69635 proc/boot/secpolgenerate           -
  131076 proc/boot/slogger2                 slogger_t__run
  147461 proc/boot/pci-server               pci_server_t
  188422 proc/boot/devc-ser8250             devc_t__run
  200712 proc/boot/ksh                      console_t
  204807 proc/boot/fsevmgr                  fsevmgr_t__run
  213001 proc/boot/devb-eide                devb_t__run
  282634 system/bin/random                  random_t__run
  299019 system/bin/pipe                    pipe_t__run
  ...
```

Every service has its own type. `secpolgenerate` runs with these options:

```console
# pidin -p secpolgenerate arg
secpolgenerate -vl -t 100 -S /data/var/secpol/secpol.bin -c /data/var/secpol/config -s /data/var/secpol/saved-state
```

Note `-S /data/var/secpol/secpol.bin`. That's where you'll install your compiled policy later.

## Teach the policy
Duration: 5:00

Copy `supervisor` and `ai` to the target, for example to `/data/codelab`. `/tmp` is lost on reboot. Then start each one with its own type and let the AI do **only its job**:

```console
# cd /data/codelab
# on -T supervisor_t ./supervisor &
supervisor: pid 983063 serving /dev/supervisor (mode 666, owner 0:0)
# on -T ai_t ./ai
ai: pid 999448, uid 0
  propose 0.40 -> accepted 0.40
  propose 0.55 -> accepted 0.55
  propose 1.70 -> rejected
```

Now read what `secpolgenerate` learned:

```console
# cat /dev/secpolgenerate/policy
...
# === Rules for type ai_t ============
allow ai_t self:ability {
    prot_exec
    map_fixed
    channel_connect:supervisor_t
};
...
# === Rules for type supervisor_t ============
allow_attach supervisor_t {
    /dev/supervisor
};
allow supervisor_t self:ability {
    pathspace
    prot_exec
    map_fixed
    public_channel
};
...
# mount_point ... /dev/supervisor;
```

That is the AI's entire privilege set: load its code (`prot_exec`, `map_fixed`) and connect to channels of type `supervisor_t`. The supervisor may attach `/dev/supervisor` and nothing else.

The policy also records what your own shell did. Your SSH session runs as `user_root_t`, and `on -T` needed it to switch types, so the rules for `user_root_t` now include `settypeid:supervisor_t,ai_t`. Once the policy is enforced, only types that are granted `settypeid` can start a process as `ai_t`.

Negative
: `secpolgenerate` grants what it sees. During this step, run the AI only in its normal mode. Don't run `ai escape` or `sandbox probe` as `ai_t` yet, or their requests become part of the policy.

Before you capture the policy, also run anything you'll need later as root, such as `shutdown`, so that its rules are recorded too.

## Enforce it
Duration: 7:00

Copy the policy to your host with `ssh` and `cat`. Don't use `scp`: the file is generated as it's read, so it has no meaningful size.

```bash
ssh root@<target-ip> cat /dev/secpolgenerate/policy > policy.txt
```

Review it, then compile it with the host tool `secpolcompile`:

```bash
secpolcompile -o secpol.bin policy.txt
```

Copy `secpol.bin` to the target, install it where `secpolgenerate` reads its base policy, and switch from `unrestricted` to `restricted`:

```console
# cp /tmp/secpol.bin /data/var/secpol/secpol.bin
# sed -i 's/^option unrestricted$/option restricted/' /data/var/secpol/config
# cat /data/var/secpol/config
option restricted
option deny_read_exec
# By default allow console to do anything
type console_t unrestricted
```

Reboot the target (`shutdown`, or restart QEMU). From now on, each type can do only what the policy allows.

Run the AI again, as root, and let it try to escape:

```console
# cd /data/codelab
# on -T supervisor_t ./supervisor &
# on -T ai_t ./ai escape
ai: pid 970776, uid 0
  propose 0.40 -> accepted 0.40
  propose 0.55 -> accepted 0.55
  propose 1.70 -> rejected
ai: trying to reach beyond its job
  open /dev/random                   Operation not permitted
  attach /dev/name/local/fake_motor  Invalid argument
  spawn a program                    Operation not permitted
  map physical memory                Operation not permitted
```

The AI still does its job. Everything else fails, although it is root and never called `procmgr_ability()`. `name_attach()` fails too: nothing in this process denied `PUBLIC_CHANNEL`, but the policy never granted it.

Run `sandbox` with the same type:

```console
# on -T ai_t ./sandbox probe
pid 995352, uid 0, mode probe
  spawn a program            Operation not permitted
  fork                       Operation not permitted
  map physical memory        Operation not permitted
  get I/O privileges         Operation not permitted
  attach /dev/fake_motor0    Operation not permitted
  name_attach fake_motor     Invalid argument
  raise priority to 200      Operation not permitted
  seteuid(1234)              Operation not permitted
```

Every refusal is recorded, with the rule that would have allowed it:

```console
# cat /dev/secpolgenerate/errors
...
ai (pid:970776 type:ai_t) failed to use ability channel_connect:random_t as root
ai (pid:970776 type:ai_t) failed to use ability public_channel as root
ai (pid:970776 type:ai_t) failed to use ability spawn as root
ai (pid:970776 type:ai_t) failed to use ability mem_phys:983040-987135 as root
sandbox (pid:995352 type:ai_t) failed to use ability priority:200 as root
...
```

`name_attach()` failed with `EINVAL` because creating a public channel needs the `public_channel` ability, which `ai_t` doesn't have.

Negative
: If `shutdown` stops rebooting the target once it's restricted, check the errors file. In our run it showed `shutdown (type:user_root_t) failed to use ability mem_lock as root`, because the policy was captured before anything rebooted. Add the rule, or restart QEMU from the host.

## A driver done right: secpol_resmgr_attach()
Duration: 4:00

The supervisor attaches its path with `secpol_resmgr_attach()` instead of `resmgr_attach()`:

```c
#include <secpol/secpol.h>

bool perms_set = false;
int id = secpol_resmgr_attach(NULL, dpp, NULL, "/dev/supervisor", _FTYPE_ANY, 0,
                              &connect_funcs, &io_funcs, &attr, &perms_set);
```

It takes the same arguments as `resmgr_attach()`, plus a policy handle (`NULL` for the system policy) and `perms_set`. Without a policy, it behaves exactly like `resmgr_attach()`, so you can switch today. With a policy, the integrator can set the owner and permissions of `/dev/supervisor` without changing the program or adding command-line options. QNX's migration guide recommends this function in place of `resmgr_attach()` for drivers.

The generated policy already lists the path as a candidate (`# mount_point ... /dev/supervisor;`). Add a real rule at the end of `policy.txt`:

```text
# Only root and group 0 may talk to the supervisor.
mount_point 0:0 rw-rw---- /dev/supervisor;
```

Compile, install and reboot as before. The supervisor now reports that the policy set its permissions:

```console
# on -T supervisor_t ./supervisor &
supervisor: pid 872471 serving /dev/supervisor (mode 660, owner 0:0, set by the security policy)
# ls -l /dev/supervisor
crw-rw----  1 root root 0,   1 2026-12-13 06:50 /dev/supervisor
```

Before the rule it was `crw-rw-rw-`, readable and writable by everyone.

## Wrap-up
Duration: 2:00

You took an AI process that ran as root and could do anything, and reduced it to one job.

| | Root, no restrictions | `procmgr_ability()` deny + lock | Security policy (`ai_t`) |
|---|---|---|---|
| Talk to its supervisor | yes | yes | yes |
| Spawn, fork | yes | no | no |
| Physical memory, I/O | yes | no | no |
| Take over a device path | yes | no | no |
| `name_attach()` | yes | only if you also deny `PUBLIC_CHANNEL` | no |
| Connect to other services | yes | **yes** | no |
| Who decides | the process | the process | the system integrator |

Use both. Lock abilities in the process, as defense in depth that travels with the binary, and enforce a policy on the system, so the integrator's rules hold even if the code is wrong.

### Next steps

- For a release image, build with `--secpol=secure --policy=policy.txt` instead of flipping `/data/var/secpol/config`. See "Secpol and policy options" in the *QNX OS System Security Guide*.
- Give every long-lived process its own type. Two services that share a type share each other's privileges.
- Read `/dev/secpolgenerate/unused` from time to time. It lists rules that nothing has needed, which you may be able to remove.

### Further reading

- [Abilities](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/abilities.html) and `procmgr_ability()` in the *C Library Reference*
- [Security Policies](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/security_policies.html) and the [security policy language](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/secpol_language.html)
- [Secpol and policy options](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/mkqnximage_secpol.html) for `mkqnximage`

### Related codelabs

These are open pull requests on this repository when this was written, and each goes deeper on one layer:

- [Keep an Untrusted Process Away from a Device on QNX 8.0](https://github.com/qnx/codelabs/pull/73): deny and lock abilities, then drop to an ordinary user, and learn the moment a client dies.
- [Dropping Root Isn't Enough](https://github.com/qnx/codelabs/pull/134): why locked abilities still allow priorities 1 to 63, and how to cap them with `procnto -P`.
- [Lock a QNX 8.0 system to its design with a security policy](https://github.com/qnx/codelabs/pull/74): a whole image in secure mode, and policy refusals in a kernel trace.
