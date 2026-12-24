/* NUCLEO-F446RE, for debugging before the real board exists.
 *
 * Analog 1-8       PA0 PA1 PC0 PC1 PC2 PC3 PA6 PA7   (through 33k / 49.9k dividers!)
 * Battery, 5 V A, B  PA4 PB0 PB1                     (build with NUCLEO_MONITORS=ON)
 * Frequency 1-4    PB6 PB7 PB8 PB9                   (TIM4)
 * CAN RX, TX       PA11 PA12                         (add a 3.3 V transceiver)
 * Serial           PA2 PA3, through the USB cable
 * LEDs             PA5 (LD2) running, PC10 fault (optional external LED)
 *
 * Clocks: 8 MHz from the ST-LINK -> 128 MHz core, APB1 32 MHz (CAN), its timers
 * 64 MHz, APB2 64 MHz, ADC 32 MHz. */
#include <string.h>

#include "stm32f4xx_hal.h"
#include "../common.h"
#include "app_config.h"
#include "messages.h"

#ifndef NUCLEO_MONITORS
#define NUCLEO_MONITORS 0
#endif

const uint32_t bsp_adc_full_scale = 4096;
const bool bsp_has_monitors = NUCLEO_MONITORS;
const uint32_t bsp_freq_timer_hz = 64000000;

static ADC_HandleTypeDef  adc;
static DMA_HandleTypeDef  adc_dma_ch;
static CAN_HandleTypeDef  can;
static IWDG_HandleTypeDef wdg;
static bool was_watchdog;

/* ---- LEDs ---- */
void bsp_led(unsigned led, bool on)
{
    if (led == 0)
        HAL_GPIO_WritePin(GPIOA, GPIO_PIN_5, on ? GPIO_PIN_SET : GPIO_PIN_RESET);
    else
        HAL_GPIO_WritePin(GPIOC, GPIO_PIN_10, on ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

/* Without the crystal clock the CAN timing would be off and disturb the bus,
 * so the board stays silent and flashes fast. */
static void no_clock(void)
{
    for (;;) {
        bsp_led(0, HAL_GetTick() / 100u % 2u);
        bsp_led(1, HAL_GetTick() / 100u % 2u);
    }
}

static void pins(GPIO_TypeDef *port, uint32_t pin, uint32_t mode, uint32_t pull, uint32_t af)
{
    GPIO_InitTypeDef g = {
        .Pin = pin, .Mode = mode, .Pull = pull, .Speed = GPIO_SPEED_FREQ_HIGH, .Alternate = af };
    HAL_GPIO_Init(port, &g);
}

static void clock_init(void)
{
    RCC_OscInitTypeDef osc = {
        .OscillatorType = RCC_OSCILLATORTYPE_HSE, .HSEState = RCC_HSE_BYPASS,
        .PLL = { .PLLState = RCC_PLL_ON, .PLLSource = RCC_PLLSOURCE_HSE,
                 .PLLM = 4, .PLLN = 128, .PLLP = RCC_PLLP_DIV2, .PLLQ = 8, .PLLR = 2 } };
    RCC_ClkInitTypeDef clk = {
        .ClockType = RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_HCLK |
                     RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2,
        .SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK, .AHBCLKDivider = RCC_SYSCLK_DIV1,
        .APB1CLKDivider = RCC_HCLK_DIV4, .APB2CLKDivider = RCC_HCLK_DIV2 };

    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);
    if (HAL_RCC_OscConfig(&osc) != HAL_OK || HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_4) != HAL_OK)
        no_clock();
    HAL_RCC_EnableCSS();
}

/* The clock security system found the crystal clock dead: go silent. The
 * watchdog then resets the board, which ends in no_clock(). */
void NMI_Handler(void)
{
    CAN1->MCR |= CAN_MCR_RESET;
    for (;;) { }
}

/* ---- ADC ---- */
static void adc_init(void)
{
    static const uint32_t channel[ADC_INPUTS] = {
        ADC_CHANNEL_0, ADC_CHANNEL_1, ADC_CHANNEL_10, ADC_CHANNEL_11, ADC_CHANNEL_12,
        ADC_CHANNEL_13, ADC_CHANNEL_6, ADC_CHANNEL_7, ADC_CHANNEL_4, ADC_CHANNEL_8, ADC_CHANNEL_9 };

    __HAL_RCC_ADC1_CLK_ENABLE();
    __HAL_RCC_DMA2_CLK_ENABLE();
    __HAL_RCC_TIM3_CLK_ENABLE();
    pins(GPIOA, GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_4 | GPIO_PIN_6 | GPIO_PIN_7,
         GPIO_MODE_ANALOG, GPIO_NOPULL, 0);
    pins(GPIOB, GPIO_PIN_0 | GPIO_PIN_1, GPIO_MODE_ANALOG, GPIO_NOPULL, 0);
    pins(GPIOC, GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2 | GPIO_PIN_3, GPIO_MODE_ANALOG, GPIO_NOPULL, 0);

    adc_dma_ch.Instance = DMA2_Stream0;
    adc_dma_ch.Init = (DMA_InitTypeDef){
        .Channel = DMA_CHANNEL_0, .Direction = DMA_PERIPH_TO_MEMORY,
        .PeriphInc = DMA_PINC_DISABLE, .MemInc = DMA_MINC_ENABLE,
        .PeriphDataAlignment = DMA_PDATAALIGN_HALFWORD, .MemDataAlignment = DMA_MDATAALIGN_HALFWORD,
        .Mode = DMA_CIRCULAR, .Priority = DMA_PRIORITY_HIGH, .FIFOMode = DMA_FIFOMODE_DISABLE };
    HAL_DMA_Init(&adc_dma_ch);
    __HAL_LINKDMA(&adc, DMA_Handle, adc_dma_ch);
    HAL_NVIC_SetPriority(DMA2_Stream0_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(DMA2_Stream0_IRQn);

    adc.Instance = ADC1;
    adc.Init = (ADC_InitTypeDef){
        .ClockPrescaler = ADC_CLOCK_SYNC_PCLK_DIV2, .Resolution = ADC_RESOLUTION_12B,
        .DataAlign = ADC_DATAALIGN_RIGHT, .ScanConvMode = ENABLE, .EOCSelection = ADC_EOC_SEQ_CONV,
        .ContinuousConvMode = DISABLE, .NbrOfConversion = ADC_INPUTS, .DiscontinuousConvMode = DISABLE,
        .ExternalTrigConv = ADC_EXTERNALTRIGCONV_T3_TRGO,
        .ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_RISING, .DMAContinuousRequests = ENABLE };
    HAL_ADC_Init(&adc);
    for (uint32_t i = 0; i < ADC_INPUTS; i++) {
        ADC_ChannelConfTypeDef c = {
            .Channel = channel[i], .Rank = i + 1u, .SamplingTime = ADC_SAMPLETIME_84CYCLES };
        HAL_ADC_ConfigChannel(&adc, &c);
    }
    HAL_ADC_Start_DMA(&adc, (uint32_t *)adc_dma, 2u * ADC_BLOCK_SCANS * ADC_INPUTS);

    TIM3->PSC = 0;
    TIM3->ARR = bsp_freq_timer_hz / ADC_SCAN_HZ - 1u;
    TIM3->CR2 = TIM_CR2_MMS_1; /* trigger output on update */
    TIM3->EGR = TIM_EGR_UG;
    TIM3->CR1 = TIM_CR1_CEN;
}

void DMA2_Stream0_IRQHandler(void) { HAL_DMA_IRQHandler(&adc_dma_ch); }
void HAL_ADC_ConvHalfCpltCallback(ADC_HandleTypeDef *h) { (void)h; adc_block_done(0); }
void HAL_ADC_ConvCpltCallback(ADC_HandleTypeDef *h) { (void)h; adc_block_done(1); }

/* ---- Frequency: TIM4 is 16-bit here, so its wraps are counted ---- */
static volatile uint32_t tim4_high;

static void freq_init(void)
{
    __HAL_RCC_TIM4_CLK_ENABLE();
    pins(GPIOB, GPIO_PIN_6 | GPIO_PIN_7 | GPIO_PIN_8 | GPIO_PIN_9,
         GPIO_MODE_AF_PP, GPIO_PULLDOWN, GPIO_AF2_TIM4);
    TIM4->ARR = 0xFFFF;
    /* Rising edges, ignoring pulses shorter than 8 x 32 / 64 MHz = 4 us. */
    TIM4->CCMR1 = TIM_CCMR1_CC1S_0 | TIM_CCMR1_IC1F | TIM_CCMR1_CC2S_0 | TIM_CCMR1_IC2F;
    TIM4->CCMR2 = TIM_CCMR2_CC3S_0 | TIM_CCMR2_IC3F | TIM_CCMR2_CC4S_0 | TIM_CCMR2_IC4F;
    TIM4->CCER = TIM_CCER_CC1E | TIM_CCER_CC2E | TIM_CCER_CC3E | TIM_CCER_CC4E;
    TIM4->EGR = TIM_EGR_UG;
    TIM4->SR = 0;
    TIM4->DIER = TIM_DIER_UIE | TIM_DIER_CC1IE | TIM_DIER_CC2IE | TIM_DIER_CC3IE | TIM_DIER_CC4IE;
    HAL_NVIC_SetPriority(TIM4_IRQn, 1, 0);
    HAL_NVIC_EnableIRQ(TIM4_IRQn);
    TIM4->CR1 = TIM_CR1_CEN;
}

void TIM4_IRQHandler(void)
{
    uint32_t sr = TIM4->SR;
    TIM4->SR = ~(sr & (TIM_SR_UIF | TIM_SR_CC1OF | TIM_SR_CC2OF | TIM_SR_CC3OF | TIM_SR_CC4OF));
    bool wrapped = sr & TIM_SR_UIF;
    for (unsigned ch = 0; ch < 4; ch++) {
        if (!(sr & (TIM_SR_CC1IF << ch)))
            continue;
        uint32_t t = (&TIM4->CCR1)[ch]; /* reading it clears the flag */
        /* With a wrap pending, a small value was captured after the wrap. */
        uint32_t high = tim4_high + (wrapped && t < 0x8000u ? 1u : 0u);
        edge_seen(ch, high << 16 | t, sr & (TIM_SR_CC1OF << ch));
    }
    if (wrapped)
        tim4_high++;
}

uint32_t bsp_freq_now(void)
{
    __disable_irq();
    uint32_t t = TIM4->CNT;
    uint32_t high = tim4_high;
    if ((TIM4->SR & TIM_SR_UIF) && t < 0x8000u)
        high++;
    __enable_irq();
    return high << 16 | t;
}

/* ---- CAN ---- */
void bsp_can_restart(void)
{
    /* Bus-off is left by passing through initialisation mode. The controller
     * then waits for a quiet bus by itself, so there is no need to wait here. */
    CAN1->MCR |= CAN_MCR_INRQ;
    for (unsigned i = 0; i < 1000 && !(CAN1->MSR & CAN_MSR_INAK); i++) { }
    CAN1->MCR &= ~CAN_MCR_INRQ;
}

bool bsp_can_init(uint32_t bitrate, uint16_t rx_id)
{
    __HAL_RCC_CAN1_CLK_ENABLE();
    pins(GPIOA, GPIO_PIN_11 | GPIO_PIN_12, GPIO_MODE_AF_PP, GPIO_PULLUP, GPIO_AF9_CAN1);

    can.Instance = CAN1;
    can.Init = (CAN_InitTypeDef){
        /* 32 MHz / 2 = 16 quanta per bit at 1 Mbit/s, sampled at 14/16 = 87.5 % */
        .Prescaler = 2000000u / bitrate, .Mode = CAN_MODE_NORMAL, .SyncJumpWidth = CAN_SJW_2TQ,
        .TimeSeg1 = CAN_BS1_13TQ, .TimeSeg2 = CAN_BS2_2TQ, .AutoBusOff = DISABLE,
        .AutoRetransmission = ENABLE, .TransmitFifoPriority = ENABLE };
    if (HAL_CAN_Init(&can) != HAL_OK)
        return false;
    CAN_FilterTypeDef f = {
        .FilterIdHigh = (uint32_t)rx_id << 5, .FilterMaskIdHigh = 0x7FFu << 5,
        .FilterMaskIdLow = CAN_ID_EXT | CAN_RTR_REMOTE, .FilterFIFOAssignment = CAN_FILTER_FIFO0,
        .FilterMode = CAN_FILTERMODE_IDMASK, .FilterScale = CAN_FILTERSCALE_32BIT,
        .FilterActivation = CAN_FILTER_ENABLE, .SlaveStartFilterBank = 14 };
    if (HAL_CAN_ConfigFilter(&can, &f) != HAL_OK)
        return false;
    /* Not HAL_CAN_Start(): it gives up when the bus is shorted at power-up. */
    bsp_can_restart();
    return true;
}

bool bsp_can_send(uint16_t id, const uint8_t data[8])
{
    CAN_TxHeaderTypeDef h = { .StdId = id, .IDE = CAN_ID_STD, .RTR = CAN_RTR_DATA, .DLC = 8 };
    uint32_t mailbox;
    return HAL_CAN_GetTxMailboxesFreeLevel(&can) &&
           HAL_CAN_AddTxMessage(&can, &h, data, &mailbox) == HAL_OK;
}

bool bsp_can_receive(uint8_t data[8])
{
    CAN_RxHeaderTypeDef h;
    return HAL_CAN_GetRxFifoFillLevel(&can, CAN_RX_FIFO0) &&
           HAL_CAN_GetRxMessage(&can, CAN_RX_FIFO0, &h, data) == HAL_OK && h.DLC == 8;
}

bool bsp_can_bus_off(void) { return CAN1->ESR & CAN_ESR_BOFF; }
bool bsp_can_tx_pending(void) { return HAL_CAN_GetTxMailboxesFreeLevel(&can) != 3; }
void bsp_can_abort_tx(void)
{
    HAL_CAN_AbortTxRequest(&can, CAN_TX_MAILBOX0 | CAN_TX_MAILBOX1 | CAN_TX_MAILBOX2);
}

/* ---- Serial ---- */
static void uart_init(void)
{
    __HAL_RCC_USART2_CLK_ENABLE();
    pins(GPIOA, GPIO_PIN_2 | GPIO_PIN_3, GPIO_MODE_AF_PP, GPIO_PULLUP, GPIO_AF7_USART2);
    USART2->BRR = (HAL_RCC_GetPCLK1Freq() + 57600u) / 115200u;
    USART2->CR1 = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE;
    HAL_NVIC_SetPriority(USART2_IRQn, 3, 0);
    HAL_NVIC_EnableIRQ(USART2_IRQn);
}

static void uart_kick(void)
{
    __disable_irq(); /* the interrupt changes CR1 too */
    USART2->CR1 |= USART_CR1_TXEIE;
    __enable_irq();
}

void USART2_IRQHandler(void)
{
    uint8_t byte;
    if (USART2->SR & (USART_SR_RXNE | USART_SR_ORE)) /* reading DR clears both */
        uart_received((uint8_t)USART2->DR);
    if ((USART2->CR1 & USART_CR1_TXEIE) && (USART2->SR & USART_SR_TXE)) {
        if (uart_next(&byte))
            USART2->DR = byte;
        else
            USART2->CR1 &= ~USART_CR1_TXEIE;
    }
}

/* ---- Calibration storage: the last two 128 KB sectors ---- */
const uint8_t *bsp_store_area(unsigned area)
{
    return (const uint8_t *)(0x08040000u + area * 0x20000u);
}

static void watchdog_limit(uint32_t ms) /* LSI 32 kHz / 128 = 250 Hz */
{
    wdg.Instance = IWDG;
    wdg.Init.Prescaler = IWDG_PRESCALER_128;
    wdg.Init.Reload = ms / 4u;
    HAL_IWDG_Init(&wdg);
}

bool bsp_store_erase(unsigned area)
{
    FLASH_EraseInitTypeDef e = {
        .TypeErase = FLASH_TYPEERASE_SECTORS, .Sector = FLASH_SECTOR_6 + area, .NbSectors = 1,
        .VoltageRange = FLASH_VOLTAGE_RANGE_3 };
    uint32_t bad;
    /* The whole chip stops for 1 to 2 s, because it runs from the same flash. */
    watchdog_limit(6000);
    HAL_FLASH_Unlock();
    bool ok = HAL_FLASHEx_Erase(&e, &bad) == HAL_OK;
    HAL_FLASH_Lock();
    watchdog_limit(100);
    return ok;
}

bool bsp_store_write(unsigned area, const uint8_t *data, size_t len)
{
    uint32_t address = (uint32_t)bsp_store_area(area);
    bool ok = true;
    HAL_FLASH_Unlock();
    for (size_t i = 0; ok && i < len; i += 4) {
        uint32_t word;
        memcpy(&word, data + i, 4);
        ok = HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, address + i, word) == HAL_OK;
    }
    HAL_FLASH_Lock();
    return ok;
}

/* ---- Misc ---- */
uint32_t bsp_millis(void) { return HAL_GetTick(); }
void bsp_watchdog_feed(void) { HAL_IWDG_Refresh(&wdg); }
bool bsp_reset_was_watchdog(void) { return was_watchdog; }
void SysTick_Handler(void) { HAL_IncTick(); }

void bsp_init(void)
{
    HAL_Init();
    __HAL_DBGMCU_FREEZE_IWDG(); /* no watchdog reset while a debugger pauses the chip */
    was_watchdog = __HAL_RCC_GET_FLAG(RCC_FLAG_IWDGRST);
    __HAL_RCC_CLEAR_RESET_FLAGS();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    pins(GPIOA, GPIO_PIN_5, GPIO_MODE_OUTPUT_PP, GPIO_NOPULL, 0);
    pins(GPIOC, GPIO_PIN_10, GPIO_MODE_OUTPUT_PP, GPIO_NOPULL, 0);
    clock_init();
    bsp_can_init(app_config.bitrate, (uint16_t)(app_config.base_id + MSG_CMD));
    uart_init();
    freq_init();
    watchdog_limit(100);
    adc_init();
}
