/* sts.c - Feetech STS packet encoder and byte-at-a-time parser.
 * Pure C11: no OS calls, so the same file builds for QNX and for the host.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "sts.h"

#include <string.h>

#ifndef STS_CHECKSUM_FROM_EXERCISE
uint8_t sts_checksum(const uint8_t *p, size_t n)
{
    unsigned sum = 0;
    for (size_t i = 0; i < n; i++)
        sum += p[i];
    return (uint8_t)(~sum & 0xFFu);
}
#endif

size_t sts_encode(uint8_t *out, size_t cap, uint8_t id, uint8_t code,
                  const uint8_t *params, size_t n)
{
    if (n > STS_MAX_PARAMS || cap < n + 6u)
        return 0;
    out[0] = 0xFF;
    out[1] = 0xFF;
    out[2] = id;
    out[3] = (uint8_t)(n + 2u);
    out[4] = code;
    if (n)
        memcpy(&out[5], params, n);
    out[5 + n] = sts_checksum(&out[2], n + 3u);
    return n + 6u;
}

enum { S_FF1 = 0, S_FF2, S_ID, S_LEN, S_BODY };

void sts_parser_init(sts_parser_t *ps)
{
    memset(ps, 0, sizeof(*ps));
    ps->state = S_FF1;
}

void sts_parser_reset(sts_parser_t *ps)
{
    ps->state = S_FF1;
    ps->len = 0;
    ps->need = 0;
}

int sts_parser_feed(sts_parser_t *ps, uint8_t b, sts_packet_t *out)
{
    switch (ps->state) {
    case S_FF1:
        if (b == 0xFF)
            ps->state = S_FF2;
        else
            ps->resyncs++;
        return 0;
    case S_FF2:
        if (b == 0xFF) {
            ps->state = S_ID;
        } else {
            ps->resyncs += 2; /* the lone FF and this byte */
            ps->state = S_FF1;
        }
        return 0;
    case S_ID:
        if (b == 0xFF) { /* FF FF FF ...: still in the preamble */
            ps->resyncs++;
            return 0;
        }
        ps->buf[0] = b;
        ps->len = 1;
        ps->state = S_LEN;
        return 0;
    case S_LEN:
        if (b < 2u || b > STS_MAX_PARAMS + 2u) { /* impossible length: hunt again */
            ps->resyncs += 4;
            ps->state = S_FF1;
            return 0;
        }
        ps->buf[1] = b;
        ps->len = 2;
        ps->need = (size_t)b; /* INSTR/ERR + params + CHK */
        ps->state = S_BODY;
        return 0;
    case S_BODY:
        ps->buf[ps->len++] = b;
        if (--ps->need)
            return 0;
        ps->state = S_FF1;
        {
            size_t total = ps->len;                 /* ID LEN CODE P.. CHK */
            uint8_t want = sts_checksum(ps->buf, total - 1u);
            if (want != ps->buf[total - 1u]) {
                ps->chk_errors++;
                return -1;
            }
            out->id = ps->buf[0];
            out->code = ps->buf[2];
            out->n = (uint8_t)(ps->buf[1] - 2u);
            if (out->n)
                memcpy(out->params, &ps->buf[3], out->n);
            return 1;
        }
    default:
        ps->state = S_FF1;
        return 0;
    }
}

int16_t sts_speed_from_raw(uint16_t raw)
{
    int16_t mag = (int16_t)(raw & 0x7FFFu);
    return (raw & 0x8000u) ? (int16_t)-mag : mag;
}

int16_t sts_load_from_raw(uint16_t raw)
{
    int16_t mag = (int16_t)(raw & 0x03FFu);
    return (raw & 0x0400u) ? (int16_t)-mag : mag;
}
