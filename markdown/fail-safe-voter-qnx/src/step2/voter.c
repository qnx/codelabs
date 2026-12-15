/* Step 2: a resource manager. /dev/voter is a path in the QNX path space; open() on it connects a client to us,
 * and devctl() sends it a typed command. The 50 ms timer of step 1 now delivers its pulse to the resource manager's own
 * dispatch handle, so one loop serves both the timer and the clients. */
#include <sys/iofunc.h>                        /* iofunc.h first: it makes RESMGR_OCB_T the OCB type our handlers use */
#include <sys/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "voter.h"

static struct {
    unsigned     frame;
    voter_vote_t latest[NCLIENTS];
    int          have[NCLIENTS];
    void        *bound[NCLIENTS];       /* the open() (the OCB) that said HELLO as A or B */
} V;

static void die(const char *what)
{
    fprintf(stderr, "voter: %s: %s\n", what, strerror(errno));
    exit(1);
}

static int on_tick(message_context_t *ctp, int code, unsigned flags, void *handle)
{
    (void)ctp; (void)code; (void)flags; (void)handle;
    V.frame++;
    return 0;
}

static int voter_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_devctl_default(ctp, msg, ocb);       /* the standard commands first */
    if (status != _RESMGR_DEFAULT) {
        return status;
    }
    void *data = _DEVCTL_DATA(msg->i);
    switch (msg->i.dcmd) {
    case DCMD_VOTER_HELLO: {
        voter_hello_t h;
        if (msg->i.nbytes < (int)sizeof h) {
            return EINVAL;
        }
        memcpy(&h, data, sizeof h);
        if (h.channel >= NCLIENTS) {
            return EINVAL;
        }
        if (V.bound[h.channel] != NULL && V.bound[h.channel] != ocb) {
            return EBUSY;                                    /* A or B is taken */
        }
        V.bound[h.channel] = ocb;
        break;
    }
    case DCMD_VOTER_VOTE: {
        voter_vote_t v;
        if (msg->i.nbytes < (int)sizeof v) {
            return EINVAL;
        }
        memcpy(&v, data, sizeof v);
        int c = (ocb == V.bound[0]) ? 0 : (ocb == V.bound[1]) ? 1 : -1;
        if (c < 0) {
            return EPERM;                                    /* a vote from someone who did not say HELLO */
        }
        V.latest[c] = v;
        V.have[c] = 1;
        break;
    }
    default:
        return ENOSYS;
    }
    memset(&msg->o, 0, sizeof msg->o);                       /* reply: ret_val 0, no data */
    return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o);
}

/* cat /dev/voter prints one status line. */
static int voter_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK) {
        return status;
    }
    char line[128];
    int n = snprintf(line, sizeof line, "frame=%u A=%s B=%s\n", V.frame, V.bound[0] ? "bound" : "-", V.bound[1] ? "bound" : "-");
    int nleft = n - (int)ocb->offset;
    int nbytes = nleft < 0 ? 0 : ((int)msg->i.nbytes < nleft ? (int)msg->i.nbytes : nleft);
    if (nbytes > 0) {
        if (resmgr_msgwrite(ctp, line + ocb->offset, (size_t)nbytes, 0) == -1) {
            return errno;
        }
        ocb->offset += nbytes;
    }
    _IO_SET_READ_NBYTES(ctp, nbytes);
    return _RESMGR_NPARTS(0);
}

int main(void)
{
    dispatch_t *dpp = dispatch_create();
    if (dpp == NULL) {
        die("dispatch_create");
    }
    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max = 1;
    rattr.msg_max_size = 2048;
    resmgr_connect_funcs_t connect_funcs;
    resmgr_io_funcs_t io_funcs;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);   /* defaults for everything ... */
    io_funcs.devctl = voter_devctl;                                                           /* ... then our own handlers */
    io_funcs.read = voter_read;
    iofunc_attr_t attr;
    iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);
    if (resmgr_attach(dpp, &rattr, VOTER_PATH, _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &attr) == -1) {
        die("resmgr_attach");
    }

    /* The timer of step 1, delivering its pulse to the dispatch handle: pulse_attach() registers on_tick() for a pulse code. */
    int coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
    int code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_tick, NULL);
    if (coid == -1 || code == -1) {
        die("pulse_attach");
    }
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, SIGEV_PULSE_PRIO_INHERIT, code, 0);
    timer_t timer;
    struct itimerspec its;
    its.it_value.tv_sec = 0;
    its.it_value.tv_nsec = TICK_NS;
    its.it_interval = its.it_value;
    if (timer_create(CLOCK_MONOTONIC, &ev, &timer) == -1 || timer_settime(timer, 0, &its, NULL) == -1) {
        die("timer");
    }

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        dispatch_context_t *c2 = dispatch_block(ctp);        /* the only place we wait: timer pulses and clients */
        if (c2 == NULL) {
            if (errno == EINTR) {
                continue;
            }
            die("dispatch_block");
        }
        ctp = c2;
        dispatch_handler(ctp);
    }
}
