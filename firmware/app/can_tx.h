/* Packs the CAN messages and sends them. */
#ifndef CAN_TX_H
#define CAN_TX_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    TX_ANALOG_1_4, TX_SUSPENSION, TX_ANALOG_5_8, TX_ANALOG_9_12, TX_ANALOG_13_16,
    TX_STATUS, TX_RAW_1_4, TX_RAW_5_8, TX_RAW_9_12, TX_RAW_13_16, TX_REPLY, TX_SLOTS
} tx_slot_t;

/* One slot per message. A message that could not leave in time is replaced by
 * its newer version, so old data never piles up. */
typedef struct {
    uint8_t  data[TX_SLOTS][8];
    bool     pending[TX_SLOTS];
    uint32_t stuck_since;   /* when the mailboxes last had room */
    uint32_t bus_off_since;
    bool     bus_off;
    bool     bus_off_seen;
} can_tx_t;

uint16_t can_tx_id(tx_slot_t slot);
void can_tx_put(can_tx_t *t, tx_slot_t slot, const uint8_t data[8]);
void can_tx_service(can_tx_t *t, uint32_t now_ms);

void pack_i16x4(uint8_t out[8], const int16_t v[4]);
void pack_u16x4(uint8_t out[8], const uint16_t v[4]);
void pack_status(uint8_t out[8], float battery_mv, float sensor_a_mv, float sensor_b_mv,
                 uint32_t faults);
uint16_t to_u16(float value); /* rounds and limits to 0..65535 */

#endif
