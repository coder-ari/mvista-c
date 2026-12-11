/**
 * @file    cdc_comm.c
 * @brief   USART1 + DMA communication task and protocol handling (replaces the SPI1 slave transport).
 *
 * The logical protocol (256-byte frames, header, CRC32, message types, ACK/ERROR semantics, sequence
 * numbers, host-presence flags) is IDENTICAL to the SPI version; only the transport changed.
 *
 * Responsibilities, in one task (never blocks on the UART):
 *   RX  : drain the DMA ring (uart_transport) -> cdc_stream_parser (frame boundaries, CRC32) ->
 *         process_rx() (commands, config, full-state requests, host ACK/heartbeat).
 *   TX  : build complete frames and hand them to the uart_transport TX queue. The queue is drained by
 *         the DMA transfer-complete interrupt, never by this task.
 *         - responses (ACK / ERROR), full-state answers and extra TELLTALE/DIAGNOSTIC frames go out as
 *           soon as a queue slot is free (back-pressure: they stay queued here until then);
 *         - VEHICLE_TELEMETRY is generated at the telemetry period (default 20 ms = 50 Hz) at the moment
 *           it is sent, so it is never stale; if the TX queue is backed up the tick is skipped and
 *           counted (tx_skipped) instead of queueing old data.
 *   There is no polling by the host: the STM32 transmits on its own. The host sends a periodic heartbeat
 *   (ACK frame) so host presence / sequence tracking keep working exactly as before.
 *
 * Interrupts only update transport counters / positions and notify this task.
 */
#include "cdc_comm.h"
#include "main.h"
#include "app_config.h"
#include "cdc_protocol.h"
#include "cdc_stream_parser.h"
#include "uart_transport.h"
#include "vehicle_state.h"
#include "cdc_diag.h"
#include "FreeRTOS.h"
#include "task.h"
#include <string.h>

#define EVT_EXTRA      (1u << 4)
#define TEL_MAX_PENDING 2u         /* periodic telemetry is only queued if <2 frames are pending */

static uint8_t s_scratch[CDC_FRAME_SIZE] __attribute__((aligned(4)));

static TaskHandle_t s_task;
static cdc_comm_stats_t s_stats;
static cdc_stream_parser_t s_parser;

/* ---- state shared with other tasks (flags only) -------------------------------- */
static volatile bool s_want_telltale;
static volatile bool s_want_diag;

/* ---- task-private state -------------------------------------------------------- */
typedef struct {
    uint8_t  type;
    uint8_t  status;
    uint8_t  orig_type;
    uint16_t orig_seq;
    uint32_t detail;
} resp_t;

typedef struct {
    uint8_t  type;
    uint16_t flags;
    resp_t   resp;
} sel_t;

#define RESP_DEPTH 6u
static resp_t  s_resp[RESP_DEPTH];
static uint8_t s_resp_head, s_resp_cnt;

#define FS_TELEMETRY 0x01u
#define FS_TELLTALE  0x02u
#define FS_DIAG      0x04u
static uint8_t  s_fs_pending;

static uint16_t s_next_seq;            /* sequence of the next frame to be built                  */
static uint32_t s_tel_period_ms = TELEMETRY_PERIOD_MS;
static uint32_t s_next_tel_ms;
static uint32_t s_last_err_reply_ms;
static bool     s_err_reply_valid;
static bool     s_host_seen;           /* a valid host frame has been received since reset */
static bool     s_host_seq_valid;
static uint16_t s_last_host_seq;

static inline uint32_t now_ms(void) { return (uint32_t)xTaskGetTickCount(); }

/* ------------------------------------------------------------------------------ */
/* Public API                                                                      */
/* ------------------------------------------------------------------------------ */
void cdc_comm_init(void)
{
    memset(&s_stats, 0, sizeof(s_stats));
    cdc_stream_init(&s_parser);
}

void cdc_comm_get_stats(cdc_comm_stats_t *out)
{
    uart_stats_t u;
    uart_transport_get_stats(&u);
    taskENTER_CRITICAL();
    *out = s_stats;
    taskEXIT_CRITICAL();
    out->resyncs = s_parser.stats.discarded;
    out->noise_bytes = s_parser.stats.noise_bytes;
    out->frames_tx = u.tx_frames;
    out->dma_errors = u.err_dma;
    out->uart_errors = u.err_overrun + u.err_framing + u.err_noise + u.err_parity;
    out->rx_overflow = u.rx_overflow;
    out->tx_queue_overflow = u.tx_queue_overflow + s_stats.resp_dropped;
    out->recoveries = u.recoveries;
}

void cdc_comm_request_extra(uint8_t msg_type)
{
    if (msg_type == CDC_MSG_TELLTALE_STATUS)        { s_want_telltale = true; }
    else if (msg_type == CDC_MSG_DIAGNOSTIC_STATUS) { s_want_diag = true; }
    else { return; }
    if (s_task != NULL) { (void)xTaskNotify(s_task, EVT_EXTRA, eSetBits); }
}

/* ------------------------------------------------------------------------------ */
/* Frame construction                                                              */
/* ------------------------------------------------------------------------------ */
static void push_resp(uint8_t type, uint8_t status, uint8_t orig_type, uint16_t orig_seq, uint32_t detail)
{
    if (s_resp_cnt >= RESP_DEPTH) { s_stats.resp_dropped++; return; }
    uint8_t idx = (uint8_t)((s_resp_head + s_resp_cnt) % RESP_DEPTH);
    s_resp[idx].type = type;
    s_resp[idx].status = status;
    s_resp[idx].orig_type = orig_type;
    s_resp[idx].orig_seq = orig_seq;
    s_resp[idx].detail = detail;
    s_resp_cnt++;
}

static void build_frame(const sel_t *sel, uint16_t seq)
{
    cdc_vehicle_state_t vs;
    uint8_t pl[CDC_PAYLOAD_MAX];
    uint16_t len = 0;
    uint16_t flags = sel->flags;

    vs_get(&vs);
    if (!s_host_seen)            { flags |= CDC_FLAG_BOOT; }
    if (s_stats.host_connected)  { flags |= CDC_FLAG_HOST_OK; }
    if (vs.sim_running)          { flags |= CDC_FLAG_SIM_RUNNING; }

    memset(pl, 0, sizeof(pl));
    switch (sel->type) {
    case CDC_MSG_VEHICLE_TELEMETRY: {
        cdc_telemetry_t t;
        t.speed_dkmh = vs.speed_dkmh;   t.rpm = vs.rpm;
        t.fuel_pm = vs.fuel_pm;         t.coolant_dc = vs.coolant_dc;
        t.coolant_level = vs.coolant_level; t.gear = vs.gear;
        t.ignition = vs.ignition;       t.sim_running = vs.sim_running;
        t.telltale_bitmap = vs.telltale_bitmap; t.warning_bitmap = vs.warning_bitmap;
        t.battery_mv = vs.battery_mv;   t.scenario = vs.scenario;
        t.sim_time_ms = vs.sim_time_ms;
        len = cdc_enc_telemetry(pl, &t);
        break; }
    case CDC_MSG_TELLTALE_STATUS: {
        cdc_telltale_status_t t;
        t.telltale_bitmap = vs.telltale_bitmap; t.warning_bitmap = vs.warning_bitmap;
        t.change_count = vs.telltale_changes;   t.blink_phase = vs.blink_phase;
        len = cdc_enc_telltale(pl, &t);
        break; }
    case CDC_MSG_DIAGNOSTIC_STATUS: {
        cdc_diag_status_t d;
        cdc_comm_stats_t st;
        cdc_comm_get_stats(&st);
        memset(&d, 0, sizeof(d));
        d.uptime_ms = now_ms();
        d.frames_tx = st.frames_tx;       d.rx_valid = st.rx_valid;
        d.crc_errors = st.crc_errors;     d.invalid_frames = st.invalid_frames;
        d.seq_errors = st.seq_errors;
        /* The DIAGNOSTIC_STATUS wire layout is unchanged; its SPI-era fields now carry UART data:
         *   dma_errors     = DMA errors + RX ring overruns + TX queue overflows
         *   incomplete_txn = frame candidates abandoned by the stream parser (resyncs)
         *   spi_errors     = USART ORE/FE/NE/PE errors                                          */
        d.dma_errors = st.dma_errors + st.rx_overflow + st.tx_queue_overflow;
        d.incomplete_txn = st.resyncs;    d.spi_errors = st.uart_errors;
        d.host_timeouts = st.host_timeouts;
        {
            uint16_t extra_flags = 0;
            diag_get_cached(&d.free_heap, &d.min_stack_words, &extra_flags);
            d.diag_flags = (uint16_t)(extra_flags | (st.host_connected ? 0x0001u : 0u));
        }
        len = cdc_enc_diag(pl, &d);
        break; }
    case CDC_MSG_ACK: {
        cdc_ack_t a;
        a.acked_msg_type = sel->resp.orig_type; a.status = sel->resp.status;
        a.acked_seq = sel->resp.orig_seq;       a.detail = sel->resp.detail;
        len = cdc_enc_ack(pl, &a);
        break; }
    case CDC_MSG_ERROR:
    default: {
        cdc_error_t e;
        e.error_code = sel->resp.status;        e.offending_msg_type = sel->resp.orig_type;
        e.offending_seq = sel->resp.orig_seq;   e.detail = sel->resp.detail;
        len = cdc_enc_error(pl, &e);
        break; }
    }
    (void)cdc_frame_build(s_scratch, sel->type, seq, flags, now_ms(), pl, len);
}

/** Pick the next queued (non-periodic) frame: responses > full-state > extra telltale/diag.
 *  Returns false if nothing is pending. */
static bool select_pending(sel_t *sel)
{
    memset(sel, 0, sizeof(*sel));
    if (s_resp_cnt != 0u) {
        sel->resp = s_resp[s_resp_head];
        sel->type = sel->resp.type;
        sel->flags = CDC_FLAG_RESPONSE;
        s_resp_head = (uint8_t)((s_resp_head + 1u) % RESP_DEPTH);
        s_resp_cnt--;
        return true;
    }
    if ((s_fs_pending & FS_TELEMETRY) != 0u) {
        s_fs_pending &= (uint8_t)~FS_TELEMETRY;
        sel->type = CDC_MSG_VEHICLE_TELEMETRY; sel->flags = CDC_FLAG_RESPONSE | CDC_FLAG_FULL_STATE;
        return true;
    }
    if ((s_fs_pending & FS_TELLTALE) != 0u) {
        s_fs_pending &= (uint8_t)~FS_TELLTALE;
        sel->type = CDC_MSG_TELLTALE_STATUS; sel->flags = CDC_FLAG_RESPONSE | CDC_FLAG_FULL_STATE;
        return true;
    }
    if ((s_fs_pending & FS_DIAG) != 0u) {
        s_fs_pending &= (uint8_t)~FS_DIAG;
        sel->type = CDC_MSG_DIAGNOSTIC_STATUS; sel->flags = CDC_FLAG_RESPONSE | CDC_FLAG_FULL_STATE;
        return true;
    }
    {
        bool tt, dg;
        taskENTER_CRITICAL();
        tt = s_want_telltale; dg = s_want_diag;
        if (tt) { s_want_telltale = false; } else if (dg) { s_want_diag = false; }
        taskEXIT_CRITICAL();
        if (tt || dg) {
            sel->type = tt ? CDC_MSG_TELLTALE_STATUS : CDC_MSG_DIAGNOSTIC_STATUS;
            return true;
        }
    }
    return false;
}

/** Build one frame and queue it for DMA transmission. The caller has checked that a slot is free. */
static void send_selected(const sel_t *sel)
{
    build_frame(sel, s_next_seq);
    if (uart_tx_enqueue(s_scratch, CDC_FRAME_SIZE)) {
        s_next_seq++;                          /* sequence advances only for frames that were queued */
    }
}

static void tx_service(uint32_t now)
{
    sel_t sel;

    /* Protocol traffic first; each frame needs a free slot (single producer => enqueue cannot fail). */
    while (uart_tx_free_slots() > 0u && select_pending(&sel)) {
        send_selected(&sel);
    }

    /* Periodic telemetry (the STM32 transmits by itself - no host polling). */
    if ((int32_t)(now - s_next_tel_ms) >= 0) {
        if (uart_tx_pending() < TEL_MAX_PENDING) {
            memset(&sel, 0, sizeof(sel));
            sel.type = CDC_MSG_VEHICLE_TELEMETRY;
            send_selected(&sel);
        } else {
            s_stats.tx_skipped++;
        }
        s_next_tel_ms += s_tel_period_ms;
        if ((int32_t)(now - s_next_tel_ms) >= 0) { s_next_tel_ms = now + s_tel_period_ms; }   /* no burst catch-up */
    }
}

/* ------------------------------------------------------------------------------ */
/* RX frame processing (task context)                                              */
/* ------------------------------------------------------------------------------ */
static uint8_t validate_and_post_command(const cdc_header_t *h, const uint8_t *pl, uint8_t *cmd_id)
{
    cdc_command_t c;
    if (!cdc_dec_command(pl, h->payload_len, &c)) { return CDC_ERR_BAD_LENGTH; }
    *cmd_id = c.cmd;
    switch (c.cmd) {
    case CDC_CMD_START_SIMULATION:
    case CDC_CMD_STOP_SIMULATION:    break;
    case CDC_CMD_SET_SCENARIO:       if (c.arg0 >= CDC_SCN_COUNT) { return CDC_ERR_BAD_PARAM; } break;
    case CDC_CMD_SET_SPEED_TARGET:   if (c.arg1 > 220u)           { return CDC_ERR_BAD_PARAM; } break;
    case CDC_CMD_SET_INDICATOR_MODE: if (c.arg0 > 3u)             { return CDC_ERR_BAD_PARAM; } break;
    case CDC_CMD_SET_HAZARD_MODE:    if (c.arg0 > 2u)             { return CDC_ERR_BAD_PARAM; } break;
    default:                         return CDC_ERR_BAD_PARAM;
    }
    return vs_post_command(&c) ? CDC_ST_OK : CDC_ERR_BUSY;
}


/** A complete, CRC-valid frame from the stream parser. */
static void process_rx(const cdc_header_t *h, const uint8_t *pl)
{
    uint32_t now = now_ms();

    s_stats.rx_valid++;
    s_stats.last_host_rx_ms = now;
    s_stats.host_connected = true;
    s_host_seen = true;

    if (s_host_seq_valid) {
        uint16_t delta = (uint16_t)(h->sequence - s_last_host_seq);
        if (delta == 0u) {                       /* duplicate: counted, not executed */
            s_stats.seq_errors++;
            return;
        }
        if (delta != 1u) { s_stats.seq_errors++; }   /* gap or host restart: resync */
    }
    s_last_host_seq = h->sequence;
    s_host_seq_valid = true;

    switch (h->msg_type) {
    case CDC_MSG_ACK:
        break;                                    /* host heartbeat frame */
    case CDC_MSG_HMI_COMMAND: {
        uint8_t cmd_id = 0;
        uint8_t status = validate_and_post_command(h, pl, &cmd_id);
        if (status != CDC_ST_OK) { s_stats.cmd_rejected++; }
        push_resp(CDC_MSG_ACK, status, h->msg_type, h->sequence, cmd_id);
        break; }
    case CDC_MSG_CONFIG_UPDATE: {
        cdc_config_t c;
        uint8_t status = CDC_ST_OK;
        if (!cdc_dec_config(pl, h->payload_len, &c)) { status = CDC_ERR_BAD_LENGTH; }
        else if (c.key == CDC_CFG_TELEMETRY_PERIOD_MS && c.value >= 10u && c.value <= 1000u) {
            s_tel_period_ms = c.value;
            s_next_tel_ms = now + c.value;
        } else { status = CDC_ERR_BAD_PARAM; }
        if (status != CDC_ST_OK) { s_stats.cmd_rejected++; }
        push_resp(CDC_MSG_ACK, status, h->msg_type, h->sequence, (status == CDC_ST_OK) ? c.key : 0u);
        break; }
    case CDC_MSG_REQUEST_FULL_STATE:
        push_resp(CDC_MSG_ACK, CDC_ST_OK, h->msg_type, h->sequence, 0u);
        s_fs_pending = FS_TELEMETRY | FS_TELLTALE | FS_DIAG;
        break;
    default:
        s_stats.invalid_frames++;
        push_resp(CDC_MSG_ERROR, CDC_ERR_UNKNOWN_MSG, h->msg_type, h->sequence, 0u);
        break;
    }
}

static void on_frame(void *ctx, const uint8_t frame[CDC_FRAME_SIZE], const cdc_header_t *h)
{
    (void)ctx;
    process_rx(h, &frame[CDC_HEADER_SIZE]);
}

/** A frame candidate was rejected. Report it to the host (rate limited) when its sequence number is
 *  known, so the host can retry the command that was corrupted on the wire. */
static void on_reject(void *ctx, const cdc_reject_info_t *ri)
{
    uint8_t code;
    uint32_t now = now_ms();
    (void)ctx;
    switch (ri->status) {
    case CDC_E_VERSION: s_stats.invalid_frames++; code = CDC_ERR_BAD_VERSION; break;
    case CDC_E_LENGTH:  s_stats.invalid_frames++; code = CDC_ERR_BAD_LENGTH;  break;
    default:            s_stats.crc_errors++;     code = CDC_ERR_BAD_CRC;     break;
    }
    if (!ri->have_seq) { return; }
    if (s_err_reply_valid && (now - s_last_err_reply_ms) < ERROR_REPLY_MIN_GAP_MS) { return; }
    s_err_reply_valid = true;
    s_last_err_reply_ms = now;
    push_resp(CDC_MSG_ERROR, code, ri->have_msg_type ? ri->msg_type : 0u, ri->sequence, (uint32_t)ri->status);
}

#if CDC_UART_BRINGUP_TEXT
/* Stage-1 bring-up helper: raw ASCII "HELLO STM32\n" -> "HELLO PI\n" (no CDC frame involved). */
static void text_feed(const uint8_t *d, uint16_t n)
{
    static const char pat[] = "HELLO STM32\n";
    static const char rsp[] = "HELLO PI\n";
    static uint8_t m;
    for (uint16_t i = 0; i < n; i++) {
        if (d[i] == (uint8_t)pat[m]) { m++; }
        else { m = (d[i] == (uint8_t)pat[0]) ? 1u : 0u; }
        if (m == sizeof(pat) - 1u) {
            m = 0u;
            (void)uart_tx_enqueue((const uint8_t *)rsp, sizeof(rsp) - 1u);
        }
    }
}
#endif

static void rx_service(void)
{
    for (;;) {
        uint16_t len = 0u;
        const uint8_t *p = uart_rx_peek(&len);
        if (uart_rx_take_overflow_flag()) { cdc_stream_reset(&s_parser); }
        if (p == NULL || len == 0u) { break; }
#if CDC_UART_BRINGUP_TEXT
        text_feed(p, len);
#endif
        cdc_stream_feed(&s_parser, p, len, on_frame, on_reject, NULL);
        uart_rx_consume(len);
    }
}

static void service_host_timeout(uint32_t now)
{
    if (s_stats.host_connected && (now - s_stats.last_host_rx_ms) > HOST_TIMEOUT_MS) {
        s_stats.host_connected = false;
        s_stats.host_timeouts++;
    }
}

/* ------------------------------------------------------------------------------ */
/* Task                                                                            */
/* ------------------------------------------------------------------------------ */
void cdc_comm_task(void *arg)
{
    (void)arg;
    s_task = xTaskGetCurrentTaskHandle();
    uart_transport_set_owner(s_task);
    s_next_tel_ms = now_ms() + s_tel_period_ms;

    for (;;) {
        uint32_t bits = 0;
        uint32_t now = now_ms();
        int32_t  wait;

        rx_service();                              /* drain + parse everything that has arrived        */
        uart_transport_service();                  /* restart a dead RX DMA once the ring is drained   */
        now = now_ms();
        service_host_timeout(now);
        tx_service(now);

        wait = (int32_t)(s_next_tel_ms - now_ms());
        if (wait < 1) { wait = 1; }
        if (wait > (int32_t)COMM_POLL_MS) { wait = (int32_t)COMM_POLL_MS; }
        (void)xTaskNotifyWait(0u, 0xFFFFFFFFu, &bits, pdMS_TO_TICKS((uint32_t)wait));
    }
}
