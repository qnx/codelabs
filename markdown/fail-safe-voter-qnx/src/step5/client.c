/* One voter (A or B). It waits for the voter's frame pulse, decides, and sends its vote for that frame with devctl.
 * usage: client A|B [slow_ms]     (slow_ms: every third frame this client takes that long before it votes, like a task
 *                                  that is sometimes late; it catches up in between, so it never falls behind for good) */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "voter.h"

/* The decision. Both clients run the same rule here: GO for 40 frames (2 s), then STOP for 40, and so on. */
static uint32_t decide(unsigned frame)
{
    return (frame / 40) % 2 ? VOTE_STOP : VOTE_GO;
}

int main(int argc, char **argv)
{
    if (argc < 2 || (strcmp(argv[1], "A") != 0 && strcmp(argv[1], "B") != 0)) {
        fprintf(stderr, "usage: client A|B [slow_ms]\n");
        return 2;
    }
    uint32_t channel = argv[1][0] == 'B';
    int slow_us = argc > 2 ? atoi(argv[2]) * 1000 : 0;

    int chid = ChannelCreate(0);                              /* our own channel: the voter sends the frame pulses here */
    int fd = open(VOTER_PATH, O_RDWR);
    if (chid == -1 || fd == -1) {
        fprintf(stderr, "client %s: %s\n", argv[1], strerror(errno));
        return 1;
    }
    voter_hello_t hello = { channel, getpid(), chid };       /* "I am A or B, and this is where to reach me" */
    int err = devctl(fd, DCMD_VOTER_HELLO, &hello, sizeof hello, NULL);
    if (err != EOK) {                                         /* devctl() returns the error number itself */
        fprintf(stderr, "client %s: HELLO: %s\n", argv[1], strerror(err));
        return 1;
    }
    printf("client %s: pid %d, listening on channel %d\n", argv[1], getpid(), chid);
    fflush(stdout);

    for (;;) {
        struct _pulse pulse;
        if (MsgReceive(chid, &pulse, sizeof pulse, NULL) == 0 && pulse.code == PULSE_FRAME) {
            unsigned frame = (unsigned)pulse.value.sival_int;
            if (slow_us > 0 && frame % 3 == 0) {
                usleep((useconds_t)slow_us);                  /* a late frame */
            }
            voter_vote_t vote = { frame, decide(frame) };
            err = devctl(fd, DCMD_VOTER_VOTE, &vote, sizeof vote, NULL);
            if (err != EOK) {
                fprintf(stderr, "client %s: VOTE: %s\n", argv[1], strerror(err));
            }
        }
    }
}
