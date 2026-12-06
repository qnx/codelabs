/* thermostat.h - devctl commands shared by thermostatd and thermoctl. */
#ifndef THERMOSTAT_H
#define THERMOSTAT_H

#include <devctl.h>

#define THERMOSTAT_PATH "/dev/thermostat"

/* The set point is an int in tenths of a degree Celsius (215 = 21.5 C). */
#define DCMD_THERMOSTAT_GET __DIOF(_DCMD_MISC, 1, int) /* needs "read" */
#define DCMD_THERMOSTAT_SET __DIOT(_DCMD_MISC, 2, int) /* needs "set"  */

#endif
