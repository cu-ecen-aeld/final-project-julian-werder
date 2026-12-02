#include "emu_can.h"

#include "FreeRTOS.h"
#include "task.h"
#include "cmsis_os2.h"
#include "main.h"
#include "debug_uart.h"
#include "emu_messages.h"
#include "blproto.h"

/* EMU_CAR_BUS: the host adapter on a car bus may only pass 29-bit frames, so send and accept extended IDs */
#ifdef EMU_CAR_BUS
#define EMU_CAN_ID_TYPE FDCAN_EXTENDED_ID
#else
#define EMU_CAN_ID_TYPE FDCAN_STANDARD_ID
#endif

/* CAN node number of this emulator for the bootloader protocol (0-15). */
#ifndef EMU_NODE_ID
#define EMU_NODE_ID 1
#endif

#define EMU_CAN_TASK_STACK_WORDS 1024U
#define EMU_CAN_STEP_MS 1U
#define EMU_CAN_REPORT_PERIOD_MS 1000U

#define EMU_CAN_STEPS_PER_S 1000U
#define EMU_CAN_RX_BYTES_MAX 8U
#define EMU_CAN_HELLO_MIN_DLC 1U

extern FDCAN_HandleTypeDef hfdcan1;

/* Burst in progress: fps, frames still to send, next sequence number, and the
 * fps remainder carried between 1 ms steps. remaining == 0 means idle. */
typedef struct {
    uint32_t fps;
    uint32_t remaining;
    uint32_t seq;
    uint32_t acc;
} EmuBurstState_t;

static StaticTask_t emuCanTcb;
static uint32_t emuCanStack[EMU_CAN_TASK_STACK_WORDS];

static const osThreadAttr_t emuCanAttributes = {
    .name = "emuCan",
    .cb_mem = &emuCanTcb,
    .cb_size = sizeof(emuCanTcb),
    .stack_mem = &emuCanStack[0],
    .stack_size = sizeof(emuCanStack),
    .priority = (osPriority_t)osPriorityAboveNormal,
};

/* Queues one frame. Returns 1 if it went into the TX FIFO, 0 otherwise. */
static uint32_t emuCanSend(uint32_t id, const uint8_t data[EMU_DLC])
{
    FDCAN_TxHeaderTypeDef hdr;

    if (HAL_FDCAN_GetTxFifoFreeLevel(&hfdcan1) == 0U) {
        return 0U;
    }

    hdr.Identifier = id;
    hdr.IdType = EMU_CAN_ID_TYPE;
    hdr.TxFrameType = FDCAN_DATA_FRAME;
    hdr.DataLength = FDCAN_DLC_BYTES_8;
    hdr.ErrorStateIndicator = FDCAN_ESI_ACTIVE;
    hdr.BitRateSwitch = FDCAN_BRS_OFF;
    hdr.FDFormat = FDCAN_CLASSIC_CAN;
    hdr.TxEventFifoControl = FDCAN_NO_TX_EVENTS;
    hdr.MessageMarker = 0U;

    /* The HAL takes a non-const data pointer but does not modify it. */
    if (HAL_FDCAN_AddMessageToTxFifoQ(&hfdcan1, &hdr, (uint8_t *)data) != HAL_OK) {
        return 0U;
    }
    return 1U;
}

void emuCanRxConfig(void)
{
    FDCAN_FilterTypeDef filter;

    /* One standard dual filter into RX FIFO 0: the burst control ID and the
     * bootloader command ID of this node (HELLO resets into the bootloader). */
    filter.IdType = EMU_CAN_ID_TYPE;
    filter.FilterIndex = 0U;
    filter.FilterType = FDCAN_FILTER_DUAL;
    filter.FilterConfig = FDCAN_FILTER_TO_RXFIFO0;
    filter.FilterID1 = EMU_ID_BURST_CTRL;
    filter.FilterID2 = BL_ID_CMD(EMU_NODE_ID);
    if (HAL_FDCAN_ConfigFilter(&hfdcan1, &filter) != HAL_OK) {
        Error_Handler();
    }
    /* Everything else (including all extended IDs and remote frames) is dropped. */
    if (HAL_FDCAN_ConfigGlobalFilter(&hfdcan1, FDCAN_REJECT, FDCAN_REJECT,
                                     FDCAN_REJECT_REMOTE, FDCAN_REJECT_REMOTE)
        != HAL_OK) {
        Error_Handler();
    }
}

/* Reads the frames waiting in RX FIFO 0 and applies the burst control frames. */
static void emuCanPollControl(EmuBurstState_t *burst)
{
    FDCAN_RxHeaderTypeDef hdr;
    uint8_t data[EMU_CAN_RX_BYTES_MAX];
    EmuBurstCtrl_t ctrl;
    uint32_t pending = HAL_FDCAN_GetRxFifoFillLevel(&hfdcan1, FDCAN_RX_FIFO0);

    for (uint32_t i = 0U; i < pending; i++) {
        if (HAL_FDCAN_GetRxMessage(&hfdcan1, FDCAN_RX_FIFO0, &hdr, data) != HAL_OK) {
            return;
        }
        if (hdr.IdType != EMU_CAN_ID_TYPE) {
            continue;
        }
        if (hdr.Identifier == BL_ID_CMD(EMU_NODE_ID)) {
            /* HELLO: restart into the bootloader, which stays for the flash. */
            if (hdr.DataLength >= EMU_CAN_HELLO_MIN_DLC && data[0] == BL_CMD_HELLO) {
                NVIC_SystemReset();
            }
            continue;
        }
        if (hdr.Identifier != EMU_ID_BURST_CTRL) {
            continue;
        }
        if (emuParseBurstCtrl(data, hdr.DataLength, &ctrl) != 0) {
            continue;
        }
        if (ctrl.command == EMU_BURST_CMD_START) {
            burst->fps = ctrl.fps;
            burst->remaining = ctrl.count;
            burst->seq = 0U;
            burst->acc = 0U;
        } else {
            burst->remaining = 0U;
        }
    }
}

/*
 * Sends the burst frames due in this 1 ms step (fps / 1000 per step, carrying
 * the remainder). A full TX FIFO consumes the sequence number and counts a
 * failure, so a gap in the sequence shows up at the receiver.
 */
static void emuCanBurstStep(EmuBurstState_t *burst, uint32_t *sent, uint32_t *txFail)
{
    uint8_t data[EMU_DLC];

    burst->acc += burst->fps;
    while (burst->acc >= EMU_CAN_STEPS_PER_S && burst->remaining > 0U) {
        burst->acc -= EMU_CAN_STEPS_PER_S;
        emuPackBurstFrame(burst->seq, data);
        if (emuCanSend(EMU_ID_BURST_DATA, data) != 0U) {
            (*sent)++;
        } else {
            (*txFail)++;
        }
        burst->seq++;
        burst->remaining--;
    }
    if (burst->remaining == 0U) {
        burst->acc = 0U;
    }
}

static void emuCanTask(void *argument)
{
    (void)argument;

    EmuBurstState_t burst = {0U, 0U, 0U, 0U};
    EmuState_t state;
    const EmuMsg_t *due[EMU_MSG_COUNT];
    uint8_t data[EMU_DLC];
    uint32_t t_ms = 0U;
    uint32_t sent = 0U;
    uint32_t txFail = 0U;
    uint32_t iterations = 0U;
    TickType_t last = xTaskGetTickCount();

    for (;;) {
        emuCanPollControl(&burst);
        emuModelStep(&state, t_ms);
        uint32_t n = emuDueMessages(t_ms, due, EMU_MSG_COUNT);
        for (uint32_t i = 0U; i < n; i++) {
            due[i]->pack(&state, data);
            if (emuCanSend(due[i]->id, data) != 0U) {
                sent++;
            } else {
                txFail++;
            }
        }
        emuCanBurstStep(&burst, &sent, &txFail);

        iterations++;
        if (iterations >= EMU_CAN_REPORT_PERIOD_MS) {
            iterations = 0U;
            debugPrintf("emuCan sent=%lu tx_fail=%lu t_ms=%lu\n", (unsigned long)sent,
                        (unsigned long)txFail, (unsigned long)t_ms);
            /* Heartbeat LED only; a failed toggle must not affect CAN timing. */
            (void)BSP_LED_Toggle(LED_GREEN);
        }

        t_ms += EMU_CAN_STEP_MS;
        vTaskDelayUntil(&last, pdMS_TO_TICKS(EMU_CAN_STEP_MS));
    }
}

void emuCanTaskCreate(void)
{
    if (osThreadNew(emuCanTask, NULL, &emuCanAttributes) == NULL) {
        Error_Handler();
    }
}
