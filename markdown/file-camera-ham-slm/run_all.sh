#!/bin/bash
# Runs every step of the codelab in order on a brand-new QSTI overlay, writes one log per step
# into $OUT, then checks them with check_outputs.py. Exit status = number of failed checks.
#   QSTI=/path/to/qemu/output ./run_all.sh
# Optional: OUT (default ./my-run), CLIP (any video; default: the GMDCSA24 clip, downloaded and
# checked), QNX_SDP (default ~/qnx800), VM_DIR, VM_PORT, VM_MEM, VM_KEY (see qsti-vm.sh).
set -u
cd "$(dirname "$0")"
: "${QSTI:?set QSTI to the qemu/output directory of the unpacked QSTI}"
export QSTI VM_DIR=${VM_DIR:-$PWD/vm} VM_PORT=${VM_PORT:-2240} VM_MEM=${VM_MEM:-1G}
export VM_KEY=${VM_KEY:-$VM_DIR/qsti_key}
O=${OUT:-$PWD/my-run}; W=$PWD/work; mkdir -p "$O" "$W"
. "${QNX_SDP:-$HOME/qnx800}/qnxsdp-env.sh" >/dev/null
show() { echo "\$ $*"; }
V=./qsti-vm.sh
{ show './qsti-vm.sh boot'; $V boot
  show './qsti-vm.sh key'; $V key
  show "./qsti-vm.sh ssh 'uname -a; id; waitfor /dev/sensor/camera2 60; ls /dev/sensor; ls /proc/ham'"
  $V ssh 'uname -a; id; waitfor /dev/sensor/camera2 60; ls /dev/sensor; ls /proc/ham'; } 2>&1 | tee "$O/01-boot.txt"
{ if [ -z "${CLIP:-}" ]; then
    CLIP=$W/bed-source.mp4
    show 'curl -fsSL -o work/bed-source.mp4 "$GMDCSA24/Subject%203/ADL/03.mp4"'
    curl -fsSL -o "$CLIP" "https://raw.githubusercontent.com/ekramalam/GMDCSA24-A-Dataset-for-Human-Fall-Detection-in-Videos/5abac7693229900cf80f722e878fbb119211fc1c/Subject%203/ADL/03.mp4"
    echo "f587753621be201cf3a4f00521d99e7869471de47df3d73ec2270efb4bdd0d76  $CLIP" | sha256sum -c --quiet - && echo "(clip checksum OK)"
  fi
  show './make_mov.sh work/bed-source.mp4 work/bed.mov'; ./make_mov.sh "$CLIP" "$W/bed.mov"
  show 'ffmpeg -v error -i work/bed.mov -frames:v 1 -c:v copy -f rawvideo -y work/frame0.raw'
  ffmpeg -v error -i "$W/bed.mov" -frames:v 1 -c:v copy -f rawvideo -y "$W/frame0.raw"
  show 'od -An -tu1 -N4 work/frame0.raw'; od -An -tu1 -N4 "$W/frame0.raw"; } 2>&1 | tee "$O/02-clip.txt"
{ show './get_camapi.sh work/sysroot'; ./get_camapi.sh "$W/sysroot" >/dev/null && echo "(camapi headers and library fetched)"
  S=$W/sysroot
  show 'qcc -Vgcc_ntox86_64 -O2 -Wall -Wextra -Iwork/sysroot/usr/include -o work/camwatch camwatch.c -Lwork/sysroot/usr/lib -lcamapi -Bstatic -lham -Bdynamic'
  qcc -Vgcc_ntox86_64 -O2 -Wall -Wextra -I"$S/usr/include" -o "$W/camwatch" camwatch.c -L"$S/usr/lib" -lcamapi -Bstatic -lham -Bdynamic && echo "(no warnings)"
  show 'ntox86_64-readelf -d work/camwatch | grep NEEDED'; ntox86_64-readelf -d "$W/camwatch" | grep NEEDED; } 2>&1 | tee "$O/03-build.txt"
{ show './qsti-vm.sh put work/camwatch work/bed.mov $QNX_TARGET/x86_64/usr/sbin/ham sensor_codelab.conf camwatch.slm.xml'
  $V put "$W/camwatch" "$W/bed.mov" "$QNX_TARGET/x86_64/usr/sbin/ham" sensor_codelab.conf camwatch.slm.xml && echo "(copied to ~qnxuser)"
  show './qsti-vm.sh root < guest/4-install.sh'; $V root < guest/4-install.sh; } 2>&1 | tee "$O/04-install.txt"
{ show './qsti-vm.sh root < guest/5-sensor.sh'; $V root < guest/5-sensor.sh; } 2>&1 | tee "$O/05-sensor.txt"
{ C='/data/codelab/camwatch 2 & sleep 3; kill $!'; show "./qsti-vm.sh ssh '$C'"; $V ssh "$C"; } 2>&1 | tee "$O/06-first-frames.txt"
{ show './qsti-vm.sh root < guest/7-ham-slm.sh'; timeout 60 $V root < guest/7-ham-slm.sh; } 2>&1 | tee "$O/07-ham-slm.txt"
sleep 3
{ show './qsti-vm.sh root < guest/8-stall-reader.sh'; timeout 60 $V root < guest/8-stall-reader.sh; } 2>&1 | tee "$O/08-stall-reader.txt"
sleep 2
{ show './qsti-vm.sh root < guest/9-quiet-camera.sh'; timeout 60 $V root < guest/9-quiet-camera.sh; } 2>&1 | tee "$O/09-quiet-camera.txt"
{ show './qsti-vm.sh root < guest/10-kill-priority.sh'; timeout 120 $V root < guest/10-kill-priority.sh; } 2>&1 | tee "$O/10-kill-priority.txt"
{ show './qsti-vm.sh root < guest/11-stop.sh'; timeout 60 $V root < guest/11-stop.sh
  show './qsti-vm.sh stop'; $V stop; } 2>&1 | tee "$O/11-stop.txt"
python3 -I check_outputs.py "$O" | tee "$O/checks.txt"
exit "${PIPESTATUS[0]}"
