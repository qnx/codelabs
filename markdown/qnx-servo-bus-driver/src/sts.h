/* sts.h - Feetech STS serial-bus servo protocol (subset), pure C11, no OS calls.
 *
 * Packet:  FF FF ID LEN INSTR P0..Pn CHK      (host -> servo)
 * Status:  FF FF ID LEN ERR   P0..Pn CHK      (servo -> host)
 * LEN = n_params + 2,  CHK = ~(ID + LEN + INSTR/ERR + sum(P)) & 0xFF
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef STS_H
#define STS_H

#include <stddef.h>
#include <stdint.h>

#define STS_BROADCAST 0xFEu

enum {
    STS_PING = 0x01,
    STS_READ = 0x02,
    STS_WRITE = 0x03,
    STS_SYNC_READ = 0x82,
    STS_SYNC_WRITE = 0x83
};

/* Register map (subset; multi-byte values are little-endian). */
enum {
    STS_REG_TORQUE = 0x28, /* u8: 1 = torque on                      */
    STS_REG_GOAL = 0x2A,   /* u16: goal position, ticks 0..4095        */
    STS_REG_POS = 0x38,    /* u16: present position, ticks 0..4095     */
    STS_REG_SPEED = 0x3A,  /* i16: ticks/s, sign in bit 15             */
    STS_REG_LOAD = 0x3C,   /* i16: per-mille of max, sign in bit 10    */
    STS_REG_STATUS = 0x41  /* u8                                       */
};

#define STS_MAX_PARAMS 64u
#define STS_MAX_PACKET (STS_MAX_PARAMS + 6u)

typedef struct {
    uint8_t id;
    uint8_t code; /* INSTR in a request, ERR byte in a status reply */
    uint8_t n;    /* number of parameters */
    uint8_t params[STS_MAX_PARAMS];
} sts_packet_t;

typedef struct {
    int state;
    uint8_t buf[STS_MAX_PACKET];
    size_t len;
    size_t need;
    unsigned long chk_errors; /* packets dropped because CHK was wrong   */
    unsigned long resyncs;    /* bytes skipped while hunting for FF FF   */
} sts_parser_t;

/* Checksum over ID, LEN, INSTR/ERR and the parameters (bytes p[0..n-1]). */
uint8_t sts_checksum(const uint8_t *p, size_t n);

/* Encode one packet into out[]. Returns its length, or 0 if it does not fit. */
size_t sts_encode(uint8_t *out, size_t cap, uint8_t id, uint8_t code,
                  const uint8_t *params, size_t n);

void sts_parser_init(sts_parser_t *ps);
/* Forget a half-received packet but keep the error counters. */
void sts_parser_reset(sts_parser_t *ps);

/* Feed one received byte.
 * Returns 1 when *out holds a complete, checksum-valid packet,
 *         0 when more bytes are needed,
 *        -1 when a complete packet had a bad checksum (it is dropped). */
int sts_parser_feed(sts_parser_t *ps, uint8_t byte, sts_packet_t *out);

/* Helpers for the register encoding used by STS servos. */
static inline uint16_t sts_u16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
int16_t sts_speed_from_raw(uint16_t raw); /* sign bit 15 */
int16_t sts_load_from_raw(uint16_t raw);  /* sign bit 10 */

#endif /* STS_H */
