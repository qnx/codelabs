/* reader_select.c: wait for readings with select(), then drain them with read().
 *   usage: reader_select /dev/sensor/<name> [expect [timeout_ms]]     (defaults: 20, 1000)
 * Prints one line per sample, then a summary. "late" counts samples that were only noticed
 * after select() timed out: with a correct sensor_rm that stays 0. */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/select.h>
#include <time.h>
#include <unistd.h>

#include "sensor.h"

static int64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: reader_select <device> [expect [timeout_ms]]\n"); return 2; }
    int expect = argc > 2 ? atoi(argv[2]) : 20;
    int tmo_ms = argc > 3 ? atoi(argv[3]) : 1000;

    int fd = open(argv[1], O_RDONLY | O_NONBLOCK);
    if (fd == -1) { perror(argv[1]); return 1; }

    int got = 0, woken = 0, late = 0, idle = 0;
    while (got < expect && idle < 3) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(fd, &rfds);
        struct timeval tv = { tmo_ms / 1000, (tmo_ms % 1000) * 1000 };
        int n = select(fd + 1, &rfds, NULL, NULL, &tv);
        if (n == -1) { if (errno == EINTR) continue; perror("select"); return 1; }
        int timed_out = (n == 0);
        if (!timed_out) woken++;

        sensor_sample_t s;
        int drained = 0;
        while (read(fd, &s, sizeof s) == (ssize_t)sizeof s) {
            double lat_ms = (now_ns() - s.t_ns) / 1e6;
            printf("seq=%llu value=%d latency=%.2f ms%s\n", (unsigned long long)s.seq,
                   (int)s.value, lat_ms, timed_out ? "  (found after select timeout)" : "");
            got++; drained++;
            if (timed_out) late++;
        }
        idle = drained ? 0 : idle + 1;
    }
    printf("reader: %d samples, %d select() wake-ups, %d late\n", got, woken, late);
    close(fd);
    return got == expect && late == 0 ? 0 : 1;
}
