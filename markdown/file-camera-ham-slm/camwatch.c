/* camwatch: a camera reader that HAM watches and SLM restarts. It waits for each frame as a
 * pulse under a kernel timeout and beats HAM once per loop. It is the camera loop of BedWatch's
 * bedside process with the pose model taken out, in one C file with no dependencies beyond
 * libcamapi and libham.
 *
 *   camwatch <camera unit> [heartbeat ms] [log file]     (default 1000 ms, stdout)
 *
 * Every 15th frame it prints the frame number, the camera's timestamp and the first pixel's
 * four bytes. If no frame arrives within one heartbeat period it says so and keeps waiting.
 * It beats HAM once per loop, so a reader that stops running (SIGSTOP, a deadlock, a spin
 * at a lower priority than its work) misses two beats and HAM kills it. SLM starts the next one.
 * With a log file, lines are appended to it, so one file holds every reader SLM has started.
 *
 * Start HAM with its priority ability denied (on -A root,deny,priority ham): a SIGKILL sent from
 * HAM's default 253 left the file camera unable to start a viewfinder for any later reader on
 * our QSTI guest (see the codelab's "Why HAM runs without its priority ability" step). */
#include <camera/camera_api.h>
#include <errno.h>
#include <stdarg.h>
#include <ha/ham.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

#define PC_FRAME (_PULSE_CODE_MINAVAIL + 1)
#define PC_STATUS (_PULSE_CODE_MINAVAIL + 2)

static void say(const char* fmt, ...) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    gmtime_r(&ts.tv_sec, &tm);
    printf("%02d:%02d:%02d.%03ld camwatch[%d] ", tm.tm_hour, tm.tm_min, tm.tm_sec, ts.tv_nsec / 1000000,
           (int)getpid());
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
    fflush(stdout);
}

/* One missed beat = low, two = high; on high, HAM
 * sends SIGKILL to this pid. If the reader this one replaces left its entity behind, take it
 * over (entity names are unique), or every restarted reader would run unwatched. */
static ham_entity_t* watch_me(uint64_t period_ms) {
    const char* name = "camwatch-hb";
    const uint64_t hp = period_ms * 1000000ull;
    ham_entity_t* e = ham_attach_self(name, hp, 1, 2, 0);
    if (!e && errno == EEXIST) {
        ham_entity_t* old = ham_entity_handle(0, name, 0);
        if (old) {
            ham_detach_self(old, 0);
            ham_entity_handle_free(old);
        }
        e = ham_attach_self(name, hp, 1, 2, 0);
        if (e) say("ham: took over the previous reader's entity %s", name);
    }
    if (!e) {
        say("ham_attach_self: %s (is ham running?)", strerror(errno));
        return NULL;
    }
    if (ham_connect(0) == -1) {
        say("ham_connect: %s", strerror(errno));
        return e;
    }
    ham_condition_t* c = ham_condition(e, CONDHBEATMISSEDHIGH, "hung", 0);
    ham_action_t* a = c ? ham_action_notify_signal(c, "kill", 0, getpid(), SIGKILL, 0, 0, 0) : NULL;
    if (a) {
        say("ham: %s, beat every %llu ms, SIGKILL after 2 missed", name, (unsigned long long)period_ms);
        ham_action_handle_free(a);
    } else {
        say("ham condition/action: %s", strerror(errno));
    }
    if (c) ham_condition_handle_free(c);
    ham_disconnect(0);
    return e;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: camwatch <camera unit> [heartbeat ms] [log file]\n");
        return 2;
    }
    const camera_unit_t unit = (camera_unit_t)atoi(argv[1]);
    const uint64_t period_ms = argc > 2 ? strtoull(argv[2], NULL, 10) : 1000;
    if (argc > 3 && !freopen(argv[3], "a", stdout)) return 1;

    /* Attach to HAM before opening the camera and beat once: HAM counts missed beats from the
     * first one, so a reader that then hangs inside camera_open() is killed and restarted too. */
    ham_entity_t* hb = watch_me(period_ms);
    if (hb) ham_heartbeat();

    /* Read-only use, BGR8888, frame-ready as a pulse on a private channel. */
    camera_handle_t h = CAMERA_HANDLE_INVALID;
    int tries = 0;
    for (;; tries++) {
        if (camera_open(unit, CAMERA_MODE_DREAD | CAMERA_MODE_PREAD | CAMERA_MODE_PWRITE, &h) == CAMERA_EOK) {
            camera_set_vf_property(h, CAMERA_IMGPROP_FORMAT, CAMERA_FRAMETYPE_BGR8888);
            if (camera_start_viewfinder(h, NULL, NULL, NULL) == CAMERA_EOK) break;
            camera_close(h);
            h = CAMERA_HANDLE_INVALID;
        }
        if (hb) ham_heartbeat();
        if (tries == 50) {
            say("camera unit %d: no viewfinder after 5 s, giving up", (int)unit);
            return 1;
        }
        usleep(100000);
    }
    if (tries > 0) say("camera unit %d busy, viewfinder started after %d retries", (int)unit, tries);
    const int chid = ChannelCreate(_NTO_CHF_PRIVATE);
    const int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (chid < 0 || coid < 0) {
        say("channel: %s", strerror(errno));
        return 1;
    }
    struct sigevent data_ev, status_ev;
    camera_eventkey_t key = -1, status_key = -1;
    SIGEV_PULSE_INIT(&data_ev, coid, SIGEV_PULSE_PRIO_INHERIT, PC_FRAME, NULL);
    SIGEV_PULSE_INIT(&status_ev, coid, SIGEV_PULSE_PRIO_INHERIT, PC_STATUS, NULL);
    if (camera_enable_viewfinder_event(h, CAMERA_EVENTMODE_READONLY, &key, &data_ev) != CAMERA_EOK ||
        camera_enable_status_event(h, &status_key, &status_ev) != CAMERA_EOK) {
        say("camera event setup failed");
        return 1;
    }
    say("camera unit %d open, waiting for frame pulses", (int)unit);

    /* Wait for the pulse under a kernel timeout, borrow the buffer,
     * return it at once. */
    long frames = 0;
    for (;;) {
        if (hb) ham_heartbeat();
        uint64_t rel_ns = period_ms * 1000000ull;
        TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &rel_ns, NULL);
        struct _pulse p;
        if (MsgReceivePulse(chid, &p, sizeof p, NULL) == -1) {
            if (errno == ETIMEDOUT) {
                say("no frame within %llu ms", (unsigned long long)period_ms);
                continue;
            }
            say("MsgReceivePulse: %s", strerror(errno));
            return 1;
        }
        if (p.code != PC_FRAME) continue; /* status notices: connect, disconnect, dropped frame */
        camera_buffer_t b;
        if (camera_get_viewfinder_buffers(h, key, &b, NULL) != CAMERA_EOK) continue;
        if (b.frametype == CAMERA_FRAMETYPE_BGR8888 && frames % 15 == 0) {
            const camera_frame_rgb8888_t* d = &b.framedesc.bgr8888;
            const unsigned char* px = (const unsigned char*)b.framebuf;
            say("frame %ld %ux%u ts=%lld us px0 B,G,R,A = %u,%u,%u,%u", frames, d->width, d->height,
                (long long)b.frametimestamp, px[0], px[1], px[2], px[3]);
        }
        frames++;
        camera_return_buffer(h, &b);
    }
}
