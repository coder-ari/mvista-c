/**
 * @file    uart_transport.h
 * @brief   USART1 transport: circular RX DMA ring + normal-mode TX DMA frame queue.
 *
 * Replaces the SPI1 transport. Knows nothing about the CDC protocol (frames are opaque bytes).
 *
 * RX  : HAL_UARTEx_ReceiveToIdle_DMA() over a circular ring. HT / TC / IDLE events all land in
 *       HAL_UARTEx_RxEventCallback(), which ignores the callback's "Size" argument and re-reads the live
 *       DMA counter; a 32-bit running byte total is advanced by the (modulo ring size) position delta.
 *       Stale, duplicated or out-of-order events therefore add 0 bytes - bytes are never counted twice
 *       or skipped as long as an event is serviced at least once per half ring.
 *       The consumer (one task) reads zero-copy with uart_rx_peek()/uart_rx_consume().
 * TX  : fixed pool of CDC_UART_TX_SLOTS slots (FIFO). Exactly one HAL_UART_Transmit_DMA() is active; its
 *       completion interrupt frees the slot and starts the next one. A slot is never written while the
 *       DMA owns it (the writer only ever fills the slot behind the in-flight one).
 * ISRs only update counters/positions and notify the owner task.
 */
#ifndef UART_TRANSPORT_H
#define UART_TRANSPORT_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "FreeRTOS.h"
#include "task.h"

/* Notification bits sent to the owner task */
#define UART_EVT_RX_DATA   (1u << 8)
#define UART_EVT_TX_DONE   (1u << 9)
#define UART_EVT_ERROR     (1u << 10)

typedef struct {
    uint32_t rx_bytes;            /* bytes received by DMA (running total)                      */
    uint32_t rx_overflow;         /* consumer fell behind by more than the ring size            */
    uint32_t rx_restarts;         /* RX DMA re-started after an abort                           */
    uint32_t tx_frames;           /* buffers completely shifted out                             */
    uint32_t tx_bytes;
    uint32_t tx_queue_overflow;   /* enqueue refused because every slot was in use              */
    uint32_t tx_errors;           /* TX aborted / could not be started                          */
    uint32_t err_overrun;         /* USART ORE                                                  */
    uint32_t err_framing;         /* USART FE                                                   */
    uint32_t err_noise;           /* USART NE                                                   */
    uint32_t err_parity;          /* USART PE (parity is off; should stay 0)                    */
    uint32_t err_dma;             /* DMA transfer error                                         */
    uint32_t recoveries;          /* rx_restarts + tx recoveries + full re-inits                */
    uint32_t reinits;             /* full USART/DMA re-initialisations                          */
    uint32_t baud_actual;         /* baud rate produced by the programmed BRR                   */
    int32_t  baud_error_ppm;      /* (actual - target) / target * 1e6                           */
} uart_stats_t;

/** Program BRR (correctly rounded) and start circular RX DMA. Call after MX_USART1_UART_Init(). */
bool uart_transport_init(void);
/** Task that receives UART_EVT_* notifications (call once from the owner task before using the API). */
void uart_transport_set_owner(TaskHandle_t t);
/** Owner-task housekeeping: restarts a dead RX DMA once the ring has been drained, recovers TX. */
void uart_transport_service(void);
void uart_transport_get_stats(uart_stats_t *out);

/* ---- RX (single consumer task) ------------------------------------------------------------------- */
/** Contiguous unread bytes (may be less than available when the ring wraps; call again after consume). */
const uint8_t *uart_rx_peek(uint16_t *len);
void uart_rx_consume(uint16_t n);
/** True once after an RX ring overflow happened (the parser must drop its partial frame). */
bool uart_rx_take_overflow_flag(void);
/** Number of unread bytes. */
uint32_t uart_rx_available(void);

/* ---- TX (any task) ---------------------------------------------------------------------------------- */
/** Queue one buffer (<= CDC_UART_TX_SLOT_BYTES). Copies it. false = queue full (counted). */
bool uart_tx_enqueue(const uint8_t *data, uint16_t len);
/** Frames queued + in flight. */
uint32_t uart_tx_pending(void);
uint32_t uart_tx_free_slots(void);

#endif /* UART_TRANSPORT_H */
