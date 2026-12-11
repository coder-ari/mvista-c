#pragma once   /* host-simulation stand-in for Core/Inc/main.h + the HAL UART/DMA subset used by uart_transport.c */
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
typedef enum { HAL_OK = 0, HAL_ERROR = 1, HAL_BUSY = 2, HAL_TIMEOUT = 3 } HAL_StatusTypeDef;
typedef enum { HAL_UART_STATE_READY = 0x20, HAL_UART_STATE_BUSY_TX = 0x21, HAL_UART_STATE_BUSY_RX = 0x22 } HAL_UART_StateTypeDef;
#define HAL_UART_ERROR_NONE 0u
#define HAL_UART_ERROR_PE   1u
#define HAL_UART_ERROR_NE   2u
#define HAL_UART_ERROR_FE   4u
#define HAL_UART_ERROR_ORE  8u
#define HAL_UART_ERROR_DMA  16u
typedef struct { volatile uint32_t NDTR; } DMA_Stream_TypeDef;
typedef struct { DMA_Stream_TypeDef *Instance; } DMA_HandleTypeDef;
typedef struct { volatile uint32_t BRR; } USART_TypeDef;
typedef struct {
    USART_TypeDef *Instance;
    DMA_HandleTypeDef *hdmarx, *hdmatx;
    volatile HAL_UART_StateTypeDef gState, RxState;
    volatile uint32_t ErrorCode;
} UART_HandleTypeDef;
extern USART_TypeDef sim_usart1;
#define USART1 (&sim_usart1)
extern UART_HandleTypeDef huart1;
extern DMA_HandleTypeDef hdma_usart1_rx, hdma_usart1_tx;
#define __HAL_DMA_GET_COUNTER(h) ((h)->Instance->NDTR)
#define __HAL_UART_DISABLE(h) do { (void)(h); } while (0)
#define __HAL_UART_ENABLE(h)  do { (void)(h); } while (0)
uint32_t HAL_RCC_GetPCLK2Freq(void);
HAL_StatusTypeDef HAL_UARTEx_ReceiveToIdle_DMA(UART_HandleTypeDef *h, uint8_t *p, uint16_t n);
HAL_StatusTypeDef HAL_UART_Transmit_DMA(UART_HandleTypeDef *h, const uint8_t *p, uint16_t n);
HAL_StatusTypeDef HAL_UART_AbortTransmit(UART_HandleTypeDef *h);
HAL_StatusTypeDef HAL_UART_AbortReceive(UART_HandleTypeDef *h);
HAL_StatusTypeDef HAL_UART_DeInit(UART_HandleTypeDef *h);
void MX_USART1_UART_Init(void);
void HAL_UARTEx_RxEventCallback(UART_HandleTypeDef *h, uint16_t size);
void HAL_UART_TxCpltCallback(UART_HandleTypeDef *h);
void HAL_UART_ErrorCallback(UART_HandleTypeDef *h);
