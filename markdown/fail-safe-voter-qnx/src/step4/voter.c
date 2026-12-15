/* Step 4: detect a client's death in io_close_ocb(), and latch the fail-safe state until an operator acknowledges it.
 *
 * (Step 3: two voting clients. The voter pulses each client at the start of a frame; each client votes for that frame; at the next
 * frame the voter compares the two votes. This first version keeps only the LATEST vote of each client: see what is wrong with it.
 *
 * Step 2: a resource manager. /dev/voter is a path in the QNX path space; open() on it connects a client to us,
 * and devctl() sends it a typed command. The 50 ms timer of step 1 now delivers its pulse to the resource manager's own
 * dispatch handle, so one loop serves both the timer and the clients.) */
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
    voter_vote_t latest[NCLIENTS];      /* the latest vote of A and of B, whatever frame it was for */
    int          have[NCLIENTS];
    void        *bound[NCLIENTS];       /* the open() (the OCB) that said HELLO as A or B */
    int          coid[NCLIENTS];        /* our connection to each client's channel, for frame pulses */
    int          warned[NCLIENTS];      /* a pulse to this client failed (reported once) */
    int          applied;               /* what the voter outputs: VOTE_GO or VOTE_STOP */
    const char  *reason;                /* why it is STOP: "-" if it is not */
    const char  *latched;               /* NULL, or the reason of a fault that keeps the output at STOP until an ACK */
} V = { .coid = { -1, -1 }, .applied = VOTE_STOP, .reason = "NO_VOTE" };

static void die(const char *what)
{
    fprintf(stderr, "voter: %s: %s\n", what, strerror(errno));
    exit(1);
}

static void set_output(int applied, const char *reason)
{
    if (applied != V.applied || strcmp(reason, V.reason) != 0) {         /* print only when something changes */
        printf("voter: frame %u: applied=%s reason=%s\n", V.frame, applied == VOTE_GO ? "GO" : "STOP", reason);
        fflush(stdout);
    }
    V.applied = applied;
    V.reason = reason;
}

/* A fault is latched: the output stays STOP, with the reason of the first fault, until someone acknowledges it. */
static void latch(const char *reason)
{
    if (V.latched == NULL) {
        V.latched = reason;
    }
    set_output(VOTE_STOP, V.latched);
}

/* Every frame: compare the two latest votes, then tell the clients that a new frame has started. */
static int on_tick(message_context_t *ctp, int code, unsigned flags, void *handle)
{
    (void)ctp; (void)code; (void)flags; (void)handle;
    if (V.latched != NULL) {
        set_output(VOTE_STOP, V.latched);
    } else if (!V.have[0] || !V.have[1]) {
        set_output(VOTE_STOP, "NO_VOTE");
    } else if (V.latest[0].value != V.latest[1].value) {
        set_output(VOTE_STOP, "MISMATCH");
    } else {
        set_output((int)V.latest[0].value, "-");
    }
    V.frame++;
    for (int c = 0; c < NCLIENTS; c++) {
        if (V.coid[c] != -1 && MsgSendPulse(V.coid[c], SIGEV_PULSE_PRIO_INHERIT, PULSE_FRAME, (int)V.frame) == -1 && !V.warned[c]) {
            V.warned[c] = 1;                                 /* EPERM here means: not the same user, and no CONNECTION ability */
            printf("voter: frame %u: pulse to client %c failed: %s\n", V.frame, 'A' + c, strerror(errno));
            fflush(stdout);
        }
    }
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
        int coid = ConnectAttach(0, h.pid, h.chid, _NTO_SIDE_CHANNEL, 0);   /* a connection to the client's channel */
        if (coid == -1) {
            return errno;
        }
        V.bound[h.channel] = ocb;
        V.coid[h.channel] = coid;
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

/* io_close_ocb() runs when a client's open() ends for ANY reason: close(), exit() or SIGKILL, because the kernel closes
 * the dead process's connections and the resource manager is told. This is how a dead client is noticed at once. */
static int voter_close_ocb(resmgr_context_t *ctp, void *reserved, RESMGR_OCB_T *ocb)
{
    for (int c = 0; c < NCLIENTS; c++) {
        if (V.bound[c] == ocb) {
            V.bound[c] = NULL;
            V.have[c] = 0;
            if (V.coid[c] != -1) {
                ConnectDetach(V.coid[c]);
                V.coid[c] = -1;
            }
            V.warned[c] = 0;
            latch("CHANNEL_LOST");                           /* STOP now, in this frame */
        }
    }
    return iofunc_close_ocb_default(ctp, reserved, ocb);
}

/* echo ack > /dev/voter clears a latched fault, but only when both clients are present again. */
static int voter_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (status != EOK) {
        return status;
    }
    char text[16] = "";
    int nbytes = (int)msg->i.nbytes < (int)sizeof text - 1 ? (int)msg->i.nbytes : (int)sizeof text - 1;
    if (resmgr_msgread(ctp, text, (size_t)nbytes, sizeof msg->i) == -1) {
        return errno;
    }
    if (strncmp(text, "ack", 3) == 0) {
        if (!V.bound[0] || !V.bound[1]) {
            return EBUSY;
        }
        V.latched = NULL;
        V.have[0] = V.have[1] = 0;                           /* wait for fresh votes */
        printf("voter: frame %u: ACK\n", V.frame);
        fflush(stdout);
    }
    _IO_SET_WRITE_NBYTES(ctp, msg->i.nbytes);
    return _RESMGR_NPARTS(0);
}

/* cat /dev/voter prints one status line. */
static int voter_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK) {
        return status;
    }
    char line[160];
    int n = snprintf(line, sizeof line, "frame=%u applied=%s reason=%s lastvote A=%u:%s B=%u:%s\n", V.frame, V.applied == VOTE_GO ? "GO" : "STOP", V.reason,
                     V.latest[0].frame, V.have[0] ? (V.latest[0].value == VOTE_GO ? "GO" : "STOP") : "-",
                     V.latest[1].frame, V.have[1] ? (V.latest[1].value == VOTE_GO ? "GO" : "STOP") : "-");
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
    io_funcs.write = voter_write;
    io_funcs.close_ocb = voter_close_ocb;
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
