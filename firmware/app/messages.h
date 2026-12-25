/* CAN message layout. The PC app (pc_app/a2c_cal/board.py) and the DBC
 * file it exports must match this file. All fields are little-endian. */
#ifndef MESSAGES_H
#define MESSAGES_H

#include <stdint.h>

/* Offsets from the base ID set in config/. */
enum {
    MSG_ANALOG_1_4 = 0x0, /* 4 x int16, calibrated, count size set per channel */
    MSG_ANALOG_5_8 = 0x1, /* same, analog 5 to 8 */
    MSG_ANALOG_9_12 = 0x2, /* same, analog 9 to 12 */
    MSG_STATUS     = 0x3, /* see can_tx.c */
    MSG_RAW_1_4    = 0x4, /* 4 x uint16, 0.1 mV per count */
    MSG_RAW_5_8    = 0x5,
    MSG_SUSPENSION = 0x6, /* 4 x int16: front heave, front roll, rear heave, rear roll */
    MSG_ANALOG_13_16 = 0x7,
    MSG_RAW_9_12   = 0x8,
    MSG_RAW_13_16  = 0x9,
    MSG_CMD        = 0xE, /* PC to board */
    MSG_REPLY      = 0xF  /* board to PC */
};

/* Sent on a calibrated channel when no trustworthy calibration exists. */
#define VALUE_INVALID INT16_MIN

/* Fault flags. MSG_STATUS carries them in bytes 4-6. Bits 0 to 15 are analog 1 to 16. */
#define FAULT_CHANNEL(ch)   (1ul << (ch))
#define FAULT_LOW_BATTERY   (1ul << 16)
#define FAULT_SENSOR_5V_A   (1ul << 17)
#define FAULT_SENSOR_5V_B   (1ul << 18)
#define FAULT_CAL_INVALID   (1ul << 19)
#define FAULT_WATCHDOG      (1ul << 20) /* last reset was the watchdog */
#define FAULT_CAN_BUS_OFF   (1ul << 21) /* has happened since power-up */
#define FAULT_ADC_OVERRUN   (1ul << 22) /* has happened since power-up */
#define STATUS_ALIVE        (1ul << 23) /* not a fault: changes in every message */

#define FIRMWARE_VERSION 2u

#endif
