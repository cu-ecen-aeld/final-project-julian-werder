/*
 * blproto: CAN bootloader wire protocol shared by the bootloader, the Pi tool
 * and the fake node. Classic CAN, standard IDs, all multi-byte fields little
 * endian. No HAL, no allocation. See docs/reflash.md for the protocol table.
 */
#ifndef BLPROTO_H
#define BLPROTO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* CAN IDs: node is 0..BL_NODE_MAX. */
#define BL_ID_CMD_BASE 0x700u
#define BL_ID_DATA_BASE 0x740u
#define BL_ID_RSP_BASE 0x780u
#define BL_ID_CMD(node) (BL_ID_CMD_BASE + (uint32_t)(node))
#define BL_ID_DATA(node) (BL_ID_DATA_BASE + (uint32_t)(node))
#define BL_ID_RSP(node) (BL_ID_RSP_BASE + (uint32_t)(node))
#define BL_NODE_MAX 15u

/* Command byte (byte 0 of a BL_ID_CMD frame). ANNOUNCE only appears in replies. */
#define BL_CMD_ANNOUNCE 0x00u
#define BL_CMD_HELLO 0x01u
#define BL_CMD_ERASE 0x02u
#define BL_CMD_WRITE 0x03u
#define BL_CMD_VERIFY 0x04u
#define BL_CMD_RUN 0x05u

/* Status byte (byte 1 of a reply). */
#define BL_ST_OK 0u
#define BL_ST_BAD_CMD 1u
#define BL_ST_RANGE 2u
#define BL_ST_FLASH 3u
#define BL_ST_CRC 4u
#define BL_ST_SEQ 5u
#define BL_ST_NO_APP 6u

#define BL_VERSION 1u
#define BL_WORD_SIZE 32u                                      /* flash word, bytes */
#define BL_DATA_PER_WORD 4u                                   /* DATA frames per word */
#define BL_APP_BASE_ADDR 0x08020000u
#define BL_APP_REGION_SIZE 0x000E0000u                        /* 896 KB, sectors 1-7 */
#define BL_APP_MAX_SIZE (BL_APP_REGION_SIZE - BL_WORD_SIZE)   /* 917472 */
#define BL_APP_MAX_KB (BL_APP_REGION_SIZE / 1024u)            /* 896, as reported in INFO */
#define BL_RECORD_OFFSET BL_APP_MAX_SIZE                      /* record at 0x080FFFE0 */
#define BL_RECORD_MAGIC 0x424C4F4Bu
#define BL_ARG_NONE 0xFFFFFFFFu                               /* reply arg: no offset applies */

typedef struct {
    uint32_t id;
    uint8_t dlc;
    uint8_t data[8];
} BlFrame_t;

/* Decoded BL_ID_RSP frame (DLC 8, not INFO/announce layout). */
typedef struct {
    uint8_t cmd;
    uint8_t status;
    uint32_t arg;
} BlReply_t;

/* Decoded INFO (cmd = BL_CMD_HELLO) or announce (cmd = BL_CMD_ANNOUNCE) frame. */
typedef struct {
    uint8_t cmd;
    uint8_t status;
    uint8_t blVersion;
    uint8_t appValid;
    uint16_t maxKb;
} BlInfo_t;

/*
 * IEEE CRC-32 (reflected, poly 0xEDB88320). Chainable: pass 0 to start, pass
 * the previous result to continue. Returns the CRC of everything so far.
 */
uint32_t blCrc32(uint32_t crc, const uint8_t *p, size_t n);

/* Little endian store / load of a 32-bit value. */
void blPutU32(uint8_t *p, uint32_t v);
uint32_t blGetU32(const uint8_t *p);

/* Pack helpers: fill f completely (unused data bytes are 0). */
void blPackHello(uint8_t node, BlFrame_t *f);
void blPackErase(uint8_t node, uint32_t size, BlFrame_t *f);
void blPackWrite(uint8_t node, uint32_t off, BlFrame_t *f);
void blPackData(uint8_t node, const uint8_t d[8], BlFrame_t *f);
void blPackVerify(uint8_t node, uint32_t crc, BlFrame_t *f);
void blPackRun(uint8_t node, BlFrame_t *f);
void blPackReply(uint8_t node, uint8_t cmd, uint8_t status, uint32_t arg, BlFrame_t *f);
/* cmd = BL_CMD_ANNOUNCE or BL_CMD_HELLO. */
void blPackInfo(uint8_t node, uint8_t cmd, uint8_t status, uint8_t appValid, BlFrame_t *f);

/* Returns 0 and fills r, or -1 if f is not a BL_ID_RSP(node) frame with DLC 8. */
int blParseReply(const BlFrame_t *f, uint8_t node, BlReply_t *r);
/* Returns 0 and fills i, or -1 if f is not an announce/INFO frame (DLC 8, cmd 0 or 1) for node. */
int blParseInfo(const BlFrame_t *f, uint8_t node, BlInfo_t *i);

/* Builds the 32-byte app record: magic, size, crc, ~crc, 16 x 0xFF. */
void blRecordPack(uint32_t size, uint32_t crc, uint8_t out[32]);
/*
 * Returns 0 and fills size/crc if the record has the right magic, crc == ~notcrc
 * and size is a multiple of 32 in 32..BL_APP_MAX_SIZE; -1 otherwise (outputs untouched).
 */
int blRecordParse(const uint8_t in[32], uint32_t *size, uint32_t *crc);

#ifdef __cplusplus
}
#endif

#endif /* BLPROTO_H */
