/**
 * @file    cdc_stream_parser.h
 * @brief   Byte-stream framing for the fixed 256-byte CDC protocol frame (UART has no NSS).
 *
 * Hardware independent (no HAL / FreeRTOS): also compiled on the PC in Tests/host_uart and
 * cross-checked against the Python StreamDecoder.
 *
 * The wire format is UNCHANGED: a frame is exactly CDC_FRAME_SIZE bytes starting with the magic
 * bytes 0x44 0x43, version 0x01, payload_len <= 236 and a CRC-32 over bytes 0..251.
 *
 * Algorithm (sliding candidate, no byte is ever consumed before it is proven not to start a frame):
 *   - candidate buffer p->buf[0..fill) always starts with 0x44 (or is empty);
 *   - as bytes arrive the header prefix is validated incrementally: magic, version, payload_len;
 *   - at CDC_FRAME_SIZE bytes cdc_frame_parse() (existing CRC32) decides;
 *   - on ANY failure the first byte of the candidate is dropped and the remaining bytes are
 *     re-examined for the next 0x44, so a real frame that started inside a corrupted candidate
 *     (partial frame followed by a complete one, noise containing 0x44 0x43 ...) is still found.
 */
#ifndef CDC_STREAM_PARSER_H
#define CDC_STREAM_PARSER_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "cdc_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t frames_ok;        /* complete frames with valid CRC delivered                       */
    uint32_t crc_errors;       /* 256-byte candidates (valid header) that failed CRC32           */
    uint32_t bad_version;      /* magic matched, version byte did not                            */
    uint32_t bad_length;       /* magic+version matched, payload_len > 236                       */
    uint32_t noise_bytes;      /* bytes skipped while hunting for a frame start                  */
    uint32_t discarded;        /* candidates abandoned (any reason) - "incomplete/invalid frame" */
} cdc_stream_stats_t;

/** Reason passed to the reject handler. Header fields are only valid as far as they were received. */
typedef struct {
    cdc_parse_status_t status;   /* CDC_E_VERSION, CDC_E_LENGTH or CDC_E_CRC                      */
    uint8_t  msg_type;           /* valid if have_msg_type                                         */
    uint16_t sequence;           /* valid if have_seq                                              */
    bool     have_msg_type;
    bool     have_seq;
} cdc_reject_info_t;

typedef void (*cdc_frame_cb_t)(void *ctx, const uint8_t frame[CDC_FRAME_SIZE], const cdc_header_t *hdr);
typedef void (*cdc_reject_cb_t)(void *ctx, const cdc_reject_info_t *info);

typedef struct {
    uint8_t  buf[CDC_FRAME_SIZE];
    uint16_t fill;
    cdc_stream_stats_t stats;
} cdc_stream_parser_t;

void cdc_stream_init(cdc_stream_parser_t *p);
/** Drop any partially received candidate (e.g. after an RX overflow / DMA restart). Stats are kept. */
void cdc_stream_reset(cdc_stream_parser_t *p);
/** Feed an arbitrary chunk (1..n bytes, any alignment). Valid frames -> on_frame (buffer valid only
 *  during the call); rejected candidates -> on_reject (may be NULL). */
void cdc_stream_feed(cdc_stream_parser_t *p, const uint8_t *data, size_t len,
                     cdc_frame_cb_t on_frame, cdc_reject_cb_t on_reject, void *ctx);

#ifdef __cplusplus
}
#endif
#endif /* CDC_STREAM_PARSER_H */
