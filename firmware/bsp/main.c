#include "app.h"

void bsp_init(void); /* does not return if the crystal is dead: LED code instead */

/* ST's startup code calls these. They are normally empty compiler glue, and
 * leaving the glue out keeps the whole of stdio out of the program. */
void _init(void) {}
void _fini(void) {}

int main(void)
{
    bsp_init();
    app_init();
    for (;;)
        app_poll();
}
