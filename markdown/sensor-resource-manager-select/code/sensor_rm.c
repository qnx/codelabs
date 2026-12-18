/* sensor_rm.c: a QNX 8.0 resource manager. One device per name on the command line,
 *   /dev/sensor/<name>
 * A writer pushes int32_t readings in with write(). Any number of readers get every reading
 * after their open() through read() (blocking or O_NONBLOCK) or wait for it with select()/poll().
 *
 *   usage: sensor_rm [-p prio] [-w writer_uid] name [name ...]      (start it as root)
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* Our own per-open data. This must be defined before <sys/iofunc.h> is included. */
struct sensor_ocb;
#define IOFUNC_OCB_T struct sensor_ocb
/* The thread pool hands dispatch_context_t objects to its callbacks (before <sys/dispatch.h>). */
#define THREAD_POOL_PARAM_T dispatch_context_t
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/neutrino.h>
#include <sys/resmgr.h>

#include "sensor.h"

#define RING 64                       /* samples kept per device */

typedef struct sensor_dev sensor_dev_t;

typedef struct sensor_ocb {           /* one per open() */
    iofunc_ocb_t       hdr;           /* must be first */
    sensor_dev_t      *dev;
    uint64_t           cursor;        /* next sequence number this reader will get */
    int                parked;        /* a blocking read() is waiting for data */
    rcvid_t            rcvid;         /* ... and this is its client, to MsgReply() later */
    struct sensor_ocb *next;          /* all open descriptors of this device */
    int                linked;        /* still on dev->ocbs (guarded by the attr lock) */
} sensor_ocb_t;

struct sensor_dev {                   /* one per device path */
    iofunc_attr_t    attr;            /* must be first */
    iofunc_notify_t  notify[3];       /* select()/poll() arming: input, output, out-of-band */
    sensor_sample_t  ring[RING];
    uint64_t         head;            /* sequence number of the next sample to be written */
    int              writer_open;
    sensor_ocb_t    *ocbs;
};

static uid_t g_writer_uid = 1001;
static resmgr_connect_funcs_t g_connect;
static resmgr_io_funcs_t      g_io;
static iofunc_funcs_t         g_ocb_funcs;
static iofunc_mount_t         g_mount;

static int64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

/* ---- OCB life cycle ------------------------------------------------------------------ */

static sensor_ocb_t *ocb_calloc(resmgr_context_t *ctp, sensor_dev_t *dev)
{
    (void)ctp;
    sensor_ocb_t *o = calloc(1, sizeof *o);
    if (!o) return NULL;
    o->dev = dev;
    o->cursor = dev->head;            /* a reader sees what is written after its open() */
    o->next = dev->ocbs;              /* called from iofunc_open_default(): attr lock held */
    dev->ocbs = o;
    o->linked = 1;
    return o;
}

/* Every walk or change of dev->ocbs holds the attr lock. */
static void ocb_unlink(sensor_ocb_t *o)
{
    for (sensor_ocb_t **p = &o->dev->ocbs; *p; p = &(*p)->next)
        if (*p == o) { *p = o->next; break; }
    o->linked = 0;
}

static void ocb_free(sensor_ocb_t *o)
{
    /* A normal close already unlinked it under the lock (sensor_close_ocb). Still linked
     * means a failed open, which runs inside sensor_open() with the attr lock held. */
    if (o->linked) ocb_unlink(o);
    free(o);
}

/* ---- permission check: io_open -------------------------------------------------------- */

static int sensor_open(resmgr_context_t *ctp, io_open_t *msg, sensor_dev_t *dev, void *extra)
{
    int wants_write = (msg->connect.ioflag & _IO_FLAG_WR) != 0;
    int rc;

    iofunc_attr_lock(&dev->attr);
    if (wants_write) {
        /* iofunc already checked the mode bits against the caller. We add two rules it does
         * not know: root is NOT enough on its own to be a second writer, and only the
         * configured uid (or root) may write at all. */
        struct _client_info ci;
        if ((rc = iofunc_client_info(ctp, 0, &ci)) != EOK) goto out;
        uid_t euid = ci.cred.euid;
        if (euid != g_writer_uid && euid != 0) { rc = EACCES; goto out; }
        if (dev->writer_open)                  { rc = EBUSY;  goto out; }
    }
    rc = iofunc_open_default(ctp, msg, &dev->attr, extra);
    if (rc == EOK && wants_write) dev->writer_open = 1;
out:
    iofunc_attr_unlock(&dev->attr);
    return rc;
}

static int sensor_close_ocb(resmgr_context_t *ctp, void *reserved, sensor_ocb_t *ocb)
{
    sensor_dev_t *dev = ocb->dev;
    iofunc_attr_lock(&dev->attr);
    if (ocb->hdr.ioflag & _IO_FLAG_WR) dev->writer_open = 0;
    iofunc_notify_remove(ctp, dev->notify);   /* drop this client's select() arming */
    ocb_unlink(ocb);                          /* off the list before the lock drops */
    iofunc_attr_unlock(&dev->attr);
    return iofunc_close_ocb_default(ctp, reserved, &ocb->hdr);   /* calls ocb_free */
}

/* A client stuck in a parked read() was signalled: give it EINTR instead of leaving it hung. */
static int sensor_unblock(resmgr_context_t *ctp, io_pulse_t *msg, sensor_ocb_t *ocb)
{
    sensor_dev_t *dev = ocb->dev;
    iofunc_attr_lock(&dev->attr);
    for (sensor_ocb_t *o = dev->ocbs; o; o = o->next)
        if (o->parked && o->rcvid == ctp->rcvid) {
            o->parked = 0;
            MsgError(ctp->rcvid, EINTR);
            iofunc_attr_unlock(&dev->attr);
            return _RESMGR_NOREPLY;
        }
    iofunc_attr_unlock(&dev->attr);
    return iofunc_unblock_default(ctp, msg, &ocb->hdr);
}

/* ---- read ---------------------------------------------------------------------------- */

/* Copy this reader's next sample out. dev lock held. Returns 1 if there was one. */
static int next_sample(sensor_ocb_t *o, sensor_sample_t *out)
{
    sensor_dev_t *dev = o->dev;
    if (o->cursor + RING < dev->head) o->cursor = dev->head - RING;   /* overrun: skip ahead */
    if (o->cursor >= dev->head) return 0;
    *out = dev->ring[o->cursor % RING];
    o->cursor++;
    return 1;
}

static int sensor_read(resmgr_context_t *ctp, io_read_t *msg, sensor_ocb_t *ocb)
{
    sensor_dev_t *dev = ocb->dev;
    sensor_sample_t s;
    int rc;

    if ((rc = iofunc_read_verify(ctp, msg, &ocb->hdr, NULL)) != EOK) return rc;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    if (msg->i.nbytes < sizeof s) return EINVAL;          /* one whole sample per read */

    iofunc_attr_lock(&dev->attr);
    if (next_sample(ocb, &s)) {
        iofunc_attr_unlock(&dev->attr);
        /* Reply by hand: a pointer to our stack must not outlive this function. */
        MsgReply(ctp->rcvid, sizeof s, &s, sizeof s);
        return _RESMGR_NOREPLY;
    }
    if (ocb->hdr.ioflag & O_NONBLOCK) { iofunc_attr_unlock(&dev->attr); return EAGAIN; }
    if (ocb->parked)                  { iofunc_attr_unlock(&dev->attr); return EBUSY; }
    ocb->parked = 1;                  /* no reply: the client stays blocked until a write */
    ocb->rcvid = ctp->rcvid;
    iofunc_attr_unlock(&dev->attr);
    return _RESMGR_NOREPLY;
}

/* ---- write --------------------------------------------------------------------------- */

static int sensor_write(resmgr_context_t *ctp, io_write_t *msg, sensor_ocb_t *ocb)
{
    sensor_dev_t *dev = ocb->dev;
    int32_t vals[SENSOR_WRITE_MAX];
    int rc;

    if ((rc = iofunc_write_verify(ctp, msg, &ocb->hdr, NULL)) != EOK) return rc;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    size_t nbytes = msg->i.nbytes;
    if (nbytes == 0 || nbytes % sizeof vals[0] || nbytes > sizeof vals) return EINVAL;
    if (resmgr_msgread(ctp, vals, nbytes, sizeof msg->i) != (ssize_t)nbytes) return EIO;
    size_t n = nbytes / sizeof vals[0];

    iofunc_attr_lock(&dev->attr);
    for (size_t i = 0; i < n; i++) {
        sensor_sample_t *s = &dev->ring[dev->head % RING];
        s->seq = dev->head;
        s->t_ns = now_ns();
        s->value = vals[i];
        s->pad = 0;
        dev->head++;
    }
    /* Hand data straight to readers parked in a blocking read(). */
    for (sensor_ocb_t *o = dev->ocbs; o; o = o->next) {
        sensor_sample_t s;
        if (o->parked && next_sample(o, &s)) {
            o->parked = 0;
            MsgReply(o->rcvid, sizeof s, &s, sizeof s);
        }
    }
    /* Wake every select()/poll() reader that armed input notification. */
#ifdef STRICT_BUG
    /* THE BUG (see the codelab): "strict" only notifies entries armed through the descriptor
     * that ctp belongs to. ctp is the WRITER's descriptor, so no reader is ever woken. */
    iofunc_notify_trigger_strict(ctp, dev->notify, (int)n, IOFUNC_NOTIFY_INPUT);
#else
    iofunc_notify_trigger(dev->notify, (int)n, IOFUNC_NOTIFY_INPUT);
#endif
    iofunc_attr_unlock(&dev->attr);

    _IO_SET_WRITE_NBYTES(ctp, nbytes);
    return _RESMGR_NPARTS(0);
}

/* ---- select()/poll(): _IO_NOTIFY ------------------------------------------------------- */

static int sensor_notify(resmgr_context_t *ctp, io_notify_t *msg, sensor_ocb_t *ocb)
{
    sensor_dev_t *dev = ocb->dev;
    int trig = 0, rc;

    iofunc_attr_lock(&dev->attr);
    /* Which conditions are true right now? iofunc_notify() answers immediately if one of the
     * requested ones is in this mask; otherwise it arms the entry for iofunc_notify_trigger(). */
    if ((ocb->hdr.ioflag & _IO_FLAG_RD) && ocb->cursor < dev->head) trig |= _NOTIFY_COND_INPUT;
    if (ocb->hdr.ioflag & _IO_FLAG_WR) trig |= _NOTIFY_COND_OUTPUT;   /* writes never block */
    rc = iofunc_notify(ctp, msg, dev->notify, trig, NULL, NULL);
    iofunc_attr_unlock(&dev->attr);
    return rc;
}

/* ---- main ---------------------------------------------------------------------------- */

int main(int argc, char **argv)
{
    int prio = 50, c;
    while ((c = getopt(argc, argv, "p:w:")) != -1) {
        if (c == 'p') prio = atoi(optarg);
        else if (c == 'w') g_writer_uid = (uid_t)atoi(optarg);
        else return 2;
    }
    if (optind >= argc) { fprintf(stderr, "usage: sensor_rm [-p prio] [-w uid] name...\n"); return 2; }

    /* Run the main thread, and so the first pool thread, at a fixed priority. */
    struct sched_param sp = { .sched_priority = prio };
    if ((errno = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp)) != EOK) {
        perror("sensor_rm: pthread_setschedparam"); return 1;
    }

    /* Our own channel instead of dispatch_create()'s: FIXED_PRIORITY stops a receiving thread from taking its
     * client's priority, so every handler runs at prio. DISCONNECT and UNBLOCK are what dispatch_create() asks
     * for (close pulses, and the unblock pulse sensor_unblock answers). */
    int chid = ChannelCreate(_NTO_CHF_FIXED_PRIORITY | _NTO_CHF_DISCONNECT | _NTO_CHF_UNBLOCK);
    if (chid == -1) { perror("sensor_rm: ChannelCreate"); return 1; }
    dispatch_t *dpp = dispatch_create_channel(chid, 0);
    if (!dpp) { perror("sensor_rm: dispatch_create_channel"); return 1; }

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &g_connect, _RESMGR_IO_NFUNCS, &g_io);
    g_connect.open     = (void *)sensor_open;
    g_io.read          = (void *)sensor_read;
    g_io.write         = (void *)sensor_write;
    g_io.notify        = (void *)sensor_notify;
    g_io.close_ocb     = (void *)sensor_close_ocb;
    g_io.unblock       = (void *)sensor_unblock;

    /* Ask iofunc to call our ocb_calloc/ocb_free so every open() gets a sensor_ocb_t. */
    g_ocb_funcs.nfuncs     = _IOFUNC_NFUNCS;
    g_ocb_funcs.ocb_calloc = (void *)ocb_calloc;
    g_ocb_funcs.ocb_free   = (void *)ocb_free;
    g_mount.funcs = &g_ocb_funcs;

    for (int i = optind; i < argc; i++) {
        char path[128];
        snprintf(path, sizeof path, "/dev/sensor/%s", argv[i]);
        sensor_dev_t *dev = calloc(1, sizeof *dev);
        if (!dev) return 1;
        iofunc_attr_init(&dev->attr, S_IFCHR | 0644, NULL, NULL);   /* rw owner, r others */
        dev->attr.uid = g_writer_uid;
        dev->attr.mount = &g_mount;

        resmgr_attr_t rattr;
        memset(&rattr, 0, sizeof rattr);
        rattr.nparts_max = 1;
        rattr.msg_max_size = 4096;
        if (resmgr_attach(dpp, &rattr, path, _FTYPE_ANY, 0, &g_connect, &g_io, &dev->attr) == -1) {
            fprintf(stderr, "sensor_rm: resmgr_attach %s: %s\n", path, strerror(errno));
            return 1;
        }
    }

    /* A small pool of handler threads, all at the same fixed priority. */
    pthread_attr_t pattr;
    pthread_attr_init(&pattr);
    pthread_attr_setinheritsched(&pattr, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&pattr, SCHED_FIFO);
    pthread_attr_setschedparam(&pattr, &sp);

    thread_pool_attr_t pool;
    memset(&pool, 0, sizeof pool);
    pool.handle        = dpp;
    pool.context_alloc = dispatch_context_alloc;
    pool.block_func    = dispatch_block;
    pool.unblock_func  = dispatch_unblock;
    pool.handler_func  = dispatch_handler;
    pool.context_free  = dispatch_context_free;
    pool.attr          = &pattr;
    pool.lo_water      = 2;
    pool.hi_water      = 4;
    pool.increment     = 1;
    pool.maximum       = 8;
    pool.tid_name      = "sensor_rm";
    thread_pool_t *tp = thread_pool_create(&pool, POOL_FLAG_EXIT_SELF);
    if (!tp) { perror("sensor_rm: thread_pool_create"); return 1; }

    printf("sensor_rm: %d device(s) under /dev/sensor, SCHED_FIFO %d, writer uid %d\n",
           argc - optind, prio, (int)g_writer_uid);
    fflush(stdout);
    thread_pool_start(tp);            /* does not return */
    return 0;
}
