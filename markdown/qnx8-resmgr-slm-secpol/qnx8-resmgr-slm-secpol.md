id: qnx8-resmgr-slm-secpol
title: Lock Down a Resource Manager with SLM and a Security Policy on QNX 8.0
summary: Write a small resource manager, run it under SLM as unprivileged users, then record, edit and enforce a QNX security policy so each process can do only what it needs.
categories: Security
tags: intermediate
platforms: QEMU, Raspberry Pi 4
published: 2026-12-08
featured: false
status: published
authors: Helen Kwok
feedback_link: https://github.com/qnx/codelabs/issues

# Lock Down a Resource Manager with SLM and a Security Policy on QNX 8.0

## Overview
Duration: 3:00

You will build a small QNX resource manager that serves one value, `/dev/demo/setpoint`, and then lock it down in three layers:

1. **File permissions.** Only `root` and group `1000` may write the setpoint. Everyone may read it.
2. **SLM (System Launch and Monitor).** The resource manager runs as user `1000`, a reader runs as user `1001`, and SLM restarts either one if it dies.
3. **A QNX security policy (`secpol`).** Each process gets its own security type. The kernel then refuses anything the type was not granted: the resource manager cannot open a network socket, and no other type can register a path under `/dev/demo`.

You record the policy instead of writing it by hand. `secpolgenerate` watches the system while your programs run, and you edit what it wrote.

### What you'll need

- QNX SDP 8.0 with a [QNX Everywhere (non-commercial) licence](https://www.qnx.com/products/everywhere/), on a Linux or Windows host. Install the **Security - Security Policy - Support** package from QNX Software Center; `mkqnximage --secpol` needs it.
- QEMU on Linux, or on Windows through WSL (see the [QSTI on QEMU with WSL codelab](https://qnx.github.io/codelabs/qsti-qemu-on-wsl/) for installing QEMU).
- About 70 minutes. Most of it is building images and waiting for QEMU to boot.

### What you'll learn

- How a resource manager checks permissions with `iofunc_write_verify()` and finds out who wrote with `iofunc_client_info_ext()`.
- How to run components under SLM with their own user, abilities and security type.
- How to record a security policy with `secpolgenerate`, edit it, and build it into the boot image.
- How to check with `on -T` that the kernel enforces it.

### How this codelab was tested

Every command and every output shown here comes from a run on a fresh `mkqnximage` QEMU x86_64 image (QNX SDP 8.0, build `QNXOS_805`), built on a Windows 11 host and run in QEMU without KVM. A note at the end covers the Raspberry Pi 4 Quick Start image, where the same policy method was used on a working gateway.

## Build a target that records a policy
Duration: 10:00

`secpolgenerate` must start at boot, before the services it watches, so you need an image that starts it. `mkqnximage --secpol=open` does that: the target runs unrestricted while `secpolgenerate` notes every ability, path and connection each type uses.

### Work around the missing `sshd-auth`

In SDP 8.0 build `QNXOS_805`, `sshd` is OpenSSH 10.4, which needs a helper program, `sshd-auth`. The SDP ships it, but `mkqnximage` leaves it out of the image, so `sshd` does not start and the boot log shows `/usr/libexec/sshd-auth does not exist or is not executable`. Add it with two of `mkqnximage`'s own snippet files.

Create an empty folder on a local disk (not a network share: `mkifs` cannot build there on Windows) and run `mkqnximage` once to create the snippet files:

```bash
mkdir ~/qnx-codelab && cd ~/qnx-codelab
mkqnximage --type=qemu --arch=x86_64 --secpol=open --hostname=codelab --ssh-ident=$HOME/.ssh/id_ed25519.pub --noprompt
```

On Windows, open a Command Prompt, run `%USERPROFILE%\qnx800\qnxsdp-env.bat`, `cd` to an empty local folder, and run the same command through the SDP's bash: `bash -c "mkqnximage --type=qemu ..."`.

Then append to `local/snippets/system_files.custom`:

```text
# OpenSSH 10 sshd needs sshd-auth; the stock system.build leaves it out
bin/sshd-auth=usr/libexec/sshd-auth
```

and replace the `exit 0` at the end of `local/snippets/post_start.custom` with:

```text
# sshd looks for /usr/libexec/sshd-auth: link it, then start sshd again
ln -sP /system/bin/sshd-auth /usr/libexec/sshd-auth
STARTU_P(sshd_t,__SSHD_ID__) /system/bin/sshd -f /system/etc/ssh/sshd_config -o KexAlgorithms=mlkem768x25519-sha256,curve25519-sha256@libssh.org,ecdh-sha2-nistp256,ecdh-sha2-nistp384,ecdh-sha2-nistp521,diffie-hellman-group-exchange-sha256
```

The `-o KexAlgorithms=` part turns on post-quantum key exchange for ssh; the step **Crypto in this setup** explains why it is needed.

<aside class="negative">
Remove the <code>exit 0</code> from <code>post_start.custom</code>. The snippet is pasted into the middle of <code>post_startup.sh</code>, so an <code>exit 0</code> there ends the startup script early and skips everything after it, such as starting the USB stack.
</aside>

Rebuild from scratch so the snippets are used:

```bash
mkqnximage --clean --type=qemu --arch=x86_64 --secpol=open --hostname=codelab --ssh-ident=$HOME/.ssh/id_ed25519.pub --noprompt
```

### Boot it in QEMU

This starts the image with user-mode networking and forwards host port 2222 to the target's ssh port:

```bash
qemu-system-x86_64 -smp 2 -cpu max -m 1G -nographic \
  -kernel output/ifs.bin -drive file=output/disk-qemu.vmdk,if=ide,id=drv0 \
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:2222-:22 -device virtio-net-pci,netdev=net0 \
  -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0
```

<aside class="negative">
Without KVM, use <code>-cpu max</code>. With QEMU's default CPU model the QNX 8.0 kernel never gets as far as printing anything. If your host has <code>/dev/kvm</code>, use <code>--enable-kvm -cpu host</code> instead, as <code>mkqnximage</code>'s own run script does.
</aside>

The boot ends with `Startup complete`, and the log shows `---> Starting policy generator`. From another terminal:

```bash
ssh -p 2222 root@127.0.0.1 ls /dev/secpolgenerate
```

```text
control
errors
policy
request
unused
```

## Write the resource manager
Duration: 10:00

The resource manager serves one file, `/dev/demo/setpoint`, owned by `root` with group `1000` and mode `0664`: `root` and group `1000` may write it, everyone may read it. `iofunc_write_verify()` applies those rules. `iofunc_client_info_ext()` tells it who wrote, and it logs each write to `slog2`.

It is single-threaded: one thread owns the value, so no locks are needed. QNX message passing runs the server thread at the priority of the client it is serving, so a high-priority client is not held up behind a low-priority one by a background thread in the server.

<aside class="positive">
Keep slow work out of the message loop. A call such as <code>fsync()</code> to save state stalls every client waiting on the server. Hand it to a separate low-priority thread instead. This demo keeps the setpoint in memory only, so it starts again at 21.50 after a restart.
</aside>

Save this as `resmgr_demo.c`:

```c
/* declare the structs before naming them in the overrides, or gcc treats each use as a new type */
struct _iofunc_ocb;
struct _iofunc_attr;
#define RESMGR_OCB_T    struct _iofunc_ocb
#define IOFUNC_OCB_T    struct _iofunc_ocb
#define RESMGR_HANDLE_T struct _iofunc_attr

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/neutrino.h>
#include <sys/slog2.h>
#include <unistd.h>

static double setpoint = 21.5;
static slog2_buffer_t logbuf;
static int have_slog2;

static int io_read(resmgr_context_t *ctp, io_read_t *msg, iofunc_ocb_t *ocb) {
    int st = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (st != EOK) return st;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    char buf[64];
    int len = snprintf(buf, sizeof buf, "%.2f\n", setpoint);
    size_t n = 0;
    if (ocb->offset < len) {
        n = (size_t)(len - ocb->offset);
        if (n > _IO_READ_GET_NBYTES(msg)) n = _IO_READ_GET_NBYTES(msg);
    }
    if (n) {
        MsgReply(ctp->rcvid, (long)n, buf + ocb->offset, n);
        ocb->offset += (off_t)n;
    } else {
        MsgReply(ctp->rcvid, 0, NULL, 0);
    }
    return _RESMGR_NOREPLY;
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, iofunc_ocb_t *ocb) {
    int st = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (st != EOK) return st;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    char buf[64];
    size_t n = _IO_WRITE_GET_NBYTES(msg);
    if (n == 0 || n >= sizeof buf) return EINVAL;
    if (resmgr_msgget(ctp, buf, n, sizeof(msg->i)) != (ssize_t)n) return EIO;
    buf[n] = '\0';

    char *end;
    double v = strtod(buf, &end);
    if (end == buf || (*end && *end != '\n')) return EINVAL;
    setpoint = v;

    struct _client_info *ci = NULL;
    if (iofunc_client_info_ext(ctp, 0, &ci, 0) == EOK && ci) {
        char logline[128];
        snprintf(logline, sizeof logline, "setpoint=%.2f pid=%d uid=%d",
                 setpoint, (int)ci->pid, (int)ci->cred.euid);
        if (have_slog2) slog2c(logbuf, 0, SLOG2_INFO, logline);
        else fprintf(stderr, "%s\n", logline);
        iofunc_client_info_ext_free(&ci);
    }
    _IO_SET_WRITE_NBYTES(ctp, n);
    return _RESMGR_NPARTS(0);
}

int main(void) {
    slog2_buffer_set_config_t cfg = {
        .num_buffers = 1,
        .buffer_set_name = "demo_rm",
        .verbosity_level = SLOG2_INFO,
        .buffer_config = {{ .buffer_name = "main", .num_pages = 4 }},
    };
    /* not fatal: a type that may not reach slogger2 still runs, logging to stderr */
    have_slog2 = slog2_register(&cfg, &logbuf, 0) == 0;
    if (!have_slog2) perror("slog2_register (logging to stderr)");

    dispatch_t *dpp = dispatch_create();
    if (!dpp) {
        perror("dispatch_create");
        return 1;
    }
    static resmgr_connect_funcs_t cf;
    static resmgr_io_funcs_t iof;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &iof);
    iof.read = io_read;
    iof.write = io_write;

    iofunc_attr_t attr;
    iofunc_attr_init(&attr, S_IFCHR | 0664, NULL, NULL);
    attr.uid = 0;
    attr.gid = 1000; /* only uid 0 or gid 1000 may write */

    resmgr_attr_t rattr = { .nparts_max = 1, .msg_max_size = 256 };
    if (resmgr_attach(dpp, &rattr, "/dev/demo/setpoint", _FTYPE_ANY, 0, &cf, &iof, &attr) == -1) {
        perror("resmgr_attach");
        return 1;
    }
    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        dispatch_context_t *got = dispatch_block(ctp);
        if (!got) {
            if (errno == EINTR) continue;
            perror("dispatch_block");
            return 1;
        }
        ctp = got;
        dispatch_handler(ctp);
    }
}
```

## Build and try it
Duration: 5:00

Build on the host and copy it to the target. The image's `/data` partition is writable and keeps its files across reboots:

```bash
qcc -Vgcc_ntox86_64 -O2 -Wall -Wextra -Werror -o resmgr_demo resmgr_demo.c -lslog2
ssh -p 2222 root@127.0.0.1 mkdir -p /data/demo/bin /data/demo/etc /data/demo/log
scp -P 2222 resmgr_demo root@127.0.0.1:/data/demo/bin/
```

For a Raspberry Pi 4, build with `-Vgcc_ntoaarch64le` instead.

On the target, start it and try it as three users. `on -u` runs a command as another user:

```sh
/data/demo/bin/resmgr_demo &
cat /dev/demo/setpoint
echo 22.0 > /dev/demo/setpoint
on -u 1000:1000 sh -c "echo 23.5 > /dev/demo/setpoint"
on -u 1001:1001 sh -c "echo 99 > /dev/demo/setpoint"
on -u 1001:1001 cat /dev/demo/setpoint
echo bad > /dev/demo/setpoint
slog2info -b demo_rm
slay resmgr_demo
```

What you should see:

- the first read gives `21.50`;
- `root` and uid `1000` may write;
- uid `1001` is refused (`Permission denied`) but may read, and gets `23.50`;
- `bad` is refused (`Invalid argument`);
- `slog2info` shows one line per write, with the writer's uid:

```text
demo_rm.1077270  main*  0  setpoint=22.00 pid=1073173 uid=0
demo_rm.1077270  main   0  setpoint=23.50 pid=1114135 uid=1000
```

## Supervise it with SLM
Duration: 10:00

SLM starts components in order, waits for each to be ready, and restarts them when they die. Each component gets its own user, abilities and, once a policy is loaded, its own security type.

### A read-only client

Save this as `reader.c`. It checks once that it cannot open the setpoint for writing, then reads it every 2 seconds:

```c
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define PATH "/dev/demo/setpoint"

int main(void) {
    /* a read-only service must not be able to write: check once at start */
    int w = open(PATH, O_WRONLY);
    if (w == -1) {
        printf("reader: write open refused as expected (%s)\n", strerror(errno));
    } else {
        printf("reader: WARNING, write open allowed; check uid/gid\n");
        close(w);
    }
    fflush(stdout);

    for (;;) {
        char buf[64];
        int fd = open(PATH, O_RDONLY);
        if (fd == -1) {
            printf("reader: open %s: %s\n", PATH, strerror(errno));
        } else {
            ssize_t n = read(fd, buf, sizeof buf - 1);
            close(fd);
            if (n > 0) {
                buf[n] = '\0';
                printf("reader: setpoint %s", buf);
            }
        }
        fflush(stdout);
        sleep(2);
    }
}
```

### The SLM configuration

Save this as `slm-demo.xml`:

```xml
<SLM:system>
  <SLM:component name="demo_rm">
    <SLM:type>demo_rm_t</SLM:type>
    <SLM:command>/data/demo/bin/resmgr_demo</SLM:command>
    <SLM:user>1000:1000</SLM:user>
    <SLM:ability>nonroot,allow,pathspace</SLM:ability>
    <SLM:priority>20r</SLM:priority>
    <SLM:waitfor wait="pathname" polltime="100:5000">/dev/demo/setpoint</SLM:waitfor>
    <SLM:repair>restart</SLM:repair>
  </SLM:component>

  <SLM:component name="demo_reader">
    <SLM:type>demo_reader_t</SLM:type>
    <SLM:depend>demo_rm</SLM:depend>
    <SLM:command>/data/demo/bin/reader</SLM:command>
    <SLM:user>1001:1001</SLM:user>
    <SLM:stdout>/data/demo/log/reader.log</SLM:stdout>
    <SLM:repair>restart</SLM:repair>
  </SLM:component>
</SLM:system>
```

- `demo_rm` runs as uid `1000`. `pathspace` is the ability to register a path; `nonroot` lets it keep that ability as a non-root user.
- `demo_reader` runs as uid `1001`, outside group `1000`, so it can only read.
- `<SLM:type>` names the security type each component runs under. SLM uses it only while a security policy is loaded; the `open` image you booted has one.

### Copy and start

The `mkqnximage` image does not include SLM, so copy `slm` and `slmctl` from the SDP with the two programs:

```bash
qcc -Vgcc_ntox86_64 -O2 -Wall -Wextra -Werror -o reader reader.c
scp -P 2222 reader $QNX_TARGET/x86_64/usr/sbin/slm $QNX_TARGET/x86_64/bin/slmctl root@127.0.0.1:/data/demo/bin/
scp -P 2222 slm-demo.xml root@127.0.0.1:/data/demo/etc/
```

On the target:

```sh
chown 1001:1001 /data/demo/log
cd /data/demo/bin
./slm -Vv -n /dev/slm-demo -R 10/min /data/demo/etc/slm-demo.xml > /data/demo/slm.log 2>&1 &
sleep 6
./slmctl -n /dev/slm-demo "listall -v"
cat /data/demo/log/reader.log
```

```text
demo_rm      /data/demo/bin/resmgr_demo  ACTIVE    INITIALIZED  1458200
demo_reader  /data/demo/bin/reader       ACTIVE    INITIALIZED  1458201
reader: write open refused as expected (Permission denied)
reader: setpoint 21.50
reader: setpoint 21.50
```

`-n /dev/slm-demo` gives this SLM its own control path, so it does not clash with another SLM on the target, and `-R 10/min` stops restarting a component that dies more than 10 times a minute.

<aside class="negative">
The reader needs a folder it may write for its log. With <code><SLM:stdout></code> pointing into a folder owned by <code>root</code>, SLM reports <code>Error while starting component 'demo_reader': Permission denied</code> and marks it inactive. That is why <code>/data/demo/log</code> belongs to uid <code>1001</code>.
</aside>

### Restart on failure

```sh
./slmctl -n /dev/slm-demo restart demo_rm      # fails: two arguments
./slmctl -n /dev/slm-demo "restart demo_rm"    # works: one quoted argument
slay -s KILL resmgr_demo
sleep 2
./slmctl -n /dev/slm-demo "listall -v"
```

`slmctl` takes its command as one argument, so quote it. After the `KILL`, `listall` shows both components running again with new process IDs: SLM restarted `demo_rm`, and `demo_reader` with it because it depends on `demo_rm`.

## Record and edit the policy
Duration: 10:00

While SLM was running, `secpolgenerate` was recording. Read what it saw:

```bash
ssh -p 2222 root@127.0.0.1 cat /dev/secpolgenerate/policy > demo-policy.txt
ssh -p 2222 root@127.0.0.1 cat /dev/secpolgenerate/errors
```

`demo-policy.txt` is the whole system's policy, about 530 lines: every board service has its own type too. Your two types look like this:

```text
# === Rules for type demo_reader_t ============
allow demo_reader_t self:ability {
    nonroot
    prot_exec
    map_fixed
    channel_connect:demo_rm_t
};

# === Rules for type demo_rm_t ============
allow_attach demo_rm_t {
    /dev/demo/setpoint
};
allow demo_rm_t self:ability {
    nonroot
    pathspace
    prot_exec
    map_fixed
    public_channel
    channel_connect:slogger_t
};
```

- `demo_reader_t` may connect to `demo_rm_t` and nothing else. It cannot create a channel of its own.
- `demo_rm_t` may register `/dev/demo/setpoint`, create a channel others connect to (`public_channel`), and talk to the logger (`channel_connect:slogger_t`). Neither type has any `network/...` ability, so neither may open a socket.

The `errors` file lists what was refused or failed while recording. If you started the reader with its log in a `root` folder first, it shows that failure:

```text
2026-12-06 04:49:58 unknown (pid:1269785 uid:1001 type:demo_reader_t) failed to access /data/demo/reader.log
```

### Edit what the recording could not know

The recording lists exactly what happened, which is not always what you mean:

1. **Paths.** It lists each path a type registered. A resource manager that adds paths later, one per point for example, would be refused the new ones. Replace the path with a wildcard for the whole folder:

    ```text
    allow_attach demo_rm_t {
        /dev/demo/...
    };
    ```

    <aside class="negative">
    <code>secpolgenerate</code> records at most 50 paths per type. A server that registers more is refused the rest under the enforced policy, even though nothing was refused while recording. A folder wildcard avoids this.
    </aside>

2. **What you did by hand.** The recording includes your own test runs. Because you started `resmgr_demo` as `root` in the earlier step, `allow_attach user_root_t` lists `/dev/demo/setpoint` as well. Delete that line, so that only `demo_rm_t` may register under `/dev/demo`.

Check that it compiles:

```bash
secpolcompile -o demo-policy.bin demo-policy.txt
```

## Enforce the policy from boot
Duration: 8:00

Rebuild the image with the policy built in. `--secpol=secure` loads it at boot, from `/proc/boot/secpol.bin`, and no longer runs `secpolgenerate`:

```bash
mkqnximage --type=qemu --arch=x86_64 --secpol=secure --policy=$PWD/demo-policy.txt --hostname=codelab --ssh-ident=$HOME/.ssh/id_ed25519.pub --noprompt
```

The build prints `Compiling policy` and `Security: secure`. Stop QEMU (`Ctrl-a x`) and start it again with the same command as before. The boot log now shows `---> Loading security policy` and no policy generator.

The rebuild makes a new disk, so copy the demo files again and restart SLM, as in the SLM step (`mkdir`, `scp`, `chown 1001:1001 /data/demo/log`, start `slm`). Then check that both components run and the reader still reads:

```sh
./slmctl -n /dev/slm-demo "listall -v"
tail -2 /data/demo/log/reader.log
```

## Prove the kernel enforces it
Duration: 8:00

`on -T <type>` runs a command under a given security type, so you can try things as each component without changing it.

You need one more small program, because the image has no Python. Save this as `sockprobe.c`, build it with `qcc -Vgcc_ntox86_64 -O2 -Wall -Wextra -Werror -o sockprobe sockprobe.c -lsocket`, and copy it to `/data/demo/bin`:

```c
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* Try to create a TCP socket and report what the kernel and io-sock said. */
int main(void) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == -1) {
        printf("socket: %s\n", strerror(errno));
        return 1;
    }
    printf("socket: allowed\n");
    close(s);
    return 0;
}
```

On the target, in `/data/demo/bin`:

```sh
# 1. The resource manager's type may not open a socket; your root shell may.
on -T demo_rm_t -u 1000:1000 ./sockprobe
./sockprobe

# 2. The reader's type may not serve anything, so it cannot take over /dev/demo.
timeout 3 on -T demo_reader_t -u 1001:1001 ./resmgr_demo

# 3. Your root shell may no longer register under /dev/demo.
timeout 3 ./resmgr_demo

# 4. The resource manager's own type may (it keeps running until timeout stops it).
timeout 3 on -T demo_rm_t -u 1000:1000 ./resmgr_demo; echo "exit $?"
```

```text
socket: Operation not permitted
socket: allowed
slog2_register (logging to stderr): Operation not permitted
dispatch_create: Operation not permitted
resmgr_attach: Permission denied
exit 124
```

- **Test 1.** `demo_rm_t` has no network ability, so `socket()` fails. The root shell keeps its own type and may still use the network.
- **Test 2.** `demo_reader_t` may not reach the logger and may not create a channel (`public_channel`), so it stops at `dispatch_create()`, before it could register a path.
- **Test 3.** `root` alone is no longer enough: the policy decides which types may register which paths.
- **Test 4.** Exit code `124` means `timeout` stopped it: it registered and was serving.

<aside class="positive">
The policy is checked by the kernel, not by your program. <code>resmgr_demo</code> did not change between tests 2, 3 and 4; only the type it ran under did.
</aside>

## Crypto in this setup
Duration: 3:00

The security policy limits what each process may do on the target. The one link that leaves the target in this codelab is ssh, so it is worth checking which cryptography it uses, and whether it would survive a future quantum computer.

- **Key exchange** is the urgent part: traffic recorded today can be decrypted later once the key exchange is broken. OpenSSH's answer is `mlkem768x25519-sha256`, a hybrid of ML-KEM-768 (FIPS 203) and X25519 that stays safe if either holds. OpenSSH has used it by default since 10.0.
- **Signatures** (host and user keys) only need to hold while they are in use, so they are less urgent.

The SDP's `sshd` is OpenSSH 10.4 and has `mlkem768x25519-sha256`, but the `sshd_config` that `mkqnximage` builds into the image sets `KexAlgorithms` to an older list without it. That is why the `post_start.custom` line in the first step adds `-o KexAlgorithms=` with the hybrid first and the image's own list after it. Options given with `-o` take precedence over the config file, so nothing in the image's `sshd_config` has to change.

Check it from the host with a client of OpenSSH 9.9 or later:

```bash
ssh -v -p 2222 root@127.0.0.1 true 2>&1 | grep "kex: algorithm"
```

```text
debug1: kex: algorithm: mlkem768x25519-sha256
```

Without the option the same command shows `curve25519-sha256@libssh.org`, and OpenSSH 10.1 and later clients warn that the connection is not using a post-quantum key exchange. An older client, such as the OpenSSH 9.5 that ships with Windows, still connects with `curve25519-sha256@libssh.org`, because the classical names stay in the list. To require the hybrid, leave only `mlkem768x25519-sha256` in it; older clients are then refused.

**Crypto agility.** The algorithm is a configuration line, not code: it changed here without rebuilding `sshd`, and it can change again the same way.

**Keys.** Keep Ed25519 keys for now. OpenSSH added a hybrid ML-DSA-44 + Ed25519 signature as an experiment in 10.4 (`ssh-mldsa44-ed25519@openssh.com`, off by default) and enabled it in 10.6 under a new name, `ssh-mldsa44-ed25519`. Keys made with the experimental name must be made again. The SDP's 10.4 has only the experimental name, so wait for an SDP with 10.6 or later. See [openssh.org/pq.html](https://www.openssh.org/pq.html) and the [release notes](https://www.openssh.org/releasenotes.html).

## On a Raspberry Pi 4
Duration: 3:00

The same method secured a QNX 8.0 building gateway on a Raspberry Pi 4 running the Quick Start target image (QSTI), with 21 processes under one SLM. There the policy was loaded at runtime from `/data` rather than built into the boot image, and three things came up that the QEMU image above did not show:

- **SLM and `libsecpol` read type names only from `/proc/boot/secpol.bin`.** A policy kept elsewhere must be linked there with `ln -sP` before `secpolpush` loads it. Once a policy is active, the link is refused.
- **`io-sock` refuses `socket()` with `EPERM` to every typed process** unless the type has `network/jailroot`, which the policy must declare (`ability network/jailroot;`). On that board the recording did not show it, because `io-sock` had loaded the real policy library at boot. On the QEMU image above the recording does include `network/jailroot`.
- **Keep a way back.** A policy loaded at boot that refuses something important can lock you out. The gateway's loader skips the policy when a file `secpol-off` exists on the SD card's FAT boot partition, which any PC can create:

```sh
#!/bin/sh
if [ -e /boot/secpol-off ]; then exit 0; fi
if [ -e /proc/boot/secpol.bin ]; then exit 0; fi
ln -sPf /data/secpol/demo-policy.bin /proc/boot/secpol.bin || exit 0
/data/secpol/secpolpush || rm -f /proc/boot/secpol.bin
```

`secpolpush` comes from the SDP (`target/qnx/aarch64le/usr/bin/secpolpush`). Compile the policy with `secpolcompile -m` while you are still tuning it, so that it can be replaced without a reboot.

<aside class="negative">
If the target already runs a security policy, for example a board you have locked down before, <code>resmgr_attach()</code> in the earlier steps fails with <code>Operation not permitted</code> even as <code>root</code>. Start from a target without a policy, or one that records.
</aside>

## Clean up and recover
Duration: 2:00

- **Stop the demo:** `slay slm`. SLM stops its components with it.
- **Locked out of the QEMU image:** rebuild it without the policy (`--secpol=open` to record again, or `--secpol=no`) and boot the new image. The policy lives in the boot image, so nothing on the disk has to be undone.
- **Locked out of a Pi:** put the SD card in any PC, create an empty file `secpol-off` on the boot partition, and boot.

### Next steps

- Read the [QNX security policy documentation](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/security_policies.html) for the policy language.
- See a larger example: the building gateway this codelab comes from runs 21 processes under 22 types, with a policy made the same way.
