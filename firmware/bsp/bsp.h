/* Everything the application needs from the hardware. Implemented once per
 * MCU in bsp/<target>/, and by tests/sim.c on a PC. */
#ifndef BSP_H
#define BSP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- ADC: 11 inputs scanned at 4 kHz, delivered in blocks of 8 scans ---- */
#define ADC_SCAN_HZ      4000u
#define ADC_BLOCK_SCANS  8u     /* 2 ms */
#define ADC_INPUTS       11u    /* analog 1-8, battery, sensor 5 V A, sensor 5 V B */
#define ADC_IN_BATTERY   8u
#define ADC_IN_5V_A      9u
#define ADC_IN_5V_B      10u

extern const uint32_t bsp_adc_full_scale; /* 4096 or 16384 */
extern const bool bsp_has_monitors;       /* battery and 5 V monitors are wired */

/* Next finished block (ADC_BLOCK_SCANS x ADC_INPUTS), or NULL. Valid for 2 ms. */
const uint16_t *bsp_adc_take_block(void);
bool bsp_adc_overrun(void);               /* a block was missed since the last call */

/* ---- Frequency inputs: free-running 32-bit timer ---- */
extern const uint32_t bsp_freq_timer_hz;
uint32_t bsp_freq_now(void);
/* Edges seen since the last call; *last is the time of the newest one. */
uint32_t bsp_freq_take(unsigned ch, uint32_t *last);

/* ---- CAN ---- */
bool bsp_can_init(uint32_t bitrate, uint16_t rx_id);
bool bsp_can_send(uint16_t id, const uint8_t data[8]); /* false = no free mailbox */
bool bsp_can_receive(uint8_t data[8]);                 /* only rx_id gets through */
bool bsp_can_bus_off(void);
bool bsp_can_tx_pending(void);
void bsp_can_abort_tx(void);
void bsp_can_restart(void);

/* ---- Serial port (115200 8N1), used as a USB-CAN replacement on the bench ---- */
bool bsp_uart_write(const uint8_t *data, size_t len);  /* all or nothing */
bool bsp_uart_read(uint8_t *byte);

/* ---- Calibration storage: two independently erasable areas ---- */
const uint8_t *bsp_store_area(unsigned area);
bool bsp_store_erase(unsigned area);
bool bsp_store_write(unsigned area, const uint8_t *data, size_t len); /* len multiple of 16 */

/* ---- Misc ---- */
uint32_t bsp_millis(void);
void bsp_led(unsigned led, bool on);      /* 0 = running, 1 = fault */
void bsp_watchdog_feed(void);
bool bsp_reset_was_watchdog(void);

#endif
