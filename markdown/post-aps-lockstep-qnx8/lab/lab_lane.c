#define _POSIX_C_SOURCE 200809L
#define _QNX_SOURCE

#include "lab_proto.h"

#include <errno.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t g_running = 1;
static volatile uint64_t g_local_guard = 0xCAFEBABE12345678ULL;

static void on_sig(int sig) {
    (void)sig;
    g_running = 0;
}

static uint64_t read_thread_cpu_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0) {
        return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
    }
    return 0ULL;
}

int main(int argc, char *argv[]) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <lane_id 0..2>\n", argv[0]);
        return EXIT_FAILURE;
    }

    uint32_t lane_id = (uint32_t)strtoul(argv[1], NULL, 10);
    if (lane_id >= LAB_NUM_LANES) {
        fprintf(stderr, "Invalid lane_id %u\n", lane_id);
        return EXIT_FAILURE;
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);

    /* Disable slow core-dump file writes so SIGSEGV closes the IPC channel immediately */
    struct rlimit rl = { 0, 0 };
    setrlimit(RLIMIT_CORE, &rl);

    /* Allocate 64-byte state in its own anonymous page for clean /proc/<pid>/as injection */
    void *page = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (page == MAP_FAILED) {
        perror("mmap");
        return EXIT_FAILURE;
    }
    lab_lane_state_t *st = (lab_lane_state_t *)page;
    lab_state_init(st, &g_local_guard);

    /* Pin Lane 0/1/2 onto CPU 1/2/3 (pass runmask BY VALUE cast to void *) */
    unsigned runmask = (1U << (1U + lane_id));
    ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)runmask);

    /* Post-APS containment: SCHED_SPORADIC caps runaway SEFIs at 1.5 ms per 10 ms */
    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority               = LAB_SPORADIC_HIGH;
    sp.sched_ss_low_priority        = LAB_SPORADIC_LOW;
    sp.sched_ss_max_repl            = LAB_SPORADIC_REPL;
    sp.sched_ss_init_budget.tv_sec  = 0;
    sp.sched_ss_init_budget.tv_nsec = LAB_BUDGET_NS;
    sp.sched_ss_repl_period.tv_sec  = 0;
    sp.sched_ss_repl_period.tv_nsec = LAB_PERIOD_NS;
    if (SchedSet(0, 0, SCHED_SPORADIC, &sp) == -1) {
        sp.sched_priority = LAB_SPORADIC_HIGH;
        SchedSet(0, 0, SCHED_FIFO, &sp);
    }

    int coid = -1;
    for (int tries = 0; tries < 200 && g_running; tries++) {
        coid = name_open(LAB_CH_NAME, 0);
        if (coid != -1) break;
        struct timespec slp = { 0, 20000000L };
        nanosleep(&slp, NULL);
    }
    if (coid == -1) {
        perror("name_open");
        munmap(page, 4096);
        return EXIT_FAILURE;
    }

    /* Drop all unneeded abilities after connecting solely to the arbiter channel */
    procmgr_ability(0,
                    PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_EOL);

    lab_lane_msg_t msg;
    lab_work_reply_t work;
    memset(&msg, 0, sizeof(msg));
    msg.type        = 0x00;
    msg.subtype     = LAB_MSG_READY;
    msg.lane_id     = lane_id;
    msg.pid         = (int32_t)getpid();
    msg.tick        = st->tick;
    msg.state_vaddr = (uint64_t)(uintptr_t)st;
    msg.cpu_ns      = read_thread_cpu_ns();
    msg.state.integ_x      = st->integ_x;
    msg.state.est_x        = st->est_x;
    msg.state.est_vx       = st->est_vx;
    msg.state.tick         = st->tick;
    msg.state.filter_iters = st->filter_iters;

    while (g_running) {
        memset(&work, 0, sizeof(work));
        if (MsgSend(coid, &msg, sizeof(msg), &work, sizeof(work)) == -1) {
            break;
        }
        if (work.cmd == LAB_WORK_EXIT) {
            break;
        }

        if (work.has_scrub != 0U || work.cmd == LAB_WORK_SCRUB) {
            st->integ_x      = work.scrub.integ_x;
            st->est_x        = work.scrub.est_x;
            st->est_vx       = work.scrub.est_vx;
            st->tick         = work.scrub.tick;
            st->filter_iters = 4U;
            st->guard_ptr    = &g_local_guard; /* Rebind ASLR-local pointer */
        }

        uint32_t crc = 0U;
        int32_t cmd_mN = lab_compute_step(st, &crc);

        memset(&msg, 0, sizeof(msg));
        msg.type               = 0x00;
        msg.subtype            = LAB_MSG_RESULT;
        msg.lane_id            = lane_id;
        msg.pid                = (int32_t)getpid();
        msg.tick               = st->tick;
        msg.state_vaddr        = (uint64_t)(uintptr_t)st;
        msg.cpu_ns             = read_thread_cpu_ns();
        msg.cmd_mN             = cmd_mN;
        msg.crc32c             = crc;
        msg.state.integ_x      = st->integ_x;
        msg.state.est_x        = st->est_x;
        msg.state.est_vx       = st->est_vx;
        msg.state.tick         = st->tick;
        msg.state.filter_iters = st->filter_iters;
    }

    name_close(coid);
    munmap(page, 4096);
    return EXIT_SUCCESS;
}
