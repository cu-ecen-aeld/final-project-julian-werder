#ifndef EMU_MESSAGES_H
#define EMU_MESSAGES_H

/*
 * Car CAN bus emulator: message model and frame packing. Pure C, no HAL or
 * FreeRTOS, so it builds on the host. Standard 11-bit IDs, DLC 8, big-endian
 * multi-byte fields, unused bytes 0.
 */

#include <stdint.h>

#define EMU_DLC 8U

/* Message IDs and periods. */
#define EMU_ID_INV_STATUS 0x0A0U
#define EMU_ID_INV_TEMPS 0x0A1U
#define EMU_ID_BMS_PACK 0x0B0U
#define EMU_ID_BMS_CELLS 0x0B1U
#define EMU_ID_PDU_STATUS 0x0C0U
#define EMU_ID_IMD_STATUS 0x0D0U
#define EMU_ID_FW_VERSION 0x0F0U

#define EMU_PERIOD_INV_STATUS_MS 10U
#define EMU_PERIOD_INV_TEMPS_MS 100U
#define EMU_PERIOD_BMS_PACK_MS 20U
#define EMU_PERIOD_BMS_CELLS_MS 100U
#define EMU_PERIOD_PDU_STATUS_MS 100U
#define EMU_PERIOD_IMD_STATUS_MS 100U
#define EMU_PERIOD_FW_VERSION_MS 1000U

/* EMU_CAR_BUS=1 drops the emulated car messages so the app can sit on a real car bus; only the version
 * frame stays */
#ifdef EMU_CAR_BUS
#define EMU_MSG_COUNT 1U
#else
#define EMU_MSG_COUNT 7U
#endif

/* Model timeline (ms inside the 20 s cycle). */
#define EMU_CYCLE_MS 20000U
#define EMU_RAMP_UP_END_MS 5000U
#define EMU_HOLD_END_MS 12000U
#define EMU_RAMP_DOWN_END_MS 17000U

#define EMU_ERPM_MAX 30000
#define EMU_PACK_CURRENT_MAX_A 150.0f
#define EMU_REGEN_CURRENT_A (-40.0f)
#define EMU_DISCHARGE_LIMIT_A 200U
#define EMU_IMD_ISOLATION_KOHM 2000U
#define EMU_IMD_STATUS_OK 0U
#define EMU_CELL_COUNT 96U
#define EMU_CELL_SPREAD_MV 10.0f

#define EMU_PDU_CHANNELS 8U
/*
 * Fixed PDU channel loads in A, channels 1..8:
 * 1.2, 2.5, 0.8, 4.0, 1.5, 3.0, 0.5, 2.0 (wire bytes 0x0C 0x19 0x08 0x28
 * 0x0F 0x1E 0x05 0x14).
 */
#define EMU_PDU_LOADS_A {1.2f, 2.5f, 0.8f, 4.0f, 1.5f, 3.0f, 0.5f, 2.0f}

/* Physical values of the emulated car, filled by emuModelStep(). */
typedef struct {
    int32_t erpm;
    float duty_pct;
    float pack_voltage_v;
    float pack_current_a; /* positive = discharge, negative = regen */
    float soc_pct;
    float inverter_temp_c;
    float motor_temp_c;
    float cell_temp_c;
    float pdu_current_a[EMU_PDU_CHANNELS];
    uint16_t imd_isolation_kohm;
    uint8_t imd_status;
    uint8_t fault_code;
    uint8_t drive_enable;
    uint8_t bms_counter; /* (t_ms / 20) & 0xFF */
} EmuState_t;

typedef void (*EmuPackFn_t)(const EmuState_t *s, uint8_t data[EMU_DLC]);

typedef struct {
    uint16_t id; /* 11-bit standard ID, DLC is always EMU_DLC */
    uint32_t period_ms;
    EmuPackFn_t pack;
} EmuMsg_t;

/* Fills the state from t_ms alone (deterministic, 20 s cycle). */
void emuModelStep(EmuState_t *s, uint32_t t_ms);

void emuPackInvStatus(const EmuState_t *s, uint8_t data[EMU_DLC]);
void emuPackInvTemps(const EmuState_t *s, uint8_t data[EMU_DLC]);
void emuPackBmsPack(const EmuState_t *s, uint8_t data[EMU_DLC]);
void emuPackBmsCells(const EmuState_t *s, uint8_t data[EMU_DLC]);
void emuPackPduStatus(const EmuState_t *s, uint8_t data[EMU_DLC]);
void emuPackImdStatus(const EmuState_t *s, uint8_t data[EMU_DLC]);

/*
 * Firmware version frame (ID 0x0F0, every 1000 ms): bytes 0-3 = EMU_FW_VERSION
 * (u32 little-endian, like the burst fields), bytes 4-7 = 0. The state is not
 * used. EMU_FW_VERSION defaults to 1 and can be set with
 * -DEMU_EXTRA_DEFINES="EMU_FW_VERSION=2".
 */
#ifndef EMU_FW_VERSION
#define EMU_FW_VERSION 1U
#endif
void emuPackFwVersion(const EmuState_t *s, uint8_t data[EMU_DLC]);

/*
 * Loss-test burst mode. A control frame on EMU_ID_BURST_CTRL starts or stops a
 * burst of EMU_ID_BURST_DATA frames. Unlike the car messages, the burst fields
 * are little-endian.
 *   control: byte 0 = command, bytes 1-2 = frames per second (u16 LE),
 *            bytes 3-6 = frame count (u32 LE)
 *   burst:   bytes 0-3 = sequence number from 0 (u32 LE), bytes 4-7 = 0xA5
 */
#define EMU_ID_BURST_CTRL 0x7F0U
#define EMU_ID_BURST_DATA 0x7F1U

#define EMU_BURST_CMD_STOP 0U
#define EMU_BURST_CMD_START 1U
#define EMU_BURST_CTRL_MIN_DLC 7U
#define EMU_BURST_FILL 0xA5U

typedef struct {
    uint8_t command; /* EMU_BURST_CMD_STOP or EMU_BURST_CMD_START */
    uint16_t fps;
    uint32_t count;
} EmuBurstCtrl_t;

/*
 * Parses a control frame of dlc bytes. Returns 0 and fills out on success;
 * returns -1 (out untouched) if dlc is below EMU_BURST_CTRL_MIN_DLC or the
 * command is unknown.
 */
int emuParseBurstCtrl(const uint8_t *data, uint32_t dlc, EmuBurstCtrl_t *out);

/* Packs burst frame number seq. */
void emuPackBurstFrame(uint32_t seq, uint8_t data[EMU_DLC]);

/*
 * Writes the messages due at t_ms (t_ms % period_ms == 0) to out, at most max
 * entries, in schedule order. Returns the number written.
 */
uint32_t emuDueMessages(uint32_t t_ms, const EmuMsg_t **out, uint32_t max);

#endif /* EMU_MESSAGES_H */
