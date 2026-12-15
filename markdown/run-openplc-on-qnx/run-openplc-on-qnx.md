id: run-openplc-on-qnx
title: Run an open-source PLC on QNX 8.0 (no hardware needed)
summary: Install OpenPLC Runtime v4 on QNX 8.0 in QEMU, run a water tank program, and drive its inputs through a QNX resource manager at /dev/openplc.
categories: Porting & Open Source
tags: intermediate
platforms: QEMU
published: 2026-12-15
featured: false
status: published
authors: Aiman Malib
feedback_link: https://github.com/qnx/codelabs/issues

# Run an open-source PLC on QNX 8.0 (no hardware needed)

## Overview
Duration: 3:00

You will install OpenPLC Runtime v4 on QNX 8.0 running in QEMU, load a small water tank program,
and watch the PLC control a simulated pump. Then you will read and write the PLC inputs as plain
files under `/dev/openplc`, served by a QNX resource manager, and change how that resource
manager reads a value.

This is an educational prototype, not for controlling real machinery.

### What you'll learn

- How a PLC scan cycle runs as real-time threads on QNX
- How a QNX resource manager turns `open`, `read` and `write` on a path into messages
- How to change the write handler for one PLC input, rebuild the plugin and see the result
- How to write your own sensor as a process that feeds the PLC

### What you'll need

- QNX 8.0 Quick Start Target Image (QSTI) running in QEMU, with network access from the guest.
  Follow the official codelab for [Ubuntu](https://qnx.github.io/codelabs/setup-qsti-qemu-on-ubuntu/)
  or [WSL](https://qnx.github.io/codelabs/qsti-qemu-on-wsl/) first.
- An SSH session on the guest as `qnxuser`, and that user's password (the image's default from the
  QSTI codelab). The image refuses SSH logins as root; leave that as it is.
- About an hour. No PLC hardware.
- Optional: [OpenPLC Editor](https://github.com/Autonomy-Logic/openplc-editor/releases) on your computer. Every step
  also works without it.

Open a root shell once with `sudo -i` and run every command in this codelab there, unless the
step says otherwise.

This codelab is also in Bahasa Melayu: [Jalankan PLC sumber terbuka atas QNX 8.0](https://aimanmalib.github.io/openplc-qnx/codelab/ms/).

## Install OpenPLC Runtime with one command
Duration: 8:00

The installer reads all its settings from `port/qnx/openplc-qnx.conf`: install paths, the `apk`
packages, the compiler, the enabled plugins and the ports. It installs the packages, fetches the
pinned upstream tag of OpenPLC Runtime, applies the patches in `patches/` and builds the PLC core
natively with clang on the guest. Nothing is cross-compiled.

First get this repository onto the guest:

```sh
apk add git
git clone https://github.com/aimanmalib/openplc-qnx.git ~/openplc-qnx
```

Look at what the installer will do before it does it:

```sh
cd ~/openplc-qnx
sh port/qnx/install-qnx.sh --dry-run
```

Then install:

```sh
cd ~/openplc-qnx
sh port/qnx/install-qnx.sh
```

### What you should see

One `==>` line per step: `apk` packages, a copy of this repository in `/opt/openplc-qnx`, upstream
tag, patches, native build, Python venv, psutil, HTTPS certificate, then data directories,
`plugins.conf` and the control script. The last line names the next command.
Run the installer again and every step reports that its result is already there, except the
repository copy, which is refreshed so that a `git pull` brings in new patches.

## Start the service
Duration: 3:00

The QSTI starts its own services with QNX's System Launch and Monitor and has no OpenRC, so the
installer adds a small control script, `openplc-ctl`. It starts the REST server with QNX's `on -d`;
the REST server starts the PLC core, which runs the scan cycle. The core keeps its sockets in
`/run/runtime`, and `/run` is not part of the QNX image, so the script adds it to the process
manager's path space with `ln -sP` (a link that lives until the next boot).

```sh
openplc-ctl start
openplc-ctl status
ls -l /run
```

Wait until the REST server answers:

```sh
apk add curl
until curl -sk https://127.0.0.1:8443/api/version; do sleep 2; done
echo
```

### What you should see

`status` reports `started`, and `/api/version` returns a small JSON object with the runtime
version. The log is in `/var/log/openplc-runtime.log`.

## Load the tank program
Duration: 6:00

The tank program is in `demo/tank/st/tank.st`. It reads the tank level from `%IW0` and a stop
input (simulated) from `%IX0.3`, and drives the pump on `%QX0.0` and a high level alarm on
`%QX0.1`. The pump starts below 300 and stops above 800, and the alarm turns on above 950.

There are two ways to load it.

**With OpenPLC Editor (optional).** Open the project in `demo/tank/editor/`, choose the remote
runtime at `https://<guest>:8443` and press upload. The runtime turns on only the plugins whose settings file is inside the uploaded bundle,
and Editor's bundle has no `conf/qnx_resmgr.json`, so `/dev/openplc` stays off after an Editor
upload. Use the curl path below for the steps that use `/dev/openplc`.

**With curl (no Editor).** The repository carries the payload that Editor builds for this
project, `demo/tank/payload/program.zip`. Copy it with the settings file of the `/dev/openplc`
plugin added, and without the Modbus master settings (in this codelab the simulated tank talks to
the PLC through `/dev/openplc`, not Modbus). Then create the first user, log in and upload it:

```sh
cd ~/openplc-qnx
python3 scripts/payload.py variant demo/tank/payload/program.zip /tmp/tank-devfs.zip \
  --add conf/qnx_resmgr.json=plugins/qnx_resmgr/qnx_resmgr.json --drop conf/modbus_master.json
API=https://127.0.0.1:8443/api
export OPENPLC_USER=student
OPENPLC_PASSWORD="$(head -c 12 /dev/urandom | od -An -tx1 | tr -d ' \n')"
export OPENPLC_PASSWORD
LOGIN="{\"username\":\"$OPENPLC_USER\",\"password\":\"$OPENPLC_PASSWORD\"}"
curl -sk -X POST "$API/create-user" -H 'Content-Type: application/json' -d "$LOGIN"
echo
TOKEN=$(curl -sk -X POST "$API/login" -H 'Content-Type: application/json' -d "$LOGIN" \
  | sed -n 's/.*"access_token" *: *"\([^"]*\)".*/\1/p')
curl -sk -H "Authorization: Bearer $TOKEN" -F file=@/tmp/tank-devfs.zip "$API/upload-file"
echo
```

The runtime compiles the program on the guest. Wait for the result, then start the PLC:

```sh
until curl -sk -H "Authorization: Bearer $TOKEN" "$API/compilation-status" \
  | grep -E '"status" *: *"(SUCCESS|FAILED)"'; do sleep 3; done
curl -sk -H "Authorization: Bearer $TOKEN" "$API/start-plc"
echo
curl -sk -H "Authorization: Bearer $TOKEN" "$API/status"
echo
```

The password is random and only lives in this shell. Keep the shell open: the next steps use
`$TOKEN`, `$OPENPLC_USER` and `$OPENPLC_PASSWORD`.

### What you should see

`compilation-status` ends with `"status": "SUCCESS"`, and `/api/status` reports `RUNNING`.

## Watch the tank
Duration: 4:00

There is no real tank. `demo/tank/plant.py` simulates one: water flows out all the time, and
flows in while the pump output is on. It talks to the PLC through `/dev/openplc`, the same files
you will use from the shell. `demo/tank/web.py` serves one page that draws the tank. Both read
their settings from `demo/tank/tank.toml` and use only the Python standard library.

```sh
cd ~/openplc-qnx
python3 demo/tank/plant.py --io devfs > /tmp/plant.log 2>&1 &
PLANT_PID=$!
python3 demo/tank/web.py --io devfs > /tmp/web.log 2>&1 &
WEB_PID=$!
sleep 5
cat /dev/openplc/iw/0
```

Open `http://<guest>:8080` in a browser on your computer. If your QEMU uses user networking,
forward guest port 8080 to a port on your computer first. The page has an English and Malay
switch.

![The tank page, served by web.py on the QNX guest, while the PLC program is running](tank-on-qnx.png)

### What you should see

The level number changes every few seconds. The level falls, the pump starts below 300, the level
rises and the pump stops above 800. The page shows the PLC state as `RUNNING`.

## Move a PLC input from the shell
Duration: 5:00

Every PLC input and output is a file. List them and read the pump output:

```sh
ls /dev/openplc /dev/openplc/ix /dev/openplc/qx
cat /dev/openplc/status
cat /dev/openplc/qx/0.0
```

Now press the stop input (simulated) by writing `1` to `ix/0.3`, and watch the pump:

```sh
echo 1 > /dev/openplc/ix/0.3
sleep 2
cat /dev/openplc/qx/0.0
```

Outputs belong to the PLC, so writing to one is refused:

```sh
echo 1 > /dev/openplc/qx/0.0 || echo "refused, as expected"
```

Release the stop input again:

```sh
echo 0 > /dev/openplc/ix/0.3
```

### What you should see

`status` prints `key=value` lines with the PLC state and a cycle counter. `qx/0.0` reads `0` while
`ix/0.3` is `1`, whatever the level. Writing to `qx/0.0` fails with a permission error. After you
write `0`, the pump follows the level again.

## Inside the resource manager
Duration: 8:00

`/dev/openplc` is not a driver and not a real file system. It is served by the `qnx_resmgr`
plugin in `plugins/qnx_resmgr/`, a shared library that the PLC core loads. On QNX, a process
registers a path with `resmgr_attach()`. From then on, when any program calls `open`, `read` or
`write` on that path, the kernel delivers a message to the registering process, and its handlers
reply. That is the whole trick: `cat` and `echo` work without knowing anything about PLCs.

Open `plugins/qnx_resmgr/qnx_resmgr.c` and follow one write:

1. `echo 1 > /dev/openplc/ix/0.3` sends an open message for `ix/0.3`. The open handler splits the
   path into area (`ix`), byte (`0`) and bit (`3`) and refuses addresses outside the ranges set
   in `qnx_resmgr.json` with `ENOENT`.
2. The write message reaches the write handler, which checks it with the default `iofunc` helpers,
   reads the bytes the client sent and parses `0` or `1`. Anything else is `EINVAL`.
3. The value goes into the shadow image (`qnx_shadow_set_in_bit` in `qnx_resmgr_shadow.c`), under
   a short priority-inheritance lock. The handler never touches the runtime buffers.
4. At the start of the next scan, the `cycle_start` hook copies inputs that a client has written
   into the PLC buffers. At the end of the scan, `cycle_end` copies the outputs back out for the
   read handler.

A slow or stuck client can only ever hold the shadow lock for a fixed-size copy, never the scan.

Now change it. Make `ix` files also accept the words `on` and `off`. Find where the write
handler turns the client's text into a number, and add:

```c
if (strncmp(text, "on", 2) == 0) value = 1;
else if (strncmp(text, "off", 3) == 0) value = 0;
```

Copy the edited file to the installed plugin, rebuild it on the guest, then stop and start the
PLC. The core loads the plugin again on every PLC start, so no service restart is needed:

```sh
cp ~/openplc-qnx/plugins/qnx_resmgr/qnx_resmgr.c /opt/openplc-qnx/plugins/qnx_resmgr/
make -C /opt/openplc-qnx/plugins/qnx_resmgr OPENPLC_SRC=/opt/openplc-runtime
curl -sk -H "Authorization: Bearer $TOKEN" "$API/stop-plc"
curl -sk -H "Authorization: Bearer $TOKEN" "$API/start-plc"
sleep 2
echo on > /dev/openplc/ix/0.3
cat /dev/openplc/qx/0.0
echo off > /dev/openplc/ix/0.3
```

### What you should see

You can point to the line where a write to `ix/0.3` lands in the shadow image. After the rebuild,
`echo on` stops the pump exactly like `echo 1` did.

## Stop the web server, keep the PLC
Duration: 4:00

The REST server is Python; the PLC core is a separate native process with its own real-time
threads. Kill the REST server hard and watch the outputs:

```sh
kill -9 "$(cat /var/run/openplc-qnx/webserver.pid)"
for _ in 1 2 3 4 5; do cat /dev/openplc/iw/0 /dev/openplc/qx/0.0 | tr '\n' ' '; echo; sleep 1; done
pidin -F '%a %N' | grep -E 'python3|plc_main'
openplc-ctl start
```

### What you should see

The level keeps moving and the pump keeps switching while the server is gone: the scan cycle
does not depend on it, and `pidin` still lists `plc_main`. The tank page shows the PLC state as
unknown until `openplc-ctl start` brings a new REST server, which finds the running core and
takes it over.

## Why this needs a real-time OS
Duration: 4:00

Upstream OpenPLC Runtime v4 is written for a real-time scheduler. Its scan cycle thread runs with
`SCHED_FIFO` priority, its watchdog runs one level above it, and its shared locks use priority
inheritance (`PTHREAD_PRIO_INHERIT`). See `docs/ARCHITECTURE.md` in the
[upstream repository](https://github.com/Autonomy-Logic/openplc-runtime).

QNX provides those as basic properties of the microkernel: fixed-priority preemptive scheduling,
priority inheritance on mutexes, and message passing where the server can run at the client's
priority or at its own. The `qnx_resmgr` service thread runs at a fixed low priority on a channel
that does not take on the client's priority, so a busy shell script cannot push it above the PLC
threads. Read the System Architecture guide in the
[QNX 8.0 documentation](https://www.qnx.com/developers/docs/8.0/) for priority inheritance and
message passing.

This codelab measures nothing. It shows the mechanisms, not their timing.

## Exercises
Duration: 10:00

**1. Change the pump thresholds.** The thresholds are constants in the program. Change
`LOW_LEVEL` and `HIGH_LEVEL` in `demo/tank/program.json`, run `python3 demo/tank/generate.py`
on your computer, then build and upload `demo/tank/editor/tank-st/` from OpenPLC Editor. Watch the pump switch
at the new levels.

**2. Add a low level alarm.** Add an output `low_alarm AT %QX0.2` that turns on below 100. After
uploading, stop the simulator, write `50` to `/dev/openplc/iw/0` and read
`/dev/openplc/qx/0.2`.

**3. Write your own sensor.** Stop the simulator and become the sensor yourself. This script
fills the tank by hand from the shell:

```sh
kill "$PLANT_PID"
for level in 100 250 400 600 850 900; do
  echo "$level" > /dev/openplc/iw/0
  sleep 1
  echo "level $level pump $(cat /dev/openplc/qx/0.0)"
done
```

Then go one step further: write a small C program that registers its own path, such as
`/dev/mysensor/level`, with `resmgr_attach()`, and serves a value from its read handler. Read it
with `cat`, and copy it into `/dev/openplc/iw/0` from a shell loop. Use
`plugins/qnx_resmgr/qnx_resmgr.c` as the pattern.

**4. Ask the advisor.** `demo/advisor/advisor.py` is a separate process that reads the tank files
and says in English and Malay what the tank is doing. It runs as a user that is not root, with no
QNX abilities, and only reads `/dev/openplc`: the PLC program decides, the advisor explains, and the
scan never waits for it. First upload the tank again with the tank files readable by every user
(only root may write inputs, and nobody may write outputs). Then start the simulator, try a write
as the advisor user, and leave the advisor running:

```sh
cd ~/openplc-qnx
sed 's/"0660"/"0664"/' plugins/qnx_resmgr/qnx_resmgr.json > /tmp/qnx_resmgr-read.json
python3 scripts/payload.py variant demo/tank/payload/program.zip /tmp/tank-advisor.zip \
  --add conf/qnx_resmgr.json=/tmp/qnx_resmgr-read.json --drop conf/modbus_master.json
curl -sk -H "Authorization: Bearer $TOKEN" -F file=@/tmp/tank-advisor.zip "$API/upload-file"
echo
until curl -sk -H "Authorization: Bearer $TOKEN" "$API/compilation-status" \
  | grep -E '"status" *: *"(SUCCESS|FAILED)"'; do sleep 3; done
curl -sk -H "Authorization: Bearer $TOKEN" "$API/start-plc"
echo
python3 demo/tank/plant.py --io devfs > /tmp/plant.log 2>&1 &
PLANT_PID=$!
cd /opt/openplc-qnx/demo/advisor
on -u 1101:1101 python3 advisor.py --probe-write
on -u 1101:1101 python3 advisor.py --count 0 > /tmp/advisor.log 2>&1 &
ADVISOR_PID=$!
sleep 12
tail -n 3 /tmp/advisor.log
```

Stop the advisor with `kill "$ADVISOR_PID"` when you have read its panel on the tank page. Its
settings are in `demo/advisor/advisor.toml` and its sentences in `demo/advisor/teks.json`;
`demo/advisor/README.md` shows the optional mode that words the sentence with a language model.

**5. Check your program.** `openplc-ctl check tank` becomes the sensor: it writes each step's level
and stop input to `/dev/openplc`, waits for the PLC to scan, and prints `PASS` or `FAIL` for the
step, with what it wanted and what it got. The steps, the words it prints and its limits are in
`demo/tank/check.toml`, so a lecturer can write a lab file for another program without touching
code (`openplc-ctl check /path/to/lab.toml`). Stop the simulator first: two writers on one input
cannot both be right, and the checker says so if you forget.

```sh
kill "$ADVISOR_PID" "$PLANT_PID" 2>/dev/null
openplc-ctl check tank
openplc-ctl check tank --lang ms
echo "exit $?"
```

### What you should see

In exercise 3 the pump reads `1` at the low levels and turns `0` once you pass 800.

In exercise 4, `--probe-write` prints `refused (EACCES)` for the pump output and the stop input.
The tank page shows the advisor's sentence in its Advisor panel. After `kill "$ADVISOR_PID"` the panel
says the advisor is not running, and the level keeps moving between the marks: the PLC did not need it.

In exercise 5, every step reads `PASS` and the last line says `9 of 9 steps passed`; with
`--lang ms` the same steps read `LULUS`. If you changed the thresholds in exercise 1, the steps
that cross them fail until you change `demo/tank/check.toml` too.

## Troubleshooting
Duration: 3:00

- **The installer stops.** It prints one sentence with the cause. Read it, fix that one thing
  and run it again; finished steps are skipped.
- **`apk add` fails.** The guest needs network access. Check `ping -c 1 oss.qnx.com`.
- **The program does not compile.** Run the `compilation-status` request from the load step
  again; its reply shows the compiler output.
- **The service does not start.** Read `/var/log/openplc-runtime.log`.
- **`/dev/openplc` is missing.** The PLC must be running: the plugin is loaded when the PLC
  starts. Run the `status` request from the load step and check that it says `RUNNING`.
- **The page does not load.** Check the port forward for 8080 and `/tmp/web.log`.

Clean up the simulator and the page when you are done:

```sh
kill "$WEB_PID" 2>/dev/null || true
kill "$PLANT_PID" 2>/dev/null || true
```

## Next steps
Duration: 2:00

- Write a resource manager of your own in the one-hour follow-up,
  [A safe-state output as a QNX resource manager](https://aimanmalib.github.io/openplc-qnx/codelab/en/resmgr-safe-state/).
- Read the upstream [OpenPLC Runtime](https://github.com/Autonomy-Logic/openplc-runtime) plugin
  documentation and write a plugin of your own.
- Read about resource managers in the QNX documentation and the
  [QNX codelabs](https://qnx.github.io/codelabs/).
- Open an issue on this repository if a step did not work for you.

This is an educational prototype, not for controlling real machinery.
