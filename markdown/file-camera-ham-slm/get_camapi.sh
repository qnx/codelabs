#!/bin/bash
# Fetch the Camera Library headers and libcamapi for x86_64 from the QNX open-source package
# repository into a local sysroot, checking each package against a pinned SHA-256.
#   ./get_camapi.sh [dir]      (default ./sysroot-x86_64)
set -eu
dir=${1:-$PWD/sysroot-x86_64}; repo=https://repo.oss.qnx.com/8.0.5/qnx-extra/x86_64
mkdir -p "$dir"; tmp=$(mktemp -d)
while read -r sum pkg; do
    curl -fsSL -o "$tmp/$pkg" "$repo/$pkg"
    echo "$sum  $tmp/$pkg" | sha256sum -c --quiet - || { echo "$pkg: checksum mismatch" >&2; exit 1; }
    tar -xzf "$tmp/$pkg" -C "$dir" --warning=no-unknown-keyword --exclude='.*' usr
    echo "$pkg OK"
done <<'LIST'
c35a8aa7679d2576cb23c8190889df867d88aa6ba0c27ec6ffcd6c7ce02f6799 qnx-sf-base-dev-8.0.5-r0.apk
8e3b09b5a1c26d17fc8b0cada7665391fd4e2b3ff7ebad90a14f622a34fc01de qnx-sf-camapi-8.0.5-r0.apk
LIST
rm -r "$tmp"
ls "$dir/usr/include/camera/camera_api.h" "$dir/usr/lib/libcamapi.so"
