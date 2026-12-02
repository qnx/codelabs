id: qmp-typed-services-qnx-message-passing
title: Typed Services over QNX Native Message Passing with qmp
summary: Describe a service in Protobuf, generate C bindings with qmp, and run it on a Raspberry Pi 5 over MsgSend, pulses and registered events, with priority inheritance you can watch in pidin.
categories: IPC & Real-Time
tags: intermediate
platforms: Raspberry Pi 5
published: 2026-12-02
featured: false
status: published
authors: Mikhail Tsukerman
feedback_link: https://github.com/qnx/codelabs/issues

# Typed Services over QNX Native Message Passing with qmp

## Overview
Duration: 3:00

QNX message passing is synchronous, carries the caller's priority into the server and needs
no broker. Writing a service on top of it by hand still means designing message layouts,
checking sizes, handling timeouts and dead peers, and inventing a way to send events back to
clients.

[qmp](https://github.com/miketsukerman/qmp) is an open-source (Apache-2.0) project that
generates that layer for you. You describe a service in a `.proto` file, and a `protoc`
plugin turns it into C11 structs, client stubs and a server table whose transport is
`MsgSendv`, `MsgReceivev` and `MsgReplyv`. Protobuf is used as a schema language only:
nothing is serialized, the payloads are fixed-layout structs.

In this codelab you run a small "robot joint" service, write your own client for it, and
move both to a Raspberry Pi 5 without changing a line of the service code.

### What you'll build

- A service with two-way methods, a one-way method and two topics, defined in one `.proto` file
- Your own C client that calls the service and subscribes to a topic
- The same binaries cross-compiled for QNX 8.0 and running on a Raspberry Pi 5

### What you'll learn

- How a method call maps to one `MsgSendv`, and how to see the server thread run at the caller's priority
- Why a QNX server never sends to its clients, and how topics work with pulses and `MsgDeliverEvent` instead
- How kernel timeouts, unblock pulses and disconnect pulses keep a service alive when a client or the server is killed
- How to inspect and call a running service from the shell with `qmpctl`
- How to demonstrate priority inversion over sockets and its absence over message passing

### What you'll need

- A Linux host (the steps were written on Ubuntu 24.04)
- [QNX SDP 8.0](https://www.qnx.com/products/everywhere/) installed on the host, with a QNX Everywhere license
- A Raspberry Pi 5 running the [Quick Start Target Image](https://www.qnx.com/developers/docs/qnxeverywhere/com.qnx.doc.target_images/topic/qsti/intro.html), reachable from the host over SSH
- Basic C, and a rough idea of what `MsgSend`, `MsgReceive` and `MsgReply` do

> aside positive
>
> The first half of the codelab runs on the Linux host alone, so you can start before the board is set up.

---

## Build qmp on the Host
Duration: 10:00

The runtime core is portable C11. On Linux it runs over a Unix domain socket transport, which is
enough to develop and test a service before it goes to the target.

1. Install the build tools:

    ```bash
    sudo apt-get install -y build-essential cmake ninja-build python3 python3-pip python3-venv protobuf-compiler
    ```

2. Clone the repository and install the code generator into a virtual environment:

    ```bash
    git clone https://github.com/miketsukerman/qmp && cd qmp
    python3 -m venv .venv && . .venv/bin/activate
    pip install -e codegen
    ```

3. Configure and build. The first configure downloads GoogleTest and a JSON library, so it needs network access once.

    ```bash
    cmake --preset host-debug
    cmake --build build/host-debug
    ```

4. Check the result with the self-test of the example server. It starts the service and a client in one process:

    ```bash
    build/host-debug/examples/joint_demo/qmp_joint_server --selftest
    ```

    The last line starts with `selftest: seq=1 position=0.50 mode=stopped`.

All later steps assume that your shell is in the `qmp` directory and that the virtual
environment is active.

---

## Describe the Service
Duration: 7:00

Open `idl/examples/demo/joint/v1/joint.proto`. This file is the whole interface of the
example service. A shortened version:

```proto
syntax = "proto3";
package demo.joint.v1;

import "uprotocol/uoptions.proto";   // Eclipse uProtocol service options
import "qmp/options.proto";          // qmp bounds and modes

message SetTargetRequest {
  float position_rad = 1;
  float max_velocity = 2;
}

message SetTargetReply {
  int32 result = 1;
}

message JointState {
  uint64 seq = 1;
  uint64 timestamp_ns = 2;
  float position_rad = 3;
  float velocity = 4;
  string mode = 5 [(qmp.max_len) = 16];   // every string, bytes and repeated field is bounded
}

message Empty {}

service Joint {
  option (uprotocol.service_id) = 0x0101;
  option (uprotocol.service_name) = "demo.joint.Joint";
  option (uprotocol.service_version_major) = 1;
  option (uprotocol.service_version_minor) = 0;

  option (uprotocol.publish_topic) = { id: 0x8001 name: "StateChanged" message: "JointState" };
  option (qmp.topic_mode) = { topic_id: 0x8001 mode: MODE_LATEST };

  option (uprotocol.publish_topic) = { id: 0x8002 name: "StateLog" message: "JointState" };
  option (qmp.topic_mode) = { topic_id: 0x8002 mode: MODE_QUEUE depth: 8 };

  rpc SetTarget(SetTargetRequest) returns (SetTargetReply) { option (uprotocol.method_id) = 0x0001; }
  rpc Stop(Empty) returns (Empty) { option (uprotocol.method_id) = 0x0002; option (qmp.oneway) = true; }
  rpc GetState(Empty) returns (JointState) { option (uprotocol.method_id) = 0x0003; }
}
```

Three things are worth noticing.

**Identity comes from Eclipse uProtocol options.** The service id, the instance and the major
version become the name the server registers on QNX: `/dev/name/local/qmp/0101-0000/v1`. You
never type that path. Client and server derive it from the same three numbers.

**Every field has a bound.** A fixed-layout struct cannot hold an unbounded string, so the
generator rejects one. Try it: remove `[(qmp.max_len) = 16]`, run `cmake --build build/host-debug`
and read the error, which names the file, the line and the field. Put the option back afterwards.

**Topics declare how they lose data.** `MODE_LATEST` keeps one sample and a slow subscriber
skips to the newest. `MODE_QUEUE` keeps a ring of `depth` samples and a slow subscriber replays
them in order. In both modes every lost update is counted and reported to the subscriber.

| Allowed | Rejected |
|---------|----------|
| scalars, enums, nested messages, `string` and `bytes` with `qmp.max_len`, `repeated` with `qmp.max_count` | `map<>`, `oneof`, `Any`, unbounded fields, proto2, streaming rpc, recursive messages |
| method ids `0x0000` to `0x7FFF`, topic ids `0x8000` to `0xFFFF` | duplicate or out-of-range ids, a one-way method with a non-empty reply |

---

## Read the Generated Bindings
Duration: 5:00

The build already ran the generator. Its CMake entry is one line:

```cmake
qmp_add_service(NAME joint_demo PROTO ${PROJECT_SOURCE_DIR}/idl/examples/demo/joint/v1/joint.proto)
```

The output is in `build/host-debug/gen/joint_demo/`:

| File | Content |
|------|---------|
| `joint.qmp.h`, `joint.qmp.c` | C11 structs, client stubs, the server ops table |
| `joint.qmp.hpp` | A C++17 proxy and skeleton over the same structs |
| `joint.reflect.json` | The interface as data, also embedded in the binary for tools |

Open `joint.qmp.h` and find `JointState`:

```c
#define DEMO_JOINT_V1_JOINT_UURI         "/101/1"
#define DEMO_JOINT_V1_JOINT_QNX_PATH     "qmp/0101-0000/v1"

typedef struct demo_joint_v1_JointState_mode_t {
    uint16_t len;
    char data[16];
} demo_joint_v1_JointState_mode_t;

typedef struct demo_joint_v1_JointState {
    uint64_t seq;                                /* 0   field 1 */
    uint64_t timestamp_ns;                       /* 8   field 2 */
    float position_rad;                          /* 16  field 3 */
    float velocity;                              /* 20  field 4 */
    demo_joint_v1_JointState_mode_t mode;        /* 24  field 5 */
    uint8_t _pad0[6];                            /* explicit padding, zeroed */
} demo_joint_v1_JointState;                      /* 48 bytes, align 8 */

QMP_STATIC_ASSERT(sizeof(demo_joint_v1_JointState) == 48, "layout");
QMP_STATIC_ASSERT(offsetof(demo_joint_v1_JointState, mode) == 24, "layout");
```

The generator computes the layout and the compiler then proves it with static assertions. A
client and a server built from the same `.proto` cannot disagree about a byte, in C or in C++.
This struct is what travels in the message: a 24-byte qmp header as the first IOV and the
struct as the second.

The server side is an **ops table**, one function pointer per method:

```c
typedef struct demo_joint_v1_Joint_ops {
    int (*SetTarget)(void *ctx, qmp_req_t *req,
                     const demo_joint_v1_SetTargetRequest *in,
                     demo_joint_v1_SetTargetReply *out, int32_t *status);
    int (*Stop)(void *ctx, const qmp_req_info_t *info);          /* one-way */
    int (*GetState)(void *ctx, qmp_req_t *req,
                    demo_joint_v1_JointState *out, int32_t *status);
    /* ... */
} demo_joint_v1_Joint_ops;
```

---

## Look at the Server
Duration: 7:00

The example server is `examples/joint_demo/joint_server.c`. Stripped of logging and options, a
handler and the start-up code look like this:

```c
#include <qmp/qmp_server.h>
#include "joint.qmp.h"

typedef struct { float position_rad; uint64_t seq; } joint_model_t;

/* Runs on a qmp worker thread, at the caller's priority on QNX. */
static int on_set_target(void *ctx, qmp_req_t *req,
                         const demo_joint_v1_SetTargetRequest *in,
                         demo_joint_v1_SetTargetReply *out, int32_t *status) {
    joint_model_t *m = ctx;
    (void)req;
    if (in->max_velocity <= 0.0f) {
        *status = QMP_UCODE_INVALID_ARGUMENT;    /* an application error, not an errno */
        return QMP_HANDLED;
    }
    m->position_rad = in->position_rad;
    m->seq++;
    out->result = 0;
    return QMP_HANDLED;                          /* the runtime replies with *out and *status */
}

#define NTHREADS 2
/* All storage is provided by the caller. Nothing is allocated after start-up. */
static uint64_t g_workbuf[QMP_SERVER_WORKBUF_SIZE(DEMO_JOINT_V1_JOINT_MAX_MSG_SIZE, NTHREADS) / 8 + 1];
static uint64_t g_topicbuf[DEMO_JOINT_V1_JOINT_TOPIC_STORAGE_SIZE / 8 + 1];

int main(void) {
    joint_model_t model = {0};
    demo_joint_v1_Joint_ops ops = {0};
    ops.SetTarget = on_set_target;

    qmp_server_cfg_t cfg = {.nthreads = NTHREADS,
                            .workbuf = g_workbuf, .workbuf_size = sizeof(g_workbuf),
                            .topicbuf = g_topicbuf, .topicbuf_size = sizeof(g_topicbuf)};
    qmp_server_t server;
    if (qmp_server_init(&server, &cfg) != EOK) return 1;
    if (demo_joint_v1_Joint_register(&server, 0, &ops, &model) != EOK) return 1;
    return qmp_server_run(&server) == EOK ? 0 : 1;
}
```

On QNX, `register` calls `name_attach()` and `run` starts the workers, which block in
`MsgReceivev` on one channel. Before your handler is called, the runtime has already checked
the header, the major version, the payload size and the bounds of every string and array.

qmp keeps two kinds of failure apart, and you will meet both in the next step:

- **The call did not complete.** The client's function returns an errno: `ETIMEDOUT`,
  `ESRCH` when the server died, `ENOENT` for an unknown method, `EACCES` when an access check
  refused it. On QNX this travels as `MsgError`.
- **The handler said no.** The call returns `EOK` and `*status` carries an application code.
  By convention it is a uProtocol `UCode`, such as `INVALID_ARGUMENT`.

Start the server in a terminal and leave it running. `--publish-ms 50` makes it publish
the joint state on both topics every 50 ms.

```bash
export QMP_UDS_DIR=/tmp/qmp-uds && mkdir -p $QMP_UDS_DIR     # where the host transport keeps its sockets
build/host-debug/examples/joint_demo/qmp_joint_server --publish-ms 50
```

---

## Write Your Own Client
Duration: 10:00

Now write a client from scratch. It makes one successful call and one that the handler
refuses, then subscribes to the `StateChanged` topic and prints five updates.

1. Create `examples/joint_demo/my_client.c`:

    ```c
    #include <errno.h>
    #include <inttypes.h>
    #include <stdio.h>
    #include <qmp/qmp_client.h>
    #include "joint.qmp.h"

    /* Runs inside qmp_client_poll(), on the thread (and at the priority) that called it. */
    static void on_state(void *ctx, const demo_joint_v1_JointState *st, uint64_t seq, uint64_t dropped) {
        int *seen = ctx;
        (*seen)++;
        printf("update: seq=%" PRIu64 " dropped=%" PRIu64 " position=%.2f mode=%.*s\n", seq, dropped,
               (double)st->position_rad, (int)st->mode.len, st->mode.data);
    }

    int main(void) {
        qmp_client_t c;                                      /* caller-provided storage, no heap */
        qmp_client_cfg_t cfg = {.default_timeout_ns = 1000000000ULL};
        int rc = demo_joint_v1_Joint_connect(&c, 0, &cfg);   /* instance 0: find the name, handshake */
        if (rc != EOK) {
            fprintf(stderr, "connect: %d\n", rc);
            return 1;
        }

        /* A method call: on QNX this is exactly one MsgSendv. */
        demo_joint_v1_SetTargetRequest req = {.position_rad = 0.5f, .max_velocity = 1.0f};
        demo_joint_v1_SetTargetReply rep = {0};
        int32_t status = 0;
        rc = demo_joint_v1_Joint_SetTarget(&c, &req, &rep, &status);
        printf("SetTarget: rc=%d status=%d result=%d\n", rc, (int)status, (int)rep.result);

        /* The handler refuses a non-positive velocity: rc stays EOK, status carries the UCode. */
        req.max_velocity = 0.0f;
        rc = demo_joint_v1_Joint_SetTarget(&c, &req, &rep, &status);
        printf("SetTarget: rc=%d status=%d\n", rc, (int)status);

        /* A topic: the server sends a pulse, the client pulls the sample. */
        demo_joint_v1_Joint_StateChanged_sub_t sub;          /* holds the sample buffer */
        int seen = 0;
        rc = demo_joint_v1_Joint_subscribe_StateChanged(&c, &sub, on_state, &seen);
        if (rc != EOK) {
            fprintf(stderr, "subscribe: %d\n", rc);
            return 1;
        }
        while (seen < 5) {
            rc = qmp_client_poll(&c, 1000000000ULL);         /* callbacks run here */
            if (rc != EOK && rc != ETIMEDOUT) {
                fprintf(stderr, "poll: %d\n", rc);
                break;
            }
        }

        qmp_client_close(&c);
        return seen == 5 ? 0 : 1;
    }
    ```

2. Add the program to the build. Append these two lines to `examples/joint_demo/CMakeLists.txt`:

    ```cmake
    add_executable(my_client my_client.c "${_joint_demo_src}")
    target_link_libraries(my_client PRIVATE qmp_gen_joint_demo)
    ```

3. Build and run it in a second terminal, with the server from the previous step still running:

    ```bash
    cd qmp && . .venv/bin/activate
    export QMP_UDS_DIR=/tmp/qmp-uds
    cmake --build build/host-debug --target my_client
    build/host-debug/examples/joint_demo/my_client
    ```

    ```console
    SetTarget: rc=0 status=0 result=0
    SetTarget: rc=0 status=3
    update: seq=22 dropped=0 position=0.50 mode=hold
    update: seq=23 dropped=0 position=0.50 mode=hold
    update: seq=24 dropped=0 position=0.50 mode=hold
    update: seq=25 dropped=0 position=0.50 mode=hold
    update: seq=26 dropped=0 position=0.50 mode=hold
    ```

The second call shows the two error channels: `rc=0` says the message exchange worked, and
`status=3` is `INVALID_ARGUMENT` from the handler.

Note what the client did not do. It allocated nothing, started no thread, and the topic
callback ran on your own thread inside `qmp_client_poll()`. On QNX that means updates are
handled at the priority you chose for that thread.

Stop the server with Ctrl-C before you continue.

---

## Cross-Compile and Run on the Pi 5
Duration: 10:00

Nothing in the service or in your client changes for QNX. When the code is compiled with the
QNX toolchain, the default transport is the native one in
`runtime/transport/qnx/qnx_transport.c`, and the pieces map like this:

| qmp | What happens on QNX |
|-----|---------------------|
| Server start | `name_attach("qmp/0101-0000/v1")`, then N threads blocked in `MsgReceivev` on one channel |
| Client connect | `name_open()` and a version handshake |
| Method call | One `MsgSendv` with two IOVs. The server thread inherits the caller's priority until it replies. |
| Call timeout | `TimerTimeout()` armed for the SEND-blocked and the REPLY-blocked state |
| Transport error | `MsgError(rcvid, errno)`, separate from the application status in the reply header |
| Client gave up or died | `_PULSE_CODE_UNBLOCK` and `_PULSE_CODE_DISCONNECT` pulses from the kernel |

1. Source the SDP environment in a bash shell and build with the QNX preset. It uses `qcc -Vgcc_ntoaarch64le`.

    ```bash
    source ~/qnx800/qnxsdp-env.sh          # adjust to where your SDP is installed
    cmake --preset qnx-aarch64le
    cmake --build build/qnx-aarch64le
    ```

2. Copy the server, the example client, your client and the `qmpctl` tool to the board:

    ```bash
    export QMP_TARGET=qnxuser@<pi5-address>
    ssh $QMP_TARGET mkdir -p /tmp/qmp
    scp build/qnx-aarch64le/examples/joint_demo/qmp_joint_server \
        build/qnx-aarch64le/examples/joint_demo/qmp_joint_client \
        build/qnx-aarch64le/examples/joint_demo/my_client \
        build/qnx-aarch64le/tools/qmpctl/qmpctl $QMP_TARGET:/tmp/qmp/
    ```

3. Open a shell on the Pi and start the server. This is the **server terminal** for the rest of the codelab.

    ```bash
    ssh $QMP_TARGET
    cd /tmp/qmp
    ./qmp_joint_server --publish-ms 50
    ```

    The start line now reports `transport=qnx`.

4. Open a second shell on the Pi, the **client terminal**, and look at the name the server attached:

    ```bash
    ssh $QMP_TARGET
    cd /tmp/qmp
    ls /dev/name/local/qmp/
    ```

    You see the entry `0101-0000`. There is no registry process: the names under `/dev/name/local/qmp` are the registry.

5. Run your client:

    ```bash
    ./my_client
    ```

    The output has the same shape as on the host. This time each `SetTarget` was a kernel
    message pass, and each update was a pulse followed by a pull.

---

## Watch the Kernel Work for You
Duration: 10:00

### Priority inheritance in pidin

The server has a method made for experiments: `Burn` keeps a worker busy for a given time.
Restart the server at priority 10, then call `Burn` from a client at priority 30 and look at
the server's threads while the call is in flight.

1. In the server terminal, stop the server with Ctrl-C and start it again at priority 10:

    ```bash
    on -p 10 ./qmp_joint_server
    ```

    Note the `pid=` value in its start line.

2. In the client terminal, start a spinning call of five seconds at priority 30 in the background, and list the server's threads while it runs:

    ```bash
    on -p 30 ./qmp_joint_client --timeout 0 slow 5000 spin &
    pidin -p <server pid>
    ```

    ```console
         pid tid name                         prio STATE          Blocked
     9728048   1 ./qmp_joint_server            10r RECEIVE        1
     9728048   2 ./qmp_joint_server            10r SIGWAITINFO
     9728048   3 ./qmp_joint_server            10r RECEIVE        1
     9728048   4 ./qmp_joint_server            30r RUNNING
    ```

One worker thread shows priority `30r` and state `RUNNING`, although the server was started
at 10. The kernel raised it when it received the message, because `MsgSend` tells the kernel
exactly who is waiting for whom. qmp does nothing to make this happen. It only avoids getting
in the way: a call is one `MsgSendv` from the caller's own thread, and the handler runs on the
thread that received it.

For the negative control, repeat the experiment with
`on -p 10 ./qmp_joint_server --fixed-priority`. The channel is then created with
`_NTO_CHF_FIXED_PRIORITY` and the worker stays at `10r`.

### Timeouts and dead peers

A real service must survive clients that give up and peers that die. The repository has these
cases as scripted scenarios with two real processes and real `kill -9`. Stop your server with
Ctrl-C, then run them from the **host**, in the `qmp` directory. The script finds the board through `QMP_TARGET`, so use the shell in which you exported it.

```bash
scripts/target-smoke.sh
```

The script copies what it needs to the board over SSH and takes a few minutes. Each scenario
prints what it does and then `PASS` or `FAIL` with its label, and the run ends with
`ALL SMOKE SCENARIOS PASSED`. Read the output of the first five:

- **Timeout** (`timeout`). The server never replies. The client's `TimerTimeout` fires, the kernel sends
  the server `_PULSE_CODE_UNBLOCK`, and the server cancels the request with
  `MsgError(ETIMEDOUT)`. There is no second reply and no leaked request slot.
- **Killed client** (`kill-client`). A client dies while REPLY-blocked. The server receives
  `_PULSE_CODE_DISCONNECT`, releases everything that belonged to that process and answers the
  next client.
- **Killed server** (`reconnect`). The client's call fails with `ESRCH`. It is never replayed silently,
  because only the application knows what is safe to repeat. `qmp_client_reconnect()` retries
  with backoff, and a changed `server_generation` tells the client that it now talks to a new
  instance.
- **Reply against timeout** (`race`). A reply from another server thread races the client's timeout.
  Exactly one of the two outcomes reaches the client.
- **Saturation** (`saturate`). Every worker is busy, so a third client stays SEND-blocked. Its timeout
  still fires, because the kernel timeout covers the SEND-blocked state too.

> aside negative
>
> Priority inheritance has limits, and it is better to know them. A worker that is already busy with a low-priority request is **not** raised by more important callers that queue behind it: the kernel raises a thread when it receives a message. Give a service enough workers that its important callers find one waiting in `MsgReceive`, and keep handlers short.

---

## Publish Topics without Sending to Clients
Duration: 8:00

Methods go from client to server. Events go the other way, and the obvious design is
forbidden on QNX: if a server did a `MsgSend` to each subscriber, one slow or dead subscriber
would block the server, and a subscriber that calls the server at the same moment would
deadlock with it.

The kernel offers `MsgDeliverEvent()` for this. The client describes how it wants to be
woken, registers that event for one server, and the server fires it without ever blocking. A
pulse carries no payload, so qmp splits an update into two steps, **notify, then pull**:

```console
client                                   kernel                server
ChannelCreate()                                   a private channel for notifications
MsgRegisterEvent(&ev, server_coid)                only this server may deliver ev
SUBSCRIBE {topic, ev}   ───────────────────────►  store the event, reply with the current seq
          ...                                     publish: copy the sample, seq++,
                                                  MsgDeliverEvent() for each subscriber
◄~~ pulse (a hint: "this topic has news")
qmp_client_poll():
  PULL {topic, after_seq} ─────────────────────►  reply {seq, dropped} and the sample
  callback(sample, seq, dropped)
```

The pull is an ordinary `MsgSend`, so it inherits priority like any other call, and a
high-priority subscriber is served first. The pulse is only a hint. Pulses can coalesce, so
the client's `after_seq` cursor is what decides which sample comes next, and the server
reports how many updates the subscriber missed.

Your client from the earlier step already used all of this. Now watch the two loss modes with
the example client, which can be slow on purpose. The server on the Pi publishes every 5 ms
and the subscriber sleeps 300 ms after each poll.

1. In the server terminal, start the server with a 5 ms publisher:

    ```bash
    ./qmp_joint_server --publish-ms 5
    ```

2. In the client terminal, subscribe slowly to the `LATEST` topic. The arguments are the topic, the number of updates to print, a time limit in seconds and the sleep per poll in milliseconds.

    ```bash
    ./qmp_joint_client subscribe state 10 30 300
    ```

    Each line is the newest sample, and `dropped=` counts the ones that were overwritten in between.

3. Subscribe slowly to the `QUEUE` topic:

    ```bash
    ./qmp_joint_client subscribe log 40 30 300
    ```

    The backlog of eight samples is replayed in order after every sleep. What did not fit into the ring is counted in `dropped=`.

4. Restart the server with a slower publisher, `./qmp_joint_server --publish-ms 50`, and start a subscriber that runs for a while:

    ```bash
    ./qmp_joint_client subscribe state 1000 60
    ```

    While it prints, stop the server with Ctrl-C and start it again within a few seconds. The subscriber retries with backoff for about 15 seconds and then gives up. It logs `server gone, reconnecting`, registers its event with the new server instance and the updates continue.

Loss is always reported and never hidden. Which mode is right depends on the consumer: a
control loop wants the newest value, a log wants every value.

---

## Inspect the Service with qmpctl
Duration: 8:00

`qmpctl` is a command-line tool that contains no generated code. Every generated service
carries its own interface description and hands it out on request, and `qmpctl` uses the
field offsets and bounds from that document to convert JSON to the fixed-layout payload and
back.

1. Make sure the server is still running in the server terminal. All commands of this step go into the client terminal on the Pi.

2. List what is registered on this node:

    ```bash
    ./qmpctl list
    ```

    ```console
    NAME              SERVICE           VERSION  METHODS  TOPICS  UURI
    qmp/0101-0000/v1  demo.joint.Joint  1.0      4        2       /101/1
    ```

3. Read the interface from the running process:

    ```bash
    ./qmpctl describe Joint
    ```

    ```console
    service demo.joint.v1.Joint
      name      demo.joint.Joint
      id        0x0101  instance 0x0000
      version   1.0
      uuri      /101/1
      endpoint  qmp/0101-0000/v1  (transport qnx)
      runtime   0.4.0  (wire 1)
      generator protoc-gen-qmp 0.4.0

    methods:
      0x0001  SetTarget(demo.joint.v1.SetTargetRequest) returns (demo.joint.v1.SetTargetReply)
      0x0002  Stop(demo.joint.v1.Empty) returns (demo.joint.v1.Empty)  [oneway]
      0x0003  GetState(demo.joint.v1.Empty) returns (demo.joint.v1.JointState)
      0x0004  Burn(demo.joint.v1.BurnRequest) returns (demo.joint.v1.BurnReply)

    topics:
      0x8001  StateChanged  demo.joint.v1.JointState  LATEST
      0x8002  StateLog  demo.joint.v1.JointState  QUEUE depth 8
    ...
    ```

4. Call methods with `key=value` pairs or with JSON:

    ```bash
    ./qmpctl call Joint SetTarget position_rad=1.5 max_velocity=2
    ./qmpctl call Joint GetState --pretty
    ```

    ```console
    {"result":0}
    {
      "seq": 22,
      "timestamp_ns": 6701411413818,
      "position_rad": 1.5,
      "velocity": 0.0,
      "mode": "hold"
    }
    ```

5. Make two mistakes on purpose. The first is caught by `qmpctl` before anything is sent, the second by the handler:

    ```bash
    ./qmpctl call Joint SetTarget position=1
    ./qmpctl call Joint SetTarget position_rad=1 max_velocity=0
    ```

    ```console
    qmpctl: SetTarget: position: no such field in demo.joint.v1.SetTargetRequest (fields: position_rad, max_velocity)
    qmpctl: Joint.SetTarget returned status 3 (INVALID_ARGUMENT)
    ```

6. Watch a topic as JSON lines, one object per update:

    ```bash
    ./qmpctl subscribe Joint StateChanged --count 3
    ```

7. Ask the server for its counters:

    ```bash
    ./qmpctl stats Joint
    ```

A `qmpctl call` is a real client call and not a side channel. The server's worker inherits
the priority of `qmpctl`, so `on -p 30 ./qmpctl call Joint Burn duration_ms=1500 spin=true`
is another way to do the `pidin` experiment from the earlier step.

The same commands work on the Linux host against the host build, which is convenient while
you develop a service.

---

## See Priority Inversion Disappear
Duration: 10:00

The last experiment shows why the transport matters. Put three threads on one CPU core:

```console
 priority
   30   control ──call──►(blocked, waiting for the reply)
   15   hog      ████████████████████████  runs: nothing above it is runnable
   10   service  (ready, holds the request, never gets the CPU)
```

Over a socket the kernel sees a blocked reader and a runnable writer and does not know that
one waits for the other. The most important thread in the system waits for an unrelated
thread of middle priority, for as long as that thread wants to run. This is priority
inversion.

Over `MsgSend` the kernel knows the relationship. It raises the service thread to 30 when the
message is received, the service outranks the hog, and the call goes straight through.

The repository contains this set-up as `bench/prio_inversion.c`: a server at priority 10, a
CPU hog at 15 that spins in bursts, and a client at 30 that times every call. qmp is also
built with a Unix domain socket transport on QNX for exactly this comparison.

1. Stop the server on the Pi with Ctrl-C, then run the comparison from the host, in the `qmp` directory, with `QMP_TARGET` still exported:

    ```bash
    bench/run.sh --calls 5000
    ```

    It performs six runs and prints one `result:` line for each. Every run takes a few minutes and prints nothing until it is done.

    | Label | Transport | Hog | What it shows |
    |-------|-----------|-----|---------------|
    | `qnx-quiet` | native | no | the plain cost of a call |
    | `qnx-fixed-quiet` | native, `_NTO_CHF_FIXED_PRIORITY` | no | the same without inheritance |
    | `uds-quiet` | `AF_UNIX` sockets | no | the cost of the socket path |
    | `qnx-hog` | native | yes | inheritance at work |
    | `qnx-fixed-hog` | native, `_NTO_CHF_FIXED_PRIORITY` | yes | the negative control |
    | `uds-hog` | `AF_UNIX` sockets | yes | the inversion |

2. In each line, look at `handler_prio_min` and `handler_prio_max` first. They are the lowest and highest priority at which the handler saw itself running.

    - `qnx-hog` reports 30 for both. Compare its latency fields with `qnx-quiet`: the hog should be invisible to the caller.
    - `qnx-fixed-hog` and `uds-hog` report 10 for both. Compare their latency fields with the quiet runs, and look at `over_1ms`, which counts the slow calls. The slowest call waits for a whole burst of the hog.

3. Optionally draw all runs on one axis. `run.sh` prints the results directory in its last line. Its name is the build id, which ends in `-dirty` here because you added `my_client.c` to the tree.

    ```bash
    bench/plot.py bench/results/<build id>
    ```

    The script prints a table and writes `latency.svg` into that directory.

4. Run it once more with `--prio-hog 35`. The hog now outranks the client itself. The per-call latencies look quiet again for every transport, because the client cannot even start a call while the hog runs. Look at `elapsed_ms` instead: the whole run takes longer. Inheritance lends the server the priority of its caller and nothing more. This run writes into the same results directory and replaces the files of the first one.

`qnx-fixed-hog` is the important control. It uses the same kernel path, the same code and the
same message sizes as `qnx-hog`. The only difference is one channel flag, so the difference
in the result is priority inheritance and nothing else.

> aside positive
>
> This codelab shows no measured values on purpose. Run the comparison on your own board and read your own numbers. If you plan to publish benchmark results, check the terms of your QNX license first.

---

## Congratulations
Duration: 2:00

You described a service in a `.proto` file, wrote a client for it and ran both on a Raspberry
Pi 5 over QNX native message passing, without a broker and without a serialization step.

### What you've covered

- A method call is one `MsgSendv`, and the handler runs at the caller's priority
- Transport errors are errnos, application results are status codes, and the two never mix
- Topics use registered events and pulses, then a pull, so a server never blocks on a subscriber and every lost update is counted
- Kernel timeouts, unblock pulses and disconnect pulses let a service survive slow, impatient and dead peers
- A service that describes itself can be listed, called and watched from the shell with `qmpctl`
- With message passing, a middle-priority thread cannot hold up a high-priority caller. With sockets it can.

### Where to go next

- Change the service: add a method to `joint.proto`, implement it in `joint_server.c` and call it with `qmpctl` before you write any client code
- Use the C++17 proxy and skeleton from `joint.qmp.hpp`. They wrap the same structs, so C and C++ peers are interchangeable. See `docs/codelab/06-cpp-bindings.md` in the repository.
- Read `docs/DESIGN.md` for the wire header and the sequence diagrams, and `docs/VERIFY.md` for the list of kernel behaviours that were checked on the board, including the assumptions that turned out to be wrong
- Source code, issues and discussions: [github.com/miketsukerman/qmp](https://github.com/miketsukerman/qmp)
