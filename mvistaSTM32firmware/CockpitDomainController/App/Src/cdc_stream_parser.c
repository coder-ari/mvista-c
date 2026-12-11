/**
 * @file    cdc_stream_parser.c
 * @brief   See cdc_stream_parser.h. Pure C, no dynamic memory, O(1) per byte except on a rejected
 *          candidate (bounded by CDC_FRAME_SIZE).
 */
#include "cdc_stream_parser.h"
#include <string.h>

#define MAGIC_B0 ((uint8_t)(CDC_MAGIC & 0xFFu))        /* 0x44 (little endian on the wire) */
#define MAGIC_B1 ((uint8_t)(CDC_MAGIC >> 8))           /* 0x43 */

void cdc_stream_init(cdc_stream_parser_t *p)
{
    memset(p, 0, sizeof(*p));
}

void cdc_stream_reset(cdc_stream_parser_t *p)
{
    if (p->fill != 0u) { p->stats.discarded++; }
    p->fill = 0u;
}

/** Is the received prefix p->buf[0..fill) still a possible frame start? Sets *why on a header
 *  failure that is worth reporting (version / length) and leaves it CDC_OK for plain noise. */
static bool prefix_ok(const cdc_stream_parser_t *p, cdc_parse_status_t *why)
{
    const uint16_t n = p->fill;
    *why = CDC_OK;
    if (n >= 1u && p->buf[0] != MAGIC_B0) { return false; }
    if (n >= 2u && p->buf[1] != MAGIC_B1) { return false; }
    if (n >= 3u && p->buf[2] != CDC_VERSION) { *why = CDC_E_VERSION; return false; }
    if (n >= 8u && cdc_get_u16(&p->buf[6]) > CDC_PAYLOAD_MAX) { *why = CDC_E_LENGTH; return false; }
    return true;
}

static void fill_reject_info(const cdc_stream_parser_t *p, cdc_parse_status_t st, cdc_reject_info_t *ri)
{
    ri->status = st;
    ri->have_msg_type = (p->fill >= 4u);
    ri->msg_type = ri->have_msg_type ? p->buf[3] : 0u;
    ri->have_seq = (p->fill >= 6u);
    ri->sequence = ri->have_seq ? cdc_get_u16(&p->buf[4]) : 0u;
}

/** Drop the first byte of the candidate and keep everything from the next possible frame start. */
static void drop_and_resync(cdc_stream_parser_t *p)
{
    uint16_t i = 1u;
    while (i < p->fill && p->buf[i] != MAGIC_B0) { i++; }
    p->stats.noise_bytes += i;
    if (i < p->fill) {
        memmove(p->buf, &p->buf[i], (size_t)(p->fill - i));
    }
    p->fill = (uint16_t)(p->fill - i);
}

void cdc_stream_feed(cdc_stream_parser_t *p, const uint8_t *data, size_t len,
                     cdc_frame_cb_t on_frame, cdc_reject_cb_t on_reject, void *ctx)
{
    for (size_t k = 0; k < len; k++) {
        const uint8_t b = data[k];

        if (p->fill == 0u) {                        /* hunting: skip until a magic first byte */
            if (b != MAGIC_B0) { p->stats.noise_bytes++; continue; }
        }
        p->buf[p->fill++] = b;

        /* Re-validate; on failure slide forward until the remaining prefix is plausible again. */
        for (;;) {
            cdc_parse_status_t why;
            if (prefix_ok(p, &why)) { break; }
            if (why != CDC_OK) {
                if (why == CDC_E_VERSION) { p->stats.bad_version++; } else { p->stats.bad_length++; }
                p->stats.discarded++;
                if (on_reject != NULL) {
                    cdc_reject_info_t ri;
                    fill_reject_info(p, why, &ri);
                    on_reject(ctx, &ri);
                }
            }
            drop_and_resync(p);
            if (p->fill == 0u) { break; }
        }

        if (p->fill == CDC_FRAME_SIZE) {
            cdc_header_t h;
            const cdc_parse_status_t st = cdc_frame_parse(p->buf, &h);   /* existing CRC32 + checks */
            if (st == CDC_OK) {
                p->stats.frames_ok++;
                p->fill = 0u;                        /* consumed in full before the callback may re-enter */
                if (on_frame != NULL) { on_frame(ctx, p->buf, &h); }
            } else {
                p->stats.crc_errors++;
                p->stats.discarded++;
                if (on_reject != NULL) {
                    cdc_reject_info_t ri;
                    fill_reject_info(p, CDC_E_CRC, &ri);
                    on_reject(ctx, &ri);
                }
                /* The candidate is NOT thrown away as a block: a genuine frame may start inside it. */
                for (;;) {
                    cdc_parse_status_t why;
                    drop_and_resync(p);
                    if (p->fill == 0u || prefix_ok(p, &why)) { break; }
                }
            }
        }
    }
}
