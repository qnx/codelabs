id: googletest-on-qnx-with-vscode
title: Unit-test QNX 8.0 code with GoogleTest on a QEMU target, from VS Code
summary: Write GoogleTest tests for a QNX message-passing server, run them on a QNX 8.0 target in QEMU, read the slog2 lines of one test, and see what a hung test was blocked on, first by hand and then from the VS Code Test Explorer.
categories: Testing & Debugging
tags: intermediate
platforms: QEMU, Ubuntu, Windows (WSL)
published: 2026-12-13
featured: false
status: published
authors: Wageesha Tripathi
feedback_link: https://github.com/qnx/codelabs/issues

# Unit-test QNX 8.0 code with GoogleTest on a QEMU target, from VS Code

## Overview
Duration: 3:00

QNX SDP 8.0 offers GoogleTest as a package. Host-side tests are fine for portable logic, but the real behaviour of channels, pulses, `MsgSend()` and slog2 only exists **on QNX**. To test those parts, the test program has to run on a QNX target.

In this codelab you test a small thermostat controller. It has control logic that logs to slog2 and a server that takes temperature readings over native message passing. One of its tests fails because of a bug planted in the sample, and you will find the bug from the slog2 lines of that one test.

You go through the workflow twice. First by hand, so you know each step: cross-build, copy, run on the target, read the result, read the logs. Then from the VS Code Test Explorer, where the same steps happen when you press Run.

### What you'll learn

- How to install GoogleTest for QNX SDP 8.0 and build against it (there are three traps when building)
- How to start a `mkqnximage` QNX 8.0 image in QEMU without a network bridge and without `sudo`
- How to test a QNX message-passing server inside one test process
- How to read the slog2 lines of exactly one test
- How to see what a hung test was blocked on before you kill it
- How to run all of this from the VS Code Test Explorer

### What you'll need

- A QNX Everywhere license and QNX SDP 8.0 installed on Ubuntu 22.04, or on Windows 11 in WSL2 with Ubuntu 22.04. This codelab assumes the SDP is in `~/qnx800`. See [Get a free non-commercial QNX license](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/).
- `qemu-system-x86_64`, `make`, `git`, `ssh` and Node.js 20 or newer on that host. On Ubuntu: `sudo apt install qemu-system-x86 make git openssh-client`. The `nodejs` package of Ubuntu 22.04 is older than 20, so install Node.js from [nodejs.org](https://nodejs.org/en/download).
- VS Code (on Windows, with the WSL extension)
- About 55 minutes

## Install GoogleTest and get the sample
Duration: 5:00

### Add GoogleTest to the SDP

GoogleTest is a separate package of the SDP, named `com.qnx.qnx800.osr.googletest`. Install it with the QNX Software Center (the easiest way), or from the command line with the Software Center's `qnxsoftwarecenter_clt` tool, run from the folder where the Software Center is installed:

```bash
./qnxsoftwarecenter_clt -myqnx.user <your myQNX email> -myqnx.password <your password> \
  -destination ~/qnx800 -installPackage com.qnx.qnx800.osr.googletest
```

> aside negative
>
> This command puts your password in the shell history. Start the line with a space (most Ubuntu shells then skip it), or use the Software Center window instead.

Check that the headers and the library are there:

```bash
source ~/qnx800/qnxsdp-env.sh
ls $QNX_TARGET/usr/include/gtest/gtest.h
ls $QNX_TARGET/x86_64/usr/lib/libgtest.so.1.11.0
```

### Get the sample

The sample lives in the repository of QNX Test Explorer, the VS Code extension you use in the second half:

```bash
git clone https://github.com/WST2002/qnx-test-explorer.git ~/qnx-test-explorer
cd ~/qnx-test-explorer
```

Look at the three files you will work with:

- `sample/src/thermostat.c`: the controller and its message-passing server
- `sample/test/thermostat_test.cpp`: the GoogleTest tests
- `sample/Makefile`: the cross-build

## Start a QNX 8.0 target in QEMU
Duration: 7:00

### Build the image

`mkqnximage` builds a small QNX 8.0 image. Give it your SSH public key so you can log in as `root` without a password:

```bash
source ~/qnx800/qnxsdp-env.sh
mkdir -p ~/.ssh
test -f ~/.ssh/id_ed25519 || ssh-keygen -q -t ed25519 -N '' -f ~/.ssh/id_ed25519
mkdir -p ~/qnx-target
cd ~/qnx-target
mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/.ssh/id_ed25519.pub
```

### Start it without a bridge

`mkqnximage --run` connects QEMU to a network bridge, which needs `sudo` and extra setup, especially in WSL. For running tests you only need SSH, so the sample starts QEMU with user-mode networking and forwards the SSH port of the target to your own machine:

```bash
cd ~/qnx-test-explorer
scripts/run-target.sh ~/qnx-target
```

The important part of that script is this QEMU option:

```bash
-netdev "user,id=net0,hostfwd=tcp:127.0.0.1:2222-:22" -device virtio-net-pci,netdev=net0
```

The target gets its address from QEMU's built-in DHCP server, and port 2222 on your host leads to port 22 on the target.

### Check it

The target needs a few seconds to boot. If your host has no KVM (no writable `/dev/kvm`, as in some WSL setups), the script starts QEMU without hardware acceleration and the boot takes longer; if the loop ends before SSH answers, run it again. This loop tries SSH up to 30 times, 2 seconds apart:

```bash
for i in $(seq 30); do
  ssh -p 2222 -o ConnectTimeout=2 -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null root@127.0.0.1 uname -a && break
  sleep 2
done
```

```console
QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
```

> aside positive
>
> The two `-o` options stop SSH from checking and remembering the host key. A rebuilt image has a new key every time, so this is convenient for a throwaway target on `127.0.0.1`. Keep normal host-key checking for real devices.

> aside negative
>
> If SSH still answers `Connection refused` after a minute, look at the boot log with `tail ~/qnx-target/output/console.log`, and check that QEMU is running with `cat ~/qnx-target/output/qemu.pid` and `ps -p $(cat ~/qnx-target/output/qemu.pid)`. If port 2222 is already taken on your host, start the target with `QNX_TARGET_SSH_PORT=2223 scripts/run-target.sh ~/qnx-target` and use that port.

To make the next commands shorter, put the target in `~/.ssh/config`:

```
Host qnxtarget
    HostName 127.0.0.1
    Port 2222
    User root
    StrictHostKeyChecking no
    UserKnownHostsFile /dev/null
    LogLevel ERROR
```

Now `ssh qnxtarget uname -a` works. `LogLevel ERROR` hides the warning that SSH would otherwise print on every connection about the unknown host key.

## Read the code under test
Duration: 5:00

Open `sample/src/thermostat.c`. The controller keeps the heater on between a low and a high limit (hysteresis), and logs every decision to slog2:

```c
int thermostat_update(thermostat_t *t, int32_t milli_celsius)
{
    if (milli_celsius < t->low_milli_celsius) {
        t->heater_on = 1;
        slog2f(NULL, 1, SLOG2_INFO, "reading %d below low limit %d: heater on", milli_celsius, t->low_milli_celsius);
    } else if (milli_celsius > t->low_milli_celsius) {
        t->heater_on = 0;
        slog2f(NULL, 2, SLOG2_INFO, "reading %d above limit %d: heater off", milli_celsius, t->low_milli_celsius);
    }
    return t->heater_on;
}
```

The server receives readings on a channel and replies with the heater state. It stops when a pulse arrives, and it rejects message types it does not know:

```c
void thermostat_serve(thermostat_t *t, int chid)
{
    for (;;) {
        thermostat_msg_t msg;
        rcvid_t rcvid = MsgReceive(chid, &msg, sizeof(msg), NULL);
        if (rcvid <= 0) {
            slog2f(NULL, 3, SLOG2_NOTICE, "pulse or error on channel %d: server stops", chid);
            return;
        }
        if (msg.type != THERMOSTAT_MSG_READING) {
            slog2f(NULL, 4, SLOG2_WARNING, "unknown message type %u rejected", (unsigned)msg.type);
            MsgError(rcvid, ENOSYS);
            continue;
        }
        thermostat_reply_t reply = {thermostat_update(t, msg.milli_celsius)};
        MsgReply(rcvid, 0, &reply, sizeof(reply));
    }
}
```

`thermostat_log_init()` registers a slog2 buffer set named `thermostat` with one buffer named `control`. Remember these two names; you will see them in the log lines.

## Test a message-passing server with GoogleTest
Duration: 6:00

Open `sample/test/thermostat_test.cpp`.

### A plain test

The logic tests use a fixture that creates a thermostat with limits of 19 °C and 21 °C:

```cpp
TEST_F(ThermostatTest, HeaterStaysOnInsideBand)
{
    thermostat_update(&thermostat, 18500);
    EXPECT_EQ(1, thermostat_update(&thermostat, 20000));
}
```

### A test that talks to the server

To test the server you need a channel, a connection to it and a thread that serves it. All three fit in one test process. The fixture creates the channel, attaches to it and starts the server thread:

```cpp
void SetUp() override
{
    ThermostatTest::SetUp();
    chid = ChannelCreate(0);
    ASSERT_NE(-1, chid);
    coid = ConnectAttach(0, getpid(), chid, _NTO_SIDE_CHANNEL, 0);
    ASSERT_NE(-1, coid);
    server = std::thread([this] { thermostat_serve(&thermostat, chid); });
}

void TearDown() override
{
    MsgSendPulse(coid, -1, _PULSE_CODE_MINAVAIL, 0);
    server.join();
    ConnectDetach(coid);
    ChannelDestroy(chid);
}
```

`TearDown()` sends a pulse. `MsgReceive()` returns 0 for a pulse, the server loop ends, and `join()` returns. Without the pulse, the server thread would stay blocked in `MsgReceive()` (RECEIVE-blocked), and `server.join()` would wait forever.

Once the server runs, the tests are ordinary QNX client code:

```cpp
TEST_F(ThermostatServerTest, RejectsAnUnknownMessageType)
{
    thermostat_msg_t msg = {static_cast<uint16_t>(THERMOSTAT_MSG_READING + 1), 0};
    errno = 0;
    EXPECT_EQ(-1, MsgSend(coid, &msg, sizeof(msg), nullptr, 0));
    EXPECT_EQ(ENOSYS, errno);
}
```

### Your own main()

The file has its own `main()` instead of linking `libgtest_main`, because the slog2 buffer set has to be registered once before the tests run:

```cpp
int main(int argc, char **argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    thermostat_log_init();
    return RUN_ALL_TESTS();
}
```

## Cross-build the tests
Duration: 4:00

```bash
source ~/qnx800/qnxsdp-env.sh
cd ~/qnx-test-explorer/sample
make
```

```console
mkdir -p build
qcc -Vgcc_ntox86_64 -g -Wall -Wextra -Isrc -c -o build/thermostat.o src/thermostat.c
q++ -Vgcc_ntox86_64_cxx -g -Wall -Wextra -Isrc -std=gnu++17 -c -o build/thermostat_test.o test/thermostat_test.cpp
q++ -Vgcc_ntox86_64_cxx -o build/thermostat_test build/thermostat.o build/thermostat_test.o -lgtest -lregex -lslog2
```

Three details in these lines are the traps:

- **`-Vgcc_ntox86_64_cxx`, not `_gpp`.** The `libgtest.so` of the SDP is built with the LLVM C++ library (libc++). The `_gpp` variant links the GNU C++ library, and the link ends in a wall of `undefined reference` errors to `std::__2::` symbols, the namespace of libc++. The `_cxx` variant selects libc++; it is also the default, so plain `-Vgcc_ntox86_64` works too.
- **`-lregex`.** GoogleTest uses `regcomp()`, which on QNX is in `libregex`. Without it you get `undefined reference to regcomp`.
- **`-std=gnu++17`, not `-std=c++17`.** The strict mode hides POSIX functions such as `getpid()`.

Also note `#include <sys/iomsg.h>` in `thermostat.h`: that is where `_IO_MAX` comes from. Your own message types have to be above `_IO_MAX`, so they cannot be mistaken for the I/O messages of the system.

## Run the tests on the target by hand
Duration: 6:00

The commands in this step run from the `sample` folder with the SDP environment set. In a new terminal, first run:

```bash
source ~/qnx800/qnxsdp-env.sh
cd ~/qnx-test-explorer/sample
```

### Copy the program and the library

The default `mkqnximage` image has no `libgtest.so`, so copy it next to the test. `/data` is the writable partition of the image:

```bash
ssh qnxtarget mkdir -p /data/tests/lib
scp build/thermostat_test qnxtarget:/data/tests/
scp $QNX_TARGET/x86_64/usr/lib/libgtest.so.1.11.0 qnxtarget:/data/tests/lib/
```

### Run

```bash
ssh qnxtarget 'cd /data/tests && LD_LIBRARY_PATH=/data/tests/lib ./thermostat_test'
```

```console
[ RUN      ] ThermostatTest.HeaterStaysOnInsideBand
test/thermostat_test.cpp:32: Failure
Expected equality of these values:
  1
  thermostat_update(&thermostat, 20000)
    Which is: 0
[  FAILED  ] ThermostatTest.HeaterStaysOnInsideBand (0 ms)
...
[  PASSED  ] 4 tests.
[  FAILED  ] 1 test, listed below:
[  FAILED  ] ThermostatTest.HeaterStaysOnInsideBand

 1 FAILED TEST
  YOU HAVE 1 DISABLED TEST
```

Four tests pass on QNX, among them the two that use message passing. One fails: at 20 °C, inside the band, the heater went off.

### Read the logs, and hit the problem

```bash
ssh qnxtarget slog2info -S -b thermostat
```

```console
Dec 15 08:23:29.096              thermostat.798741              control*     1      SLOG2_INFO  reading 18500 below low limit 19000: heater on
Dec 15 08:23:29.096              thermostat.798741              control      1      SLOG2_INFO  reading 18500 below low limit 19000: heater on
Dec 15 08:23:29.096              thermostat.798741              control      2      SLOG2_INFO  reading 21500 above limit 19000: heater off
Dec 15 08:23:29.096              thermostat.798741              control      1      SLOG2_INFO  reading 18500 below low limit 19000: heater on
Dec 15 08:23:29.096              thermostat.798741              control      2      SLOG2_INFO  reading 20000 above limit 19000: heater off
Dec 15 08:23:29.098              thermostat.798741              control      1      SLOG2_INFO  reading 18000 below low limit 19000: heater on
...
```

The lines of all five tests are mixed in one buffer set. Which lines belong to the failing test?

## Read the slog2 lines of one test
Duration: 5:00

Every slog2 buffer set that a process registers gets its own file under `/dev/shmem/slogger2/`, named after the buffer set and the **process ID** of its owner. You can see them on the target:

```bash
ssh qnxtarget ls /dev/shmem/slogger2/
```

```console
...
thermostat.798741
```

The number at the end is the process ID. GoogleTest normally runs all tests in one process, so their lines share one buffer set. But if each test runs in its own process, each test gets its own buffer set, and the question "which lines belong to this test" has an exact answer. The sample registers one buffer set, `thermostat`, so every test process writes its lines to its own file: `thermostat.` followed by its process ID. The file stays readable after the process exits, until slogger2 reuses that memory, which is long enough to read it right away. GoogleTest can run a single test with `--gtest_filter`. Put it together in one command on the target:

```bash
ssh qnxtarget 'cd /data/tests
  LD_LIBRARY_PATH=/data/tests/lib ./thermostat_test --gtest_filter=ThermostatTest.HeaterStaysOnInsideBand >/dev/null & pid=$!
  wait $pid
  slog2info -S -l /dev/shmem/slogger2/thermostat.$pid'
```

```console
buffer_set_name=thermostat, num_buffers=1
  buffer_name=control
Dec 15 08:23:29.701              thermostat.909333              control*     1      SLOG2_INFO  reading 18500 below low limit 19000: heater on
Dec 15 08:23:29.701              thermostat.909333              control      2      SLOG2_INFO  reading 20000 above limit 19000: heater off
```

`slog2info -l` reads one buffer set file, and `-S` prints the severity as a name.

> aside negative
>
> Keep `cd /data/tests` on its own line. If you write `cd /data/tests && ./thermostat_test ... &`, the shell puts the whole `&&` list in the background, and `$!` is the process ID of a subshell, not of your test. The buffer set file is then not found.

Now the logs show the bug: the reading of 20000 was compared with the limit **19000**. The heater should go off above the **high** limit, 21000. Look at the `else if` in `thermostat_update()`: it uses `low_milli_celsius`.

Do not fix it yet. You will fix it from VS Code in a moment.

## See what a hung test is blocked on
Duration: 5:00

The sample has one more test, disabled by default. It sends a message to a channel that nobody receives on. From the test's point of view the server never replies; on QNX the message was not even received, as you will see:

```cpp
TEST(ThermostatHangTest, DISABLED_WaitsForAServerThatNeverReplies)
{
    int chid = ChannelCreate(0);
    int coid = ConnectAttach(0, getpid(), chid, _NTO_SIDE_CHANNEL, 0);
    thermostat_msg_t msg = {THERMOSTAT_MSG_READING, 18000};
    thermostat_reply_t reply = {0};
    EXPECT_EQ(0, MsgSend(coid, &msg, sizeof(msg), &reply, sizeof(reply)));
}
```

Run it in the background, wait two seconds and ask the process manager about its threads before you kill it:

```bash
ssh qnxtarget 'cd /data/tests
  LD_LIBRARY_PATH=/data/tests/lib ./thermostat_test --gtest_also_run_disabled_tests --gtest_filter="*Hang*" >/dev/null & pid=$!
  sleep 2
  pidin -p $pid -F "%b|%h|%J|%B|%K"
  kill -9 $pid'
```

```console
tid|thread name         |STATE         |Blocked                     |kernel call
  1|1                   |SEND          |8605719                     |msg_sendv
```

`%b` is the thread id, `%h` the thread name, `%J` the state of the thread, `%B` what it is blocked on and `%K` the last kernel call. Thread 1 is **SEND-blocked** on process 8605719, which is the test process itself: the message was sent, and no thread has called `MsgReceive()` on that channel. Had a server received the message and not replied, the state would be `REPLY`.

On QNX the kernel knows exactly what every thread waits for, and one `pidin` call before the `kill` keeps that answer.

## Run the tests from the VS Code Test Explorer
Duration: 7:00

You now know every step: build, copy, list, run one test per process, read its buffer set, take the thread states of a hung test. QNX Test Explorer does these steps for you and puts the results where VS Code shows test results.

### Build and start the extension

```bash
cd ~/qnx-test-explorer
npm install
npm run build
code .
```

On Windows, run `code .` inside WSL so VS Code opens the folder in a WSL window. Press **F5**. A second VS Code window opens with the `sample` folder. If it asks whether you trust the authors of the files in this folder, choose **Yes, I trust the authors**: in Restricted Mode the extension does not run, because it runs the build command from `qnx-tests.json`.

### The config file

The extension looks for a file named `qnx-tests.json`. Open `sample/qnx-tests.json`:

```json
{
  "target": { "host": "127.0.0.1", "port": 2222, "user": "root", "hostKeyChecking": "off" },
  "sdpEnv": "~/qnx800/qnxsdp-env.sh",
  "build": "make",
  "binaries": ["build/thermostat_test"],
  "libraries": ["$QNX_TARGET/x86_64/usr/lib/libgtest.so.1.11.0"],
  "remoteDir": "/data/qte/thermostat",
  "timeoutSeconds": 5
}
```

It holds what you typed by hand before: where the target is, how to build, which program and library to copy, and where to put them.

### What happens when you press Run

The extension does the steps you just did by hand:

1. Sources `sdpEnv` and runs the `build` command on your host.
2. Copies the `binaries` and `libraries` to `remoteDir` on the target over SSH.
3. Runs the test program on the target with `--gtest_list_tests` to find the tests and their source lines.
4. Runs each test in its own process with `--gtest_filter`.
5. Reads the slog2 buffer sets of that process and attaches the lines to the test result.
6. If a test runs longer than `timeoutSeconds`, runs `pidin` on its threads, then kills it.

The target has to be running and reachable with the `target` settings before you press Run.

### Run everything

Click the **Testing** icon (the flask) in the activity bar. The extension builds, copies and asks the test program on the target for its tests. Click **Run Tests**.

![Four tests pass and one fails in the VS Code Test Explorer](run-all.png)

Four green marks, one red. Click the red test: VS Code opens the test at the failing line, with the GoogleTest message and, under it, the slog2 lines that this test's own process wrote:

![The failed test at line 32 with the GoogleTest message and the slog2 lines of this test](failure-with-slog2.png)

### Fix the bug

In `sample/src/thermostat.c`, compare with the high limit:

```c
    } else if (milli_celsius > t->high_milli_celsius) {
        t->heater_on = 0;
        slog2f(NULL, 2, SLOG2_INFO, "reading %d above high limit %d: heater off", milli_celsius, t->high_milli_celsius);
    }
```

Save and click **Run Tests** again. The extension rebuilds, copies the new program and runs it: five of five pass. (The tool's own tests in the repository expect the sample with its bug, so run `git checkout sample/src/thermostat.c` before you run them.)

### Run the hung test

Hover over `DISABLED_WaitsForAServerThatNeverReplies` and click its run button. After the five seconds from `timeoutSeconds` the test is marked as an error, and the message holds what `pidin` said:

![The hung test in VS Code with the state of its thread](hung-test.png)

```console
No result after 5 s: the test process was killed

Threads when it was killed:
thread 1: SEND-blocked, its message to pid 6840343 was not received yet (last kernel call msg_sendv)
```

### The same in CI

The extension has a command-line twin that uses the same config file, so the same run works in CI. Its exit code is 1 when a test failed, hung or crashed:

```bash
cd sample
node ../dist/cli.js run
```

```console
...
PASS  ThermostatTest.HeaterStaysOnInsideBand (0 ms)
...
5 tests: 5 passed, 0 failed, 0 hung, 0 crashed, 0 skipped
```

## Use it for your own code
Duration: 2:00

To test your own QNX project this way:

1. Write GoogleTest tests and link them with `q++ -Vgcc_ntox86_64_cxx ... -lgtest -lregex`.
2. Call `slog2_register()` before `RUN_ALL_TESTS()` if your code logs to slog2.
3. For a server, create the channel and the server thread in the fixture and stop the server with a pulse in `TearDown()`.
4. Copy every shared library your test program needs that the target image does not have, and list it under `libraries`.
5. Put a `qnx-tests.json` next to your build files with your build command, test programs and target.

When you are done, stop the target:

```bash
kill $(cat ~/qnx-target/output/qemu.pid)
```

### What you learned

- GoogleTest for QNX SDP 8.0 is the package `com.qnx.qnx800.osr.googletest`, and it links with the `_cxx` compiler variant and `-lregex`
- A `mkqnximage` image runs in QEMU with user-mode networking and a forwarded SSH port, with no bridge and no `sudo`
- A message-passing server can be tested inside one process with `ChannelCreate()`, `ConnectAttach()` and a server thread
- slog2 keeps one buffer set per process, so one process per test gives the log lines of exactly one test
- `pidin -p $pid -F "%b|%h|%J|%B|%K"` shows what a hung test is blocked on before you kill it

### Resources

- [QNX Test Explorer](https://github.com/WST2002/qnx-test-explorer)
- [slog2info](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/s/slog2info.html) and [pidin](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/p/pidin.html) in the QNX 8.0 Utilities Reference
- [mkqnximage](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/m/mkqnximage.html)
- [GoogleTest primer](https://google.github.io/googletest/primer.html)
