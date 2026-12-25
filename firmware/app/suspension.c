#include "suspension.h"

#include <math.h>

#include "messages.h"

#define DEG_PER_RAD 57.2957795f

static int16_t to_counts(float n)
{
    /* Beyond the range there is no true value to send. */
    return fabsf(n) <= 32767.0f ? (int16_t)lroundf(n) : VALUE_INVALID;
}

void suspension_axle(const axle_config_t *axle, const float values[4], const bool valid[4],
                     int16_t out[2])
{
    unsigned l = axle->left - 1u, r = axle->right - 1u;
    out[0] = out[1] = VALUE_INVALID;
    if (l > 3u || r > 3u || !valid[l] || !valid[r])
        return;

    float left = values[l] * axle->mm_per_unit;
    float right = values[r] * axle->mm_per_unit;
    out[0] = to_counts((left + right) / 2.0f * HEAVE_PER_MM);
    if (axle->track_mm > 0.0f)
        out[1] = to_counts(atan2f(right - left, axle->track_mm) * DEG_PER_RAD * ROLL_PER_DEG);
}
