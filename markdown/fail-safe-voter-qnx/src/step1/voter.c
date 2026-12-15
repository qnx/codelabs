/* Step 1: a periodic pulse timer. A pulse is a tiny, non-blocking message: the kernel sends one to our own
 * channel every 50 ms, and the main loop wakes up to handle it. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <time.h>

#define TICK_NS    50000000LL   /* one voting frame every 50 ms */
#define PULSE_TICK (_PULSE_CODE_MINAVAIL + 1)

static void die(const char *what)
{
    fprintf(stderr, "voter: %s: %s\n", what, strerror(errno));
    exit(1);
}

int main(void)
{
    int chid = ChannelCreate(0);                       /* where we receive messages and pulses */
    if (chid == -1) {
        die("ChannelCreate");
    }
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);   /* a connection to our own channel */
    if (coid == -1) {
        die("ConnectAttach");
    }

    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, SIGEV_PULSE_PRIO_INHERIT, PULSE_TICK, 0);
    timer_t timer;
    if (timer_create(CLOCK_MONOTONIC, &ev, &timer) == -1) {
        die("timer_create");
    }
    struct itimerspec its;
    its.it_value.tv_sec = 0;
    its.it_value.tv_nsec = TICK_NS;                    /* first expiry ... */
    its.it_interval = its.it_value;                    /* ... then every TICK_NS */
    if (timer_settime(timer, 0, &its, NULL) == -1) {
        die("timer_settime");
    }

    unsigned frame = 0;
    struct timespec last;
    clock_gettime(CLOCK_MONOTONIC, &last);
    for (;;) {
        struct _pulse pulse;
        int rcvid = MsgReceive(chid, &pulse, sizeof pulse, NULL);   /* blocks until something arrives */
        if (rcvid == -1) {
            if (errno == EINTR) {
                continue;
            }
            die("MsgReceive");
        }
        if (rcvid == 0 && pulse.code == PULSE_TICK) {                /* rcvid 0 means "a pulse" */
            frame++;
            if (frame % 20 == 0) {                                   /* once a second */
                struct timespec now;
                clock_gettime(CLOCK_MONOTONIC, &now);
                double ms = (double)(now.tv_sec - last.tv_sec) * 1e3 + (double)(now.tv_nsec - last.tv_nsec) / 1e6;
                last = now;
                printf("frame %u: 20 frames took %.1f ms\n", frame, ms);
                fflush(stdout);
            }
        }
    }
}
