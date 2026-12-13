id: safety-ai-and-llm-on-one-qnx-computer
title: A Safety AI and an LLM on One QNX Computer
summary: Sign a perception model, serve it from a QNX resource manager next to an LLM, stop late requests at kernel-enforced deadlines, lock the service down with secpol and abilities, then crash it and read its black box.
categories: AI & ML, Security
tags: intermediate
platforms: QEMU, Ubuntu
published: 2026-12-13
featured: false
status: published
authors: Harsh Bhanushali, Dhairya Patel
feedback_link: https://github.com/qnx/codelabs/issues

# A Safety AI and an LLM on One QNX Computer

## Overview
Duration: 3:00

![The live drive dashboard: the 64-beam scan the perception model sees, the brake decision, latency against the 10 ms deadline and the planner's advice](dashboard.jpg)

In a car, the model that decides whether to brake and the language model that
talks to the driver run on the same computer. The first must answer in a few
milliseconds, every time, and only a signed, approved version may run. The
second can be slow, but must never take the CPU away from the first.

In this codelab you package your own perception model, sign it, install it on
score-aip, call it from C with a hard deadline, watch a deadline cut an LLM
short, try to sneak in a modified model, ship an update and roll it back, and
lock the service down with QNX security policy permissions.

### What you'll learn

- how a model becomes a signed, versioned package (the Eclipse S-CORE draft
  format) and why the service refuses anything else;
- how a deadline travels from your call to the kernel to the service on QNX;
- how a safety model and an LLM get different scheduling on one service;
- how per-operation permissions keep apps away from model installation;
- how the service survives its own crash without your app noticing more
  than a few milliseconds, and how its black box tells you why it died;
- how QNX abilities keep an infotainment app away from the safety model.

### What you'll need

- A Linux x86-64 machine (Ubuntu is fine) with `gcc`, `make` and Python 3 with
  the `cryptography` package (`pip install cryptography`).
- Optional, to run the same steps on QNX 8.0: the QNX SDP 8.0 with a
  [free non-commercial license](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/)
  and QEMU (see
  [Run the Quick Start Target Image on QEMU](https://qnx.github.io/codelabs/setup-qsti-qemu-on-ubuntu/)).

### Where the output comes from

The service is [score-aip](https://github.com/DhairyaPatel-Devloper/score-aip-qnx), an open-source implementation of the
[Eclipse S-CORE AI Platform](https://eclipse-score.github.io/score/main/features/ai_platform/)
on QNX OS 8.0. The output in each step was captured on its Linux development
build, which runs the same code behind the same API, so anyone can follow
along. The **QNX** notes say what is different on QNX, and the next page shows
how to run everything on QNX 8.0 in QEMU.

## Run It on QNX 8.0 (Optional)
Duration: 2:00

Everything in this codelab also runs on a QNX 8.0 target. With the QNX SDP 8.0
installed (a [free non-commercial license](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/)
is enough):

```bash
source ~/qnx800/qnxsdp-env.sh
make qnx                       # builds every program with qcc into build/qnx-x86_64/
scripts/qnx_run.sh all         # boots QNX 8.0 in QEMU, runs every demo, collects the results
scripts/qnx_run.sh live        # the live drive demo, with its dashboard served by the target
```

On the target the service is a resource manager at `/dev/score/aip`, and the
same `scoreai` commands work in the QNX shell. The
[QNX runbook](https://github.com/DhairyaPatel-Devloper/score-aip-qnx/blob/main/docs/RUNBOOK_QNX.md) lists every result file
and what to look for in it.

## Build score-aip
Duration: 5:00

```sh
git clone https://github.com/DhairyaPatel-Devloper/score-aip-qnx.git
cd score-aip-qnx
make && make test
```

`make test` ends with `ALL TESTS PASSED`. You now have the service
(`build/linux/score-aip`), the client library (`build/linux/libscoreai.a`) and
the `scoreai` tool.

> **QNX:** `source ~/qnx800/qnxsdp-env.sh && make TARGET=qnx` builds the same
> programs with `qcc` into `build/qnx-x86_64/`.

## Make a signing key and trust it
Duration: 2:00

Models are signed with Ed25519. The service only runs packages signed by a key
in its trust directory.

```sh
mkdir -p /tmp/codelab/trust
python3 tools/aipkg.py keygen /tmp/codelab/keys/me
cp /tmp/codelab/keys/me.pub /tmp/codelab/trust/
cp models/trust/dev.pub /tmp/codelab/trust/vendor.pub     # signs the shipped planner
```

```
wrote /tmp/codelab/keys/me.key (keep it private) and /tmp/codelab/keys/me.pub
```

## Package your model
Duration: 3:00

You will package the perception classifier that ships with score-aip under a
new name, `my-perception`. It reads a 65-number scan (64 range beams and the
speed) and returns four scores: CLEAR, CAUTION, BRAKE and SENSOR_FAULT.

```sh
python3 tools/aipkg.py build --name my-perception --version 1.0.0 \
    --runtime "aip-native-mlp>=1.0.0" \
    --model models/src/perception-1.0.0/perception.aipw \
    --input "scan:float32:1,65" --output "scores:float32:1,4" \
    --rollback-min 1.0.0 --key /tmp/codelab/keys/me.key \
    --out /tmp/codelab/pkgs/my-perception-1.0.0
```

```
built /tmp/codelab/pkgs/my-perception-1.0.0: my-perception 1.0.0 (sha256:9f0efe7262e6...)
```

Look inside: `manifest.json` names the package, lists every file with its
SHA-256, the runtime it needs and the lowest version a rollback may return
to; `signatures/manifest.sig` signs the manifest's exact bytes;
`bom/ai-bom.spdx.json` is the AI bill of materials. [FORMATS.md](https://github.com/DhairyaPatel-Devloper/score-aip-qnx/blob/main/docs/FORMATS.md)
describes each field.

## Choose the criticality domain
Duration: 2:00

Whether a model is safety-critical is a decision for the vehicle integrator,
not for the model author, so it lives in the service's deployment
configuration, not in the package:

```sh
cp models/deploy.conf /tmp/codelab/deploy.conf
echo "my-perception      safety   max_sessions=8" >> /tmp/codelab/deploy.conf
```

A **safety** model runs inline, in the service thread that received the
request; on QNX that thread runs at the caller's priority. A **QM** model
(like the planner) runs on budgeted worker threads.

## Start the service and install the package
Duration: 3:00

```sh
export SCOREAI_SOCKET=/tmp/codelab/sock
build/linux/score-aip -L $SCOREAI_SOCKET -S /tmp/codelab/store \
    -K /tmp/codelab/trust -c /tmp/codelab/deploy.conf &
build/linux/scoreai pkg install /tmp/codelab/pkgs/my-perception-1.0.0
```

```
installed my-perception 1.0.0 (registered, verified, approved, active)
```

`install` runs the four S-CORE lifecycle steps: **register** copies the package
into the service's store, **verify** checks the signature and every hash,
**approve** marks the version last-known-good, and **activate** makes it the
version that `load` returns.

> **QNX:** the service is a resource manager:
> `score-aip -S /data/scoreai/store -K /data/scoreai/trust -c deploy.conf &`
> registers `/dev/score/aip`, and clients find it there.

## Call it from C with a 10 ms deadline
Duration: 5:00

[`docs/codelab/brake.c`](https://github.com/DhairyaPatel-Devloper/score-aip-qnx/blob/main/docs/codelab/brake.c) is a complete client. The heart of
it:

```c
scoreai_load(c, "my-perception", "^1.0.0", &s, &info, &pkg_err);   /* active verified 1.x */

scoreai_request_t rq = { .input = x, .input_size = sizeof(x),
                         .output = y, .output_capacity = sizeof(y),
                         .deadline_ns = scoreai_deadline_from_ms(10) };
rc = scoreai_invoke(c, s, &rq, &r);       /* SCOREAI_ETIMEOUT if 10 ms pass */
```

```sh
cc -Iinclude docs/codelab/brake.c build/linux/libscoreai.a -lpthread -lm -o brake
./brake my-perception 40 25      # obstacle at 40 m, 25 m/s (90 km/h)
./brake my-perception 70 25
./brake my-perception 0 25       # no obstacle
```

```
my-perception 1.0.0 (safety domain): BRAKE in 0.099 ms
my-perception 1.0.0 (safety domain): CAUTION in 0.060 ms
my-perception 1.0.0 (safety domain): CLEAR in 0.072 ms
```

> **QNX:** `qcc -Vgcc_ntox86_64 -Iinclude docs/codelab/brake.c
> build/qnx-x86_64/libscoreai.a -lm -o brake`. There, the deadline is armed
> with `TimerTimeout()`: if it expires while the service is working, the
> kernel sends the service an unblock pulse, the service stops the job, and
> your call still returns a clean `SCOREAI_ETIMEOUT`.

## Watch a deadline cut an LLM short
Duration: 4:00

The shipped planner is a small language model that writes driving advice.
Install it, ask for a plan, then ask again with less time:

```sh
build/linux/scoreai pkg install models/packages/planner-1.0.0
build/linux/scoreai plan "SCENE pedestrian 18m ego 42kmh wet"
build/linux/scoreai plan -d 15 "SCENE pedestrian 18m ego 42kmh wet"
build/linux/scoreai plan -d 5 "SCENE pedestrian 18m ego 42kmh wet"
```

```
planner 1.0.0 (aip-native-llm 1.0.0): success, 57 tokens, 20.35 ms in runtime (20.33 ms CPU, priority 0), 0.02 ms queued, 20.46 ms total
PLAN EMERGENCY BRAKE, sound horn, extra gap on wet road.
planner 1.0.0 (aip-native-llm 1.0.0): deadline reached, partial result, 36 tokens, 15.10 ms in runtime (15.10 ms CPU, priority 0), 0.02 ms queued, 15.21 ms total
PLAN EMERGENCY BRAKE, sound horn, ex ...
planner 1.0.0 (aip-native-llm 1.0.0): deadline reached, no result, 0 tokens, 5.09 ms in runtime (5.09 ms CPU, priority 0), 0.01 ms queued, 5.17 ms total
```

With 15 ms the model was stopped mid-sentence and returned what it had,
because the call allowed partial results. With 5 ms it had not finished
reading the prompt yet, so there was nothing to return. In both cases the
service stopped working on the request at the deadline: no CPU is spent on
answers nobody will read. The CPU figure comes from the worker thread's own
CPU clock, so it shows what the model cost even when it had to wait; here
nothing competed, so it matches the time in the runtime. `priority` is the
priority the worker ran at.

> **QNX:** the same line says `priority 10`: the planner ran on a
> `SCHED_SPORADIC` worker that still had budget. Ask for plans in a loop and
> you will see `priority 2` once its 20 ms per 100 ms is spent.

## Try to sneak in a modified model
Duration: 3:00

Copy your package, change one byte of the model, and try to install it as the
same version:

```sh
cp -r /tmp/codelab/pkgs/my-perception-1.0.0 /tmp/codelab/pkgs/evil
python3 -c "p='/tmp/codelab/pkgs/evil/model/perception.aipw'; b=bytearray(open(p,'rb').read()); b[200]^=0x40; open(p,'wb').write(b)"
build/linux/scoreai pkg install /tmp/codelab/pkgs/evil
```

```
register: IDENTITY_CONFLICT
```

A verified `my-perception 1.0.0` exists, so different bytes under that name and
version are refused. Give the copy a new version in its manifest and it gets
further, but verify refuses it: the signature covers the manifest's exact
bytes, so editing them breaks it (`verify: SIGNATURE_INVALID`). A modified
model with an unchanged manifest fails on its hash (`HASH_MISMATCH`). The
tests in `tests/test_pkg.c` go through every such case.

## Ship 1.1.0, then roll back
Duration: 4:00

```sh
python3 tools/aipkg.py build --name my-perception --version 1.1.0 \
    --runtime "aip-native-mlp>=1.0.0" \
    --model models/src/perception-1.0.0/perception.aipw \
    --input "scan:float32:1,65" --output "scores:float32:1,4" \
    --rollback-min 1.0.0 --key /tmp/codelab/keys/me.key \
    --out /tmp/codelab/pkgs/my-perception-1.1.0
build/linux/scoreai pkg install /tmp/codelab/pkgs/my-perception-1.1.0
./brake my-perception 40 25
build/linux/scoreai pkg rollback my-perception
./brake my-perception 40 25
```

```
installed my-perception 1.1.0 (registered, verified, approved, active)
my-perception 1.1.0 (safety domain): BRAKE in 0.077 ms
rolled back my-perception to 1.0.0
my-perception 1.0.0 (safety domain): BRAKE in 0.082 ms
```

Your client asked for `^1.0.0` both times and got whichever version was
active. Rollback goes to the newest *approved* earlier version, and never
below the `rollback.min_version` you signed into the manifest: a package can
forbid a downgrade to a version with a known flaw.

## Lock it down
Duration: 3:00

Each operation is a separate permission: `load`, `invoke`, `lifecycle`
(install and roll back) and `admin` (unsigned developer models). Start a
second service that lets only group 4242 run models, and call it as a user
without that group:

```sh
SECPOL_scoreai_invoke_GID=4242 build/linux/score-aip -L /tmp/codelab/sock2 \
    -S /tmp/codelab/store -K /tmp/codelab/trust -c /tmp/codelab/deploy.conf &
SCOREAI_SOCKET=/tmp/codelab/sock2 ./brake my-perception 40 25
SCOREAI_SOCKET=/tmp/codelab/sock2 build/linux/scoreai status | grep -i "access\|denied"
```

```
my-perception: denied by the access policy
Access:       group rules (SECPOL_scoreai_*_GID, like QNX secpol)
requests 0: ok 0, partial 0, timeout 0, cancelled 0, denied 1, errors 0
```

> **QNX:** these are real QNX security policy permissions. The service calls
> `secpol_check_permission()` with the identity the kernel attached to your
> message, so a client cannot pretend to be someone else. Without a loaded
> policy, QNX's libsecpol applies exactly the variables above
> (`SECPOL_scoreai_<perm>_GID`); with a policy, rules like
> `allow perception_t scoreai_t : scoreai invoke;` decide
> ([policy/scoreai.policy](https://github.com/DhairyaPatel-Devloper/score-aip-qnx/blob/main/policy/scoreai.policy)).

## Watch it run
Duration: 4:00

```sh
build/linux/scoreai models
```

```
MODEL          VERSION    RUNTIME                DOMAIN SESS     REQS PARTIAL TIMEOUT  CANCEL    P50 ms    P99 ms    MAX ms    CPU s  PRIO  FROM
my-perception  1.0.0      aip-native-mlp 1.0.0   safety    0        1       0       0       0     0.018     0.018     0.018     0.00     0     0
planner        1.0.0      aip-native-llm 1.0.0   qm        0        3       1       1       0    15.119    15.119    20.364     0.04     0     0
```

`CPU s` is the CPU time each model's runtime has used. `PRIO` is the priority
the model's last request ran at inside the service and `FROM` the priority
of the client that sent it. Here `brake` ran at 0, an ordinary Linux thread,
and so did the service.

For the full picture, run the drive scenario: a simulated car whose brakes
are driven by the perception model 50 times a second while the LLM gives
advice, assistant clients load it, and forged packages, an upgrade, a
rollback and a sensor fault arrive on a timeline:

```sh
scripts/linux_demo.sh web           # then open http://localhost:8080
```

> **QNX:** run `brake` at a real-time priority, `on -p 30 ./brake
> my-perception 40 25`, then `cat /dev/score/status`: the `my-perception` row
> says `PRIO 30` and `FROM 30`. The service's thread took your client's
> priority when it received the message, and the service read it back from
> `sched_curpriority` while running your model. That is message-driven
> priority inheritance, and it is why a safety model never waits behind the
> LLM. `scripts/qnx_run.sh live` serves the same dashboard from QNX in QEMU,
> and `pidin -p score-aip` shows the planner's worker under
> `SCHED_SPORADIC`: priority 10 until its 20 ms per 100 ms budget is spent,
> then priority 2, whatever the LLM is asked to do.

## Crash the service
Duration: 3:00

A crash of the AI service must not take the safety function with it.
Restart the service under its supervisor (`-W`), install the shipped
perception model, and let `demo_restart` kill the service with SIGKILL while
it calls the model 200 times a second:

```sh
kill %1                         # the service you started earlier
build/linux/score-aip -W -L $SCOREAI_SOCKET -S /tmp/codelab/store \
    -K /tmp/codelab/trust -c /tmp/codelab/deploy.conf &
build/linux/scoreai pkg install models/packages/perception-1.0.0
build/linux/demo_restart
```

```
perception 1.0.0 answering from service pid 4888: 40/40 ok
killed the service with SIGKILL
back after 5.9 ms: 1 call failed fast with "service unavailable (restarting?); the next call reconnects", 0 timed out, 0 other errors (0 answered by the old service before it died)
new service pid 4898, restarts 1, this connection reconnected 1 time
...
demo_restart: PASS (0 failed checks)
```

The supervisor started a new service at once. The client library saw the
dead connection and returned `SCOREAI_EUNAVAIL` immediately, so a safety
loop can apply its fail-safe on that very tick instead of waiting. On the
next call it reopened the service and loaded the session again from the
verified store; the session handle the program held stayed valid.

> **QNX:** when a resource manager dies, the kernel removes its pathname
> and fails its clients' pending messages with `ESRCH` at once, so nothing
> waits for a timeout. In the QNX shell, `scoreai crash` does the same kill
> by hand while the drive demo runs, and the dashboard reports how fast the
> service was back.

## Ask the black box what happened
Duration: 3:00

The new service knows why the old one is gone. While it ran, the old
service wrote every request it started and finished into a small ring in
shared memory, and shared memory outlives a process. The new service found
the ring at start-up, saw that its writer had died without shutting down,
and wrote a report:

```sh
build/linux/scoreai status | grep "Last crash"
build/linux/scoreai blackbox | head -4
cat /tmp/scoreai-postmortem-4305.txt     # use the old pid from the last step
```

```
Last crash:   pid 4305 (v0.3.0) died after 3.3 s, killed by signal 9; in flight: planner for pid 4314; last event 15.3 ms before this start
black box /scoreai-bb_tmp_codelab_sock: score-aip 0.3.0, pid 4321, running
        ms  EVENT   MODEL             PID      SESSION  DOMAIN  DETAIL
  -158.007  start   perception        4314     1        safety  prio 0
...
score-aip black box of pid 4305 (v0.3.0), up 3.284 s, killed by signal 9
...
  -18.976 ms  start   planner           pid 4314     session 2     qm  prio 0
   -0.096 ms  end     planner           pid 4314     session 2     qm  ok  18877 us
   -0.000 ms  start   planner           pid 4314     session 2     qm  prio 0
```

`demo_restart` kept planner requests running on a second connection, and the
report names the one that was cut off: a `start` with no `end`. "Killed by
signal 9" comes from the supervisor, which saw the exit status and passed it
to the new service. `scoreai blackbox` reads the ring of the service running
now; after a crash, and before anything restarts the service, it shows the
dead one's.

> **QNX:** the ring lives in `/dev/shmem/scoreai-bb_dev_score_aip`. Request
> threads write it without a lock (one atomic add, then the entry's sequence
> number last), so the safety path does not wait for the recorder. On QEMU
> the `start` lines of perception say `prio 30`: the priority it ran at.

## Keep the infotainment app out of the safety lane
Duration: 4:00

Being allowed to load models is not enough to open a safety model. A safety
model runs inline at its caller's priority and has a fixed number of
sessions, so an app that opened it could take those sessions or hold the
model while the brake loop waits. Start a third service where only group
4242 may open safety models, and try both kinds as a user outside that
group:

```sh
SECPOL_scoreai_safety_GID=4242 build/linux/score-aip -L /tmp/codelab/sock3 \
    -S /tmp/codelab/store -K /tmp/codelab/trust -c /tmp/codelab/deploy.conf &
SCOREAI_SOCKET=/tmp/codelab/sock3 build/linux/scoreai perceive 25 20
SCOREAI_SOCKET=/tmp/codelab/sock3 build/linux/scoreai plan "SCENE pedestrian 18m ego 42kmh wet"
SCOREAI_SOCKET=/tmp/codelab/sock3 build/linux/scoreai status | grep -i "safety\|denied"
```

```
scoreai: load perception: denied by the access policy
planner 1.0.0 (aip-native-llm 1.0.0): success, 57 tokens, 19.43 ms in runtime (19.21 ms CPU, priority 0), 0.01 ms queued, 19.56 ms total
PLAN EMERGENCY BRAKE, sound horn, extra gap on wet road.
Safety lane:  group 4242 only (SECPOL_scoreai_safety_GID)
requests 1: ok 1, partial 0, timeout 0, cancelled 0, denied 1, errors 0
```

The same client may use the LLM but not the brake model.

> **QNX:** the check is not a group but an ability the service creates at
> start-up, `scoreai/safety` (`procmgr_ability_create()`). For every safety
> load it asks the kernel whether the sending process holds it
> (`ConnectClientInfoAble()`). Root holds it by default; a security policy
> grants it to the safety clients' type (`ability scoreai/safety;` and
> `allow perception_t self : ability { nonroot scoreai/safety };` in
> [policy/scoreai.policy](https://github.com/DhairyaPatel-Devloper/score-aip-qnx/blob/main/policy/scoreai.policy)). `demo_safety_gate`
> shows it on QNX: a child process drops the ability and locks it, is
> refused perception, still gets the planner, and cannot take the ability
> back. Once running, the service also drops 30 abilities of its own (spawn,
> fork, physical memory, I/O, interrupts...) and locks them; `scoreai status`
> shows `Lockdown: 30 abilities denied and locked after start-up`.

## Recap and Next Steps
Duration: 1:00

You signed a model and installed it through the S-CORE lifecycle, called it
from C with a deadline the kernel enforces on QNX, saw an LLM stopped at its
deadline with a partial answer, watched modified packages being refused,
upgraded and rolled back, restricted who may run models, read what each
model costs and the priority it ran at, crashed the service without losing
the session, read its black box, and closed the safety lane to an app that
may still use the LLM.

**Next:** read [ARCHITECTURE.md](https://github.com/DhairyaPatel-Devloper/score-aip-qnx/blob/main/docs/ARCHITECTURE.md) for how deferred replies and
unblock pulses fit together, and train your own perception model with
`tools/train/train_perception.py` (needs PyTorch).

Clean up: stop the services you started (`jobs`, then `kill %N` for each),
then `rm -rf /tmp/codelab brake /tmp/scoreai-postmortem-*.txt` and
`rm -f /dev/shm/scoreai-bb_tmp_codelab_sock*` (the black boxes).
