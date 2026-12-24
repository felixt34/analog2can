/* Calibration commands from the PC app.
 *
 * Every request is 8 bytes on MSG_CMD and gets exactly one 8-byte reply on
 * MSG_REPLY. Bytes 0 and 1 (command, tag) are echoed so that the app can match
 * them and safely repeat a request that got lost.
 *
 *   request                              reply (byte 2 = status)
 *   HELLO                                protocol, firmware, image size (u16), unlocked
 *   UNLOCK  bytes 4-7 = "A2CU"           -
 *   READ    bytes 2-3 = offset           bytes 4-7 = data
 *   WRITE   bytes 2-3 = offset, 4-7      -
 *   APPLY                                -
 *   SAVE                                 -
 *   RELOAD                               -
 *
 * WRITE changes a working copy only. APPLY checks it and starts using it, SAVE
 * stores what is in use, RELOAD copies what is in use to the working copy.
 * WRITE, APPLY and SAVE need UNLOCK, which expires 60 s after the last command. */
#ifndef CAL_PROTO_H
#define CAL_PROTO_H

#include "cal.h"

#define PROTO_VERSION    1u
#define PROTO_UNLOCK_KEY 0x55433241u /* "A2CU" */

enum { CMD_HELLO = 1, CMD_UNLOCK, CMD_READ, CMD_WRITE, CMD_APPLY, CMD_SAVE, CMD_RELOAD };

enum {
    ST_OK, ST_LOCKED, ST_BAD_OFFSET, ST_BAD_CRC, ST_BAD_VALUES,
    ST_LOW_BATTERY, ST_FLASH_ERROR, ST_UNKNOWN
};

typedef struct {
    cal_image_t *active;    /* used by the measurements */
    cal_image_t  staging;   /* working copy */
    bool         unlocked;
    uint32_t     last_ms;
} cal_proto_t;

void cal_proto_init(cal_proto_t *p, cal_image_t *active);

/* battery_ok: a flash write is allowed. *calibrated is set to true once a good
 * calibration has been applied. */
void cal_proto_handle(cal_proto_t *p, const uint8_t req[8], uint8_t reply[8],
                      uint32_t now_ms, bool battery_ok, bool *calibrated);

#endif
