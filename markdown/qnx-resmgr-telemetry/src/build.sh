#!/bin/bash
# Cross-compile both programs for QNX 8.0 x86_64.   usage: ./build.sh
set -e
source "${QNX_SDP:-$HOME/qnx800}/qnxsdp-env.sh" >/dev/null
cd "$(dirname "$0")"
mkdir -p build
qcc -Vgcc_ntox86_64 -Wall -Wextra -o build/telemetry-producer producer.c -lm
qcc -Vgcc_ntox86_64 -Wall -Wextra -o build/telemetry-rm telemetry-rm.c
ls -l build
