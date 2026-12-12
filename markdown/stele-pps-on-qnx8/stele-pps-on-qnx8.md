id: stele-pps-on-qnx8
title: Run a QNX 7.1 PPS app on QNX 8.0 with Stele
summary: Move a QNX 7.1 style PPS app to QNX 8.0 with Stele, a clean-room PPS resource manager. Kill the server and keep the state, bridge it to MQTT, and mirror it into QPP.
categories: Porting & Open Source, Getting Started
tags: intermediate
platforms: QEMU, x86_64 Linux host
published: 2026-12-12
featured: false
status: published
authors: Priyanshu Jha
feedback_link: https://github.com/CodewithJha/stele/issues

# Run a QNX 7.1 PPS app on QNX 8.0 with Stele

## Overview
Duration: 4:00

PPS (Persistent Publish/Subscribe) kept system state as small text objects under `/pps`. Programs used plain `open()`, `read()` and `write()`. The QNX SDP 8.0 release notes list PPS as discontinued: "PPS and PiPS: Discontinued, alternative: MQTT, RabbitMQ and FastDDS" ([notice](https://qnx.com/developers/docs/relnotes8.0/com.qnx.doc.discontinuation_notice/topic/general.html)).

[Stele](https://github.com/CodewithJha/stele) is an independent, clean-room project. It implements a documented subset of PPS behaviour as a resource manager (`steled`). It is not PPS and does not claim to be identical to it. The differences are listed in [docs/PPS-COMPAT.md](https://github.com/CodewithJha/stele/blob/master/docs/PPS-COMPAT.md).

### What you'll learn

- Why a PPS app fails on a stock QNX 8.0 image, and what `steled` changes.
- How to build Stele and run its host tests, with and without QNX.
- How to start `steled` as a non-root user and run the 7.1 style demo apps from this project against it.
- How the state survives a `SIGKILL` of the server.
- How to publish the state to MQTT with `stele-bridge`, and accept one inbound write.
- How to mirror the state one way into QPP, the QNX POSIX publish/subscribe service.
- How to scan your own source for PPS features and compare them with the compatibility matrix.

### What you'll build

A QNX 8.0 x86_64 QEMU guest that runs three HVAC demo programs (`hvac-sim`, `hvac-panel`, `hvac-ctl`) against `steled`, with the state:

- kept across a `kill -9` of the server,
- published to an MQTT broker, with one write coming back in,
- mirrored into QPP value files.

The HOST steps also give you a simulator, a recording and replay tool, a web Inspector and a source scanner. They run on a Linux host without QNX.

### What you'll need

- An x86-64 Linux host (Ubuntu 22.04 or 24.04 was used), with GNU make, gcc, Python 3 and git. The QNX SDP ships a `make` if your host has none.
- For the TARGET steps only: QNX SDP 8.0 on the host, `qemu-system-x86_64`, and a QNX 8.0 x86_64 QEMU guest. A free non-commercial license is enough.
- For the QPP step only: git, to fetch QPP from its own repository. QPP is not part of Stele.
- A reading knowledge of C and a Linux shell.
- About 80 minutes in total. The HOST-only steps take about 35 minutes and need no QNX software.

The goal of this codelab: **run a 7.1 style HVAC demo app on QNX 8.0, then bridge its state to MQTT and QPP.**

### How the steps are labelled

Every step says where it runs.

- **HOST** steps run on the Linux host only. They use the Stele simulator (`stele-sim`) in place of `steled`. The simulator is not QNX.
- **TARGET** steps ran on QNX SDP 8.0 in a QEMU guest on 2026-12-12 (software emulation, no KVM), on guest images built fresh for that run.

Positive
: All output shown is copied from real logs in [docs/evidence/codelab/](https://github.com/CodewithJha/stele/tree/master/docs/evidence/codelab). The TARGET logs come from one run of [target-steps.sh](https://github.com/CodewithJha/stele/blob/master/docs/evidence/codelab/target-steps.sh). HOST output was reproduced on 2026-12-12 (the simulator, replay, bridge dry run and inspector commands).

Negative
: The MQTT steps use a small test broker, not Mosquitto. Values that differ on every run (process IDs, timing) are noted where they appear.

## System Set Up
Duration: 6:00

### HOST

Clone the repository and build the host tools. No QNX software is needed for this.

```bash
git clone https://github.com/CodewithJha/stele.git
cd stele
make host sim
```

The host binaries are in `build/host/bin/` (`stele-sim`, `stele-replay`, `stele-bridge` and the tests).

### TARGET

The TARGET steps need the QNX SDP 8.0 environment and a QEMU guest. Load the SDP, create a stock image and boot it. `mkqnximage --run` needs a network bridge, so start QEMU with the script in the repository instead. The full procedure is in [docs/BUILDING.md](https://github.com/CodewithJha/stele/blob/master/docs/BUILDING.md) sections 2 and 6.

```bash
source ~/qnx800/qnxsdp-env.sh
ssh-keygen -t ed25519 -N '' -f ~/.ssh/stele_vm_key
mkdir -p ~/stele-vm && cd ~/stele-vm
mkqnximage --type=qemu --arch=x86_64 --noprompt            --users=root:qnxuser --ssh-ident=$HOME/.ssh/stele_vm_key.pub --build
cd - && qnx/run-qemu.sh ~/stele-vm 2223
```

Positive
: `qnx/run-qemu.sh` uses KVM if `/dev/kvm` is writable and software emulation otherwise. The logs in this codelab used software emulation, so they say nothing about speed.

## Boot a QNX 8.0 target (TARGET)
Duration: 3:00

Log in to the guest over SSH and check the system.

```bash
ssh -i ~/.ssh/stele_vm_key -p 2223 root@127.0.0.1
uname -a
```

Real output ([step1-boot.log](https://github.com/CodewithJha/stele/blob/master/docs/evidence/codelab/step1-boot.log)):

```text
$ uname -a
QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
```

## Watch the 7.1 app fail (TARGET)
Duration: 3:00

In the guest, look for `/pps` and run the unmodified HVAC apps (copied to `/tmp` in the next step; the sources are in [demo/hvac/](https://github.com/CodewithJha/stele/tree/master/demo/hvac)). They only use `open`, `read`, `write` and `poll`.

Real output ([step2-fail.log](https://github.com/CodewithJha/stele/blob/master/docs/evidence/codelab/step2-fail.log)):

```text
$ ls /pps
ls: /pps: No such file or directory
$ /tmp/demo-hvac-hvac-ctl 22 1 auto
hvac-ctl: open: No such file or directory
$ /tmp/demo-hvac-hvac-panel 2
hvac-panel: open: No such file or directory
```

A stock 8.0 image has no `/pps`, so the apps fail on the first `open()`.

## Build Stele (HOST and TARGET)
Duration: 8:00

### HOST: run the tests

```bash
make host sim test
```

The last line of the recorded run ([host-make-test.log](https://github.com/CodewithJha/stele/blob/master/docs/evidence/recheck/host-make-test.log); the count changes as tests are added):

```text
TOTAL tests run 291  passed 288  failed 0  skipped 3
```

The 3 skipped tests are T-PER-017 and T-PER-018 (target only) and T-BRG-032 (needs a real Mosquitto broker).

### TARGET: cross-build and copy

The build uses `-Werror`. Run it on the host with the SDP loaded:

```bash
source ~/qnx800/qnxsdp-env.sh
make qnx
ls -l build/qnx-x86_64/bin/steled build/qnx-x86_64/bin/stele-bridge build/qnx-x86_64/bin/stele-replay build/qnx-x86_64/bin/ppsprobe
scp -i ~/.ssh/stele_vm_key -P 2223 build/qnx-x86_64/bin/steled build/qnx-x86_64/bin/ppsprobe     build/qnx-x86_64/bin/stele-bridge root@127.0.0.1:/tmp/
scp -i ~/.ssh/stele_vm_key -P 2223 build/qnx-x86_64/bin/demo-hvac-hvac-* root@127.0.0.1:/tmp/
```

Real output of the `ls` ([step3-build.log](https://github.com/CodewithJha/stele/blob/master/docs/evidence/codelab/step3-build.log); sizes and times depend on your toolchain):

```text
-rwxr-xr-x 1 box box 102392 Dec 12 10:00 build/qnx-x86_64/bin/ppsprobe
-rwxr-xr-x 1 box box 552856 Dec 12 10:00 build/qnx-x86_64/bin/stele-bridge
-rwxr-xr-x 1 box box 382696 Dec 12 10:00 build/qnx-x86_64/bin/stele-replay
-rwxr-xr-x 1 box box 537680 Dec 12 10:00 build/qnx-x86_64/bin/steled
```

## Start steled (TARGET)
Duration: 4:00

In the guest, as root, create the state directory and start `steled`. It starts as root, keeps only the abilities it needs, and switches to user 450.

```bash
mkdir -p /var/stele && chown 450:450 /var/stele && chmod 700 /var/stele
(/tmp/steled -m /pps -p /var/stele -S group:50 -U 450:450 -n qemu1 -D -v > /tmp/steled.log 2>&1 &)
ls -a /pps
pidin -p steled -F '%a %n uid=%U gid=%V euid=%W egid=%X'
head -n 4 /tmp/steled.log
```

Real output ([step4-steled.log](https://github.com/CodewithJha/stele/blob/master/docs/evidence/codelab/step4-steled.log); the process ID differs on every run):

```text
.
..
.all
.notify
     pid name                                                                             uid=       uid gid=       gid euid=      euid egid=      egid
 1011734 tmp/steled                                                                       uid=       450 gid=       450 euid=       450 egid=       450
steled: serving /pps (uid 450, sync group:50, recovery clean, pool fixed 16, stack 128 KiB)
```

The `pidin` header repeats the field names; the numbers are the user and group IDs. This run used a fresh state directory, so `/pps` holds only the four entries. If an earlier run used the state directory, you also see its objects.

## Simulate the HVAC app (HOST)
Duration: 8:00

There is no real `/pps` on the host. The simulator runs the HVAC scenario against Stele's real object tree in one process and records what happened.

Run it for 12 virtual seconds:

```bash
build/host/bin/stele-sim hvac --seed 7 --duration 12     --events file:/tmp/hvac-events.jsonl --record /tmp/hvac.stelerec
```

```text
stele-sim: Stele host simulator (mode sim): in-process tree, virtual clock.
stele-sim: this is not QNX, there is no real /pps and no real-time scheduling.
stele-sim: scenario=hvac seed=7 loops=1 duration=12.0s writes=63 reads=25
stele-sim: events: 132 sent, 0 split, 0 cut, 0 too big, 0 send errors
```

The same seed gives the same file as the one committed in the repository:

```bash
cmp /tmp/hvac.stelerec tests/data/hvac-session.stelerec && echo identical
```

```text
identical
```

Print what the recording would write to `/pps`, without writing anything:

```bash
build/host/bin/stele-replay -n -s 0 /tmp/hvac.stelerec | head -8
```

```text
create dir /pps/demo
create dir /pps/demo/hvac
create obj /pps/demo/hvac/control
write /pps/demo/hvac/control setpoint_c:n:22.0 fan:n:1 mode::auto
create obj /pps/demo/hvac/status
write /pps/demo/hvac/status temp_c:n:21.5 setpoint_c:n:22.0 fan:n:1 mode::auto ac:b:false
create obj /pps/demo/hvac/zone2
write /pps/demo/hvac/zone2 temp_c:n:20.8
```

## Run the demo app (TARGET)
Duration: 5:00

In the guest, start the simulated sensor and the panel, then set a new setpoint with `hvac-ctl`. The panel subscribes with `?wait,delta` and prints a block for each change.

```bash
(/tmp/demo-hvac-hvac-sim 9 > /tmp/sim.out 2>&1 &) ; (/tmp/demo-hvac-hvac-panel 9 > /tmp/panel.out 2>&1 &)
sleep 1; /tmp/demo-hvac-hvac-ctl 18 2 cool; sleep 9; cat /tmp/panel.out
```

Real output ([step5-hvac.log](https://github.com/CodewithJha/stele/blob/master/docs/evidence/codelab/step5-hvac.log)). After `hvac-ctl` sets the setpoint to 18, the temperature walks down. The log has 11 blocks (the count depends on timing under emulation). These are the first one and block 8, where the air conditioning stops:

```text
--- status change
@status
temp_c:n:24.0
setpoint_c:n:21.0
fan:n:1
mode::auto
ac:b:true
--- status change
@status
temp_c:n:18.0
setpoint_c:n:18.0
fan:n:2
mode::cool
ac:b:false
```

Positive
: The three apps in `demo/hvac/` were not changed. Only the server below `/pps` is new.

## Watch it in the Inspector (HOST)
Duration: 5:00

The Inspector is a local web page that shows the event stream. Start it on loopback ports:

```bash
python3 tools/stele-inspect/server.py --udp 127.0.0.1:15599 --http 127.0.0.1:18088
```

In a second terminal, send the recording to it:

```bash
python3 tools/stele-inspect/feed.py --to 127.0.0.1:15599 tests/data/hvac-session.stelerec
```

```text
feed: sent 132 events, left out 0
```

Check that the server received every event:

```bash
curl -s http://127.0.0.1:18088/api/status | cut -c1-60
```

```text
{"received":132,"malformed":0,"last_event_age":1.017,"lost":
```

The `last_event_age` value differs on every run. Open <http://127.0.0.1:18088> in a browser, then stop the server with Ctrl-C. The picture below is a screenshot from an earlier simulator run (not from QNX); more are in [docs/evidence/ui/](https://github.com/CodewithJha/stele/tree/master/docs/evidence/ui).

![Inspector board view fed by the simulator](img/inspector-board.png)

## Crash and recover (HOST and TARGET)
Duration: 6:00

### HOST: simulated crash with the real journal

The simulator can use Stele's real journal, drop the in-memory tree halfway like a crash, then recover from disk.

```bash
build/host/bin/stele-sim hvac --seed 7 --duration 20 --persist /tmp/stele-state --crash     --events file:/tmp/crash-events.jsonl
grep -o '"k":"rc"[^}]*' /tmp/crash-events.jsonl | cut -c1-120
```

The last two lines of the simulator, then the two recovery events:

```text
stele-sim: persistence: 41 j, 2 cp, 2 rc (clean=0), 0 errors
stele-sim: events: 258 sent, 0 split, 0 cut, 0 too big, 0 send errors
"k":"rc","boot":1,"gen":0,"replayed":0,"torn":0,"result":"ok","quarantine":null,"clean":true
"k":"rc","boot":2,"gen":1,"replayed":58,"torn":0,"result":"ok","quarantine":null,"clean":false
```

The second start found an unclean stop, replayed 58 journal records and found no torn record. This is a simulated crash on a Linux file system. It says nothing about a real `kill -9` or power cut on QNX.

### TARGET: SIGKILL on the guest

Use the image built by `qnx/build-image.sh`. It starts `steled` at boot through `qnx/stele-start.sh`, which restarts the server if it dies. Its state directory is empty, so create the object directory first (`mkdir -p` does not work on the mount point, so use two plain `mkdir` calls). `hvac-ctl` creates the `control` object. Write a value, kill the server and read the value back:

```bash
mkdir /pps/demo && mkdir /pps/demo/hvac
/system/bin/demo-hvac-hvac-ctl 21 1 auto
echo 'setpoint_c:n:21.0' >> /pps/demo/hvac/control
pidin -p steled -F '%a %n uid=%U'
slay -s KILL steled; sleep 4
pidin -p steled -F '%a %n uid=%U'
cat /pps/demo/hvac/control
```

Real output ([step6-crash.log](https://github.com/CodewithJha/stele/blob/master/docs/evidence/codelab/step6-crash.log)). The process ID changed (290837 before, 798741 after), the user ID is still 450, and the value is still there:

```text
     pid name                                                                             uid=       uid
  290837 system/bin/steled                                                                uid=       450
     pid name                                                                             uid=       uid
  798741 system/bin/steled                                                                uid=       450
@control
setpoint_c:n:21.0
fan:n:1
mode::auto
```

Negative
: Descriptors do not survive a restart (PPS-COMPAT deviation D-10), so apps need a reopen loop. The torture and power-cut runs are in [docs/TESTING.md](https://github.com/CodewithJha/stele/blob/master/docs/TESTING.md) section 9.

## Bridge to MQTT (HOST and TARGET)
Duration: 8:00

### HOST: dry run, no broker

With `-n` (dry run) the bridge reads objects and prints what it would publish. It connects to nothing. Here it reads plain files that stand in for `/pps`.

```bash
mkdir -p /tmp/fakepps/demo/hvac
printf '@status
temp_c:n:21.5
setpoint_c:n:22.0
fan:n:1
mode::auto
' > /tmp/fakepps/demo/hvac/status
touch '/tmp/fakepps/demo/hvac/.all?delta'
cat > /tmp/fakepps/bridge.conf <<'EOF'
[bridge]
mount = /tmp/fakepps
label = qemu1

[export]
path = /tmp/fakepps/demo/hvac/**

[mqtt]
enabled = yes
broker = 127.0.0.1:1883
EOF
timeout 2 build/host/bin/stele-bridge -c /tmp/fakepps/bridge.conf -n -D -v 2>&1 | grep 'would publish'
```

The empty file `.all?delta` stands in for the PPS directory stream, as in the bridge test suite.

```text
stele-bridge: would publish stele/qemu1/state/demo/hvac/status/temp_c retain=1 qos=1 bytes=4 payload=21.5
stele-bridge: would publish stele/qemu1/state/demo/hvac/status/setpoint_c retain=1 qos=1 bytes=4 payload=22.0
stele-bridge: would publish stele/qemu1/state/demo/hvac/status/fan retain=1 qos=1 bytes=1 payload=1
stele-bridge: would publish stele/qemu1/state/demo/hvac/status/mode retain=1 qos=1 bytes=4 payload=auto
```

The topic names are described in [docs/BRIDGES.md](https://github.com/CodewithJha/stele/blob/master/docs/BRIDGES.md) section 3.2.

### TARGET: publish to a test broker

Mosquitto was not installed on the test host, so this run used `tests/support/minibroker.py`, a small MQTT 3.1.1 broker written for the tests. **It is not Mosquitto.** The broker runs on the host. The guest reaches it at `10.0.2.2`. The config on the guest (`/tmp/bridge.conf`):

```ini
[bridge]
mount = /pps
label = qemu1

[export]
path = /pps/demo/hvac/**

[mqtt]
broker = 10.0.2.2:18831
qos = 1
```

```bash
printf 'temp_c:n:21.5\nsetpoint_c:n:21.0\nfan:n:1\nmode::auto\n' > /pps/demo/hvac/status    # guest, before the bridge starts
python3 tests/support/minibroker.py -p 18831          # host, prints every packet
stele-bridge -D -v -c /tmp/bridge.conf                 # guest
printf 'temp_c:n:22.4\n' >> /pps/demo/hvac/status      # guest, a few seconds later
```

Real output ([step7-mqtt.log](https://github.com/CodewithJha/stele/blob/master/docs/evidence/codelab/step7-mqtt.log), full packet log in [step7-broker-full.log](https://github.com/CodewithJha/stele/blob/master/docs/evidence/codelab/step7-broker-full.log)). These are the PUBLISH packets the broker received, as the test broker prints them (the first number is seconds since the broker started). The first is the bridge announcing itself. The next seven are the retained QoS 1 state of both objects. The last is `temp_c` published again after the write:

```text
1.891 {'dir': 'in', 'type': 'PUBLISH', 'client': 'stele-qemu1', 'topic': 'stele/qemu1/status', 'payload': b'online', 'qos': 0, 'retain': True, 'pid': 0, 'dup': False}
1.906 {'dir': 'in', 'type': 'PUBLISH', 'client': 'stele-qemu1', 'topic': 'stele/qemu1/state/demo/hvac/control/setpoint_c', 'payload': b'21.0', 'qos': 1, 'retain': True, 'pid': 4430, 'dup': False}
1.906 {'dir': 'in', 'type': 'PUBLISH', 'client': 'stele-qemu1', 'topic': 'stele/qemu1/state/demo/hvac/control/fan', 'payload': b'1', 'qos': 1, 'retain': True, 'pid': 4431, 'dup': False}
1.906 {'dir': 'in', 'type': 'PUBLISH', 'client': 'stele-qemu1', 'topic': 'stele/qemu1/state/demo/hvac/control/mode', 'payload': b'auto', 'qos': 1, 'retain': True, 'pid': 4432, 'dup': False}
1.906 {'dir': 'in', 'type': 'PUBLISH', 'client': 'stele-qemu1', 'topic': 'stele/qemu1/state/demo/hvac/status/temp_c', 'payload': b'21.5', 'qos': 1, 'retain': True, 'pid': 4433, 'dup': False}
1.906 {'dir': 'in', 'type': 'PUBLISH', 'client': 'stele-qemu1', 'topic': 'stele/qemu1/state/demo/hvac/status/setpoint_c', 'payload': b'21.0', 'qos': 1, 'retain': True, 'pid': 4434, 'dup': False}
1.906 {'dir': 'in', 'type': 'PUBLISH', 'client': 'stele-qemu1', 'topic': 'stele/qemu1/state/demo/hvac/status/fan', 'payload': b'1', 'qos': 1, 'retain': True, 'pid': 4435, 'dup': False}
1.906 {'dir': 'in', 'type': 'PUBLISH', 'client': 'stele-qemu1', 'topic': 'stele/qemu1/state/demo/hvac/status/mode', 'payload': b'auto', 'qos': 1, 'retain': True, 'pid': 4436, 'dup': False}
9.422 {'dir': 'in', 'type': 'PUBLISH', 'client': 'stele-qemu1', 'topic': 'stele/qemu1/state/demo/hvac/status/temp_c', 'payload': b'22.4', 'qos': 1, 'retain': True, 'pid': 4437, 'dup': False}
```

The last line of the bridge log on the guest:

```text
stele-bridge: br link=mqtt state=connected published=8 acked=8 inflight=0 inbound=0 rejected=0 reconnects=0 purges=0
```

Positive
: The bridge's MQTT client was tested against an in-process fake broker and, separately, against Mosquitto 2.0.21 in its test suite. The codelab run itself used the test broker.

## Move one consumer off PPS (TARGET)
Duration: 5:00

Now accept a write from MQTT. Use a second bridge config on the guest with no `[export]` and an `[inbound]` section:

```ini
[bridge]
mount = /pps
label = qemu1

[mqtt]
broker = 10.0.2.2:18831
qos = 1

[inbound]
allow = /pps/demo/hvac/control enc=n
```

The test broker stands in for `mosquitto_pub` and delivers one message:

```bash
echo 'pub stele/qemu1/set/demo/hvac/control/setpoint_c 23.0' | python3 tests/support/minibroker.py -p 18831   # host
cat /pps/demo/hvac/control                                                                                       # guest
```

Real output ([step8-inbound.log](https://github.com/CodewithJha/stele/blob/master/docs/evidence/codelab/step8-inbound.log)). The setpoint was `21.0` before:

```text
@control
setpoint_c:n:21.0
fan:n:1
mode::auto
```

and is `23.0` after. The last line of the bridge log shows one inbound message (`inbound=1`):

```text
@control
setpoint_c:n:23.0
fan:n:1
mode::auto
---
stele-bridge: connected to 10.0.2.2:18831 as stele-qemu1
stele-bridge: br link=mqtt state=connected published=0 acked=0 inflight=0 inbound=0 rejected=0 reconnects=0 purges=0
stele-bridge: resync of 0 objects
stele-bridge: br link=mqtt state=connected published=0 acked=0 inflight=0 inbound=1 rejected=0 reconnects=0 purges=0
```

Negative
: The bridge refuses an inbound path inside an exported directory, so this run needed two configs (D-87). Since D-92 one config can export `object = /pps/demo/hvac/status` and allow `/pps/demo/hvac/control` inbound ([BRIDGES.md](https://github.com/CodewithJha/stele/blob/master/docs/BRIDGES.md) section 5). Test T-BRG-034 covers that on the guest; this codelab step was not re-run with it.

## Mirror into QPP (TARGET)
Duration: 6:00

The bridge can mirror the same state one way into QPP value files. This ran on the QNX 8.0 QEMU guest against a real QPP 1.1.0 that was built from its own repository (commit `b5ca892`). QPP is not part of Stele and is not copied into it.

The bridge config. MQTT is off, and `mount` is where QPP is mounted. The demo uses its own mount names so it does not touch other services:

```ini
[bridge]
mount = /pps-qpp-demo
label = qppdemo

[export]
path = /pps-qpp-demo/demo/**

[mqtt]
enabled = no

[qpp]
enabled = yes
mount = /dev/qpp-demo
root = /dev/qpp-demo/stele
```

Build QPP and run the demo script ([demo/qpp-mirror-demo.sh](https://github.com/CodewithJha/stele/blob/master/demo/qpp-mirror-demo.sh)):

```bash
# On the host: build QPP from its own repository (not part of Stele), copy it to the guest
source ~/qnx800/qnxsdp-env.sh
git clone https://github.com/qnx/qnx-posix-publish-subscribe qpp-src   # the run used commit b5ca892
make -C qpp-src -j3                                                   # builds qpp-src/qpp/nto/x86_64/o/qpp
scp -P 2222 qpp-src/qpp/nto/x86_64/o/qpp root@127.0.0.1:/tmp/qpp
scp -P 2222 build/qnx-x86_64/bin/steled build/qnx-x86_64/bin/stele-bridge demo/qpp-mirror-demo.sh root@127.0.0.1:/tmp/
# On the guest: the script starts its own QPP, steled and bridge, then stops them
QPP=/tmp/qpp STELED=/tmp/steled BRIDGE=/tmp/stele-bridge sh /tmp/qpp-mirror-demo.sh
```

Real output ([step9-qpp.log](https://github.com/CodewithJha/stele/blob/master/docs/evidence/codelab/step9-qpp.log)). PPS `:n:` becomes a `double`, `:b:` a `boolean`, and `::` a `string`. QPP reads a double back with six decimals:

```text

== start QPP 1.1.0, steled and the bridge (MQTT off, QPP on)

== write two PPS objects through steled

== QPP tree under /dev/qpp-demo/stele/demo
/dev/qpp-demo/stele/demo:
hvac
lobby

/dev/qpp-demo/stele/demo/hvac:
name
on
temp_c

/dev/qpp-demo/stele/demo/lobby:
temp_c
hvac/temp_c = 21.500000   (datatype double)
hvac/on = true   (datatype boolean)
hvac/name = kitchen   (datatype string)
lobby/temp_c = 19.250000   (datatype double)

== change a value, then delete an object in PPS
hvac/temp_c = 23.000000
/dev/qpp-demo/stele/demo:
hvac

/dev/qpp-demo/stele/demo/hvac:
name
on
temp_c

== QPP service stopped and started again: the mirror writes the state again
mirror back after about 6 s
/dev/qpp-demo/stele/demo:
hvac

/dev/qpp-demo/stele/demo/hvac:
name
on
temp_c
hvac/temp_c = 23.000000
```

The guest test suite for this step ([tests/conformance/qpp.sh](https://github.com/CodewithJha/stele/blob/master/tests/conformance/qpp.sh)) ran again in the same session against the same real QPP. Its result lines ([step9-qpp-tests.log](https://github.com/CodewithJha/stele/blob/master/docs/evidence/codelab/step9-qpp-tests.log)):

```text
ok 1 - QPP-I1 100 attributes written through steled show up in the QPP value files with the chosen datatypes
ok 2 - QPP-I1 later changes reach the value files
ok 3 - QPP-I2 QPP stopped and started: the mirror waits, then writes the full current state again
ok 4 - QPP-I3 steled restarted: the mirror reopens its streams, resyncs and keeps mirroring
ok 5 - QPP-I4 an attribute and an object deleted in PPS are unlinked in QPP (unlink and rmdir work, nothing left stale)
ok 6 - QPP-I5 a later value that does not fit the datatype is skipped and counted, the old value stays
ok 7 - QPP-I6 names QPP refuses (a dot in an attribute or object name) are skipped and counted, other values continue
ok 8 - QPP-I7 the mirror is still working after the size probe
# 8 passed, 0 failed
```

The raw checks of QPP's file interface are in [qpp-api-probe.log](https://github.com/CodewithJha/stele/blob/master/docs/evidence/qpp/qpp-api-probe.log) (from an earlier session, not repeated here).

Negative
: Limits: QEMU only, not hardware. QPP refuses names with a `.` or `?` (such attributes are skipped and counted). Datatype `boolean` is spelled that way, not `bool`. QPP's own limit on string size was not found: 4000 bytes were held in full, and larger values never got past PPS. The QPP static (catalog) mode and control files were not used.

## Audit your own code (HOST)
Duration: 4:00

Find the PPS paths and options your code uses, then check each against [docs/PPS-COMPAT.md](https://github.com/CodewithJha/stele/blob/master/docs/PPS-COMPAT.md). This example uses a small sample file:

```bash
cat > /tmp/myapp.c <<'EOF'
#include <fcntl.h>
int main(void) {
    int fd = open("/pps/demo/hvac/status?wait,delta", O_RDONLY);
    int g = open("/pps/media/.all?deltadir,f=title", O_RDONLY);
    (void)fd; (void)g; return 0;
}
EOF
grep -rnoE '"/pps[^"]*"' /tmp/myapp.c
grep -rnoE '[?][a-z]+([=,][a-z0-9=,]+)*' /tmp/myapp.c
```

```text
3:"/pps/demo/hvac/status?wait,delta"
4:"/pps/media/.all?deltadir,f=title"
3:?wait,delta
4:?deltadir,f=title
```

`stele-scan` does the same for a whole source tree. It looks up every feature it finds in the PPS-COMPAT matrix and reports the row and status. It is a static inventory, not a compatibility test. It runs on the host and reads source text only. Run it on a directory that holds the sample:

```bash
mkdir -p /tmp/myapp && mv /tmp/myapp.c /tmp/myapp/
python3 tools/stele-scan/stele-scan.py /tmp/myapp --format markdown | sed -n '/^## Totals/,/^## Occurrences/p'
```

Real output ([step10-scan.log](https://github.com/CodewithJha/stele/blob/master/docs/evidence/codelab/step10-scan.log); the final `## Occurrences` heading that `sed` prints is left out):

```text
## Totals

| Features found | Occurrences | Heuristic occurrences | Supported | Partial | Not supported | Unknown |
|---:|---:|---:|---:|---:|---:|---:|
| 7 | 9 | 0 | 7 | 0 | 0 | 0 |

## Features

| Scanner feature | Matrix row | Matrix status | Scanner status | Occurrences | Heuristic |
|---|---|---|---|---:|---:|
| PPS object path under /pps | [C-01](https://github.com/CodewithJha/stele/blob/master/docs/PPS-COMPAT.md) (Objects as files under a mount point) | Supported | supported | 2 | 0 |
| Open option ?wait | [C-18](https://github.com/CodewithJha/stele/blob/master/docs/PPS-COMPAT.md) (`?wait`) | Supported | supported | 1 | 0 |
| Open option ?delta | [C-22](https://github.com/CodewithJha/stele/blob/master/docs/PPS-COMPAT.md) (`?delta`) | Supported | supported | 1 | 0 |
| Special object .all in full mode | [C-30](https://github.com/CodewithJha/stele/blob/master/docs/PPS-COMPAT.md) (`.all` in full mode) | Supported | supported | 1 | 0 |
| Open option ?deltadir | [C-33](https://github.com/CodewithJha/stele/blob/master/docs/PPS-COMPAT.md) (`?deltadir` on `.all`) | Supported | supported | 1 | 0 |
| Open option ?f= filter | [C-36](https://github.com/CodewithJha/stele/blob/master/docs/PPS-COMPAT.md) (`?f=` filters) | Supported | supported | 1 | 0 |
| Multiple comma-separated open options | [C-39](https://github.com/CodewithJha/stele/blob/master/docs/PPS-COMPAT.md) (Multiple options) | Supported | supported | 2 | 0 |
```

Look up each row in the PPS-COMPAT matrix and write down its status and its "Verified" column. That column says `no` for rows that need QNX. For your own code, use `--format json -o report.json` and read the `features` array. See [tools/stele-scan/README.md](https://github.com/CodewithJha/stele/blob/master/tools/stele-scan/README.md).

## Wrap-up
Duration: 2:00

What ran, and what did not:

- Stage 1, run the demo apps: the three HVAC demo apps written for this project worked against `steled` on a QNX 8.0 QEMU guest.
- Stage 2, bridge: ran on the guest against a test broker written for this project, in both directions. It was not run against Mosquitto in this codelab.
- Stage 3, QPP: the one-way mirror ran on the guest against a real QPP 1.1.0 (step `Mirror into QPP (TARGET)`). QPP code was not ported; no app was rewritten for QPP.
- These runs used software emulation. They say nothing about speed.

Clean up the host files:

```bash
rm -rf /tmp/hvac* /tmp/crash-events.jsonl /tmp/stele-state /tmp/fakepps /tmp/myapp.c /tmp/myapp
```

### Where to go next

- [PPS-COMPAT](https://github.com/CodewithJha/stele/blob/master/docs/PPS-COMPAT.md): what is and is not compatible.
- [BRIDGES](https://github.com/CodewithJha/stele/blob/master/docs/BRIDGES.md): the MQTT topics and configuration.
- [TESTING](https://github.com/CodewithJha/stele/blob/master/docs/TESTING.md): the test and soak evidence.
- [Stele repository](https://github.com/CodewithJha/stele): source and issues.
