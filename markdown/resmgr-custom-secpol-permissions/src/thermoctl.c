/*
 * thermoctl - client for /dev/thermostat.
 *
 *   thermoctl get              print the set point
 *   thermoctl set 23.5         change the set point (5.0 .. 30.0)
 *   thermoctl -f 3 set 23.5    use the already open file descriptor 3
 */
#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "thermostat.h"

int main(int argc, char **argv)
{
    int fd = -1, opt;
    while ((opt = getopt(argc, argv, "f:")) != -1) {
        if (opt != 'f') goto usage;
        fd = atoi(optarg);
    }
    if (optind >= argc) goto usage;
    const char *cmd = argv[optind];

    if (fd < 0 && (fd = open(THERMOSTAT_PATH, O_RDONLY)) == -1) {
        printf("open %s: %s\n", THERMOSTAT_PATH, strerror(errno));
        return 1;
    }

    int value, rc;
    if (strcmp(cmd, "get") == 0) {
        rc = devctl(fd, DCMD_THERMOSTAT_GET, &value, sizeof value, NULL);
        if (rc != EOK) {
            printf("get: %s\n", strerror(rc));
            return 1;
        }
        printf("setpoint=%d.%d\n", value / 10, value % 10);
    } else if (strcmp(cmd, "set") == 0 && optind + 1 < argc) {
        value = (int)(atof(argv[optind + 1]) * 10.0 + 0.5);
        rc = devctl(fd, DCMD_THERMOSTAT_SET, &value, sizeof value, NULL);
        if (rc != EOK) {
            printf("set: %s\n", strerror(rc));
            return 1;
        }
        printf("setpoint now %d.%d\n", value / 10, value % 10);
    } else {
        goto usage;
    }
    return 0;

usage:
    fprintf(stderr, "usage: thermoctl [-f fd] get | set <celsius>\n");
    return 2;
}
