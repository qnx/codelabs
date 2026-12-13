/* test_sts.c - host unit tests for the protocol code (encoder, checksum, parser).
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <string.h>

#include "sts.h"

static int fails;
#define CHECK(cond, name)                                       \
    do {                                                        \
        if (cond) printf("PASS %s\n", name);                    \
        else { printf("FAIL %s\n", name); fails++; }            \
    } while (0)

static int feed_all(sts_parser_t *ps, const uint8_t *p, size_t n, sts_packet_t *out, int *bad)
{
    int got = 0;
    for (size_t i = 0; i < n; i++) {
        int r = sts_parser_feed(ps, p[i], out);
        if (r == 1) got++;
        if (r == -1) (*bad)++;
    }
    return got;
}

int main(void)
{
    /* PING id 1: FF FF 01 02 01 FB (worked example from the codelab). */
    uint8_t pkt[STS_MAX_PACKET];
    size_t n = sts_encode(pkt, sizeof(pkt), 1, STS_PING, NULL, 0);
    static const uint8_t ping1[] = { 0xFF, 0xFF, 0x01, 0x02, 0x01, 0xFB };
    CHECK(n == sizeof(ping1) && memcmp(pkt, ping1, n) == 0, "encode PING id 1 = FF FF 01 02 01 FB");

    /* READ id 1, addr 0x38, len 2: CHK = ~(1+4+2+0x38+2) = ~0x41 = 0xBE */
    uint8_t rp[2] = { 0x38, 0x02 };
    n = sts_encode(pkt, sizeof(pkt), 1, STS_READ, rp, 2);
    CHECK(n == 8 && pkt[7] == 0xBE, "encode READ checksum 0xBE");

    sts_parser_t ps;
    sts_packet_t out;
    int bad = 0;
    sts_parser_init(&ps);
    /* status reply id 1, err 0, pos 2048 (00 08) */
    uint8_t params[2] = { 0x00, 0x08 };
    n = sts_encode(pkt, sizeof(pkt), 1, 0x00, params, 2);
    int got = feed_all(&ps, pkt, n, &out, &bad);
    CHECK(got == 1 && out.id == 1 && out.n == 2 && sts_u16(out.params) == 2048, "parse status reply pos=2048");

    /* garbage before a packet: parser must resync */
    uint8_t noisy[3 + STS_MAX_PACKET] = { 0x00, 0xFF, 0x13 };
    memcpy(noisy + 3, pkt, n);
    sts_parser_init(&ps);
    got = feed_all(&ps, noisy, n + 3, &out, &bad);
    CHECK(got == 1 && ps.resyncs == 3, "resync after 3 noise bytes");

    /* extra FF in the preamble is allowed */
    uint8_t ff3[1 + STS_MAX_PACKET] = { 0xFF };
    memcpy(ff3 + 1, pkt, n);
    sts_parser_init(&ps);
    got = feed_all(&ps, ff3, n + 1, &out, &bad);
    CHECK(got == 1, "FF FF FF preamble accepted");

    /* corrupted checksum: dropped and counted */
    pkt[n - 1] ^= 0x5A;
    sts_parser_init(&ps);
    bad = 0;
    got = feed_all(&ps, pkt, n, &out, &bad);
    CHECK(got == 0 && bad == 1 && ps.chk_errors == 1, "bad checksum dropped and counted");

    /* sign conventions */
    CHECK(sts_speed_from_raw(0x8000 | 120) == -120, "speed sign bit 15");
    CHECK(sts_load_from_raw(0x0400 | 300) == -300, "load sign bit 10");

    printf("%s: %d failure(s)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
