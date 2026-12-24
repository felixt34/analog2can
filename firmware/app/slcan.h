/* SLCAN (Lawicel) text protocol. Lets the PC app use the Nucleo's own USB port,
 * or the UART header, as if it were a USB-CAN adapter. */
#ifndef SLCAN_H
#define SLCAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SLCAN_FRAME_LEN 22u /* tIII8 + 16 hex digits + CR */

typedef struct {
    char   line[32];
    size_t len;
    bool   open;
} slcan_t;

/* Feed one received byte. Returns true when a data frame (8 bytes, 11-bit ID)
 * is complete. reply receives the text to send back, *reply_len its length. */
bool slcan_feed(slcan_t *s, uint8_t byte, uint16_t *id, uint8_t data[8],
                char reply[8], size_t *reply_len);

void slcan_encode(uint16_t id, const uint8_t data[8], char out[SLCAN_FRAME_LEN]);

#endif
