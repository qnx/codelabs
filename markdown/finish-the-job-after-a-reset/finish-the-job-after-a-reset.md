id: finish-the-job-after-a-reset
title: Make a QNX 8.0 service finish its job after a warm reset
summary: Start a service from the boot image, journal its progress to a raw disk, and prove on QEMU that it resumes after a reset, survives a torn write and is restarted when it hangs.
categories: Resilience, Automotive
tags: intermediate
platforms: QEMU
published: 2026-12-14
featured: false
status: published
authors: 0xkinno
feedback_link: https://github.com/qnx/codelabs/issues


# Make a QNX 8.0 service finish its job after a warm reset

## Welcome
Duration: 3:00

A power dip or a crash can reset an electronic control unit while it is half way through something that matters: an
emergency call, a firmware update, an unlock command. When it comes back, the software has to answer one question
honestly: what had I already done?

In this codelab you build a small QNX 8.0 service that can answer it. The job is counting to 120, so that every
mistake is visible: a number printed twice, a number skipped, or a count that starts again at 1.

```text
   boot image (IFS)                                   separate raw disk
  +-------------------------------+                  +----------+----------+
  |  slm  ->  ham                 |                  |  slot 0  |  slot 1  |
  |   |        | heartbeat        |   commit, fsync  | seq, crc | seq, crc |
  |   +---->  count  ------------------------------> +----------+----------+
  |               read back after a reset  <------------------------+
  +-------------------------------+
```

### What you'll learn

* how to start a service from the boot image, before the rest of the system is up
* how to keep a two-slot journal on a raw disk that a torn write cannot destroy
* how to use the High Availability Manager to replace a process that has stopped responding
* how a security policy refuses the same program, run as root, when it has the wrong type
* how to test all of it on an emulator, by breaking it on purpose

### What you'll need

* a QNX SDP 8.0 installation (the free non-commercial licence works) with the High Availability and Security Policy
  packages
* QEMU on your computer
* about an hour

All the source is in the `src` folder next to this file.

## Count to 120
Duration: 5:00

Start with a service that remembers nothing, `count_v1.c`. Set up the SDP environment, then compile it:

```bash
qcc -Vgcc_ntox86_64 -Wall -D_QNX_SOURCE count_v1.c -o count_v1
```

It prints `count: 1`, `count: 2` and so on, twice a second. If the machine resets at 60, it starts again at 1.
The rest of this codelab is about that.

<aside class="positive">
<strong>Check your work.</strong> You have a <code>count_v1</code> binary for x86_64. It does not run on your computer; it runs on the guest.
</aside>

## Put it in the boot image
Duration: 10:00

The service should start as early as possible and should not depend on the system disk. Put it in the image file
system (IFS) and let its own instance of the System Launch and Monitor (SLM) service start it.

Make a project folder and copy the files in:

```bash
mkdir -p counter/bin counter/local/snippets
cp src/snippets/ifs_files.custom src/snippets/ifs_start.custom counter/local/snippets/
cp src/slm-count.xml counter/
qcc -Vgcc_ntox86_64 -Wall -D_QNX_SOURCE -DWITH_HAM \ -o counter/bin/count -lham
    src/count.c -o counter/bin/count -lham
```

`ifs_files.custom` adds the programs and the launch file to the boot image:

```text
count=bin/count
ham=${QNX_TARGET}/x86_64/usr/sbin/ham
slm=${QNX_TARGET}/x86_64/usr/sbin/slm
libham.so.2=${QNX_TARGET}/x86_64/usr/lib/libham.so.2
libexpat.so.2=${QNX_TARGET}/x86_64/usr/lib/libexpat.so.2
slm-count.xml=slm-count.xml
```

`ifs_start.custom` starts the launcher from the boot script:

```text
/proc/boot/slm -R 120/min /proc/boot/slm-count.xml &
```

And `slm-count.xml` says what to run, in what order, and that the service is restarted if it dies:

```xml
<SLM:system>
  <SLM:component name="ham">
    <SLM:command>/proc/boot/ham</SLM:command>
    <SLM:waitfor wait="pathname">/proc/ham</SLM:waitfor>
  </SLM:component>
  <SLM:component name="count">
    <SLM:depend>ham</SLM:depend>
    <SLM:command>/proc/boot/count</SLM:command>
    <SLM:args>-w</SLM:args>
    <SLM:repair backoff="1">restart</SLM:repair>
  </SLM:component>
</SLM:system>
```

Build the image, and make an empty second disk for the journal:

```bash
cd counter
mkqnximage --noprompt --type=qemu --arch=x86_64 --graphics=no --build
qemu-img create -f raw journal.img 1M
```

<aside class="positive">
<strong>Check your work.</strong> The build ends with <code>output/ifs.bin</code> and you have a 1 MB <code>journal.img</code> beside it.
</aside>

## Keep a journal that survives a torn write
Duration: 10:00

The journal is two disk sectors. Every commit goes to the slot that does **not** hold the newest record, carries a
sequence number and ends with a checksum. Power can fail at any byte of a write and the other slot is untouched.
From `journal.h`:

```c
struct record {
    uint32_t magic;
    uint32_t version;
    uint64_t seq;   /* which write is newer */
    uint32_t count; /* the job's progress */
    uint32_t crc;   /* over everything above */
};
```

```c
if (r.magic != MAGIC || r.crc != crc32_of(&r, offsetof(struct record, crc))) {
    continue; /* empty, or torn: believe the other slot */
}
if (found == -1 || (int64_t)(r.seq - out->seq) > 0) {
    *out = r;
    found = slot;
}
```

Two rules make it work. Write with `pwrite` then `fsync`, so the record is on the disk and not in a cache. And
write **before** you act: `count` prints a number only after the journal holds it.

The disk driver starts after our service, so `count.c` waits for `/dev/hd1` instead of failing.

<aside class="positive">
<strong>Check your work.</strong> You can say why there are two slots, and why the record is written before the number is printed.
</aside>

## Reset it in the middle
Duration: 5:00

Run the image. `-serial mon:stdio` puts the guest console and the QEMU monitor in one terminal.

```bash
qemu-system-x86_64 -accel tcg -cpu max -machine pc -smp 4 -m 2G \
  -drive file=output/disk-qemu.vmdk,if=ide,index=0,snapshot=on \
  -drive file=journal.img,if=ide,index=1,format=raw,cache=writethrough \
  -netdev user,id=net0 -device virtio-net-pci,netdev=net0 \
  -object rng-builtin,id=rng0 -device virtio-rng-pci,rng=rng0 \
  -kernel output/ifs.bin -display none -serial mon:stdio
```

When it is counting, press `Ctrl-a` then `c` to reach the monitor, type `system_reset`, and press `Ctrl-a` then `c`
again. Recorded on the guest:

```text
count: journal is empty, starting
count: 1
...
count: 8
                                  <- system_reset
count: resumed after 8 (record 8)
count: 9
count: 10
```

<aside class="positive">
<strong>Check your work.</strong> After the reset the first line is <code>resumed after N</code> and the next number is N+1. If you see <code>starting</code>, the journal disk is not attached.
</aside>

## Cut a write short
Duration: 8:00

A reset in the middle of a write is rare enough that you will not hit it by hand, so the service can imitate one:
`count -c N` writes only the first 16 bytes of the record for step N, then stops.

At the guest shell, stop the launcher and the running counter, then start one by hand. Use an N a few steps ahead
of where the count is:

```text
# slay -f slm
# slay -f count
# count -c 27 &
count: 23
count: 24
count: 25
count: 26
count: cut the write for 27 after 16 bytes, stopped here
```

The slot for 27 now has a new sequence number over an old checksum. Reset the machine from the monitor:

```text
count: resumed after 26 (record 26)
count: 27
```

The torn slot failed its checksum, so the service believed the other one. Nothing was skipped.

<aside class="positive">
<strong>Check your work.</strong> No number is skipped and none repeats across the reset.
</aside>

## Replace it when it hangs
Duration: 8:00

A crashed process is restarted by the launcher. A process that is stuck is still there, so someone has to notice.
With `-w`, `count` sends a heartbeat to the High Availability Manager and asks it to kill the process if the
heartbeat stops:

```c
ham_entity_t *self = ham_attach_self("count", HAMHBEATMIN, 2, 3, 0);
ham_condition_t *hung =
    self ? ham_condition(self, CONDHBEATMISSEDHIGH, "hung", 0) : NULL;
ham_action_notify_signal(hung, "kill", ND_LOCAL_NODE, getpid(), SIGKILL, 0, 0, 0);
/* ... then, in the loop */
ham_heartbeat();
```

Stop the process to imitate a hang:

```text
# slay -f -s STOP count
slm: Component 'count' (pid 20486) terminated by uncaught signal 9
count: resumed after 45 (record 45)
count: 46
```

HAM missed the heartbeat and killed it, SLM saw it die and started a new one, and the journal told the new one
where to carry on.

<aside class="positive">
<strong>Check your work.</strong> The console shows the launcher reporting signal 9 and a new <code>count</code> resuming.
</aside>

## Let only this service touch the journal
Duration: 12:00

So far anything running as root can open `/dev/hd1` and overwrite the record. File permissions cannot stop root. A
QNX security policy can: each process gets a *type*, and a type may only do what a rule allows.

The `src/policy` folder holds three files. Two give the programs their types: `slm-count.xml` adds
`<SLM:type>count_t</SLM:type>` to the service (and `ham_t` to the watchdog), and `ifs_start.custom` starts the
launcher as `slm_t`:

```bash
cp src/policy/slm-count.xml counter/
cp src/policy/ifs_start.custom counter/local/snippets/
cp src/policy/count.secpol counter/
cd counter
mkqnximage --noprompt --force --type=qemu --arch=x86_64 --graphics=no \
    --secpol=secure --policy=$(pwd)/count.secpol --build
```

The third, `count.secpol`, was recorded rather than written by hand. Building with `--secpol=open` runs
`secpolgenerate`, which watches what every type does and offers the rules at `/dev/secpolgenerate/policy`. The one
rule block that matters here is what it saw our service need, and nothing more:

```text
allow count_t self:ability {
    prot_exec
    priority:0-253
    map_fixed
    channel_connect:ham_t,devb_t
};
```

`devb_t` is the disk driver. A recorder only knows what happened while it watched, so two things are added by hand
at the end of the file: a second type, `intruder_t`, that may load and print and nothing else, and permission for
the watchdog to end a hung service (no hang happened during the recording).

Run the image as before. Then, at the guest shell, which is root, start the very same program as the other type:

```text
# on -T intruder_t /proc/boot/count
count: no journal disk: Operation not permitted
```

The program waits for the disk as it always does, and gives up after a minute: it is never allowed to open a
channel to the driver. Meanwhile the real service is unaffected, and a hang is still repaired:

```text
# slay -f -s STOP count
slm: Component 'count' (pid 40966) terminated by uncaught signal 9
count: resumed after 32 (record 32)
```

<aside class="positive">
<strong>Check your work.</strong> Same binary, same user, same machine: only the type differs, and only one of them
can write the journal.
</aside>

## Optional: choose the instant
Duration: 8:00

Resetting by hand lands somewhere at random. To test one particular moment, ask the kernel what the process is
doing, stop it there, and reset while it is held. `hold.c` does that through `/proc/<pid>/as`: it reads the first
thread's state with `DCMD_PROC_TIDSTATUS`, stops the process with `DCMD_PROC_STOP`, and prints what it saw.

Use the image without the policy. Compile the tool, add `hold=bin/hold` to `ifs_files.custom`, build again, and at
the guest shell:

```text
# hold hold count > /dev/shmem/hold.txt &
# cat /dev/shmem/hold.txt
hold: count thread 1 held in STATE_NANOSLEEP, asleep between two steps
hold: holding
                                  <- system_reset
count: resumed after 23 (record 23)
count: 24
```

The output now says where the fault landed, so a test can insist on the instant it meant to test. The
[Bystander](https://github.com/0xkinno/bystander) emergency call uses the same technique to strike while its call is
sent and not yet answered.

## If something goes wrong
Duration: 2:00

| What you see | Likely cause | What to do |
|---|---|---|
| `count: journal is empty, starting` after every reset | the second disk is not attached, or QEMU cached the write | keep `index=1` and `cache=writethrough` on the `-drive` line |
| nothing from `count` at all | it is still waiting for `/dev/hd1` | wait for the disk driver, then check the `-drive` line |
| `ham_attach_self` fails | the heartbeat period is below the minimum, or `ham` is not running | use `HAMHBEATMIN`, and start `count` after `/proc/ham` exists |
| the hung process stays hung | the process was started without `-w` | start it through the launcher, which passes `-w` |
| the image build cannot find `ham` | the High Availability package is not installed | add it in the QNX Software Center and build again |

## Where to go next
Duration: 2:00

* The boot image is what lets the job continue when the system disk or the rest of the system does not come back.
  Try moving `count` to `/system`, then stop the system disk from mounting.
* Give each service its own user as well as its own type, and drop root after start-up with `setuid` and
  `procmgr_ability`.
* [Bystander](https://github.com/0xkinno/bystander) applies this pattern to the emergency call a crashed car
  places, and counts what happens under each fault.

Everything shown here is pass or fail behaviour. No timing is measured.
