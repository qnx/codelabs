id: keep-a-qnx-service-alive-with-slm
title: Keep a QNX 8.0 service alive with SLM: start order, a repair rule, and a test that checks it recovered
summary: Use QNX System Launch and Monitor to start two services in order. Kill one and check that only that service restarts.
categories: Operating System, Reliability
tags: intermediate
platforms: QEMU
published: 2026-12-11
featured: false
status: published
authors: Stephen Sookra
feedback_link: https://github.com/qnx/codelabs/issues

# Keep a QNX 8.0 service alive with SLM: start order, a repair rule, and a test that checks it recovered

## Overview
Duration: 2:00

You will build two small programs. `heartbeatd` calls `sleep(1)`, then writes its next counter value to the QNX system log, in a loop. `reporterd` starts after the first heartbeat and stays running when the heartbeat process dies.

System Launch and Monitor (SLM) starts the programs in the order you set. You will give it a repair rule, check that the rule brings back the heartbeat, and run the same test with the rule removed.

### What you'll need

- A QNX Everywhere license and a host with QNX SDP 8.0.
- A disposable QNX 8.0 x86_64 QEMU quickstart guest with root access.
- The guest's `slogger2`, `slog2info`, `slay`, `sleep`, and `rm`.


<aside class="negative">
Use a test guest and a separate SLM instance. Leave the guest's boot configuration and system SLM alone.
</aside>

## Write the services
Duration: 6:00

Save this as `heartbeatd.c`. After the first log message, the program records its process ID (PID) in a file. Then it creates a marker so SLM can see that the program is ready.

```c
#include <stdio.h>
#include <stdlib.h>
#include <sys/slog2.h>
#include <unistd.h>

#define LAB "/tmp/qnx-slm-lab/"

int main(void)
{
    slog2_buffer_set_config_t config = {
        .buffer_set_name = "codelab_heartbeat",
        .num_buffers = 1,
        .verbosity_level = SLOG2_INFO,
        .buffer_config = {{ .buffer_name = "ticks", .num_pages = 1 }},
    };
    slog2_buffer_t log;
    const long pid = (long)getpid();

    if (slog2_register(&config, &log, 0) == -1 ||
        slog2f(log, 0, SLOG2_INFO, "heartbeatd pid=%ld tick=0", pid) == -1) {
        perror("heartbeatd slog2");
        return EXIT_FAILURE;
    }

    FILE *starts = fopen(LAB "starts.log", "a");
    if (!starts) {
        perror("heartbeatd starts.log");
        return EXIT_FAILURE;
    }
    int written = fprintf(starts, "heartbeatd %ld\n", pid);
    if (fclose(starts) == EOF || written < 0) {
        perror("heartbeatd write start");
        return EXIT_FAILURE;
    }

    FILE *ready = fopen(LAB "heartbeat.ready", "w");
    if (!ready || fclose(ready) == EOF) {
        perror("heartbeatd heartbeat.ready");
        return EXIT_FAILURE;
    }

    for (unsigned long tick = 1; ; ++tick) {
        sleep(1);
        if (slog2f(log, 0, SLOG2_INFO, "heartbeatd pid=%ld tick=%lu", pid, tick) == -1) {
            perror("heartbeatd slog2");
            return EXIT_FAILURE;
        }
    }
}
```

Save this as `reporterd.c`. It records its PID in the same file and waits. Each program adds one line per start. You will use those lines to check start order and count restarts.

```c
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(void)
{
    FILE *starts = fopen("/tmp/qnx-slm-lab/starts.log", "a");
    if (!starts) {
        perror("reporterd starts.log");
        return EXIT_FAILURE;
    }

    int written = fprintf(starts, "reporterd %ld\n", (long)getpid());
    if (fclose(starts) == EOF || written < 0) {
        perror("reporterd write start");
        return EXIT_FAILURE;
    }

    for (;;) {
        pause();
    }
}
```

## Set the launch order and repair rule
Duration: 4:00

Save this as `slm.xml`.


```xml
<SLM:system>
    <SLM:component name="reporterd">
        <SLM:depend state="stateless">heartbeatd</SLM:depend>
        <SLM:command>/tmp/qnx-slm-lab/reporterd</SLM:command>
    </SLM:component>
    <SLM:component name="heartbeatd">
        <SLM:command>/tmp/qnx-slm-lab/heartbeatd</SLM:command>
        <SLM:waitfor wait="pathname">/tmp/qnx-slm-lab/heartbeat.ready</SLM:waitfor>
        <SLM:repair backoff="2">restart</SLM:repair>
    </SLM:component>
</SLM:system>
```

The dependency tells SLM to start `heartbeatd` first, even though `reporterd` appears first in the file. The pathname wait holds `reporterd` until the marker appears. The stateless dependency lets `reporterd` keep running during repair. It holds no connection to the old heartbeat process.

The repair rule tells SLM to wait before it restarts `heartbeatd` after an abnormal exit. This wait is called backoff. If a restart attempt fails, SLM adds the same delay to the next wait. After a successful start, SLM resets the delay. SLM can stop retrying if the service fails too often. This lab checks that the service comes back. It does not measure the delay. [QNX SLM reference](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/s/slm.html)

<aside class="positive">
Clear the ready marker before you start a new SLM instance. Use the PID and start records to check recovery.
</aside>

## Build and copy the files
Duration: 4:00

Save the `test-restart.sh` block from **Test the repair rule** next to your C and XML files. On the host, load your SDP environment. Run these commands from the directory that holds the files.

[View the four source files from Long Night](https://github.com/StephenSook/long-night/tree/88eb10d3985c23056f8907292fe30215905d5f75/docs/codelab/src).

```bash
qcc -Vgcc_ntox86_64 -std=gnu11 -D_QNX_SOURCE -Wall -Wextra -fPIE -pie -o heartbeatd heartbeatd.c -lslog2
qcc -Vgcc_ntox86_64 -std=gnu11 -D_QNX_SOURCE -Wall -Wextra -fPIE -pie -o reporterd reporterd.c
```

Copy `heartbeatd`, `reporterd`, `slm.xml`, and `test-restart.sh` to a staging directory on the guest. Open a root shell on the guest, then type `sh` to start a child shell for the lab. Set `staging` to the absolute path of your staging directory, then run this block.

```sh
umask u=rwx,go=
mkdir /tmp/qnx-slm-lab &&
    cd /tmp/qnx-slm-lab &&
    cp "$staging"/heartbeatd "$staging"/reporterd "$staging"/slm.xml "$staging"/test-restart.sh . &&
    chmod u+x heartbeatd reporterd
```

The `umask` keeps the new lab files private by removing permissions for the group and other users.

If any command fails, stop and fix it. Keep the same child shell for the rest of the lab. Some checks below end with `exit 2` when they fail. That closes only the child shell, and your root shell stays open. The lab's shell functions close with the child shell, so the cleanup step at the end of the lab no longer works. In the root shell, run this block instead. It stops only the SLM instance that uses `/dev/slm_codelab`, stops any lab service still running, and removes the lab directory. Then start again from this step.

```sh
lab_slm=$(pidin -f aA | awk '$2 ~ /(^|\/)slm$/ && / -n \/dev\/slm_codelab / { print $1 }')
[ -z "$lab_slm" ] || kill -TERM $lab_slm
tries=15; while [ -e /dev/slm_codelab ] && [ "$tries" -gt 0 ]; do sleep 1; tries=$((tries - 1)); done
slay -f -Q heartbeatd reporterd; rm -r -f /tmp/qnx-slm-lab
[ ! -e /dev/slm_codelab ] && [ ! -e /tmp/qnx-slm-lab ] && pidin -f an | awk '$2 ~ /(^|\/)slm$/ { print "Lab removed. System SLM PID " $1 " still running" }'
```

```console
Lab removed. System SLM PID 16386 still running
```

## Start the private SLM instance
Duration: 5:00

Use a private control path so your queries reach only the lab's SLM instance. Use `none` as the fallback for components without a repair rule. The explicit heartbeat rule overrides that fallback. [QNX SLM reference](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/s/slm.html)


```sh
node=/dev/slm_codelab
N=15

system_slm() {
    processes=$(pidin -f an) || return 2
    printf '%s\n' "$processes" |
        awk '$1 ~ /^[0-9]+$/ && $2 ~ /(^|\/)slm$/ { print $1 }'
}

system_pid=$(system_slm)
case $system_pid in
    ''|*[!0-9]*) echo "Expected one system SLM before the lab starts"; exit 2 ;;
esac

last_pid() {
    [ -f starts.log ] || return 1
    awk -v name="$1" '$1 == name { pid = $2 } END { print pid }' starts.log
}

active() {
    case $2 in ''|0*|*[!0-9]*) return 1 ;; esac
    listing=$(/proc/boot/slmctl -n "$node" "active -p $2") || return 1
    printf '%s\n' "$listing" | grep -Eq "^[[:space:]]*$1[[:space:]]*$"
}

start_lab() {
    [ ! -e "$node" ] || return 2
    rm -f heartbeat.ready || return 2
    : > starts.log || return 2
    /proc/boot/slm -n "$node" -V -r none "$1" > slm.log 2>&1 &
    lab_pid=$!
    remaining=$N
    while [ "$remaining" -gt 0 ]; do
        kill -0 "$lab_pid" || return 2
        if [ -e "$node" ] && active heartbeatd "$(last_pid heartbeatd)" &&
            active reporterd "$(last_pid reporterd)"; then
            return 0
        fi
        sleep 1
        remaining=$((remaining - 1))
    done
    return 2
}

stop_lab() {
    saved_heartbeat=$(last_pid heartbeatd) || return 2
    saved_reporter=$(last_pid reporterd) || return 2
    for pid in "$saved_heartbeat" "$saved_reporter"; do
        case $pid in ''|0*|*[!0-9]*) return 2 ;; esac
    done
    kill -TERM "$lab_pid" || return 2
    wait "$lab_pid" || :
    # SLM stops its components as it exits; give them time to go.
    remaining=$N
    while [ "$remaining" -gt 0 ]; do
        if [ ! -e "$node" ] &&
            ! kill -0 "$saved_heartbeat" 2>/dev/null &&
            ! kill -0 "$saved_reporter" 2>/dev/null; then
            break
        fi
        sleep 1
        remaining=$((remaining - 1))
    done
    [ "$remaining" -gt 0 ] && [ "$(system_slm)" = "$system_pid" ] || return 2
    lab_pid=
}

show_ticks() {
    polls=$N
    while [ "$polls" -gt 0 ]; do
        ticks=$(slog2info -b codelab_heartbeat) || return 2
        if messages=$(printf '%s\n' "$ticks" |
            awk -v pid="$1" 'match($0, "heartbeatd pid=" pid " tick=[0-9]+$") {
                print substr($0, RSTART, RLENGTH)
                if ($0 ~ /tick=[1-9][0-9]*$/) running = 1
            }
            END { exit !running }'); then
            printf '%s\n' "$messages"
            return 0
        fi
        sleep 1
        polls=$((polls - 1))
    done
    return 2
}

start_lab "$PWD/slm.xml" || { cat slm.log; exit 2; }
```

```sh
/proc/boot/slmctl -n "$node" listall || exit 2
awk 'NR == 1 && $1 == "heartbeatd" { first = 1 }
     NR == 2 && $1 == "reporterd" { second = 1 }
     END { exit !(NR == 2 && first && second) }' starts.log || exit 2
cat starts.log
show_ticks "$(last_pid heartbeatd)"
```

Check that both components are listed and that the heartbeat start record comes first. Look for ticks from that PID.

```console
reporterd
heartbeatd
heartbeatd 1069086
reporterd 1069087
heartbeatd pid=1069086 tick=0
heartbeatd pid=1069086 tick=1
```

## Kill the heartbeat and observe recovery
Duration: 4:00

Check that the private SLM instance owns the heartbeat PID before you send the signal. `slay` uses an unusual exit status, so check the process state directly. [QNX slay reference](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/s/slay.html)


```sh
old_pid=$(last_pid heartbeatd)
reporter_pid=$(last_pid reporterd)
active heartbeatd "$old_pid" && active reporterd "$reporter_pid" || exit 2
slay -9 -m pid "$old_pid" || :

remaining=$N
while [ "$remaining" -gt 0 ]; do
    new_pid=$(last_pid heartbeatd)
    if [ "$new_pid" != "$old_pid" ] && active heartbeatd "$new_pid"; then
        break
    fi
    sleep 1
    remaining=$((remaining - 1))
done

[ "$remaining" -gt 0 ] &&
    ! kill -0 "$old_pid" 2>/dev/null &&
    active reporterd "$reporter_pid" || exit 2
cat starts.log
show_ticks "$new_pid"
```

Look for a new heartbeat PID and a counter that starts over. Check that the reporter has kept its original PID.

```console
heartbeatd 1069086
reporterd 1069087
heartbeatd 1286174
heartbeatd pid=1286174 tick=0
heartbeatd pid=1286174 tick=1
```

## Test the repair rule
Duration: 7:00

Save this as `test-restart.sh`. The test checks for recovery up to 20 times. It passes if the old heartbeat is gone, a new PID is active, and the restart count has increased. It also checks that the original reporter stays active. The restart count is the number of heartbeat starts after the first one.


```sh
#!/bin/sh
set -eu
cd /tmp/qnx-slm-lab || exit 2
node=/dev/slm_codelab

fail_setup() {
    printf 'ERROR: %s\n' "$1" >&2
    exit 2
}

active() {
    case $2 in ''|0*|*[!0-9]*) return 1 ;; esac
    listing=$(/proc/boot/slmctl -n "$node" "active -p $2") ||
        fail_setup "SLM query failed"
    printf '%s\n' "$listing" | awk -v name="$1" '
        NF == 1 && $1 == name { found = 1 }
        END { exit !found }
    '
}

read_starts() {
    snapshot=$(awk '
        $1 == "heartbeatd" && $2 ~ /^[1-9][0-9]*$/ { heartbeat = $2; ++hearts }
        $1 == "reporterd" && $2 ~ /^[1-9][0-9]*$/ { reporter = $2; ++reports }
        END { print heartbeat + 0, hearts + 0, reporter + 0, reports + 0 }
    ' starts.log) || fail_setup "cannot read starts.log"
    set -- $snapshot
    heartbeat_pid=$1 heartbeat_starts=$2 reporter_pid=$3 reporter_starts=$4
}

read_starts
active heartbeatd "$heartbeat_pid" || fail_setup "heartbeatd is not active"
active reporterd "$reporter_pid" || fail_setup "reporterd is not active"
old_pid=$heartbeat_pid old_starts=$heartbeat_starts
saved_reporter=$reporter_pid saved_reports=$reporter_starts

# slay uses a process count as its status. Check that the old PID goes away.
slay -9 -m pid "$old_pid" || :
max_checks=20
checks=0
while [ "$checks" -lt "$max_checks" ]; do
    if [ "$checks" -gt 0 ]; then
        sleep 1 || fail_setup "sleep failed"
    fi
    checks=$((checks + 1))
    read_starts
    if [ "$reporter_pid" -ne "$saved_reporter" ] ||
       [ "$reporter_starts" -ne "$saved_reports" ] ||
       ! active reporterd "$saved_reporter"; then
        fail_setup "reporterd did not stay active"
    fi
    if ! kill -0 "$old_pid" 2>/dev/null &&
       [ "$heartbeat_pid" -ne "$old_pid" ] &&
       [ "$heartbeat_starts" -gt "$old_starts" ] &&
       active heartbeatd "$heartbeat_pid"; then
        printf 'PASS: heartbeatd PID %s -> %s, restarts %s -> %s, reporterd PID %s\n' \
            "$old_pid" "$heartbeat_pid" "$((old_starts - 1))" \
            "$((heartbeat_starts - 1))" "$reporter_pid"
        exit 0
    fi
done

if kill -0 "$old_pid" 2>/dev/null; then
    fail_setup "slay did not stop heartbeatd"
fi
if [ "$heartbeat_starts" -ne "$old_starts" ]; then
    fail_setup "heartbeatd started but did not pass the recovery check"
fi
printf 'FAIL: heartbeatd stayed down after %s checks, restarts %s -> %s, reporterd PID %s\n' \
    "$checks" "$((old_starts - 1))" "$((heartbeat_starts - 1))" "$reporter_pid"
exit 1
```

Run the test with the repair rule in place. Start a fresh lab instance for each run so the earlier kill cannot affect the next one.

```sh
stop_lab && start_lab "$PWD/slm.xml" || exit 2
sh test-restart.sh
```

```console
PASS: heartbeatd PID 1482782 -> 1679392, restarts 0 -> 1, reporterd PID 1482783
```

Make a copy of the config with only the heartbeat repair rule removed. Run the same test with that copy. The heartbeat must stay down, the reporter must stay active, and the test must exit with status 1.

```sh
stop_lab &&
    sed '/<SLM:repair /d' slm.xml > no-repair.xml &&
    start_lab "$PWD/no-repair.xml" || exit 2

red_status=0
sh test-restart.sh || red_status=$?
printf 'Negative control exit status %s\n' "$red_status"
[ "$red_status" -eq 1 ] || exit 2
```

```console
FAIL: heartbeatd stayed down after 20 checks, restarts 0 -> 0, reporterd PID 1822751
Negative control exit status 1
```

| What you see | What to check |
| --- | --- |
| The heartbeat restarts during the red test | Check that the private instance loaded `no-repair.xml` after `stop_lab`. Check that the copy has no `SLM:repair` line. |
| The test prints `ERROR:` or the status is 2 | Check `slm.log` and `starts.log`. Confirm both services started and that the private SLM node answers before you run the test again. |
| The reporter PID changes | Check that the config still uses a stateless dependency and that the test targets the heartbeat PID. |

Start with the original config again. Run the same test and check that it passes.

```sh
stop_lab && start_lab "$PWD/slm.xml" || exit 2
sh test-restart.sh
```

```console
PASS: heartbeatd PID 2756638 -> 2953248, restarts 0 -> 1, reporterd PID 2756639
```

## Clean up and try the next step
Duration: 2:00

Stop the private SLM instance and remove the lab directory. A second run of this lab needs that directory to be gone. Check that the guest still has its original system SLM and that the lab services are gone. Your staging directory keeps its copies.

```sh
stop_lab || exit 2
cd / && rm -r -f /tmp/qnx-slm-lab || exit 2
printf 'System SLM PID %s still running; lab services stopped\n' "$system_pid"
```

```console
System SLM PID 16386 still running; lab services stopped
```

You used a dependency to set launch order, a file to check readiness, and a repair rule to bring back a stopped service. You also checked that your test catches a missing repair rule.

Next, try a session dependency for a client that has to reconnect to a fresh server. Check which PIDs change on your test guest. [QNX SLM reference](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/s/slm.html)
