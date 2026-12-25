#include "can_tx.h"

#include <string.h>

#include "app_config.h"
#include "bsp.h"
#include "messages.h"

#define RETRY_MS 100u

uint16_t can_tx_id(tx_slot_t slot)
{
    static const uint8_t offset[TX_SLOTS] = {
        MSG_ANALOG_1_4, MSG_SUSPENSION, MSG_ANALOG_5_8, MSG_ANALOG_9_12, MSG_ANALOG_13_16,
        MSG_STATUS, MSG_RAW_1_4, MSG_RAW_5_8, MSG_RAW_9_12, MSG_RAW_13_16, MSG_REPLY,
    };
    return (uint16_t)(app_config.base_id + offset[slot]);
}

void can_tx_put(can_tx_t *t, tx_slot_t slot, const uint8_t data[8])
{
    memcpy(t->data[slot], data, 8);
    t->pending[slot] = true;
}

void can_tx_service(can_tx_t *t, uint32_t now_ms)
{
    if (bsp_can_bus_off()) {
        if (!t->bus_off) {
            t->bus_off = true;
            t->bus_off_seen = true;
            t->bus_off_since = now_ms;
        } else if (now_ms - t->bus_off_since >= RETRY_MS) {
            bsp_can_restart();
            t->bus_off_since = now_ms;
        }
        return;
    }
    t->bus_off = false;

    for (unsigned i = 0; i < TX_SLOTS; i++)
        if (t->pending[i] && bsp_can_send(can_tx_id((tx_slot_t)i), t->data[i])) {
            t->pending[i] = false;
            t->stuck_since = now_ms;
        }

    /* Nothing leaves when no other node acknowledges. Drop the stale frames so
     * that the first ones sent after reconnecting are fresh. */
    if (!bsp_can_tx_pending())
        t->stuck_since = now_ms;
    else if (now_ms - t->stuck_since >= RETRY_MS) {
        bsp_can_abort_tx();
        t->stuck_since = now_ms;
    }
}

uint16_t to_u16(float value)
{
    if (!(value > 0.0f))
        return 0;
    if (value >= 65535.0f)
        return 65535;
    return (uint16_t)(value + 0.5f);
}

static void put_u16(uint8_t *out, uint16_t v)
{
    out[0] = (uint8_t)v;
    out[1] = (uint8_t)(v >> 8);
}

void pack_u16x4(uint8_t out[8], const uint16_t v[4])
{
    for (unsigned i = 0; i < 4; i++)
        put_u16(&out[2 * i], v[i]);
}

void pack_i16x4(uint8_t out[8], const int16_t v[4])
{
    for (unsigned i = 0; i < 4; i++)
        put_u16(&out[2 * i], (uint16_t)v[i]);
}

void pack_status(uint8_t out[8], float battery_mv, float sensor_a_mv, float sensor_b_mv,
                 uint32_t faults)
{
    float battery = battery_mv / 100.0f; /* 0.1 V per count, up to 25.5 V */
    put_u16(&out[0], to_u16(sensor_a_mv));
    put_u16(&out[2], to_u16(sensor_b_mv));
    put_u16(&out[4], (uint16_t)faults);
    out[6] = (uint8_t)(faults >> 16);
    out[7] = battery < 255.0f ? (uint8_t)(battery + 0.5f) : 255u;
}
