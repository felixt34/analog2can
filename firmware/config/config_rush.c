/* RUSH settings. Default setup: alone with the AiM on its CAN2, so the AiM's
 * Silent mode must be off and JP1/JP2 must be bridged.
 * On the ECU's bus: use the ECU's bitrate, pick a base_id that clashes with
 * none of its messages, and set fast_divider to 2 at 250 kbit/s. */
#include "app_config.h"

const app_config_t app_config = {
    .car = "RUSH",
    .bitrate = 1000000,
    .base_id = 0x6A0,
    .fast_divider = 1,
    .low_battery_mv = 11500,
    .save_battery_mv = 9000,
    .sensor_5v_min_mv = 4750,
    .sensor_5v_max_mv = 5250,

    /* Rotary pots on the rockers. TO SET: the pot order and both track widths. */
    .send_suspension = true,
    .front = { .left = 1, .right = 2, .track_mm = 0, .mm_per_unit = 1 },
    .rear  = { .left = 3, .right = 4, .track_mm = 0, .mm_per_unit = 1 },
};
