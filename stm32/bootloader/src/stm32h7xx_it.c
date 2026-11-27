/*
 * stm32h7xx_it.c: interrupt handlers. Only SysTick runs (HAL_GetTick); every
 * fault ends in Error_Handler(), which blinks the red LED.
 */
#include "bl_hw.h"

void NMI_Handler(void)
{
    Error_Handler();
}

void HardFault_Handler(void)
{
    Error_Handler();
}

void MemManage_Handler(void)
{
    Error_Handler();
}

void BusFault_Handler(void)
{
    Error_Handler();
}

void UsageFault_Handler(void)
{
    Error_Handler();
}

void SysTick_Handler(void)
{
    HAL_IncTick();
}
