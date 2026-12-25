/* Ties everything together. All timing comes from the ADC blocks (2 ms), so if
 * the ADC stops, the watchdog is no longer fed and the board restarts. */
#include "app.h"

#include <string.h>

#include "app_config.h"
#include "bsp.h"
#include "cal.h"
#include "cal_proto.h"
#include "cal_store.h"
#include "can_tx.h"
#include "messages.h"
#include "slcan.h"
#include "suspension.h"

#define BLOCKS_10MS   5u  /* slow analog inputs: 100 Hz */
#define BLOCKS_100MS  50u /* status and raw millivolts: 10 Hz */
#define SERIAL_DIVIDER 10u /* fast inputs over the serial port: 50 Hz at most */

/* ADC pin volts to connector millivolts, from the schematic's dividers. The
 * ADC reference is the 3.3 V supply. */
#define VREF_MV        3300.0f
#define SENSOR_DIVIDER ((33.0f + 49.9f) / 49.9f)
#define BATTERY_DIVIDER ((100.0f + 11.0f) / 11.0f)

static cal_image_t cal;
static bool        calibrated;
static cal_proto_t proto;
static can_tx_t    tx;
static slcan_t     serial;

static uint32_t sum_10ms[ADC_INPUTS];
static uint32_t sum_100ms[ADC_INPUTS];
static uint32_t block_count;
static float    monitor_mv[MONITORS];
static uint32_t sticky_faults;   /* since power-up */
/* Bad until first measured, so no correction uses a supply reading of 0. */
static uint32_t supply_faults = FAULT_SENSOR_5V_A | FAULT_SENSOR_5V_B;
static uint32_t channel_faults;
static uint8_t  status_counter;
static uint8_t  serial_skip[TX_SLOTS];

static float to_mv(uint32_t sum, uint32_t samples, float divider)
{
    return (float)sum / (float)samples * VREF_MV / (float)bsp_adc_full_scale * divider;
}

/* The four inputs of each analog message share one rate. */
static const tx_slot_t analog_slot[ADC_INPUTS / 4] = {
    TX_ANALOG_1_4, TX_ANALOG_5_8, TX_ANALOG_9_12, TX_ANALOG_13_16 };

static bool is_fast(tx_slot_t slot)
{
    for (unsigned g = 0; g < app_config.fast_inputs / 4u; g++)
        if (slot == analog_slot[g])
            return true;
    return slot == TX_SUSPENSION;
}

static void send(tx_slot_t slot, const uint8_t data[8])
{
    can_tx_put(&tx, slot, data);

    if (!serial.open)
        return;
    if (slot <= TX_ANALOG_13_16) { /* thin out: 115200 baud is slower than the CAN bus */
        unsigned divider = is_fast(slot) ? SERIAL_DIVIDER / app_config.fast_divider : 2u;
        if (++serial_skip[slot] < divider)
            return;
        serial_skip[slot] = 0;
    }
    char text[SLCAN_FRAME_LEN];
    slcan_encode(can_tx_id(slot), data, text);
    bsp_uart_write((const uint8_t *)text, sizeof text);
}

/* *usable: value is a trustworthy number in the calibrated unit. */
static int16_t measure(unsigned ch, float mv, float *value, bool *usable)
{
    const cal_channel_t *c = &cal.ch[ch];
    bool good = true;
    int16_t counts;

    *usable = false;
    if (!calibrated)
        return VALUE_INVALID;

    if (c->flags & CAL_FLAG_LIMITS)
        good = mv >= c->lo_mv && mv <= c->hi_mv;
    /* Analog 1 to 8 are on plug A, 9 to 16 on plug B. */
    if ((c->flags & CAL_FLAG_RATIOMETRIC) && bsp_has_monitors &&
        !(supply_faults & (ch < 8 ? FAULT_SENSOR_5V_A : FAULT_SENSOR_5V_B)))
        mv *= 5000.0f / monitor_mv[ch < 8 ? MONITOR_5V_A : MONITOR_5V_B];
    good &= cal_apply(c, mv, value);
    *usable = good && c->type != CAL_NONE;
    good &= cal_to_counts(c, *value, &counts);

    if (good)
        channel_faults &= ~FAULT_CHANNEL(ch);
    else
        channel_faults |= FAULT_CHANNEL(ch);
    return counts;
}

static void send_analog(unsigned group, const uint32_t *sums, uint32_t scans)
{
    int16_t v[4];
    float value[4] = {0};
    bool usable[4];
    uint8_t data[8];
    for (unsigned i = 0; i < 4; i++) {
        unsigned ch = 4u * group + i;
        v[i] = measure(ch, to_mv(sums[ch], scans, SENSOR_DIVIDER), &value[i], &usable[i]);
    }
    pack_i16x4(data, v);
    send(analog_slot[group], data);

    if (group == 0 && app_config.send_suspension) {
        suspension_axle(&app_config.front, value, usable, &v[0]);
        suspension_axle(&app_config.rear, value, usable, &v[2]);
        pack_i16x4(data, v);
        send(TX_SUSPENSION, data);
    }
}

static void send_raw(tx_slot_t slot, unsigned first, uint32_t scans)
{
    uint16_t v[4];
    uint8_t data[8];
    for (unsigned i = 0; i < 4; i++)
        v[i] = to_u16(10.0f * to_mv(sum_100ms[first + i], scans, SENSOR_DIVIDER));
    pack_u16x4(data, v);
    send(slot, data);
}

static void check_supplies(void)
{
    supply_faults = 0;
    if (monitor_mv[MONITOR_BATTERY] < app_config.low_battery_mv)
        supply_faults |= FAULT_LOW_BATTERY;
    for (unsigned i = MONITOR_5V_A; i <= MONITOR_5V_B; i++)
        if (monitor_mv[i] < app_config.sensor_5v_min_mv ||
            monitor_mv[i] > app_config.sensor_5v_max_mv)
            supply_faults |= i == MONITOR_5V_A ? FAULT_SENSOR_5V_A : FAULT_SENSOR_5V_B;
}

static uint32_t faults(void)
{
    uint32_t f = sticky_faults | supply_faults;
    f |= calibrated ? channel_faults : FAULT_CAL_INVALID;
    if (tx.bus_off_seen)
        f |= FAULT_CAN_BUS_OFF;
    return f;
}

/* Each monitor is averaged over 8 readings, 48 ms. */
static void on_monitor(unsigned which, uint16_t value)
{
    static uint32_t sum[MONITORS];
    static uint8_t  count[MONITORS];

    if (!bsp_has_monitors) {
        supply_faults = 0;
        return;
    }
    sum[which] += value;
    if (++count[which] < 8)
        return;
    monitor_mv[which] = to_mv(sum[which], 8, which == MONITOR_BATTERY ? BATTERY_DIVIDER
                                                                     : SENSOR_DIVIDER);
    sum[which] = 0;
    count[which] = 0;
    if (which == MONITORS - 1u) /* all three are fresh */
        check_supplies();
}

static void every_10ms(void)
{
    for (unsigned g = app_config.fast_inputs / 4u; g < ADC_INPUTS / 4u; g++)
        send_analog(g, sum_10ms, BLOCKS_10MS * ADC_BLOCK_SCANS);
}

/* Analog 5 to 12 have the 243 Hz input filter of a fast input. When they are sent at
 * 100 Hz instead, this does the job of the 53 Hz filter that a slow input has:
 * without it, vibration just under 100 Hz would show up as a slow movement. */
static uint32_t smooth(unsigned ch, uint32_t sum)
{
    static float state[ADC_INPUTS];
    static bool  started[ADC_INPUTS];
    const float  k = 0.486f; /* 1 - exp(-2 pi x 53 Hz x 2 ms) */

    if (ch < app_config.fast_inputs || ch >= 12u)
        return sum;
    state[ch] = started[ch] ? state[ch] + k * ((float)sum - state[ch]) : (float)sum;
    started[ch] = true;
    return (uint32_t)(state[ch] + 0.5f);
}

static void every_100ms(void)
{
    const uint32_t scans = BLOCKS_100MS * ADC_BLOCK_SCANS;
    uint8_t data[8];

    if (bsp_adc_overrun())
        sticky_faults |= FAULT_ADC_OVERRUN;
    pack_status(data, monitor_mv[0], monitor_mv[1], monitor_mv[2], 
                faults() | (++status_counter % 2u ? STATUS_ALIVE : 0u));
    send(TX_STATUS, data);
    send_raw(TX_RAW_1_4, 0, scans);
    send_raw(TX_RAW_5_8, 4, scans);
    send_raw(TX_RAW_9_12, 8, scans);
    send_raw(TX_RAW_13_16, 12, scans);

    bsp_led(0, status_counter % 10u < 5u);
    bsp_led(1, faults() != 0);
}

static void on_block(const adc_block_t *block)
{
    static uint32_t fast_sum[ADC_INPUTS];
    static uint32_t fast_blocks;
    const uint16_t *scan = block->scans;
    uint32_t sum[ADC_INPUTS] = {0};

    on_monitor(block->monitor, block->monitor_value);

    for (unsigned s = 0; s < ADC_BLOCK_SCANS; s++)
        for (unsigned i = 0; i < ADC_INPUTS; i++)
            sum[i] += *scan++;
    for (unsigned i = 0; i < ADC_INPUTS; i++) {
        sum_10ms[i] += smooth(i, sum[i]);
        sum_100ms[i] += sum[i];
        fast_sum[i] += sum[i];
    }
    block_count++;

    if (block_count % BLOCKS_10MS == 0) {
        every_10ms();
        memset(sum_10ms, 0, sizeof sum_10ms);
    }
    if (++fast_blocks >= app_config.fast_divider) {
        for (unsigned g = 0; g < app_config.fast_inputs / 4u; g++)
            send_analog(g, fast_sum, fast_blocks * ADC_BLOCK_SCANS);
        memset(fast_sum, 0, sizeof fast_sum);
        fast_blocks = 0;
    }
    if (block_count % BLOCKS_100MS == 0) {
        every_100ms();
        memset(sum_100ms, 0, sizeof sum_100ms);
    }
}

static void on_command(const uint8_t request[8])
{
    uint8_t reply[8];
    bool battery_ok = !bsp_has_monitors || monitor_mv[0] >= app_config.save_battery_mv;
    cal_proto_handle(&proto, request, reply, bsp_millis(), battery_ok, &calibrated);
    if (request[0] == CMD_SAVE)
        bsp_adc_overrun(); /* writing flash takes longer than a block: expected */
    send(TX_REPLY, reply);
}

static void poll_serial(void)
{
    uint8_t byte, data[8];
    uint16_t id;
    char reply[8];
    size_t reply_len;

    while (bsp_uart_read(&byte)) {
        bool frame = slcan_feed(&serial, byte, &id, data, reply, &reply_len);
        if (reply_len)
            bsp_uart_write((const uint8_t *)reply, reply_len);
        if (frame && id == app_config.base_id + MSG_CMD)
            on_command(data);
    }
}

void app_init(void)
{
    memset(&tx, 0, sizeof tx);
    memset(&serial, 0, sizeof serial);
    calibrated = cal_store_load(&cal, app_config.car) != CAL_STORE_DAMAGED;
    cal_proto_init(&proto, &cal);
    if (bsp_reset_was_watchdog())
        sticky_faults |= FAULT_WATCHDOG;
    tx.stuck_since = bsp_millis();
}

void app_poll(void)
{
    uint8_t data[8];
    adc_block_t block;
    if (bsp_adc_take_block(&block)) {
        on_block(&block);
        bsp_watchdog_feed();
    }
    while (bsp_can_receive(data))
        on_command(data);
    poll_serial();
    can_tx_service(&tx, bsp_millis());
}
