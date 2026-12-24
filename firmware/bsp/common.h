/* Pieces that are the same on both MCUs: serial buffers, ADC block hand-over
 * and edge counting. Each bsp.c includes this file once. */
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

/* ---- ADC: DMA fills two blocks in turn ---- */
static uint16_t adc_dma[2][ADC_BLOCK_SCANS * ADC_INPUTS];
static const uint16_t *volatile adc_ready;
static volatile bool adc_missed;

static inline void adc_block_done(unsigned half)
{
    if (adc_ready)
        adc_missed = true;
    adc_ready = adc_dma[half];
}

const uint16_t *bsp_adc_take_block(void)
{
    __disable_irq();
    const uint16_t *block = adc_ready;
    adc_ready = NULL;
    __enable_irq();
    return block;
}

bool bsp_adc_overrun(void)
{
    __disable_irq();
    bool missed = adc_missed;
    adc_missed = false;
    __enable_irq();
    return missed;
}

/* ---- Frequency ---- */
static volatile uint32_t edge_count[4], edge_time[4];

static inline void edge_seen(unsigned ch, uint32_t time, bool one_lost)
{
    edge_count[ch] += one_lost ? 2u : 1u;
    edge_time[ch] = time;
}

uint32_t bsp_freq_take(unsigned ch, uint32_t *last)
{
    __disable_irq();
    uint32_t n = edge_count[ch];
    edge_count[ch] = 0;
    *last = edge_time[ch];
    __enable_irq();
    return n;
}

#endif
