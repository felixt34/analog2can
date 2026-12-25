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
#include "freq.h"
#include "messages.h"
#include "slcan.h"
#include "suspension.h"

#define BLOCKS_10MS   5u  /* analog 5-8 and frequency: 100 Hz */
#define BLOCKS_100MS  50u /* status and raw millivolts: 10 Hz */
#define SERIAL_DIVIDER 10u /* analog 1-4 over the serial port: 50 Hz at most */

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
static freq_t      freq[4];

static uint32_t sum_10ms[ADC_INPUTS];
static uint32_t sum_100ms[ADC_INPUTS];
static uint32_t block_count;
static float    monitor_mv[3];   /* battery, sensor 5 V A, sensor 5 V B */
static uint16_t sticky_faults;   /* since power-up */
/* Bad until first measured, so no correction uses a supply reading of 0. */
static uint16_t supply_faults = FAULT_SENSOR_5V_A | FAULT_SENSOR_5V_B;
static uint16_t channel_faults;
static uint8_t  status_counter;
static uint8_t  serial_skip[TX_SLOTS];

static float to_mv(uint32_t sum, uint32_t scans, unsigned input)
{
    float pin_mv = (float)sum / (float)scans * VREF_MV / (float)bsp_adc_full_scale;
    return pin_mv * (input == ADC_IN_BATTERY ? BATTERY_DIVIDER : SENSOR_DIVIDER);
}

static void send(tx_slot_t slot, const uint8_t data[8])
{
    can_tx_put(&tx, slot, data);

    if (!serial.open)
        return;
    if (slot <= TX_FREQ) { /* thin out: 115200 baud is slower than the CAN bus */
        unsigned divider = slot <= TX_SUSPENSION ? SERIAL_DIVIDER / app_config.fast_divider : 2u;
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
    /* All analog inputs are on plug A. */
    if ((c->flags & CAL_FLAG_RATIOMETRIC) && bsp_has_monitors &&
        !(supply_faults & FAULT_SENSOR_5V_A))
        mv *= 5000.0f / monitor_mv[1];
    good &= cal_apply(c, mv, value);
    *usable = good && c->type != CAL_NONE;
    good &= cal_to_counts(c, *value, &counts);

    if (good)
        channel_faults &= (uint16_t)~FAULT_CHANNEL(ch);
    else
        channel_faults |= (uint16_t)FAULT_CHANNEL(ch);
    return counts;
}

static void send_analog(tx_slot_t slot, unsigned first, const uint32_t *sums, uint32_t scans)
{
    int16_t v[4];
    float value[4] = {0};
    bool usable[4];
    uint8_t data[8];
    for (unsigned i = 0; i < 4; i++)
        v[i] = measure(first + i, to_mv(sums[first + i], scans, first + i), &value[i], &usable[i]);
    pack_i16x4(data, v);
    send(slot, data);

    if (slot == TX_ANALOG_1_4 && app_config.send_suspension) {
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
        v[i] = to_u16(10.0f * to_mv(sum_100ms[first + i], scans, first + i));
    pack_u16x4(data, v);
    send(slot, data);
}

static void check_supplies(void)
{
    supply_faults = 0;
    if (!bsp_has_monitors)
        return;
    if (monitor_mv[0] < app_config.low_battery_mv)
        supply_faults |= FAULT_LOW_BATTERY;
    for (unsigned i = 1; i < 3; i++)
        if (monitor_mv[i] < app_config.sensor_5v_min_mv ||
            monitor_mv[i] > app_config.sensor_5v_max_mv)
            supply_faults |= i == 1 ? FAULT_SENSOR_5V_A : FAULT_SENSOR_5V_B;
}

static uint16_t faults(void)
{
    uint16_t f = (uint16_t)(sticky_faults | supply_faults);
    f |= calibrated ? channel_faults : FAULT_CAL_INVALID;
    if (tx.bus_off_seen)
        f |= FAULT_CAN_BUS_OFF;
    return f;
}

static void every_10ms(void)
{
    const uint32_t scans = BLOCKS_10MS * ADC_BLOCK_SCANS;
    uint16_t hz[4];
    uint8_t data[8];

    for (unsigned i = 0; i < 3; i++)
        monitor_mv[i] = bsp_has_monitors
            ? to_mv(sum_10ms[ADC_IN_BATTERY + i], scans, ADC_IN_BATTERY + i) : 0.0f;
    check_supplies();

    send_analog(TX_ANALOG_5_8, 4, sum_10ms, scans);

    for (unsigned i = 0; i < 4; i++) {
        uint32_t last = 0;
        uint32_t edges = bsp_freq_take(i, &last);
        hz[i] = to_u16(5.0f * freq_update(&freq[i], bsp_freq_timer_hz, edges, last,
                                          bsp_freq_now()));
    }
    pack_u16x4(data, hz);
    send(TX_FREQ, data);
}

static void every_100ms(void)
{
    const uint32_t scans = BLOCKS_100MS * ADC_BLOCK_SCANS;
    uint8_t data[8];

    if (bsp_adc_overrun())
        sticky_faults |= FAULT_ADC_OVERRUN;
    pack_status(data, monitor_mv[0], monitor_mv[1], monitor_mv[2], faults(), status_counter++);
    send(TX_STATUS, data);
    send_raw(TX_RAW_1_4, 0, scans);
    send_raw(TX_RAW_5_8, 4, scans);

    bsp_led(0, status_counter % 10u < 5u);
    bsp_led(1, faults() != 0);
}

static void on_block(const uint16_t *block)
{
    static uint32_t fast_sum[4];
    static uint32_t fast_blocks;
    uint32_t sum[ADC_INPUTS] = {0};

    for (unsigned s = 0; s < ADC_BLOCK_SCANS; s++)
        for (unsigned i = 0; i < ADC_INPUTS; i++)
            sum[i] += *block++;
    for (unsigned i = 0; i < ADC_INPUTS; i++) {
        sum_10ms[i] += sum[i];
        sum_100ms[i] += sum[i];
    }
    for (unsigned i = 0; i < 4; i++)
        fast_sum[i] += sum[i];
    block_count++;

    if (block_count % BLOCKS_10MS == 0) {
        every_10ms();
        memset(sum_10ms, 0, sizeof sum_10ms);
    }
    if (++fast_blocks >= app_config.fast_divider) {
        send_analog(TX_ANALOG_1_4, 0, fast_sum, fast_blocks * ADC_BLOCK_SCANS);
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
    const uint16_t *block = bsp_adc_take_block();
    if (block) {
        on_block(block);
        bsp_watchdog_feed();
    }
    while (bsp_can_receive(data))
        on_command(data);
    poll_serial();
    can_tx_service(&tx, bsp_millis());
}
