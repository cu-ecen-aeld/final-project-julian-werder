#include "blproto.h"

#include <string.h>

#define BL_FRAME_DLC 8u
#define BL_CMD_DLC_SHORT 1u
#define BL_CMD_DLC_ARG 5u
#define BL_RECORD_PAD_BYTE 0xFFu

/* Nibble-wise table for the reflected 0xEDB88320 polynomial. */
static const uint32_t blCrcTable[16] = {
    0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu,
    0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
    0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu,
    0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu,
};

/* Returns the CRC after p[0..n), continuing from crc (0 to start). */
uint32_t blCrc32(uint32_t crc, const uint8_t *p, size_t n)
{
    size_t i;

    crc = ~crc;
    for (i = 0; i < n; i++) {
        crc ^= p[i];
        crc = (crc >> 4) ^ blCrcTable[crc & 0x0Fu];
        crc = (crc >> 4) ^ blCrcTable[crc & 0x0Fu];
    }
    return ~crc;
}

/* Stores v at p, little endian. */
void blPutU32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

/* Returns the little endian 32-bit value at p. */
uint32_t blGetU32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Clears f and sets its ID and DLC. */
static void blFrameInit(BlFrame_t *f, uint32_t id, uint8_t dlc)
{
    memset(f, 0, sizeof(*f));
    f->id = id;
    f->dlc = dlc;
}

/* Packs a command frame with one command byte and an optional u32 argument. */
static void blPackCmd(uint8_t node, uint8_t cmd, int hasArg, uint32_t arg, BlFrame_t *f)
{
    blFrameInit(f, BL_ID_CMD(node), hasArg ? BL_CMD_DLC_ARG : BL_CMD_DLC_SHORT);
    f->data[0] = cmd;
    if (hasArg) {
        blPutU32(&f->data[1], arg);
    }
}

/* Packs HELLO (DLC 1). */
void blPackHello(uint8_t node, BlFrame_t *f)
{
    blPackCmd(node, BL_CMD_HELLO, 0, 0u, f);
}

/* Packs ERASE with the image size (DLC 5). */
void blPackErase(uint8_t node, uint32_t size, BlFrame_t *f)
{
    blPackCmd(node, BL_CMD_ERASE, 1, size, f);
}

/* Packs WRITE with the offset into the app region (DLC 5). */
void blPackWrite(uint8_t node, uint32_t off, BlFrame_t *f)
{
    blPackCmd(node, BL_CMD_WRITE, 1, off, f);
}

/* Packs one DATA frame: 8 image bytes, DLC 8. */
void blPackData(uint8_t node, const uint8_t d[8], BlFrame_t *f)
{
    blFrameInit(f, BL_ID_DATA(node), BL_FRAME_DLC);
    memcpy(f->data, d, BL_FRAME_DLC);
}

/* Packs VERIFY with the CRC-32 of the whole image (DLC 5). */
void blPackVerify(uint8_t node, uint32_t crc, BlFrame_t *f)
{
    blPackCmd(node, BL_CMD_VERIFY, 1, crc, f);
}

/* Packs RUN (DLC 1). */
void blPackRun(uint8_t node, BlFrame_t *f)
{
    blPackCmd(node, BL_CMD_RUN, 0, 0u, f);
}

/* Packs a reply: byte 0 = cmd, byte 1 = status, bytes 2-5 = arg, bytes 6-7 = 0 (DLC 8). */
void blPackReply(uint8_t node, uint8_t cmd, uint8_t status, uint32_t arg, BlFrame_t *f)
{
    blFrameInit(f, BL_ID_RSP(node), BL_FRAME_DLC);
    f->data[0] = cmd;
    f->data[1] = status;
    blPutU32(&f->data[2], arg);
}

/* Packs an INFO (cmd = BL_CMD_HELLO) or announce (cmd = BL_CMD_ANNOUNCE) frame (DLC 8). */
void blPackInfo(uint8_t node, uint8_t cmd, uint8_t status, uint8_t appValid, BlFrame_t *f)
{
    blFrameInit(f, BL_ID_RSP(node), BL_FRAME_DLC);
    f->data[0] = cmd;
    f->data[1] = status;
    f->data[2] = (uint8_t)BL_VERSION;
    f->data[3] = appValid ? 1u : 0u;
    f->data[4] = (uint8_t)(BL_APP_MAX_KB & 0xFFu);
    f->data[5] = (uint8_t)((BL_APP_MAX_KB >> 8) & 0xFFu);
}

/* Returns 0 and fills r, or -1 if f is not a BL_ID_RSP(node) frame with DLC 8. */
int blParseReply(const BlFrame_t *f, uint8_t node, BlReply_t *r)
{
    if (f->id != BL_ID_RSP(node) || f->dlc != BL_FRAME_DLC) {
        return -1;
    }
    r->cmd = f->data[0];
    r->status = f->data[1];
    r->arg = blGetU32(&f->data[2]);
    return 0;
}

/* Returns 0 and fills i, or -1 if f is not an announce/INFO frame for node. */
int blParseInfo(const BlFrame_t *f, uint8_t node, BlInfo_t *i)
{
    if (f->id != BL_ID_RSP(node) || f->dlc != BL_FRAME_DLC) {
        return -1;
    }
    if (f->data[0] != BL_CMD_ANNOUNCE && f->data[0] != BL_CMD_HELLO) {
        return -1;
    }
    i->cmd = f->data[0];
    i->status = f->data[1];
    i->blVersion = f->data[2];
    i->appValid = f->data[3];
    i->maxKb = (uint16_t)((uint16_t)f->data[4] | (uint16_t)((uint16_t)f->data[5] << 8));
    return 0;
}

/* Builds the 32-byte app record for an image of size bytes with CRC crc. */
void blRecordPack(uint32_t size, uint32_t crc, uint8_t out[32])
{
    memset(out, BL_RECORD_PAD_BYTE, BL_WORD_SIZE);
    blPutU32(&out[0], BL_RECORD_MAGIC);
    blPutU32(&out[4], size);
    blPutU32(&out[8], crc);
    blPutU32(&out[12], ~crc);
}

/* Returns 0 and fills size/crc for a well formed record, -1 otherwise. */
int blRecordParse(const uint8_t in[32], uint32_t *size, uint32_t *crc)
{
    uint32_t s = blGetU32(&in[4]);
    uint32_t c = blGetU32(&in[8]);

    if (blGetU32(&in[0]) != BL_RECORD_MAGIC) {
        return -1;
    }
    if (blGetU32(&in[12]) != ~c) {
        return -1;
    }
    if (s < BL_WORD_SIZE || s > BL_APP_MAX_SIZE || (s % BL_WORD_SIZE) != 0u) {
        return -1;
    }
    *size = s;
    *crc = c;
    return 0;
}
