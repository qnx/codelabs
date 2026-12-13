/* servo_wave.c - a client of sts-rm: send a servo to a few goals with devctl()
 * and print where it is after each one. QNX only (codelab step 11).
 *
 *   servo_wave /dev/sts/servo1
 *
 * Build: qcc -Vgcc_ntoaarch64le -Wall -Wextra -Werror -o servo_wave servo_wave.c
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <devctl.h>

#include "sts_devctl.h"

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : "/dev/sts/servo1";
    int fd = open(path, O_RDWR);
    if (fd < 0) {
        fprintf(stderr, "servo_wave: open %s: %s\n", path, strerror(errno));
        return 1;
    }
    static const uint16_t goals[] = { 2448, 1648, 2048 };
    for (size_t g = 0; g < sizeof(goals) / sizeof(goals[0]); g++) {
        uint16_t goal = goals[g];
        int rc = devctl(fd, DCMD_STS_SET_GOAL, &goal, sizeof(goal), NULL);
        if (rc != EOK) {
            fprintf(stderr, "servo_wave: SET_GOAL: %s\n", strerror(rc));
            return 1;
        }
        sts_dc_state_t st;
        int reads = 0;
        do { /* poll until within 8 ticks; at most 100 reads */
            rc = devctl(fd, DCMD_STS_GET_STATE, &st, sizeof(st), NULL);
            if (rc != EOK) {
                fprintf(stderr, "servo_wave: GET_STATE: %s\n", strerror(rc));
                return 1;
            }
            reads++;
        } while ((st.pos > goal + 8 || st.pos + 8 < goal) && reads < 100);
        printf("goal %4u -> pos %4u after %d reads\n", goal, st.pos, reads);
    }
    close(fd);
    return 0;
}
