/**
 * @file    uart_transport.c
 * @brief   USART1 + DMA transport. See uart_transport.h for the ownership / ordering rules.
 *
 * RX accounting
 * -------------
 *   s_rx_total    running count of bytes the DMA has written (32 bit, wraps harmlessly)
 *   s_rx_last_pos ring index that corresponds to s_rx_total (= DMA write index at the last sync)
 *   s_rx_consumed running count of bytes the consumer has released
 *   unread        = s_rx_total - s_rx_consumed
 *   read index    = (s_rx_last_pos - unread) mod ring size
 * rx_sync() is the ONLY place that advances s_rx_total, always from the live NDTR register, always
 * inside a critical section. It is called from the HAL RX-event callback (HT, TC and IDLE alike), from
 * the error callback and from the consumer before it reads. A callback carrying an old position is
 * harmless because the live counter is what is used.
 */
#include "uart_transport.h"
#include "main.h"
#include "app_config.h"
#include <string.h>

#define RXN   CDC_UART_RX_BUF_SIZE
#define TXN   CDC_UART_TX_SLOTS

_Static_assert((RXN & (RXN - 1u)) == 0u, "CDC_UART_RX_BUF_SIZE must be a power of two");
_Static_assert(RXN <= 32768u, "ring size must fit the 16 bit DMA counter");
_Static_assert(CDC_UART_TX_SLOT_BYTES >= 256u, "a TX slot must hold a full frame");

/* DMA buffers: plain SRAM1 (every STM32F446 SRAM is reachable by DMA2; there is no CCM RAM on this
 * device and no data cache), 32-byte aligned. No dedicated linker section is required. */
static uint8_t s_rx_dma[RXN] __attribute__((aligned(32)));
static uint8_t s_tx_slot[TXN][CDC_UART_TX_SLOT_BYTES] __attribute__((aligned(32)));
static uint16_t s_tx_len[TXN];

static TaskHandle_t s_owner;
static uart_stats_t s_st;

/* RX state (guarded by the critical section) */
static uint32_t s_rx_total;
static uint16_t s_rx_last_pos;
static uint32_t s_rx_consumed;          /* written by the consumer only */
static volatile bool s_rx_active;       /* RX DMA running: rx_sync_locked() may trust NDTR */
static volatile bool s_rx_restart_req;
static volatile bool s_rx_overflow_flag;

/* TX state (guarded by the critical section) */
static uint8_t  s_tx_head;              /* oldest slot = the one in flight when s_tx_busy */
static uint8_t  s_tx_count;             /* queued + in flight */
static volatile bool s_tx_busy;
static volatile bool s_tx_recover_req;

/* ISR-safe critical section helpers (BASEPRI based: also masks the USART/DMA ISRs, priority >= 5) */
#define ISR_LOCK()    UBaseType_t _sv = taskENTER_CRITICAL_FROM_ISR()
#define ISR_UNLOCK()  taskEXIT_CRITICAL_FROM_ISR(_sv)

static void notify_isr(uint32_t bits)
{
    BaseType_t woken = pdFALSE;
    if (s_owner != NULL) {
        xTaskNotifyFromISR(s_owner, bits, eSetBits, &woken);
        portYIELD_FROM_ISR(woken);
    }
}

static void notify_task(uint32_t bits)
{
    if (s_owner != NULL) { (void)xTaskNotify(s_owner, bits, eSetBits); }
}

/* ---------------------------------------------------------------------------------------- */
/* RX position tracking                                                                      */
/* ---------------------------------------------------------------------------------------- */
/** Advance s_rx_total from the live DMA counter. Caller holds the critical section. */
static void rx_sync_locked(void)
{
    if (!s_rx_active || huart1.hdmarx == NULL) { return; }
    const uint16_t ndtr = (uint16_t)__HAL_DMA_GET_COUNTER(huart1.hdmarx);
    const uint16_t pos  = (uint16_t)((RXN - ndtr) & (RXN - 1u));     /* NDTR == RXN or 0 -> index 0 */
    const uint16_t delta = (uint16_t)((pos - s_rx_last_pos) & (RXN - 1u));
    s_rx_total += delta;
    s_rx_last_pos = pos;
}

void HAL_UARTEx_RxEventCallback(UART_HandleTypeDef *huart, uint16_t Size)
{
    (void)Size;                         /* deliberately unused: HT/TC/IDLE positions can be stale */
    if (huart->Instance != USART1) { return; }
    ISR_LOCK();
    rx_sync_locked();
    ISR_UNLOCK();
    notify_isr(UART_EVT_RX_DATA);
}

uint32_t uart_rx_available(void)
{
    uint32_t n;
    taskENTER_CRITICAL();
    rx_sync_locked();
    n = s_rx_total - s_rx_consumed;
    taskEXIT_CRITICAL();
    return n;
}

const uint8_t *uart_rx_peek(uint16_t *len)
{
    uint32_t unread;
    uint16_t idx, pos;

    taskENTER_CRITICAL();
    rx_sync_locked();
    unread = s_rx_total - s_rx_consumed;
    if (unread > RXN) {
        /* The consumer was too slow: the DMA has lapped it. Everything older than one ring is gone.
         * Keep the newest half ring (farthest from the DMA write pointer, therefore intact), tell the
         * parser to drop its partial frame. */
        s_st.rx_overflow++;
        s_rx_consumed = s_rx_total - (RXN / 2u);
        unread = RXN / 2u;
        s_rx_overflow_flag = true;
    }
    pos = s_rx_last_pos;
    taskEXIT_CRITICAL();

    if (unread == 0u) { *len = 0u; return NULL; }
    idx = (uint16_t)((pos - (uint16_t)unread) & (RXN - 1u));
    {
        uint16_t contiguous = (uint16_t)(RXN - idx);
        *len = (unread < contiguous) ? (uint16_t)unread : contiguous;
    }
    return &s_rx_dma[idx];
}

void uart_rx_consume(uint16_t n)
{
    s_rx_consumed += n;                 /* single consumer; only read by the same task */
}

bool uart_rx_take_overflow_flag(void)
{
    bool f;
    taskENTER_CRITICAL();
    f = s_rx_overflow_flag;
    s_rx_overflow_flag = false;
    taskEXIT_CRITICAL();
    return f;
}

/* ---------------------------------------------------------------------------------------- */
/* TX queue                                                                                  */
/* ---------------------------------------------------------------------------------------- */
/** Start the oldest queued buffer if the DMA is idle. Caller holds the critical section. */
static void tx_kick_locked(void)
{
    while (!s_tx_busy && s_tx_count > 0u) {
        const HAL_StatusTypeDef rc = HAL_UART_Transmit_DMA(&huart1, s_tx_slot[s_tx_head], s_tx_len[s_tx_head]);
        if (rc == HAL_OK) {
            s_tx_busy = true;
            return;
        }
        if (rc == HAL_BUSY) {
            /* HAL still thinks a transmission is running although we do not: state mismatch.
             * Do not drop data; let the task abort the stale transfer and retry. */
            s_tx_recover_req = true;
            return;
        }
        /* HAL_ERROR (bad arguments): this slot can never be sent - drop it. */
        s_st.tx_errors++;
        s_tx_head = (uint8_t)((s_tx_head + 1u) % TXN);
        s_tx_count--;
    }
}

bool uart_tx_enqueue(const uint8_t *data, uint16_t len)
{
    bool ok = false;
    if (data == NULL || len == 0u || len > CDC_UART_TX_SLOT_BYTES) { return false; }

    taskENTER_CRITICAL();
    if (s_tx_count < TXN) {
        /* Slot behind the last queued one. The in-flight slot is s_tx_head, which is never this one
         * because s_tx_count < TXN. */
        const uint8_t idx = (uint8_t)((s_tx_head + s_tx_count) % TXN);
        memcpy(s_tx_slot[idx], data, len);
        s_tx_len[idx] = len;
        s_tx_count++;
        ok = true;
        tx_kick_locked();
    } else {
        s_st.tx_queue_overflow++;
    }
    taskEXIT_CRITICAL();
    if (s_tx_recover_req) { notify_task(UART_EVT_ERROR); }
    return ok;
}

uint32_t uart_tx_pending(void)
{
    uint32_t n;
    taskENTER_CRITICAL();
    n = s_tx_count;
    taskEXIT_CRITICAL();
    return n;
}

uint32_t uart_tx_free_slots(void)
{
    return TXN - uart_tx_pending();
}

void HAL_UART_TxCpltCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance != USART1) { return; }
    ISR_LOCK();
    if (s_tx_busy) {
        s_tx_busy = false;
        s_st.tx_frames++;
        s_st.tx_bytes += s_tx_len[s_tx_head];
        s_tx_head = (uint8_t)((s_tx_head + 1u) % TXN);
        s_tx_count--;
    }
    tx_kick_locked();                   /* next queued frame starts from the completion handler */
    ISR_UNLOCK();
    notify_isr(UART_EVT_TX_DONE | (s_tx_recover_req ? UART_EVT_ERROR : 0u));
}

/* ---------------------------------------------------------------------------------------- */
/* Error handling                                                                            */
/* ---------------------------------------------------------------------------------------- */
/** HAL aborts the RX DMA on ANY USART error while DMAR is set (ORE/FE/NE/PE) and on DMA errors, then
 *  calls this. Count it, remember where the DMA stopped, and let the task restart the stream once the
 *  ring has been drained (the restart resets the DMA write index to 0). */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance != USART1) { return; }
    const uint32_t ec = huart->ErrorCode;

    ISR_LOCK();
    if (ec & HAL_UART_ERROR_ORE) { s_st.err_overrun++; }
    if (ec & HAL_UART_ERROR_FE)  { s_st.err_framing++; }
    if (ec & HAL_UART_ERROR_NE)  { s_st.err_noise++; }
    if (ec & HAL_UART_ERROR_PE)  { s_st.err_parity++; }
    if (ec & HAL_UART_ERROR_DMA) { s_st.err_dma++; }

    if (huart->RxState != HAL_UART_STATE_BUSY_RX) {         /* HAL ended the reception */
        rx_sync_locked();                                    /* bytes received up to the abort */
        s_rx_active = false;                                 /* NDTR is stale from now on */
        s_rx_restart_req = true;
    }
    if (s_tx_busy && huart->gState != HAL_UART_STATE_BUSY_TX) {   /* TX DMA was ended by the HAL */
        s_tx_busy = false;
        s_st.tx_errors++;
        s_tx_head = (uint8_t)((s_tx_head + 1u) % TXN);       /* drop the damaged buffer */
        s_tx_count--;
        tx_kick_locked();
    }
    huart->ErrorCode = HAL_UART_ERROR_NONE;
    ISR_UNLOCK();
    notify_isr(UART_EVT_ERROR | UART_EVT_RX_DATA);
}

/* ---------------------------------------------------------------------------------------- */
/* Init / service                                                                            */
/* ---------------------------------------------------------------------------------------- */
static bool program_baud(void)
{
    const uint32_t pclk = HAL_RCC_GetPCLK2Freq();
    const uint32_t baud = CDC_UART_BAUD;
    /* OVER8 = 0: BRR = USARTDIV * 16 = pclk / baud, rounded to nearest (the HAL macro truncates the
     * fraction to hundredths first, which can differ from the correctly rounded value (at 42 MHz / 921600 it was +1.27 % vs -0.93 %)). */
    const uint32_t brr = (pclk + baud / 2u) / baud;
    if (brr < 16u || brr > 0xFFFFu) { return false; }
    const uint32_t actual = pclk / brr;
    const int64_t err_ppm = ((int64_t)actual - (int64_t)baud) * 1000000 / (int64_t)baud;
    s_st.baud_actual = actual;
    s_st.baud_error_ppm = (int32_t)err_ppm;
    if (err_ppm > (int64_t)CDC_UART_MAX_BAUD_ERR_PPM || err_ppm < -(int64_t)CDC_UART_MAX_BAUD_ERR_PPM) {
        return false;
    }
    __HAL_UART_DISABLE(&huart1);
    huart1.Instance->BRR = brr;
    __HAL_UART_ENABLE(&huart1);
    return true;
}

static bool start_rx(void)
{
    huart1.ErrorCode = HAL_UART_ERROR_NONE;
    if (HAL_UARTEx_ReceiveToIdle_DMA(&huart1, s_rx_dma, RXN) != HAL_OK) { return false; }
    s_rx_active = true;                 /* the DMA write index is 0 (== s_rx_last_pos) */
    return true;
}

bool uart_transport_init(void)
{
    memset(&s_st, 0, sizeof(s_st));
    taskENTER_CRITICAL();
    s_rx_total = 0u; s_rx_last_pos = 0u; s_rx_consumed = 0u;
    s_tx_head = 0u; s_tx_count = 0u; s_tx_busy = false;
    s_rx_restart_req = false; s_rx_overflow_flag = false; s_tx_recover_req = false;
    s_rx_active = false;
    taskEXIT_CRITICAL();
    if (!program_baud()) { return false; }
    return start_rx();
}

void uart_transport_set_owner(TaskHandle_t t)
{
    s_owner = t;
}

void uart_transport_get_stats(uart_stats_t *out)
{
    taskENTER_CRITICAL();
    rx_sync_locked();
    s_st.rx_bytes = s_rx_total;
    *out = s_st;
    taskEXIT_CRITICAL();
}

/** Full USART + DMA re-initialisation (last resort when the HAL state machine is stuck). */
static void hw_reinit(void)
{
    (void)HAL_UART_DeInit(&huart1);
    taskENTER_CRITICAL();
    if (s_tx_busy) {                    /* the in-flight buffer is lost */
        s_tx_busy = false;
        s_tx_head = (uint8_t)((s_tx_head + 1u) % TXN);
        s_tx_count--;
        s_st.tx_errors++;
    }
    s_rx_active = false;
    s_rx_consumed = s_rx_total;         /* whatever was unread is gone */
    s_rx_last_pos = 0u;
    taskEXIT_CRITICAL();
    MX_USART1_UART_Init();
    (void)program_baud();
    s_st.reinits++;
    s_st.recoveries++;
}

void uart_transport_service(void)
{
    /* TX: the HAL still believed a transfer was running while we had none -> abort it and retry. */
    if (s_tx_recover_req) {
        s_tx_recover_req = false;
        (void)HAL_UART_AbortTransmit(&huart1);
        taskENTER_CRITICAL();
        s_st.recoveries++;
        tx_kick_locked();
        taskEXIT_CRITICAL();
    }

    /* RX: restart only when every byte received before the abort has been consumed, because the
     * restart moves the DMA write index back to 0 (ring index mapping must stay consistent). */
    if (s_rx_restart_req) {
        bool drained;
        taskENTER_CRITICAL();
        rx_sync_locked();
        drained = (s_rx_total == s_rx_consumed);
        if (drained) { s_rx_last_pos = 0u; }
        taskEXIT_CRITICAL();
        if (!drained) { return; }       /* caller consumes the remaining bytes, then calls us again */

        if (!start_rx()) {
            (void)HAL_UART_AbortReceive(&huart1);
            if (!start_rx()) {
                hw_reinit();
                (void)start_rx();
            }
        }
        s_rx_restart_req = false;
        s_st.rx_restarts++;
        s_st.recoveries++;
    }
}
