# Host:  make            (builds stsctl and test_sts with cc)
#        make exercise   (builds stsctl-ex and test_sts-ex from YOUR checksum_exercise.c)
# QNX:   make qnx        (needs QNX SDP 8.0: source ~/qnx800/qnxsdp-env.sh first)
#        QNX_ARCH=x86_64 make qnx   for an x86_64 target
# SPDX-License-Identifier: Apache-2.0

CC      ?= cc
CFLAGS  ?= -std=c11 -O2 -Wall -Wextra -Werror
QNX_ARCH ?= aarch64le
QCC     := qcc -Vgcc_nto$(QNX_ARCH)
QCFLAGS := -O2 -Wall -Wextra -Werror
QLIBS   := -lsocket   # BSD sockets (the -b tcp: fallback) live in libsocket on QNX

HOST_BIN := build/host
QNX_BIN  := build/qnx-$(QNX_ARCH)

.PHONY: all exercise qnx clean
all: $(HOST_BIN)/stsctl $(HOST_BIN)/test_sts

$(HOST_BIN):
	mkdir -p $@

$(HOST_BIN)/stsctl: stsctl.c bus.c sts.c bus.h sts.h | $(HOST_BIN)
	$(CC) $(CFLAGS) -o $@ stsctl.c bus.c sts.c

$(HOST_BIN)/test_sts: test_sts.c sts.c sts.h | $(HOST_BIN)
	$(CC) $(CFLAGS) -o $@ test_sts.c sts.c

exercise: $(HOST_BIN)/stsctl-ex $(HOST_BIN)/test_sts-ex

$(HOST_BIN)/stsctl-ex: stsctl.c bus.c sts.c checksum_exercise.c | $(HOST_BIN)
	$(CC) $(CFLAGS) -DSTS_CHECKSUM_FROM_EXERCISE -o $@ stsctl.c bus.c sts.c checksum_exercise.c

$(HOST_BIN)/test_sts-ex: test_sts.c sts.c checksum_exercise.c | $(HOST_BIN)
	$(CC) $(CFLAGS) -DSTS_CHECKSUM_FROM_EXERCISE -o $@ test_sts.c sts.c checksum_exercise.c

qnx:
	mkdir -p $(QNX_BIN)
	$(QCC) $(QCFLAGS) -o $(QNX_BIN)/sts-rm sts_rm.c bus.c sts.c $(QLIBS)
	$(QCC) $(QCFLAGS) -o $(QNX_BIN)/stsctl stsctl.c bus.c sts.c $(QLIBS)
	$(QCC) $(QCFLAGS) -o $(QNX_BIN)/servo_wave servo_wave.c

clean:
	rm -rf build
