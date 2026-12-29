#ifndef SIMDIR_H
#define SIMDIR_H

#include <stdbool.h>

/*
 * Delay PCB (pcb/simdir): delays one signal differently for the three antennas, so it seems
 * to come from a given direction. It cannot be read back.
 */

/* Direction in degrees (0 = north, clockwise) and distance between the antennas in m. False,
   and no change, if the distance needs longer delays than the PCB has (about 2.8 m). */
bool SimDirSet(double compass_deg, double antenna_dist);

/* No delays */
void SimDirOff(void);

#endif
