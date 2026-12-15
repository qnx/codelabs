/* Counts to 120, one step every half second. It remembers nothing.
 * SPDX-License-Identifier: Apache-2.0 */
#include <stdio.h>
#include <unistd.h>

#define LIMIT 120

int main(void)
{
    for (int n = 1; n <= LIMIT; n++) {
        usleep(500000);
        printf("count: %d\n", n);
        fflush(stdout);
    }
    printf("count: finished\n");
    fflush(stdout);
    for (;;) {
        pause(); /* stay up, so the launcher does not restart a finished job */
    }
}
