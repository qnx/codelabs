id: go-service-behind-a-qnx-name
title: Replace a Native QNX Service with Go, Without Touching Its C Client
summary: Write a Go service that speaks QNX native message passing, swap it in for a running C service under the same name, and give a Go client a timeout that bounds its wait while the service is not receiving.
categories: Porting & Open Source
tags: intermediate
platforms: QEMU
published: 2026-12-15
featured: false
status: published
authors: cassxbt
feedback_link: https://github.com/qnx/codelabs/issues

# Replace a Native QNX Service with Go, Without Touching Its C Client

## Overview
Duration: 3:00

QNX services talk by synchronous messages. A server registers a name, a client opens the name and sends, and the client stays blocked until the server replies. Because the client only knows the name and the message layout, the server behind the name can change.

In this codelab you will:

- run a small native C service (a simulated temperature sensor) and its C client on QNX 8.0 in QEMU;
- write the same service in Go, about 80 lines, with the `msg` package from Pervius, a Go port to QNX 8.0;
- stop the C service, start the Go one under the same name, and see the unchanged C client carry on;
- write a Go client whose timeout bounds its wait while the service is not receiving;
- optionally, confine the service with a QNX security policy and watch an unlisted process get `EPERM`.

### What you'll need

- A QNX Everywhere license and the QNX SDP 8.0 (free for non-commercial use).
- A Mac or Linux machine with Git, Docker, QEMU, `sshpass`, `jq` and Go 1.24.6 or newer.
- A fresh [Pervius checkout](https://github.com/Cassxbt/pervius) set up through [Build](https://github.com/Cassxbt/pervius#build). The 47 minutes below assume this setup is complete. You are ready when `vm/ssh.sh uname -a` prints a QNX 8.0 `aarch64le` line and `scripts/qnx-run tests/hello/hello` prints its greeting.

Use two terminals. Keep the first at the Pervius repository root on your host and use the second for `vm/ssh.sh`. Stop on any setup error. Only remove files or directories you created in this run.

### What you'll learn

- How a QNX service is found by name (`name_attach`, `name_open`) and how its messages are laid out.
- How Go serves and calls native QNX services with `msg.Listen`, `Receive`, `Reply`, `msg.Dial` and `SendTimeout`.
- What a timeout on a QNX send can and cannot promise.

## The service and its messages
Duration: 4:00

Open `examples/sensor/sensor.h`. It is the whole contract between the service and its clients:

```c
#define SENSOR_NAME "pervius-sensor"

#define SENSOR_READ 0x200 /* struct sensor_hdr; reply struct sensor_reading */
#define SENSOR_SET  0x201 /* struct sensor_set; reply status 0, or ERANGE */

struct sensor_hdr {
	uint16_t type;
	uint16_t zero;
};

struct sensor_set {
	uint16_t type;
	uint16_t zero;
	int32_t  setpoint_mc; /* thousandths of a degree Celsius */
};

struct sensor_reading {
	uint32_t seq;         /* reads answered by this process, from 1 */
	int32_t  pid;         /* changes when the service restarts */
	int32_t  value_mc;
	int32_t  setpoint_mc;
};
```

Every message starts with a 16-bit type. QNX reserves the types below `0x200` for its own messages, such as the one `open()` sends, so application messages start at `0x200`.

The C service (`examples/sensor/sensor.c`) calls `name_attach(NULL, SENSOR_NAME, 0)`, which creates a channel and registers it as `/dev/name/local/pervius-sensor`. It then loops on `MsgReceive`, answering each read with the next reading and each set with a new setpoint. The client (`examples/sensor/sensorctl.c`) calls `name_open(SENSOR_NAME, 0)` and `MsgSend`.

Build both and copy them to a new directory on the guest. The `mkdir` commands fail if the directories already exist, so nothing of yours is overwritten; pick other names if they do.

```bash
mkdir -p .tmp && mkdir .tmp/lab &&
scripts/qnx-cc -O2 -o .tmp/lab/sensor examples/sensor/sensor.c &&
scripts/qnx-cc -O2 -o .tmp/lab/sensorctl examples/sensor/sensorctl.c &&
vm/ssh.sh 'mkdir /tmp/lab' &&
vm/ssh.sh --put .tmp/lab/sensor /tmp/lab/sensor &&
vm/ssh.sh --put .tmp/lab/sensorctl /tmp/lab/sensorctl &&
vm/ssh.sh 'chmod +x /tmp/lab/*'
```

## Run the C service
Duration: 3:00

Open a shell on the guest and keep it open for the rest of the codelab:

```bash
vm/ssh.sh
```

On the guest, first define these helpers. On QNX, `$!` after `&` is the shell that started the program, not the program, so `labpid` finds a lab program's pid by its full path, which only this lab's programs have. `ready` polls for about 5 seconds for the service's name to exist, and `gone` for about 5 seconds for it to disappear. Each step below runs only if the one before it worked. Before you start, check that no other `pervius-sensor` service is running (`ls /dev/name/local/pervius-sensor` should fail), so the one that answers is yours.

```bash
LAB=/tmp/lab
labpid() { pidin -f an | awk -v n="${LAB#/}/$1" '$2 == n { print $1 }'; }
ready() { i=0; until [ -e /dev/name/local/pervius-sensor ]; do i=$((i+1)); [ $i -le 50 ] || { echo "no service after 5 s"; return 1; }; sleep 0.1; done; }
gone() { i=0; while [ -e /dev/name/local/pervius-sensor ]; do i=$((i+1)); [ $i -le 50 ] || { echo "the service is still registered after 5 s"; return 1; }; sleep 0.1; done; }
```

Then start the service and use the client:

```bash
$LAB/sensor &
ready && $LAB/sensorctl 3 && $LAB/sensorctl set 30000 && $LAB/sensorctl 2
```

You should see three readings, then the new setpoint, then two readings that drift toward 30 C:

```console
sensor: pid 76718101 serving pervius-sensor
seq 1 pid 76718101 value 20.055 C setpoint 20.000 C
seq 2 pid 76718101 value 20.079 C setpoint 20.000 C
seq 3 pid 76718101 value 20.033 C setpoint 20.000 C
setpoint 30000
seq 4 pid 76718101 value 21.206 C setpoint 30.000 C
seq 5 pid 76718101 value 22.302 C setpoint 30.000 C
```

Your pids and values will differ. Note the pid: it is how you will tell which service answered.

## Write the service in Go
Duration: 10:00

On the host, create `examples/lab/mysensor/main.go` (`mkdir -p` would hide an existing directory, so use `mkdir examples/lab && mkdir examples/lab/mysensor`). The `examples` module already depends on the `msg` package.

```go
//go:build qnx

// mysensor serves the pervius-sensor protocol (examples/sensor/sensor.h).
package main

import (
	"encoding/binary"
	"errors"
	"log"
	"os"
	"os/signal"
	"syscall"

	"github.com/cassxbt/pervius/msg"
)

const (
	sensorRead  = 0x200
	sensorSet   = 0x201
	setpointMin = -100000 // the range sensor.c accepts, in thousandths of a degree
	setpointMax = 200000
)

func main() {
	srv, err := msg.Listen("pervius-sensor")
	if err != nil {
		log.Fatal(err)
	}
	log.Printf("mysensor: pid %d serving pervius-sensor", os.Getpid())
	stop := make(chan os.Signal, 1)
	signal.Notify(stop, syscall.SIGINT, syscall.SIGTERM)
	go func() {
		<-stop
		srv.Close()
	}()

	var seq uint32
	value, setpoint := int32(20000), int32(20000)
	pid := uint32(os.Getpid())
	buf := make([]byte, 64)
	for {
		req, err := srv.Receive(buf)
		if errors.Is(err, msg.ErrClosed) {
			return
		}
		if err != nil {
			log.Fatal(err)
		}
		if err := answer(req, &seq, &value, &setpoint, pid); err != nil {
			log.Printf("mysensor: %v", err)
		}
	}
}

func answer(req *msg.Request, seq *uint32, value, setpoint *int32, pid uint32) error {
	switch binary.LittleEndian.Uint16(req.Msg) {
	case sensorRead:
		if len(req.Msg) < 4 {
			return req.Error(syscall.EINVAL)
		}
		*seq++
		// Wider arithmetic: the difference of two int32s can overflow.
		*value += int32((int64(*setpoint) - int64(*value)) / 8)
		out := make([]byte, 16)
		binary.LittleEndian.PutUint32(out, *seq)
		binary.LittleEndian.PutUint32(out[4:], pid)
		binary.LittleEndian.PutUint32(out[8:], uint32(*value))
		binary.LittleEndian.PutUint32(out[12:], uint32(*setpoint))
		return req.Reply(0, out)
	case sensorSet:
		if len(req.Msg) < 8 {
			return req.Error(syscall.EINVAL)
		}
		v := int32(binary.LittleEndian.Uint32(req.Msg[4:]))
		if v < setpointMin || v > setpointMax {
			return req.Error(syscall.ERANGE)
		}
		*setpoint = v
		return req.Reply(0, nil)
	default:
		return req.Error(syscall.ENOSYS)
	}
}
```

What each part does:

- `msg.Listen` calls `name_attach`, exactly like the C service.
- `Receive` blocks in `MsgReceive` and returns the next request. QNX's own messages, like the one `open()` sends, are answered inside `Receive`, so your loop only sees types from `0x200` up.
- The client stays blocked until you call `Reply`, which sends a status and data, or `Error`, which makes the client's `MsgSend` fail with that errno.
- The reply is the same 16 bytes as `struct sensor_reading`, little-endian, as the C client reads it.
- Like the C service, it refuses a read shorter than 4 bytes or a set shorter than 8 with `EINVAL`, and a setpoint outside the range with `ERANGE`. A failed reply (the client may have given up) is logged, not fatal.

This version handles one request at a time, like the C service. The repository's `examples/gosensor` answers each request in its own goroutine.

Build it and copy it over:

```bash
(cd examples && ../scripts/pervius build -o ../.tmp/lab/mysensor ./lab/mysensor) &&
vm/ssh.sh --put .tmp/lab/mysensor /tmp/lab/mysensor &&
vm/ssh.sh 'chmod +x /tmp/lab/mysensor'
```

## Swap the service
Duration: 5:00

In the guest shell, stop the C service and start the Go one under the same name:

```bash
kill $(labpid sensor) && gone && { $LAB/mysensor & } && ready &&
$LAB/sensorctl 3 && $LAB/sensorctl set 26000 && $LAB/sensorctl 2
```

```console
2026/12/15 10:31:58 mysensor: pid 76787733 serving pervius-sensor
seq 1 pid 76787733 value 20.000 C setpoint 20.000 C
seq 2 pid 76787733 value 20.000 C setpoint 20.000 C
seq 3 pid 76787733 value 20.000 C setpoint 20.000 C
setpoint 26000
seq 4 pid 76787733 value 20.750 C setpoint 26.000 C
seq 5 pid 76787733 value 21.406 C setpoint 26.000 C
```

You ran the same compiled C client again. Each invocation opens a new connection to `pervius-sensor`. Go now answers the same message format. The pid shows which one did, and the sequence restarts at 1 because this is a new process.

A real system would also restore the state the old service held, such as the setpoint. The repository's `examples/bridge` does that: when the pid in the readings changes, it sends the last setpoint again.

## A client with a timeout
Duration: 10:00

When the server stops receiving, a client can block in `MsgSend`. QNX applies `TimerTimeout` to the thread’s next kernel call. Pervius calls `TimerTimeout` immediately before `MsgSend` on that same thread in one Go runtime wrapper. You will test the wait before receipt.

Create `examples/lab/myclient/main.go` (`mkdir examples/lab/myclient`):

```go
//go:build qnx

// myclient reads pervius-sensor 40 times. Each call requests a 500 ms timeout; it pauses 200 ms after each call.
package main

import (
	"encoding/binary"
	"fmt"
	"log"
	"time"

	"github.com/cassxbt/pervius/msg"
)

func main() {
	conn, err := msg.Dial("pervius-sensor")
	if err != nil {
		log.Fatal(err)
	}
	defer conn.Close()
	req := make([]byte, 4)
	binary.LittleEndian.PutUint16(req, 0x200)
	reply := make([]byte, 16)
	for i := 0; i < 40; i++ {
		start := time.Now()
		_, err := conn.SendTimeout(req, reply, 500*time.Millisecond)
		took := time.Since(start).Round(time.Millisecond)
		if err != nil {
			fmt.Printf("%v after %v\n", err, took)
		} else {
			fmt.Printf("seq %d after %v\n", binary.LittleEndian.Uint32(reply), took)
		}
		time.Sleep(200 * time.Millisecond)
	}
}
```

Build and copy it:

```bash
(cd examples && ../scripts/pervius build -o ../.tmp/lab/myclient ./lab/myclient) &&
vm/ssh.sh --put .tmp/lab/myclient /tmp/lab/myclient &&
vm/ssh.sh 'chmod +x /tmp/lab/myclient'
```

The C service can pretend to hang: `SIGUSR1` makes it wait 5 seconds before its next receive. Before you run it, predict: with a 200 ms pause between reads and a 500 ms timeout, what will the client print while the service is not receiving, and what after?

Go back to the C service, then run the client in the foreground while a background job sends the signal 2 seconds in. The client prints all 40 results and exits, about 12 seconds later:

```bash
kill $(labpid mysensor) && gone && { $LAB/sensor & } && ready &&
{ (sleep 2; kill -USR1 $(labpid sensor)) & } && $LAB/myclient
```

```console
sensor: pid 76857365 serving pervius-sensor
seq 1 after 1ms
...
seq 10 after 1ms
sensor: not answering for 5 s
msg: send to pervius-sensor: connection timed out after 516ms
msg: send to pervius-sensor: connection timed out after 512ms
msg: send to pervius-sensor: connection timed out after 511ms
msg: send to pervius-sensor: connection timed out after 503ms
msg: send to pervius-sensor: connection timed out after 503ms
msg: send to pervius-sensor: connection timed out after 502ms
msg: send to pervius-sensor: connection timed out after 504ms
seq 11 after 0s
...
seq 33 after 0s
```

Count 40 results. In this run seven requests timed out, then reads resumed at sequence 11. The client waits 200 ms after each call returns, so attempts slow down during the pause. The exact counts and elapsed times can vary. Look for successful replies on both sides of the timeouts.

What a timeout can promise depends on where the request is:

- **Before the server receives it** (the C service above was not receiving), the timeout bounds the wait for a receiver. The displayed elapsed time includes scheduling delays.
- **After the server has received it**, QNX leaves the decision to the server. Channels made by `name_attach` ask the kernel to notify the server when a client wants to give up; the server decides when to release it. A `msg` server with a goroutine in `Receive` handles the unblock request and releases it with the kernel's reason (`ETIMEDOUT`). A server that never receives again, or ignores the notice, keeps the client until it replies, however late.
- **A timed-out request may still have been carried out.** If you retry a set, make it safe to repeat.

## Optional: confine the service with a security policy
Duration: 10:00

So far, any process on the guest can open `pervius-sensor`. QNX security policies give each process a type and decide which types may connect to which channels.

The repository builds an image that enforces `vm/secpol/policy.txt`. There the service runs as `sensor_t`, and only `bridge_t` may connect to it. In the default guest shell run `kill $(labpid sensor) && gone && rm -rf /tmp/lab`. After it succeeds, exit that shell and stop only the QEMU process you started. Both guests use the same forwarded SSH port.

Build the secure VM in its own directory. Keep this host terminal open for the rest of this step. Stop if the directory already exists or the build fails.

```bash
S=.tmp/lab/secure-vm
mkdir "$S" &&
cp vm/make-image.sh vm/run-aarch64.sh vm/ssh.sh "$S/" &&
cp -R vm/secpol "$S/" &&
"$S/make-image.sh" --secpol=secure
```

After a successful build, boot this image from the same host terminal.

```bash
"$S/run-aarch64.sh" &
secure_pid=$!
"$S/ssh.sh" --wait &&
"$S/ssh.sh" 'mkdir /tmp/lab' &&
"$S/ssh.sh" --put .tmp/lab/sensor /tmp/lab/sensor &&
"$S/ssh.sh" --put .tmp/lab/sensorctl /tmp/lab/sensorctl &&
"$S/ssh.sh" 'chmod +x /tmp/lab/*' &&
"$S/ssh.sh"
```

On the guest, define the helpers again (this is a new image and a new shell), then start the service under its type:

```bash
LAB=/tmp/lab
labpid() { pidin -f an | awk -v n="${LAB#/}/$1" '$2 == n { print $1 }'; }
ready() { i=0; until [ -e /dev/name/local/pervius-sensor ]; do i=$((i+1)); [ $i -le 50 ] || { echo "no service after 5 s"; return 1; }; sleep 0.1; done; }
on -T sensor_t $LAB/sensor &
ready && on -T bridge_t $LAB/sensorctl 1
on -T intruder_t $LAB/sensorctl 1
$LAB/sensorctl 1
```

```console
seq 1 pid 532506 value 19.931 C setpoint 20.000 C
sensorctl: name_open pervius-sensor: Operation not permitted
sensorctl: name_open pervius-sensor: Operation not permitted
```

The same binary is allowed as `bridge_t` and refused as `intruder_t` or as the login user.

If the last two lines print readings instead, the image is not enforcing a policy: check that you built it with `--secpol=secure` and booted that image.

Know what this policy does not cover. All three processes run as the same user, so they can still signal each other, and anything the allowed process does on another's behalf (here, a bridge that forwards MQTT setpoints) needs its own access control. The full policy demo also checks a refused write and an allowed write. It needs the sensor name free, so clean up this lab first.

## Clean up and next steps
Duration: 2:00

On the active guest, run `kill $(labpid sensor) && gone && rm -rf /tmp/lab` after the last successful step, then exit. If you stopped earlier, check which service you started before removing anything.

If you did the optional step, you can now run `PERVIUS_SSH="$PWD/$S/ssh.sh" examples/run-demo.sh --policy` from the same host terminal. Stop the secure guest with `kill "$secure_pid"` and wait for it to exit. Your original image and host keys are still in `vm/`. Restart it with `vm/run-aarch64.sh &` and wait with `vm/ssh.sh --wait`.

On the host, save any Go code you want to keep. After the secure guest has stopped, remove only the directories you created for the lab with `rm -rf .tmp/lab examples/lab`. If you skipped the optional step, your default guest is still running.

You replaced a native QNX service with Go without touching its client, and gave a Go client a timeout that bounds its wait while the service is not receiving.

To go further:

- `examples/run-demo.sh` breaks a C service, a Go bridge and an MQTT broker in turn and checks the rest by pid.
- `msg/msg_test.go` shows the cases `msg` handles: closing connections while sends are in flight, forged unblock notices, and QNX's own messages.
- The QNX docs for [`name_attach()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/n/name_attach.html), [`MsgSend()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgsend.html) and [`TimerTimeout()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timertimeout.html).
