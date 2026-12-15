#define _POSIX_C_SOURCE 200809L
#define _QNX_SOURCE

#include "lab_proto.h"

#include <errno.h>
#include <libgen.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <sys/syspage.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

#define LAB_PULSE_TICK (_PULSE_CODE_MINAVAIL + 1)

typedef union {
    struct _pulse   pulse;
    lab_lane_msg_t  lane;
} lab_rx_t;

typedef struct {
    pid_t       pid;
    pid_t       old_pid;
    int32_t     scoid;
    int         parked_rcvid;
    uint64_t    state_vaddr;
    uint64_t    prev_cpu_ns;
    uint64_t    fault_cyc;
    uint32_t    last_crc;
    int32_t     last_cmd_mN;
    bool        respawning;
    bool        pending_scrub;
} lab_slot_t;

static volatile sig_atomic_t g_running = 1;
static char g_lane_bin[512] = "/tmp/lab-lane";
static lab_slot_t g_lanes[LAB_NUM_LANES];
static lab_scrub_t g_last_good_scrub = { -0.50, 20.0, -0.50, 0U, 4U };

static void on_sig(int sig) {
    (void)sig;
    g_running = 0;
}

static uint64_t monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static uint64_t cycles_to_us(uint64_t dc, uint64_t cps) {
    return (cps == 0ULL) ? 0ULL : (uint64_t)(((__uint128_t)dc * 1000000ULL) / (__uint128_t)cps);
}

static void resolve_lane_binary(const char *argv0) {
    char copy[512];
    snprintf(copy, sizeof(copy), "%s", argv0 ? argv0 : "/tmp/lab-arbiter");
    const char *dir = dirname(copy);
    char candidate[512];
    snprintf(candidate, sizeof(candidate), "%s/lab-lane", dir);
    if (access(candidate, X_OK) == 0) {
        snprintf(g_lane_bin, sizeof(g_lane_bin), "%s", candidate);
        return;
    }
    const char *fallbacks[] = { "/tmp/lab-lane", "./lab-lane", "./build/lab-lane" };
    for (size_t i = 0; i < sizeof(fallbacks) / sizeof(fallbacks[0]); i++) {
        if (access(fallbacks[i], X_OK) == 0) {
            snprintf(g_lane_bin, sizeof(g_lane_bin), "%s", fallbacks[i]);
            return;
        }
    }
}

static void write_lane_map(void) {
    char tmp_path[128];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", LAB_MAP_FILE);
    FILE *fp = fopen(tmp_path, "w");
    if (!fp) return;
    for (uint32_t i = 0; i < LAB_NUM_LANES; i++) {
        fprintf(fp, "%u %d 0x%llx\n", i, (int)g_lanes[i].pid,
                (unsigned long long)g_lanes[i].state_vaddr);
    }
    fclose(fp);
    rename(tmp_path, LAB_MAP_FILE);
}

static uint64_t query_lane_cpu_ns(pid_t pid) {
    if (pid <= 0) return 0ULL;
    int cid = ClockId(pid, 1); /* Cross-process CPU clock (needs PROCMGR_AID_XPROCESS_QUERY) */
    if (cid == -1) cid = ClockId(pid, 0);
    if (cid == -1) return 0ULL;
    struct timespec ts;
    if (clock_gettime((clockid_t)cid, &ts) == 0) {
        return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
    }
    return 0ULL;
}

static void reap_zombies_nonblocking(void) {
    int st = 0;
    while (waitpid(-1, &st, WNOHANG) > 0) {}
}

static void safe_kill_lane(uint32_t lid) {
    /* CRITICAL QNX FIX: a replica REPLY-blocked in MsgSend() cannot terminate
     * on SIGKILL until its server unblocks it or handles _PULSE_CODE_UNBLOCK.
     */
    if (g_lanes[lid].parked_rcvid != 0) {
        MsgError(g_lanes[lid].parked_rcvid, ECANCELED);
        g_lanes[lid].parked_rcvid = 0;
    }
    if (g_lanes[lid].pid > 0) {
        g_lanes[lid].old_pid = g_lanes[lid].pid;
        kill(g_lanes[lid].pid, SIGKILL);
        g_lanes[lid].pid = 0;
    }
    g_lanes[lid].scoid = -1;
    reap_zombies_nonblocking();
}

static int spawn_lane(uint32_t lid) {
    char id_str[8];
    snprintf(id_str, sizeof(id_str), "%u", lid);
    char *argv[] = { g_lane_bin, id_str, NULL };
    pid_t pid = 0;
    if (posix_spawn(&pid, g_lane_bin, NULL, NULL, argv, environ) != 0) {
        return -1;
    }
    g_lanes[lid].pid          = pid;
    g_lanes[lid].parked_rcvid = 0;
    g_lanes[lid].prev_cpu_ns  = 0ULL;
    return 0;
}

static int find_lane_by_scoid(int32_t scoid) {
    for (uint32_t i = 0; i < LAB_NUM_LANES; i++) {
        if (g_lanes[i].scoid == scoid) return (int)i;
    }
    return -1;
}

int main(int argc, char *argv[]) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IOLBF, 0);
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);

    uint64_t max_ticks  = 0ULL;
    uint64_t timeout_ns = 5000000ULL; /* Default 5 ms deadline under KVM */
    for (int a = 1; a < argc; a++) {
        if (strcmp(argv[a], "--ticks") == 0 && a + 1 < argc) {
            max_ticks = strtoull(argv[++a], NULL, 10);
        } else if (strcmp(argv[a], "--timeout-ms") == 0 && a + 1 < argc) {
            timeout_ns = strtoull(argv[++a], NULL, 10) * 1000000ULL;
        }
    }

    resolve_lane_binary(argv[0]);
    memset(g_lanes, 0, sizeof(g_lanes));
    for (uint32_t i = 0; i < LAB_NUM_LANES; i++) {
        g_lanes[i].scoid = -1;
    }

    /* Pin arbiter to CPU 0 at SCHED_FIFO priority 62 */
    ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)1U);
    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = LAB_ARBITER_PRIO;
    SchedSet(0, 0, SCHED_FIFO, &sp);

    /* Retain required abilities (including PROCMGR_AID_XPROCESS_QUERY for ClockId) */
    procmgr_ability(0,
                    PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_ALLOW | PROCMGR_AID_SPAWN,
                    PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_ALLOW | PROCMGR_AID_PUBLIC_CHANNEL,
                    PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_ALLOW | PROCMGR_AID_CHANNEL_CONNECT,
                    PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_ALLOW | PROCMGR_AID_CONNECTION,
                    PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_ALLOW | PROCMGR_AID_XPROCESS_QUERY,
                    PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_ALLOW | PROCMGR_AID_SIGNAL,
                    PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_ALLOW | PROCMGR_AID_WAIT,
                    PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_ALLOW | PROCMGR_AID_PRIORITY,
                    PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_ALLOW | PROCMGR_AID_SCHEDULE,
                    PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_ALLOW | PROCMGR_AID_TIMER,
                    PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY  | PROCMGR_AOP_LOCK | PROCMGR_AID_EOL);

    name_attach_t *attach = name_attach(NULL, LAB_CH_NAME, 0);
    if (!attach) {
        perror("name_attach");
        return EXIT_FAILURE;
    }

    for (uint32_t i = 0; i < LAB_NUM_LANES; i++) {
        if (spawn_lane(i) == -1) {
            perror("posix_spawn lab-lane");
            return EXIT_FAILURE;
        }
    }

    uint64_t cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    int self_coid = ConnectAttach(0, 0, attach->chid, _NTO_SIDE_CHANNEL, 0);
    struct sigevent tick_ev;
    SIGEV_PULSE_INIT(&tick_ev, self_coid, LAB_ARBITER_PRIO, LAB_PULSE_TICK, 0);
    timer_t timer_id;
    timer_create(CLOCK_MONOTONIC, &tick_ev, &timer_id);

    struct itimerspec it;
    memset(&it, 0, sizeof(it));
    it.it_value.tv_nsec    = 150000000L; /* 150 ms startup settle */
    it.it_interval.tv_nsec = 10000000L;  /* 10 ms = 100 Hz */
    timer_settime(timer_id, 0, &it, NULL);

    struct sigevent unblock_ev;
    SIGEV_UNBLOCK_INIT(&unblock_ev);

    uint64_t ticks = 0ULL, masked = 0ULL, heals = 0ULL, missed = 0ULL;
    printf("[ARBITER] QNX 8.0 lockstep started (CPU 0, prio %d, deadline=%llu ms)\n",
           LAB_ARBITER_PRIO, (unsigned long long)(timeout_ns / 1000000ULL));

    while (g_running) {
        lab_rx_t rx;
        struct _msg_info rinfo;
        int rcvid = MsgReceive(attach->chid, &rx, sizeof(rx), &rinfo);
        if (rcvid == -1) {
            if (errno == EINTR) continue;
            break;
        }

        if (rcvid == 0) {
            if (rx.pulse.code == _PULSE_CODE_UNBLOCK) {
                MsgError(rx.pulse.value.sival_int, EINTR);
                continue;
            }
            if (rx.pulse.code == _PULSE_CODE_DISCONNECT) {
                int lid = find_lane_by_scoid(rx.pulse.scoid);
                ConnectDetach(rx.pulse.scoid);
                if (lid >= 0) {
                    g_lanes[lid].old_pid      = g_lanes[lid].pid;
                    g_lanes[lid].scoid        = -1;
                    g_lanes[lid].parked_rcvid = 0;
                    g_lanes[lid].pid          = 0;
                    if (!g_lanes[lid].respawning) {
                        printf("[CRASH] tick=%llu Lane %u disconnected (_PULSE_CODE_DISCONNECT / SIGSEGV)\n",
                               (unsigned long long)ticks, (unsigned)lid);
                        g_lanes[lid].fault_cyc     = ClockCycles();
                        g_lanes[lid].respawning    = true;
                        g_lanes[lid].pending_scrub = true;
                        spawn_lane((uint32_t)lid);
                    }
                }
                reap_zombies_nonblocking();
                continue;
            }
            if (rx.pulse.code != LAB_PULSE_TICK) {
                continue;
            }

            /* === 100 Hz Lockstep Control Cycle === */
            reap_zombies_nonblocking();
            uint32_t expected_mask = 0U;
            uint64_t vote_t0 = ClockCycles();

            for (uint32_t i = 0; i < LAB_NUM_LANES; i++) {
                if (g_lanes[i].parked_rcvid != 0) {
                    lab_work_reply_t wrep;
                    memset(&wrep, 0, sizeof(wrep));
                    wrep.cmd       = g_lanes[i].pending_scrub ? LAB_WORK_SCRUB : LAB_WORK_STEP;
                    wrep.next_tick = g_last_good_scrub.tick + 1U;
                    wrep.has_scrub = g_lanes[i].pending_scrub ? 1U : 0U;
                    wrep.scrub     = g_last_good_scrub;

                    int trcv = g_lanes[i].parked_rcvid;
                    g_lanes[i].parked_rcvid  = 0;
                    g_lanes[i].pending_scrub = false;
                    if (MsgReply(trcv, EOK, &wrep, sizeof(wrep)) == 0) {
                        expected_mask |= (1U << i);
                    }
                }
            }
            if (expected_mask == 0U && ticks < 20ULL) {
                continue;
            }

            bool     got[LAB_NUM_LANES]     = { false, false, false };
            bool     crashed[LAB_NUM_LANES] = { false, false, false };
            int32_t  cmds[LAB_NUM_LANES]    = { 0, 0, 0 };
            uint32_t crcs[LAB_NUM_LANES]    = { 0, 0, 0 };
            lab_scrub_t snaps[LAB_NUM_LANES];
            uint32_t collected_mask = 0U;
            uint64_t deadline_ns = monotonic_ns() + timeout_ns;

            while ((collected_mask & expected_mask) != expected_mask) {
                uint64_t now_ns = monotonic_ns();
                if (now_ns >= deadline_ns) break;
                uint64_t rem_ns = deadline_ns - now_ns;

                TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, &unblock_ev, &rem_ns, NULL);
                lab_rx_t irx;
                struct _msg_info irinfo;
                int ircv = MsgReceive(attach->chid, &irx, sizeof(irx), &irinfo);
                if (ircv == -1) {
                    if (errno == ETIMEDOUT) break;
                    if (errno == EINTR) continue;
                    break;
                }
                if (ircv == 0) {
                    if (irx.pulse.code == _PULSE_CODE_UNBLOCK) {
                        MsgError(irx.pulse.value.sival_int, EINTR);
                    } else if (irx.pulse.code == _PULSE_CODE_DISCONNECT) {
                        int lid = find_lane_by_scoid(irx.pulse.scoid);
                        ConnectDetach(irx.pulse.scoid);
                        if (lid >= 0) {
                            g_lanes[lid].old_pid      = g_lanes[lid].pid;
                            g_lanes[lid].scoid        = -1;
                            g_lanes[lid].parked_rcvid = 0;
                            g_lanes[lid].pid          = 0;
                            crashed[lid]              = true;
                            collected_mask           |= (1U << lid);
                        }
                        reap_zombies_nonblocking();
                    }
                    continue;
                }
                if (irx.pulse.type == _IO_CONNECT) {
                    MsgReply(ircv, EOK, NULL, 0);
                    continue;
                }
                if (irx.pulse.type >= _IO_BASE && irx.pulse.type <= _IO_MAX) {
                    MsgError(ircv, ENOSYS);
                    continue;
                }

                uint32_t lid = irx.lane.lane_id;
                if (lid >= LAB_NUM_LANES || (g_lanes[lid].pid > 0 && (pid_t)irx.lane.pid != g_lanes[lid].pid)) {
                    MsgError(ircv, ECANCELED);
                    continue;
                }

                g_lanes[lid].scoid        = irinfo.scoid;
                g_lanes[lid].parked_rcvid = ircv;
                g_lanes[lid].pid          = (pid_t)irx.lane.pid;
                g_lanes[lid].state_vaddr  = irx.lane.state_vaddr;

                if (irx.lane.subtype == LAB_MSG_READY) {
                    g_lanes[lid].prev_cpu_ns = irx.lane.cpu_ns;
                    write_lane_map();
                    if (g_lanes[lid].respawning) {
                        uint64_t h_us = cycles_to_us(ClockCycles() - g_lanes[lid].fault_cyc, cps);
                        g_lanes[lid].respawning = false;
                        heals++;
                        printf("[HEAL] tick=%llu Lane %u respawned (pid %d -> %d) & scrubbed in %llu us | 3oo3 restored\n",
                               (unsigned long long)ticks, lid, (int)g_lanes[lid].old_pid,
                               (int)g_lanes[lid].pid, (unsigned long long)h_us);
                    }
                    continue;
                }

                if (irx.lane.subtype == LAB_MSG_RESULT && (expected_mask & (1U << lid)) != 0U) {
                    got[lid]   = true;
                    cmds[lid]  = irx.lane.cmd_mN;
                    crcs[lid]  = irx.lane.crc32c;
                    snaps[lid] = irx.lane.state;
                    g_lanes[lid].last_crc    = irx.lane.crc32c;
                    g_lanes[lid].last_cmd_mN = irx.lane.cmd_mN;
                    g_lanes[lid].prev_cpu_ns = irx.lane.cpu_ns;
                    collected_mask          |= (1U << lid);
                }
            }

            ticks++;
            int winner = -1;
            if (got[0] && got[1] && crcs[0] == crcs[1])      winner = 0;
            else if (got[0] && got[2] && crcs[0] == crcs[2]) winner = 0;
            else if (got[1] && got[2] && crcs[1] == crcs[2]) winner = 1;

            if (winner < 0) {
                missed++;
                printf("[MISS] tick=%llu no 2oo3 quorum (expected=0x%x collected=0x%x)\n",
                       (unsigned long long)ticks, expected_mask, collected_mask);
            } else {
                g_last_good_scrub = snaps[winner];
                uint64_t vote_us = cycles_to_us(ClockCycles() - vote_t0, cps);
                uint32_t bad_mask = 0U;

                for (uint32_t i = 0; i < LAB_NUM_LANES; i++) {
                    if (crashed[i]) {
                        printf("[CRASH] tick=%llu Lane %u disconnected (_PULSE_CODE_DISCONNECT / SIGSEGV)\n",
                               (unsigned long long)ticks, i);
                        bad_mask |= (1U << i);
                    } else if ((expected_mask & (1U << i)) != 0U && !got[i]) {
                        uint64_t burn = query_lane_cpu_ns(g_lanes[i].pid);
                        uint64_t dus  = (burn > g_lanes[i].prev_cpu_ns) ? ((burn - g_lanes[i].prev_cpu_ns) / 1000ULL) : 0ULL;
                        printf("[SEFI] tick=%llu Lane %u timed out >%llu ms (ClockId CPU burn=%llu us, SCHED_SPORADIC capped)\n",
                               (unsigned long long)ticks, i, (unsigned long long)(timeout_ns / 1000000ULL),
                               (unsigned long long)dus);
                        bad_mask |= (1U << i);
                    } else if (got[i] && crcs[i] != crcs[winner]) {
                        printf("[MASKED] tick=%llu Lane %u SDC rejected: raw=%d mN (crc=0x%08x) != majority=%d mN (crc=0x%08x)\n",
                               (unsigned long long)ticks, i, cmds[i], crcs[i], cmds[winner], crcs[winner]);
                        bad_mask |= (1U << i);
                    }
                }

                if (bad_mask != 0U) {
                    masked++;
                    for (uint32_t i = 0; i < LAB_NUM_LANES; i++) {
                        if ((bad_mask & (1U << i)) != 0U && !g_lanes[i].respawning) {
                            g_lanes[i].fault_cyc     = ClockCycles();
                            g_lanes[i].respawning    = true;
                            g_lanes[i].pending_scrub = true;
                            safe_kill_lane(i);
                            spawn_lane(i);
                        }
                    }
                } else if (got[0] && got[1] && got[2] && (ticks == 1ULL || (ticks % 50ULL) == 0ULL)) {
                    printf("[TICK %04llu] 3oo3 UNANIMOUS | voted=%d mN | crc=0x%08x | vote_us=%llu | L0=%d L1=%d L2=%d | masked=%llu heals=%llu missed=%llu\n",
                           (unsigned long long)ticks, cmds[winner], crcs[winner],
                           (unsigned long long)vote_us, (int)g_lanes[0].pid, (int)g_lanes[1].pid,
                           (int)g_lanes[2].pid, (unsigned long long)masked, (unsigned long long)heals,
                           (unsigned long long)missed);
                }
            }

            if (max_ticks > 0ULL && ticks >= max_ticks) {
                break;
            }
            continue;
        }

        if (rx.pulse.type == _IO_CONNECT) {
            MsgReply(rcvid, EOK, NULL, 0);
            continue;
        }
        if (rx.pulse.type >= _IO_BASE && rx.pulse.type <= _IO_MAX) {
            MsgError(rcvid, ENOSYS);
            continue;
        }

        uint32_t lid = rx.lane.lane_id;
        if (lid >= LAB_NUM_LANES || (g_lanes[lid].pid > 0 && (pid_t)rx.lane.pid != g_lanes[lid].pid)) {
            MsgError(rcvid, ECANCELED);
            continue;
        }

        g_lanes[lid].scoid        = rinfo.scoid;
        g_lanes[lid].parked_rcvid = rcvid;
        g_lanes[lid].pid          = (pid_t)rx.lane.pid;
        g_lanes[lid].state_vaddr  = rx.lane.state_vaddr;
        if (rx.lane.subtype == LAB_MSG_READY) {
            g_lanes[lid].prev_cpu_ns = rx.lane.cpu_ns;
            write_lane_map();
            if (g_lanes[lid].respawning) {
                uint64_t h_us = cycles_to_us(ClockCycles() - g_lanes[lid].fault_cyc, cps);
                g_lanes[lid].respawning = false;
                heals++;
                printf("[HEAL] tick=%llu Lane %u respawned (pid %d -> %d) & scrubbed in %llu us | 3oo3 restored\n",
                       (unsigned long long)ticks, lid, (int)g_lanes[lid].old_pid,
                       (int)g_lanes[lid].pid, (unsigned long long)h_us);
            } else if (g_lanes[0].parked_rcvid && g_lanes[1].parked_rcvid && g_lanes[2].parked_rcvid) {
                printf("[READY] All 3 lanes pinned (CPUs 1..3): L0=%d (0x%llx) L1=%d (0x%llx) L2=%d (0x%llx)\n",
                       (int)g_lanes[0].pid, (unsigned long long)g_lanes[0].state_vaddr,
                       (int)g_lanes[1].pid, (unsigned long long)g_lanes[1].state_vaddr,
                       (int)g_lanes[2].pid, (unsigned long long)g_lanes[2].state_vaddr);
            }
        } else if (rx.lane.subtype == LAB_MSG_RESULT && rx.lane.tick != g_last_good_scrub.tick) {
            g_lanes[lid].pending_scrub = true;
        }
    }

    for (uint32_t i = 0; i < LAB_NUM_LANES; i++) {
        safe_kill_lane(i);
    }
    unlink(LAB_MAP_FILE);
    timer_delete(timer_id);
    ConnectDetach(self_coid);
    name_detach(attach, 0);
    return EXIT_SUCCESS;
}
