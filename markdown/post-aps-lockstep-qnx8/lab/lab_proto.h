#ifndef LAB_PROTO_H
#define LAB_PROTO_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LAB_NUM_LANES 3U
#define LAB_CH_NAME   "lockstep_lab_arbiter"
#define LAB_MAP_FILE  "/tmp/lab_lanes.txt"
#define LAB_MAGIC     0x54525058U /* "TRPX" */

#define LAB_MSG_READY  1U
#define LAB_MSG_RESULT 2U

#define LAB_WORK_STEP  1U
#define LAB_WORK_SCRUB 2U
#define LAB_WORK_EXIT  3U

/* QNX 8.0 post-APS containment parameters */
#define LAB_ARBITER_PRIO   62
#define LAB_SPORADIC_HIGH  55
#define LAB_SPORADIC_LOW   12
#define LAB_SPORADIC_REPL  4
#define LAB_BUDGET_NS      1500000L  /* 1.5 ms high-priority execution cap */
#define LAB_PERIOD_NS      10000000L /* 10.0 ms replenishment period */

/* Exact byte offsets inside lab_lane_state_t targeted via /proc/<pid>/as */
#define LAB_OFF_INTEG_EXP    0x07U /* double integ_x exponent MSB: 0xBF -> 0xFF */
#define LAB_MASK_INTEG_EXP   0x40U
#define LAB_OFF_GUARD_PTR    0x35U /* uint64 guard_ptr bit 47 -> non-canonical SIGSEGV */
#define LAB_MASK_GUARD_PTR   0x80U
#define LAB_OFF_FILTER_ITERS 0x3BU /* uint32 filter_iters MSB: 4 -> 0x40000004 (SEFI) */
#define LAB_MASK_FILTER_ITERS 0x40U

/* 64-byte lane execution state mapped into a dedicated anonymous page */
typedef struct {
    double            integ_x;      /* +0x00 (byte +0x07 = 0xBF for -0.50) */
    double            est_x;        /* +0x08 */
    double            est_vx;       /* +0x10 */
    uint32_t          tick;         /* +0x18 */
    uint32_t          pad0;         /* +0x1C */
    uint64_t          reserved[2];  /* +0x20..+0x2F */
    volatile uint64_t *guard_ptr;   /* +0x30 (byte +0x35 bit 47 = ASLR canary ptr) */
    volatile uint32_t filter_iters; /* +0x38 (byte +0x3B MSB = 4 normal iterations) */
    uint32_t          magic;        /* +0x3C */
} lab_lane_state_t;

_Static_assert(sizeof(lab_lane_state_t) == 64, "lab_lane_state_t must be 64 bytes");
_Static_assert(offsetof(lab_lane_state_t, integ_x) == 0x00, "integ_x offset mismatch");
_Static_assert(offsetof(lab_lane_state_t, guard_ptr) == 0x30, "guard_ptr offset mismatch");
_Static_assert(offsetof(lab_lane_state_t, filter_iters) == 0x38, "filter_iters offset mismatch");

/* ASLR-independent state snapshot exchanged during 56-byte live checkpoint scrubbing */
typedef struct {
    double   integ_x;
    double   est_x;
    double   est_vx;
    uint32_t tick;
    uint32_t filter_iters;
} lab_scrub_t;

typedef struct {
    uint16_t    type;        /* 0x00 (non-_IO message) */
    uint16_t    subtype;     /* LAB_MSG_READY | LAB_MSG_RESULT */
    uint32_t    lane_id;
    int32_t     pid;
    uint32_t    tick;
    uint64_t    state_vaddr;
    uint64_t    cpu_ns;
    int32_t     cmd_mN;
    uint32_t    crc32c;
    lab_scrub_t state;
} lab_lane_msg_t;

typedef struct {
    uint32_t    cmd;         /* LAB_WORK_* */
    uint32_t    next_tick;
    uint32_t    has_scrub;
    uint32_t    pad;
    lab_scrub_t scrub;
} lab_work_reply_t;

/* Castagnoli CRC-32C (0x82F63B78) */
static inline uint32_t lab_crc32c(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint32_t)p[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = (uint32_t)-(int32_t)(crc & 1U);
            crc = (crc >> 1) ^ (0x82F63B78U & mask);
        }
    }
    return ~crc;
}

static inline uint32_t lab_state_digest(const lab_lane_state_t *st, int32_t cmd_mN) {
    struct {
        double   integ_x;
        double   est_x;
        double   est_vx;
        uint32_t tick;
        int32_t  cmd_mN;
    } canon;
    memset(&canon, 0, sizeof(canon));
    canon.integ_x = st->integ_x;
    canon.est_x   = st->est_x;
    canon.est_vx  = st->est_vx;
    canon.tick    = st->tick;
    canon.cmd_mN  = cmd_mN;
    /* Note: ASLR pointer st->guard_ptr is intentionally excluded */
    return lab_crc32c(&canon, sizeof(canon));
}

static inline void lab_state_init(lab_lane_state_t *st, volatile uint64_t *local_guard) {
    memset(st, 0, sizeof(*st));
    st->integ_x      = -0.50; /* IEEE-754 byte +0x07 = 0xBF */
    st->est_x        = 20.0;
    st->est_vx       = -0.50;
    st->tick         = 0U;
    st->guard_ptr    = local_guard;
    st->filter_iters = 4U;
    st->magic        = LAB_MAGIC;
}

/* Purely deterministic guidance step with ZERO fault-cheat branches */
static inline int32_t lab_compute_step(lab_lane_state_t *st, uint32_t *out_crc) {
    uint64_t acc = 0ULL;
    for (uint32_t i = 0U; i < st->filter_iters; i++) {
        acc += *st->guard_ptr;
    }
    (void)acc;

    st->tick++;
    st->est_x  = 20.0 - 0.005 * (double)(st->tick % 2000U);
    st->est_vx = -0.50 - 0.001 * (double)(st->tick % 100U);

    /* Nominal integ_x == -0.50 -> thrust_n == -10.0 N (-10000 mN).
     * When /proc/<pid>/as XORs +0x07 (0xBF -> 0xFF), integ_x becomes ~ -9e307,
     * saturating actuator output cleanly to +50.0 N (+50000 mN) hard-over.
     */
    double thrust_n = -10.0 + (-0.50 - st->integ_x) * 4.0;
    if (!isfinite(thrust_n)) {
        thrust_n = signbit(thrust_n) ? -50.0 : 50.0;
    } else if (thrust_n > 50.0) {
        thrust_n = 50.0;
    } else if (thrust_n < -50.0) {
        thrust_n = -50.0;
    }

    int32_t cmd_mN = (int32_t)llround(thrust_n * 1000.0);
    *out_crc = lab_state_digest(st, cmd_mN);
    return cmd_mN;
}

#ifdef __cplusplus
}
#endif

#endif /* LAB_PROTO_H */
