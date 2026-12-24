/* Pulse frequency from edge timestamps. */
#ifndef FREQ_H
#define FREQ_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t ref;     /* newest edge of the previous update */
    uint32_t period;  /* average period at the last update with an edge */
    bool     have_ref;
} freq_t;

/* Call every 10 ms. edges: edges since the last call, last: time of the newest,
 * now: current time, all on the same free-running 32-bit timer.
 * Returns Hz, and 0 after 0.5 s without an edge. */
float freq_update(freq_t *f, uint32_t timer_hz, uint32_t edges, uint32_t last, uint32_t now);

#endif
