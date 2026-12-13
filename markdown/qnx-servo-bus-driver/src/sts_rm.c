/* sts_rm.c - QNX 8.0 resource manager for a Feetech STS servo bus.
 *
 *   sts-rm [-b SPEC] [-n MAXID]
 *
 * Scans ids 1..MAXID on the bus and publishes, for each servo that answers:
 *   /dev/sts/servoN   read  -> "id=N pos=... speed=... load=... err=0x00\n"
 *                     write -> "goal 2600" | "torque 0" | "torque 1" | "2600"
 *                     devctl DCMD_STS_GET_STATE / _SET_GOAL / _SET_TORQUE
 * and /dev/sts/bus    read  -> the driver's own counters.
 *
 * The resource manager is single-threaded, so only one bus transaction is in
 * flight at any time: the bus needs no lock.
 *
 * Build (QNX SDP 8.0):  qcc -Vgcc_ntoaarch64le -Wall -Wextra -Werror -o sts-rm sts_rm.c bus.c sts.c
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef __QNXNTO__
#error "sts_rm.c is the QNX resource manager; on the host use stsctl instead"
#endif

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
/* iofunc.h before dispatch.h: it defines RESMGR_OCB_T as iofunc_ocb_t (resmgr.h would default it to void) */
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>

#include "bus.h"
#include "sts_devctl.h"

#define MAX_SERVOS 16

typedef struct {
    iofunc_attr_t attr; /* must be first: the resmgr library hands us &attr */
    uint8_t id;         /* 0 = the /dev/sts/bus node */
    char text[128];     /* last text produced for read(), so offsets stay consistent */
    size_t text_len;
} node_t;

static sts_bus_t bus;
static node_t nodes[MAX_SERVOS + 1];
static resmgr_connect_funcs_t connect_funcs;
static resmgr_io_funcs_t io_funcs;

static int errno_from(int rc) { return rc == -ETIMEDOUT ? ETIMEDOUT : EIO; }

static int render(node_t *n)
{
    if (n->id == 0) {
        n->text_len = (size_t)snprintf(n->text, sizeof(n->text),
            "tx=%lu rx=%lu timeouts=%lu retries=%lu chk_errors=%lu resync_bytes=%lu stray=%lu\n",
            bus.tx_packets, bus.rx_packets, bus.timeouts, bus.retries,
            bus.parser.chk_errors, bus.parser.resyncs, bus.stray_replies);
        return EOK;
    }
    sts_state_t st;
    int rc = sts_read_state(&bus, n->id, &st);
    if (rc < 0)
        return errno_from(rc);
    n->text_len = (size_t)snprintf(n->text, sizeof(n->text),
        "id=%u pos=%u speed=%d load=%d err=0x%02X\n", n->id, st.pos, st.speed, st.load, st.err);
    return EOK;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;

    node_t *n = (node_t *)ocb->attr;
    if (ocb->offset == 0) { /* a fresh read: ask the bus now */
        status = render(n);
        if (status != EOK)
            return status;
    }
    size_t off = (size_t)ocb->offset;
    size_t nbytes = off < n->text_len ? n->text_len - off : 0;
    if (nbytes > msg->i.nbytes)
        nbytes = msg->i.nbytes;
    ocb->offset += (off_t)nbytes;
    ocb->attr->flags |= IOFUNC_ATTR_ATIME;
    _IO_SET_READ_NBYTES(ctp, nbytes);
    if (nbytes == 0)
        return _RESMGR_NPARTS(0); /* end of file */
    MsgReply(ctp->rcvid, (long)nbytes, n->text + off, nbytes);
    return _RESMGR_NOREPLY;
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;

    node_t *n = (node_t *)ocb->attr;
    if (n->id == 0)
        return EPERM; /* the bus node is read-only */

    char buf[64];
    size_t len = _IO_WRITE_GET_NBYTES(msg);
    if (len >= sizeof(buf))
        return E2BIG;
    if (resmgr_msgget(ctp, buf, len, sizeof(msg->i)) != (ssize_t)len)
        return EIO;
    buf[len] = '\0';

    int rc;
    unsigned v;
    if (sscanf(buf, "goal %u", &v) == 1 || sscanf(buf, "%u", &v) == 1) {
        if (v > 4095u)
            return ERANGE;
        rc = sts_set_goal(&bus, n->id, (uint16_t)v);
    } else if (sscanf(buf, "torque %u", &v) == 1 && v <= 1u) {
        rc = sts_set_torque(&bus, n->id, (int)v);
    } else {
        return EINVAL;
    }
    if (rc < 0)
        return errno_from(rc);
    _IO_SET_WRITE_NBYTES(ctp, len);
    ocb->attr->flags |= IOFUNC_ATTR_MTIME | IOFUNC_ATTR_CTIME;
    return EOK;
}

static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_devctl_default(ctp, msg, ocb);
    if (status != _RESMGR_DEFAULT)
        return status;

    node_t *n = (node_t *)ocb->attr;
    if (n->id == 0)
        return ENOTTY;
    void *data = _DEVCTL_DATA(msg->i);
    size_t nbytes = 0;
    int rc;

    switch (msg->i.dcmd) {
    case DCMD_STS_GET_STATE: {
        sts_state_t st;
        rc = sts_read_state(&bus, n->id, &st);
        if (rc < 0)
            return errno_from(rc);
        sts_dc_state_t out = { st.pos, st.speed, st.load, st.err, n->id };
        memcpy(_DEVCTL_DATA(msg->o), &out, sizeof(out));
        nbytes = sizeof(out);
        break;
    }
    case DCMD_STS_SET_GOAL: {
        uint16_t goal;
        memcpy(&goal, data, sizeof(goal));
        if (goal > 4095u)
            return ERANGE;
        rc = sts_set_goal(&bus, n->id, goal);
        if (rc < 0)
            return errno_from(rc);
        break;
    }
    case DCMD_STS_SET_TORQUE: {
        uint8_t on;
        memcpy(&on, data, sizeof(on));
        rc = sts_set_torque(&bus, n->id, on ? 1 : 0);
        if (rc < 0)
            return errno_from(rc);
        break;
    }
    default:
        return ENOSYS;
    }
    memset(&msg->o, 0, sizeof(msg->o));
    msg->o.ret_val = EOK;
    msg->o.nbytes = (uint32_t)nbytes;
    return _RESMGR_PTR(ctp, &msg->o, sizeof(msg->o) + nbytes);
}

static int attach(dispatch_t *dpp, resmgr_attr_t *rattr, node_t *n, const char *path)
{
    iofunc_attr_init(&n->attr, S_IFCHR | 0666, NULL, NULL);
    if (resmgr_attach(dpp, rattr, path, _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &n->attr) == -1) {
        fprintf(stderr, "sts-rm: resmgr_attach(%s): %s\n", path, strerror(errno));
        return -1;
    }
    printf("sts-rm: %s\n", path);
    return 0;
}

int main(int argc, char **argv)
{
    const char *spec = "/dev/ser2";
    int maxid = 6, opt;
    while ((opt = getopt(argc, argv, "b:n:")) != -1) {
        if (opt == 'b')
            spec = optarg;
        else if (opt == 'n')
            maxid = atoi(optarg);
        else {
            fprintf(stderr, "usage: sts-rm [-b SPEC] [-n MAXID]\n");
            return 2;
        }
    }
    if (maxid < 1 || maxid > MAX_SERVOS)
        maxid = MAX_SERVOS;

    int rc = sts_bus_open(&bus, spec);
    if (rc < 0) {
        fprintf(stderr, "sts-rm: cannot open bus %s: %s\n", spec, strerror(-rc));
        return 1;
    }

    dispatch_t *dpp = dispatch_create();
    if (!dpp) {
        perror("sts-rm: dispatch_create");
        return 1;
    }
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.read = io_read;
    io_funcs.write = io_write;
    io_funcs.devctl = io_devctl;

    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof(rattr));
    rattr.nparts_max = 1;
    rattr.msg_max_size = 2048;

    int found = 0;
    for (int id = 1; id <= maxid; id++) {
        if (sts_ping(&bus, (uint8_t)id) != 0)
            continue;
        char path[32];
        snprintf(path, sizeof(path), "/dev/sts/servo%d", id);
        nodes[id].id = (uint8_t)id;
        if (attach(dpp, &rattr, &nodes[id], path) != 0)
            return 1;
        found++;
    }
    nodes[0].id = 0;
    if (attach(dpp, &rattr, &nodes[0], "/dev/sts/bus") != 0)
        return 1;
    printf("sts-rm: %d servo(s) on %s\n", found, spec);
    fflush(stdout);

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        ctp = dispatch_block(ctp);
        if (!ctp) {
            perror("sts-rm: dispatch_block");
            return 1;
        }
        dispatch_handler(ctp);
    }
}
