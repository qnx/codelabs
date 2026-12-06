/*
 * thermostatd - a minimal resource manager that serves /dev/thermostat and
 * lets the QNX security policy decide who may read or change the set point.
 *
 *   read()   "setpoint=21.5\n"                  needs thermostat:read
 *   devctl() DCMD_THERMOSTAT_GET                 needs thermostat:read (at open)
 *   devctl() DCMD_THERMOSTAT_SET                 needs thermostat:set  (every call)
 *
 * The permissions belong to a custom class declared in the policy:
 *   class thermostat { read set };
 *
 * Usage: thermostatd [-U uid:gid]
 *   -U  drop to this uid:gid after attaching /dev/thermostat
 */
#include <errno.h>
#include <grp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/slog2.h>
#include <secpol/secpol.h>
#include "thermostat.h"

static secpol_permission_t *perm_read, *perm_set;
static int setpoint = 215; /* tenths of a degree Celsius */

/* Log to slogger2 (read it with: slog2info -b thermostatd). */
static void log_init(void)
{
    slog2_buffer_set_config_t cfg = {
        .num_buffers = 1,
        .buffer_set_name = "thermostatd",
        .verbosity_level = SLOG2_INFO,
        .buffer_config = {{.buffer_name = "main", .num_pages = 4}},
    };
    slog2_buffer_t buf;
    if (slog2_register(&cfg, &buf, 0) == 0)
        slog2_set_default_buffer(buf);
}

static void logmsg(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    slog2c(NULL, 0, SLOG2_INFO, buf);
}

/* The one access check. ctp->info describes the process that sent this
 * message, including its security type; the object type is our own type. */
static int allowed(resmgr_context_t *ctp, const secpol_permission_t *perm, const char *what)
{
    if (perm != NULL && secpol_check_permission(&ctp->info, secpol_type_id(), perm) == 0)
        return 1;
    const char *type = secpol_get_type_name(NULL, ctp->info.type_id);
    logmsg("denied %s to pid %d (type %s)", what, ctp->info.pid, type ? type : "?");
    return 0;
}

static int io_open(resmgr_context_t *ctp, io_open_t *msg, RESMGR_HANDLE_T *handle, void *extra)
{
    unsigned ioflag = msg->connect.ioflag;
    if (ioflag & _IO_FLAG_WR)
        return EACCES; /* nobody writes the node: changes go through devctl */
    if ((ioflag & _IO_FLAG_RD) && !allowed(ctp, perm_read, "read"))
        return EACCES;
    return iofunc_open_default(ctp, msg, handle, extra);
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;

    char text[32];
    int len = snprintf(text, sizeof text, "setpoint=%d.%d\n", setpoint / 10, setpoint % 10);
    size_t nbytes = 0;
    if (ocb->offset < len) {
        nbytes = (size_t)(len - ocb->offset);
        if (nbytes > msg->i.nbytes)
            nbytes = msg->i.nbytes;
    }
    _IO_SET_READ_NBYTES(ctp, nbytes);
    if (nbytes == 0)
        return _RESMGR_NPARTS(0);
    SETIOV(ctp->iov, text + ocb->offset, nbytes);
    ocb->offset += nbytes;
    return _RESMGR_NPARTS(1);
}

static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_devctl_default(ctp, msg, ocb);
    if (status != _RESMGR_DEFAULT)
        return status;

    int *data = _DEVCTL_DATA(msg->i);
    switch (msg->i.dcmd) {
    case DCMD_THERMOSTAT_GET:
        /* "read" was checked when this file descriptor was opened. */
        *data = setpoint;
        memset(&msg->o, 0, sizeof msg->o);
        msg->o.nbytes = sizeof(int);
        return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o + sizeof(int));
    case DCMD_THERMOSTAT_SET:
        /* Checked on every message, not at open: a descriptor can be
         * inherited by, or passed to, a process of another type. */
        if (!allowed(ctp, perm_set, "set"))
            return EPERM;
        if (msg->i.nbytes < sizeof(int))
            return EINVAL;
        if (*data < 50 || *data > 300)
            return ERANGE; /* 5.0 .. 30.0 C */
        setpoint = *data;
        logmsg("set point %d.%d by pid %d", setpoint / 10, setpoint % 10, ctp->info.pid);
        memset(&msg->o, 0, sizeof msg->o);
        return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o);
    default:
        return ENOTTY;
    }
}

int main(int argc, char **argv)
{
    unsigned uid = 0, gid = 0;
    int opt;
    while ((opt = getopt(argc, argv, "U:")) != -1) {
        if (opt != 'U' || sscanf(optarg, "%u:%u", &uid, &gid) != 2) {
            fprintf(stderr, "usage: thermostatd [-U uid:gid]\n");
            return 1;
        }
    }

    log_init();

    /* Look the permissions up once. Keep the policy open as the default so
     * that secpol_get_type_name() can name the callers in the log. */
    uint32_t policy_id = 0;
    if (secpol_get_policy_id(&policy_id) == 0 && policy_id != 0)
        secpol_open(NULL, SECPOL_USE_AS_DEFAULT);
    perm_read = secpol_get_permission(NULL, "thermostat", "read", 0);
    perm_set = secpol_get_permission(NULL, "thermostat", "set", 0);

    dispatch_t *dpp = dispatch_create();
    if (dpp == NULL) {
        perror("thermostatd: dispatch_create");
        return 1;
    }
    static resmgr_connect_funcs_t cfuncs;
    static resmgr_io_funcs_t iofuncs;
    static iofunc_attr_t attr;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cfuncs, _RESMGR_IO_NFUNCS, &iofuncs);
    cfuncs.open = io_open;
    iofuncs.read = io_read;
    iofuncs.devctl = io_devctl;
    /* POSIX bits allow reading by everyone: the policy is the gate. */
    iofunc_attr_init(&attr, S_IFCHR | 0444, NULL, NULL);

    if (resmgr_attach(dpp, NULL, THERMOSTAT_PATH, _FTYPE_ANY, 0, &cfuncs, &iofuncs, &attr) == -1) {
        perror("thermostatd: resmgr_attach(" THERMOSTAT_PATH ")");
        return 1;
    }
    if (uid != 0 && (setgroups(0, NULL) == -1 || setgid(gid) == -1 || setuid(uid) == -1)) {
        perror("thermostatd: cannot drop root");
        return 1;
    }
    logmsg("serving %s, policy id %u", THERMOSTAT_PATH, (unsigned)policy_id);

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        if ((ctp = dispatch_block(ctp)) == NULL) {
            perror("thermostatd: dispatch_block");
            return 1;
        }
        dispatch_handler(ctp);
    }
}
