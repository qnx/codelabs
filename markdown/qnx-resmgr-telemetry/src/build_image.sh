#!/bin/bash
# Build a bootable QNX 8.0 x86_64 QEMU image that contains the telemetry demo.
#   ./build_image.sh          build image only
#   ./build_image.sh runbg    build, then boot headless (serial log: $VM/output/qemu.out)
#   ./build_image.sh run      build, then boot in the foreground
# ssh -p 2222 root@localhost   reaches the QNX shell (override the port with TM_SSH_PORT).
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
VM="${TM_VM:-$HOME/telemetry-vm}"
SDP="${QNX_SDP:-$HOME/qnx800}"
source "$SDP/qnxsdp-env.sh" >/dev/null

"$HERE/build.sh"
[ -f "$HOME/.ssh/id_ed25519.pub" ] || ssh-keygen -q -t ed25519 -N '' -f "$HOME/.ssh/id_ed25519"
mkdir -p "$VM/local/snippets"; cd "$VM"

# Files copied onto the system partition (/system) of the image.
cat > local/snippets/system_files.custom <<EOT
[perms=755] opt/telemetry/telemetry-producer=$HERE/build/telemetry-producer
[perms=755] opt/telemetry/telemetry-rm=$HERE/build/telemetry-rm
EOT

# Nested KVM (WSL2): QNX mis-calibrates the TSC, so pass the real frequency to startup-x86.
rm -f local/snippets/definitions.custom
if [ "${TM_KVM:-1}" = 1 ] && [ -w /dev/kvm ]; then
  MHZ=$(dmesg 2>/dev/null | sed -n 's/.*tsc: Detected \([0-9.]*\) MHz.*/\1/p' | head -1)
  [ -n "$MHZ" ] || MHZ=$(awk -F: '/cpu MHz/{gsub(/ /,"",$2); print $2; exit}' /proc/cpuinfo)
  HZ=$(awk -v m="$MHZ" 'BEGIN{printf "%d", m*1000000}')
  echo "== KVM: cycle-counter frequency $HZ Hz"
  printf '#undef __EXTRA_STARTUP_OPTIONS__\n#define __EXTRA_STARTUP_OPTIONS__ -f %s,%s\n' "$HZ" "$HZ" > local/snippets/definitions.custom
fi

# Executed at the end of boot: producer first (it creates the shared memory), then the RM.
cat > local/snippets/post_start.custom <<'EOT'
echo "Starting telemetry"
/system/opt/telemetry/telemetry-producer >/tmp/producer.log 2>&1 &
sleep 1
/system/opt/telemetry/telemetry-rm >/tmp/rm.log 2>&1 &
EOT

# mkqnximage waits only ~5 s for /dev/hd0; use a private copy of the tool with a 60 s wait.
TOOLS="$HOME/.cache/telemetry-mkqnximage"
if [ ! -x "$TOOLS/mkqnximage" ]; then
  rm -rf "$TOOLS"; mkdir -p "$TOOLS"
  cp "$SDP/host/common/bin/mkqnximage" "$TOOLS/"
  cp -r "$SDP/host/common/mkqnximage" "$TOOLS/tool_dir"
  sed -i 's|^waitfor /dev/hd0$|waitfor /dev/hd0 60|' "$TOOLS/tool_dir/inputs/startup.sh"
fi

"$TOOLS/mkqnximage" --type=qemu --arch=x86_64 --cpu=4 --ram=1G --hostname=telemetry \
    --ssh-ident="$HOME/.ssh/id_ed25519.pub" --noprompt --force --build

[ "$1" = run ] || [ "$1" = runbg ] || { echo "Image ready: $VM/output"; exit 0; }

KVM=(-cpu max)
[ "${TM_KVM:-1}" = 1 ] && [ -w /dev/kvm ] && KVM=(-enable-kvm -cpu host)
ARGS=(-smp 4 "${KVM[@]}" -m 1G
      -drive file=output/disk-qemu.vmdk,if=ide,id=drv0
      -kernel output/ifs.bin
      -netdev user,id=net0,hostfwd=tcp::${TM_SSH_PORT:-2222}-:22
      -device virtio-net-pci,netdev=net0
      -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0
      -pidfile output/qemu.pid -nographic)
pkill -F output/qemu.pid 2>/dev/null || true
if [ "$1" = runbg ]; then
  rm -f output/qemu.out
  qemu-system-x86_64 "${ARGS[@]}" -serial file:output/qemu.out </dev/null >/dev/null 2>&1 &
  echo "Booting headless. Serial log: $VM/output/qemu.out. SSH: ssh -p 2222 root@localhost"
else
  qemu-system-x86_64 "${ARGS[@]}" -serial mon:stdio
fi
