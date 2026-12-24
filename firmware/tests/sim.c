/* A pretend board: implements bsp.h on a PC so that the PC app's tests can talk
 * to the real firmware code. Built as a shared library by pc_app/tests. */
#include <string.h>

#include "app.h"
#include "app_config.h"
#include "bsp.h"

const uint32_t bsp_adc_full_scale = 16384;
const bool bsp_has_monitors = true;
const uint32_t bsp_freq_timer_hz = 80000000;

static double   input_mv[ADC_INPUTS];
static double   input_hz[4], edge_phase[4];
static uint32_t edges[4], last_edge[4];
static uint32_t now_ms, timer;
static uint16_t block[ADC_BLOCK_SCANS * ADC_INPUTS];
static bool     block_ready, overrun, bus_off, disconnected;
static unsigned mailboxes, restarts, aborts, feeds;

typedef struct { uint32_t ms; uint16_t id; uint8_t data[8]; } sim_frame_t;
static sim_frame_t frames[65536];
static unsigned frame_count;
static uint8_t  rx[64][8];
static unsigned rx_head, rx_tail;
static uint8_t  uart_out[1 << 20], uart_in[4096];
static unsigned uart_out_len, uart_in_head, uart_in_tail;
static uint8_t  flash[2][8192];
static long     flash_budget = -1; /* bytes until the power is cut, -1 = never */

/* ---- test controls ---- */
void sim_init(void)
{
    now_ms = 0;
    input_mv[ADC_IN_BATTERY] = 12600;
    input_mv[ADC_IN_5V_A] = input_mv[ADC_IN_5V_B] = 5000;
    app_init();
}
void sim_flash_blank(void) { memset(flash, 0xFF, sizeof flash); }
uint8_t *sim_flash(unsigned area) { return flash[area]; }
void sim_cut_power_after(long bytes) { flash_budget = bytes; }
void sim_set_mv(unsigned input, double mv) { input_mv[input] = mv; }
void sim_set_hz(unsigned ch, double hz) { input_hz[ch] = hz; }
void sim_set_bus_off(bool on) { bus_off = on; }
void sim_set_disconnected(bool on) { disconnected = on; }
unsigned sim_restarts(void) { return restarts; }
unsigned sim_aborts(void) { return aborts; }
unsigned sim_feeds(void) { return feeds; }
unsigned sim_frame_count(void) { return frame_count; }
void sim_frame(unsigned i, uint32_t *ms, uint16_t *id, uint8_t data[8])
{
    *ms = frames[i].ms;
    *id = frames[i].id;
    memcpy(data, frames[i].data, 8);
}
void sim_clear_frames(void) { frame_count = 0; }
void sim_can_push(const uint8_t data[8]) { memcpy(rx[rx_head++ % 64], data, 8); }
void sim_uart_push(uint8_t b) { uart_in[uart_in_head++ % sizeof uart_in] = b; }
unsigned sim_uart_take(uint8_t *out)
{
    unsigned n = uart_out_len;
    memcpy(out, uart_out, n);
    uart_out_len = 0;
    return n;
}

void sim_run(unsigned blocks)
{
    while (blocks--) {
        for (unsigned i = 0; i < ADC_INPUTS; i++) {
            double k = i == ADC_IN_BATTERY ? 111.0 / 11.0 : 82.9 / 49.9;
            double n = input_mv[i] / k / 3300.0 * 16384.0;
            if (n > 16383) n = 16383;
            if (n < 0) n = 0;
            for (unsigned s = 0; s < ADC_BLOCK_SCANS; s++) /* spread the rounding */
                block[s * ADC_INPUTS + i] = (uint16_t)(n + (s + 0.5) / ADC_BLOCK_SCANS);
        }
        uint32_t ticks = bsp_freq_timer_hz / 500;
        for (unsigned ch = 0; ch < 4; ch++) {
            double step = input_hz[ch] / bsp_freq_timer_hz;
            double end = edge_phase[ch] + ticks * step;
            while (end >= 1.0) {
                end -= 1.0;
                edges[ch]++;
                last_edge[ch] = timer + ticks - (uint32_t)(end / step);
            }
            edge_phase[ch] = end;
        }
        timer += ticks;
        now_ms += 2;
        block_ready = true;
        for (unsigned i = 0; i < 6; i++) {
            app_poll();
            if (!disconnected && !bus_off)
                mailboxes = 0;
        }
    }
}

/* ---- bsp.h ---- */
const uint16_t *bsp_adc_take_block(void)
{
    if (!block_ready) return NULL;
    block_ready = false;
    return block;
}
bool bsp_adc_overrun(void) { bool o = overrun; overrun = false; return o; }
uint32_t bsp_freq_now(void) { return timer; }
uint32_t bsp_freq_take(unsigned ch, uint32_t *last)
{
    uint32_t n = edges[ch];
    edges[ch] = 0;
    *last = last_edge[ch];
    return n;
}
bool bsp_can_init(uint32_t bitrate, uint16_t rx_id) { (void)bitrate; (void)rx_id; return true; }
bool bsp_can_send(uint16_t id, const uint8_t data[8])
{
    if (mailboxes >= 3) return false;
    mailboxes++;
    if (!disconnected && frame_count < 65536) {
        frames[frame_count].ms = now_ms;
        frames[frame_count].id = id;
        memcpy(frames[frame_count++].data, data, 8);
    }
    return true;
}
bool bsp_can_receive(uint8_t data[8])
{
    if (rx_tail == rx_head) return false;
    memcpy(data, rx[rx_tail++ % 64], 8);
    return true;
}
bool bsp_can_bus_off(void) { return bus_off; }
bool bsp_can_tx_pending(void) { return mailboxes != 0; }
void bsp_can_abort_tx(void) { mailboxes = 0; aborts++; }
void bsp_can_restart(void) { restarts++; }
bool bsp_uart_write(const uint8_t *data, size_t len)
{
    if (uart_out_len + len > sizeof uart_out) return false;
    memcpy(uart_out + uart_out_len, data, len);
    uart_out_len += (unsigned)len;
    return true;
}
bool bsp_uart_read(uint8_t *byte)
{
    if (uart_in_tail == uart_in_head) return false;
    *byte = uart_in[uart_in_tail++ % sizeof uart_in];
    return true;
}
const uint8_t *bsp_store_area(unsigned area) { return flash[area]; }
static bool spend(void)
{
    if (flash_budget == 0) return false;
    if (flash_budget > 0) flash_budget--;
    return true;
}
bool bsp_store_erase(unsigned area)
{
    for (size_t i = 0; i < sizeof flash[0]; i++) {
        if (!spend()) return false;
        flash[area][i] = 0xFF;
    }
    return true;
}
bool bsp_store_write(unsigned area, const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        if (!spend()) return false;
        flash[area][i] = data[i];
    }
    return true;
}
uint32_t bsp_millis(void) { return now_ms; }
void bsp_led(unsigned led, bool on) { (void)led; (void)on; }
void bsp_watchdog_feed(void) { feeds++; }
bool bsp_reset_was_watchdog(void) { return false; }
