#include "freq.h"

float freq_update(freq_t *f, uint32_t timer_hz, uint32_t edges, uint32_t last, uint32_t now)
{
    if (edges) {
        if (f->have_ref)
            f->period = (last - f->ref) / edges;
        else
            f->period = 0; /* the first edge alone gives no period */
        f->ref = last;
        f->have_ref = true;
        if (f->period)
            return (float)timer_hz / (float)f->period;
        return 0.0f;
    }
    if (!f->have_ref)
        return 0.0f;

    uint32_t silent = now - f->ref;
    if (silent > timer_hz / 2u) {
        f->have_ref = false;
        f->period = 0;
        return 0.0f;
    }
    if (!f->period)
        return 0.0f;
    /* A wheel that is stopping: the period is at least the time already waited. */
    return (float)timer_hz / (float)(silent > f->period ? silent : f->period);
}
