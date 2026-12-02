#include "emu_messages.h"

#define EMU_SOC_START_PCT 90.0
#define EMU_SOC_STEP_PCT 0.5
#define EMU_SOC_CYCLES 80U
#define EMU_BMS_COUNTER_DIV_MS 20U
#define EMU_NOMINAL_VOLTAGE_V 400.0
#define EMU_VOLTAGE_SAG_V_PER_A 0.05
#define EMU_ERPM_TO_A 0.005

static const EmuMsg_t emuSchedule[EMU_MSG_COUNT] = {
#ifndef EMU_CAR_BUS
    {EMU_ID_INV_STATUS, EMU_PERIOD_INV_STATUS_MS, emuPackInvStatus},
    {EMU_ID_INV_TEMPS, EMU_PERIOD_INV_TEMPS_MS, emuPackInvTemps},
    {EMU_ID_BMS_PACK, EMU_PERIOD_BMS_PACK_MS, emuPackBmsPack},
    {EMU_ID_BMS_CELLS, EMU_PERIOD_BMS_CELLS_MS, emuPackBmsCells},
    {EMU_ID_PDU_STATUS, EMU_PERIOD_PDU_STATUS_MS, emuPackPduStatus},
    {EMU_ID_IMD_STATUS, EMU_PERIOD_IMD_STATUS_MS, emuPackImdStatus},
#endif
    {EMU_ID_FW_VERSION, EMU_PERIOD_FW_VERSION_MS, emuPackFwVersion},
};

/* Round to nearest, halves away from zero (no libm). */
static int32_t emuRound(double x)
{
    return (int32_t)((x < 0.0) ? (x - 0.5) : (x + 0.5));
}

/* Physical value to wire value: scale, round, clamp to [lo, hi]. */
static int32_t emuScale(double value, double scale, int32_t lo, int32_t hi)
{
    double scaled = value * scale;
    int32_t r;

    if (scaled <= (double)lo) {
        return lo;
    }
    if (scaled >= (double)hi) {
        return hi;
    }
    r = emuRound(scaled);
    if (r < lo) {
        r = lo;
    }
    if (r > hi) {
        r = hi;
    }
    return r;
}

static void emuPut16(uint8_t *d, uint16_t v)
{
    d[0] = (uint8_t)(v >> 8);
    d[1] = (uint8_t)(v & 0xFFU);
}

static void emuPut32(uint8_t *d, uint32_t v)
{
    d[0] = (uint8_t)(v >> 24);
    d[1] = (uint8_t)((v >> 16) & 0xFFU);
    d[2] = (uint8_t)((v >> 8) & 0xFFU);
    d[3] = (uint8_t)(v & 0xFFU);
}

static void emuClear(uint8_t data[EMU_DLC])
{
    uint32_t i;

    for (i = 0; i < EMU_DLC; i++) {
        data[i] = 0;
    }
}

void emuModelStep(EmuState_t *s, uint32_t t_ms)
{
    static const float pdu_loads[EMU_PDU_CHANNELS] = EMU_PDU_LOADS_A;
    uint32_t tc = t_ms % EMU_CYCLE_MS;
    uint32_t cycle = t_ms / EMU_CYCLE_MS;
    double erpm;
    double current;
    uint32_t i;

    if (tc < EMU_RAMP_UP_END_MS) {
        erpm = (double)EMU_ERPM_MAX * (double)tc / (double)EMU_RAMP_UP_END_MS;
    } else if (tc < EMU_HOLD_END_MS) {
        erpm = (double)EMU_ERPM_MAX;
    } else if (tc < EMU_RAMP_DOWN_END_MS) {
        erpm = (double)EMU_ERPM_MAX * (double)(EMU_RAMP_DOWN_END_MS - tc)
               / (double)(EMU_RAMP_DOWN_END_MS - EMU_HOLD_END_MS);
    } else {
        erpm = 0.0;
    }

    if (tc < EMU_HOLD_END_MS) {
        current = erpm * EMU_ERPM_TO_A;
        if (current > (double)EMU_PACK_CURRENT_MAX_A) {
            current = (double)EMU_PACK_CURRENT_MAX_A;
        }
    } else if (tc < EMU_RAMP_DOWN_END_MS) {
        current = (double)EMU_REGEN_CURRENT_A;
    } else {
        current = 0.0;
    }

    s->erpm = emuRound(erpm);
    s->duty_pct = (float)(erpm / (double)EMU_ERPM_MAX * 100.0);
    s->pack_current_a = (float)current;
    s->pack_voltage_v =
        (float)(EMU_NOMINAL_VOLTAGE_V - EMU_VOLTAGE_SAG_V_PER_A * current);
    s->soc_pct = (float)(EMU_SOC_START_PCT
                         - EMU_SOC_STEP_PCT * (double)(cycle % EMU_SOC_CYCLES));
    s->inverter_temp_c = (float)(30.0 + current / 10.0);
    s->motor_temp_c = (float)(35.0 + current / 8.0);
    s->cell_temp_c = (float)(25.0 + current / 20.0);
    for (i = 0; i < EMU_PDU_CHANNELS; i++) {
        s->pdu_current_a[i] = pdu_loads[i];
    }
    s->imd_isolation_kohm = (uint16_t)EMU_IMD_ISOLATION_KOHM;
    s->imd_status = (uint8_t)EMU_IMD_STATUS_OK;
    s->fault_code = 0;
    s->drive_enable = (s->erpm > 0) ? 1U : 0U;
    s->bms_counter = (uint8_t)((t_ms / EMU_BMS_COUNTER_DIV_MS) & 0xFFU);
}

void emuPackInvStatus(const EmuState_t *s, uint8_t data[EMU_DLC])
{
    emuClear(data);
    emuPut32(&data[0], (uint32_t)s->erpm);
    emuPut16(&data[4], (uint16_t)(int16_t)emuScale(s->duty_pct, 10.0, -32768, 32767));
    emuPut16(&data[6], (uint16_t)emuScale(s->pack_voltage_v, 10.0, 0, 65535));
}

void emuPackInvTemps(const EmuState_t *s, uint8_t data[EMU_DLC])
{
    emuClear(data);
    emuPut16(&data[0], (uint16_t)(int16_t)emuScale(s->inverter_temp_c, 10.0, -32768, 32767));
    emuPut16(&data[2], (uint16_t)(int16_t)emuScale(s->motor_temp_c, 10.0, -32768, 32767));
    data[4] = s->fault_code;
    data[5] = s->drive_enable;
}

void emuPackBmsPack(const EmuState_t *s, uint8_t data[EMU_DLC])
{
    emuClear(data);
    emuPut16(&data[0], (uint16_t)emuScale(s->pack_voltage_v, 10.0, 0, 65535));
    emuPut16(&data[2], (uint16_t)(int16_t)emuScale(s->pack_current_a, 10.0, -32768, 32767));
    data[4] = (uint8_t)emuScale(s->soc_pct, 2.0, 0, 255);
    emuPut16(&data[5], (uint16_t)EMU_DISCHARGE_LIMIT_A);
    data[7] = s->bms_counter;
}

void emuPackBmsCells(const EmuState_t *s, uint8_t data[EMU_DLC])
{
    double avg_mv = (double)s->pack_voltage_v * 1000.0 / (double)EMU_CELL_COUNT;

    emuClear(data);
    emuPut16(&data[0], (uint16_t)emuScale(avg_mv + (double)EMU_CELL_SPREAD_MV, 1.0, 0, 65535));
    emuPut16(&data[2], (uint16_t)emuScale(avg_mv - (double)EMU_CELL_SPREAD_MV, 1.0, 0, 65535));
    data[4] = (uint8_t)(int8_t)emuScale(s->cell_temp_c, 1.0, -128, 127);
    data[5] = data[4];
    data[6] = data[4];
}

void emuPackPduStatus(const EmuState_t *s, uint8_t data[EMU_DLC])
{
    uint32_t i;

    emuClear(data);
    for (i = 0; i < EMU_PDU_CHANNELS; i++) {
        data[i] = (uint8_t)emuScale(s->pdu_current_a[i], 10.0, 0, 255);
    }
}

void emuPackImdStatus(const EmuState_t *s, uint8_t data[EMU_DLC])
{
    emuClear(data);
    emuPut16(&data[0], s->imd_isolation_kohm);
    data[2] = s->imd_status;
}

int emuParseBurstCtrl(const uint8_t *data, uint32_t dlc, EmuBurstCtrl_t *out)
{
    if (dlc < EMU_BURST_CTRL_MIN_DLC) {
        return -1;
    }
    if (data[0] != EMU_BURST_CMD_STOP && data[0] != EMU_BURST_CMD_START) {
        return -1;
    }
    out->command = data[0];
    out->fps = (uint16_t)((uint32_t)data[1] | ((uint32_t)data[2] << 8));
    out->count = (uint32_t)data[3] | ((uint32_t)data[4] << 8)
                 | ((uint32_t)data[5] << 16) | ((uint32_t)data[6] << 24);
    return 0;
}

void emuPackBurstFrame(uint32_t seq, uint8_t data[EMU_DLC])
{
    uint32_t i;

    data[0] = (uint8_t)(seq & 0xFFU);
    data[1] = (uint8_t)((seq >> 8) & 0xFFU);
    data[2] = (uint8_t)((seq >> 16) & 0xFFU);
    data[3] = (uint8_t)(seq >> 24);
    for (i = 4; i < EMU_DLC; i++) {
        data[i] = EMU_BURST_FILL;
    }
}

uint32_t emuDueMessages(uint32_t t_ms, const EmuMsg_t **out, uint32_t max)
{
    uint32_t n = 0;
    uint32_t i;

    for (i = 0; i < EMU_MSG_COUNT && n < max; i++) {
        if ((t_ms % emuSchedule[i].period_ms) == 0U) {
            out[n] = &emuSchedule[i];
            n++;
        }
    }
    return n;
}

void emuPackFwVersion(const EmuState_t *s, uint8_t data[EMU_DLC])
{
    uint32_t v = (uint32_t)EMU_FW_VERSION;
    uint32_t i;

    (void)s;
    data[0] = (uint8_t)(v & 0xFFU);
    data[1] = (uint8_t)((v >> 8) & 0xFFU);
    data[2] = (uint8_t)((v >> 16) & 0xFFU);
    data[3] = (uint8_t)(v >> 24);
    for (i = 4; i < EMU_DLC; i++) {
        data[i] = 0;
    }
}
