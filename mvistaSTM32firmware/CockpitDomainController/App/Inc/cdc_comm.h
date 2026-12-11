/**
 * @file    cdc_comm.h
 * @brief   USART1 + DMA communication task (full duplex, 256-byte CDC frames in a byte stream).
 */
#ifndef CDC_COMM_H
#define CDC_COMM_H

#include <stdint.h>
#include <stdbool.h>

typedef struct {
    /* protocol level (cdc_comm task) */
    uint32_t rx_valid;           /* valid frames received from host                       */
    uint32_t crc_errors;         /* complete candidates whose CRC32 failed                */
    uint32_t invalid_frames;     /* bad version / length / unknown message                */
    uint32_t seq_errors;
    uint32_t resyncs;            /* frame candidates abandoned by the stream parser       */
    uint32_t noise_bytes;        /* bytes skipped while hunting for a frame start         */
    uint32_t host_timeouts;
    uint32_t cmd_rejected;
    uint32_t tx_skipped;         /* periodic telemetry skipped because the TX queue was backed up */
    uint32_t resp_dropped;       /* response queue overflow (counted in tx_queue_overflow too)    */
    uint32_t last_host_rx_ms;
    bool     host_connected;
    /* transport level (uart_transport, merged by cdc_comm_get_stats) */
    uint32_t frames_tx;          /* frames completely transmitted                         */
    uint32_t dma_errors;         /* DMA transfer errors                                   */
    uint32_t uart_errors;        /* ORE + FE + NE + PE                                    */
    uint32_t rx_overflow;        /* RX ring overruns (consumer too slow)                  */
    uint32_t tx_queue_overflow;
    uint32_t recoveries;         /* RX restarts, TX aborts, full re-inits                 */
} cdc_comm_stats_t;

void cdc_comm_init(void);                         /* before scheduler */
void cdc_comm_task(void *arg);
void cdc_comm_get_stats(cdc_comm_stats_t *out);
/** Ask the comm task to send an additional frame (TELLTALE_STATUS or DIAGNOSTIC_STATUS). Task context only. */
void cdc_comm_request_extra(uint8_t msg_type);

#endif /* CDC_COMM_H */
