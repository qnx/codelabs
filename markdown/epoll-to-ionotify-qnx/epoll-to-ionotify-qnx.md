id: epoll-to-ionotify-qnx
title: From epoll to ionotify: port a Linux event loop to QNX 8.0
summary: Learn how QNX reports socket readiness with ionotify and pulses, then use it to port a real event loop (Valkey's) that fails on QNX's 256-descriptor select().
categories: Porting & Open Source
tags: intermediate
platforms: QEMU
published: 2026-12-02
featured: false
status: published
authors: Arvind Vivekanandan
feedback_link: https://github.com/qnx/codelabs/issues

# From epoll to ionotify: port a Linux event loop to QNX 8.0

## Overview
Duration: 2:00

Many Linux servers sit on top of a small event loop that waits for sockets to become ready. On Linux that loop uses `epoll`. QNX has no `epoll`, so a port usually falls back to `select()`, and on QNX `select()` stops at 256 descriptors. In this codelab you port a real event loop, the `ae` library inside the Valkey key-value server, to the native QNX way of waiting for sockets: `ionotify()` and pulses.

### What you build

A QNX backend for Valkey's event loop, `ae_qnx.c`. With it, Valkey 9.2.1 starts with its default client limit and holds thousands of idle clients. Stock Valkey on QNX refuses to start with that limit.

### What you learn

Why `select()` is not enough on QNX, how `ionotify()` arms a file descriptor, what a pulse is, how to stay inside the per-process limit on registered events, and how to test a QNX backend on a laptop (and what that test cannot prove).

### What you'll need

- QNX SDP 8.0 on a Windows host. The build scripts are Bash; run them from WSL2 or from Windows Git Bash. A Linux host works too.
- A QNX 8.0 x86_64 target you can reach with `ssh`. This codelab uses a QNX 8.0 guest under QEMU/KVM, built with the SDP's `mkqnximage --type=qemu`. Give it 4 GB of RAM and a `/data` partition of 600 MB: io-sock sizes its socket table from the RAM, and the later steps hold thousands of connections.
- Basic C, and a rough idea of what `poll()` or `epoll` does.
- The `valkey-qnx` repo: patches, the `ionotify_probe` program, tests, and benchmark scripts.

> aside positive
>
> Every target output in this codelab was recorded on a QNX 8.0 x86_64 guest under QEMU/KVM on 2026-11-30. The logs are in the repo under `evidence/vm/`. It has not been run on hardware.

Checkpoint: you know the goal (replace `select()` with `ionotify()` in one backend file) and you have the SDP, a target and the repo.

## How Linux event loops work, in one page
Duration: 4:00

A server with thousands of connections cannot block on one `read()`. It asks the kernel a different question: "which of these descriptors can I read or write right now?" That is a readiness API.

| API | Where | How you use it |
| --- | --- | --- |
| `select()` | everywhere | Pass bit sets of fds on every call. The set has a fixed size, `FD_SETSIZE`. |
| `poll()` | everywhere | Pass an array of fds on every call. No fixed size, but every call scans the whole array. |
| `epoll` | Linux | Register fds once, then ask for just the ready ones. |
| `kqueue` | BSD, macOS | Same idea as `epoll`. |

Two words you will meet again:

- **Level-triggered**: "this fd is readable" is reported on every call for as long as unread data is waiting. `select()`, `poll()` and default `epoll` work this way.
- **Edge-triggered** or **one-shot**: you are told once, when the state changes. If you do not read everything, you are not told again.

Valkey's loop expects level-triggered behavior. A handler may read only part of the waiting data and count on being called again.

### Valkey's `ae` loop

`ae` keeps the loop itself in `src/ae.c` and puts the OS-specific part in one small backend file per readiness API: `ae_epoll.c`, `ae_kqueue.c`, `ae_evport.c` and `ae_select.c`. `ae.c` includes exactly one of them. Each backend has the same eight functions:

| Function | Job |
| --- | --- |
| `aeApiCreate` | Make the backend state for up to `setsize` fds. |
| `aeApiResize` | Change `setsize`. |
| `aeApiFree` | Release everything. |
| `aeApiAddEvent` | Start watching an fd for read, write or both. |
| `aeApiDelEvent` | Stop watching an fd for read, write or both. |
| `aeApiPoll` | Wait up to a timeout, then fill in the list of fds that are ready. |
| `aeApiName` | Return the backend's name, shown in `INFO` as `multiplexing_api`. |
| `aeApiGetPollFd` | Return an fd that stands for the whole backend, or -1. |

On QNX none of `epoll`, `kqueue` or event ports exist, so the build picks `ae_select.c`.

Checkpoint: you can name the eight `aeApi*` functions, and you know that the port means writing one new file that `ae.c` includes on QNX.

## See the problem on QNX
Duration: 5:00

Build stock Valkey 9.2.1 for QNX with only the build-support patch (`patches/0001-qnx-build-support.patch`), so it uses `ae_select.c`. Valkey does not compile for QNX without that patch; `patches/README.md` lists what it changes and why.

1. Source the SDP environment in your Bash shell (WSL2 or Git Bash). The path depends on where you installed the SDP:

   ```bash
   source ~/qnx800/qnxsdp-env.sh
   ```

2. From the repo root, build the two `select()` baselines, then pack them for the target:

   ```bash
   make qnx-baseline
   make bundle
   ```

   `make qnx-baseline` builds `valkey-server-select` (stock `FD_SETSIZE`) and `valkey-server-sel4096` (`FD_SETSIZE=4096`, used later in the measure step). `make bundle` writes `/tmp/valkey-qnx-work/valkey-qnx-vm.tgz`.

3. Copy the bundle to the target, unpack it and start the stock build:

   ```bash
   scp /tmp/valkey-qnx-work/valkey-qnx-vm.tgz root@<target-ip>:/data/
   ssh root@<target-ip>
   cd /data && tar -xzf valkey-qnx-vm.tgz && cd qnx-x86_64
   ./valkey-server-select --port 6379
   ```

What to look for: the server exits at startup with the log line `Failed creating the event loop. Error message: 'No such process'` (the message after the colon is a stale `errno`; the first half is the point). Why: Valkey asks the event loop for `maxclients + 128` descriptors. The default `maxclients` is 10000, so the loop wants 10128 slots. On QNX `FD_SETSIZE` is 256, and the select backend cannot hold more than that.

4. Lower the client limit until it starts:

   ```bash
   ./valkey-server-select --port 6379 --maxclients 127
   ```

   127 + 128 = 255, which fits under 256. That is the ceiling: 127 clients. With `--maxclients 128` the server fails as before.

> aside positive
>
> You could raise `FD_SETSIZE` at build time, which is exactly what `valkey-server-sel4096` does. It works, but every `select()` call still copies and scans the whole bit set. The rest of this codelab builds the native alternative and then compares the two.

Checkpoint: you have seen stock Valkey fail with the default limit and start with `--maxclients 127`.

## ionotify and pulses, by experiment
Duration: 10:00

QNX is a microkernel. Sockets are not served by the kernel but by a **resource manager**: an ordinary process that owns a kind of descriptor and answers the messages that `read()`, `write()` and friends turn into. For sockets that process is `io-sock`; pipes have their own.

So "tell me when this socket is readable" is a request to `io-sock` (see the [io-sock architecture](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.io_sock/topic/overview_Architecture_iosock.html)). That request is `ionotify()`, and the answer comes back as a pulse.

### The pieces

- **Channel**: a kernel object that a thread receives messages and pulses on. You make one with [`ChannelCreate()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/channelcreate.html).
- **Connection**: a handle to a channel that others send through. [`ConnectAttach()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/connectattach.html) makes one to your own channel.
- **Pulse**: a tiny message, a code byte plus a 32-bit value, that never blocks the sender. See [Pulses](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.sys_arch/topic/ipc_Pulses.html).
- **sigevent**: a struct that says how you want to be told something: a signal, a thread, or a pulse to a given connection with a given code and value. `SIGEV_PULSE_INT_INIT()` fills one in for a pulse; see the [`sigevent`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/s/sigevent.html) page.
- **Registered event**: QNX 8.0 wants a sigevent registered with [`MsgRegisterEvent()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgregisterevent.html) before a server may deliver it. Registration names the server that is allowed to deliver it.

This is how `ae_qnx.c` makes its channel and connection in `aeApiCreate()`:

```c
    state->chid = state->coid = state->sock_anchor = state->pipe_anchor = -1;
    /* FIXED_PRIORITY: a pulse must not change the priority of the thread
     * that runs the event loop. */
    state->chid = ChannelCreate(_NTO_CHF_PRIVATE | _NTO_CHF_FIXED_PRIORITY);
    if (state->chid == -1) goto err;
    state->coid = ConnectAttach(0, 0, state->chid, _NTO_SIDE_CHANNEL, _NTO_COF_CLOEXEC);
    if (state->coid == -1) goto err;
```

### Arm, wait, receive

The probe builds and registers an event like this:

```c
static int makeEvent(struct sigevent *ev, int value, int bind_coid) {
    SIGEV_PULSE_INT_INIT(ev, coid, SIGEV_PULSE_PRIO_INHERIT, CODE, value);
    if (MsgRegisterEvent(ev, bind_coid) == -1) {
        printf("   MsgRegisterEvent(coid=%d): %s\n", bind_coid, strerror(errno));
        return -1;
    }
    return 0;
}
```

Then it arms a socket for input with [`ionotify()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/i/ionotify.html): `ionotify(sv[0], _NOTIFY_ACTION_POLLARM, _NOTIFY_COND_INPUT, ev)`. `_NOTIFY_ACTION_POLLARM` means: if the condition already holds, return its bits now and arm nothing; if not, arm and send the event once it holds. An arm is one-shot. After it fires, you must arm again.

To wait, call [`MsgReceivePulse()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreceivepulse.html) on the channel. To bound the wait, call [`TimerTimeout()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timertimeout.html) just before it. The timeout applies to the next blocking call only.

### Run the probe

`ionotify_probe` checks every QNX behavior the backend depends on. It never asserts; it prints one line per fact, each starting with a probe id. Build it with the other target tests (`make qnx-tests`, then `make bundle`), copy the bundle over as before, and run it on the target:

```bash
./ionotify_probe | tee ionotify-probe.txt
```

What to look for on each line:

| Probe | Question | What to look for | Why the backend cares |
| --- | --- | --- | --- |
| P1 | Does one arm give one pulse? | `pulse after peer write: yes` | The basic round trip. |
| P2 | What does POLLARM do on a ready socket? | INPUT and OUTPUT bits `set`, then `0` pulses | Ready fds are reported at once, never lost. |
| P3 | Does a peer close wake an armed fd? | `pulse yes`, and `poll()` shows `IN` (QNX 8.0 sets no `HUP` here) | If `NO`, turn on the hang-up sweep (`AE_QNX_SWEEP_MS`). |
| P5 | Do pipes work the same way? | `pulse yes` for data and for writer close | Valkey talks to child processes over pipes. |
| P6 | Can one event serve two sockets? | both arms accepted; QNX 8.0 sends `2` pulses, one per socket | Many fds will share one event. |
| P7 | Does arming twice give two pulses? | `1 pulse(s)` | Re-arming a busy fd is harmless. |
| P9 | Does `TimerTimeout()` with a NULL time mean "do not block"? | `Connection timed out` (ETIMEDOUT) after a few microseconds | The backend uses it for zero-timeout waits. |
| P10 | Does `poll()` cancel an arm? | `0 pulse(s)` | Every fd that `poll()` checks must be armed again. |
| P11 | Do events bound to an anchor work? | P11a to P11c print `1`, P11d prints `2`; P11e prints `0` | Decides the default binding (next step). |

P9 also tries a time of 0 and says whether that blocks. The backend never relies on that case; it passes NULL instead.

> aside negative
>
> P10 is the surprise for anyone coming from Linux: QNX `poll()` cancels the `ionotify()` arms on the fds it checks. Mixing the two on one fd only works if you re-arm after every `poll()`.

Checkpoint: you can arm a socket, wait for its pulse with a timeout, and you have a probe log that tells you which QNX facts hold on your target.

## The 256-event limit and buckets
Duration: 6:00

`MsgRegisterEvent()` is capped per process by `RLIMIT_SIGEVENT_NP` (see [`getrlimit()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/g/getrlimit.html)). The default is 256, which is also the hard limit, and raising it needs the `PROCMGR_AID_RLIMIT` ability (see [`procmgr_ability()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/procmgr_ability.html)). So the backend never tries to raise it. Probe P8 prints the soft and hard values and how many registrations succeed before the call fails.

Valkey wants `maxclients + 128` descriptors, far more than 256 events. So fds share events:

- The backend registers some number of events, `nbuckets`, and gives each one a bucket number as its pulse value.
- fd `n` uses bucket `n % nbuckets`.
- 32 events are left free for the rest of the process (libc, timers, modules, other loops).

```c
    int used = __atomic_load_n(&aeQnxEventsInUse, __ATOMIC_RELAXED);
    long want = (long)aeQnxEventBudget() - AE_QNX_SIGEVENT_RESERVE - used;
    if (want < AE_QNX_MIN_BUCKETS) want = AE_QNX_MIN_BUCKETS;
    if (want > setsize) want = setsize;
    if (want < 1) want = 1;

    state->bucket_ev = zcalloc(sizeof(struct sigevent) * want);
    state->bucket_hit = zcalloc(want);
    state->hits = zcalloc(sizeof(int) * want);
    for (long b = 0; b < want; b++) {
        struct sigevent *ev = &state->bucket_ev[b];
        SIGEV_PULSE_INT_INIT(ev, state->coid, SIGEV_PULSE_PRIO_INHERIT, AE_QNX_PULSE_CODE, (int)b);
        if (MsgRegisterEvent(ev, bucket_server) == -1) break;
        state->nbuckets++;
    }
```

With the default limit, the main loop gets 256 - 32 - 1 = 223 buckets; the extra 1 is the pipe event described below. With `maxclients 3900`, Valkey asks for 4028 slots, so each bucket covers about 18 fds.

Probe P4 checks that `io-sock` delivers the pulse value unchanged (`P4 pulse value as sent: unchanged`). The bucket number depends on that.

### A pulse is a hint

A pulse says "something in bucket 17 happened". It does not say which fd. So for every pulsed bucket, the backend asks each armed fd of that bucket again, with the same call that armed it:

```c
    met = ionotify(fd, _NOTIFY_ACTION_POLLARM, conds, aeQnxEventOf(state, fd));
```

`_NOTIFY_ACTION_POLLARM` returns the conditions that already hold and arms the fd only if none does. So one message to `io-sock` both gives the truth and renews the arm. A closed peer shows up as the input condition, so hang-ups need no extra call (`probes/ionotify_semantics.c` (`evidence/vm/ionotify-semantics.txt`) checks what `io-sock` reports for a close, a reset and a refused connect). A stale or stray pulse costs one such check of its bucket and reports nothing.

The first version of this backend did the check with a zero-timeout `poll()` over the bucket and then armed every polled fd again, because QNX `poll()` cancels the arms on the fds it checks (probe P10). With busy and idle clients sharing buckets that meant 5.3 arm calls and 5.3 polled fds for every event that fired (counters in `evidence/vm/slow-corner-v1-v2-stats.txt`); the single call above makes 2.5 calls per event and no `poll()`.

This "check only what pulsed" idea comes from the qnx-async-rust selector for mio and tokio ([PsychoPunkSage/qnx-async-rust](https://github.com/PsychoPunkSage/qnx-async-rust)). `ae_qnx.c` applies the same lesson to a C event loop.

### Busy fds and quiet fds

With 3000 idle clients and a few busy ones in the same buckets, every pulse of a busy client would check its idle neighbors too. So when fds must share buckets, a quarter of the buckets hold quiet fds and the rest hold busy ones. An fd starts quiet, becomes busy the second time it fires (a client that sends one request after it connects and then idles stays quiet), and turns quiet again after 32 checks in a row found nothing. Arming an fd replaces its previous arm, so an fd can change buckets at any time.

### Binding events to a server

QNX docs call `_NTO_REGEVENT_ALLOW_ANY_SERVER` (register an event that any server may deliver) not recommended. So by default `ae_qnx.c` binds each event to one server through an **anchor**: a descriptor kept open only so an event can be registered against its server.

- An unconnected `AF_INET` socket. All bucket events are registered against it, and `io-sock`, which serves every socket, may then deliver them for any socket.
- The read end of a pipe of its own. One shared pipe event, with its own pulse code, is registered against it.

```c
static int aeQnxOpenAnchors(aeApiState *state) {
    int p[2];

    state->sock_anchor = socket(AF_INET, SOCK_STREAM, 0);
    if (state->sock_anchor == -1) return -1;
    fcntl(state->sock_anchor, F_SETFD, FD_CLOEXEC);
    if (pipe(p) == -1) return -1;
    close(p[1]);
    state->pipe_anchor = p[0];
    fcntl(state->pipe_anchor, F_SETFD, FD_CLOEXEC);
    return 0;
}
```

Each fd is routed with `fstat()` when it gets its mask: a socket uses its bucket event, a FIFO uses the pipe event, and anything else is refused with `ENOTSUP`, the way `epoll` refuses regular files.

```c
    struct stat st;

    if (fstat(fd, &st) == -1) return -1;
    if (S_ISSOCK(st.st_mode)) return 0;
    if (S_ISFIFO(st.st_mode)) return AE_QNX_PIPE;
    errno = ENOTSUP;
    return -1;
```

Probe P11 checks this design on the target. If it shows that binding does not work there, build with `-DAE_QNX_ANY_SERVER=1`. That registers every event with `_NTO_REGEVENT_ALLOW_ANY_SERVER`, and because a pulse is only a hint, a forged pulse then costs one extra `poll()` and nothing else.

Checkpoint: you know why fds share events, how an fd maps to its bucket, why every pulse is followed by a `poll()`, and how events are bound to `io-sock` and the pipe server.

## Write the backend
Duration: 15:00

Open `src/ae_qnx.c`. It follows five rules, written at the top of the file:

1. A pulse is a hint; asking each armed fd of the pulsed bucket again with `ionotify(POLLARM)` is the truth, and it re-arms the fd.
2. Registered events are scarce, so fds share them in buckets.
3. Busy fds and quiet fds do not share buckets.
4. Each registered event is bound to one server through an anchor.
5. Valkey's high-priority loop is a second state whose pulses arrive on the main state's channel.

### Add and delete: record, do not arm

`aeApiAddEvent()` only records the mask and queues the fd. Arming is lazy: if handlers change an fd's mask several times in one loop iteration, that collapses into a single `ionotify()` call.

```c
static int aeApiAddEvent(aeApiState *state, int fd, int curr_mask, int add_mask) {
    if (fd >= state->setsize) {
        errno = ERANGE;
        return -1;
    }
    /* A descriptor is routed when it first gets a mask; aeApiDelEvent()
     * clears the mask before the fd can be closed and its number reused.
     * The busy flag is kept: a number that is reused belongs to a client
     * that comes and goes, and a wrong guess is corrected by rule 3. */
    if (state->mask[fd] == 0) {
        int route = aeQnxRoute(fd);
        if (route == -1) return -1;
        state->flags[fd] = (state->flags[fd] & ~AE_QNX_PIPE) | route;
        if (route) state->flags[fd] &= ~AE_QNX_BUSY;
    }
    state->mask[fd] = (curr_mask | add_mask) & (AE_READABLE | AE_WRITABLE);
    /* An arm in flight that already covers the new mask is enough. */
    if (state->mask[fd] & ~state->armed[fd]) aeQnxQueueRearm(state, fd);
    return 0;
}
```

`aeApiDelEvent()` clears bits and does not disarm. If an old arm fires later, its pulse costs one check of the bucket and reports nothing.

### Poll, part 1: arm what is queued

At the start of `aeApiPoll()`, every queued fd is armed with one call, `aeQnxCheck()`. If POLLARM says a condition already holds, or the call fails, the fd goes straight to the ready list.

```c
static int aeQnxCheck(aeApiState *state, int fd) {
    int mask = state->mask[fd];
    int conds = aeQnxConditions(mask);
    int met, found = 0;

    do {
        met = ionotify(fd, _NOTIFY_ACTION_POLLARM, conds, aeQnxEventOf(state, fd));
    } while (met == -1 && errno == EINTR);
    if (met == -1) {
        found = mask;
    } else {
        if (met & _NOTIFY_COND_INPUT) found |= AE_READABLE;
        if (met & _NOTIFY_COND_OUTPUT) found |= AE_WRITABLE;
        found &= mask;
    }
    if (found == 0) {
        state->armed[fd] = mask;
        return 0;
    }
    state->armed[fd] = 0;
    /* ... put fd on the ready list with what was found ... */
    return 1;
}
```

A call that fails counts as ready for everything asked: the handler then runs, and its `read()` or `write()` reports the error, as with `POLLERR`.

### Poll, part 2: wait and drain

If some fd is already ready, the loop does not sleep. Otherwise it waits up to the timeout `ae.c` passed in. The wait is `TimerTimeout()` on `CLOCK_MONOTONIC` followed by `MsgReceivePulse()`:

```c
static int aeQnxReceive(aeApiState *state, const uint64_t *ns) {
    struct _pulse pulse;

    if (ns != NULL) {
        /* A NULL time makes the next receive fail with ETIMEDOUT at once
         * when nothing is queued. */
        if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, *ns ? ns : NULL, NULL) == -1)
            panic("aeApiPoll: TimerTimeout, %s", strerror(errno));
    }
    if (MsgReceivePulse(state->chid, &pulse, sizeof(pulse), NULL) == -1) {
        if (errno == ETIMEDOUT || errno == EINTR) return 0;
        panic("aeApiPoll: MsgReceivePulse, %s", strerror(errno));
    }
    aeQnxMarkHit(state, &pulse);
    return 1;
}
```

Passing `ns == NULL` blocks with no timeout. A pointer to 0 becomes a NULL time, which means "do not block" (probe P9). After one pulse arrives, the loop drains any others already queued, without blocking. `aeQnxMarkHit()` records each pulsed bucket once.

### Poll, part 3: check the pulsed buckets

Every armed fd of a pulsed bucket is asked again. The fds of a bucket are a stride through the fd space, and a busy bucket only holds busy fds:

```c
static void aeQnxScanBucket(aeApiState *state, int b, int maxfd) {
    int busy = b >= state->nquiet;
    int step = busy ? state->nbuckets - state->nquiet : state->nquiet;

    if (maxfd >= state->setsize) maxfd = state->setsize - 1;
    for (int fd = busy ? b - state->nquiet : b; fd <= maxfd; fd += step) {
        int flags = state->flags[fd];
        if (!state->armed[fd] || (flags & AE_QNX_PIPE) || !(flags & AE_QNX_BUSY) != !busy) continue;
        if (aeQnxCheck(state, fd)) continue;
        if (busy && ++state->quiet[fd] >= AE_QNX_DEMOTE_SCANS) {
            /* Quiet for long enough: move it to a quiet bucket. */
            state->flags[fd] &= ~AE_QNX_BUSY;
            state->quiet[fd] = 0;
            aeQnxCheck(state, fd);
        }
    }
}
```

Then every fd on the ready list becomes an `ae` event, and is queued so the start of the next round arms it again or finds it still ready:

```c
    for (int i = 0; i < state->nready; i++) {
        int fd = state->ready[i];
        int mask = state->rmask[fd] & state->mask[fd];

        state->flags[fd] &= ~AE_QNX_READY;
        state->rmask[fd] = 0;
        if (state->mask[fd] == 0) continue;
        aeQnxQueueRearm(state, fd);
        if (mask == 0) continue;
        fired[numevents].fd = fd;
        fired[numevents].mask = mask;
        numevents++;
        if (state->flags[fd] & AE_QNX_BUSY) {
            state->quiet[fd] = 0;
        } else if (state->nquiet != state->nbuckets && !(state->flags[fd] & AE_QNX_PIPE)) {
            /* Rule 3: for a quiet fd, quiet[] counts how often it has fired. */
            if (++state->quiet[fd] >= AE_QNX_PROMOTE_FIRES) {
                state->flags[fd] |= AE_QNX_BUSY;
                state->quiet[fd] = 0;
            }
        }
    }
```

### Why this is level-triggered

`ionotify()` arms are one-shot, but `ae` needs level-triggered behavior. The re-queue in the loop above provides it. Every reported fd is armed again at the start of the next round. If a handler left data unread, POLLARM returns the INPUT bit at once instead of arming (probe P2), the fd goes back on the ready list, and the loop does not sleep. Nothing that became ready in between is lost.

### The high-priority loop

Valkey 9.2 can run a second, high-priority event loop for clients in `priority-subnets`. `ae.c` asks the backend for a descriptor that stands for that loop's readiness and registers it in the main loop. No descriptor stands for a QNX channel, so `aeApiGetPollFd()` hands out the second state's anchor socket as a token. When the main state is later given that token in `aeApiAddEvent()`, it links the two states: it registers the second state's events again so that their pulses, under their own pulse code, arrive on the main channel. The main loop then wakes for high-priority traffic and reports the token as readable. With that, Valkey no longer logs that event prioritization is unsupported, and upstream's own tests for the feature pass.

The link brings one more rule. With `io-threads`, `ae.c` can hand the main poll to an IO thread while the main thread polls the high-priority state. The two states now share one channel, so if both polls ran at once, one could take a pulse meant for the other, and that client would not be woken. Linked states therefore share one mutex, taken around the whole of `aeApiPoll()`. Both polls that can overlap use a zero timeout, so neither waits long for the other. Valkey creates the high-priority state at startup even without `priority-subnets`, so this applies to every server that uses `io-threads`.

The last function, `aeApiName()`, returns `"qnx"`.

### Hook it into `ae.c`

Patch `0002-ae-qnx-backend.patch` adds the file and puts it ahead of the other backends in `src/ae.c`:

```c
#ifdef HAVE_QNX_IONOTIFY
#include "ae_qnx.c"
#else
```

`src/config.h` sets `HAVE_QNX_IONOTIFY` only when `__QNX__` is defined.

One more porting note from patch 0001: `accept4()` has no QNX 8.0 library page, so the port leaves `HAVE_ACCEPT4` off. Valkey's `anet.c` then uses `accept()` followed by `fcntl()` to set the flags.

Build the patched server for the target:

```bash
make qnx
```

Checkpoint: you can trace one fd from `aeApiAddEvent()` through arm, pulse, check and re-arm, and you have a patched `valkey-server` built for QNX.

## Test it without a QNX target, then on one
Duration: 8:00

### On your laptop: `make test`

`make test` runs on a Mac or Linux host. Among other checks, it builds `ae_qnx.c` against **qnxsim** (`tests/qnxsim/`), a small user-space model of the QNX calls the backend makes, built on the host's `poll()`. Then it runs the `ae` conformance suite and the unit tests from `patches/0000-ae-file-event-unit-tests.patch` over that model, and runs the probe over it too.

```bash
make test
```

What to look for: one `PASS` or `FAIL` line per check. Any `FAIL` names the check that broke.

Be clear about what this proves. The model proves the bookkeeping: masks, buckets, queues, re-arming, and timeouts all line up. It does not prove QNX behavior. The model only does what the probe is meant to confirm, so the probe on a real target is what proves QNX behavior.

> aside positive
>
> A lesson from building the model: one test was flaky because the model's clock had only microsecond resolution while Valkey's timer clock had nanosecond resolution. A timed wait could end up to 999 ns before the timer was due, so the loop woke, found no timer ready, and went around again. The fix was a nanosecond clock in the model. A simulated kernel's clock must be at least as fine as the program's.

### On the target

1. Build the target test programs and the bundle, copy it over, and unpack it as in the "See the problem" step:

   ```bash
   make qnx-tests
   make bundle
   ```

2. On the target, from the unpacked `qnx-x86_64` folder, run the on-target checks:

   ```bash
   sh run_vm_tests.sh
   ```

   This runs the probe, the conformance suite and the unit tests against the real `ae_qnx.c`, checks that the stock select build fails at the default `maxclients`, and starts the patched server. Results land in `./evidence/`, with one PASS or FAIL line per check in `./evidence/summary.txt`.

3. Start the patched server and confirm the backend:

   ```bash
   ./valkey-server --port 6379 &
   ./valkey-cli -p 6379 info server | grep multiplexing_api
   ```

   What to look for: `multiplexing_api:qnx`, with the default `maxclients` (10000 when you start it as root), and no log line saying that event prioritization is unsupported.

4. Run Valkey's own Tcl test suite from the host against the target, in external-server mode (the tests connect to a server that is already running instead of starting their own). From the Valkey source tree on the host:

   ```bash
   ./runtest --host <target-ip> --port 6379 --tags -slow
   ```

   Some tests need to restart the server or read its log, and external mode skips them. A few others quietly assume that the server runs on the test client's own machine: they connect to `::1`, occupy a local port and expect the server to trip over it, or tell clients apart by source address. Through a NAT to a guest those end the whole run with an exception. `scripts/tcl-external.sh` in the repo leaves them out and runs the same selection against a Linux server, so you can compare two counts. For each failure that remains, run the same test against a stock build on your host. A test that fails in both places is not a QNX problem.

   What we recorded: 3276 passed and 0 failed on QNX; 3278 passed and 0 failed on Linux with the same selection (two tests run only with jemalloc). The first QNX run had nine failures, and none was in the event loop: five were `INCRBYFLOAT`-family tests, because QNX's `printf("%.17Lf")` prints 17179869185.5 as 17179869185.499999999999 (`probes/longdouble.c` shows it in isolation; patch 0001 now formats the number with exact integer arithmetic); two compared an absolute expiry time with the test client's clock, which is why `scripts/tcl-external.sh` steps the guest's clock to the client's before and during the run (`tools/clocksync.sh`); two had `valkey-cli` write a file into the server's directory, which the test client then renames, so `scripts/tcl-cli-proxy.sh` runs those two cli calls on the guest.

### What only the target could teach

The model cannot know what it was not told. Running the real server on QNX found problems that had nothing to do with the event loop, and most took a small probe program to pin down:

| Symptom on QNX | Cause | Fix in the port |
| --- | --- | --- |
| The server crashed at startup | `gettimeofday(NULL, &tz)` crashes on QNX | read `timezone` instead |
| `--daemonize yes` hung | a mutex locked before `fork()` cannot be unlocked by the child (`EPERM`) | create the lock again in the child |
| A save died with signal 32 as soon as a value was long enough to compress | the main thread's stack is 512 KB, and the compressor keeps a 512 KB table on it | link with `-Wl,-z,stack-size=8388608` |
| The 3900-client check stopped near 3600 on a 2 GB guest | io-sock sizes its socket table from the RAM | give the guest 4 GB |
| Five Tcl tests returned `17179869185.499999999999` for 17179869185.5 | `printf("%.17Lf")` in QNX's libc is only exact to about 21 digits | format the `long double` with exact integer arithmetic (`ld2stringFixed17()`) |
| An upstream unit test failed with an empty list | QNX's `rand()` returns 0 right after `srand(0)` | return NULL from `lpNextRandom()` when nothing remains |

The stack and the `printf` problems were found by Valkey's own test suite, the socket table by the idle-client check, and the `rand()` one by upstream's own unit-test binary, not by anything written for the backend. Run the big, boring, upstream tests on the target early.

> aside negative
>
> One thing on the guest is not ours and not fixable here: with two virtual CPUs, `io-sock` can deadlock inside its own timer code under sustained loopback load, and the guest's network stops. It happens with stock `select()` Valkey and with a program that has no Valkey in it at all. Set `sysctl net.inet.tcp.per_cpu_timers=0` after every boot (`bench/run_vm_tests.sh` and `bench/run_ab.sh` do) and read `evidence/vm/hang/README.md` for the proof.

Checkpoint: the host gate passes over qnxsim, and on the target you have a probe log, `evidence/summary.txt`, and a Tcl pass count you can explain.

## Measure it fairly
Duration: 6:00

A fair comparison changes one thing. Here the only difference is the event loop:

- **QNX**: the patched `valkey-server`, using `ae_qnx.c`.
- **SEL**: stock `select()` rebuilt with `FD_SETSIZE=4096` (`valkey-server-sel4096`), so it can also run with `maxclients 3900`.

Both run on the same target, with the same flags, in the same run. `bench/run_ab.sh` runs them back to back for each setting and flips the order every repetition, so drift on the host hits both sides alike. Each run opens a number of quiet idle connections with `idlehold`, then drives `SET` and `GET` with `valkey-benchmark` and reads the server's own CPU time.

On the target, from the bundle folder (the sysctl is set by the script too):

```bash
sh run_ab.sh
```

The defaults are 5 repetitions; 0, 100, 1000 and 3000 idle clients; 1, 50 and 500 active clients; and pipeline depths 1 and 16. The script writes the ratios, QNX divided by SEL for each setting, to `evidence/ab/ratios.csv`. It also keeps the raw rows and medians (`runs.csv`, `medians.csv`) for your own checks; those hold absolute numbers and are not published.

### Why ratios only

The target is a virtual machine. Its absolute numbers depend on the host CPU, the hypervisor and whatever else the host is doing, so they cannot be compared with anyone else's. A ratio between two builds measured on the same guest in the same run cancels most of that out. So this codelab reports only ratios, QNX divided by SEL.

All numbers in this step come from one QNX 8.0 x86_64 guest under QEMU/KVM, measured on 2026-12-01 with 5 repetitions, with that one guest running on an otherwise idle PC (QNX 8.0 x86_64 under QEMU 10.2.1 with KVM inside WSL2; not hardware). Each cell is QNX divided by SEL, and each range covers `SET` and `GET` at pipeline depths 1 and 16:

| Idle clients | Active clients | Throughput | p99 latency | Server CPU per request |
|---|---|---|---|---|
| 0 | 1 | 0.88 to 0.98 | 0.95 to 1.11 | 0.85 to 0.93 |
| 0 | 50 | 0.79 to 0.96 | 0.93 to 1.37 | 1.16 to 1.35 |
| 0 | 500 | 0.85 to 1.17 | 1.07 to 1.16 | 1.16 to 1.70 |
| 100 | 1 | 0.93 to 0.97 | 0.91 to 1.00 | 0.88 to 0.94 |
| 100 | 50 | 0.68 to 0.84 | 1.14 to 1.26 | 1.15 to 1.57 |
| 100 | 500 | 0.71 to 0.84 | 1.01 to 1.73 | 1.27 to 1.91 |
| 1000 | 1 | 3.69 to 4.03 | 0.29 to 0.31 | 0.65 to 0.78 |
| 1000 | 50 | 0.71 to 1.14 | 0.68 to 1.75 | 1.20 to 1.82 |
| 1000 | 500 | 0.65 to 0.79 | 1.03 to 1.54 | 1.26 to 1.85 |
| 3000 | 1 | 9.52 to 10.60 | 0.11 to 0.12 | 0.43 to 0.59 |
| 3000 | 50 | 1.18 to 1.61 | 0.59 to 4.38 | 1.28 to 1.90 |
| 3000 | 500 | 0.65 to 0.77 | 1.22 to 2.23 | 1.29 to 1.92 |

For latency and CPU, a ratio below 1 favors the QNX backend; for throughput, a ratio above 1 does.

The table has two halves, and both are the lesson. With one active client among thousands of idle ones, the QNX backend serves 9.52 to 10.60 times the requests at 3000 idle (and 3.69 to 4.03 times at 1000): `select()` scans every idle fd on every call, while the QNX backend checks only the bucket that pulsed. With hundreds of busy clients on top of thousands of idle ones, it is slower, 0.65 to 0.77 of the throughput at 500 active and 3000 idle.

Why: this is measured, not guessed. `probes/notify_cost.c` times what one readiness question costs per fd on the guest: about 0.3 microseconds for `select()` and `poll()`, and 7.1 to 7.3 for one `ionotify()` call, because each `ionotify()` is a message to `io-sock`. A stats build of the backend (`-DAE_QNX_STATS=1`) then shows that at 500 busy clients and pipeline 1 the loop spends 43% of the time it is awake inside `ionotify()`. One tuning helped and is in the code: a quiet fd has to fire twice before it moves to a busy bucket, because the idle clients all send one request when they connect, and with promotion on the first fire they had all become busy and cost 96,000 wasted checks (at pipeline 16, in a comparison of the two builds on the same guest, `GET` went from 0.41 to 0.80 of `select()`). The rest of the gap is the price of asking the resource manager once per fd.

> aside negative
>
> Do not compare these ratios with numbers from a different machine or operating system. They describe two event loops on one guest, nothing more.

Checkpoint: you have `evidence/ab/ratios.csv`, and you can say where your backend wins and where it loses.

## Wrap-up
Duration: 2:00

You ported a Linux event loop to QNX 8.0 without `select()`:

- You saw stock Valkey stop at 127 clients because `FD_SETSIZE` is 256.
- You used `ionotify()` and pulses to learn when sockets are ready, and the probe to check each QNX behavior you depend on.
- You shared 223 registered events among thousands of fds, kept busy and idle fds in different buckets, and treated every pulse as a hint checked by one `ionotify(POLLARM)` per armed fd.
- You made one-shot arms behave as level-triggered by arming every reported fd again.
- You tested the bookkeeping on a laptop over qnxsim, then the real behavior on a QNX target, and compared the two backends by ratio on the same guest.

### Where the work goes next

The backend and its tests are proposed to [valkey-io/valkey](https://github.com/valkey-io/valkey), and the build support to [qnx-ports/build-files](https://github.com/qnx-ports/build-files).

### Try it on another server

Pick another Linux server that ships its own event loop with an `epoll` backend. Look for the file that wraps `epoll`, check which behavior its callers expect (level-triggered or one-shot), and apply the same five rules.

Checkpoint: you know what the port does, how it was checked, and where to take the same approach next. For more on the server side of `ionotify()`, read [Handling ionotify() in a resource manager](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.resmgr/topic/messages_HANDLING_ionotify.html).
