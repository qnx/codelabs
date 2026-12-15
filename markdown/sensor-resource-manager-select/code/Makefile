# Build for QNX 8.0 x86_64 (the QEMU image). Run from a shell that sourced qnxsdp-env.sh.
#   make            correct build
#   make BUG=1      sensor_rm with the strict-notify bug, to see select() readers starve
#   make clean
QCC     ?= qcc
TARGET  ?= gcc_ntox86_64
CFLAGS  ?= -O2 -Wall -Wextra
ifdef BUG
CFLAGS += -DSTRICT_BUG
endif

all: sensor_rm writer reader_select

sensor_rm: sensor_rm.c sensor.h
	$(QCC) -V$(TARGET) $(CFLAGS) -o $@ $<
writer: writer.c
	$(QCC) -V$(TARGET) $(CFLAGS) -o $@ $<
reader_select: reader_select.c sensor.h
	$(QCC) -V$(TARGET) $(CFLAGS) -o $@ $<

clean:
	rm -f sensor_rm writer reader_select *.o
.PHONY: all clean
