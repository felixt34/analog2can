/* Sensor calibration: connector millivolts to sensor units. */
#ifndef CAL_H
#define CAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CAL_CHANNELS 16u
#define CAL_POINTS   16u
#define CAL_MAGIC    0x31433241u /* "A2C1" */

enum { CAL_NONE = 0, CAL_LINEAR = 1, CAL_TABLE = 2 };

#define CAL_FLAG_RATIOMETRIC 0x01u /* sensor output follows its 5 V supply */
#define CAL_FLAG_LIMITS      0x02u /* flag the channel outside lo_mv..hi_mv */

typedef struct {
    uint8_t type;
    uint8_t points;       /* CAL_TABLE: 2 to CAL_POINTS */
    uint8_t flags;
    uint8_t reserved;
    float   count_size;   /* sensor units per CAN count */
    float   gain;         /* CAL_LINEAR: units per mV */
    float   offset;       /* CAL_LINEAR: units */
    float   lo_mv, hi_mv;
    char    name[12];
    char    unit[8];
    float   mv[CAL_POINTS];    /* CAL_TABLE: strictly increasing */
    float   value[CAL_POINTS];
} cal_channel_t;

/* The exact bytes kept in flash and exchanged with the PC app. */
typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    uint32_t sequence;    /* the valid copy with the highest one is used */
    char     car[16];
    cal_channel_t ch[CAL_CHANNELS];
    uint32_t crc;         /* CRC-32 (zlib) of everything above */
} cal_image_t;

#define CAL_VERSION 2u
_Static_assert(sizeof(cal_channel_t) == 172, "layout shared with the PC app");
_Static_assert(sizeof(cal_image_t) == 2784, "layout shared with the PC app");
_Static_assert(sizeof(cal_image_t) % 16 == 0, "STM32U5 flash is written 16 bytes at a time");

uint32_t crc32(const void *data, size_t len);

void cal_defaults(cal_image_t *img, const char *car); /* every channel sends mV */
void cal_seal(cal_image_t *img);                      /* recompute the CRC */
bool cal_intact(const cal_image_t *img);              /* magic, version, size, CRC */
bool cal_sane(const cal_image_t *img);                /* numbers that can be used */

/* Returns false when the input is outside the table (value is then the end value). */
bool cal_apply(const cal_channel_t *c, float mv, float *value);

/* To CAN counts. Returns false if it had to be limited to fit 16 bits. */
bool cal_to_counts(const cal_channel_t *c, float value, int16_t *counts);

#endif
