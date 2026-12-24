/* Settings that differ between cars. One file per car in config/. */
#ifndef APP_CONFIG_H
#define APP_CONFIG_H

#include <stdint.h>

typedef struct {
    const char *car;
    uint32_t bitrate;          /* 1000000, 500000, 250000 or 125000 */
    uint16_t base_id;          /* 11-bit; the board uses base_id to base_id + 0xF */
    uint8_t  fast_divider;     /* analog 1-4 rate = 500 Hz / fast_divider */
    uint16_t low_battery_mv;   /* flag only, never shuts down */
    uint16_t save_battery_mv;  /* refuse to write flash below this */
    uint16_t sensor_5v_min_mv;
    uint16_t sensor_5v_max_mv;
} app_config_t;

extern const app_config_t app_config;

#endif
