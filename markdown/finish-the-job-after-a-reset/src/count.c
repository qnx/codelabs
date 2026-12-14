/* Counts to 120 and finishes the job even if the machine resets on the way.
 *
 *   count            journal on /dev/hd1
 *   count -c N       at step N, write only the first 16 bytes of the slot and stop
 *   count -w         ask HAM to kill this process if its heartbeat stops
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef WITH_HAM
#include <ha/ham.h>
#include <sys/netmgr.h>
#endif

#include "journal.h"

#define LIMIT 120

int main(int argc, char **argv)
{
    int cut = 0, watched = 0, opt;
    while ((opt = getopt(argc, argv, "c:w")) != -1) {
        if (opt == 'c') cut = atoi(optarg);
        if (opt == 'w') watched = 1;
    }

    /* The disk driver starts after us: wait for it. */
    int fd = -1;
    for (int i = 0; i < 600 && fd == -1; i++) {
        fd = open("/dev/hd1", O_RDWR);
        if (fd == -1) usleep(100000);
    }
    if (fd == -1) {
        fprintf(stderr, "count: no journal disk: %s\n", strerror(errno));
        return 1;
    }

    struct record last;
    int done = 0;
    if (journal_load(fd, &last) != -1) {
        done = (int)last.count;
        printf("count: resumed after %d (record %llu)\n", done, (unsigned long long)last.seq);
    } else {
        printf("count: journal is empty, starting\n");
    }
    fflush(stdout);

#ifdef WITH_HAM
    if (watched) {
        ham_entity_t *self = ham_attach_self("count", HAMHBEATMIN, 2, 3, 0);
        ham_condition_t *hung = self ? ham_condition(self, CONDHBEATMISSEDHIGH, "hung", 0) : NULL;
        if (!hung || !ham_action_notify_signal(hung, "kill", ND_LOCAL_NODE, getpid(), SIGKILL, 0, 0, 0)) {
            printf("count: watchdog not available: %s\n", strerror(errno));
        }
    }
#else
    (void)watched;
#endif

    for (int n = done + 1; n <= LIMIT; n++) {
        usleep(500000);
#ifdef WITH_HAM
        if (watched) ham_heartbeat();
#endif
        if (journal_commit(fd, (uint32_t)n, n == cut ? 16 : SLOT) != 0) {
            perror("count: journal");
            return 1;
        }
        if (n == cut) {
            printf("count: cut the write for %d after 16 bytes, stopped here\n", n);
            fflush(stdout);
            for (;;) pause();
        }
        printf("count: %d\n", n); /* act only after it is written down */
        fflush(stdout);
    }
    printf("count: finished\n");
    fflush(stdout);
    for (;;) {
#ifdef WITH_HAM
        if (watched) ham_heartbeat();
#endif
        usleep(500000);
    }
}
