/*
 * producer.c - simulated grid measurement written into shared memory at 1 kHz
 * by a SCHED_FIFO thread pinned to one CPU, on high-resolution timers.
 *
 * Build:  qcc -Vgcc_ntox86_64 -Wall -o telemetry-producer producer.c
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <sys/stat.h>

#include "telemetry.h"

#define RT_PRIO        50              /* SCHED_FIFO priority of the sampling thread */
#define RT_CPU_MASK    0x2u            /* run only on CPU 1 (bit 1) */
#define TIMER_TOL_NS   10000u          /* 10 us timer tolerance */

static tm_shm_t *shm_create(void)
{
    int fd = shm_open(TM_SHM_NAME, O_RDWR | O_CREAT, 0644);
    if (fd == -1) { perror("shm_open"); return NULL; }
    if (ftruncate(fd, sizeof(tm_shm_t)) == -1) { perror("ftruncate"); close(fd); return NULL; }
    tm_shm_t *s = mmap(NULL, sizeof *s, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);                          /* the mapping stays valid */
    if (s == MAP_FAILED) { perror("mmap"); return NULL; }
    memset(s, 0, sizeof *s);
    atomic_store(&s->mode, TM_MODE_ACTIVE);
    s->magic = TM_MAGIC;
    return s;
}

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

/* Publish one sample using the sequence lock (single writer). */
static void publish(tm_shm_t *s, double t, double f, double p)
{
    uint32_t q = atomic_load_explicit(&s->seq, memory_order_relaxed);
    atomic_store_explicit(&s->seq, q + 1, memory_order_release);   /* odd: writing */
    atomic_thread_fence(memory_order_seq_cst);
    s->t_s = t;
    s->freq_hz = f;
    s->power_mw = p;
    s->ticks++;
    atomic_thread_fence(memory_order_seq_cst);
    atomic_store_explicit(&s->seq, q + 2, memory_order_release);   /* even: stable */
}

int main(void)
{
    /* 1. High-resolution timers. QNX 8.0 has no ClockPeriod(); timer
     *    coalescing is controlled per process through the tolerance. */
    _Uint64t tol = TIMER_TOL_NS, old = 0;
    if (procmgr_timer_tolerance(0, &tol, &old) == -1)
        fprintf(stderr, "procmgr_timer_tolerance: %s\n", strerror(errno));
    else
        fprintf(stderr, "timer tolerance %llu ns (was %llu ns)\n",
                (unsigned long long)tol, (unsigned long long)old);

    /* 2. Real-time scheduling for this thread: FIFO, own CPU. */
    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = RT_PRIO;
    int r = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    if (r) fprintf(stderr, "SCHED_FIFO %d refused: %s (run as root)\n", RT_PRIO, strerror(r));
    if (ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)RT_CPU_MASK) == -1)
        fprintf(stderr, "runmask 0x%x refused: %s\n", RT_CPU_MASK, strerror(errno));

    tm_shm_t *s = shm_create();
    if (!s) return 1;

    const double dt = 1.0 / (double)TM_RATE_HZ;
    const double t0 = now_s() + dt;
    uint64_t n = 0;
    fprintf(stderr, "producer: %u Hz, /dev/shmem%s\n", TM_RATE_HZ, TM_SHM_NAME);

    for (;;) {
        /* 3. Sleep until an absolute deadline: no drift accumulates. */
        double due = t0 + (double)n * dt;
        struct timespec ts;
        ts.tv_sec = (time_t)due;
        ts.tv_nsec = (long)((due - (double)ts.tv_sec) * 1e9);
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) { }

        double late_us = (now_s() - due) * 1e6;
        if (late_us > s->worst_late_us) s->worst_late_us = late_us;
        if (late_us > 500.0) s->late_ticks++;

        /* 4. Simulate. In ACTIVE mode a "controller" damps the oscillation. */
        double t = (double)n * dt;
        double damp = atomic_load(&s->mode) == TM_MODE_ACTIVE ? 0.2 : 1.0;
        double osc = sin(2.0 * M_PI * 0.4 * t);
        double f = 60.0 + 0.08 * damp * osc;
        double p = 100.0 + 12.0 * damp * osc;
        publish(s, t, f, p);
        n++;
    }
}
