/* stsctl.c - talk to an STS servo bus directly (no resource manager).
 * Same source on QNX and on the host.
 *
 *   stsctl [-b SPEC] [-s] scan [MAXID]
 *   stsctl [-b SPEC] [-s] read ID
 *   stsctl [-b SPEC] [-s] move ID TICKS
 *   stsctl [-b SPEC] [-s] torque ID 0|1
 *   stsctl [-b SPEC] [-s] follow ID TICKS [MAXREADS]   move, then read until within 8 ticks
 *   stsctl [-b SPEC] hexping ID                         show the raw bytes of a PING
 *
 * SPEC defaults to $STS_BUS, then tcp:127.0.0.1:5555.  -s prints bus counters at the end.
 * SPDX-License-Identifier: Apache-2.0
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "bus.h"

static void usage(void)
{
    fprintf(stderr, "usage: stsctl [-b SPEC] [-s] scan [MAXID] | read ID | move ID TICKS |\n"
                    "              torque ID 0|1 | follow ID TICKS [MAXREADS] | hexping ID\n");
    exit(2);
}

static long arg_num(const char *s, long lo, long hi)
{
    char *end;
    long v = strtol(s, &end, 0);
    if (*s == '\0' || *end != '\0' || v < lo || v > hi) {
        fprintf(stderr, "stsctl: bad number '%s' (want %ld..%ld)\n", s, lo, hi);
        exit(2);
    }
    return v;
}

static void print_stats(const sts_bus_t *b)
{
    printf("stats: tx=%lu rx=%lu timeouts=%lu retries=%lu chk_errors=%lu resync_bytes=%lu stray=%lu\n",
           b->tx_packets, b->rx_packets, b->timeouts, b->retries, b->parser.chk_errors,
           b->parser.resyncs, b->stray_replies);
}

static void hexdump(const char *label, const uint8_t *p, size_t n)
{
    printf("%s", label);
    for (size_t i = 0; i < n; i++)
        printf(" %02X", p[i]);
    printf("\n");
}

int main(int argc, char **argv)
{
    const char *spec = getenv("STS_BUS");
    if (!spec)
        spec = "tcp:127.0.0.1:5555";
    int stats = 0, opt;
    while ((opt = getopt(argc, argv, "b:s")) != -1) {
        if (opt == 'b')
            spec = optarg;
        else if (opt == 's')
            stats = 1;
        else
            usage();
    }
    if (optind >= argc)
        usage();
    const char *cmd = argv[optind];
    int nargs = argc - optind - 1;
    char **a = &argv[optind + 1];

    sts_bus_t bus;
    int rc = sts_bus_open(&bus, spec);
    if (rc < 0) {
        fprintf(stderr, "stsctl: cannot open bus '%s': %s\n", spec, strerror(-rc));
        return 1;
    }

    int status = 0;
    if (strcmp(cmd, "scan") == 0) {
        long maxid = nargs >= 1 ? arg_num(a[0], 1, 253) : 8;
        int found = 0;
        bus.max_attempts = 1; /* an absent id is normal during a scan */
        for (long id = 1; id <= maxid; id++) {
            if (sts_ping(&bus, (uint8_t)id) == 0) {
                printf("found id %ld\n", id);
                found++;
            }
        }
        printf("%d servo(s) answered\n", found);
        status = found ? 0 : 1;
    } else if (strcmp(cmd, "read") == 0 && nargs == 1) {
        uint8_t id = (uint8_t)arg_num(a[0], 0, 253);
        sts_state_t st;
        rc = sts_read_state(&bus, id, &st);
        if (rc < 0) {
            fprintf(stderr, "stsctl: read id %u: %s\n", id, strerror(-rc));
            status = 1;
        } else {
            printf("id=%u pos=%u speed=%d load=%d err=0x%02X\n", id, st.pos, st.speed, st.load, st.err);
        }
    } else if (strcmp(cmd, "move") == 0 && nargs == 2) {
        uint8_t id = (uint8_t)arg_num(a[0], 0, 254);
        uint16_t goal = (uint16_t)arg_num(a[1], 0, 4095);
        rc = sts_set_goal(&bus, id, goal);
        if (rc < 0) {
            fprintf(stderr, "stsctl: move id %u: %s\n", id, strerror(-rc));
            status = 1;
        } else {
            printf("id=%u goal=%u ok\n", id, goal);
        }
    } else if (strcmp(cmd, "torque") == 0 && nargs == 2) {
        uint8_t id = (uint8_t)arg_num(a[0], 0, 254);
        int on = (int)arg_num(a[1], 0, 1);
        rc = sts_set_torque(&bus, id, on);
        if (rc < 0) {
            fprintf(stderr, "stsctl: torque id %u: %s\n", id, strerror(-rc));
            status = 1;
        } else {
            printf("id=%u torque=%d ok\n", id, on);
        }
    } else if (strcmp(cmd, "follow") == 0 && (nargs == 2 || nargs == 3)) {
        uint8_t id = (uint8_t)arg_num(a[0], 0, 253);
        uint16_t goal = (uint16_t)arg_num(a[1], 0, 4095);
        long maxreads = nargs == 3 ? arg_num(a[2], 1, 100000) : 200;
        rc = sts_set_goal(&bus, id, goal);
        if (rc < 0) {
            fprintf(stderr, "stsctl: follow id %u: %s\n", id, strerror(-rc));
            status = 1;
        } else {
            long k;
            sts_state_t st = { 0, 0, 0, 0 };
            for (k = 1; k <= maxreads; k++) {
                rc = sts_read_state(&bus, id, &st);
                if (rc < 0)
                    break;
                int d = (int)st.pos - (int)goal;
                if (d >= -8 && d <= 8)
                    break;
            }
            if (rc < 0) {
                fprintf(stderr, "stsctl: follow id %u: %s\n", id, strerror(-rc));
                status = 1;
            } else if (k > maxreads) {
                printf("id=%u did not reach %u in %ld reads (pos=%u)\n", id, goal, maxreads, st.pos);
                status = 1;
            } else {
                printf("id=%u reached pos=%u (goal %u) after %ld reads\n", id, st.pos, goal, k);
            }
        }
    } else if (strcmp(cmd, "hexping") == 0 && nargs == 1) {
        uint8_t id = (uint8_t)arg_num(a[0], 0, 253);
        uint8_t pkt[STS_MAX_PACKET];
        size_t n = sts_encode(pkt, sizeof(pkt), id, STS_PING, NULL, 0);
        hexdump("sent:", pkt, n);
        sts_packet_t r;
        rc = sts_bus_txn(&bus, id, STS_PING, NULL, 0, &r);
        if (rc < 0) {
            fprintf(stderr, "stsctl: no reply from id %u: %s\n", id, strerror(-rc));
            status = 1;
        } else {
            uint8_t back[STS_MAX_PACKET];
            size_t m = sts_encode(back, sizeof(back), r.id, r.code, r.params, r.n);
            hexdump("got: ", back, m);
        }
    } else {
        usage();
    }
    if (stats)
        print_stats(&bus);
    sts_bus_close(&bus);
    return status;
}
