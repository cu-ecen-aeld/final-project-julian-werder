/*
 * bl_hw.h: pieces shared by the bootloader's C files.
 */
#ifndef BL_HW_H
#define BL_HW_H

#include "stm32h7xx_hal.h"

/* Blinks the red LED (LD3, PB14) forever. Never returns. */
void Error_Handler(void);

#endif /* BL_HW_H */
