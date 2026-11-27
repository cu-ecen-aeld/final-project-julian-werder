/*
 * flash_glue.c: flash erase/program for the bootloader core.
 */
#include "flash_glue.h"

#include <string.h>

#include "stm32h7xx_hal.h"

/* Number of app sectors: 1..7. Sector 0 is the bootloader and is never named. */
#define APP_FIRST_SECTOR FLASH_SECTOR_1
#define APP_SECTOR_COUNT 7U

/* HAL_FLASH_Program reads the source word through its address, 32-byte aligned. */
static uint8_t flashBuf[BL_WORD_SIZE] __attribute__((aligned(32)));

void flashGlueInit(BlFlashOps_t *ops)
{
    ops->eraseApp = flashGlueEraseApp;
    ops->programWord = flashGlueProgramWord;
    ops->appBase = flashGlueAppBase;
    ops->ctx = NULL;
}

int flashGlueEraseApp(void *ctx)
{
    FLASH_EraseInitTypeDef erase;
    uint32_t sectorError = 0U;
    HAL_StatusTypeDef st;
    int rc = 0;

    (void)ctx;
    memset(&erase, 0, sizeof(erase));
    erase.TypeErase = FLASH_TYPEERASE_SECTORS;
    erase.Banks = FLASH_BANK_1;
    erase.Sector = APP_FIRST_SECTOR;
    erase.NbSectors = APP_SECTOR_COUNT;
    erase.VoltageRange = FLASH_VOLTAGE_RANGE_3;

    if (HAL_FLASH_Unlock() != HAL_OK) {
        return -1;
    }
    /* A stale error flag from an earlier read must not fail this operation. */
    __HAL_FLASH_CLEAR_FLAG_BANK1(FLASH_FLAG_ALL_ERRORS_BANK1);
    st = HAL_FLASHEx_Erase(&erase, &sectorError);
    if (st != HAL_OK) {
        rc = -1;
    }
    if (HAL_FLASH_Lock() != HAL_OK) {
        rc = -1;
    }
    return rc;
}

int flashGlueProgramWord(void *ctx, uint32_t off, const uint8_t w[32])
{
    uint32_t addr;
    int rc = 0;

    (void)ctx;
    /* Check the offset before any address exists: the result is always in
     * [0x08020000, 0x080FFFE0], never in sector 0. */
    if ((off % BL_WORD_SIZE) != 0U || off > BL_RECORD_OFFSET) {
        return -1;
    }
    addr = BL_APP_BASE_ADDR + off;
    memcpy(flashBuf, w, BL_WORD_SIZE);

    if (HAL_FLASH_Unlock() != HAL_OK) {
        return -1;
    }
    /* A stale error flag from an earlier read must not fail this operation. */
    __HAL_FLASH_CLEAR_FLAG_BANK1(FLASH_FLAG_ALL_ERRORS_BANK1);
    if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_FLASHWORD, addr, (uint32_t)flashBuf) != HAL_OK) {
        rc = -1;
    }
    if (HAL_FLASH_Lock() != HAL_OK) {
        rc = -1;
    }
    return rc;
}

const uint8_t *flashGlueAppBase(void *ctx)
{
    (void)ctx;
    return (const uint8_t *)BL_APP_BASE_ADDR;
}
