/*
 * main.c: CAN bootloader for the NUCLEO-H723ZG (flash sector 0).
 *
 * Boot: clock, FDCAN1, announce, then a 200 ms window. A HELLO in the window
 * keeps us here; otherwise a valid app is started. Once in the loop, 30 s
 * without a frame for this node also starts a valid app. Bare metal polling:
 * only SysTick runs, FDCAN interrupts stay off.
 */
#include <stdint.h>
#include <string.h>

#include "bl_core.h"
#include "bl_hw.h"
#include "blproto.h"
#include "flash_glue.h"

#ifndef BL_NODE_ID
#define BL_NODE_ID 1
#endif
#if (BL_NODE_ID < 0) || (BL_NODE_ID > 15)
#error "BL_NODE_ID must be 0..15"
#endif

#define BL_VECT_TAB_ADDR 0x08000000U   /* this bootloader's vector table */
#define BL_WINDOW_MS 200U              /* HELLO window after the announce */
#define BL_IDLE_TIMEOUT_MS 30000U      /* no frame for this node: start the app */
#define BL_TX_DRAIN_MS 10U             /* max wait for the RUN reply to leave the wire */
#define BL_TX_FIFO_ELMTS 16U           /* TxFifoQueueElmtsNbr */
#define BL_LED_DELAY_LOOPS 2000000U    /* Error_Handler blink half period */

/* Vector sanity: SP in DTCM or RAM_D1 (end inclusive: a full descending
 * stack starts one past the top), reset vector odd and inside the app region
 * below the record. */
#define BL_DTCM_BASE 0x20000000U
#define BL_DTCM_END 0x20020000U
#define BL_RAMD1_BASE 0x24000000U
#define BL_RAMD1_END 0x24050000U
#define BL_VEC_MAX (BL_APP_BASE_ADDR + BL_RECORD_OFFSET)

#define BL_NVIC_REGS 8U                /* ICER/ICPR registers on the H723 (up to 240 IRQs) */

static FDCAN_HandleTypeDef hfdcan1;
static BlCore_t bl;
/* Replies use the ID format of the last host frame (some USB adapters only pass 29-bit frames) */
static uint32_t replyIdType = FDCAN_STANDARD_ID;

static void SystemClock_Config(void);
static void MX_FDCAN1_Init(void);
static void canRxConfig(void);
static int canSend(const BlFrame_t *f);
static int canReceive(BlFrame_t *f);
static int appVectorsOk(void);
static int appValid(void);
static void startApp(void);

int main(void)
{
    BlFlashOps_t ops;
    BlFrame_t rx;
    BlFrame_t reply;
    uint32_t windowStart;
    uint32_t lastRx;
    uint32_t now;
    int windowOpen = 1;
    int helloSeen = 0;

    /* The vector table is this image's, at the bottom of flash. */
    SCB->VTOR = BL_VECT_TAB_ADDR;
    __DSB();

    if (HAL_Init() != HAL_OK) {
        Error_Handler();
    }
    SystemClock_Config();
    MX_FDCAN1_Init();
    canRxConfig();
    if (HAL_FDCAN_Start(&hfdcan1) != HAL_OK) {
        Error_Handler();
    }

    flashGlueInit(&ops);
    blCoreInit(&bl, &ops, (uint8_t)BL_NODE_ID);

    blCoreAnnounce(&bl, &reply);
    /* A full TX FIFO only drops the announce; HELLO/INFO still work. */
    (void)canSend(&reply);

    windowStart = HAL_GetTick();
    lastRx = windowStart;

    for (;;) {
        /* Drain the RX FIFO before any timer decision, so a HELLO that arrived
         * while a slow step ran is never missed. */
        while (canReceive(&rx) != 0) {
            lastRx = HAL_GetTick();
            if (rx.id == BL_ID_CMD(BL_NODE_ID) && rx.dlc >= 1U && rx.data[0] == BL_CMD_HELLO) {
                helloSeen = 1;
            }
            if (rx.id == BL_ID_CMD(BL_NODE_ID) && rx.dlc == 1U && rx.data[0] == BL_CMD_RUN
                && appVectorsOk() == 0) {
                /* RUN with unusable vectors: answer NO_APP here, bl_core never
                 * sees the frame (it would answer OK and we could not start). */
                blPackReply((uint8_t)BL_NODE_ID, BL_CMD_RUN, BL_ST_NO_APP, 0U, &reply);
                (void)canSend(&reply);
                continue;
            }
            if (blCoreOnFrame(&bl, &rx, &reply) != 0) {
                /* A dropped reply is retried by the host. */
                (void)canSend(&reply);
            }
            if (rx.id == BL_ID_CMD(BL_NODE_ID) && rx.dlc >= 1U && rx.data[0] == BL_CMD_RUN
                && blCoreRunRequested(&bl) != 0) {
                uint32_t t0 = HAL_GetTick();

                /* bl_core only answers RUN with OK after the record and CRC
                 * checked out, so only the vectors are checked again here.
                 * Let the OK reply leave before FDCAN stops. */
                if (appVectorsOk() != 0) {
                    while (HAL_FDCAN_GetTxFifoFreeLevel(&hfdcan1) < BL_TX_FIFO_ELMTS
                           && (HAL_GetTick() - t0) < BL_TX_DRAIN_MS) {
                    }
                    startApp();
                }
            }
        }

        now = HAL_GetTick();
        if (windowOpen != 0 && (now - windowStart) >= BL_WINDOW_MS) {
            windowOpen = 0;
            if (helloSeen == 0 && appValid() != 0
                && HAL_FDCAN_GetRxFifoFillLevel(&hfdcan1, FDCAN_RX_FIFO0) == 0U) {
                startApp();
            }
            lastRx = HAL_GetTick();
        } else if (windowOpen == 0 && (now - lastRx) >= BL_IDLE_TIMEOUT_MS) {
            if (appValid() != 0
                && HAL_FDCAN_GetRxFifoFillLevel(&hfdcan1, FDCAN_RX_FIFO0) == 0U) {
                startApp();
            }
            lastRx = HAL_GetTick();
        }
    }
}

/**
  * @brief  Checks the app's initial SP and reset vector.
  * @retval 1 if both look sane, 0 otherwise
  */
static int appVectorsOk(void)
{
    const uint32_t *vt = (const uint32_t *)BL_APP_BASE_ADDR;
    uint32_t sp = vt[0];
    uint32_t vec = vt[1];
    uint32_t entry = vec & ~1U;
    int spOk = ((sp > BL_DTCM_BASE) && (sp <= BL_DTCM_END))
            || ((sp > BL_RAMD1_BASE) && (sp <= BL_RAMD1_END));
    int vecOk = ((vec & 1U) != 0U) && (entry >= BL_APP_BASE_ADDR) && (entry < BL_VEC_MAX);

    return (spOk && vecOk) ? 1 : 0;
}

/**
  * @brief  Valid app = record and CRC (bl_core) and sane vectors (glue).
  * @retval 1 if valid, 0 otherwise
  */
static int appValid(void)
{
    if (appVectorsOk() == 0) {
        return 0;
    }
    return (blCoreAppValid(&bl) != 0) ? 1 : 0;
}

/**
  * @brief  Tears the bootloader down and jumps to the app. Returns only if
  *         the vectors fail the check; a failing HAL call ends in Error_Handler.
  */
static void startApp(void)
{
    const uint32_t *vt = (const uint32_t *)BL_APP_BASE_ADDR;
    uint32_t sp;
    uint32_t vec;
    void (*entry)(void);

    if (appVectorsOk() == 0) {
        return;
    }
    sp = vt[0];
    vec = vt[1];

    if (HAL_FDCAN_Stop(&hfdcan1) != HAL_OK) {
        Error_Handler();
    }
    if (HAL_FDCAN_DeInit(&hfdcan1) != HAL_OK) {
        Error_Handler();
    }
    if (HAL_RCC_DeInit() != HAL_OK) {
        Error_Handler();
    }
    if (HAL_DeInit() != HAL_OK) {
        Error_Handler();
    }

    SysTick->CTRL = 0U;
    SysTick->LOAD = 0U;
    SysTick->VAL = 0U;
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;

    for (uint32_t i = 0U; i < BL_NVIC_REGS; i++) {
        NVIC->ICER[i] = 0xFFFFFFFFU;
        NVIC->ICPR[i] = 0xFFFFFFFFU;
    }

    __disable_irq();
    SCB->VTOR = BL_APP_BASE_ADDR;
    __DSB();
    __ISB();
    __set_MSP(sp);
    __enable_irq();

    entry = (void (*)(void))vec;
    entry();
    for (;;) {
    }
}

/**
  * @brief  Polls RX FIFO0 for one frame.
  * @param  f  filled on a frame
  * @retval 1 if a frame was read, 0 if none (or a read error)
  */
static int canReceive(BlFrame_t *f)
{
    FDCAN_RxHeaderTypeDef hdr;
    uint8_t data[8];

    if (HAL_FDCAN_GetRxFifoFillLevel(&hfdcan1, FDCAN_RX_FIFO0) == 0U) {
        return 0;
    }
    if (HAL_FDCAN_GetRxMessage(&hfdcan1, FDCAN_RX_FIFO0, &hdr, data) != HAL_OK) {
        return 0;
    }
    if (hdr.RxFrameType != FDCAN_DATA_FRAME
        || hdr.DataLength > FDCAN_DLC_BYTES_8) {
        /* The filters should keep these out; drop silently if not. */
        memset(f, 0, sizeof(*f));
        return 0;
    }
    memset(f, 0, sizeof(*f));
    replyIdType = hdr.IdType;
    f->id = hdr.Identifier;
    f->dlc = (uint8_t)hdr.DataLength;   /* DLC code == byte count up to 8 */
    memcpy(f->data, data, f->dlc);
    return 1;
}

/**
  * @brief  Queues one classic CAN frame.
  * @retval 0 on success, -1 if the TX FIFO refused it
  */
static int canSend(const BlFrame_t *f)
{
    FDCAN_TxHeaderTypeDef hdr;
    uint8_t data[8];

    memset(data, 0, sizeof(data));
    memcpy(data, f->data, 8U);
    hdr.Identifier = f->id;
    hdr.IdType = replyIdType;
    hdr.TxFrameType = FDCAN_DATA_FRAME;
    hdr.DataLength = f->dlc;
    hdr.ErrorStateIndicator = FDCAN_ESI_ACTIVE;
    hdr.BitRateSwitch = FDCAN_BRS_OFF;
    hdr.FDFormat = FDCAN_CLASSIC_CAN;
    hdr.TxEventFifoControl = FDCAN_NO_TX_EVENTS;
    hdr.MessageMarker = 0U;
    return (HAL_FDCAN_AddMessageToTxFifoQ(&hfdcan1, &hdr, data) == HAL_OK) ? 0 : -1;
}

/**
  * @brief  One dual filter (this node's CMD and DATA IDs, standard and extended) into FIFO0;
  *         everything else is rejected.
  */
static void canRxConfig(void)
{
    FDCAN_FilterTypeDef filter;

    filter.IdType = FDCAN_STANDARD_ID;
    filter.FilterIndex = 0U;
    filter.FilterType = FDCAN_FILTER_DUAL;
    filter.FilterConfig = FDCAN_FILTER_TO_RXFIFO0;
    filter.FilterID1 = BL_ID_CMD(BL_NODE_ID);
    filter.FilterID2 = BL_ID_DATA(BL_NODE_ID);
    if (HAL_FDCAN_ConfigFilter(&hfdcan1, &filter) != HAL_OK) {
        Error_Handler();
    }
    /* Same IDs as 29-bit frames, for hosts on extended-only adapters */
    filter.IdType = FDCAN_EXTENDED_ID;
    if (HAL_FDCAN_ConfigFilter(&hfdcan1, &filter) != HAL_OK) {
        Error_Handler();
    }
    if (HAL_FDCAN_ConfigGlobalFilter(&hfdcan1, FDCAN_REJECT, FDCAN_REJECT,
                                     FDCAN_REJECT_REMOTE, FDCAN_REJECT_REMOTE)
        != HAL_OK) {
        Error_Handler();
    }
}

/**
  * @brief System Clock Configuration (same as the app): HSI 64 MHz, PLL1
  *        M4 N12 P1 Q2 R2, VOS1, FLASH_LATENCY_2. FDCAN kernel clock = PLL1Q = 96 MHz.
  */
static void SystemClock_Config(void)
{
    RCC_OscInitTypeDef RCC_OscInitStruct = {0};
    RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

    if (HAL_PWREx_ConfigSupply(PWR_LDO_SUPPLY) != HAL_OK) {
        Error_Handler();
    }

    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);
    while (!__HAL_PWR_GET_FLAG(PWR_FLAG_VOSRDY)) {
    }

    RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI;
    RCC_OscInitStruct.HSIState = RCC_HSI_DIV1;
    RCC_OscInitStruct.HSICalibrationValue = 64;
    RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
    RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSI;
    RCC_OscInitStruct.PLL.PLLM = 4;
    RCC_OscInitStruct.PLL.PLLN = 12;
    RCC_OscInitStruct.PLL.PLLP = 1;
    RCC_OscInitStruct.PLL.PLLQ = 2;
    RCC_OscInitStruct.PLL.PLLR = 2;
    RCC_OscInitStruct.PLL.PLLRGE = RCC_PLL1VCIRANGE_3;
    RCC_OscInitStruct.PLL.PLLVCOSEL = RCC_PLL1VCOWIDE;
    RCC_OscInitStruct.PLL.PLLFRACN = 0;
    if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK) {
        Error_Handler();
    }

    RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK
                                | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2
                                | RCC_CLOCKTYPE_D3PCLK1 | RCC_CLOCKTYPE_D1PCLK1;
    RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    RCC_ClkInitStruct.SYSCLKDivider = RCC_SYSCLK_DIV1;
    RCC_ClkInitStruct.AHBCLKDivider = RCC_HCLK_DIV1;
    RCC_ClkInitStruct.APB3CLKDivider = RCC_APB3_DIV2;
    RCC_ClkInitStruct.APB1CLKDivider = RCC_APB1_DIV2;
    RCC_ClkInitStruct.APB2CLKDivider = RCC_APB2_DIV2;
    RCC_ClkInitStruct.APB4CLKDivider = RCC_APB4_DIV2;
    if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_2) != HAL_OK) {
        Error_Handler();
    }
}

/**
  * @brief FDCAN1 init (same values as the app): classic CAN, 500 kbit/s,
  *        RX FIFO0 64 elements, TX FIFO queue 16.
  */
static void MX_FDCAN1_Init(void)
{
    hfdcan1.Instance = FDCAN1;
    hfdcan1.Init.FrameFormat = FDCAN_FRAME_CLASSIC;
    hfdcan1.Init.Mode = FDCAN_MODE_NORMAL;
    hfdcan1.Init.AutoRetransmission = ENABLE;
    hfdcan1.Init.TransmitPause = DISABLE;
    hfdcan1.Init.ProtocolException = DISABLE;
    hfdcan1.Init.NominalPrescaler = 12;
    hfdcan1.Init.NominalSyncJumpWidth = 2;
    hfdcan1.Init.NominalTimeSeg1 = 13;
    hfdcan1.Init.NominalTimeSeg2 = 2;
    hfdcan1.Init.DataPrescaler = 1;
    hfdcan1.Init.DataSyncJumpWidth = 1;
    hfdcan1.Init.DataTimeSeg1 = 1;
    hfdcan1.Init.DataTimeSeg2 = 1;
    hfdcan1.Init.MessageRAMOffset = 0;
    hfdcan1.Init.StdFiltersNbr = 1;
    hfdcan1.Init.ExtFiltersNbr = 1;
    hfdcan1.Init.RxFifo0ElmtsNbr = 64;
    hfdcan1.Init.RxFifo0ElmtSize = FDCAN_DATA_BYTES_8;
    hfdcan1.Init.RxFifo1ElmtsNbr = 0;
    hfdcan1.Init.RxFifo1ElmtSize = FDCAN_DATA_BYTES_8;
    hfdcan1.Init.RxBuffersNbr = 0;
    hfdcan1.Init.RxBufferSize = FDCAN_DATA_BYTES_8;
    hfdcan1.Init.TxEventsNbr = 0;
    hfdcan1.Init.TxBuffersNbr = 0;
    hfdcan1.Init.TxFifoQueueElmtsNbr = BL_TX_FIFO_ELMTS;
    hfdcan1.Init.TxFifoQueueMode = FDCAN_TX_FIFO_OPERATION;
    hfdcan1.Init.TxElmtSize = FDCAN_DATA_BYTES_8;
    if (HAL_FDCAN_Init(&hfdcan1) != HAL_OK) {
        Error_Handler();
    }
}

/**
  * @brief  Blinks the red LED (LD3 = PB14 on the NUCLEO-H723ZG) forever. Uses
  *         a busy loop and direct register access: no HAL tick, no interrupts.
  */
void Error_Handler(void)
{
    GPIO_InitTypeDef gpio = {0};

    __disable_irq();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    gpio.Pin = GPIO_PIN_14;
    gpio.Mode = GPIO_MODE_OUTPUT_PP;
    gpio.Pull = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOB, &gpio);

    for (;;) {
        for (volatile uint32_t i = 0U; i < BL_LED_DELAY_LOOPS; i++) {
        }
        HAL_GPIO_TogglePin(GPIOB, GPIO_PIN_14);
    }
}
