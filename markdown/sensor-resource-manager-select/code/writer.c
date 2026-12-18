/* writer.c: push synthetic readings into a sensor device.
 *   usage: writer /dev/sensor/<name> [count [interval_ms]]     (defaults: 20, 50) */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: writer <device> [count [interval_ms]]\n"); return 2; }
    int count = argc > 2 ? atoi(argv[2]) : 20;
    int ms    = argc > 3 ? atoi(argv[3]) : 50;

    int fd = open(argv[1], O_WRONLY);
    if (fd == -1) { perror(argv[1]); return 1; }

    struct timespec gap = { ms / 1000, (long)(ms % 1000) * 1000000L };
    for (int i = 0; i < count; i++) {
        int32_t v = 1000 + i * 10;               /* a ramp is easy to check by eye */
        if (write(fd, &v, sizeof v) != (ssize_t)sizeof v) { perror("write"); return 1; }
        nanosleep(&gap, NULL);
    }
    printf("writer: sent %d readings to %s\n", count, argv[1]);
    close(fd);
    return 0;
}
