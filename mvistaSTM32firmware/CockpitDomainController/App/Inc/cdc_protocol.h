/**
 * @file    cdc_protocol.h
 * @brief   Cockpit Domain Controller SPI protocol v1 (hardware independent).
 *
 * Fixed 256-byte frames, little-endian, explicit field (de)serialisation.
 * No compiler dependent struct is ever copied to / from the wire.
 * This file has NO dependency on HAL/FreeRTOS so it is also compiled on the
 * host (Tests/c_host) to cross-check against the Python implementation.
 *
 * Wire layout (offsets in bytes):
 *   0  magic          u16   0x4344
 *   2  version        u8    0x01
 *   3  msg_type       u8
 *   4  sequence       u16
 *   6  payload_len    u16   0..236
 *   8  flags          u16
 *   10 timestamp_ms   u32
 *   14 reserved       u16   (0)
 *   16 payload        236 bytes (unused part zero filled)
 *   252 crc32         u32   CRC-32/ISO-HDLC over bytes 0..251
 */
#ifndef CDC_PROTOCOL_H
#define CDC_PROTOCOL_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CDC_FRAME_SIZE       256u
#define CDC_HEADER_SIZE      16u
#define CDC_PAYLOAD_MAX      236u
#define CDC_CRC_SIZE         4u
#define CDC_CRC_OFFSET       (CDC_FRAME_SIZE - CDC_CRC_SIZE)   /* 252 */
#define CDC_MAGIC            0x4344u
#define CDC_VERSION          0x01u

/* ---- message ids ------------------------------------------------------- */
#define CDC_MSG_VEHICLE_TELEMETRY  0x01u
#define CDC_MSG_TELLTALE_STATUS    0x02u
#define CDC_MSG_DIAGNOSTIC_STATUS  0x03u
#define CDC_MSG_HMI_COMMAND        0x10u
#define CDC_MSG_CONFIG_UPDATE      0x11u
#define CDC_MSG_REQUEST_FULL_STATE 0x12u
#define CDC_MSG_ACK                0x20u
#define CDC_MSG_ERROR              0xFFu

/* ---- header flags ------------------------------------------------------ */
#define CDC_FLAG_BOOT        (1u << 0)  /* STM32 has not yet seen a valid host frame since reset */
#define CDC_FLAG_SIM_RUNNING (1u << 1)
#define CDC_FLAG_RESPONSE    (1u << 2)  /* frame is a reply to a host request/command            */
#define CDC_FLAG_HOST_OK     (1u << 3)  /* STM32 considers the host connected                    */
#define CDC_FLAG_FULL_STATE  (1u << 4)  /* frame is part of a REQUEST_FULL_STATE answer          */

/* ---- error / status codes (ERROR.error_code, ACK.status) ---------------- */
#define CDC_ST_OK            0x00u
#define CDC_ERR_BAD_MAGIC    0x01u
#define CDC_ERR_BAD_VERSION  0x02u
#define CDC_ERR_BAD_LENGTH   0x03u
#define CDC_ERR_BAD_CRC      0x04u
#define CDC_ERR_BAD_SEQUENCE 0x05u
#define CDC_ERR_UNKNOWN_MSG  0x06u
#define CDC_ERR_BAD_PARAM    0x07u
#define CDC_ERR_BUSY         0x08u

/* ---- HMI command ids (HMI_COMMAND.cmd) ---------------------------------- */
#define CDC_CMD_START_SIMULATION   0x01u
#define CDC_CMD_STOP_SIMULATION    0x02u
#define CDC_CMD_SET_SCENARIO       0x03u  /* arg0 = scenario id                 */
#define CDC_CMD_SET_SPEED_TARGET   0x05u  /* arg1 = km/h (0..220), MANUAL only  */
#define CDC_CMD_SET_INDICATOR_MODE 0x06u  /* arg0: 0 off,1 left,2 right,3 auto  */
#define CDC_CMD_SET_HAZARD_MODE    0x07u  /* arg0: 0 off,1 on,2 auto            */

/* ---- CONFIG_UPDATE keys ------------------------------------------------- */
#define CDC_CFG_TELEMETRY_PERIOD_MS 0x01u /* value 10..1000                      */

/* ---- scenarios ---------------------------------------------------------- */
#define CDC_SCN_IDLE     0u
#define CDC_SCN_CITY     1u
#define CDC_SCN_HIGHWAY  2u
#define CDC_SCN_WARNINGS 3u
#define CDC_SCN_MANUAL   4u
#define CDC_SCN_COUNT    5u

/* ---- gear codes --------------------------------------------------------- */
#define CDC_GEAR_P 0u
#define CDC_GEAR_R 1u
#define CDC_GEAR_N 2u
#define CDC_GEAR_1 3u   /* gears 1..6 -> 3..8 */
#define CDC_GEAR_6 8u

/* ---- ignition ----------------------------------------------------------- */
#define CDC_IGN_OFF 0u
#define CDC_IGN_ACC 1u
#define CDC_IGN_ON  2u
#define CDC_IGN_START 3u

/* ---- telltale bitmap (lit state, includes blinking phase) --------------- */
#define CDC_TT_LEFT          (1u << 0)
#define CDC_TT_RIGHT         (1u << 1)
#define CDC_TT_HAZARD        (1u << 2)   /* hazard mode active (steady)        */
#define CDC_TT_HIGH_BEAM     (1u << 3)
#define CDC_TT_LOW_FUEL      (1u << 4)
#define CDC_TT_OVERHEAT      (1u << 5)
#define CDC_TT_ABS           (1u << 6)
#define CDC_TT_BATTERY       (1u << 7)
#define CDC_TT_OIL           (1u << 8)
#define CDC_TT_SEATBELT      (1u << 9)
#define CDC_TT_COOLANT_LEVEL (1u << 10)

/* ---- warning bitmap (active conditions, steady) ------------------------- */
#define CDC_WARN_LOW_FUEL      (1u << 0)
#define CDC_WARN_OVERHEAT      (1u << 1)
#define CDC_WARN_ABS           (1u << 2)
#define CDC_WARN_BATTERY       (1u << 3)
#define CDC_WARN_OIL           (1u << 4)
#define CDC_WARN_SEATBELT      (1u << 5)
#define CDC_WARN_COOLANT_LEVEL (1u << 6)

/* ---- payload sizes ------------------------------------------------------ */
#define CDC_LEN_TELEMETRY  28u
#define CDC_LEN_TELLTALE   12u
#define CDC_LEN_DIAG       48u
#define CDC_LEN_ACK         8u
#define CDC_LEN_ERROR       8u
#define CDC_LEN_COMMAND     8u
#define CDC_LEN_CONFIG      8u
#define CDC_LEN_FULLSTATE   0u

/* ---- parse status ------------------------------------------------------- */
typedef enum {
    CDC_OK = 0,
    CDC_E_MAGIC,
    CDC_E_VERSION,
    CDC_E_LENGTH,
    CDC_E_CRC
} cdc_parse_status_t;

/* ---- host-side (not wire) representations ------------------------------- */
typedef struct {
    uint16_t magic;
    uint8_t  version;
    uint8_t  msg_type;
    uint16_t sequence;
    uint16_t payload_len;
    uint16_t flags;
    uint32_t timestamp_ms;
    uint16_t reserved;
} cdc_header_t;

typedef struct {
    uint16_t speed_dkmh;      /* 0.1 km/h   */
    uint16_t rpm;
    uint16_t fuel_pm;         /* 0.1 %      */
    int16_t  coolant_dc;      /* 0.1 degC   */
    uint8_t  coolant_level;   /* %          */
    uint8_t  gear;
    uint8_t  ignition;
    uint8_t  sim_running;
    uint32_t telltale_bitmap;
    uint32_t warning_bitmap;
    uint16_t battery_mv;
    uint8_t  scenario;
    uint32_t sim_time_ms;
} cdc_telemetry_t;

typedef struct {
    uint32_t telltale_bitmap;
    uint32_t warning_bitmap;
    uint16_t change_count;
    uint8_t  blink_phase;
} cdc_telltale_status_t;

typedef struct {
    uint32_t uptime_ms;
    uint32_t frames_tx;
    uint32_t rx_valid;
    uint32_t crc_errors;
    uint32_t invalid_frames;
    uint32_t seq_errors;
    uint32_t dma_errors;
    uint32_t incomplete_txn;
    uint32_t spi_errors;
    uint32_t host_timeouts;
    uint32_t free_heap;
    uint16_t min_stack_words;
    uint16_t diag_flags;      /* bit0 host connected */
} cdc_diag_status_t;

typedef struct {
    uint8_t  acked_msg_type;
    uint8_t  status;
    uint16_t acked_seq;
    uint32_t detail;
} cdc_ack_t;

typedef struct {
    uint8_t  error_code;
    uint8_t  offending_msg_type;
    uint16_t offending_seq;
    uint32_t detail;
} cdc_error_t;

typedef struct {
    uint8_t  cmd;
    uint8_t  arg0;
    uint16_t arg1;
    uint32_t arg2;
} cdc_command_t;

typedef struct {
    uint8_t  key;
    uint32_t value;
} cdc_config_t;

/* ---- little endian helpers --------------------------------------------- */
static inline void cdc_put_u16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void cdc_put_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static inline uint16_t cdc_get_u16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static inline uint32_t cdc_get_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* ---- CRC-32/ISO-HDLC (poly 0x04C11DB7 reflected, init/xorout 0xFFFFFFFF) - */
uint32_t cdc_crc32(const uint8_t *data, size_t len);
uint32_t cdc_crc32_update(uint32_t crc, const uint8_t *data, size_t len); /* raw state, no init/final xor */

/* ---- frame ------------------------------------------------------------- */
/** Build a complete 256-byte frame. Returns false if payload_len > 236 or args NULL. */
bool cdc_frame_build(uint8_t out[CDC_FRAME_SIZE], uint8_t msg_type, uint16_t seq, uint16_t flags,
                     uint32_t timestamp_ms, const uint8_t *payload, uint16_t payload_len);
/** Validate + decode header. Check order: magic, version, payload length, CRC. */
cdc_parse_status_t cdc_frame_parse(const uint8_t in[CDC_FRAME_SIZE], cdc_header_t *hdr);

/* ---- payload codecs: return payload length written / true on success ---- */
uint16_t cdc_enc_telemetry(uint8_t *p, const cdc_telemetry_t *t);
bool     cdc_dec_telemetry(const uint8_t *p, uint16_t len, cdc_telemetry_t *t);
uint16_t cdc_enc_telltale(uint8_t *p, const cdc_telltale_status_t *t);
bool     cdc_dec_telltale(const uint8_t *p, uint16_t len, cdc_telltale_status_t *t);
uint16_t cdc_enc_diag(uint8_t *p, const cdc_diag_status_t *d);
bool     cdc_dec_diag(const uint8_t *p, uint16_t len, cdc_diag_status_t *d);
uint16_t cdc_enc_ack(uint8_t *p, const cdc_ack_t *a);
bool     cdc_dec_ack(const uint8_t *p, uint16_t len, cdc_ack_t *a);
uint16_t cdc_enc_error(uint8_t *p, const cdc_error_t *e);
bool     cdc_dec_error(const uint8_t *p, uint16_t len, cdc_error_t *e);
uint16_t cdc_enc_command(uint8_t *p, const cdc_command_t *c);
bool     cdc_dec_command(const uint8_t *p, uint16_t len, cdc_command_t *c);
uint16_t cdc_enc_config(uint8_t *p, const cdc_config_t *c);
bool     cdc_dec_config(const uint8_t *p, uint16_t len, cdc_config_t *c);

#ifdef __cplusplus
}
#endif
#endif /* CDC_PROTOCOL_H */
