/*
 * Host tests for emu_messages (libcheck). Expected bytes are worked out by
 * hand from the model described in emu_messages.h, not computed by the code under
 * test. Wire units: duty 0.1 %, voltage 0.1 V, current 0.1 A, temp 0.1 C,
 * SoC 0.5 %, cell mV; rounding half away from zero.
 */
#include <check.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "emu_messages.h"

typedef void (*PackFn_t)(const EmuState_t *s, uint8_t data[EMU_DLC]);

static void expectAt(uint32_t t_ms, PackFn_t fn, const uint8_t want[EMU_DLC])
{
    EmuState_t s;
    uint8_t got[EMU_DLC];

    emuModelStep(&s, t_ms);
    fn(&s, got);
    ck_assert_msg(memcmp(got, want, EMU_DLC) == 0,
                  "t=%u got %02X %02X %02X %02X %02X %02X %02X %02X",
                  (unsigned)t_ms, got[0], got[1], got[2], got[3], got[4], got[5], got[6], got[7]);
}

/* ERPM int32, duty 0.1 %, DC voltage 0.1 V. */
START_TEST(test_inv_status)
{
    /* t=0: ERPM 0, duty 0, 400.0 V = 4000 = 0x0FA0 */
    const uint8_t t0[8] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0F, 0xA0};
    /* t=2500: ERPM 15000 = 0x3A98, duty 50.0 % = 500 = 0x01F4, 75 A -> 396.25 V -> 3963 = 0x0F7B */
    const uint8_t t2500[8] = {0x00, 0x00, 0x3A, 0x98, 0x01, 0xF4, 0x0F, 0x7B};
    /* t=8000: ERPM 30000 = 0x7530, duty 100.0 % = 1000 = 0x03E8, 150 A -> 392.5 V = 3925 = 0x0F55 */
    const uint8_t t8000[8] = {0x00, 0x00, 0x75, 0x30, 0x03, 0xE8, 0x0F, 0x55};
    /* t=15000: ERPM 12000 = 0x2EE0, duty 40.0 % = 400 = 0x0190, -40 A -> 402.0 V = 4020 = 0x0FB4 */
    const uint8_t t15000[8] = {0x00, 0x00, 0x2E, 0xE0, 0x01, 0x90, 0x0F, 0xB4};

    expectAt(0, emuPackInvStatus, t0);
    expectAt(2500, emuPackInvStatus, t2500);
    expectAt(8000, emuPackInvStatus, t8000);
    expectAt(15000, emuPackInvStatus, t15000);
}
END_TEST

/* ctrl temp, motor temp (0.1 C), fault, drive enable. */
START_TEST(test_inv_temps)
{
    /* t=0: 30.0 C = 300 = 0x012C, 35.0 C = 350 = 0x015E, disabled */
    const uint8_t t0[8] = {0x01, 0x2C, 0x01, 0x5E, 0x00, 0x00, 0x00, 0x00};
    /* t=2500: 30+7.5 = 37.5 C = 375 = 0x0177, 35+75/8 = 44.375 C = 443.75 -> 444 = 0x01BC */
    const uint8_t t2500[8] = {0x01, 0x77, 0x01, 0xBC, 0x00, 0x01, 0x00, 0x00};
    /* t=8000: 45.0 C = 450 = 0x01C2, 35+18.75 = 53.75 C = 537.5 -> 538 = 0x021A */
    const uint8_t t8000[8] = {0x01, 0xC2, 0x02, 0x1A, 0x00, 0x01, 0x00, 0x00};
    /* t=15000: 30-4 = 26.0 C = 260 = 0x0104, 35-5 = 30.0 C = 300 = 0x012C */
    const uint8_t t15000[8] = {0x01, 0x04, 0x01, 0x2C, 0x00, 0x01, 0x00, 0x00};

    expectAt(0, emuPackInvTemps, t0);
    expectAt(2500, emuPackInvTemps, t2500);
    expectAt(8000, emuPackInvTemps, t8000);
    expectAt(15000, emuPackInvTemps, t15000);
}
END_TEST

/* voltage, current, SoC, discharge limit 200 A = 0x00C8, rolling counter (t/20)&0xFF. */
START_TEST(test_bms_pack)
{
    /* t=0: 4000 = 0x0FA0, 0 A, SoC 90 % = 180 = 0xB4, counter 0 */
    const uint8_t t0[8] = {0x0F, 0xA0, 0x00, 0x00, 0xB4, 0x00, 0xC8, 0x00};
    /* t=2500: 3963 = 0x0F7B, 75.0 A = 750 = 0x02EE, counter 125 = 0x7D */
    const uint8_t t2500[8] = {0x0F, 0x7B, 0x02, 0xEE, 0xB4, 0x00, 0xC8, 0x7D};
    /* t=8000: 3925 = 0x0F55, 150.0 A = 1500 = 0x05DC, counter 400 & 0xFF = 144 = 0x90 */
    const uint8_t t8000[8] = {0x0F, 0x55, 0x05, 0xDC, 0xB4, 0x00, 0xC8, 0x90};
    /* t=15000: 4020 = 0x0FB4, -40.0 A = -400 = 0xFE70, counter 750 & 0xFF = 238 = 0xEE */
    const uint8_t t15000[8] = {0x0F, 0xB4, 0xFE, 0x70, 0xB4, 0x00, 0xC8, 0xEE};

    expectAt(0, emuPackBmsPack, t0);
    expectAt(2500, emuPackBmsPack, t2500);
    expectAt(8000, emuPackBmsPack, t8000);
    expectAt(15000, emuPackBmsPack, t15000);
}
END_TEST

/* max cell mV, min cell mV, max/min/avg temp C. */
START_TEST(test_bms_cells)
{
    /* t=0: 400.0 V / 96 = 4166.667 mV; max 4176.667 -> 4177 = 0x1051, min 4156.667 -> 4157 = 0x103D; 25 C = 0x19 */
    const uint8_t t0[8] = {0x10, 0x51, 0x10, 0x3D, 0x19, 0x19, 0x19, 0x00};
    /* t=2500: 396.25 / 96 = 4127.604 mV; max 4137.604 -> 4138 = 0x102A, min 4117.604 -> 4118 = 0x1016;
     * 25+3.75 = 28.75 -> 29 = 0x1D */
    const uint8_t t2500[8] = {0x10, 0x2A, 0x10, 0x16, 0x1D, 0x1D, 0x1D, 0x00};
    /* t=8000: 392.5 / 96 = 4088.54 mV; max 4098.54 -> 4099 = 0x1003, min 4078.54 -> 4079 = 0x0FEF;
     * 25+7.5 = 32.5 -> 33 = 0x21 */
    const uint8_t t8000[8] = {0x10, 0x03, 0x0F, 0xEF, 0x21, 0x21, 0x21, 0x00};
    /* t=15000: 402.0 / 96 = 4187.5 mV; max 4197.5 -> 4198 = 0x1066, min 4177.5 -> 4178 = 0x1052;
     * 25-2 = 23 = 0x17 */
    const uint8_t t15000[8] = {0x10, 0x66, 0x10, 0x52, 0x17, 0x17, 0x17, 0x00};

    expectAt(0, emuPackBmsCells, t0);
    expectAt(2500, emuPackBmsCells, t2500);
    expectAt(8000, emuPackBmsCells, t8000);
    expectAt(15000, emuPackBmsCells, t15000);
}
END_TEST

/* Fixed loads 1.2 2.5 0.8 4.0 1.5 3.0 0.5 2.0 A in 0.1 A, same at every time. */
START_TEST(test_pdu_status)
{
    const uint8_t want[8] = {0x0C, 0x19, 0x08, 0x28, 0x0F, 0x1E, 0x05, 0x14};

    expectAt(0, emuPackPduStatus, want);
    expectAt(2500, emuPackPduStatus, want);
    expectAt(8000, emuPackPduStatus, want);
    expectAt(15000, emuPackPduStatus, want);
}
END_TEST

/* Isolation 2000 kOhm = 0x07D0, status 0, same at every time. */
START_TEST(test_imd_status)
{
    const uint8_t want[8] = {0x07, 0xD0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

    expectAt(0, emuPackImdStatus, want);
    expectAt(2500, emuPackImdStatus, want);
    expectAt(8000, emuPackImdStatus, want);
    expectAt(15000, emuPackImdStatus, want);
}
END_TEST

/* Ramp edges, idle and the 20 s wrap. */
START_TEST(test_model_phases)
{
    EmuState_t s;

    emuModelStep(&s, 4999);
    ck_assert_int_eq(s.erpm, 29994);
    emuModelStep(&s, 5000);
    ck_assert_int_eq(s.erpm, 30000);
    emuModelStep(&s, 11999);
    ck_assert_int_eq(s.erpm, 30000);
    emuModelStep(&s, 12000);
    ck_assert_int_eq(s.erpm, 30000);
    ck_assert(s.pack_current_a == -40.0f);
    emuModelStep(&s, 16999);
    ck_assert_int_eq(s.erpm, 6);
    emuModelStep(&s, 17000);
    ck_assert_int_eq(s.erpm, 0);
    ck_assert(s.pack_current_a == 0.0f);
    ck_assert_int_eq(s.drive_enable, 0);
    emuModelStep(&s, 20000);
    ck_assert_int_eq(s.erpm, 0);
    emuModelStep(&s, 22500);
    ck_assert_int_eq(s.erpm, 15000);
}
END_TEST

/* SoC 90 % - 0.5 % per cycle, back to 90 % after 80 cycles (50.5 % is the lowest). */
START_TEST(test_soc_cycles)
{
    EmuState_t s;
    uint8_t d[EMU_DLC];

    emuModelStep(&s, 20000U);
    emuPackBmsPack(&s, d);
    ck_assert_int_eq(d[4], 179); /* 89.5 % */
    emuModelStep(&s, 20000U * 79U);
    emuPackBmsPack(&s, d);
    ck_assert_int_eq(d[4], 101); /* 50.5 % */
    emuModelStep(&s, 20000U * 80U);
    emuPackBmsPack(&s, d);
    ck_assert_int_eq(d[4], 180); /* 90 % again */
}
END_TEST

/* Over t = 0..999 each ID is due period-count times. */
START_TEST(test_due_counts)
{
    static const uint16_t ids[EMU_MSG_COUNT] = {
        EMU_ID_INV_STATUS, EMU_ID_INV_TEMPS, EMU_ID_BMS_PACK,
        EMU_ID_BMS_CELLS, EMU_ID_PDU_STATUS, EMU_ID_IMD_STATUS, EMU_ID_FW_VERSION};
    static const uint32_t want[EMU_MSG_COUNT] = {100, 10, 50, 10, 10, 10, 1};
    uint32_t count[EMU_MSG_COUNT] = {0};
    const EmuMsg_t *due[EMU_MSG_COUNT];
    uint32_t t;
    uint32_t i;
    uint32_t j;
    uint32_t n;

    for (t = 0; t < 1000; t++) {
        n = emuDueMessages(t, due, EMU_MSG_COUNT);
        for (i = 0; i < n; i++) {
            for (j = 0; j < EMU_MSG_COUNT; j++) {
                if (due[i]->id == ids[j]) {
                    count[j]++;
                }
            }
        }
    }
    for (j = 0; j < EMU_MSG_COUNT; j++) {
        ck_assert_msg(count[j] == want[j], "id 0x%03X due %u times, want %u",
                      (unsigned)ids[j], (unsigned)count[j], (unsigned)want[j]);
    }
    /* t=0 everything is due, t=1 only the 10 ms message is not (1 % 10 != 0), max limits the output */
    ck_assert_uint_eq(emuDueMessages(0, due, EMU_MSG_COUNT), EMU_MSG_COUNT);
    ck_assert_uint_eq(emuDueMessages(0, due, 2), 2);
    ck_assert_uint_eq(emuDueMessages(1, due, EMU_MSG_COUNT), 0);
    ck_assert_uint_eq(emuDueMessages(10, due, EMU_MSG_COUNT), 1);
    ck_assert_uint_eq(due[0]->id, EMU_ID_INV_STATUS);
    ck_assert_uint_eq(emuDueMessages(20, due, EMU_MSG_COUNT), 2);
    ck_assert_uint_eq(due[1]->id, EMU_ID_BMS_PACK);
}
END_TEST

/* Control frame: command, fps u16 LE, count u32 LE. */
START_TEST(test_burst_ctrl_good)
{
    /* start, 1000 fps = 0x03E8 -> E8 03, 100000 frames = 0x000186A0 -> A0 86 01 00 */
    const uint8_t start[8] = {0x01, 0xE8, 0x03, 0xA0, 0x86, 0x01, 0x00, 0x00};
    /* stop, rest ignored by the caller but still parsed; DLC exactly 7 is enough */
    const uint8_t stop[7] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    EmuBurstCtrl_t c = {0xFF, 0xFFFF, 0xFFFFFFFFU};

    ck_assert_int_eq(emuParseBurstCtrl(start, 8, &c), 0);
    ck_assert_uint_eq(c.command, EMU_BURST_CMD_START);
    ck_assert_uint_eq(c.fps, 1000);
    ck_assert_uint_eq(c.count, 100000U);
    ck_assert_int_eq(emuParseBurstCtrl(stop, 7, &c), 0);
    ck_assert_uint_eq(c.command, EMU_BURST_CMD_STOP);
    ck_assert_uint_eq(c.count, 0);
}
END_TEST

/* A DLC below 7 is rejected and leaves the output alone. */
START_TEST(test_burst_ctrl_short_dlc)
{
    const uint8_t d[8] = {0x01, 0xE8, 0x03, 0xA0, 0x86, 0x01, 0x00, 0x00};
    EmuBurstCtrl_t c = {0xFF, 0xFFFF, 0xFFFFFFFFU};

    ck_assert_int_eq(emuParseBurstCtrl(d, 6, &c), -1);
    ck_assert_int_eq(emuParseBurstCtrl(d, 0, &c), -1);
    ck_assert_uint_eq(c.command, 0xFF);
    ck_assert_uint_eq(c.fps, 0xFFFF);
    ck_assert_uint_eq(c.count, 0xFFFFFFFFU);
}
END_TEST

START_TEST(test_burst_ctrl_unknown_cmd)
{
    const uint8_t d[8] = {0x02, 0xE8, 0x03, 0xA0, 0x86, 0x01, 0x00, 0x00};
    const uint8_t e[8] = {0xFF, 0xE8, 0x03, 0xA0, 0x86, 0x01, 0x00, 0x00};
    EmuBurstCtrl_t c = {0xFF, 0xFFFF, 0xFFFFFFFFU};

    ck_assert_int_eq(emuParseBurstCtrl(d, 8, &c), -1);
    ck_assert_int_eq(emuParseBurstCtrl(e, 8, &c), -1);
    ck_assert_uint_eq(c.fps, 0xFFFF);
}
END_TEST

/* Burst frame: sequence u32 little-endian, then four 0xA5 bytes. */
START_TEST(test_burst_pack)
{
    const uint8_t s0[8] = {0x00, 0x00, 0x00, 0x00, 0xA5, 0xA5, 0xA5, 0xA5};
    /* 0x12345678 -> 78 56 34 12 */
    const uint8_t s1[8] = {0x78, 0x56, 0x34, 0x12, 0xA5, 0xA5, 0xA5, 0xA5};
    const uint8_t s2[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xA5, 0xA5, 0xA5, 0xA5};
    uint8_t got[EMU_DLC];

    emuPackBurstFrame(0, got);
    ck_assert_int_eq(memcmp(got, s0, EMU_DLC), 0);
    emuPackBurstFrame(0x12345678U, got);
    ck_assert_int_eq(memcmp(got, s1, EMU_DLC), 0);
    emuPackBurstFrame(0xFFFFFFFFU, got);
    ck_assert_int_eq(memcmp(got, s2, EMU_DLC), 0);
}
END_TEST

/*
 * Version frame 0x0F0: EMU_FW_VERSION u32 little-endian, then four 0 bytes,
 * whatever the model state. run_tests.sh builds once with the default (1) and
 * once with 0x01020304, so a wrong byte order shows up.
 */
START_TEST(test_fw_version)
{
#if EMU_FW_VERSION == 1
    const uint8_t want[8] = {0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
#elif EMU_FW_VERSION == 0x01020304
    const uint8_t want[8] = {0x04, 0x03, 0x02, 0x01, 0x00, 0x00, 0x00, 0x00};
#else
#error "test_fw_version has no expected bytes for this EMU_FW_VERSION"
#endif

    expectAt(0, emuPackFwVersion, want);
    expectAt(8000, emuPackFwVersion, want);
}
END_TEST

/* The version frame is in the schedule: ID 0x0F0, 1000 ms, due at t=0 and t=1000 only. */
START_TEST(test_fw_version_in_schedule)
{
    const EmuMsg_t *due[EMU_MSG_COUNT];
    uint32_t n;
    uint32_t i;
    uint32_t found = 0;

    ck_assert_uint_eq(EMU_ID_FW_VERSION, 0x0F0U);
    n = emuDueMessages(1000, due, EMU_MSG_COUNT);
    for (i = 0; i < n; i++) {
        if (due[i]->id == 0x0F0U) {
            found++;
            ck_assert_uint_eq(due[i]->period_ms, 1000U);
        }
    }
    ck_assert_uint_eq(found, 1);
    n = emuDueMessages(500, due, EMU_MSG_COUNT);
    for (i = 0; i < n; i++) {
        ck_assert_uint_ne(due[i]->id, 0x0F0U);
    }
}
END_TEST

static Suite *emuSuite(void)
{
    Suite *su = suite_create("emu_messages");
    TCase *tc = tcase_create("core");

    tcase_add_test(tc, test_inv_status);
    tcase_add_test(tc, test_inv_temps);
    tcase_add_test(tc, test_bms_pack);
    tcase_add_test(tc, test_bms_cells);
    tcase_add_test(tc, test_pdu_status);
    tcase_add_test(tc, test_imd_status);
    tcase_add_test(tc, test_model_phases);
    tcase_add_test(tc, test_soc_cycles);
    tcase_add_test(tc, test_due_counts);
    tcase_add_test(tc, test_burst_ctrl_good);
    tcase_add_test(tc, test_burst_ctrl_short_dlc);
    tcase_add_test(tc, test_burst_ctrl_unknown_cmd);
    tcase_add_test(tc, test_burst_pack);
    tcase_add_test(tc, test_fw_version);
    tcase_add_test(tc, test_fw_version_in_schedule);
    suite_add_tcase(su, tc);
    return su;
}

int main(void)
{
    SRunner *sr = srunner_create(emuSuite());
    int failed;

    srunner_run_all(sr, CK_NORMAL);
    failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
