/*
 * telemetry-rm.c - QNX resource manager exposing the shared-memory
 * measurement as files:
 *
 *   /dev/telemetry/status   read : formatted text
 *   /dev/telemetry/mode     read : "ACTIVE" | "BYPASS"
 *                           write: "ACTIVE" | "BYPASS"
 *
 * Build:  qcc -Vgcc_ntox86_64 -Wall -o telemetry-rm telemetry-rm.c
 */
/* Type the OCB argument of the io_* handlers (avoids pointer-type warnings). */
struct _iofunc_ocb;
typedef struct _iofunc_ocb iofunc_ocb_t;
#define RESMGR_OCB_T iofunc_ocb_t

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include "telemetry.h"

static tm_shm_t *S;

enum { N_STATUS, N_MODE, N_COUNT };
static const char *g_names[N_COUNT] = { "status", "mode" };
static iofunc_attr_t g_attr[N_COUNT];
static resmgr_connect_funcs_t g_cf;
static resmgr_io_funcs_t g_iof;

static tm_shm_t *shm_attach(void)
{
    int fd = shm_open(TM_SHM_NAME, O_RDWR, 0);
    if (fd == -1) { perror("shm_open (is telemetry-producer running?)"); return NULL; }
    tm_shm_t *s = mmap(NULL, sizeof *s, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (s == MAP_FAILED) { perror("mmap"); return NULL; }
    return s;
}

/* Take a consistent snapshot using the producer's sequence lock. */
static void snapshot(tm_shm_t *out)
{
    for (;;) {
        uint32_t a = atomic_load_explicit(&S->seq, memory_order_acquire);
        if (a & 1u) continue;
        out->t_s = S->t_s; out->freq_hz = S->freq_hz; out->power_mw = S->power_mw;
        out->ticks = S->ticks; out->late_ticks = S->late_ticks;
        out->worst_late_us = S->worst_late_us;
        atomic_thread_fence(memory_order_seq_cst);
        if (atomic_load_explicit(&S->seq, memory_order_acquire) == a) return;
    }
}

static const char *mode_str(void)
{
    return atomic_load(&S->mode) == TM_MODE_ACTIVE ? "ACTIVE" : "BYPASS";
}

/* Render the text for one file; returns its length. */
static int render(int which, char *buf, int cap)
{
    int n = 0;
    if (which == N_STATUS) {
        tm_shm_t v;
        snapshot(&v);
        n = snprintf(buf, (size_t)cap,
            "mode        %s\n"
            "time        %.3f s\n"
            "frequency   %.4f Hz\n"
            "power       %.2f MW\n"
            "samples     %llu\n"
            "late_ticks  %llu  worst %.1f us\n",
            mode_str(), v.t_s, v.freq_hz, v.power_mw,
            (unsigned long long)v.ticks,
            (unsigned long long)v.late_ticks, v.worst_late_us);
    } else {
        n = snprintf(buf, (size_t)cap, "%s\n", mode_str());
    }
    if (n < 0) n = 0;
    if (n > cap - 1) n = cap - 1;
    return n;
}

static int which_of(iofunc_ocb_t *ocb)
{
    for (int i = 0; i < N_COUNT; i++)
        if (ocb->attr == &g_attr[i]) return i;
    return -1;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, iofunc_ocb_t *ocb)
{
    int status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK) return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;

    char buf[512];
    int len = render(which_of(ocb), buf, (int)sizeof buf);

    off_t off = ocb->offset;
    size_t nbytes = 0;
    if (off < len) {
        nbytes = (size_t)(len - off);
        if (nbytes > msg->i.nbytes) nbytes = msg->i.nbytes;
    }
    ocb->offset += (off_t)nbytes;              /* so the next read returns EOF */
    if (nbytes) ocb->attr->flags |= IOFUNC_ATTR_ATIME;

    _IO_SET_READ_NBYTES(ctp, nbytes);
    return _RESMGR_PTR(ctp, buf + off, nbytes); /* the framework copies it out */
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, iofunc_ocb_t *ocb)
{
    int status = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (status != EOK) return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    if (which_of(ocb) != N_MODE) return EROFS;

    char in[32] = "";
    size_t n = _IO_WRITE_GET_NBYTES(msg);
    size_t take = n < sizeof in - 1 ? n : sizeof in - 1;
    if (resmgr_msgget(ctp, in, take, sizeof(msg->i)) == -1) return errno;
    in[take] = '\0';

    uint32_t m;
    if (!strncasecmp(in, "ACTIVE", 6)) m = TM_MODE_ACTIVE;
    else if (!strncasecmp(in, "BYPASS", 6)) m = TM_MODE_BYPASS;
    else return EINVAL;

    atomic_store(&S->mode, m);
    _IO_SET_WRITE_NBYTES(ctp, n);              /* tell the client everything was consumed */
    ocb->attr->flags |= IOFUNC_ATTR_MTIME | IOFUNC_ATTR_CTIME;
    return EOK;
}

int main(void)
{
    S = shm_attach();
    if (!S) return 1;

    dispatch_t *dpp = dispatch_create();
    if (!dpp) { perror("dispatch_create"); return 1; }

    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max = 1;
    rattr.msg_max_size = 4096;

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &g_cf, _RESMGR_IO_NFUNCS, &g_iof);
    g_iof.read = io_read;
    g_iof.write = io_write;

    for (int i = 0; i < N_COUNT; i++) {
        /* status: read-only for everyone. mode: owner (root) may write. */
        mode_t perms = (i == N_MODE) ? 0644 : 0444;
        iofunc_attr_init(&g_attr[i], S_IFNAM | perms, NULL, NULL);
        if (i == N_MODE && getenv("TM_MODE_GID")) {
            /* Step 7: let one group (in addition to root) write the mode file. */
            g_attr[i].gid = (gid_t)atoi(getenv("TM_MODE_GID"));
            g_attr[i].mode = S_IFNAM | 0664;
        }
        char path[64];
        snprintf(path, sizeof path, "/dev/telemetry/%s", g_names[i]);
        if (resmgr_attach(dpp, &rattr, path, _FTYPE_ANY, 0, &g_cf, &g_iof, &g_attr[i]) == -1) {
            perror(path);
            return 1;
        }
    }
    fprintf(stderr, "telemetry-rm: /dev/telemetry/{status,mode} ready\n");

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        if ((ctp = dispatch_block(ctp)) == NULL) { perror("dispatch_block"); return 1; }
        dispatch_handler(ctp);
    }
}
