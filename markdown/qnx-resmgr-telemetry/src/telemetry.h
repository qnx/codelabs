/*
 * telemetry.h - layout of the POSIX shared-memory object shared by the
 * producer and the resource manager.
 */
#ifndef TELEMETRY_H
#define TELEMETRY_H

#include <stdint.h>
#include <stdatomic.h>

#define TM_SHM_NAME   "/telemetry"     /* appears as /dev/shmem/telemetry on QNX */
#define TM_RATE_HZ    1000u            /* producer update rate */

#define TM_MODE_BYPASS 0u
#define TM_MODE_ACTIVE 1u

typedef struct {
    uint32_t magic;                    /* TM_MAGIC when the producer is initialised */

    /* Sequence lock: odd while the producer is writing, even when stable. */
    _Atomic uint32_t seq;
    double   t_s;                      /* simulated time, seconds */
    double   freq_hz;                  /* grid frequency */
    double   power_mw;                 /* power at the point of connection */
    uint64_t ticks;                    /* number of samples produced */

    /* Producer-only diagnostics. */
    uint64_t late_ticks;               /* wake-ups later than 500 us */
    double   worst_late_us;            /* worst wake-up lateness seen */

    /* Command mailbox: written by the resource manager, read by the producer. */
    _Atomic uint32_t mode;             /* TM_MODE_* */
} tm_shm_t;

#define TM_MAGIC 0x54454C45u           /* "TELE" */

#endif
