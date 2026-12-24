#include "cal_proto.h"

#include <string.h>

#include "cal_store.h"
#include "messages.h"

#define UNLOCK_MS 60000u

void cal_proto_init(cal_proto_t *p, cal_image_t *active)
{
    memset(p, 0, sizeof *p);
    p->active = active;
    p->staging = *active;
}

void cal_proto_handle(cal_proto_t *p, const uint8_t req[8], uint8_t reply[8],
                      uint32_t now_ms, bool battery_ok, bool *calibrated)
{
    uint16_t offset = (uint16_t)(req[2] | req[3] << 8);
    uint8_t *image = (uint8_t *)&p->staging;
    bool offset_ok = offset % 4u == 0 && offset < sizeof(cal_image_t);
    uint8_t status = ST_OK;

    if (p->unlocked && now_ms - p->last_ms > UNLOCK_MS)
        p->unlocked = false;
    p->last_ms = now_ms;

    memset(reply, 0, 8);
    reply[0] = req[0];
    reply[1] = req[1];

    switch (req[0]) {
    case CMD_HELLO:
        reply[3] = PROTO_VERSION;
        reply[4] = FIRMWARE_VERSION;
        reply[5] = (uint8_t)(sizeof(cal_image_t) & 0xFF);
        reply[6] = (uint8_t)(sizeof(cal_image_t) >> 8);
        reply[7] = p->unlocked;
        break;
    case CMD_UNLOCK: {
        uint32_t key;
        memcpy(&key, &req[4], 4);
        p->unlocked = key == PROTO_UNLOCK_KEY;
        status = p->unlocked ? ST_OK : ST_LOCKED;
        break;
    }
    case CMD_READ:
        if (offset_ok)
            memcpy(&reply[4], image + offset, 4);
        else
            status = ST_BAD_OFFSET;
        break;
    case CMD_WRITE:
        if (!p->unlocked)
            status = ST_LOCKED;
        else if (!offset_ok)
            status = ST_BAD_OFFSET;
        else
            memcpy(image + offset, &req[4], 4);
        break;
    case CMD_APPLY:
        if (!p->unlocked)
            status = ST_LOCKED;
        else if (!cal_intact(&p->staging))
            status = ST_BAD_CRC;
        else if (!cal_sane(&p->staging))
            status = ST_BAD_VALUES;
        else {
            *p->active = p->staging;
            *calibrated = true;
        }
        break;
    case CMD_SAVE:
        if (!p->unlocked)
            status = ST_LOCKED;
        else if (!*calibrated)
            status = ST_BAD_VALUES;
        else if (!battery_ok)
            status = ST_LOW_BATTERY;
        else if (!cal_store_save(p->active))
            status = ST_FLASH_ERROR;
        p->staging = *p->active; /* the save changed the sequence and CRC */
        break;
    case CMD_RELOAD:
        p->staging = *p->active;
        break;
    default:
        status = ST_UNKNOWN;
        break;
    }
    reply[2] = status;
}
