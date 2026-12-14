id: hash-chained-audit-log-resmgr
title: Build a Hash-Chained Audit-Log Resource Manager on QNX 8.0 in QEMU
summary: Write a QNX resource manager that owns /dev/auditlog and turns every write() into a SHA-256 hash-chained record, then catch tampering with a host-side verifier.
categories: Getting Started
tags: intermediate
platforms: QEMU
published: 2026-12-14
featured: false
status: published
authors: Jiaxing (Chris) Xue
feedback_link: https://github.com/qnx/codelabs/issues

# Build a Hash-Chained Audit-Log Resource Manager on QNX 8.0 in QEMU

## Overview
Duration: 3:00

Medical devices, industrial controllers and robots keep logs of alarms and settings changes. A log is only useful afterwards if you can tell whether anyone changed it.

In this codelab you build **`auditlogd`**, a small QNX 8.0 **resource manager** that owns the path `/dev/auditlog`:

- Any process can `write()` a one-line event to `/dev/auditlog`.
- `auditlogd` turns each write into a JSON record and appends it to a log file. Each record carries the SHA-256 hash of the previous one, which forms a **hash chain**.
- `cat /dev/auditlog` returns the current head of the chain.
- A short Python script on the host checks the chain and points to the exact line that was edited, deleted or reordered.

The log is **tamper-evident**, not tamper-proof: changes are detected, not prevented.

The code comes from [SentinelLog](https://github.com/jiaxingxue/sentinellog), a QNX Global Hackathon 2026 project (MIT licence).

### What you'll learn

- What a resource manager is, and why an ordinary process can own a path like `/dev/auditlog`.
- The skeleton of a single-threaded resource manager: `dispatch_create_channel()`, `iofunc_func_init()`, `iofunc_attr_init()`, `resmgr_attach()` and the `dispatch_block()`/`dispatch_handler()` loop.
- How to write `io_write` and `io_read` handlers.
- How QNX priority inheritance affects a server, and how `_NTO_CHF_FIXED_PRIORITY` turns it off.
- How a hash chain makes a log tamper-evident, and the one case it can't catch alone.

### What you'll need

- A free **QNX Everywhere** licence, with **QNX SDP 8.0** installed in Ubuntu 24.04 or WSL2.
- A **QEMU x86_64** target built with `mkqnximage`, reachable over SSH.
- Python 3.8 or later on the host.
- Basic C. No previous resource-manager experience is needed.

## Set up the SDP and a QEMU target
Duration: 10:00

If you already have a QEMU target you can SSH into, skip to the next step.

Follow the official [QNX SDP 8.0 Quick Start](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.qnxsdp.quickstart/topic/about.html). In short, in every new terminal:

```bash
source ~/qnx800/qnxsdp-env.sh
```

Then build and boot a QEMU image in an empty folder:

```bash
mkdir ~/qnxvm
cd ~/qnxvm
mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/.ssh/id_ed25519.pub --build
mkqnximage --run
```

Negative
: **WSL2 tip.** Bridged networking can give the guest a `169.254.x.x` address that you can't reach. QEMU user-mode networking with SSH forwarded to `localhost:2222` works. The SentinelLog repo has a script for it, `scripts/run-qemu-usernet.sh`. The rest of this codelab uses `-p 2222 root@localhost`; adjust if your target differs.

Negative
: **Windows 11 tip.** Smart App Control can block `qcc.exe`. Build inside WSL2 or Ubuntu instead.

## Get the code and try the chain on your host
Duration: 5:00

Clone the repo and run the portable tests on the host. They need only `gcc` and Python:

```bash
git clone https://github.com/jiaxingxue/sentinellog
cd sentinellog
make test
```

`make` also builds `build/linux/chaincat`, a tiny helper that uses the same hash-chain code as `auditlogd` but writes to stdout. Make a four-record log with it:

```bash
printf 'auditlogd|BOOT|start\ndemo|CONFIG|hello\nwatchdog|ALARM|alarm_id=1 value=9.8\nwatchdog|ALARM_CLEAR|alarm_id=1\n' | ./build/linux/chaincat > /tmp/demo.log
python3 host/verify.py /tmp/demo.log
```

Expected output (your hash will differ):

```
CHAIN INTACT: 4 records, head 3077…b719
head check: not done (no --expect-head and no AUDITLOG_STATUS in run.log)
```

You now have a working chain. Next, see what's inside a record.

## The record format and the hash chain
Duration: 5:00

Each record is one JSON line, with fields in this exact order and no spaces:

```
{"seq":2,"ts_ns":…,"src":"demo","type":"CONFIG","msg":"hello","prev":"<64 hex>","hash":"<64 hex>"}
```

- `body` is the line up to, but not including, `,"hash":"…"}`.
- `hash` is `SHA-256(body)` in lowercase hex.
- `prev` is the previous record's `hash`. The first record has 64 zeros.
- `seq` goes up by exactly 1, and `ts_ns` never goes down.

Because `prev` is inside the body that gets hashed, every record locks in the one before it:

- **Edit** a record, and its hash no longer matches its body.
- **Recompute** that record's hash too, and the next record's `prev` no longer matches.
- **Delete** or **reorder** records, and both `prev` and `seq` break.

The one thing the chain can't catch alone is someone cutting off, or rewriting, the **newest** records, because nothing comes after them. The fix is to compare the log with a head recorded somewhere else. That is why `auditlogd` will serve its current head on `read()`.

The chain code is portable C99 with no QNX calls: `core/hashchain.c` and `core/sha256.c`. From here on, everything is about the QNX side.

## The resource manager skeleton
Duration: 8:00

Open `qnx/auditlogd/auditlogd.c`. A resource manager is a process that registers a path with the QNX process manager. After that, `open()`, `read()` and `write()` on that path arrive at your process as **messages**, and your handlers reply. There is no kernel module and no driver framework, just a normal process. See [What Is a Resource Manager?](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.resmgr/topic/overview.html)

The skeleton in `main()` follows [The Bones of a Resource Manager](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.resmgr/topic/skeleton.html):

```c
iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
io_funcs.write = io_write;   /* our handlers; everything else keeps the POSIX defaults */
io_funcs.read  = io_read;
iofunc_attr_init(&attr, S_IFNAM | 0666, NULL, NULL);

id = resmgr_attach(dpp, &rattr, "/dev/auditlog", _FTYPE_ANY, 0,
                   &connect_funcs, &io_funcs, &attr);

ctp = dispatch_context_alloc(dpp);
for (;;) {
    ctp = dispatch_block(ctp);   /* wait for the next message */
    dispatch_handler(ctp);       /* call the matching handler */
}
```

- `iofunc_func_init()` fills both tables with default POSIX handlers. We override only `write` and `read`.
- `iofunc_attr_init()` describes the node: `S_IFNAM` (a named special file) with permissions `0666`.
- [`resmgr_attach()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/r/resmgr_attach.html) registers `/dev/auditlog`. From now on, the path exists only while this process is alive.

Where does `dpp`, the dispatch handle, come from? That's the next step, and it holds a QNX lesson.

## A fixed-priority channel
Duration: 5:00

The simplest skeleton calls `dispatch_create()`. `auditlogd` instead creates its own channel and passes it in:

```c
chid = ChannelCreate(_NTO_CHF_FIXED_PRIORITY | _NTO_CHF_UNBLOCK | _NTO_CHF_DISCONNECT);
dpp  = dispatch_create_channel(chid, 0);
```

Why? QNX message passing uses **priority inheritance**. A thread that receives a message runs at the sender's priority until its next receive ([Priority inheritance and messages](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.sys_arch/topic/ipc_Priority_inheritance_messages.html)). This is usually what you want, because it prevents priority inversion.

In SentinelLog, though, the logger should stay at a fixed priority of 20, below the alarm path, whoever writes to it. An early QNX run showed the logger at `10f` in `pidin`, because a priority-10 client had just written to it. `_NTO_CHF_FIXED_PRIORITY` turns inheritance off for this channel ([`ChannelCreate()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/channelcreate.html)). `_NTO_CHF_UNBLOCK` and `_NTO_CHF_DISCONNECT` are the flags a resource manager's channel needs.

After this change, `pidin` under CPU load shows (from SentinelLog's [`results/2026-12-12-w1/cpu-hog/pidin.txt`](https://github.com/jiaxingxue/sentinellog/blob/main/results/2026-12-12-w1/cpu-hog/pidin.txt)):

```
     pid tid name                         prio STATE          Blocked
  938007   1 tmp/auditlogd                 20f RECEIVE        1
```

`20` is the priority, and `f` means FIFO scheduling.

## Handle write(): one event in, one record out
Duration: 8:00

Each client `write()` is one event in the form `<src>|<type>|<msg>\n`. The handler follows [Handling Read and Write Messages](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.resmgr/topic/read_write.html):

```c
static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb) {
    char buf[MAX_EVENT + 1];
    char *src, *type, *m;
    size_t nbytes;
    int status;

    if ((status = iofunc_write_verify(ctp, msg, ocb, NULL)) != EOK) return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;

    nbytes = _IO_WRITE_GET_NBYTES(msg);
    if (nbytes == 0) { _IO_SET_WRITE_NBYTES(ctp, 0); return EOK; }
    if (nbytes > MAX_EVENT) return EMSGSIZE;           /* one event is at most 512 bytes */

    /* The client's data follows the io_write header in the message. */
    if (resmgr_msgget(ctp, buf, nbytes, sizeof(msg->i)) == -1) return errno;
    buf[nbytes] = '\0';

    if (sl_parse_event(buf, nbytes, &src, &type, &m) != 0) return EINVAL;
    if ((status = append_record(src, type, m)) != 0) return status;

    _IO_SET_WRITE_NBYTES(ctp, nbytes);                  /* tell the client it all went in */
    ocb->attr->flags |= IOFUNC_ATTR_MTIME | IOFUNC_ATTR_CTIME;
    return EOK;
}
```

What each part does:

1. `iofunc_write_verify()` checks that the client opened the file for writing.
2. The `xtype` check rejects special write types we don't support.
3. The size checks enforce the protocol. A bad request returns an errno, which the client sees as the `write()` failing with that error.
4. `resmgr_msgget()` copies the client's bytes out of the message.
5. `append_record()` adds `seq`, `ts_ns`, `prev` and `hash`, appends the line to the log file, and calls `fdatasync()`.

Positive
: The handler returns an errno directly (`EINVAL`, `EMSGSIZE`). The resource-manager library turns that into the client's `write()` returning -1 with `errno` set.

## Handle read(): a status line
Duration: 5:00

Reading `/dev/auditlog` returns one line, `seq=<n> head=<hash>\n`:

```c
static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb) {
    static char status_line[128];
    size_t len, nbytes;
    int status;

    if ((status = iofunc_read_verify(ctp, msg, ocb, NULL)) != EOK) return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;

    len = (size_t)snprintf(status_line, sizeof status_line, "seq=%llu head=%s\n",
                           (unsigned long long)store.chain.seq, store.chain.head);
    if ((size_t)ocb->offset >= len) nbytes = 0;          /* second read() returns EOF */
    else {
        nbytes = len - (size_t)ocb->offset;
        if (nbytes > _IO_READ_GET_NBYTES(msg)) nbytes = _IO_READ_GET_NBYTES(msg);
    }
    if (nbytes) {
        SETIOV(ctp->iov, status_line + ocb->offset, nbytes);
        ocb->offset += nbytes;
    }
    _IO_SET_READ_NBYTES(ctp, nbytes);
    return _RESMGR_NPARTS(nbytes ? 1 : 0);              /* reply with 0 or 1 IOV */
}
```

The `ocb->offset` bookkeeping matters. `cat` keeps calling `read()` until it gets 0 bytes, so the handler returns the line once and then reports end of file. `SETIOV` points the reply at our buffer, and `_RESMGR_NPARTS(1)` tells the library to send it.

## Build with qcc and run in QEMU
Duration: 8:00

Build for the target. `scripts/build-qnx.sh` builds every SentinelLog binary; the line for `auditlogd` is:

```bash
qcc -Vgcc_ntox86_64 -std=gnu99 -O2 -Wall -o build/qnx/auditlogd core/sha256.c core/hashchain.c core/ewma.c qnx/auditlogd/al_store.c platform/plat_qnx.c qnx/auditlogd/auditlogd.c -lm -lslog2
```

Or run the whole script:

```bash
source ~/qnx800/qnxsdp-env.sh
./scripts/build-qnx.sh
```

Copy the binary to the target and log in:

```bash
scp -P 2222 build/qnx/auditlogd root@localhost:/tmp/
ssh -p 2222 root@localhost
```

On the target, start the resource manager in the background, write two events, and read the head:

```bash
/tmp/auditlogd -o /tmp/audit.log &
ls -l /dev/auditlog
echo "watchdog|ALARM|alarm_id=1 value=9.8 z=5.2 latency_us=0" > /dev/auditlog
echo "watchdog|ALARM_CLEAR|alarm_id=1" > /dev/auditlog
cat /dev/auditlog
```

Expected output (from a hand-run of these steps on QNX 8.0 in QEMU; your date and hash will differ):

```
nrw-rw-rw-  1 root root 0 2026-12-14 13:27 /dev/auditlog
seq=3 head=49a6a8c03041585c492582c9ea6518ca7b6ce6461b44249fbb8fdc24e988e083
```

The `n` at the start of the mode is the named special file you created with `S_IFNAM`. `seq=3` is the BOOT record that `auditlogd` writes at start-up, plus your two events.

Try a malformed write, and the resource manager rejects it:

```bash
echo "no separators here" > /dev/auditlog
```

The write is rejected with `EINVAL`, so `cat /dev/auditlog` still shows `seq=3`. (The QNX shell may not print an error message for it.)

## Catch tampering on the host
Duration: 6:00

Leave the target running, and in a host terminal copy the log back and check it:

```bash
scp -P 2222 root@localhost:/tmp/audit.log /tmp/qnx-audit.log
python3 host/verify.py /tmp/qnx-audit.log --expect-head "seq=3 head=<paste the head from cat /dev/auditlog>"
```

You should see `CHAIN INTACT: 3 records` and `head check: against command line`.

Now play the attacker. Hide the alarm by lowering its value:

```bash
python3 tools/tamper.py edit /tmp/qnx-audit.log -o /tmp/bad.log --seq 2 --set value=4.10
python3 host/verify.py /tmp/bad.log
```

```
CHAIN BROKEN: 1 problem(s)
  line 2 seq 2: HASH_MISMATCH - record content was altered after it was written
```

A smarter attacker also recomputes that record's hash:

```bash
python3 tools/tamper.py edit /tmp/qnx-audit.log -o /tmp/bad2.log --seq 2 --set value=4.10 --rehash
python3 host/verify.py /tmp/bad2.log
```

```
CHAIN BROKEN: 1 problem(s)
  line 3 seq 3: CHAIN_BREAK - prev does not match the previous record's hash (record deleted, inserted or reordered before this line)
```

Finally, delete the newest record. The chain alone looks fine, but the head check catches it:

```bash
head -n 2 /tmp/qnx-audit.log > /tmp/short.log
python3 host/verify.py /tmp/short.log --expect-head "seq=3 head=<same head as before>"
```

The output reports `TRUNCATED` and `HEAD_MISMATCH`. That's why the head you read from `/dev/auditlog` should be kept somewhere the attacker can't reach, such as a run log or another machine.

## Optional: survive a restart
Duration: 5:00

On the target, kill the resource manager and start it again on the same file:

```bash
slay auditlogd
ls /dev/auditlog
/tmp/auditlogd -o /tmp/audit.log &
cat /dev/auditlog
```

While `auditlogd` is down, `/dev/auditlog` doesn't exist. Clients get an error and can count what they dropped. On restart, `auditlogd` verifies the existing log and continues its chain (`qnx/auditlogd/al_store.c`). It then writes a BOOT record saying `resumed seq=N`, and `seq` carries on from where it stopped.

In SentinelLog's full demo, a real-time watchdog keeps raising alarms while the logger is down. After the restart it writes one `AUDIT_GAP dropped=12` record, and the whole log still verifies intact (SentinelLog's [`results/2026-12-12-w1/kill-logger/`](https://github.com/jiaxingxue/sentinellog/blob/main/results/2026-12-12-w1/kill-logger)).

## Wrap-up
Duration: 2:00

You built a QNX resource manager that:

- owns `/dev/auditlog` from an ordinary process;
- turns each `write()` into a SHA-256 hash-chained record;
- serves its chain head on `read()`;
- runs at a fixed priority, whoever writes to it.

You also saw a host verifier catch edits, recomputed hashes, and a cut-off tail.

### Where to go next

- [Multithreaded Resource Managers](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.resmgr/topic/multithread.html), to serve many writers at once.
- Sign the chain head periodically, so an attacker can't rewrite the whole log.
- The full SentinelLog demo adds a 100 Hz real-time sampler and an EWMA/z-score watchdog: [github.com/jiaxingxue/sentinellog](https://github.com/jiaxingxue/sentinellog).

Negative
: This is a teaching example aligned with audit-trail principles. It is not a certified medical or safety component.
