/**
 * Host (PC) simulation of the REAL App/Src/uart_transport.c, cdc_stream_parser.c, cdc_protocol.c and
 * cdc_comm.c against a model of USART1 + DMA2 (circular RX with HT/TC/IDLE events, normal-mode TX DMA,
 * abort-on-error behaviour of the HAL) and a stub of FreeRTOS notifications. cdc_comm_task runs in its own
 * thread in lock-step with the simulated interrupts, so the run is deterministic.
 *
 * NOT a hardware test: no real DMA timing, no true ISR pre-emption of the task, no electrical effects.
 * It proves the ring accounting, parser, queueing and protocol logic of the source that is compiled for
 * the MCU. Usage: ./cdc_uart_sim <scenario 1..10> [seed]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include "main.h"
#include "task.h"
#include "app_config.h"
#include "cdc_protocol.h"
#include "cdc_stream_parser.h"
#include "cdc_comm.h"
#include "uart_transport.h"
#include "vehicle_state.h"
#include "cdc_diag.h"

/* ---- globals required by the stubs / firmware ------------------------------------------------- */
int sim_crit_depth;
USART_TypeDef sim_usart1;
UART_HandleTypeDef huart1;
DMA_HandleTypeDef hdma_usart1_rx, hdma_usart1_tx;
uint32_t SystemCoreClock = 168000000u;
static DMA_Stream_TypeDef rxs, txs;
uint32_t HAL_RCC_GetPCLK2Freq(void) { return 84000000u; }

static int posted_cmds;
static cdc_command_t last_cmd;
void vs_get(cdc_vehicle_state_t *o) { memset(o, 0, sizeof *o); o->speed_dkmh = 123; o->rpm = 4500; o->sim_running = 1; }
bool vs_post_command(const cdc_command_t *c) { posted_cmds++; last_cmd = *c; return true; }
void diag_get_cached(uint32_t *h, uint16_t *s, uint16_t *f) { *h = 1000; *s = 100; *f = 0; }

/* ---- check helpers ---------------------------------------------------------------------------------- */
static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; printf("  FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- task / time / notification model (lock-step) ------------------------------------------------ */
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv_task = PTHREAD_COND_INITIALIZER, cv_sim = PTHREAD_COND_INITIALIZER;
static uint32_t pend_bits;
static int task_idle, task_wake, task_started;
static uint32_t sim_ticks;
static TaskHandle_t the_task = (TaskHandle_t)0x1;

TickType_t xTaskGetTickCount(void) { return sim_ticks; }
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return the_task; }
BaseType_t xTaskNotifyFromISR(TaskHandle_t t, uint32_t v, eNotifyAction a, BaseType_t *w) { (void)t; (void)a; if (w) *w = 0; pend_bits |= v; return 1; }
BaseType_t xTaskNotify(TaskHandle_t t, uint32_t v, eNotifyAction a) { return xTaskNotifyFromISR(t, v, a, NULL); }
BaseType_t xTaskNotifyWait(uint32_t en, uint32_t ex, uint32_t *v, TickType_t to)
{
    (void)en; (void)to;
    pthread_mutex_lock(&mu);
    task_idle = 1;
    pthread_cond_signal(&cv_sim);
    while (!task_wake) pthread_cond_wait(&cv_task, &mu);
    task_wake = 0; task_idle = 0;
    *v = pend_bits; pend_bits &= ~ex;
    pthread_mutex_unlock(&mu);
    return 1;
}
static void *task_main(void *a) { (void)a; cdc_comm_task(NULL); return NULL; }
/** Let the comm task run one loop iteration (and wait until it blocks again). */
static void run_task(void)
{
    if (!task_started) return;
    pthread_mutex_lock(&mu);
    task_wake = 1; task_idle = 0;
    pthread_cond_signal(&cv_task);
    while (!task_idle) pthread_cond_wait(&cv_sim, &mu);
    pthread_mutex_unlock(&mu);
}

/* ---- USART1 / DMA model --------------------------------------------------------------------------- */
static uint8_t *rx_buf; static uint32_t rx_n, rx_pos; static int rx_running;
static uint32_t rx_dropped_while_stopped;
static int ev_mode;                       /* 0 in order, 1 IDLE first then stale HT/TC, 2 duplicated */
static const uint8_t *tx_ptr; static uint16_t tx_len; static uint8_t tx_snap[512]; static int tx_active; static double tx_done_ms;
static uint32_t sim_baud = 921600u; static double now_ms;
static uint32_t tx_modified, tx_started;
static uint8_t *tx_out; static size_t tx_out_n, tx_out_cap;

HAL_StatusTypeDef HAL_UARTEx_ReceiveToIdle_DMA(UART_HandleTypeDef *h, uint8_t *p, uint16_t n)
{
    if (h->RxState != HAL_UART_STATE_READY) return HAL_BUSY;
    rx_buf = p; rx_n = n; rx_pos = 0; rxs.NDTR = n; h->RxState = HAL_UART_STATE_BUSY_RX; rx_running = 1;
    return HAL_OK;
}
HAL_StatusTypeDef HAL_UART_Transmit_DMA(UART_HandleTypeDef *h, const uint8_t *p, uint16_t n)
{
    if (h->gState != HAL_UART_STATE_READY) return HAL_BUSY;
    if (n > sizeof tx_snap) return HAL_ERROR;
    tx_ptr = p; tx_len = n; memcpy(tx_snap, p, n); h->gState = HAL_UART_STATE_BUSY_TX; tx_active = 1; tx_started++;
    tx_done_ms = now_ms + (double)n * 10.0 * 1000.0 / (double)sim_baud;
    return HAL_OK;
}
HAL_StatusTypeDef HAL_UART_AbortTransmit(UART_HandleTypeDef *h) { tx_active = 0; h->gState = HAL_UART_STATE_READY; return HAL_OK; }
HAL_StatusTypeDef HAL_UART_AbortReceive(UART_HandleTypeDef *h) { rx_running = 0; h->RxState = HAL_UART_STATE_READY; return HAL_OK; }
HAL_StatusTypeDef HAL_UART_DeInit(UART_HandleTypeDef *h) { rx_running = 0; tx_active = 0; h->RxState = h->gState = HAL_UART_STATE_READY; return HAL_OK; }
void MX_USART1_UART_Init(void) { }

static void tx_progress(void)
{
    if (tx_active && now_ms >= tx_done_ms) {
        if (memcmp(tx_ptr, tx_snap, tx_len) != 0) tx_modified++;      /* buffer changed while DMA owned it */
        if (tx_out_n + tx_len > tx_out_cap) { tx_out_cap = (tx_out_cap + tx_len) * 2; tx_out = realloc(tx_out, tx_out_cap); }
        memcpy(tx_out + tx_out_n, tx_ptr, tx_len); tx_out_n += tx_len;
        tx_active = 0; huart1.gState = HAL_UART_STATE_READY;
        HAL_UART_TxCpltCallback(&huart1);
    }
}

/** Bytes arrive on the wire: DMA writes them, then the HT/TC/IDLE interrupts are delivered (late, like a
 *  real ISR that was masked for a while) according to ev_mode. */
static void wire_rx(const uint8_t *d, size_t n)
{
    int ht = 0, tc = 0;
    if (!rx_running) { rx_dropped_while_stopped += (uint32_t)n; return; }
    for (size_t i = 0; i < n; i++) {
        rx_buf[rx_pos] = d[i];
        rx_pos = (rx_pos + 1u) % rx_n;
        rxs.NDTR = rx_n - rx_pos;
        if (rx_pos == rx_n / 2u) ht = 1;
        if (rx_pos == 0u) tc = 1;
    }
    {
        uint16_t idle_size = (uint16_t)(rx_pos == 0u ? rx_n : rx_pos);
        if (ev_mode == 0) {
            if (ht) HAL_UARTEx_RxEventCallback(&huart1, (uint16_t)(rx_n / 2u));
            if (tc) HAL_UARTEx_RxEventCallback(&huart1, (uint16_t)rx_n);
            HAL_UARTEx_RxEventCallback(&huart1, idle_size);
        } else if (ev_mode == 1) {
            HAL_UARTEx_RxEventCallback(&huart1, idle_size);                    /* IDLE first ... */
            if (tc) HAL_UARTEx_RxEventCallback(&huart1, (uint16_t)rx_n);       /* ... then stale TC / HT */
            if (ht) HAL_UARTEx_RxEventCallback(&huart1, (uint16_t)(rx_n / 2u));
        } else {
            HAL_UARTEx_RxEventCallback(&huart1, idle_size);
            HAL_UARTEx_RxEventCallback(&huart1, idle_size);
            if (ht) HAL_UARTEx_RxEventCallback(&huart1, (uint16_t)(rx_n / 2u));
            HAL_UARTEx_RxEventCallback(&huart1, (uint16_t)(rx_n / 2u));
        }
    }
}

/** USART error with DMAR set: the HAL aborts the RX DMA, ends the RX state, then calls the error callback. */
static void wire_error(uint32_t ec)
{
    if (huart1.RxState == HAL_UART_STATE_BUSY_RX) { rx_running = 0; huart1.RxState = HAL_UART_STATE_READY; }
    huart1.ErrorCode = ec;
    HAL_UART_ErrorCallback(&huart1);
}

/** Advance simulated time by one millisecond: TX DMA progress, comm task loop. */
static void step_ms(void)
{
    now_ms += 1.0; sim_ticks++;
    tx_progress();
    run_task();
}
static void steps(int n) { while (n-- > 0) step_ms(); }

static void sim_start(int with_task)
{
    memset(&huart1, 0, sizeof huart1);
    huart1.Instance = USART1; huart1.hdmarx = &hdma_usart1_rx; huart1.hdmatx = &hdma_usart1_tx;
    hdma_usart1_rx.Instance = &rxs; hdma_usart1_tx.Instance = &txs;
    huart1.gState = huart1.RxState = HAL_UART_STATE_READY;
    cdc_comm_init();
    if (!uart_transport_init()) { printf("uart_transport_init failed\n"); exit(2); }
    if (with_task) {
        pthread_t t;
        pthread_create(&t, NULL, task_main, NULL);
        pthread_mutex_lock(&mu); while (!task_idle) pthread_cond_wait(&cv_sim, &mu); pthread_mutex_unlock(&mu);
        task_started = 1;
    }
}

/* ---- capture of everything the firmware transmits ---------------------------------------------------- */
typedef struct { uint8_t type, status, orig_type; uint16_t seq, acked_seq, flags; uint32_t detail; } cap_t;
static cap_t caps[200000]; static size_t ncaps; static size_t cap_used;      /* bytes of tx_out already parsed */
static cdc_stream_parser_t cap_parser;
static uint32_t cap_seq_errors; static int cap_seq_valid; static uint16_t cap_last_seq;
static uint32_t cap_by_type[256];
static void cap_frame(void *ctx, const uint8_t f[CDC_FRAME_SIZE], const cdc_header_t *h)
{
    (void)ctx;
    if (cap_seq_valid && (uint16_t)(h->sequence - cap_last_seq) != 1u) cap_seq_errors++;
    cap_seq_valid = 1; cap_last_seq = h->sequence; cap_by_type[h->msg_type]++;
    if (ncaps < sizeof caps / sizeof caps[0]) {
        cap_t *c = &caps[ncaps++];
        c->type = h->msg_type; c->seq = h->sequence; c->flags = h->flags; c->status = 0; c->acked_seq = 0; c->detail = 0; c->orig_type = 0;
        if (h->msg_type == CDC_MSG_ACK) { cdc_ack_t a; cdc_dec_ack(&f[CDC_HEADER_SIZE], h->payload_len, &a); c->status = a.status; c->acked_seq = a.acked_seq; c->detail = a.detail; c->orig_type = a.acked_msg_type; }
        if (h->msg_type == CDC_MSG_ERROR) { cdc_error_t e; cdc_dec_error(&f[CDC_HEADER_SIZE], h->payload_len, &e); c->status = e.error_code; c->acked_seq = e.offending_seq; c->detail = e.detail; c->orig_type = e.offending_msg_type; }
    }
}
static void cap_update(void)
{
    if (tx_out_n > cap_used) { cdc_stream_feed(&cap_parser, tx_out + cap_used, tx_out_n - cap_used, cap_frame, NULL, NULL); cap_used = tx_out_n; }
}
static size_t cap_find(uint8_t type, size_t from) { for (size_t i = from; i < ncaps; i++) if (caps[i].type == type) return i; return (size_t)-1; }

/* ---- host frame helpers ---------------------------------------------------------------------------------- */
static uint16_t host_seq;
static size_t mk_frame(uint8_t *out, uint8_t type, uint16_t seq, const uint8_t *pl, uint16_t len)
{ cdc_frame_build(out, type, seq, 0, 0, pl, len); return CDC_FRAME_SIZE; }
static void mk_cmd(uint8_t *out, uint16_t seq, uint8_t cmd, uint8_t a0, uint16_t a1)
{ cdc_command_t c = { cmd, a0, a1, 0 }; uint8_t pl[8]; uint16_t l = cdc_enc_command(pl, &c); mk_frame(out, CDC_MSG_HMI_COMMAND, seq, pl, l); }
static void mk_heartbeat(uint8_t *out, uint16_t seq)
{ cdc_ack_t a = { CDC_MSG_VEHICLE_TELEMETRY, 0, 0, 0 }; uint8_t pl[8]; uint16_t l = cdc_enc_ack(pl, &a); mk_frame(out, CDC_MSG_ACK, seq, pl, l); }

/** Deliver bytes split into random chunk sizes in [1,maxc], running the interrupt model + task after each. */
static void deliver(const uint8_t *d, size_t n, size_t maxc)
{
    size_t i = 0;
    while (i < n) {
        size_t c = 1u + (size_t)rand() % maxc;
        if (c > n - i) c = n - i;
        wire_rx(d + i, c); i += c;
        run_task();
    }
}
static void settle(int ms) { steps(ms); cap_update(); }

/* ================================================================================================= */
static int sc_rx_byte_exact(void)
{
    static uint8_t sent[400000], got[400000]; size_t ns = 0, ng = 0;
    sim_start(0);
    for (int round = 0; round < 3; round++) {
        ev_mode = round;
        for (int k = 0; k < 400; k++) {
            uint8_t chunk[700]; size_t c = 1u + (size_t)rand() % 700u;
            for (size_t i = 0; i < c; i++) chunk[i] = (uint8_t)rand();
            if (ns + c > sizeof sent) break;
            memcpy(&sent[ns], chunk, c); ns += c;
            wire_rx(chunk, c);
            /* consumer reads a random amount, but never lets unread exceed half a ring */
            for (;;) {
                uint16_t len; const uint8_t *p = uart_rx_peek(&len);
                if (!p) break;
                if (uart_rx_available() < (CDC_UART_RX_BUF_SIZE / 2u) && (rand() & 1)) break;
                uint16_t take = (uint16_t)(1u + (uint16_t)rand() % len);
                memcpy(&got[ng], p, take); ng += take; uart_rx_consume(take);
            }
        }
    }
    for (;;) { uint16_t len; const uint8_t *p = uart_rx_peek(&len); if (!p) break; memcpy(&got[ng], p, len); ng += len; uart_rx_consume(len); }
    uart_stats_t st; uart_transport_get_stats(&st);
    CHECK(ng == ns, "received %zu of %zu bytes", ng, ns);
    CHECK(memcmp(sent, got, ns < ng ? ns : ng) == 0, "byte stream differs (duplicated or skipped bytes)");
    CHECK(st.rx_bytes == (uint32_t)ns, "rx_bytes %u != %zu", st.rx_bytes, ns);
    CHECK(st.rx_overflow == 0, "unexpected overflow %u", st.rx_overflow);
    printf("  bytes=%zu (wraps=%zu) rx_overflow=%u\n", ns, ns / CDC_UART_RX_BUF_SIZE, st.rx_overflow);
    return g_fail;
}
static int sc_rx_overflow(void)
{
    static uint8_t d[3000];
    sim_start(0);
    for (size_t i = 0; i < sizeof d; i++) d[i] = (uint8_t)(i * 7u + 3u);
    for (size_t i = 0; i < sizeof d; i += 500) wire_rx(d + i, 500);       /* consumer never ran */
    uint16_t len; const uint8_t *p = uart_rx_peek(&len);
    CHECK(p != NULL, "no data after overflow");
    CHECK(uart_rx_take_overflow_flag(), "overflow flag not raised");
    uart_stats_t st; uart_transport_get_stats(&st);
    CHECK(st.rx_overflow == 1, "rx_overflow=%u", st.rx_overflow);
    /* what is returned must be the newest bytes, contiguous with the end of the stream */
    size_t got = 0; uint8_t tmp[CDC_UART_RX_BUF_SIZE];
    for (;;) { p = uart_rx_peek(&len); if (!p) break; memcpy(tmp + got, p, len); got += len; uart_rx_consume(len); }
    CHECK(got == CDC_UART_RX_BUF_SIZE / 2u, "kept %zu bytes", got);
    CHECK(memcmp(tmp, d + sizeof d - got, got) == 0, "kept bytes are not the newest ones");
    /* and the stream keeps working afterwards */
    wire_rx(d, 100); p = uart_rx_peek(&len);
    CHECK(len == 100 && memcmp(p, d, 100) == 0, "stream broken after overflow recovery");
    return g_fail;
}
static int sc_tx_queue(void)
{
    uint8_t b[8][256]; int ok[8];
    sim_start(0);
    for (int i = 0; i < 8; i++) { memset(b[i], 0x10 + i, 256); }
    for (int i = 0; i < 6; i++) ok[i] = uart_tx_enqueue(b[i], 256);
    CHECK(ok[0] && ok[1] && ok[2] && ok[3], "first four must be accepted");
    CHECK(!ok[4] && !ok[5], "fifth/sixth must be refused");
    uart_stats_t st; uart_transport_get_stats(&st);
    CHECK(st.tx_queue_overflow == 2, "tx_queue_overflow=%u", st.tx_queue_overflow);
    CHECK(uart_tx_pending() == 4 && uart_tx_free_slots() == 0, "pending=%u", uart_tx_pending());
    for (int i = 0; i < 40; i++) { memset(b[7], 0xEE, 256); if (i == 3) (void)uart_tx_enqueue(b[7], 256); step_ms(); }
    CHECK(tx_out_n == 4 * 256 + 0 || tx_out_n == 5 * 256, "tx bytes %zu", tx_out_n);
    for (int i = 0; i < 4; i++) CHECK(tx_out[i * 256] == 0x10 + i && tx_out[i * 256 + 255] == 0x10 + i, "FIFO order broken at %d", i);
    CHECK(tx_modified == 0, "TX buffer was modified while the DMA owned it (%u times)", tx_modified);
    CHECK(uart_tx_pending() == 0, "queue not drained");
    uart_transport_get_stats(&st);
    CHECK(st.tx_frames == tx_started && st.tx_frames >= 4, "tx_frames=%u started=%u", st.tx_frames, tx_started);
    return g_fail;
}
static int sc_error_recovery(void)
{
    static uint8_t d[8000], got[8000]; size_t ng = 0, sent = 0, lost_expected = 0;
    sim_start(0);
    for (size_t i = 0; i < sizeof d; i++) d[i] = (uint8_t)(i ^ (i >> 8));
    for (int ph = 0; ph < 3; ph++) {
        for (int k = 0; k < 5; k++) { wire_rx(d + sent, 300); sent += 300; }
        wire_error(ph == 1 ? HAL_UART_ERROR_FE : (ph == 0 ? HAL_UART_ERROR_ORE : HAL_UART_ERROR_DMA));
        wire_rx(d + sent, 40); sent += 40; lost_expected += 40;            /* arrives while the DMA is stopped */
        /* consumer drains, then the service restarts the stream */
        for (;;) { uint16_t len; const uint8_t *p = uart_rx_peek(&len); if (!p) break; memcpy(got + ng, p, len); ng += len; uart_rx_consume(len); }
        uart_transport_service();
        CHECK(huart1.RxState == HAL_UART_STATE_BUSY_RX, "RX not restarted (phase %d)", ph);
    }
    for (int k = 0; k < 5; k++) { wire_rx(d + sent, 300); sent += 300; }
    for (;;) { uint16_t len; const uint8_t *p = uart_rx_peek(&len); if (!p) break; memcpy(got + ng, p, len); ng += len; uart_rx_consume(len); }
    uart_stats_t st; uart_transport_get_stats(&st);
    CHECK(ng + lost_expected == sent, "got %zu + lost %zu != sent %zu (dup/skip)", ng, lost_expected, sent);
    CHECK(st.rx_restarts == 3 && st.err_overrun == 1 && st.err_framing == 1 && st.err_dma == 1, "restarts=%u ore=%u fe=%u dma=%u", st.rx_restarts, st.err_overrun, st.err_framing, st.err_dma);
    /* every received byte must equal the sent byte at its position (lost bytes are the 40 after each error) */
    size_t si = 0, gi = 0; int bad = 0;
    for (int ph = 0; ph < 3; ph++) {
        for (size_t i = 0; i < 1500; i++) if (got[gi++] != d[si++]) bad++;
        si += 40;
    }
    for (size_t i = 0; i < 1500; i++) if (got[gi++] != d[si++]) bad++;
    CHECK(bad == 0, "%d wrong bytes after restart", bad);
    printf("  restarts=%u lost_while_stopped=%u\n", st.rx_restarts, rx_dropped_while_stopped);
    return g_fail;
}

#define START_COMM() do { sim_start(1); } while (0)
static void hb(void) { uint8_t f[256]; mk_heartbeat(f, host_seq++); deliver(f, 256, 256); }

static int sc_protocol_basic(void)
{
    uint8_t f[256];
    START_COMM();
    hb();
    steps(1000); cap_update();
    CHECK(cap_by_type[CDC_MSG_VEHICLE_TELEMETRY] >= 48 && cap_by_type[CDC_MSG_VEHICLE_TELEMETRY] <= 52, "telemetry frames in 1 s: %u (expect ~50)", cap_by_type[CDC_MSG_VEHICLE_TELEMETRY]);
    CHECK(cap_seq_errors == 0, "TX sequence gaps: %u", cap_seq_errors);
    mk_cmd(f, host_seq++, CDC_CMD_SET_SCENARIO, CDC_SCN_HIGHWAY, 0); deliver(f, 256, 13);
    settle(30);
    size_t a = cap_find(CDC_MSG_ACK, 0);
    CHECK(a != (size_t)-1 && caps[a].status == CDC_ST_OK && caps[a].acked_seq == (uint16_t)(host_seq - 1) && caps[a].detail == CDC_CMD_SET_SCENARIO, "ACK missing/wrong");
    CHECK(posted_cmds == 1 && last_cmd.cmd == CDC_CMD_SET_SCENARIO && last_cmd.arg0 == CDC_SCN_HIGHWAY, "command not executed exactly once (%d)", posted_cmds);
    cdc_comm_stats_t s; cdc_comm_get_stats(&s);
    CHECK(s.host_connected && s.rx_valid == 2 && s.crc_errors == 0 && s.seq_errors == 0, "stats rx_valid=%u crc=%u seq=%u", s.rx_valid, s.crc_errors, s.seq_errors);
    CHECK(tx_modified == 0, "TX buffer modified in flight");
    uart_stats_t u; uart_transport_get_stats(&u);
    printf("  telemetry=%u baud_actual=%u err=%d ppm\n", cap_by_type[CDC_MSG_VEHICLE_TELEMETRY], u.baud_actual, u.baud_error_ppm);
    return g_fail;
}

static int sc_protocol_malformed(void)
{
    uint8_t f[256], g[512], noise[300];
    cdc_comm_stats_t s;
    START_COMM();
    hb(); settle(5);

    /* 1 multiple consecutive frames in ONE chunk, then 1 byte at a time */
    uint8_t three[3 * 256];
    for (int i = 0; i < 3; i++) mk_cmd(&three[i * 256], host_seq++, CDC_CMD_START_SIMULATION, 0, 0);
    wire_rx(three, sizeof three); run_task(); settle(20);
    for (int i = 0; i < 3; i++) mk_cmd(&three[i * 256], host_seq++, CDC_CMD_STOP_SIMULATION, 0, 0);
    for (size_t i = 0; i < sizeof three; i++) { wire_rx(&three[i], 1); }
    run_task(); settle(20);
    cdc_comm_get_stats(&s);
    CHECK(s.rx_valid == 7 && posted_cmds == 6, "back-to-back: rx_valid=%u cmds=%d", s.rx_valid, posted_cmds);

    /* 2 random noise (containing magic bytes) between frames */
    for (int i = 0; i < 300; i++) noise[i] = (i % 17 == 0) ? 0x44 : (i % 17 == 1) ? 0x43 : (uint8_t)rand();
    wire_rx(noise, sizeof noise); run_task();
    mk_cmd(f, host_seq++, CDC_CMD_START_SIMULATION, 0, 0); deliver(f, 256, 40);
    wire_rx(noise, sizeof noise); run_task(); settle(20);
    cdc_comm_get_stats(&s);
    CHECK(s.rx_valid == 8 && posted_cmds == 7, "after noise: rx_valid=%u cmds=%d", s.rx_valid, posted_cmds);

    /* 3 partial frame followed by a complete frame (resync must find the second one) */
    mk_cmd(g, host_seq++, CDC_CMD_START_SIMULATION, 0, 0);          /* will be truncated at 100 bytes */
    mk_cmd(&g[256], host_seq++, CDC_CMD_STOP_SIMULATION, 0, 0);
    uint8_t part[100 + 256]; memcpy(part, g, 100); memcpy(&part[100], &g[256], 256);
    deliver(part, sizeof part, 50); settle(20);
    cdc_comm_get_stats(&s);
    CHECK(s.rx_valid == 9 && last_cmd.cmd == CDC_CMD_STOP_SIMULATION, "partial+complete: rx_valid=%u last=%d", s.rx_valid, last_cmd.cmd);

    /* 4 bad CRC -> ERROR(BAD_CRC) reply carrying the offending sequence, not executed */
    settle(60);                                          /* ERROR replies are rate limited (50 ms) */
    int before = posted_cmds; uint16_t badseq = host_seq; uint32_t crc0;
    cdc_comm_get_stats(&s); crc0 = s.crc_errors;       /* the partial+complete case above already cost one CRC-failed candidate */
    mk_cmd(f, host_seq++, CDC_CMD_START_SIMULATION, 0, 0); f[40] ^= 0x55; deliver(f, 256, 90); settle(60);
    cdc_comm_get_stats(&s); cap_update();
    size_t e = (size_t)-1; for (size_t i = 0; i < ncaps; i++) if (caps[i].type == CDC_MSG_ERROR && caps[i].acked_seq == badseq) e = i;
    CHECK(s.crc_errors == crc0 + 1 && posted_cmds == before, "bad crc: crc_errors=%u (was %u) executed=%d", s.crc_errors, crc0, posted_cmds - before);
    CHECK(e != (size_t)-1 && caps[e].status == CDC_ERR_BAD_CRC && caps[e].acked_seq == badseq, "ERROR frame missing/wrong (%zu)", e);

    /* 5 invalid magic / version / length: counted or skipped, never executed, stream stays alive */
    mk_cmd(f, host_seq++, CDC_CMD_START_SIMULATION, 0, 0); f[0] = 0x45; deliver(f, 256, 256);        /* bad magic = noise */
    mk_cmd(f, host_seq++, CDC_CMD_START_SIMULATION, 0, 0); f[2] = 0x02; deliver(f, 256, 256);        /* bad version      */
    mk_cmd(f, host_seq++, CDC_CMD_START_SIMULATION, 0, 0); f[6] = 0xFF; f[7] = 0x00; deliver(f, 256, 256); /* len 255 > 236 */
    settle(60);
    cdc_comm_get_stats(&s);
    CHECK(posted_cmds == before && s.invalid_frames >= 2, "invalid frames: executed=%d invalid=%u", posted_cmds - before, s.invalid_frames);
    host_seq = (uint16_t)(host_seq);                                  /* host sequence had gaps: counted */

    /* 6 duplicate sequence: counted, executed once */
    uint16_t dup = host_seq++;
    mk_cmd(f, dup, CDC_CMD_START_SIMULATION, 0, 0); before = posted_cmds; uint32_t se = s.seq_errors;
    deliver(f, 256, 256); settle(10); deliver(f, 256, 256); settle(20);
    cdc_comm_get_stats(&s);
    CHECK(posted_cmds == before + 1, "duplicate executed %d times", posted_cmds - before);
    CHECK(s.seq_errors >= se + 1, "duplicate not counted (%u -> %u)", se, s.seq_errors);

    /* 7 missing sequence: counted, still executed */
    se = s.seq_errors; host_seq += 5; before = posted_cmds;
    mk_cmd(f, host_seq++, CDC_CMD_STOP_SIMULATION, 0, 0); deliver(f, 256, 256); settle(20);
    cdc_comm_get_stats(&s);
    CHECK(posted_cmds == before + 1 && s.seq_errors == se + 1, "missing seq: executed=%d seq_errors %u->%u", posted_cmds - before, se, s.seq_errors);

    cap_update();
    CHECK(cap_seq_errors == 0, "firmware TX sequence gaps: %u", cap_seq_errors);
    CHECK(tx_modified == 0, "TX buffer modified in flight");
    printf("  rx_valid=%u crc=%u invalid=%u seq_err=%u resyncs=%u noise_bytes=%u\n", s.rx_valid, s.crc_errors, s.invalid_frames, s.seq_errors, s.resyncs, s.noise_bytes);
    return g_fail;
}

static int sc_config_fullstate(void)
{
    uint8_t f[256]; cdc_config_t c = { CDC_CFG_TELEMETRY_PERIOD_MS, 10 }; uint8_t pl[8];
    START_COMM(); hb(); settle(30);
    uint16_t l = cdc_enc_config(pl, &c); mk_frame(f, CDC_MSG_CONFIG_UPDATE, host_seq++, pl, l); deliver(f, 256, 256); settle(30);
    uint32_t t0 = cap_by_type[CDC_MSG_VEHICLE_TELEMETRY]; steps(1000); cap_update();
    uint32_t n = cap_by_type[CDC_MSG_VEHICLE_TELEMETRY] - t0;
    CHECK(n >= 96 && n <= 104, "telemetry at 10 ms period: %u frames/s (expect ~100)", n);
    c.value = 5; l = cdc_enc_config(pl, &c); mk_frame(f, CDC_MSG_CONFIG_UPDATE, host_seq++, pl, l); deliver(f, 256, 256); settle(30);
    size_t k = (size_t)-1; for (size_t i = 0; i < ncaps; i++) if (caps[i].type == CDC_MSG_ACK && caps[i].detail == 0 && caps[i].status == CDC_ERR_BAD_PARAM) k = i;
    CHECK(k != (size_t)-1, "out-of-range period must be NACKed with BAD_PARAM");
    mk_frame(f, CDC_MSG_REQUEST_FULL_STATE, host_seq++, NULL, 0); size_t before = ncaps; deliver(f, 256, 256); settle(60);
    int fs = 0; for (size_t i = before; i < ncaps; i++) if (caps[i].flags & CDC_FLAG_FULL_STATE) fs++;
    CHECK(fs == 3, "full-state answer frames: %d (expect 3)", fs);
    CHECK(cap_by_type[CDC_MSG_DIAGNOSTIC_STATUS] >= 1 && cap_by_type[CDC_MSG_TELLTALE_STATUS] >= 1, "telltale/diag frames missing");
    cdc_comm_request_extra(CDC_MSG_TELLTALE_STATUS); settle(30);
    CHECK(cap_seq_errors == 0, "TX sequence gaps: %u", cap_seq_errors);
    return g_fail;
}

static int sc_tx_saturation(void)
{
    sim_baud = 115200u; uint32_t maxpend = 0;
    START_COMM(); hb();
    for (int i = 0; i < 2000; i++) { step_ms(); uint32_t p = uart_tx_pending(); if (p > maxpend) maxpend = p; }
    cap_update();
    cdc_comm_stats_t s; cdc_comm_get_stats(&s);
    uint32_t tel = cap_by_type[CDC_MSG_VEHICLE_TELEMETRY];
    CHECK(s.tx_skipped > 0, "telemetry must be skipped when 115200 baud cannot carry 50 Hz");
    CHECK(maxpend <= 2, "queue depth grew to %u (stale telemetry queued)", maxpend);
    CHECK(s.tx_queue_overflow == 0, "queue overflow %u", s.tx_queue_overflow);
    CHECK(cap_seq_errors == 0 && tx_modified == 0, "seq gaps %u, modified %u", cap_seq_errors, tx_modified);
    printf("  telemetry delivered=%u in 2 s (link limit %.1f/s), skipped=%u, max pending=%u\n", tel, 115200.0 / 2560.0, s.tx_skipped, maxpend);
    return g_fail;
}

static int sc_stress(void)
{
    static uint8_t f[256]; uint32_t sent = 0, corrupted = 0;
    int N = 20000; const char *e = getenv("CDC_STRESS_FRAMES"); if (e) N = atoi(e);
    ev_mode = 1; START_COMM(); hb(); sent = 1;
    for (int i = 0; i < N; i++) {
        mk_cmd(f, host_seq++, CDC_CMD_SET_INDICATOR_MODE, (uint8_t)(i & 1), 0); sent++;
        if (rand() % 500 == 0) { f[16 + rand() % 200] ^= (uint8_t)(1u << (rand() % 8)); corrupted++; }   /* flip a payload bit */
        deliver(f, 256, 1 + (size_t)(rand() % 97));
        if ((i & 7) == 0) steps(3);
    }
    settle(100);
    cdc_comm_stats_t s; cdc_comm_get_stats(&s); uart_stats_t u; uart_transport_get_stats(&u);
    CHECK(s.rx_valid + s.crc_errors == sent, "valid %u + crc %u != sent %u", s.rx_valid, s.crc_errors, sent);
    CHECK(s.crc_errors == corrupted, "crc_errors %u != injected %u", s.crc_errors, corrupted);
    CHECK(s.rx_valid == sent - corrupted, "rx_valid %u", s.rx_valid);
    CHECK(u.rx_overflow == 0 && u.tx_queue_overflow == 0 && tx_modified == 0, "overflow rx=%u tx=%u modified=%u", u.rx_overflow, u.tx_queue_overflow, tx_modified);
    CHECK(cap_seq_errors == 0, "firmware TX sequence gaps %u", cap_seq_errors);
    printf("  host frames=%u valid=%u crc_err=%u (injected %u) acks=%u telemetry=%u tx_skipped=%u\n", sent, s.rx_valid, s.crc_errors, corrupted, cap_by_type[CDC_MSG_ACK], cap_by_type[CDC_MSG_VEHICLE_TELEMETRY], s.tx_skipped);
    return g_fail;
}

static int sc_error_midframe(void)
{
    uint8_t f[256]; cdc_comm_stats_t s;
    START_COMM(); hb(); settle(20);
    mk_cmd(f, host_seq++, CDC_CMD_START_SIMULATION, 0, 0);
    deliver(f, 120, 60);                                   /* first half of a frame ... */
    wire_error(HAL_UART_ERROR_FE);                          /* ... framing error aborts the DMA ... */
    run_task();                                             /* the task drains and restarts the RX DMA */
    wire_rx(f + 120, 136); run_task();                      /* rest of the frame (arrives after restart) */
    settle(20);
    cdc_comm_get_stats(&s);
    CHECK(huart1.RxState == HAL_UART_STATE_BUSY_RX, "RX DMA not running after error");
    CHECK(s.recoveries >= 1 && s.uart_errors == 1, "recoveries=%u uart_errors=%u", s.recoveries, s.uart_errors);
    int before = posted_cmds;
    for (int i = 0; i < 5; i++) { mk_cmd(f, host_seq++, CDC_CMD_STOP_SIMULATION, 0, 0); deliver(f, 256, 100); settle(5); }
    cdc_comm_get_stats(&s);
    CHECK(posted_cmds == before + 5, "commands after recovery: %d of 5 executed", posted_cmds - before);
    /* TX error: DMA error while a frame is in flight must not stall the queue */
    steps(40); uint32_t t0 = cap_by_type[CDC_MSG_VEHICLE_TELEMETRY]; cap_update(); t0 = cap_by_type[CDC_MSG_VEHICLE_TELEMETRY];
    for (int i = 0; i < 60 && !tx_active; i++) step_ms();
    if (tx_active) { huart1.gState = HAL_UART_STATE_READY; tx_active = 0; huart1.ErrorCode = HAL_UART_ERROR_DMA; HAL_UART_ErrorCallback(&huart1); }
    steps(200); cap_update();
    CHECK(cap_by_type[CDC_MSG_VEHICLE_TELEMETRY] > t0 + 5, "telemetry stalled after a TX DMA error");
    uart_stats_t u; uart_transport_get_stats(&u);
    CHECK(u.tx_errors >= 1 && u.err_dma >= 1, "tx_errors=%u err_dma=%u", u.tx_errors, u.err_dma);
    return g_fail;
}

typedef struct { const char *name; int (*fn)(void); } sc_t;
static const sc_t SC[] = {
    { "RX ring byte-exactness (random chunks, HT/TC/IDLE reordered/duplicated, wraparound)", sc_rx_byte_exact },
    { "RX ring overflow detection and recovery", sc_rx_overflow },
    { "TX queue: FIFO, one DMA at a time, overflow counter, buffer never modified in flight", sc_tx_queue },
    { "UART/DMA error recovery (ORE, FE, DMA error) with ring re-synchronisation", sc_error_recovery },
    { "Protocol: 50 Hz telemetry, command -> ACK, stats", sc_protocol_basic },
    { "Protocol: partial/noise/bad magic,version,length,CRC/duplicate/missing sequence/back-to-back", sc_protocol_malformed },
    { "Protocol: CONFIG_UPDATE period, full-state request, extra frames", sc_config_fullstate },
    { "TX saturation at 115200 baud (telemetry skipped, queue bounded)", sc_tx_saturation },
    { "Stress: many frames, random chunking, injected bit errors, reordered events", sc_stress },
    { "Error in the middle of a frame + TX DMA error, comm task recovers", sc_error_midframe },
};

int main(int argc, char **argv)
{
    int n = argc > 1 ? atoi(argv[1]) : 0;
    unsigned seed = argc > 2 ? (unsigned)atoi(argv[2]) : 12345u;
    if (n < 1 || n > (int)(sizeof SC / sizeof SC[0])) { fprintf(stderr, "usage: %s <1..%zu> [seed]\n", argv[0], sizeof SC / sizeof SC[0]); return 2; }
    srand(seed);
    cdc_stream_init(&cap_parser);
    printf("[%d] %s (seed %u)\n", n, SC[n - 1].name, seed);
    int rc = SC[n - 1].fn();
    printf("RESULT: %s\n", rc == 0 ? "PASS" : "FAIL");
    return rc == 0 ? 0 : 1;
}
