/* Settings that differ between cars. One file per car in config/. */
#ifndef APP_CONFIG_H
#define APP_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

/* One axle with a pot on each rocker, for heave and roll (see suspension.h). */
typedef struct {
    uint8_t left, right;       /* analog inputs, 1 to 4 */
    float   track_mm;          /* 0 = not known yet: roll is then sent as invalid */
    float   mm_per_unit;       /* wheel mm per calibrated unit; 1 if calibrated in wheel mm */
} axle_config_t;

typedef struct {
    const char *car;
    uint32_t bitrate;          /* 1000000, 500000, 250000 or 125000 */
    uint16_t base_id;          /* 11-bit; the board uses base_id to base_id + 0xF */
    uint8_t  fast_inputs;      /* 4, 8, 12 or 16: analog 1 to this one are fast */
    uint8_t  fast_divider;     /* fast rate = 500 Hz / fast_divider; the others: 100 Hz */
    uint16_t low_battery_mv;   /* flag only, never shuts down */
    uint16_t save_battery_mv;  /* refuse to write flash below this */
    uint16_t sensor_5v_min_mv;
    uint16_t sensor_5v_max_mv;
    bool     send_suspension;  /* heave and roll message, at the fast rate */
    axle_config_t front, rear;
} app_config_t;

extern const app_config_t app_config;

#endif
