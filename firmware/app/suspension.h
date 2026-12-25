/* Heave and roll of each axle from its left and right rocker pots.
 *
 *   zL, zR = calibrated pot x mm_per_unit    wheel travel, mm, positive in bump
 *   heave  = (zL + zR) / 2                   mm, positive when the car sits lower
 *   roll   = atan((zR - zL) / track)         deg, positive when the right side is lower
 *                                            (ISO 8855, x forward, y left, z up)
 * and back again, exactly:
 *   zL = heave - track / 2 x tan(roll),  zR = heave + track / 2 x tan(roll)
 *
 * This is the chassis relative to the wheels. Tyre deflection is not in it. */
#ifndef SUSPENSION_H
#define SUSPENSION_H

#include <stdbool.h>
#include <stdint.h>

#include "app_config.h"

/* Fine steps, because the logger differentiates these into damper speeds. */
#define HEAVE_PER_MM 200.0f  /* 0.005 mm per count, up to 163 mm */
#define ROLL_PER_DEG 2000.0f /* 0.0005 deg per count, up to 16.3 deg */

/* values and valid: calibrated analog 1 to 4. out: heave and roll counts. Both are
 * VALUE_INVALID if a pot is not valid; roll alone if the track is not set. */
void suspension_axle(const axle_config_t *axle, const float values[4], const bool valid[4],
                     int16_t out[2]);

#endif
