#include "bl_core.h"

#include <string.h>

/* Fills reply with a plain reply frame. Returns 1 (reply is set). */
static int blReply(const BlCore_t *bl, uint8_t cmd, uint8_t status, uint32_t arg, BlFrame_t *reply)
{
    blPackReply(bl->node, cmd, status, arg, reply);
    return 1;
}

/* Returns 1 if size is a legal image size (multiple of 32, 32..BL_APP_MAX_SIZE). */
static int blSizeOk(uint32_t size)
{
    return size >= BL_WORD_SIZE && size <= BL_APP_MAX_SIZE && (size % BL_WORD_SIZE) == 0u;
}

/* Sets up bl for node with the flash callbacks in ops. */
void blCoreInit(BlCore_t *bl, const BlFlashOps_t *ops, uint8_t node)
{
    memset(bl, 0, sizeof(*bl));
    bl->ops = *ops;
    bl->node = node;
}

/* Returns 1 if the record parses and the CRC over the image matches it, else 0. */
int blCoreAppValid(const BlCore_t *bl)
{
    const uint8_t *base = bl->ops.appBase(bl->ops.ctx);
    uint32_t size;
    uint32_t crc;

    if (blRecordParse(&base[BL_RECORD_OFFSET], &size, &crc) != 0) {
        return 0;
    }
    return blCrc32(0u, base, size) == crc;
}

/* Returns 1 if a RUN got an OK, else 0. */
int blCoreRunRequested(const BlCore_t *bl)
{
    return bl->runRequested != 0u;
}

/* Fills out with the announce frame. */
void blCoreAnnounce(const BlCore_t *bl, BlFrame_t *out)
{
    blPackInfo(bl->node, BL_CMD_ANNOUNCE, BL_ST_OK, (uint8_t)blCoreAppValid(bl), out);
}

/* ERASE: validates size, erases, starts a fresh session. Returns 1 (reply set). */
static int blOnErase(BlCore_t *bl, const BlFrame_t *rx, BlFrame_t *reply)
{
    uint32_t size;

    if (rx->dlc != 5u) {
        return blReply(bl, BL_CMD_ERASE, BL_ST_BAD_CMD, 0u, reply);
    }
    size = blGetU32(&rx->data[1]);
    if (!blSizeOk(size)) {
        return blReply(bl, BL_CMD_ERASE, BL_ST_RANGE, 0u, reply);
    }
    bl->erased = 0u;
    bl->pending = 0u;
    bl->dataCount = 0u;
    bl->runRequested = 0u;
    bl->nextExpected = 0u;
    bl->size = 0u;
    if (bl->ops.eraseApp(bl->ops.ctx) != 0) {
        return blReply(bl, BL_CMD_ERASE, BL_ST_FLASH, 0u, reply);
    }
    bl->erased = 1u;
    bl->size = size;
    return blReply(bl, BL_CMD_ERASE, BL_ST_OK, 0u, reply);
}

/*
 * WRITE: checks the offset and arms the collection of 4 DATA frames.
 * Returns 1 if a reply is set (error), 0 if the node now waits for DATA.
 * Order: DLC, alignment (RANGE), no ERASE yet (SEQ), past the erased size (RANGE),
 * beyond the next expected word (SEQ). A new WRITE always drops a partial word.
 */
static int blOnWrite(BlCore_t *bl, const BlFrame_t *rx, BlFrame_t *reply)
{
    uint32_t off;

    bl->pending = 0u;
    bl->dataCount = 0u;
    if (rx->dlc != 5u) {
        return blReply(bl, BL_CMD_WRITE, BL_ST_BAD_CMD, BL_ARG_NONE, reply);
    }
    off = blGetU32(&rx->data[1]);
    if ((off % BL_WORD_SIZE) != 0u) {
        return blReply(bl, BL_CMD_WRITE, BL_ST_RANGE, off, reply);
    }
    if (!bl->erased) {
        return blReply(bl, BL_CMD_WRITE, BL_ST_SEQ, off, reply);
    }
    if (off > bl->size - BL_WORD_SIZE) {
        return blReply(bl, BL_CMD_WRITE, BL_ST_RANGE, off, reply);
    }
    if (off > bl->nextExpected) {
        return blReply(bl, BL_CMD_WRITE, BL_ST_SEQ, off, reply);
    }
    bl->pending = 1u;
    bl->pendingOff = off;
    return 0;
}

/* Handles the complete word in bl->word for the pending WRITE. Returns 1 (reply set). */
static int blFinishWord(BlCore_t *bl, BlFrame_t *reply)
{
    uint32_t off = bl->pendingOff;

    bl->pending = 0u;
    bl->dataCount = 0u;
    if (off == bl->nextExpected) {
        if (bl->ops.programWord(bl->ops.ctx, off, bl->word) != 0) {
            return blReply(bl, BL_CMD_WRITE, BL_ST_FLASH, off, reply);
        }
        bl->nextExpected += BL_WORD_SIZE;
        return blReply(bl, BL_CMD_WRITE, BL_ST_OK, off, reply);
    }
    if (memcmp(&bl->ops.appBase(bl->ops.ctx)[off], bl->word, BL_WORD_SIZE) == 0) {
        return blReply(bl, BL_CMD_WRITE, BL_ST_OK, off, reply);
    }
    return blReply(bl, BL_CMD_WRITE, BL_ST_SEQ, off, reply);
}

/* DATA frame: collects 8 bytes of the pending word. Returns 1 if a reply is set. */
static int blOnData(BlCore_t *bl, const BlFrame_t *rx, BlFrame_t *reply)
{
    if (!bl->pending) {
        return blReply(bl, BL_CMD_WRITE, BL_ST_SEQ, BL_ARG_NONE, reply);
    }
    if (rx->dlc != 8u) {
        uint32_t off = bl->pendingOff;

        bl->pending = 0u;
        bl->dataCount = 0u;
        return blReply(bl, BL_CMD_WRITE, BL_ST_BAD_CMD, off, reply);
    }
    memcpy(&bl->word[(uint32_t)bl->dataCount * 8u], rx->data, 8u);
    bl->dataCount++;
    if (bl->dataCount < BL_DATA_PER_WORD) {
        return 0;
    }
    return blFinishWord(bl, reply);
}

/* VERIFY: CRC over [0, size), writes the record on a match. Returns 1 (reply set). */
static int blOnVerify(BlCore_t *bl, const BlFrame_t *rx, BlFrame_t *reply)
{
    const uint8_t *base;
    uint8_t rec[BL_WORD_SIZE];
    uint32_t want;
    uint32_t got;

    if (rx->dlc != 5u) {
        return blReply(bl, BL_CMD_VERIFY, BL_ST_BAD_CMD, 0u, reply);
    }
    if (!bl->erased) {
        return blReply(bl, BL_CMD_VERIFY, BL_ST_SEQ, 0u, reply);
    }
    want = blGetU32(&rx->data[1]);
    base = bl->ops.appBase(bl->ops.ctx);
    got = blCrc32(0u, base, bl->size);
    if (got != want) {
        return blReply(bl, BL_CMD_VERIFY, BL_ST_CRC, got, reply);
    }
    blRecordPack(bl->size, got, rec);
    if (memcmp(&base[BL_RECORD_OFFSET], rec, BL_WORD_SIZE) != 0) {
        if (bl->ops.programWord(bl->ops.ctx, BL_RECORD_OFFSET, rec) != 0) {
            return blReply(bl, BL_CMD_VERIFY, BL_ST_FLASH, got, reply);
        }
    }
    return blReply(bl, BL_CMD_VERIFY, BL_ST_OK, got, reply);
}

/* Dispatches a BL_ID_CMD frame. Returns 1 if a reply is set. */
static int blOnCmd(BlCore_t *bl, const BlFrame_t *rx, BlFrame_t *reply)
{
    uint8_t cmd;

    if (rx->dlc < 1u) {
        return blReply(bl, 0xFFu, BL_ST_BAD_CMD, 0u, reply);
    }
    cmd = rx->data[0];
    switch (cmd) {
    case BL_CMD_HELLO:
        if (rx->dlc != 1u) {
            return blReply(bl, cmd, BL_ST_BAD_CMD, 0u, reply);
        }
        blPackInfo(bl->node, BL_CMD_HELLO, BL_ST_OK, (uint8_t)blCoreAppValid(bl), reply);
        return 1;
    case BL_CMD_ERASE:
        return blOnErase(bl, rx, reply);
    case BL_CMD_WRITE:
        return blOnWrite(bl, rx, reply);
    case BL_CMD_VERIFY:
        return blOnVerify(bl, rx, reply);
    case BL_CMD_RUN:
        if (rx->dlc != 1u) {
            return blReply(bl, cmd, BL_ST_BAD_CMD, 0u, reply);
        }
        if (!blCoreAppValid(bl)) {
            return blReply(bl, cmd, BL_ST_NO_APP, 0u, reply);
        }
        bl->runRequested = 1u;
        return blReply(bl, cmd, BL_ST_OK, 0u, reply);
    default:
        return blReply(bl, cmd, BL_ST_BAD_CMD, 0u, reply);
    }
}

/* Handles one frame. Returns 1 if reply is set, 0 if there is nothing to send. */
int blCoreOnFrame(BlCore_t *bl, const BlFrame_t *rx, BlFrame_t *reply)
{
    if (rx->id == BL_ID_CMD(bl->node)) {
        return blOnCmd(bl, rx, reply);
    }
    if (rx->id == BL_ID_DATA(bl->node)) {
        return blOnData(bl, rx, reply);
    }
    return 0;
}
