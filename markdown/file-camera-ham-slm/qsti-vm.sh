#!/bin/bash
# Small helper for the QNX 8.0 Quick Start Target Image (QSTI) in QEMU, used by every step.
#   ./qsti-vm.sh boot        new qcow2 overlay on the QSTI disk, boot headless, wait for login
#   ./qsti-vm.sh key         install $VM_KEY.pub for qnxuser over the serial console
#   ./qsti-vm.sh ssh [cmd]   run a command as qnxuser
#   ./qsti-vm.sh put files   copy files to qnxuser's home
#   ./qsti-vm.sh root        run a script from stdin as root (qnxuser's sudo on a fresh image)
#   ./qsti-vm.sh stop        stop QEMU by its pidfile
# Settings (environment):
#   QSTI     the image's qemu/output directory (ifs.bin, disk-qemu.vmdk, options), required
#   VM_DIR   where the overlay, sockets, logs and pidfile go   (default ./vm)
#   VM_PORT  host port forwarded to the guest's sshd           (default 2240)
#   VM_MEM   guest memory                                      (default 1G)
#   VM_KEY   ssh key for qnxuser                               (default $VM_DIR/qsti_key)
set -u
VM_DIR=${VM_DIR:-$PWD/vm}; VM_PORT=${VM_PORT:-2240}; VM_MEM=${VM_MEM:-1G}; VM_KEY=${VM_KEY:-$VM_DIR/qsti_key}
SSH_OPTS=(-q -i "$VM_KEY" -o IdentitiesOnly=yes -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=10)
install_key() {
    VM_KEY="$VM_KEY" python3 -I - "$VM_DIR/serial.sock" <<'PY'
import os, socket, sys, time
key = open(os.environ["VM_KEY"] + ".pub").read().strip()
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.connect(sys.argv[1]); s.settimeout(0.5)
def send(line, wait=1.5):
    s.sendall(line.encode() + b"\r"); end, out = time.time() + wait, b""
    while time.time() < end:
        try: out += s.recv(4096)
        except socket.timeout: pass
    return out.decode(errors="replace")
if "ogin" in send("") + send("", 1.0):
    send("qnxuser"); send("qnxuser", 3.0)          # the image's default qnxuser password
k = "~qnxuser/.ssh/authorized_keys"
send(f"mkdir -p ~qnxuser/.ssh && chmod 700 ~qnxuser/.ssh; grep -qF '{key.split()[1]}' {k} 2>/dev/null || echo '{key}' >> {k}; chmod 600 {k}")
send("exit", 1.0)
PY
}
cmd=${1:-}; shift || true
case "$cmd" in
boot)
    : "${QSTI:?set QSTI to the qemu/output directory of the unpacked QSTI}"
    mkdir -p "$VM_DIR"; cd "$VM_DIR" || exit 1
    rm -f qsti-overlay.qcow2 serial.log
    qemu-img create -q -f qcow2 -F vmdk -b "$QSTI/disk-qemu.vmdk" qsti-overlay.qcow2 || exit 1
    [ -f "$VM_KEY" ] || ssh-keygen -q -t ed25519 -N '' -f "$VM_KEY"
    mac=$(grep ^OPT_MACADDR "$QSTI/options" | cut -d"'" -f2)
    nohup qemu-system-x86_64 -pidfile qemu.pid -nographic \
        -chardev socket,id=ser0,path=serial.sock,server=on,wait=off,logfile=serial.log -serial chardev:ser0 \
        -m "$VM_MEM" -smp 4 -enable-kvm -cpu host -drive file=qsti-overlay.qcow2,if=ide,id=drv0 \
        -netdev user,id=net0,hostfwd=tcp:127.0.0.1:$VM_PORT-:22 -device virtio-net-pci,netdev=net0,mac=$mac \
        -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
        -vga none -device virtio-vga-gl -display egl-headless -kernel "$QSTI/ifs.bin" >qemu.out 2>&1 &
    for _ in $(seq 150); do grep -aq 'login:' serial.log 2>/dev/null && break; sleep 2; done
    sleep 5
    grep -aq 'login:' serial.log && echo "booted (qemu pid $(cat qemu.pid)), ssh on port $VM_PORT" || { echo "no login prompt; see $VM_DIR/serial.log" >&2; exit 1; } ;;
key)
    install_key
    ssh "${SSH_OPTS[@]}" -p "$VM_PORT" qnxuser@127.0.0.1 true </dev/null && echo "(key installed for qnxuser)" ;;
ssh)  exec ssh "${SSH_OPTS[@]}" -p "$VM_PORT" qnxuser@127.0.0.1 "$@" ;;
put)  exec scp "${SSH_OPTS[@]}" -P "$VM_PORT" "$@" qnxuser@127.0.0.1: ;;
root) body=$(cat); exec ssh "${SSH_OPTS[@]}" -p "$VM_PORT" qnxuser@127.0.0.1 "echo qnxuser | sudo -S -p '' true && sudo sh -c $(printf '%q' "$body")" ;;
stop) kill "$(cat "$VM_DIR/qemu.pid")" && sleep 3 && echo "(VM stopped)" ;;
*)    sed -n 2,15p "$0"; exit 2 ;;
esac
