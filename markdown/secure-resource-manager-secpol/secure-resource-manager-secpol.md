id: secure-resource-manager-secpol
title: Guard a Device with a Resource Manager and a Security Policy on QNX 8.0
summary: Write a small /dev resource manager that checks every message and names each caller's security type, record a policy with secpolgenerate, and boot a secure-mode QNX 8.0 image where the kernel refuses an untrusted client with EPERM, even when it runs as root.
categories: Security
tags: intermediate
platforms: QEMU, Ubuntu, Windows (WSL)
published: 2026-12-14
featured: false
status: published
authors: Bagus Ardin Prayoga
feedback_link: https://github.com/qnx/codelabs/issues

# Guard a Device with a Resource Manager and a Security Policy on QNX 8.0

## Overview
Duration: 2:00

On QNX, a device driver is a **resource manager**: an ordinary process that owns a path such as `/dev/guard` and answers the messages that `open()`, `read()` or `devctl()` send to it. QNX 8.0 **security policies** (secpol) decide, in the kernel, which process may even connect to that resource manager. In this codelab you build both halves and watch them work together.

You will write `/dev/guard`, a resource manager that holds one value: the speed setpoint of a pretend motor. Four security types meet it:

| Type | Program | Connect to `/dev/guard`? | GET | SET |
| :--- | :--- | :--- | :--- | :--- |
| `guard_t` | `guard`, the resource manager | (it owns the path) | | |
| `operator_t` | `guardctl` | yes, a policy rule allows it | yes | yes |
| `viewer_t` | `guardctl` | yes, a policy rule allows it | yes | no: the **server** answers `EACCES` |
| `intruder_t` | `guardctl` | no rule: the **kernel** answers `EPERM` | | |

Two layers make the decisions:

```text
operator_t, viewer_t or intruder_t calls open("/dev/guard")
   |
   v
kernel: does a "channel connect" rule let the caller's
        type reach guard_t?  no --> open() fails: EPERM
   | yes
   v
guard (type guard_t), for every message:
   1. check it: ctp->size, open mode, reply buffer size
   2. read the caller's type from ctp->info.type_id
   3. decide, reply, write the slog2 audit line
```

### What you'll learn

* Attach a path with `secpol_resmgr_attach()`.
* Read the caller's type from `ctp->info.type_id`, which the kernel fills in for every message, and name it with `secpol_get_type_name()` after `secpol_open(NULL, SECPOL_USE_AS_DEFAULT)`.
* Check every message before acting on it: the bytes that really arrived (`ctp->size`), the mode the file was opened with (`ioflag`), and the size of the caller's reply buffer.
* Write an audit trail with `slog2`.
* Record a policy with `secpolgenerate` on a `--secpol=develop` image, write your own rules with `channel connect`, and build a `--secpol=secure` image with `mkqnximage`.
* See the kernel refuse a client with `EPERM`, even a client that runs as root.

### What you'll need

* A Linux host with QNX SDP 8.0 installed in `~/qnx800`. This codelab was tested on Ubuntu 24.04 under WSL2 on Windows 11, with KVM. The SDP is free for non-commercial use: see [Get a non-commercial QNX license](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/#0).
* The SDP package **Security - Security Policy - Support**. `mkqnximage --secpol` refuses to build without it.
* QEMU for x86_64 (`qemu-system-x86_64`) on the host. If you don't have it yet, see [Install QEMU](https://www.qnx.com/developers/docs/qnxeverywhere/com.qnx.doc.target_images/topic/qsti_qemu/about.html) or the [QEMU on WSL](https://qnx.github.io/codelabs/qsti-qemu-on-wsl/#0) codelab. Access to `/dev/kvm` makes the image boot in seconds.
* `make`, `python3` and an ssh key pair.
* Some C. You don't need to have written a resource manager before.

> aside positive
>
> All the files of this codelab are also in the [AgentFence repository](https://github.com/bagusardin25/AgentFence/tree/main/codelab/sample), with `run_codelab.sh`, a script that runs every step below in one go. The code is released under the MIT License, so you can copy it into your own projects.

## Set up the host
Duration: 3:00

Open a terminal on the host, load the SDP environment and check the tools this codelab uses:

```bash
source ~/qnx800/qnxsdp-env.sh
qcc --version
ls $QNX_TARGET/x86_64/bin/secpolgenerate
ls ~/.ssh/id_ed25519.pub || ssh-keygen -q -t ed25519 -N "" -f ~/.ssh/id_ed25519
python3 --version
```

```
Toolchain:  gcc	Version:  12.2.0
/home/you/qnx800/target/qnx/x86_64/bin/secpolgenerate
/home/you/.ssh/id_ed25519.pub
Python 3.12.3
```

If `secpolgenerate` is missing, install the **Security - Security Policy - Support** package with the QNX Software Center. The ssh public key goes into the image, so that you can log in as root without a password.

Make a folder for the sources. You will create every file of the next steps in it:

```bash
mkdir -p ~/guard-lab
cd ~/guard-lab
```

## Write the resource manager
Duration: 7:00

The client and the server share one header. `/dev/guard` understands two `devctl()` commands, and both use the same message body: the client sends a setpoint, and the server answers with the setpoint and with who it thinks the caller is.

Create `guard.h`:

```c
/*
 * guard.h - the /dev/guard protocol, shared by the server (guard.c) and the
 * client (guardctl.c). QNX 8.0.
 *
 * /dev/guard holds one value: the speed setpoint of a (pretend) motor. Any
 * client the policy lets in may read it; only an operator may change it.
 */
#ifndef GUARD_H
#define GUARD_H

#include <stdint.h>
#include <devctl.h>

#define GUARD_PATH    "/dev/guard"
#define GUARD_MAX_RPM 3000 /* the server refuses a setpoint above this */

/* One message body for both directions. The client fills in .rpm for SET; the
 * server always replies with the setpoint and with who it thinks the caller is. */
typedef struct {
    int32_t  rpm;             /* in (SET) and out: the setpoint */
    int32_t  caller_pid;      /* out: the caller's pid, as the kernel reported it */
    uint32_t caller_type_id;  /* out: the caller's secpol type id (ctp->info.type_id) */
    char     caller_type[32]; /* out: that type's name, from secpol_get_type_name() */
} guard_msg_t;

#define DCMD_GUARD_GET __DIOF(_DCMD_MISC, 0x47, guard_msg_t)  /* server -> client */
#define DCMD_GUARD_SET __DIOTF(_DCMD_MISC, 0x48, guard_msg_t) /* both ways */

#endif
```

Now the server. Create `guard.c`:

```c
/*
 * guard.c - a tiny resource manager that guards one setpoint at /dev/guard.
 * QNX 8.0, built with: qcc -Vgcc_ntox86_64 ... -lsecpol -lslog2
 *
 *   on -T guard_t ./guard [policy-file]
 *
 * Two layers decide what a client may do:
 *   1. The kernel, from the security policy (guard.pol): a process whose type has
 *      no "channel connect" rule to guard_t cannot open /dev/guard at all. Its
 *      messages never reach this process.
 *   2. This server, from the caller's type that the kernel puts in the info of
 *      every message (ctp->info.type_id): any connected type may GET, only
 *      operator_t may SET.
 * Every decision is written to slog2 (slog2info -b guard).
 */
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/neutrino.h>
#include <sys/resmgr.h>
#include <sys/slog2.h>
#include <secpol/secpol.h>

#include "guard.h"

static resmgr_connect_funcs_t connect_funcs;
static resmgr_io_funcs_t io_funcs;
static iofunc_attr_t guard_attr;
static slog2_buffer_t audit_log;
static uint32_t operator_type; /* type id of operator_t, looked up once at start */
static int32_t setpoint_rpm;
static guard_msg_t reply;      /* static: it is sent after guard_devctl() returns */

/* The caller's type name, from the policy file opened in main(). */
static const char *type_name(uint32_t id)
{
    const char *name = secpol_get_type_name(NULL, id);
    return name ? name : "(unnamed)";
}

static void audit(resmgr_context_t *ctp, const char *verdict, const char *cmd, const char *why)
{
    slog2f(audit_log, 0, SLOG2_INFO, "%s %s pid=%d type=%s %s", verdict, cmd,
           (int)ctp->info.pid, type_name(ctp->info.type_id), why);
}

static int guard_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_devctl_default(ctp, msg, ocb);
    if (status != _RESMGR_DEFAULT) return status;

    /* Never trust msg->i.nbytes: ctp->size is the number of bytes that really
     * arrived. First the header, then (for SET) the whole body. */
    if (ctp->size < sizeof msg->i) return EBADMSG;
    const bool is_set = msg->i.dcmd == DCMD_GUARD_SET;
    if (!is_set && msg->i.dcmd != DCMD_GUARD_GET) return ENOSYS;
    const char *cmd = is_set ? "SET" : "GET";

    /* The access mode the client opened the file with: GET needs read, SET write. */
    const iofunc_ocb_t *o = (const iofunc_ocb_t *)ocb;
    if (!(o->ioflag & (is_set ? _IO_FLAG_WR : _IO_FLAG_RD))) {
        audit(ctp, "DENY", cmd, "reason=wrong-open-mode");
        return EBADF;
    }

    int32_t rpm = setpoint_rpm;
    if (is_set) {
        if (ctp->size < sizeof msg->i + sizeof(guard_msg_t)) {
            audit(ctp, "DENY", cmd, "reason=short-message");
            return EBADMSG;
        }
        /* The caller's type, filled in by the kernel: the client cannot forge it. */
        if (ctp->info.type_id != operator_type) {
            audit(ctp, "DENY", cmd, "reason=not-operator_t");
            return EACCES;
        }
        const guard_msg_t *in = _DEVCTL_DATA(msg->i);
        rpm = in->rpm;
        if (rpm < 0 || rpm > GUARD_MAX_RPM) {
            audit(ctp, "DENY", cmd, "reason=out-of-range");
            return EINVAL;
        }
    }

    /* The reply must fit the caller's reply buffer. Check it BEFORE acting: a
     * client must never get an error for a SET that was carried out. */
    if ((size_t)ctp->info.dstmsglen < sizeof msg->o + sizeof reply) {
        audit(ctp, "DENY", cmd, "reason=reply-buffer-too-small");
        return EMSGSIZE;
    }

    char why[48];
    if (is_set) {
        snprintf(why, sizeof why, "rpm=%d->%d", (int)setpoint_rpm, (int)rpm);
        setpoint_rpm = rpm;
    } else {
        snprintf(why, sizeof why, "rpm=%d", (int)rpm);
    }
    audit(ctp, "ALLOW", cmd, why);

    memset(&reply, 0, sizeof reply);
    reply.rpm = setpoint_rpm;
    reply.caller_pid = ctp->info.pid;
    reply.caller_type_id = ctp->info.type_id;
    strlcpy(reply.caller_type, type_name(ctp->info.type_id), sizeof reply.caller_type);
    memset(&msg->o, 0, sizeof msg->o);
    msg->o.nbytes = sizeof reply;
    SETIOV(&ctp->iov[0], &msg->o, sizeof msg->o);
    SETIOV(&ctp->iov[1], &reply, sizeof reply);
    return _RESMGR_NPARTS(2);
}

int main(int argc, char **argv)
{
    const char *policy = argc > 1 ? argv[1] : NULL; /* NULL: /proc/boot/secpol.bin */

    /* No audit trail, no service. */
    slog2_buffer_set_config_t cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.buffer_set_name = "guard";
    cfg.num_buffers = 1;
    cfg.verbosity_level = SLOG2_INFO;
    cfg.buffer_config[0].buffer_name = "audit";
    cfg.buffer_config[0].num_pages = 4;
    if (slog2_register(&cfg, &audit_log, 0) == -1) {
        perror("guard: slog2_register");
        return EXIT_FAILURE;
    }

    /* Open the policy once as the default handle, so that every later
     * secpol_get_type_name(NULL, ...) call can use it. */
    if (secpol_open(policy, SECPOL_USE_AS_DEFAULT) == NULL) {
        fprintf(stderr, "guard: secpol_open(%s): %s\n", policy ? policy : SECPOL_DEFAULT_POLICY_FILE,
                strerror(errno));
        return EXIT_FAILURE;
    }
    operator_type = secpol_get_type_id(NULL, "operator_t");
    if (operator_type == SECPOL_INVALID_TYPE) {
        fprintf(stderr, "guard: the policy has no type operator_t\n");
        return EXIT_FAILURE;
    }

    dispatch_t *dpp = dispatch_create();
    if (dpp == NULL) {
        perror("guard: dispatch_create");
        return EXIT_FAILURE;
    }
    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max = 2;
    rattr.msg_max_size = sizeof(io_devctl_t) + sizeof(guard_msg_t);

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.devctl = guard_devctl;
    iofunc_attr_init(&guard_attr, S_IFCHR | 0666, NULL, NULL);

    /* Like resmgr_attach(), but a mount_point rule in the policy can also set
     * the path's owner, permissions and ACLs. Whether guard_t may attach this
     * path at all is decided by the policy's allow_attach rule. */
    bool perms_set = false;
    if (secpol_resmgr_attach(NULL, dpp, &rattr, GUARD_PATH, _FTYPE_ANY, 0, &connect_funcs,
                             &io_funcs, &guard_attr, &perms_set) == -1) {
        perror("guard: secpol_resmgr_attach");
        return EXIT_FAILURE;
    }
    printf("guard: %s ready, my type is %s, operator_t is type id %u\n", GUARD_PATH,
           type_name(secpol_type_id()), (unsigned)operator_type);
    fflush(stdout);
    slog2f(audit_log, 0, SLOG2_INFO, "START %s operator_t=%u", GUARD_PATH, (unsigned)operator_type);

    resmgr_context_t *ctp = resmgr_context_alloc(dpp);
    if (ctp == NULL) {
        perror("guard: resmgr_context_alloc");
        return EXIT_FAILURE;
    }
    for (;;) {
        if (resmgr_block(ctp) == NULL) {
            if (errno == EINTR) continue;
            perror("guard: resmgr_block");
            return EXIT_FAILURE;
        }
        resmgr_handler(ctp);
    }
}
```

What to notice, from the bottom up:

* **`main()` refuses to run without an audit trail.** `slog2_register()` creates the buffer set `guard` with one buffer, `audit`. If it fails, the server exits instead of serving unaudited.
* **`secpol_open(NULL, SECPOL_USE_AS_DEFAULT)`** opens the image's policy (`/proc/boot/secpol.bin`) once and makes it the default handle. Every later call that passes `NULL` as the handle, such as `secpol_get_type_name(NULL, id)`, uses it instead of opening and closing the file each time.
* **`secpol_get_type_id(NULL, "operator_t")`** turns the name into a number once. Type ids are given out by the policy and change from one policy to the next, so look them up by name and never write the number into your code.
* **`secpol_resmgr_attach()`** works like `resmgr_attach()`. In addition, a `mount_point` rule in the policy can set the owner, permissions and ACLs of the path. Whether `guard_t` may attach `/dev/guard` at all is the policy's decision (`allow_attach`), not the program's.
* **`ctp->info.type_id`** is the security type of the process that sent the message. The kernel fills it in for every message; the client cannot forge it. `guard_devctl()` compares it with `operator_type` before any `SET`.
* **Every check happens before anything changes.** `guard_devctl()` checks, in this order:
  1. that at least a `devctl` header arrived. `ctp->size` is the number of bytes that really arrived, whatever `msg->i.nbytes` claims;
  2. that the file was opened for the access the command needs (`ioflag`): `GET` needs read, `SET` needs write. A file can even be opened with neither;
  3. for `SET`: that the whole body arrived, that the caller is `operator_t`, and that the value is in range;
  4. that the reply fits the caller's reply buffer (`ctp->info.dstmsglen`). If it doesn't, the server refuses **before** it changes the setpoint, so a client never gets an error for a `SET` that was carried out.
* **The reply** is sent from a static buffer with a two-part iov (`_RESMGR_NPARTS(2)`), because the library sends it after `guard_devctl()` returns. That is also why `rattr.nparts_max` is 2.

## Write the client
Duration: 3:00

`guardctl` reads and changes the setpoint. Its `probe` command sends four bad requests on purpose, so you can watch the server's checks refuse them.

Create `guardctl.c`:

```c
/*
 * guardctl.c - a client for /dev/guard (QNX 8.0).
 *
 *   guardctl get           read the setpoint
 *   guardctl set <rpm>     change it (the server allows this for operator_t only)
 *   guardctl probe         send four bad requests on purpose, then read the setpoint
 *
 * Start it with a security type, for example:  on -T viewer_t ./guardctl get
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>

#include "guard.h"

static const char *ename(int e)
{
    switch (e) {
    case EOK:      return "EOK";
    case EPERM:    return "EPERM";
    case ENOENT:   return "ENOENT";
    case EBADF:    return "EBADF";
    case EACCES:   return "EACCES";
    case EINVAL:   return "EINVAL";
    case EBADMSG:  return "EBADMSG";
    case EMSGSIZE: return "EMSGSIZE";
    default:       return "errno";
    }
}

static int open_guard(int mode)
{
    const int fd = open(GUARD_PATH, mode);
    if (fd == -1) printf("open(%s): %s (%s)\n", GUARD_PATH, ename(errno), strerror(errno));
    return fd;
}

static void show(const char *what, const guard_msg_t *m)
{
    printf("%s: setpoint=%d rpm  (server saw pid=%d type=%s id=%u)\n", what, (int)m->rpm,
           (int)m->caller_pid, m->caller_type, (unsigned)m->caller_type_id);
}

/* devctl() returns an errno value itself (EOK on success); it does not set errno. */
static int do_get(void)
{
    const int fd = open_guard(O_RDONLY);
    if (fd == -1) return 1;
    guard_msg_t m;
    memset(&m, 0, sizeof m);
    const int rc = devctl(fd, DCMD_GUARD_GET, &m, sizeof m, NULL);
    close(fd);
    if (rc != EOK) {
        printf("get: refused: %s (%s)\n", ename(rc), strerror(rc));
        return 1;
    }
    show("get", &m);
    return 0;
}

static int do_set(int rpm)
{
    const int fd = open_guard(O_RDWR);
    if (fd == -1) return 1;
    guard_msg_t m;
    memset(&m, 0, sizeof m);
    m.rpm = rpm;
    const int rc = devctl(fd, DCMD_GUARD_SET, &m, sizeof m, NULL);
    close(fd);
    if (rc != EOK) {
        printf("set: refused: %s (%s)\n", ename(rc), strerror(rc));
        return 1;
    }
    show("set", &m);
    return 0;
}

/* DCMD_GUARD_SET sent by hand, so that the message can be wrong on purpose.
 * On QNX a file descriptor is a connection id: MsgSendv() on it reaches the
 * resource manager, exactly as devctl() does. */
static int raw_set(int fd, int32_t rpm, size_t body_bytes, size_t reply_bytes)
{
    io_devctl_t msg;
    guard_msg_t body, back;
    memset(&msg, 0, sizeof msg);
    memset(&body, 0, sizeof body);
    body.rpm = rpm;
    msg.i.type = _IO_DEVCTL;
    msg.i.combine_len = sizeof msg.i;
    msg.i.dcmd = DCMD_GUARD_SET;
    msg.i.nbytes = sizeof body; /* the header always claims a whole body ... */
    iov_t siov[2], riov[2];
    SETIOV(&siov[0], &msg.i, sizeof msg.i);
    SETIOV(&siov[1], &body, body_bytes); /* ... but only body_bytes are sent */
    SETIOV(&riov[0], &msg.o, sizeof msg.o);
    SETIOV(&riov[1], &back, reply_bytes);
    return MsgSendv(fd, siov, 2, riov, 2) == -1 ? errno : EOK;
}

static void report(const char *what, int rc)
{
    printf("probe %-44s -> %s (%s)\n", what, ename(rc), strerror(rc));
}

static int do_probe(void)
{
    guard_msg_t m;
    memset(&m, 0, sizeof m);
    m.rpm = 2000;
    int fd = open_guard(O_RDONLY);
    if (fd == -1) return 1;
    report("1: SET 2000 through a read-only fd", devctl(fd, DCMD_GUARD_SET, &m, sizeof m, NULL));
    close(fd);

    fd = open_guard(O_RDWR);
    if (fd == -1) return 1;
    report("2: SET 2000, header only, no body", raw_set(fd, 2000, 0, sizeof(guard_msg_t)));
    report("3: SET 2000 with a 4-byte reply buffer", raw_set(fd, 2000, sizeof(guard_msg_t), 4));
    report("4: SET 9999 (above GUARD_MAX_RPM)", raw_set(fd, 9999, sizeof(guard_msg_t), sizeof(guard_msg_t)));
    close(fd);
    return do_get();
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "get") == 0) return do_get();
    if (argc == 3 && strcmp(argv[1], "set") == 0) return do_set(atoi(argv[2]));
    if (argc == 2 && strcmp(argv[1], "probe") == 0) return do_probe();
    fprintf(stderr, "usage: guardctl get | set <rpm> | probe\n");
    return 2;
}
```

Two things to know about QNX here:

* `devctl()` returns an errno value itself (`EOK` on success). It does not return -1 and set `errno`.
* A file descriptor is a connection to the resource manager, so `MsgSendv()` on it reaches the server, just as `devctl()` does. `raw_set()` uses this to build a `devctl` message by hand, with a body that is cut short or a reply buffer that is too small.

## Build
Duration: 2:00

Create the `Makefile`. The recipe lines start with a tab:

```makefile
# Build the /dev/guard codelab with the QNX SDP 8.0 toolchain:
#   source ~/qnx800/qnxsdp-env.sh && make
CC     := qcc -Vgcc_ntox86_64
CFLAGS := -std=gnu11 -O2 -Wall -Wextra -D_QNX_SOURCE

all: guard guardctl

guard: guard.c guard.h
	$(CC) $(CFLAGS) -o $@ guard.c -lsecpol -lslog2

guardctl: guardctl.c guard.h
	$(CC) $(CFLAGS) -o $@ guardctl.c

clean:
	rm -f guard guardctl

.PHONY: all clean
```

Build both programs:

```bash
make
```

```
qcc -Vgcc_ntox86_64 -std=gnu11 -O2 -Wall -Wextra -D_QNX_SOURCE -o guard guard.c -lsecpol -lslog2
qcc -Vgcc_ntox86_64 -std=gnu11 -O2 -Wall -Wextra -D_QNX_SOURCE -o guardctl guardctl.c
```

The server links `libsecpol` (the `secpol_*` calls) and `libslog2`. The client needs neither.

## Boot a develop image
Duration: 4:00

`mkqnximage` builds QNX images for virtual machines. Its `--secpol` option picks how security policies are used:

* `no` (the default): no security policy.
* `develop`: `secpolgenerate` runs and **records** what every process does, so that you can turn it into a policy.
* `secure`: the policy given with `--policy` is loaded and enforced.

(There is also `open`, which this codelab doesn't use.) QNX doesn't ship a default policy: you generate one for your system. So the plan is: boot a develop image, run your programs once while `secpolgenerate` watches, then write the rules you really mean and build a secure image.

`mkqnximage` builds an image in the current folder, so give the image a folder of its own:

```bash
mkdir -p ~/guard-vm
cd ~/guard-vm
mkqnximage --type=qemu --arch=x86_64 --secpol=develop --ssh-ident=$HOME/.ssh/id_ed25519.pub
```

It takes a few seconds and ends with:

```
Options with non-default values:

--secpol='develop'

For full list of options, run "mkqnximage --options"
```

`mkqnximage --run` would start the image on a host network bridge, which takes `sudo` to set up. This codelab uses a small script instead. It boots the same kernel, disk, CPUs and RAM with QEMU user-mode networking, forwards the image's ssh port to `127.0.0.1:2240` and trusts exactly the host key that `mkqnximage` generated for the image. Back in `~/guard-lab`, create `vm.sh`:

```bash
#!/usr/bin/env bash
# vm.sh - start, stop and reach the codelab's QNX 8.0 QEMU image without sudo.
#
#   ./vm.sh start             boot the image that mkqnximage built in $GUARD_VM
#   ./vm.sh stop
#   ./vm.sh ssh [command]     ssh to root on the image
#   ./vm.sh push <file>...    copy files to /tmp/guard on the image
#
# mkqnximage --run connects QEMU to a host bridge, which needs sudo to set up.
# This script boots the same kernel, disk, CPUs and RAM with QEMU user-mode
# networking instead, and forwards the image's ssh port to 127.0.0.1:$GUARD_PORT.
set -euo pipefail

VM="${GUARD_VM:-$HOME/guard-vm}"
PORT="${GUARD_PORT:-2240}"
KEY="${GUARD_KEY:-$HOME/.ssh/id_ed25519}"
KNOWN="$VM/known_hosts"
SSH_OPTS=(-i "$KEY" -o BatchMode=yes -o UserKnownHostsFile="$KNOWN"
          -o StrictHostKeyChecking=yes -o ConnectTimeout=5)

vm_ssh() { ssh -p "$PORT" "${SSH_OPTS[@]}" root@127.0.0.1 "$@"; }

case "${1:-}" in
  stop)
    cd "$VM"
    if [ -f output/qemu.pid ]; then kill "$(cat output/qemu.pid)" 2>/dev/null || true; rm -f output/qemu.pid; fi
    echo "stopped"; exit 0 ;;
  ssh)
    shift; vm_ssh "$@"; exit $? ;;
  push)
    shift; vm_ssh "mkdir -p /tmp/guard"
    scp -q -P "$PORT" "${SSH_OPTS[@]}" "$@" root@127.0.0.1:/tmp/guard/; exit $? ;;
  start) cd "$VM" ;;
  *) echo "usage: vm.sh start | stop | ssh [command] | push <file>..."; exit 2 ;;
esac

[ -f output/ifs.bin ] && [ -f output/disk-qemu.vmdk ] || { echo "no image in $VM: run mkqnximage there first"; exit 1; }
if [ -f output/qemu.pid ] && kill -0 "$(cat output/qemu.pid)" 2>/dev/null; then
  echo "already running (pid $(cat output/qemu.pid))"; exit 0
fi

# Trust exactly the host key that mkqnximage generated for this image.
echo "[127.0.0.1]:$PORT $(cut -d' ' -f1,2 local/misc_files/ssh_host_ed25519_key.pub)" > "$KNOWN"

# OPT_CPU, OPT_RAM, OPT_MACADDR: the values mkqnximage recorded for this image.
# shellcheck disable=SC1091
source output/options
CPU=(-cpu max)
[ -w /dev/kvm ] && CPU=(-enable-kvm -cpu host)
rm -f output/qemu.out
setsid nohup qemu-system-x86_64 \
  -smp "${OPT_CPU:-2}" "${CPU[@]}" -m "${OPT_RAM:-1G}" \
  -drive file=output/disk-qemu.vmdk,if=ide,id=drv0 \
  -netdev "user,id=net0,hostfwd=tcp:127.0.0.1:${PORT}-:22" \
  -device "virtio-net-pci,netdev=net0${OPT_MACADDR:+,mac=$OPT_MACADDR}" \
  -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
  -pidfile output/qemu.pid -nographic -kernel output/ifs.bin \
  -serial file:output/qemu.out >/dev/null 2>output/qemu.err </dev/null &

echo "QEMU started; waiting for sshd on 127.0.0.1:$PORT ..."
for _ in $(seq 1 60); do
  if vm_ssh true 2>/dev/null; then echo "VM up: $(vm_ssh uname -a)"; exit 0; fi
  sleep 2
done
echo "sshd did not answer within 120 s; the console says:"; tail -20 output/qemu.out
exit 1
```

Make it executable, boot the image and copy the two programs to `/tmp/guard` on it:

```bash
cd ~/guard-lab
chmod +x vm.sh
./vm.sh start
./vm.sh push guard guardctl
```

```
QEMU started; waiting for sshd on 127.0.0.1:2240 ...
VM up: QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
```

> aside positive
>
> This develop image gets no `--policy`, so that `secpolgenerate` learns everything your programs do. If you give a develop image a policy, the types it declares are held to its rules. In a test for this codelab, `guard_t` declared without `channel_connect:slogger_t` could not register its slog2 buffer: `slog2_register` failed with `Operation not permitted`, and `guard` exited.

> aside negative
>
> If port 2240 is already used on your host, pick another one for every `vm.sh` command, for example `export GUARD_PORT=2250`. `GUARD_VM` changes the image folder (default `~/guard-vm`).

## Run everything once while secpolgenerate watches
Duration: 4:00

Log in to the image:

```bash
./vm.sh ssh
```

On the target, start the server with its type. `on -T TYPE` starts a program with a security type, and `-d` detaches it, so that it keeps running in the background:

```bash
cd /tmp/guard
on -d -T guard_t ./guard > guard.log 2>&1
sleep 1; cat guard.log
ls -l /dev/guard
```

```
guard: /dev/guard ready, my type is guard_t, operator_t is type id 30
crw-rw-rw-  1 root root 0,   1 2026-12-13 20:42 /dev/guard
```

Now use it with each client type:

```bash
on -T operator_t ./guardctl get
on -T operator_t ./guardctl set 1200
on -T viewer_t ./guardctl get
on -T viewer_t ./guardctl set 500
on -T intruder_t ./guardctl get
```

```
get: setpoint=0 rpm  (server saw pid=1073175 type=operator_t id=30)
set: setpoint=1200 rpm  (server saw pid=1114135 type=operator_t id=30)
get: setpoint=1200 rpm  (server saw pid=1155095 type=viewer_t id=31)
set: refused: EACCES (Permission denied)
get: setpoint=1200 rpm  (server saw pid=1237015 type=intruder_t id=32)
```

The server already tells the types apart: it named each caller from `ctp->info.type_id`, and it refused the viewer's `SET`. But look at the last line: **the intruder got in.** On a develop image `secpolgenerate` creates a type the first time a process uses it, lets the process do what it asks, and records it. Development mode records; it does not protect.

Every decision is in the audit trail:

```bash
slog2info -b guard
```

```
Dec 13 20:42:32.573                   guard.954390                audit*     0  START /dev/guard operator_t=30
Dec 13 20:42:33.895                   guard.954390                audit      0  ALLOW GET pid=1073175 type=operator_t rpm=0
Dec 13 20:42:34.000                   guard.954390                audit      0  ALLOW SET pid=1114135 type=operator_t rpm=0->1200
Dec 13 20:42:34.104                   guard.954390                audit      0  ALLOW GET pid=1155095 type=viewer_t rpm=1200
Dec 13 20:42:34.206                   guard.954390                audit      0  DENY SET pid=1196055 type=viewer_t reason=not-operator_t
Dec 13 20:42:34.311                   guard.954390                audit      0  ALLOW GET pid=1237015 type=intruder_t rpm=1200
```

Your pids, times and type ids will differ. Log out with `exit`.

## Read what secpolgenerate recorded
Duration: 4:00

`secpolgenerate` serves what it has seen under `/dev/secpolgenerate`: `policy` is a policy that allows everything that happened since boot, and `errors` lists what failed. Copy both to the host:

```bash
mkdir -p captured
./vm.sh ssh cat /dev/secpolgenerate/policy > captured/policy.txt
./vm.sh ssh cat /dev/secpolgenerate/errors > captured/errors.txt
wc -l captured/policy.txt captured/errors.txt
```

```
  518 captured/policy.txt
    7 captured/errors.txt
  525 total
```

Most of the policy is the rest of the system: `slogger2`, `devb`, `io-sock`, `sshd` and the other services the image starts. Look at the rules for your own four types:

```bash
awk '/^# === Rules for type (guard_t|operator_t|viewer_t|intruder_t) /,/^$/' captured/policy.txt
```

```
# === Rules for type guard_t ============
allow_attach guard_t {
    /dev/guard
};
allow guard_t self:ability {
    pathspace
    prot_exec
    map_fixed
    public_channel
    channel_connect:slogger_t
};

# === Rules for type intruder_t ============
allow intruder_t self:ability {
    prot_exec
    map_fixed
    channel_connect:guard_t
};

# === Rules for type operator_t ============
allow operator_t self:ability {
    prot_exec
    map_fixed
    channel_connect:guard_t
};

# === Rules for type viewer_t ============
allow viewer_t self:ability {
    prot_exec
    map_fixed
    channel_connect:guard_t
};

```

This is what each program needed: `guard_t` attached `/dev/guard` (`pathspace`), created a public channel, loaded its shared libraries (`prot_exec`, `map_fixed`) and connected to `slogger2` for the audit trail. The clients loaded their libraries and connected to `guard_t`. **All three of them**, the intruder too, because that is what happened.

Search for every line that names `guard_t`:

```bash
grep -n 'guard_t' captured/policy.txt
```

```
26:type guard_t;
229:# === Rules for type guard_t ============
230:allow_attach guard_t {
233:allow guard_t self:ability {
245:    channel_connect:guard_t
332:    channel_connect:guard_t
482:    channel_connect:slogger_t,devb_t,pipe_t,guard_t
483:    settypeid:guard_t,operator_t,viewer_t,intruder_t
490:    channel_connect:guard_t
```

Lines 482 and 483 belong to `user_root_t`, the type of your ssh root login on this image. It may start your four types (`settypeid`), which is what `on -T` did. It may also connect to `guard_t`, because your `ls -l /dev/guard` as root looked the device up. Kept as is, this rule would let every root login reach the server directly.

Finally, the error file has nothing about your types; its lines are about the image's own `dumper` service:

```bash
grep -E "guard_t|operator_t|viewer_t|intruder_t" captured/errors.txt || echo "(no errors for our types)"
```

```
(no errors for our types)
```

> aside positive
>
> A recorded policy describes what happened, not what should happen. QNX recommends reviewing it for abilities a process doesn't need. In the next step you write the rules for your own types by hand, and keep only the rest of the system from the recording.

## Write the policy
Duration: 5:00

Create `guard.pol` in `~/guard-lab`:

```
# guard.pol - the codelab's own types and rules (QNX 8.0 security policy language).
# https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/secpol_language.html
# The rules for the rest of the system come from secpolgenerate; make_secure_policy.py
# puts the two together.

type guard_t;     # the /dev/guard resource manager
type operator_t;  # may connect; the server lets it GET and SET
type viewer_t;    # may connect; the server lets it GET only
type intruder_t;  # may run, but may not connect to guard_t

# Only guard_t may put a resource manager at /dev/guard.
allow_attach guard_t /dev/guard;

# Who may connect to a channel of type guard_t. A channel takes the type of the
# process that creates it. There is no rule for intruder_t: the kernel refuses it.
allow operator_t guard_t:channel connect;
allow viewer_t   guard_t:channel connect;

# What each program needs to run, as secpolgenerate saw it on the develop image.
allow guard_t self:ability {
    pathspace                  # attach a path (secpol_resmgr_attach)
    public_channel             # dispatch_create() makes a public channel
    prot_exec map_fixed        # load its shared libraries
    channel_connect:slogger_t  # write the slog2 audit trail
};
allow operator_t self:ability { prot_exec map_fixed };
allow viewer_t   self:ability { prot_exec map_fixed };
allow intruder_t self:ability { prot_exec map_fixed };

# Who starts our programs: an ssh root login, which runs as user_root_t on an
# mkqnximage image (secpolgenerate recorded its settypeid to our four types).
# operator_t and viewer_t may connect to guard_t and user_root_t may not, so the
# switch to them gains an ability. The policy must allow that gain explicitly.
allow user_root_t self:ability { gain_priv:channel_connect };
```

Line by line:

* **`type`** declares a security type by name. `on -T TYPE` starts a process with it.
* **`allow_attach guard_t /dev/guard;`** lets processes of type `guard_t`, and no other type, attach the path `/dev/guard`.
* **`allow operator_t guard_t:channel connect;`** lets a process of type `operator_t` connect to a channel of type `guard_t`. A channel gets the type of the process that creates it, so every channel the server creates has the type `guard_t`. The ability block form `channel_connect:guard_t` means the same; the `channel connect` rule is easier to review. There is **no rule for `intruder_t`**, so the kernel refuses its connection.
* **`allow TYPE self:ability { ... };`** grants the abilities each program needs, the ones the recording showed. Compare with the recording: the intruder keeps `prot_exec` and `map_fixed`, so it can still run, but loses `channel_connect:guard_t`.
* **`gain_priv:channel_connect`** for `user_root_t`. A root login starts `operator_t` and `viewer_t`, and those two types may connect to `guard_t` while `user_root_t` may not. A type change that gains an ability must be allowed explicitly. Without this rule, `secpolcompile` refuses the policy:

```
error: type 'user_root_t' cannot be granted ability 'settypeid:operator_t' as it would gain abilities:
    channel_connect:  range
error: type 'user_root_t' cannot be granted ability 'settypeid:viewer_t' as it would gain abilities:
    channel_connect:  range
```

Without the `nonroot` option, the abilities in a rule are granted only while the process runs as root (effective user id 0). Every program in this codelab runs as root, on purpose: you will see that it is the type, not the user id, that keeps the intruder out.

## Build the secure policy and image
Duration: 4:00

The secure image needs one policy for the whole system: the recorded rules for every other service, plus your own. Create `make_secure_policy.py` to put them together:

```python
#!/usr/bin/env python3
"""Build the policy for a --secpol=secure image.

    python3 make_secure_policy.py guard.pol captured/policy.txt > guard_secure.pol

guard.pol    our own types and rules, written and reviewed by hand
policy.txt   /dev/secpolgenerate/policy from the develop image: everything the
             system did while secpolgenerate watched, our own programs included

secpolgenerate records what happened, not what should happen: on the develop image
the intruder connected to /dev/guard, so the recording allows it. So for the types
that guard.pol declares, guard.pol wins: what secpolgenerate recorded for them is
replaced. And no other type keeps a connection to guard_t (an ls /dev/guard as root
would otherwise let every root login reach the server). Every change is printed on
stderr.
"""
import re
import sys
from pathlib import Path

SERVER = "guard_t"


def main(argv):
    if len(argv) != 3:
        sys.exit(__doc__)
    own = Path(argv[1]).read_text(encoding="utf-8")
    recorded = Path(argv[2]).read_text(encoding="utf-8")
    ours = set(re.findall(r"^\s*type\s+(\w+)\s*;", own, re.M))
    notes = []

    # 1. The recorded declarations and rule sections of our own types go: guard.pol has them.
    def section(m):
        notes.append(f"replaced by {Path(argv[1]).name}: recorded rules for {m.group(1)}")
        return ""
    recorded = re.sub(r"^# === Rules for type (\w+) =+\n.*?(?=^# ===|\Z)",
                      lambda m: section(m) if m.group(1) in ours else m.group(0),
                      recorded, flags=re.M | re.S)
    recorded = re.sub(r"^type\s+(\w+)\s*;\n",
                      lambda m: "" if m.group(1) in ours else m.group(0), recorded, flags=re.M)

    # 2. No other type may connect to the server.
    def block(m):
        body = m.group(2)
        def line(lm):
            targets = lm.group(2).split(",")
            if SERVER in targets:
                notes.append(f"dropped: {m.group(1)} -> {SERVER} (channel_connect)")
                targets.remove(SERVER)
            return f"{lm.group(1)}channel_connect:{','.join(targets)}" if targets else ""
        body = re.sub(r"^(\s*)channel_connect:([\w,]+)", line, body, flags=re.M)
        return f"allow {m.group(1)} self:ability {{{body}}};"
    recorded = re.sub(r"allow\s+(\w+)\s+self:ability\s*\{(.*?)\};", block, recorded, flags=re.S)

    # A type must be declared before a rule names it, and the rules on each side name
    # types of the other side, so all of our type declarations go first.
    decl = re.compile(r"^\s*type\s+\w+\s*;.*\n", re.M)
    sys.stdout.write("\n".join([
        f"# GENERATED by make_secure_policy.py from {Path(argv[2]).name} and {Path(argv[1]).name}.",
        "# Do not edit: change guard.pol, or record again on a develop image.",
        "",
        f"# ---- {Path(argv[1]).name}: our own types ----",
        "".join(decl.findall(own)).rstrip(),
        "",
        "# ---- recorded by secpolgenerate: the rest of the system ----",
        recorded.rstrip(),
        "",
        f"# ---- {Path(argv[1]).name}: our own rules ----",
        decl.sub("", own).rstrip(),
        "",
    ]))
    for n in notes:
        print(n, file=sys.stderr)


if __name__ == "__main__":
    main(sys.argv)
```

It does three things, and prints each change:

1. It removes what `secpolgenerate` recorded for the types that `guard.pol` declares, so that your rules replace the recording.
2. It removes `guard_t` from every other type's `channel_connect` list. That drops `user_root_t`'s connection.
3. It writes your type declarations first. A type must be declared before a rule names it, and each half names types of the other (`settypeid:guard_t` in the recorded half, `channel_connect:slogger_t` in yours). Otherwise `secpolcompile` stops with `error: undefined type 'guard_t' for range for ability 'settypeid'`.

Build the policy and check that it compiles:

```bash
python3 make_secure_policy.py guard.pol captured/policy.txt > guard_secure.pol
secpolcompile -o /tmp/guard_secure.bin guard_secure.pol && echo "secpolcompile: ok"
grep -n 'guard_t' guard_secure.pol
```

```
replaced by guard.pol: recorded rules for guard_t
replaced by guard.pol: recorded rules for intruder_t
replaced by guard.pol: recorded rules for operator_t
replaced by guard.pol: recorded rules for viewer_t
dropped: user_root_t -> guard_t (channel_connect)
secpolcompile: ok
6:type guard_t;     # the /dev/guard resource manager
9:type intruder_t;  # may run, but may not connect to guard_t
464:    settypeid:guard_t,operator_t,viewer_t,intruder_t
500:# Only guard_t may put a resource manager at /dev/guard.
501:allow_attach guard_t /dev/guard;
503:# Who may connect to a channel of type guard_t. A channel takes the type of the
505:allow operator_t guard_t:channel connect;
506:allow viewer_t   guard_t:channel connect;
509:allow guard_t self:ability {
521:# operator_t and viewer_t may connect to guard_t and user_root_t may not, so the
```

The only connections to `guard_t` left are the two you wrote. Now rebuild the image in its folder, in secure mode with this policy. `mkqnximage` rebuilds the image because the options changed:

```bash
./vm.sh stop
cd ~/guard-vm
mkqnximage --type=qemu --arch=x86_64 --secpol=secure --policy=$HOME/guard-lab/guard_secure.pol --ssh-ident=$HOME/.ssh/id_ed25519.pub
```

```
Options with non-default values:

--policy='/home/you/guard-lab/guard_secure.pol'
--secpol='secure'

For full list of options, run "mkqnximage --options"
```

The new image has a new disk, so boot it and copy the programs again:

```bash
cd ~/guard-lab
./vm.sh start
./vm.sh push guard guardctl
```

```
QEMU started; waiting for sshd on 127.0.0.1:2240 ...
VM up: QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
```

## Watch the kernel refuse
Duration: 4:00

Log in again with `./vm.sh ssh`. First, check which policy is loaded, and try to push it again:

```bash
secpol -Q
secpolpush /proc/boot/secpol.bin
```

```
policy id:a074a7e1 (immutable)
secpolpush: failed to push policy: Operation not permitted
secpolpush: failed to push policy
```

Your id will differ. *Immutable* means that no process, root included, can replace the policy while the system runs: to change it, you rebuild the image. Start the server and run the same clients as before:

```bash
cd /tmp/guard
on -d -T guard_t ./guard > guard.log 2>&1
sleep 1; cat guard.log
on -T operator_t ./guardctl set 1200
on -T viewer_t ./guardctl get
on -T viewer_t ./guardctl set 500
on -T intruder_t ./guardctl get
```

```
guard: /dev/guard ready, my type is guard_t, operator_t is type id 2
set: setpoint=1200 rpm  (server saw pid=983062 type=operator_t id=2)
get: setpoint=1200 rpm  (server saw pid=1024022 type=viewer_t id=3)
set: refused: EACCES (Permission denied)
open(/dev/guard): EPERM (Operation not permitted)
```

The operator and the viewer behave as before. The intruder now fails in `open()` with `EPERM`: its type has no rule to connect to `guard_t`, so the kernel refuses the connection, and the server never receives a single message from it.

Try the same as plain root, without a type. Your login runs as `user_root_t`:

```bash
id; ./guardctl get
ls -l /dev/guard
```

```
uid=0(root) gid=0(root) groups=0(root)
open(/dev/guard): EPERM (Operation not permitted)
ls: /dev/guard: Operation not permitted
```

User id 0 doesn't help: the policy decides by type. Even `ls` can't look the device up, because that too is a message to the server.

The type ids are numbers from this policy (on the develop image `operator_t` was 30):

```bash
for t in guard_t operator_t viewer_t intruder_t user_root_t; do echo "$t $(secpol -t $t)"; done
```

```
guard_t 1
operator_t 2
viewer_t 3
intruder_t 4
user_root_t 32
```

## Probe the server's message checks
Duration: 2:00

The kernel lets the operator in. Everything after that is up to the server: a client of the right type can still send a bad message. Send four, as `operator_t`:

```bash
on -T operator_t ./guardctl probe
```

```
probe 1: SET 2000 through a read-only fd           -> EBADF (Bad file descriptor)
probe 2: SET 2000, header only, no body            -> EBADMSG (Bad message)
probe 3: SET 2000 with a 4-byte reply buffer       -> EMSGSIZE (Message too long)
probe 4: SET 9999 (above GUARD_MAX_RPM)            -> EINVAL (Invalid argument)
get: setpoint=1200 rpm  (server saw pid=1298454 type=operator_t id=2)
```

1. The file was opened read-only, and `SET` needs write access (`ioflag`).
2. The header claims a whole body but none arrived (`ctp->size`).
3. The reply would not fit the caller's reply buffer (`ctp->info.dstmsglen`). Look at the last line: the setpoint is still 1200, because the server checks the reply buffer **before** it changes anything.
4. The value is out of range.

The audit trail has every decision of this boot:

```bash
slog2info -b guard
```

```
Dec 13 20:42:47.894                   guard.901141                audit*     0  START /dev/guard operator_t=2
Dec 13 20:42:49.111                   guard.901141                audit      0  ALLOW SET pid=983062 type=operator_t rpm=0->1200
Dec 13 20:42:49.215                   guard.901141                audit      0  ALLOW GET pid=1024022 type=viewer_t rpm=1200
Dec 13 20:42:49.320                   guard.901141                audit      0  DENY SET pid=1064982 type=viewer_t reason=not-operator_t
Dec 13 20:42:49.889                   guard.901141                audit      0  DENY SET pid=1298454 type=operator_t reason=wrong-open-mode
Dec 13 20:42:49.889                   guard.901141                audit      0  DENY SET pid=1298454 type=operator_t reason=short-message
Dec 13 20:42:49.889                   guard.901141                audit      0  DENY SET pid=1298454 type=operator_t reason=reply-buffer-too-small
Dec 13 20:42:49.889                   guard.901141                audit      0  DENY SET pid=1298454 type=operator_t reason=out-of-range
Dec 13 20:42:49.889                   guard.901141                audit      0  ALLOW GET pid=1298454 type=operator_t rpm=1200
```

There is no line for the intruder or for your root login. The kernel refused them before any message was sent, so the server had nothing to log: the kernel's decision is not in your audit trail.

## Clean up and go further
Duration: 1:00

Log out with `exit` and stop the image:

```bash
./vm.sh stop
```

```
stopped
```

### What you did

* You wrote a resource manager that attaches its path with `secpol_resmgr_attach()`, names every caller's type from `ctp->info.type_id`, checks each message before acting, and audits each decision with `slog2`.
* You recorded a policy on a develop image, saw that it allowed the intruder, and wrote your own rules with `channel connect`.
* You built a secure image where the kernel refuses the intruder, and plain root, with `EPERM`.

### Things to know

* **Develop mode protects nothing.** The intruder got in, and the recording allowed it. Never ship a recorded policy without reviewing it.
* **Where the type comes from.** On the image used to test this codelab, `iofunc_client_info_ext()` with `_NTO_CLIENTINFO_GETTYPEID` did not report the caller's type (the `_NTO_CI_TYPE_ID` flag stayed clear) and `ConnectClientInfoExtraArgs()` returned type 0. `ctp->info.type_id` had the right type for every message.
* **The programs run as root.** The policy holds them to their types. To run them under their own user ids as well, add `nonroot` to their ability rules and start them with `on -u UID:GID -T TYPE`.
* **The image is a development image**: it allows root logins over ssh with your key.

### Go further

* Set the owner and permissions of `/dev/guard` from the policy with a `mount_point` rule; the recording lists the candidates at its end (`# mount_point ... /dev/guard;`).
* [AgentFence QNX](https://github.com/bagusardin25/AgentFence) uses the same pattern to keep an AI agent away from motor and valve drivers: four types, two resource managers, and a policy built the same way.

### Learn more

* [Security policy language](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/secpol_language.html)
* [Implementing security policies](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/using_security_policies.html)
* [The error file](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/debugging.html)
* [The libsecpol API (secpol.h)](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/libsecpol_api.html)
* [mkqnximage](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/m/mkqnximage.html)
