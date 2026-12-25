/* The real board: STM32U535RBT6. Pin map agreed with the KiCad project.
 *
 * Analog 1-8     PA0 to PA7                 ADC1 channels 5 to 12
 * Analog 9-16    PC0 to PC5, PB0, PB1       ADC1 channels 1 to 4, 13 to 16
 * Monitors       PB2, ADC1 channel 17, from a TMUX1308: S0 = PB12, S1 = PB13
 *                (0 battery, 1 sensor 5 V A, 2 sensor 5 V B)
 * CAN RX, TX     PA11 PA12                  FDCAN1, classic frames only
 * Serial (J1)    PA9 PA10                   USART1
 * LEDs           PC13 running, PC14 fault
 *
 * Clocks: 16 MHz crystal -> 80 MHz core and buses; CAN and ADC run straight
 * from the crystal. */
#include <string.h>

#include "stm32u5xx_hal.h"
#define ADC_WIRED ADC_INPUTS
#include "../common.h"
#include "app_config.h"
#include "messages.h"

const uint32_t bsp_adc_full_scale = 16384;
const bool bsp_has_monitors = true;
#define TIMER_HZ 80000000u

static ADC_HandleTypeDef   adc;
static DMA_HandleTypeDef   adc_dma_ch;
static DMA_NodeTypeDef     adc_node;
static DMA_QListTypeDef    adc_list;
static FDCAN_HandleTypeDef can;
static IWDG_HandleTypeDef  wdg;
static bool was_watchdog;

/* ---- LEDs ---- */
void bsp_led(unsigned led, bool on)
{
    HAL_GPIO_WritePin(GPIOC, led == 0 ? GPIO_PIN_13 : GPIO_PIN_14,
                      on ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

/* Without the crystal the CAN timing would be off and disturb the bus, so the
 * board stays silent and flashes fast. */
static void no_clock(void)
{
    for (;;) {
        bsp_led(0, HAL_GetTick() / 100u % 2u);
        bsp_led(1, HAL_GetTick() / 100u % 2u);
    }
}

static void pins(GPIO_TypeDef *port, uint32_t pin, uint32_t mode, uint32_t speed, uint32_t af)
{
    GPIO_InitTypeDef g = {
        .Pin = pin, .Mode = mode, .Pull = GPIO_NOPULL, .Speed = speed, .Alternate = af };
    HAL_GPIO_Init(port, &g);
}

static void clock_init(void)
{
    RCC_OscInitTypeDef osc = {
        .OscillatorType = RCC_OSCILLATORTYPE_HSE, .HSEState = RCC_HSE_ON,
        .PLL = { .PLLState = RCC_PLL_ON, .PLLSource = RCC_PLLSOURCE_HSE,
                 .PLLMBOOST = RCC_PLLMBOOST_DIV1, .PLLM = 1, .PLLN = 10,
                 .PLLP = 2, .PLLQ = 2, .PLLR = 2,
                 .PLLRGE = RCC_PLLVCIRANGE_1, .PLLFRACN = 0 } };
    RCC_ClkInitTypeDef clk = {
        .ClockType = RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_PCLK1 |
                     RCC_CLOCKTYPE_PCLK2 | RCC_CLOCKTYPE_PCLK3,
        .SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK, .AHBCLKDivider = RCC_SYSCLK_DIV1,
        .APB1CLKDivider = RCC_HCLK_DIV1, .APB2CLKDivider = RCC_HCLK_DIV1,
        .APB3CLKDivider = RCC_HCLK_DIV1 };
    RCC_PeriphCLKInitTypeDef per = {
        .PeriphClockSelection = RCC_PERIPHCLK_FDCAN1 | RCC_PERIPHCLK_ADCDAC,
        .Fdcan1ClockSelection = RCC_FDCAN1CLKSOURCE_HSE,
        .AdcDacClockSelection = RCC_ADCDACCLKSOURCE_HSE };

    __HAL_RCC_PWR_CLK_ENABLE();
    /* Range 2 is good for up to 110 MHz. */
    if (HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE2) != HAL_OK ||
        HAL_RCC_OscConfig(&osc) != HAL_OK ||
        HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_3) != HAL_OK ||
        HAL_RCCEx_PeriphCLKConfig(&per) != HAL_OK)
        no_clock();
    HAL_RCC_EnableCSS();
}

void NMI_Handler(void)
{
    /* Power lost while writing a calibration can leave 16 bytes that fail the
     * flash's own error check, and reading them lands here. Carry on: the
     * calibration's CRC then rejects that copy. */
    if (FLASH->ECCR & FLASH_ECCR_ECCD) {
        FLASH->ECCR |= FLASH_ECCR_ECCD;
        return;
    }
    /* The crystal stopped: go silent. The watchdog then resets the board, which
     * ends in no_clock(). */
    FDCAN1->CCCR |= FDCAN_CCCR_INIT;
    for (;;) { }
}

/* ---- ADC ---- */
static void monitor_select(unsigned monitor)
{
    GPIOB->BSRR = (GPIO_PIN_12 | GPIO_PIN_13) << 16 | monitor << 12; /* set wins over reset */
}

/* Runs as the last scan of a block ends, so this is the reading of the scan before
 * it, 1.6 ms or more after the multiplexer moved. */
static uint16_t monitor_read(const uint16_t *block)
{
    (void)block;
    return (uint16_t)ADC1->JDR1;
}

bool bsp_adc_take_block(adc_block_t *out) { return adc_take(out); }

static void adc_init(void)
{
    static const uint32_t channel[ADC_INPUTS] = {
        ADC_CHANNEL_5, ADC_CHANNEL_6, ADC_CHANNEL_7, ADC_CHANNEL_8, ADC_CHANNEL_9, ADC_CHANNEL_10,
        ADC_CHANNEL_11, ADC_CHANNEL_12, ADC_CHANNEL_1, ADC_CHANNEL_2, ADC_CHANNEL_3, ADC_CHANNEL_4,
        ADC_CHANNEL_13, ADC_CHANNEL_14, ADC_CHANNEL_15, ADC_CHANNEL_16 };
    static const uint32_t rank[ADC_INPUTS] = {
        ADC_REGULAR_RANK_1, ADC_REGULAR_RANK_2, ADC_REGULAR_RANK_3, ADC_REGULAR_RANK_4,
        ADC_REGULAR_RANK_5, ADC_REGULAR_RANK_6, ADC_REGULAR_RANK_7, ADC_REGULAR_RANK_8,
        ADC_REGULAR_RANK_9, ADC_REGULAR_RANK_10, ADC_REGULAR_RANK_11, ADC_REGULAR_RANK_12,
        ADC_REGULAR_RANK_13, ADC_REGULAR_RANK_14, ADC_REGULAR_RANK_15, ADC_REGULAR_RANK_16 };

    HAL_PWREx_EnableVddA();
    __HAL_RCC_ADC12_CLK_ENABLE();
    __HAL_RCC_GPDMA1_CLK_ENABLE();
    __HAL_RCC_TIM6_CLK_ENABLE();
    pins(GPIOA, GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2 | GPIO_PIN_3 | GPIO_PIN_4 | GPIO_PIN_5 |
         GPIO_PIN_6 | GPIO_PIN_7, GPIO_MODE_ANALOG, 0, 0);
    pins(GPIOB, GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2, GPIO_MODE_ANALOG, 0, 0);
    pins(GPIOC, GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2 | GPIO_PIN_3 | GPIO_PIN_4 | GPIO_PIN_5,
         GPIO_MODE_ANALOG, 0, 0);
    pins(GPIOB, GPIO_PIN_12 | GPIO_PIN_13, GPIO_MODE_OUTPUT_PP, GPIO_SPEED_FREQ_LOW, 0);

    adc.Instance = ADC1;
    adc.Init = (ADC_InitTypeDef){
        .ClockPrescaler = ADC_CLOCK_ASYNC_DIV1, .Resolution = ADC_RESOLUTION_14B,
        .GainCompensation = 0, .ScanConvMode = ADC_SCAN_ENABLE, .DataAlign = ADC_DATAALIGN_RIGHT,
        .EOCSelection = ADC_EOC_SEQ_CONV, .NbrOfConversion = ADC_INPUTS,
        .ExternalTrigConv = ADC_EXTERNALTRIG_T6_TRGO,
        .ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_RISING,
        .ConversionDataManagement = ADC_CONVERSIONDATA_DMA_CIRCULAR,
        .Overrun = ADC_OVR_DATA_OVERWRITTEN, .LeftBitShift = ADC_LEFTBITSHIFT_NONE,
        .TriggerFrequencyMode = ADC_TRIGGER_FREQ_HIGH };
    bool ok = HAL_ADC_Init(&adc) == HAL_OK;
    for (unsigned i = 0; i < ADC_INPUTS; i++) {
        ADC_ChannelConfTypeDef c = {
            .Channel = channel[i], .Rank = rank[i], .SamplingTime = ADC_SAMPLETIME_68CYCLES,
            .SingleDiff = ADC_SINGLE_ENDED, .OffsetNumber = ADC_OFFSET_NONE };
        ok &= HAL_ADC_ConfigChannel(&adc, &c) == HAL_OK;
    }
    /* A scan holds 16 channels at most. The 17th, the monitors, is converted by the
     * injected group, which the hardware starts after each scan. */
    ADC_InjectionConfTypeDef monitor = {
        .InjectedChannel = ADC_CHANNEL_17, .InjectedRank = ADC_INJECTED_RANK_1,
        .InjectedSamplingTime = ADC_SAMPLETIME_68CYCLES, .InjectedSingleDiff = ADC_SINGLE_ENDED,
        .InjectedOffsetNumber = ADC_OFFSET_NONE, .InjectedNbrOfConversion = 1,
        .InjectedDiscontinuousConvMode = DISABLE, .AutoInjectedConv = ENABLE,
        .ExternalTrigInjecConv = ADC_INJECTED_SOFTWARE_START,
        .ExternalTrigInjecConvEdge = ADC_EXTERNALTRIGINJECCONV_EDGE_NONE,
        .InjecOversamplingMode = DISABLE };
    ok &= HAL_ADCEx_InjectedConfigChannel(&adc, &monitor) == HAL_OK;
    ok &= HAL_ADCEx_Calibration_Start(&adc, ADC_CALIB_OFFSET_LINEARITY, ADC_SINGLE_ENDED) == HAL_OK;

    /* One DMA block that restarts itself for ever. */
    DMA_NodeConfTypeDef node = {
        .NodeType = DMA_GPDMA_LINEAR_NODE,
        .Init = { .Request = GPDMA1_REQUEST_ADC1, .BlkHWRequest = DMA_BREQ_SINGLE_BURST,
                  .Direction = DMA_PERIPH_TO_MEMORY, .SrcInc = DMA_SINC_FIXED,
                  .DestInc = DMA_DINC_INCREMENTED, .SrcDataWidth = DMA_SRC_DATAWIDTH_HALFWORD,
                  .DestDataWidth = DMA_DEST_DATAWIDTH_HALFWORD, .SrcBurstLength = 1,
                  .DestBurstLength = 1,
                  .TransferAllocatedPort = DMA_SRC_ALLOCATED_PORT0 | DMA_DEST_ALLOCATED_PORT0,
                  .TransferEventMode = DMA_TCEM_BLOCK_TRANSFER, .Mode = DMA_NORMAL },
        .TriggerConfig = { .TriggerPolarity = DMA_TRIG_POLARITY_MASKED },
        .DataHandlingConfig = { .DataExchange = DMA_EXCHANGE_NONE,
                                .DataAlignment = DMA_DATA_RIGHTALIGN_ZEROPADDED } };
    ok &= HAL_DMAEx_List_BuildNode(&node, &adc_node) == HAL_OK;
    ok &= HAL_DMAEx_List_InsertNode_Tail(&adc_list, &adc_node) == HAL_OK;
    ok &= HAL_DMAEx_List_SetCircularMode(&adc_list) == HAL_OK;

    adc_dma_ch.Instance = GPDMA1_Channel0;
    adc_dma_ch.InitLinkedList = (DMA_InitLinkedListTypeDef){
        .Priority = DMA_HIGH_PRIORITY, .LinkStepMode = DMA_LSM_FULL_EXECUTION,
        .LinkAllocatedPort = DMA_LINK_ALLOCATED_PORT0,
        .TransferEventMode = DMA_TCEM_BLOCK_TRANSFER, .LinkedListMode = DMA_LINKEDLIST_CIRCULAR };
    ok &= HAL_DMAEx_List_Init(&adc_dma_ch) == HAL_OK;
    ok &= HAL_DMAEx_List_LinkQ(&adc_dma_ch, &adc_list) == HAL_OK;
    __HAL_LINKDMA(&adc, DMA_Handle, adc_dma_ch);
    HAL_NVIC_SetPriority(GPDMA1_Channel0_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(GPDMA1_Channel0_IRQn);
    ok &= HAL_ADC_Start_DMA(&adc, (uint32_t *)adc_dma, 2u * ADC_BLOCK_SCANS * ADC_INPUTS) == HAL_OK;
    (void)ok; /* without ADC blocks the watchdog resets the board and flags it */

    TIM6->PSC = 0;
    TIM6->ARR = TIMER_HZ / ADC_SCAN_HZ - 1u;
    TIM6->CR2 = TIM_CR2_MMS_1; /* trigger output on update */
    TIM6->EGR = TIM_EGR_UG;
    TIM6->CR1 = TIM_CR1_CEN;
}

void GPDMA1_Channel0_IRQHandler(void) { HAL_DMA_IRQHandler(&adc_dma_ch); }
void HAL_ADC_ConvHalfCpltCallback(ADC_HandleTypeDef *h) { (void)h; adc_block_done(0); }
void HAL_ADC_ConvCpltCallback(ADC_HandleTypeDef *h) { (void)h; adc_block_done(1); }

/* ---- CAN ---- */
bool bsp_can_init(uint32_t bitrate, uint16_t rx_id)
{
    __HAL_RCC_FDCAN1_CLK_ENABLE();
    pins(GPIOA, GPIO_PIN_11 | GPIO_PIN_12, GPIO_MODE_AF_PP, GPIO_SPEED_FREQ_HIGH, GPIO_AF9_FDCAN1);

    can.Instance = FDCAN1;
    can.Init = (FDCAN_InitTypeDef){
        .ClockDivider = FDCAN_CLOCK_DIV1, .FrameFormat = FDCAN_FRAME_CLASSIC,
        .Mode = FDCAN_MODE_NORMAL, .AutoRetransmission = ENABLE, .TransmitPause = DISABLE,
        .ProtocolException = DISABLE,
        /* 16 MHz = 16 quanta per bit at 1 Mbit/s, sampled at 14/16 = 87.5 % */
        .NominalPrescaler = 1000000u / bitrate, .NominalSyncJumpWidth = 2,
        .NominalTimeSeg1 = 13, .NominalTimeSeg2 = 2,
        .DataPrescaler = 1, .DataSyncJumpWidth = 1, .DataTimeSeg1 = 1, .DataTimeSeg2 = 1,
        .StdFiltersNbr = 1, .ExtFiltersNbr = 0,
        /* FIFO only, never mixed with buffers, so frames keep their order. */
        .TxFifoQueueMode = FDCAN_TX_FIFO_OPERATION };
    FDCAN_FilterTypeDef f = {
        .IdType = FDCAN_STANDARD_ID, .FilterIndex = 0, .FilterType = FDCAN_FILTER_MASK,
        .FilterConfig = FDCAN_FILTER_TO_RXFIFO0, .FilterID1 = rx_id, .FilterID2 = 0x7FF };
    return HAL_FDCAN_Init(&can) == HAL_OK && HAL_FDCAN_ConfigFilter(&can, &f) == HAL_OK &&
           HAL_FDCAN_ConfigGlobalFilter(&can, FDCAN_REJECT, FDCAN_REJECT, FDCAN_REJECT_REMOTE,
                                        FDCAN_REJECT_REMOTE) == HAL_OK &&
           HAL_FDCAN_Start(&can) == HAL_OK;
}

bool bsp_can_send(uint16_t id, const uint8_t data[8])
{
    FDCAN_TxHeaderTypeDef h = {
        .Identifier = id, .IdType = FDCAN_STANDARD_ID, .TxFrameType = FDCAN_DATA_FRAME,
        .DataLength = FDCAN_DLC_BYTES_8, .ErrorStateIndicator = FDCAN_ESI_ACTIVE,
        .BitRateSwitch = FDCAN_BRS_OFF, .FDFormat = FDCAN_CLASSIC_CAN,
        .TxEventFifoControl = FDCAN_NO_TX_EVENTS };
    return HAL_FDCAN_GetTxFifoFreeLevel(&can) &&
           HAL_FDCAN_AddMessageToTxFifoQ(&can, &h, data) == HAL_OK;
}

bool bsp_can_receive(uint8_t data[8])
{
    FDCAN_RxHeaderTypeDef h;
    uint8_t buffer[64]; /* the HAL copies as many bytes as the frame claims */
    if (!HAL_FDCAN_GetRxFifoFillLevel(&can, FDCAN_RX_FIFO0) ||
        HAL_FDCAN_GetRxMessage(&can, FDCAN_RX_FIFO0, &h, buffer) != HAL_OK ||
        h.DataLength != FDCAN_DLC_BYTES_8)
        return false;
    memcpy(data, buffer, 8);
    return true;
}

bool bsp_can_bus_off(void) { return FDCAN1->PSR & FDCAN_PSR_BO; }
bool bsp_can_tx_pending(void) { return FDCAN1->TXBRP != 0; }

/* The controller sets INIT by itself at bus-off. Once it is cleared, it waits
 * for a quiet bus and carries on. */
void bsp_can_restart(void) { FDCAN1->CCCR &= ~FDCAN_CCCR_INIT; }

/* The transmit FIFO cannot be cancelled frame by frame, but entering
 * configuration mode empties it. */
void bsp_can_abort_tx(void)
{
    FDCAN1->CCCR |= FDCAN_CCCR_INIT;
    for (unsigned i = 0; i < 10000 && !(FDCAN1->CCCR & FDCAN_CCCR_INIT); i++) { }
    FDCAN1->CCCR |= FDCAN_CCCR_CCE;
    FDCAN1->CCCR &= ~FDCAN_CCCR_INIT; /* also clears CCE */
}

/* ---- Serial ---- */
static void uart_init(void)
{
    __HAL_RCC_USART1_CLK_ENABLE();
    pins(GPIOA, GPIO_PIN_9, GPIO_MODE_AF_PP, GPIO_SPEED_FREQ_LOW, GPIO_AF7_USART1);
    GPIO_InitTypeDef rx = { .Pin = GPIO_PIN_10, .Mode = GPIO_MODE_AF_PP, .Pull = GPIO_PULLUP,
                            .Alternate = GPIO_AF7_USART1 }; /* J1 is usually unplugged */
    HAL_GPIO_Init(GPIOA, &rx);
    USART1->BRR = (HAL_RCC_GetPCLK2Freq() + 57600u) / 115200u;
    USART1->CR1 = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE_RXFNEIE;
    HAL_NVIC_SetPriority(USART1_IRQn, 3, 0);
    HAL_NVIC_EnableIRQ(USART1_IRQn);
}

static void uart_kick(void)
{
    __disable_irq(); /* the interrupt changes CR1 too */
    USART1->CR1 |= USART_CR1_TXEIE_TXFNFIE;
    __enable_irq();
}

void USART1_IRQHandler(void)
{
    uint8_t byte;
    if (USART1->ISR & USART_ISR_RXNE_RXFNE)
        uart_received((uint8_t)USART1->RDR);
    USART1->ICR = USART_ICR_ORECF;
    if ((USART1->CR1 & USART_CR1_TXEIE_TXFNFIE) && (USART1->ISR & USART_ISR_TXE_TXFNF)) {
        if (uart_next(&byte))
            USART1->TDR = byte;
        else
            USART1->CR1 &= ~USART_CR1_TXEIE_TXFNFIE;
    }
}

/* ---- Calibration storage: the last two 8 KB pages of bank 2 ----
 * The program sits in bank 1 as long as it is under 64 KB, and then keeps
 * running while these pages are erased and written. */
#define STORE_PAGE 6u
#define STORE_BASE (0x08010000u + STORE_PAGE * 0x2000u)

const uint8_t *bsp_store_area(unsigned area)
{
    return (const uint8_t *)(STORE_BASE + area * 0x2000u);
}

bool bsp_store_erase(unsigned area)
{
    FLASH_EraseInitTypeDef e = { .TypeErase = FLASH_TYPEERASE_PAGES, .Banks = FLASH_BANK_2,
                                 .Page = STORE_PAGE + area, .NbPages = 1 };
    uint32_t bad;
    if (!(FLASH->OPTR & FLASH_OPTR_DUALBANK))
        return false; /* changed option bytes: the page numbers would be wrong */
    HAL_FLASH_Unlock();
    __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_ALL_ERRORS);
    bool ok = HAL_FLASHEx_Erase(&e, &bad) == HAL_OK;
    HAL_FLASH_Lock();
    HAL_ICACHE_Invalidate(); /* it would keep serving the old contents */
    return ok;
}

bool bsp_store_write(unsigned area, const uint8_t *data, size_t len)
{
    uint32_t address = (uint32_t)bsp_store_area(area);
    bool ok = true;
    HAL_FLASH_Unlock();
    for (size_t i = 0; ok && i < len; i += 16) {
        uint32_t words[4];
        memcpy(words, data + i, 16);
        ok = HAL_FLASH_Program(FLASH_TYPEPROGRAM_QUADWORD, address + i, (uint32_t)words) == HAL_OK;
    }
    HAL_FLASH_Lock();
    HAL_ICACHE_Invalidate();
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
    HAL_ICACHE_Enable();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    pins(GPIOC, GPIO_PIN_13 | GPIO_PIN_14, GPIO_MODE_OUTPUT_PP, GPIO_SPEED_FREQ_LOW, 0);
    clock_init();
    bsp_can_init(app_config.bitrate, (uint16_t)(app_config.base_id + MSG_CMD));
    uart_init();

    wdg.Instance = IWDG;
    wdg.Init = (IWDG_InitTypeDef){ /* LSI 32 kHz / 128 = 250 Hz, 25 counts = 100 ms */
        .Prescaler = IWDG_PRESCALER_128, .Reload = 25, .Window = IWDG_WINDOW_DISABLE,
        .EWI = IWDG_EWI_DISABLE };
    HAL_IWDG_Init(&wdg);
    adc_init();
}
