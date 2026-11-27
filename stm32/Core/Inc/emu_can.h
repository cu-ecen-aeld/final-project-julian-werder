#ifndef EMU_CAN_H
#define EMU_CAN_H

/*
 * CAN TX task of the car bus emulator. Every 1 ms it advances the model time,
 * evaluates the model and sends the messages that are due on FDCAN1.
 * FDCAN1 must be started (HAL_FDCAN_Start) before the scheduler runs.
 *
 * EMU_CAN_LOOPBACK=1 (via -DEMU_EXTRA_DEFINES) selects FDCAN external
 * loopback instead of normal mode, for bench tests without a bus.
 */

#ifndef EMU_CAN_LOOPBACK
#define EMU_CAN_LOOPBACK 0
#endif

/* Configures the FDCAN RX filter so only the burst control frame (ID 0x7F0)
 * and the bootloader command frame of this node (BL_ID_CMD(EMU_NODE_ID), a
 * HELLO resets into the bootloader) reach RX FIFO 0. Call after MX_FDCAN1_Init() and before HAL_FDCAN_Start(). */
void emuCanRxConfig(void);

/* Creates the "emuCan" task (static stack and control block). Call after
 * osKernelInitialize() and before osKernelStart(). */
void emuCanTaskCreate(void);

#endif /* EMU_CAN_H */
