#include "emu_can.h"

#include "FreeRTOS.h"
#include "task.h"
#include "cmsis_os2.h"
#include "main.h"
#include "debug_uart.h"
#include "emu_messages.h"

#define EMU_CAN_TASK_STACK_WORDS 1024U
#define EMU_CAN_STEP_MS 1U
#define EMU_CAN_REPORT_PERIOD_MS 1000U

extern FDCAN_HandleTypeDef hfdcan1;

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
static uint32_t emuCanSend(const EmuMsg_t *msg, const uint8_t data[EMU_DLC])
{
    FDCAN_TxHeaderTypeDef hdr;

    if (HAL_FDCAN_GetTxFifoFreeLevel(&hfdcan1) == 0U) {
        return 0U;
    }

    hdr.Identifier = msg->id;
    hdr.IdType = FDCAN_STANDARD_ID;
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

static void emuCanTask(void *argument)
{
    (void)argument;

    EmuState_t state;
    const EmuMsg_t *due[EMU_MSG_COUNT];
    uint8_t data[EMU_DLC];
    uint32_t t_ms = 0U;
    uint32_t sent = 0U;
    uint32_t txFail = 0U;
    uint32_t iterations = 0U;
    TickType_t last = xTaskGetTickCount();

    for (;;) {
        emuModelStep(&state, t_ms);
        uint32_t n = emuDueMessages(t_ms, due, EMU_MSG_COUNT);
        for (uint32_t i = 0U; i < n; i++) {
            due[i]->pack(&state, data);
            if (emuCanSend(due[i], data) != 0U) {
                sent++;
            } else {
                txFail++;
            }
        }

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
