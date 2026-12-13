/* sts_devctl.h - devctl() commands understood by sts-rm (QNX only).
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef STS_DEVCTL_H
#define STS_DEVCTL_H

#include <stdint.h>
#include <devctl.h>

typedef struct {
    uint16_t pos;   /* present position, ticks 0..4095 */
    int16_t speed;  /* ticks/s */
    int16_t load;   /* per-mille of max */
    uint8_t err;    /* servo ERR byte */
    uint8_t id;
} sts_dc_state_t;

#define DCMD_STS_GET_STATE  __DIOF(_DCMD_MISC, 0x51, sts_dc_state_t) /* driver -> client */
#define DCMD_STS_SET_GOAL   __DIOT(_DCMD_MISC, 0x52, uint16_t)       /* client -> driver */
#define DCMD_STS_SET_TORQUE __DIOT(_DCMD_MISC, 0x53, uint8_t)        /* client -> driver */

#endif /* STS_DEVCTL_H */
