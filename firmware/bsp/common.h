/* Pieces that are the same on both MCUs: serial buffers and ADC block
 * hand-over. Each bsp.c includes this file once. */
#ifndef BSP_COMMON_H
#define BSP_COMMON_H

#include "bsp.h"

/* ---- Serial ---- */
#define UART_RX_SIZE 256u
#define UART_TX_SIZE 1024u
static volatile uint8_t  uart_rx[UART_RX_SIZE], uart_tx[UART_TX_SIZE];
static volatile uint32_t uart_rx_head, uart_rx_tail, uart_tx_head, uart_tx_tail;

static void uart_kick(void); /* enable the "transmit register empty" interrupt */

bool bsp_uart_write(const uint8_t *data, size_t len)
{
    uint32_t head = uart_tx_head;
    if (len > UART_TX_SIZE - (head - uart_tx_tail))
        return false;
    while (len--)
        uart_tx[head++ % UART_TX_SIZE] = *data++;
    uart_tx_head = head;
    uart_kick();
    return true;
}

bool bsp_uart_read(uint8_t *byte)
{
    if (uart_rx_tail == uart_rx_head)
        return false;
    *byte = uart_rx[uart_rx_tail % UART_RX_SIZE];
    uart_rx_tail++;
    return true;
}

static inline void uart_received(uint8_t byte)
{
    if (uart_rx_head - uart_rx_tail < UART_RX_SIZE)
        uart_rx[uart_rx_head++ % UART_RX_SIZE] = byte;
}

static inline bool uart_next(uint8_t *byte)
{
    if (uart_tx_tail == uart_tx_head)
        return false;
    *byte = uart_tx[uart_tx_tail++ % UART_TX_SIZE];
    return true;
}

/* ---- ADC: DMA fills two blocks in turn ----
 * The target defines ADC_WIRED, the number of inputs its scan covers. */
static uint16_t adc_dma[2][ADC_BLOCK_SCANS * ADC_WIRED];
static adc_block_t adc_ready;
static volatile bool adc_missed;

static void monitor_select(unsigned monitor); /* set the multiplexer */
static uint16_t monitor_read(const uint16_t *block);

/* From the DMA interrupt, at the end of each block. */
static inline void adc_block_done(unsigned half)
{
    static uint8_t selected;
    if (adc_ready.scans)
        adc_missed = true;
    adc_ready.scans = adc_dma[half];
    adc_ready.monitor = selected;
    adc_ready.monitor_value = monitor_read(adc_dma[half]);
    selected = (uint8_t)((selected + 1u) % MONITORS);
    monitor_select(selected);
}

static bool adc_take(adc_block_t *block)
{
    __disable_irq();
    *block = adc_ready;
    adc_ready.scans = NULL;
    __enable_irq();
    return block->scans != NULL;
}

bool bsp_adc_overrun(void)
{
    __disable_irq();
    bool missed = adc_missed;
    adc_missed = false;
    __enable_irq();
    return missed;
}

#endif
