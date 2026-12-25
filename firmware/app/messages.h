/* CAN message layout. The PC app (pc_app/a2c_cal/board.py) and the DBC
 * file it exports must match this file. All fields are little-endian. */
#ifndef MESSAGES_H
#define MESSAGES_H

#include <stdint.h>

/* Offsets from the base ID set in config/. */
enum {
    MSG_ANALOG_1_4 = 0x0, /* 4 x int16, calibrated, count size set per channel */
    MSG_ANALOG_5_8 = 0x1, /* same, analog 5 to 8 */
    MSG_FREQ       = 0x2, /* 4 x uint16, 0.2 Hz per count */
    MSG_STATUS     = 0x3, /* see can_tx.c */
    MSG_RAW_1_4    = 0x4, /* 4 x uint16, 0.1 mV per count */
    MSG_RAW_5_8    = 0x5,
    MSG_SUSPENSION = 0x6, /* 4 x int16: front heave, front roll, rear heave, rear roll */
    MSG_CMD        = 0xE, /* PC to board */
    MSG_REPLY      = 0xF  /* board to PC */
};

/* Sent on a calibrated channel when no trustworthy calibration exists. */
#define VALUE_INVALID INT16_MIN

/* Fault flags in MSG_STATUS, bytes 4-5. Bits 0 to 7 are analog 1 to 8. */
#define FAULT_CHANNEL(ch)   (1u << (ch))
#define FAULT_LOW_BATTERY   (1u << 8)
#define FAULT_SENSOR_5V_A   (1u << 9)
#define FAULT_SENSOR_5V_B   (1u << 10)
#define FAULT_CAL_INVALID   (1u << 11)
#define FAULT_WATCHDOG      (1u << 12) /* last reset was the watchdog */
#define FAULT_CAN_BUS_OFF   (1u << 13) /* has happened since power-up */
#define FAULT_ADC_OVERRUN   (1u << 14) /* has happened since power-up */

#define FIRMWARE_VERSION 1u

#endif
