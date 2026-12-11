/**
 * @file    cdc_protocol.c
 * @brief   Cockpit Domain Controller SPI protocol v1 - implementation.
 */
#include "cdc_protocol.h"
#include <string.h>

/* Nibble-wise table for the reflected polynomial 0xEDB88320 (CRC-32/ISO-HDLC). */
static const uint32_t s_crc_nibble[16] = {
    0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
    0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C
};

uint32_t cdc_crc32_update(uint32_t crc, const uint8_t *data, size_t len)
{
    while (len--) {
        crc ^= *data++;
        crc = (crc >> 4) ^ s_crc_nibble[crc & 0x0Fu];
        crc = (crc >> 4) ^ s_crc_nibble[crc & 0x0Fu];
    }
    return crc;
}

uint32_t cdc_crc32(const uint8_t *data, size_t len)
{
    return cdc_crc32_update(0xFFFFFFFFu, data, len) ^ 0xFFFFFFFFu;
}

bool cdc_frame_build(uint8_t out[CDC_FRAME_SIZE], uint8_t msg_type, uint16_t seq, uint16_t flags,
                     uint32_t timestamp_ms, const uint8_t *payload, uint16_t payload_len)
{
    if (out == NULL || payload_len > CDC_PAYLOAD_MAX || (payload == NULL && payload_len != 0u)) {
        return false;
    }
    memset(out, 0, CDC_FRAME_SIZE);
    cdc_put_u16(&out[0], CDC_MAGIC);
    out[2] = CDC_VERSION;
    out[3] = msg_type;
    cdc_put_u16(&out[4], seq);
    cdc_put_u16(&out[6], payload_len);
    cdc_put_u16(&out[8], flags);
    cdc_put_u32(&out[10], timestamp_ms);
    cdc_put_u16(&out[14], 0u);
    if (payload_len != 0u) {
        memcpy(&out[CDC_HEADER_SIZE], payload, payload_len);
    }
    cdc_put_u32(&out[CDC_CRC_OFFSET], cdc_crc32(out, CDC_CRC_OFFSET));
    return true;
}

cdc_parse_status_t cdc_frame_parse(const uint8_t in[CDC_FRAME_SIZE], cdc_header_t *hdr)
{
    cdc_header_t h;
    h.magic        = cdc_get_u16(&in[0]);
    h.version      = in[2];
    h.msg_type     = in[3];
    h.sequence     = cdc_get_u16(&in[4]);
    h.payload_len  = cdc_get_u16(&in[6]);
    h.flags        = cdc_get_u16(&in[8]);
    h.timestamp_ms = cdc_get_u32(&in[10]);
    h.reserved     = cdc_get_u16(&in[14]);
    if (hdr != NULL) {
        *hdr = h;
    }
    if (h.magic != CDC_MAGIC)            { return CDC_E_MAGIC; }
    if (h.version != CDC_VERSION)        { return CDC_E_VERSION; }
    if (h.payload_len > CDC_PAYLOAD_MAX) { return CDC_E_LENGTH; }
    if (cdc_get_u32(&in[CDC_CRC_OFFSET]) != cdc_crc32(in, CDC_CRC_OFFSET)) { return CDC_E_CRC; }
    return CDC_OK;
}

/* ---- telemetry (28 bytes) ---------------------------------------------- */
uint16_t cdc_enc_telemetry(uint8_t *p, const cdc_telemetry_t *t)
{
    memset(p, 0, CDC_LEN_TELEMETRY);
    cdc_put_u16(&p[0],  t->speed_dkmh);
    cdc_put_u16(&p[2],  t->rpm);
    cdc_put_u16(&p[4],  t->fuel_pm);
    cdc_put_u16(&p[6],  (uint16_t)t->coolant_dc);
    p[8]  = t->coolant_level;
    p[9]  = t->gear;
    p[10] = t->ignition;
    p[11] = t->sim_running;
    cdc_put_u32(&p[12], t->telltale_bitmap);
    cdc_put_u32(&p[16], t->warning_bitmap);
    cdc_put_u16(&p[20], t->battery_mv);
    p[22] = t->scenario;
    p[23] = 0u;
    cdc_put_u32(&p[24], t->sim_time_ms);
    return CDC_LEN_TELEMETRY;
}

bool cdc_dec_telemetry(const uint8_t *p, uint16_t len, cdc_telemetry_t *t)
{
    if (len < CDC_LEN_TELEMETRY) { return false; }
    t->speed_dkmh      = cdc_get_u16(&p[0]);
    t->rpm             = cdc_get_u16(&p[2]);
    t->fuel_pm         = cdc_get_u16(&p[4]);
    t->coolant_dc      = (int16_t)cdc_get_u16(&p[6]);
    t->coolant_level   = p[8];
    t->gear            = p[9];
    t->ignition        = p[10];
    t->sim_running     = p[11];
    t->telltale_bitmap = cdc_get_u32(&p[12]);
    t->warning_bitmap  = cdc_get_u32(&p[16]);
    t->battery_mv      = cdc_get_u16(&p[20]);
    t->scenario        = p[22];
    t->sim_time_ms     = cdc_get_u32(&p[24]);
    return true;
}

/* ---- telltale status (12 bytes) ---------------------------------------- */
uint16_t cdc_enc_telltale(uint8_t *p, const cdc_telltale_status_t *t)
{
    memset(p, 0, CDC_LEN_TELLTALE);
    cdc_put_u32(&p[0], t->telltale_bitmap);
    cdc_put_u32(&p[4], t->warning_bitmap);
    cdc_put_u16(&p[8], t->change_count);
    p[10] = t->blink_phase;
    return CDC_LEN_TELLTALE;
}

bool cdc_dec_telltale(const uint8_t *p, uint16_t len, cdc_telltale_status_t *t)
{
    if (len < CDC_LEN_TELLTALE) { return false; }
    t->telltale_bitmap = cdc_get_u32(&p[0]);
    t->warning_bitmap  = cdc_get_u32(&p[4]);
    t->change_count    = cdc_get_u16(&p[8]);
    t->blink_phase     = p[10];
    return true;
}

/* ---- diagnostic status (48 bytes) -------------------------------------- */
uint16_t cdc_enc_diag(uint8_t *p, const cdc_diag_status_t *d)
{
    memset(p, 0, CDC_LEN_DIAG);
    cdc_put_u32(&p[0],  d->uptime_ms);
    cdc_put_u32(&p[4],  d->frames_tx);
    cdc_put_u32(&p[8],  d->rx_valid);
    cdc_put_u32(&p[12], d->crc_errors);
    cdc_put_u32(&p[16], d->invalid_frames);
    cdc_put_u32(&p[20], d->seq_errors);
    cdc_put_u32(&p[24], d->dma_errors);
    cdc_put_u32(&p[28], d->incomplete_txn);
    cdc_put_u32(&p[32], d->spi_errors);
    cdc_put_u32(&p[36], d->host_timeouts);
    cdc_put_u32(&p[40], d->free_heap);
    cdc_put_u16(&p[44], d->min_stack_words);
    cdc_put_u16(&p[46], d->diag_flags);
    return CDC_LEN_DIAG;
}

bool cdc_dec_diag(const uint8_t *p, uint16_t len, cdc_diag_status_t *d)
{
    if (len < CDC_LEN_DIAG) { return false; }
    d->uptime_ms       = cdc_get_u32(&p[0]);
    d->frames_tx       = cdc_get_u32(&p[4]);
    d->rx_valid        = cdc_get_u32(&p[8]);
    d->crc_errors      = cdc_get_u32(&p[12]);
    d->invalid_frames  = cdc_get_u32(&p[16]);
    d->seq_errors      = cdc_get_u32(&p[20]);
    d->dma_errors      = cdc_get_u32(&p[24]);
    d->incomplete_txn  = cdc_get_u32(&p[28]);
    d->spi_errors      = cdc_get_u32(&p[32]);
    d->host_timeouts   = cdc_get_u32(&p[36]);
    d->free_heap       = cdc_get_u32(&p[40]);
    d->min_stack_words = cdc_get_u16(&p[44]);
    d->diag_flags      = cdc_get_u16(&p[46]);
    return true;
}

/* ---- ack / error (8 bytes each) ---------------------------------------- */
uint16_t cdc_enc_ack(uint8_t *p, const cdc_ack_t *a)
{
    memset(p, 0, CDC_LEN_ACK);
    p[0] = a->acked_msg_type;
    p[1] = a->status;
    cdc_put_u16(&p[2], a->acked_seq);
    cdc_put_u32(&p[4], a->detail);
    return CDC_LEN_ACK;
}

bool cdc_dec_ack(const uint8_t *p, uint16_t len, cdc_ack_t *a)
{
    if (len < CDC_LEN_ACK) { return false; }
    a->acked_msg_type = p[0];
    a->status         = p[1];
    a->acked_seq      = cdc_get_u16(&p[2]);
    a->detail         = cdc_get_u32(&p[4]);
    return true;
}

uint16_t cdc_enc_error(uint8_t *p, const cdc_error_t *e)
{
    memset(p, 0, CDC_LEN_ERROR);
    p[0] = e->error_code;
    p[1] = e->offending_msg_type;
    cdc_put_u16(&p[2], e->offending_seq);
    cdc_put_u32(&p[4], e->detail);
    return CDC_LEN_ERROR;
}

bool cdc_dec_error(const uint8_t *p, uint16_t len, cdc_error_t *e)
{
    if (len < CDC_LEN_ERROR) { return false; }
    e->error_code         = p[0];
    e->offending_msg_type = p[1];
    e->offending_seq      = cdc_get_u16(&p[2]);
    e->detail             = cdc_get_u32(&p[4]);
    return true;
}

/* ---- HMI command / config (8 bytes each) ------------------------------- */
uint16_t cdc_enc_command(uint8_t *p, const cdc_command_t *c)
{
    memset(p, 0, CDC_LEN_COMMAND);
    p[0] = c->cmd;
    p[1] = c->arg0;
    cdc_put_u16(&p[2], c->arg1);
    cdc_put_u32(&p[4], c->arg2);
    return CDC_LEN_COMMAND;
}

bool cdc_dec_command(const uint8_t *p, uint16_t len, cdc_command_t *c)
{
    if (len < CDC_LEN_COMMAND) { return false; }
    c->cmd  = p[0];
    c->arg0 = p[1];
    c->arg1 = cdc_get_u16(&p[2]);
    c->arg2 = cdc_get_u32(&p[4]);
    return true;
}

uint16_t cdc_enc_config(uint8_t *p, const cdc_config_t *c)
{
    memset(p, 0, CDC_LEN_CONFIG);
    p[0] = c->key;
    cdc_put_u32(&p[4], c->value);
    return CDC_LEN_CONFIG;
}

bool cdc_dec_config(const uint8_t *p, uint16_t len, cdc_config_t *c)
{
    if (len < CDC_LEN_CONFIG) { return false; }
    c->key   = p[0];
    c->value = cdc_get_u32(&p[4]);
    return true;
}
