/*
 * flash_glue.h: BlFlashOps_t callbacks backed by the STM32H7 flash HAL.
 * Only sectors 1-7 (0x08020000..0x080FFFFF) can be named; sector 0 holds
 * the bootloader and is never erased or programmed from here.
 */
#ifndef FLASH_GLUE_H
#define FLASH_GLUE_H

#include <stdint.h>

#include "bl_core.h"

/* Fills ops with the callbacks below (ctx is unused). */
void flashGlueInit(BlFlashOps_t *ops);

/* Erases flash sectors 1-7. Returns 0 on success, -1 on any HAL error. */
int flashGlueEraseApp(void *ctx);

/*
 * Programs one 32-byte flash word at BL_APP_BASE_ADDR + off. Returns 0 on
 * success, -1 if off is not a multiple of 32, is past BL_RECORD_OFFSET, or
 * the HAL reports an error.
 */
int flashGlueProgramWord(void *ctx, uint32_t off, const uint8_t w[32]);

/* Returns the start of the app region (memory mapped flash). */
const uint8_t *flashGlueAppBase(void *ctx);

#endif /* FLASH_GLUE_H */
