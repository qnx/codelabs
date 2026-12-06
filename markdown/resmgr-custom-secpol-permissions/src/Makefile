# Build thermostatd and thermoctl for QNX 8.0 x86_64 (source qnxsdp-env.sh first).
CC = qcc -Vgcc_ntox86_64
CFLAGS = -O2 -Wall -Wextra -std=gnu11

all: thermostatd thermoctl

thermostatd: thermostatd.c thermostat.h
	$(CC) $(CFLAGS) -o $@ thermostatd.c -lsecpol -lslog2

thermoctl: thermoctl.c thermostat.h
	$(CC) $(CFLAGS) -o $@ thermoctl.c

clean:
	rm -f thermostatd thermoctl

.PHONY: all clean
