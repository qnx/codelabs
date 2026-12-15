/* sensor.h: the record a reader gets from /dev/sensor/<name>. Shared by all three programs. */
#ifndef SENSOR_H
#define SENSOR_H
#include <stdint.h>

/* What read() returns: exactly one of these per call. */
typedef struct {
    uint64_t seq;      /* 0, 1, 2 ... assigned by sensor_rm in arrival order */
    int64_t  t_ns;     /* CLOCK_MONOTONIC when sensor_rm accepted the write */
    int32_t  value;    /* the raw reading the writer sent */
    int32_t  pad;
} sensor_sample_t;

/* What write() takes: one or more int32_t readings, back to back. */
#define SENSOR_WRITE_MAX 16   /* readings per write() */

#endif
