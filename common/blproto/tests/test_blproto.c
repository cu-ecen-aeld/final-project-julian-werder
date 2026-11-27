/*
 * Host tests for blproto and bl_core (libcheck) against a RAM fake flash.
 * Expected frame bytes and statuses are written out by hand from the protocol
 * table, not computed by the code under test. The fake flash behaves like the
 * real one in the way that matters: programming a word that already holds
 * different programmed bytes fails (flash can only go 1 -> 0 once per word).
 * Not reachable from the public API: a RAM fake cannot show the real flash
 * timing or the HAL error codes behind FLASH, only that the status is passed on.
 */
#include <check.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "bl_core.h"
#include "blproto.h"

#define NODE 1u
#define OTHER_NODE 2u

/* ---- fake flash ---- */

static uint8_t flash[BL_APP_REGION_SIZE];
static unsigned programCalls;
static unsigned eraseCalls;
static int failEraseNext;
static int failProgramAt; /* offset to fail at, or -1 */

static int fakeErase(void *ctx)
{
    (void)ctx;
    eraseCalls++;
    if (failEraseNext) {
        return -1;
    }
    memset(flash, 0xFF, sizeof(flash));
    return 0;
}

static int fakeProgram(void *ctx, uint32_t off, const uint8_t w[32])
{
    uint32_t i;
    int blank = 1;

    (void)ctx;
    programCalls++;
    if (off > BL_RECORD_OFFSET || (off % 32u) != 0u) {
        return -1;
    }
    if (failProgramAt >= 0 && (uint32_t)failProgramAt == off) {
        return -1;
    }
    for (i = 0; i < 32u; i++) {
        if (flash[off + i] != 0xFFu) {
            blank = 0;
        }
    }
    if (!blank && memcmp(&flash[off], w, 32u) != 0) {
        return -1;
    }
    memcpy(&flash[off], w, 32u);
    return 0;
}

static const uint8_t *fakeBase(void *ctx)
{
    (void)ctx;
    return flash;
}

static BlCore_t bl;
static const BlFlashOps_t ops = {fakeErase, fakeProgram, fakeBase, NULL};

static void setup(void)
{
    memset(flash, 0xFF, sizeof(flash));
    programCalls = 0;
    eraseCalls = 0;
    failEraseNext = 0;
    failProgramAt = -1;
    blCoreInit(&bl, &ops, NODE);
}

/* ---- helpers ---- */

/* Sends f; returns 1 and fills r if the core replied. */
static int send(const BlFrame_t *f, BlReply_t *r)
{
    BlFrame_t out;
    int got = blCoreOnFrame(&bl, f, &out);

    if (got) {
        ck_assert_int_eq(blParseReply(&out, NODE, r), 0);
    }
    return got;
}

static void expectReply(const BlFrame_t *f, uint8_t cmd, uint8_t status, uint32_t arg)
{
    BlReply_t r;

    ck_assert_int_eq(send(f, &r), 1);
    ck_assert_uint_eq(r.cmd, cmd);
    ck_assert_uint_eq(r.status, status);
    ck_assert_uint_eq(r.arg, arg);
}

static void doErase(uint32_t size, uint8_t status)
{
    BlFrame_t f;

    blPackErase(NODE, size, &f);
    expectReply(&f, BL_CMD_ERASE, status, 0u);
}

/* WRITE command only: no reply expected when accepted. */
static void doWriteCmdOk(uint32_t off)
{
    BlFrame_t f;
    BlReply_t r;

    blPackWrite(NODE, off, &f);
    ck_assert_int_eq(send(&f, &r), 0);
}

/* Sends the 4 DATA frames of w; the last one's reply is checked. */
static void doData(const uint8_t w[32], uint8_t status, uint32_t off)
{
    BlFrame_t f;
    BlReply_t r;
    unsigned i;

    for (i = 0; i < 4u; i++) {
        blPackData(NODE, &w[i * 8u], &f);
        if (i < 3u) {
            ck_assert_int_eq(send(&f, &r), 0);
        } else {
            expectReply(&f, BL_CMD_WRITE, status, off);
        }
    }
}

static void doWrite(uint32_t off, const uint8_t w[32], uint8_t status)
{
    doWriteCmdOk(off);
    doData(w, status, off);
}

/* Fills image[0..size) with a deterministic pattern. */
static void fillImage(uint8_t *image, uint32_t size)
{
    uint32_t i;
    uint32_t x = 0x12345678u;

    for (i = 0; i < size; i++) {
        x = x * 1664525u + 1013904223u;
        image[i] = (uint8_t)(x >> 24);
    }
}

/* Runs ERASE + all WRITEs + VERIFY for image; every reply must be OK. */
static void flashImage(const uint8_t *image, uint32_t size)
{
    BlFrame_t f;
    uint32_t off;
    uint32_t crc = blCrc32(0u, image, size);

    doErase(size, BL_ST_OK);
    for (off = 0; off < size; off += 32u) {
        doWrite(off, &image[off], BL_ST_OK);
    }
    blPackVerify(NODE, crc, &f);
    expectReply(&f, BL_CMD_VERIFY, BL_ST_OK, crc);
}

/* ---- CRC ---- */

START_TEST(test_crc_vector)
{
    ck_assert_uint_eq(blCrc32(0u, (const uint8_t *)"123456789", 9u), 0xCBF43926u);
}
END_TEST

START_TEST(test_crc_chain_and_empty)
{
    const uint8_t *s = (const uint8_t *)"123456789";
    uint32_t c = blCrc32(0u, s, 4u);

    ck_assert_uint_eq(blCrc32(c, s + 4, 5u), 0xCBF43926u);
    ck_assert_uint_eq(blCrc32(0u, s, 0u), 0u);
}
END_TEST

START_TEST(test_crc_four_ff)
{
    const uint8_t ff[4] = {0xFF, 0xFF, 0xFF, 0xFF};

    ck_assert_uint_eq(blCrc32(0u, ff, 4u), 0xFFFFFFFFu);
}
END_TEST

/* ---- pack / parse ---- */

START_TEST(test_u32_le)
{
    uint8_t b[4];

    blPutU32(b, 0x11223344u);
    ck_assert_uint_eq(b[0], 0x44);
    ck_assert_uint_eq(b[3], 0x11);
    ck_assert_uint_eq(blGetU32(b), 0x11223344u);
}
END_TEST

START_TEST(test_ids_and_limits)
{
    ck_assert_uint_eq(BL_ID_CMD(1), 0x701u);
    ck_assert_uint_eq(BL_ID_DATA(1), 0x741u);
    ck_assert_uint_eq(BL_ID_RSP(15), 0x78Fu);
    ck_assert_uint_eq(BL_APP_MAX_SIZE, 917472u);
    ck_assert_uint_eq(BL_RECORD_OFFSET, 917472u);
    ck_assert_uint_eq(BL_APP_MAX_KB, 896u);
}
END_TEST

START_TEST(test_pack_commands)
{
    BlFrame_t f;
    const uint8_t d[8] = {1, 2, 3, 4, 5, 6, 7, 8};

    blPackHello(1, &f);
    ck_assert_uint_eq(f.id, 0x701u);
    ck_assert_uint_eq(f.dlc, 1u);
    ck_assert_uint_eq(f.data[0], 0x01);

    blPackErase(1, 0x000E0000u - 32u, &f);
    ck_assert_uint_eq(f.dlc, 5u);
    ck_assert_uint_eq(f.data[0], 0x02);
    ck_assert_uint_eq(f.data[1], 0xE0);
    ck_assert_uint_eq(f.data[2], 0xFF);
    ck_assert_uint_eq(f.data[3], 0x0D);
    ck_assert_uint_eq(f.data[4], 0x00);

    blPackWrite(2, 0x00000040u, &f);
    ck_assert_uint_eq(f.id, 0x702u);
    ck_assert_uint_eq(f.dlc, 5u);
    ck_assert_uint_eq(f.data[0], 0x03);
    ck_assert_uint_eq(f.data[1], 0x40);

    blPackData(3, d, &f);
    ck_assert_uint_eq(f.id, 0x743u);
    ck_assert_uint_eq(f.dlc, 8u);
    ck_assert_int_eq(memcmp(f.data, d, 8), 0);

    blPackVerify(1, 0xCBF43926u, &f);
    ck_assert_uint_eq(f.dlc, 5u);
    ck_assert_uint_eq(f.data[0], 0x04);
    ck_assert_uint_eq(f.data[1], 0x26);
    ck_assert_uint_eq(f.data[4], 0xCB);

    blPackRun(1, &f);
    ck_assert_uint_eq(f.dlc, 1u);
    ck_assert_uint_eq(f.data[0], 0x05);
}
END_TEST

START_TEST(test_reply_round_trip)
{
    BlFrame_t f;
    BlReply_t r;
    static const uint8_t want[8] = {0x03, 0x05, 0x40, 0x30, 0x20, 0x10, 0x00, 0x00};

    blPackReply(4, BL_CMD_WRITE, BL_ST_SEQ, 0x10203040u, &f);
    ck_assert_uint_eq(f.id, 0x784u);
    ck_assert_uint_eq(f.dlc, 8u);
    ck_assert_int_eq(memcmp(f.data, want, 8), 0);
    ck_assert_int_eq(blParseReply(&f, 4, &r), 0);
    ck_assert_uint_eq(r.cmd, BL_CMD_WRITE);
    ck_assert_uint_eq(r.status, BL_ST_SEQ);
    ck_assert_uint_eq(r.arg, 0x10203040u);
}
END_TEST

START_TEST(test_reply_parse_rejects)
{
    BlFrame_t f;
    BlReply_t r;

    blPackReply(1, BL_CMD_RUN, BL_ST_OK, 0u, &f);
    ck_assert_int_eq(blParseReply(&f, 2, &r), -1);
    f.dlc = 7;
    ck_assert_int_eq(blParseReply(&f, 1, &r), -1);
    f.dlc = 8;
    f.id = BL_ID_CMD(1);
    ck_assert_int_eq(blParseReply(&f, 1, &r), -1);
}
END_TEST

START_TEST(test_info_round_trip)
{
    BlFrame_t f;
    BlInfo_t i;
    static const uint8_t want[8] = {0x01, 0x00, 0x01, 0x01, 0x80, 0x03, 0x00, 0x00}; /* 896 = 0x0380 */

    blPackInfo(1, BL_CMD_HELLO, BL_ST_OK, 1, &f);
    ck_assert_uint_eq(f.id, 0x781u);
    ck_assert_int_eq(memcmp(f.data, want, 8), 0);
    ck_assert_int_eq(blParseInfo(&f, 1, &i), 0);
    ck_assert_uint_eq(i.cmd, BL_CMD_HELLO);
    ck_assert_uint_eq(i.blVersion, 1u);
    ck_assert_uint_eq(i.appValid, 1u);
    ck_assert_uint_eq(i.maxKb, 896u);

    blPackInfo(1, BL_CMD_ANNOUNCE, BL_ST_OK, 0, &f);
    ck_assert_uint_eq(f.data[0], 0x00);
    ck_assert_uint_eq(f.data[3], 0x00);
    ck_assert_int_eq(blParseInfo(&f, 1, &i), 0);
    ck_assert_uint_eq(i.cmd, BL_CMD_ANNOUNCE);
    ck_assert_uint_eq(i.appValid, 0u);
}
END_TEST

START_TEST(test_info_parse_rejects)
{
    BlFrame_t f;
    BlInfo_t i;

    blPackInfo(1, BL_CMD_HELLO, BL_ST_OK, 1, &f);
    ck_assert_int_eq(blParseInfo(&f, 3, &i), -1);
    f.data[0] = BL_CMD_WRITE; /* an ordinary reply, not INFO/announce */
    ck_assert_int_eq(blParseInfo(&f, 1, &i), -1);
    f.data[0] = BL_CMD_HELLO;
    f.dlc = 6;
    ck_assert_int_eq(blParseInfo(&f, 1, &i), -1);
}
END_TEST

START_TEST(test_record_round_trip)
{
    uint8_t rec[32];
    uint32_t size = 0;
    uint32_t crc = 0;
    unsigned k;

    blRecordPack(0x1000u, 0x01020304u, rec);
    ck_assert_uint_eq(rec[0], 0x4B);
    ck_assert_uint_eq(rec[1], 0x4F);
    ck_assert_uint_eq(rec[2], 0x4C);
    ck_assert_uint_eq(rec[3], 0x42);
    ck_assert_uint_eq(rec[5], 0x10);
    ck_assert_uint_eq(rec[8], 0x04);
    ck_assert_uint_eq(rec[12], 0xFB); /* ~0x01020304 = 0xFEFDFCFB */
    ck_assert_uint_eq(rec[15], 0xFE);
    for (k = 16; k < 32; k++) {
        ck_assert_uint_eq(rec[k], 0xFF);
    }
    ck_assert_int_eq(blRecordParse(rec, &size, &crc), 0);
    ck_assert_uint_eq(size, 0x1000u);
    ck_assert_uint_eq(crc, 0x01020304u);
}
END_TEST

START_TEST(test_record_parse_rejects)
{
    uint8_t rec[32];
    uint32_t size;
    uint32_t crc;

    blRecordPack(BL_APP_MAX_SIZE, 5u, rec);
    ck_assert_int_eq(blRecordParse(rec, &size, &crc), 0); /* max size is legal */

    blRecordPack(64u, 5u, rec);
    rec[0] ^= 1u;
    ck_assert_int_eq(blRecordParse(rec, &size, &crc), -1); /* magic */

    blRecordPack(64u, 5u, rec);
    rec[12] ^= 1u;
    ck_assert_int_eq(blRecordParse(rec, &size, &crc), -1); /* ~crc */

    blRecordPack(0u, 5u, rec);
    ck_assert_int_eq(blRecordParse(rec, &size, &crc), -1);
    blRecordPack(48u + 1u, 5u, rec);
    ck_assert_int_eq(blRecordParse(rec, &size, &crc), -1); /* not a multiple of 32 */
    blRecordPack(BL_APP_MAX_SIZE + 32u, 5u, rec);
    ck_assert_int_eq(blRecordParse(rec, &size, &crc), -1); /* too big */

    memset(rec, 0xFF, 32);
    ck_assert_int_eq(blRecordParse(rec, &size, &crc), -1); /* erased flash */
}
END_TEST

/* ---- bl_core ---- */

START_TEST(test_full_session)
{
    static uint8_t image[4096];
    BlFrame_t f;
    BlFrame_t a;
    BlInfo_t info;
    BlReply_t r;
    uint32_t crc;

    fillImage(image, sizeof(image));
    crc = blCrc32(0u, image, sizeof(image));

    blCoreAnnounce(&bl, &a);
    ck_assert_int_eq(blParseInfo(&a, NODE, &info), 0);
    ck_assert_uint_eq(info.cmd, BL_CMD_ANNOUNCE);
    ck_assert_uint_eq(info.appValid, 0u);

    blPackHello(NODE, &f);
    ck_assert_int_eq(blCoreOnFrame(&bl, &f, &a), 1);
    ck_assert_int_eq(blParseInfo(&a, NODE, &info), 0);
    ck_assert_uint_eq(info.cmd, BL_CMD_HELLO);
    ck_assert_uint_eq(info.status, BL_ST_OK);
    ck_assert_uint_eq(info.appValid, 0u);

    flashImage(image, sizeof(image));
    ck_assert_int_eq(blCoreAppValid(&bl), 1);
    ck_assert_int_eq(memcmp(flash, image, sizeof(image)), 0);
    ck_assert_int_eq(blCoreRunRequested(&bl), 0);

    blCoreAnnounce(&bl, &a);
    ck_assert_int_eq(blParseInfo(&a, NODE, &info), 0);
    ck_assert_uint_eq(info.appValid, 1u);

    blPackRun(NODE, &f);
    ck_assert_int_eq(send(&f, &r), 1);
    ck_assert_uint_eq(r.cmd, BL_CMD_RUN);
    ck_assert_uint_eq(r.status, BL_ST_OK);
    ck_assert_int_eq(blCoreRunRequested(&bl), 1);
    (void)crc;
}
END_TEST

START_TEST(test_full_session_max_size)
{
    static uint8_t image[BL_APP_MAX_SIZE];
    uint8_t rec[32];

    fillImage(image, sizeof(image));
    flashImage(image, sizeof(image));
    ck_assert_int_eq(blCoreAppValid(&bl), 1);
    ck_assert_int_eq(memcmp(flash, image, sizeof(image)), 0);
    blRecordPack(BL_APP_MAX_SIZE, blCrc32(0u, image, sizeof(image)), rec);
    ck_assert_int_eq(memcmp(&flash[BL_RECORD_OFFSET], rec, 32), 0);
}
END_TEST

START_TEST(test_erase_invalidates_app)
{
    static uint8_t image[1024];

    fillImage(image, sizeof(image));
    flashImage(image, sizeof(image));
    ck_assert_int_eq(blCoreAppValid(&bl), 1);
    doErase(2048u, BL_ST_OK);
    ck_assert_int_eq(blCoreAppValid(&bl), 0);
}
END_TEST

START_TEST(test_corrupt_image_invalid)
{
    static uint8_t image[1024];

    fillImage(image, sizeof(image));
    flashImage(image, sizeof(image));
    flash[100] ^= 0x01; /* the fake lets the test flip a bit behind the core's back */
    ck_assert_int_eq(blCoreAppValid(&bl), 0);
}
END_TEST

START_TEST(test_erase_range)
{
    BlFrame_t f;

    doErase(0u, BL_ST_RANGE);
    doErase(33u, BL_ST_RANGE);
    doErase(BL_APP_MAX_SIZE + 32u, BL_ST_RANGE);
    ck_assert_uint_eq(eraseCalls, 0u);
    doErase(32u, BL_ST_OK);
    doErase(BL_APP_MAX_SIZE, BL_ST_OK);
    blPackErase(NODE, 64u, &f);
    f.dlc = 4;
    expectReply(&f, BL_CMD_ERASE, BL_ST_BAD_CMD, 0u);
}
END_TEST

START_TEST(test_erase_failure)
{
    failEraseNext = 1;
    doErase(1024u, BL_ST_FLASH);
    failEraseNext = 0;
    {
        BlFrame_t f;
        uint8_t w[32] = {0};

        blPackWrite(NODE, 0u, &f);
        expectReply(&f, BL_CMD_WRITE, BL_ST_SEQ, 0u); /* failed erase left no session */
        (void)w;
    }
}
END_TEST

START_TEST(test_write_before_erase)
{
    BlFrame_t f;

    blPackWrite(NODE, 0u, &f);
    expectReply(&f, BL_CMD_WRITE, BL_ST_SEQ, 0u);
    ck_assert_uint_eq(programCalls, 0u);
}
END_TEST

START_TEST(test_write_range_and_seq)
{
    BlFrame_t f;

    doErase(128u, BL_ST_OK);
    blPackWrite(NODE, 128u, &f); /* first byte past the image */
    expectReply(&f, BL_CMD_WRITE, BL_ST_RANGE, 128u);
    blPackWrite(NODE, 0x00100000u, &f);
    expectReply(&f, BL_CMD_WRITE, BL_ST_RANGE, 0x00100000u);
    blPackWrite(NODE, 16u, &f); /* not a multiple of 32 */
    expectReply(&f, BL_CMD_WRITE, BL_ST_RANGE, 16u);
    blPackWrite(NODE, 64u, &f); /* skips word 0 and 1 */
    expectReply(&f, BL_CMD_WRITE, BL_ST_SEQ, 64u);
    f.dlc = 4;
    expectReply(&f, BL_CMD_WRITE, BL_ST_BAD_CMD, BL_ARG_NONE);
    ck_assert_uint_eq(programCalls, 0u);
}
END_TEST

START_TEST(test_repeat_write_same_and_different)
{
    uint8_t a[32];
    uint8_t b[32];

    memset(a, 0xA5, 32);
    memset(b, 0x5A, 32);
    doErase(128u, BL_ST_OK);
    doWrite(0u, a, BL_ST_OK);
    ck_assert_uint_eq(programCalls, 1u);
    doWrite(0u, a, BL_ST_OK); /* retry: OK, no second program */
    ck_assert_uint_eq(programCalls, 1u);
    doWrite(0u, b, BL_ST_SEQ); /* other bytes over a programmed word */
    ck_assert_uint_eq(programCalls, 1u);
    ck_assert_int_eq(memcmp(flash, a, 32), 0);
    doWrite(32u, b, BL_ST_OK); /* progress continues after the retries */
    ck_assert_uint_eq(programCalls, 2u);
}
END_TEST

START_TEST(test_partial_word_dropped)
{
    BlFrame_t f;
    BlReply_t r;
    uint8_t a[32];
    uint8_t junk[8] = {9, 9, 9, 9, 9, 9, 9, 9};

    memset(a, 0x11, 32);
    doErase(64u, BL_ST_OK);
    doWriteCmdOk(0u);
    blPackData(NODE, junk, &f);
    ck_assert_int_eq(send(&f, &r), 0);
    ck_assert_int_eq(send(&f, &r), 0);
    doWrite(0u, a, BL_ST_OK); /* new WRITE: the 2 junk frames must not leak in */
    ck_assert_int_eq(memcmp(flash, a, 32), 0);
}
END_TEST

START_TEST(test_data_without_write)
{
    BlFrame_t f;
    uint8_t d[8] = {0};
    uint8_t w[32] = {0};

    blPackData(NODE, d, &f);
    expectReply(&f, BL_CMD_WRITE, BL_ST_SEQ, BL_ARG_NONE);
    doErase(64u, BL_ST_OK);
    expectReply(&f, BL_CMD_WRITE, BL_ST_SEQ, BL_ARG_NONE);
    doWrite(0u, w, BL_ST_OK);
    expectReply(&f, BL_CMD_WRITE, BL_ST_SEQ, BL_ARG_NONE); /* word done, nothing pending */
}
END_TEST

START_TEST(test_data_bad_dlc)
{
    BlFrame_t f;
    BlReply_t r;
    uint8_t d[8] = {0};
    uint8_t w[32];

    memset(w, 0x77, 32);
    doErase(64u, BL_ST_OK);
    doWriteCmdOk(0u);
    blPackData(NODE, d, &f);
    ck_assert_int_eq(send(&f, &r), 0);
    f.dlc = 7;
    expectReply(&f, BL_CMD_WRITE, BL_ST_BAD_CMD, 0u);
    blPackData(NODE, d, &f);
    expectReply(&f, BL_CMD_WRITE, BL_ST_SEQ, BL_ARG_NONE); /* pending write was dropped */
    doWrite(0u, w, BL_ST_OK);
    ck_assert_int_eq(memcmp(flash, w, 32), 0);
}
END_TEST

START_TEST(test_wrong_crc)
{
    static uint8_t image[512];
    BlFrame_t f;
    uint32_t crc;
    uint32_t off;

    fillImage(image, sizeof(image));
    crc = blCrc32(0u, image, sizeof(image));
    doErase(sizeof(image), BL_ST_OK);
    for (off = 0; off < sizeof(image); off += 32u) {
        doWrite(off, &image[off], BL_ST_OK);
    }
    blPackVerify(NODE, crc ^ 1u, &f);
    expectReply(&f, BL_CMD_VERIFY, BL_ST_CRC, crc); /* arg is the CRC the node computed */
    ck_assert_int_eq(blCoreAppValid(&bl), 0);
    ck_assert_uint_eq(programCalls, sizeof(image) / 32u); /* no record written */
    blPackRun(NODE, &f);
    expectReply(&f, BL_CMD_RUN, BL_ST_NO_APP, 0u);
    ck_assert_int_eq(blCoreRunRequested(&bl), 0);
}
END_TEST

START_TEST(test_verify_before_erase)
{
    BlFrame_t f;

    blPackVerify(NODE, 0u, &f);
    expectReply(&f, BL_CMD_VERIFY, BL_ST_SEQ, 0u);
    ck_assert_uint_eq(programCalls, 0u);
}
END_TEST

START_TEST(test_verify_retry_after_record)
{
    static uint8_t image[256];
    BlFrame_t f;
    uint32_t crc;
    unsigned before;

    fillImage(image, sizeof(image));
    crc = blCrc32(0u, image, sizeof(image));
    flashImage(image, sizeof(image));
    before = programCalls;
    blPackVerify(NODE, crc, &f);
    expectReply(&f, BL_CMD_VERIFY, BL_ST_OK, crc); /* the reply got lost, the Pi asks again */
    ck_assert_uint_eq(programCalls, before);
    ck_assert_int_eq(blCoreAppValid(&bl), 1);
}
END_TEST

START_TEST(test_program_failure)
{
    BlFrame_t f;
    uint8_t w[32];

    memset(w, 0x33, 32);
    doErase(128u, BL_ST_OK);
    failProgramAt = 0;
    doWrite(0u, w, BL_ST_FLASH);
    failProgramAt = -1;
    doWrite(0u, w, BL_ST_OK); /* nextExpected did not advance, same offset again works */
    failProgramAt = 32;
    doWrite(32u, w, BL_ST_FLASH);
    (void)f;
}
END_TEST

START_TEST(test_record_program_failure)
{
    static uint8_t image[64];
    BlFrame_t f;
    uint32_t crc;
    uint32_t off;

    fillImage(image, sizeof(image));
    crc = blCrc32(0u, image, sizeof(image));
    doErase(sizeof(image), BL_ST_OK);
    for (off = 0; off < sizeof(image); off += 32u) {
        doWrite(off, &image[off], BL_ST_OK);
    }
    failProgramAt = (int)BL_RECORD_OFFSET;
    blPackVerify(NODE, crc, &f);
    expectReply(&f, BL_CMD_VERIFY, BL_ST_FLASH, crc);
    ck_assert_int_eq(blCoreAppValid(&bl), 0);
    failProgramAt = -1;
    expectReply(&f, BL_CMD_VERIFY, BL_ST_OK, crc);
    ck_assert_int_eq(blCoreAppValid(&bl), 1);
}
END_TEST

START_TEST(test_run_without_app)
{
    BlFrame_t f;

    blPackRun(NODE, &f);
    expectReply(&f, BL_CMD_RUN, BL_ST_NO_APP, 0u);
    ck_assert_int_eq(blCoreRunRequested(&bl), 0);
}
END_TEST

START_TEST(test_other_node_and_ids_ignored)
{
    BlFrame_t f;
    BlFrame_t out;
    uint8_t d[8] = {0};

    blPackHello(OTHER_NODE, &f);
    ck_assert_int_eq(blCoreOnFrame(&bl, &f, &out), 0);
    blPackErase(OTHER_NODE, 64u, &f);
    ck_assert_int_eq(blCoreOnFrame(&bl, &f, &out), 0);
    blPackData(OTHER_NODE, d, &f);
    ck_assert_int_eq(blCoreOnFrame(&bl, &f, &out), 0);
    blPackReply(NODE, BL_CMD_RUN, BL_ST_OK, 0u, &f); /* an RSP frame, even for our node */
    ck_assert_int_eq(blCoreOnFrame(&bl, &f, &out), 0);
    f.id = 0x0F0;
    ck_assert_int_eq(blCoreOnFrame(&bl, &f, &out), 0);
    ck_assert_uint_eq(eraseCalls, 0u);
}
END_TEST

START_TEST(test_bad_cmd)
{
    BlFrame_t f;

    blPackHello(NODE, &f);
    f.data[0] = 0x7E; /* unknown command */
    expectReply(&f, 0x7E, BL_ST_BAD_CMD, 0u);
    f.data[0] = BL_CMD_ANNOUNCE; /* 0x00 is reply-only */
    expectReply(&f, BL_CMD_ANNOUNCE, BL_ST_BAD_CMD, 0u);
    blPackHello(NODE, &f);
    f.dlc = 2; /* HELLO is DLC 1 */
    expectReply(&f, BL_CMD_HELLO, BL_ST_BAD_CMD, 0u);
    blPackRun(NODE, &f);
    f.dlc = 5;
    expectReply(&f, BL_CMD_RUN, BL_ST_BAD_CMD, 0u);
    blPackVerify(NODE, 0u, &f);
    f.dlc = 1;
    expectReply(&f, BL_CMD_VERIFY, BL_ST_BAD_CMD, 0u);
}
END_TEST

START_TEST(test_erase_resets_session)
{
    static uint8_t image[128];
    BlFrame_t f;
    uint8_t w[32];

    fillImage(image, sizeof(image));
    flashImage(image, sizeof(image));
    blPackRun(NODE, &f);
    expectReply(&f, BL_CMD_RUN, BL_ST_OK, 0u);
    ck_assert_int_eq(blCoreRunRequested(&bl), 1);
    doErase(128u, BL_ST_OK);
    ck_assert_int_eq(blCoreRunRequested(&bl), 0);
    memset(w, 0x44, 32);
    blPackWrite(NODE, 32u, &f); /* nextExpected is 0 again */
    expectReply(&f, BL_CMD_WRITE, BL_ST_SEQ, 32u);
}
END_TEST

static Suite *blSuite(void)
{
    Suite *s = suite_create("blproto");
    TCase *tc = tcase_create("core");

    tcase_set_timeout(tc, 60);
    tcase_add_checked_fixture(tc, setup, NULL);
    tcase_add_test(tc, test_crc_vector);
    tcase_add_test(tc, test_crc_chain_and_empty);
    tcase_add_test(tc, test_crc_four_ff);
    tcase_add_test(tc, test_u32_le);
    tcase_add_test(tc, test_ids_and_limits);
    tcase_add_test(tc, test_pack_commands);
    tcase_add_test(tc, test_reply_round_trip);
    tcase_add_test(tc, test_reply_parse_rejects);
    tcase_add_test(tc, test_info_round_trip);
    tcase_add_test(tc, test_info_parse_rejects);
    tcase_add_test(tc, test_record_round_trip);
    tcase_add_test(tc, test_record_parse_rejects);
    tcase_add_test(tc, test_full_session);
    tcase_add_test(tc, test_full_session_max_size);
    tcase_add_test(tc, test_erase_invalidates_app);
    tcase_add_test(tc, test_corrupt_image_invalid);
    tcase_add_test(tc, test_erase_range);
    tcase_add_test(tc, test_erase_failure);
    tcase_add_test(tc, test_write_before_erase);
    tcase_add_test(tc, test_write_range_and_seq);
    tcase_add_test(tc, test_repeat_write_same_and_different);
    tcase_add_test(tc, test_partial_word_dropped);
    tcase_add_test(tc, test_data_without_write);
    tcase_add_test(tc, test_data_bad_dlc);
    tcase_add_test(tc, test_wrong_crc);
    tcase_add_test(tc, test_verify_before_erase);
    tcase_add_test(tc, test_verify_retry_after_record);
    tcase_add_test(tc, test_program_failure);
    tcase_add_test(tc, test_record_program_failure);
    tcase_add_test(tc, test_run_without_app);
    tcase_add_test(tc, test_other_node_and_ids_ignored);
    tcase_add_test(tc, test_bad_cmd);
    tcase_add_test(tc, test_erase_resets_session);
    suite_add_tcase(s, tc);
    return s;
}

int main(void)
{
    int failed;
    SRunner *sr = srunner_create(blSuite());

    srunner_run_all(sr, CK_NORMAL);
    failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
