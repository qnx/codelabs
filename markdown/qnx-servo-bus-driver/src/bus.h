/* bus.h - one STS bus: open a transport, run request/reply transactions with
 * a reply timeout and retries, and count what went wrong.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef STS_BUS_H
#define STS_BUS_H

#include <stdint.h>

#include "sts.h"

typedef struct {
    int fd;
    int is_tty;          /* 1: serial device (QNX: readcond), 0: TCP socket */
    int timeout_ms;      /* reply timeout per attempt (a setting, not a measurement) */
    int max_attempts;    /* 1 + retries */
    sts_parser_t parser;
    /* Counters of this driver's own behaviour. */
    unsigned long tx_packets;
    unsigned long rx_packets;
    unsigned long timeouts;
    unsigned long retries;
    unsigned long stray_replies; /* valid packet, but not from the servo we asked */
} sts_bus_t;

/* spec: "tcp:HOST:PORT"  or a serial device path, optionally ",baud=N"
 *       e.g. "/dev/ser2" or "/dev/ttyUSB0,baud=1000000".
 * Returns 0 or -errno. */
int sts_bus_open(sts_bus_t *bus, const char *spec);
void sts_bus_close(sts_bus_t *bus);

/* Send one request; if id is not broadcast, wait for the reply from that id.
 * Returns 0, -ETIMEDOUT (no valid reply after all attempts) or -EIO. */
int sts_bus_txn(sts_bus_t *bus, uint8_t id, uint8_t instr,
                const uint8_t *params, uint8_t n, sts_packet_t *reply);

int sts_ping(sts_bus_t *bus, uint8_t id);
int sts_read_regs(sts_bus_t *bus, uint8_t id, uint8_t addr, uint8_t len, uint8_t *out);
int sts_write_regs(sts_bus_t *bus, uint8_t id, uint8_t addr, const uint8_t *data, uint8_t len);
int sts_set_goal(sts_bus_t *bus, uint8_t id, uint16_t ticks);
int sts_set_torque(sts_bus_t *bus, uint8_t id, int on);

typedef struct {
    uint16_t pos;
    int16_t speed;
    int16_t load;
    uint8_t err; /* ERR byte from the status reply */
} sts_state_t;

int sts_read_state(sts_bus_t *bus, uint8_t id, sts_state_t *st);

#endif /* STS_BUS_H */
