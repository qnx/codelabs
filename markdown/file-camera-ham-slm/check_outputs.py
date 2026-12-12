#!/usr/bin/env python3
"""Check a run of this codelab against what each page says you should see.

    python3 check_outputs.py [OUTPUT_DIR]

OUTPUT_DIR holds the eleven step logs that run_all.sh writes (default: expected-output).
Every check prints PASS or FAIL with the line it was decided on; the exit status is the number
of failures (0 = the run matches the codelab).
"""
import re
import sys
from datetime import datetime
from pathlib import Path

out = Path(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).parent / "expected-output")
results = []


def read(name):
    p = out / name
    return p.read_text(errors="replace") if p.exists() else ""


def check(step, what, ok, evidence=""):
    results.append(ok)
    print(f"{'PASS' if ok else 'FAIL'}  step {step:>2}  {what}" + (f"  [{evidence}]" if evidence else ""))


def t(stamp):
    return datetime.strptime(stamp, "%H:%M:%S.%f")


FRAME = re.compile(r"^(\d\d:\d\d:\d\d\.\d+) camwatch\[(\d+)\] frame (\d+) (\d+)x(\d+) ts=(\d+) us px0 B,G,R,A = ([\d,]+)", re.M)

# 1. clean boot
s = read("01-boot.txt")
check(1, "guest is QNX 8.0.0 x86_64", bool(re.search(r"^QNX \S+ 8\.0\.0 .* x86_64$", s, re.M)))
check(1, "login is qnxuser (uid 1000) in the sensor group 521", "uid=1000(qnxuser)" in s and "521(sensor)" in s)
check(1, "the image has camera units under /dev/sensor", "camera2" in s)
check(1, "HAM is not running yet", "/proc/ham: No such file or directory" in s)

# 2. clip
s = read("02-clip.txt")
check(2, "clip is raw video tagged 'raw ', 640x360", "codec_tag_string=raw |width=640|height=360" in s)
m = re.search(r"^\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s*$", s, re.M)
host_px = ",".join(m.groups()) if m else None
check(2, "host read the first pixel of frame 0", host_px is not None, host_px or "")

# 3. build
s = read("03-build.txt")
check(3, "qcc built camwatch with -Wall -Wextra and no warnings", "(no warnings)" in s)
needed = re.findall(r"Shared library: \[([^\]]+)\]", s)
check(3, "only libcamapi, libc, libgcc_s are needed (libham static)",
      sorted(needed) == ["libc.so.6", "libcamapi.so.1", "libgcc_s.so.1"], " ".join(needed))

# 4. install
s = read("04-install.txt")
check(4, "clip installed in /data/share/sensor, owned by the sensor user",
      bool(re.search(r"^-rw-r--r--\s+1 521 sensor\s+\d+ .* codelab-bed\.mov$", s, re.M)))
check(4, "camwatch, ham and both configs are in /data/codelab",
      all(n in s for n in ("camwatch\n", "ham\n", "camwatch.slm.xml", "sensor_codelab.conf")))

# 5. sensor service
s = read("05-sensor.txt")
check(5, "one sensor service runs with the codelab config",
      len(re.findall(r"^\s*\d+ sensor .*-c /data/codelab/sensor_codelab\.conf", s, re.M)) == 1)
check(5, "camera2 is readable by the sensor group", bool(re.search(r"^-rw-rw----\s+1 521 sensor .* camera2$", s, re.M)))

# 6. first frames
s = read("06-first-frames.txt")
fr = FRAME.findall(s)
check(6, "reader says HAM is absent and carries on", "ham_attach_self: No such file or directory" in s and len(fr) >= 3)
check(6, "frame 0's first pixel on the guest equals the host's", bool(fr) and fr[0][2] == "0" and fr[0][6] == host_px,
      fr[0][6] if fr else "no frames")
steps = [(int(b[2]) - int(a[2]), int(b[5]) - int(a[5])) for a, b in zip(fr, fr[1:])]
check(6, "camera timestamps step 1,000,000 us per 15 frames (15 fps)",
      bool(steps) and all(df == 15 and dt == 1_000_000 for df, dt in steps), f"{len(steps)} intervals")

# 7. HAM + SLM
s = read("07-ham-slm.txt")
prios = re.findall(r"^\s*\d+\s+\d+ ham\s+(\d+)\w", s, re.M)
check(7, "HAM is up", "/proc/ham is up" in s)
check(7, "HAM started without the priority ability: no thread above 63",
      bool(prios) and max(map(int, prios)) <= 63, "prios " + ",".join(prios))
check(7, "SLM runs camwatch and it registered with HAM", "HAM entities: camwatch-hb" in s and "SIGKILL after 2 missed" in s)
fr7 = FRAME.findall(s)
check(7, "the SLM-started reader gets frames from unit 2", len(fr7) >= 1 and fr7[0][6] == host_px)

# 8. stalled reader -> HAM kill -> SLM restart
s = read("08-stall-reader.txt")
m_old = re.search(r"reader is pid (\d+); SIGSTOP", s)
m_kill = re.search(r"(\d\d:\d\d:\d\d\.\d+)\s+slm\.\d+.*Component 'camwatch' \(pid (\d+)\) terminated by uncaught signal 9", s)
check(8, "SLM saw the stopped reader die of SIGKILL (HAM's action)",
      bool(m_old and m_kill and m_kill.group(2) == m_old.group(1)), m_kill.group(1) if m_kill else "")
fr8 = [f for f in FRAME.findall(s) if m_old and f[1] != m_old.group(1)]
check(8, "a new reader (different pid) is reading the same camera", bool(fr8) and fr8[0][2] == "0" and fr8[0][6] == host_px)
if m_kill and fr8:
    ms = (t(fr8[0][0]) - t(m_kill.group(1))).total_seconds() * 1000
    check(8, "new reader's first frame within 500 ms of the kill", 0 <= ms <= 500, f"{ms:.0f} ms")
else:
    check(8, "new reader's first frame within 500 ms of the kill", False)

# 9. quiet camera: the reader reports it, HAM leaves it alone
s = read("09-quiet-camera.txt")
m = re.search(r"reader is pid (\d+); sensor service SIGSTOP", s)
pid = m.group(1) if m else None
quiet = re.findall(rf"camwatch\[{pid}\] no frame within 1000 ms", s) if pid else []
check(9, "the reader reported the quiet camera once a second", len(quiet) >= 2, f"{len(quiet)} lines")
check(9, "the same reader is still running (HAM did not kill a healthy reader)",
      bool(pid) and bool(re.search(rf"^{pid} camwatch ", s, re.M)))
check(9, "frames resume in the same reader after SIGCONT",
      bool(pid) and any(f[1] == pid for f in FRAME.findall(s)))

# 10. kill priority finding
s = read("10-kill-priority.txt")
k = {int(p): int(n) for p, n in re.findall(r"SIGKILL sent at priority (\d+): the next reader printed (\d+) frame lines", s)}
check(10, "after a SIGKILL from priority 10 the next reader gets frames", k.get(10, 0) > 0, str(k.get(10)))
check(10, "after a SIGKILL from priority 63 the next reader gets frames", k.get(63, 0) > 0, str(k.get(63)))
check(10, "after a SIGKILL from priority 253 the next reader gets none", 253 in k and k[253] == 0, str(k.get(253)))
check(10, "the camera service logs why", "Failed to define video decode buffers" in s)

# 11. clean up
s = read("11-stop.txt")
check(11, "no camwatch left running and the VM is stopped",
      "(VM stopped)" in s and not re.search(r"^\s*\d+ camwatch ", s, re.M))

fails = results.count(False)
print(f"\n{len(results) - fails} of {len(results)} checks passed ({out})")
sys.exit(fails)
