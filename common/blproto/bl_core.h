/*
 * bl_core: the bootloader state machine. No HAL, no CAN driver, no allocation:
 * frames in, at most one frame out, flash access through BlFlashOps_t.
 */
#ifndef BL_CORE_H
#define BL_CORE_H

#include <stdint.h>

#include "blproto.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int (*eraseApp)(void *ctx);                                       /* sectors 1-7, 0 = ok */
    int (*programWord)(void *ctx, uint32_t off, const uint8_t w[32]); /* off from BL_APP_BASE_ADDR, 0..BL_RECORD_OFFSET, 0 = ok */
    const uint8_t *(*appBase)(void *ctx);                             /* readable view of all BL_APP_REGION_SIZE bytes */
    void *ctx;
} BlFlashOps_t;

/* Session state. Treat as opaque; only blCoreInit() and the functions below touch it. */
typedef struct {
    BlFlashOps_t ops;
    uint8_t node;
    uint8_t erased;        /* an ERASE succeeded in this session */
    uint8_t pending;       /* a WRITE command is waiting for its DATA frames */
    uint8_t runRequested;  /* RUN got an OK */
    uint8_t dataCount;     /* DATA frames collected for the pending WRITE */
    uint32_t size;         /* image size from ERASE */
    uint32_t nextExpected; /* offset of the next word to program */
    uint32_t pendingOff;   /* offset of the pending WRITE */
    uint8_t word[BL_WORD_SIZE];
} BlCore_t;

/* Sets up bl for node (0..BL_NODE_MAX) with the flash callbacks in ops (copied). */
void blCoreInit(BlCore_t *bl, const BlFlashOps_t *ops, uint8_t node);
/*
 * Handles one received frame. Returns 1 if reply was filled and must be sent,
 * 0 if there is nothing to send (frame for another ID, or a WRITE/DATA step
 * that is still collecting).
 */
int blCoreOnFrame(BlCore_t *bl, const BlFrame_t *rx, BlFrame_t *reply);
/* Returns 1 if the app record parses and the CRC over the image matches it, else 0. Reads flash on every call. */
int blCoreAppValid(const BlCore_t *bl);
/* Returns 1 if a RUN got an OK reply since the last ERASE/init, else 0. */
int blCoreRunRequested(const BlCore_t *bl);
/* Fills out with the announce frame (cmd 0x00, app valid flag). */
void blCoreAnnounce(const BlCore_t *bl, BlFrame_t *out);

#ifdef __cplusplus
}
#endif

#endif /* BL_CORE_H */
