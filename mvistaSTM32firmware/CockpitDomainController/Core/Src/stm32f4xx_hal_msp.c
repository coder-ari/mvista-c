/**
 * @file    stm32f4xx_hal_msp.c
 * @brief   HAL MSP: ADC1 pins (PA0 battery, PA1 fuel, analog), USART1 pins (PA9 TX, PA10 RX, AF7) and DMA2 streams (USART1_RX: S2/CH4 circular, USART1_TX: S7/CH4 normal).
 */
#include "main.h"
#include "app_config.h"

void HAL_MspInit(void)
{
    __HAL_RCC_SYSCFG_CLK_ENABLE();
    __HAL_RCC_PWR_CLK_ENABLE();
}

/* ADC1: clock + PA0 / PA1 analog inputs (no pull). No DMA, no interrupt: nothing shared with USART1/DMA2. */
void HAL_ADC_MspInit(ADC_HandleTypeDef *adcHandle)
{
    GPIO_InitTypeDef g = {0};
    if (adcHandle->Instance != ADC1) { return; }

    __HAL_RCC_ADC1_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    g.Pin  = ADC_BATTERY_Pin | ADC_FUEL_Pin;
    g.Mode = GPIO_MODE_ANALOG;
    g.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(ADC_GPIO_Port, &g);
}

void HAL_ADC_MspDeInit(ADC_HandleTypeDef *adcHandle)
{
    if (adcHandle->Instance != ADC1) { return; }
    __HAL_RCC_ADC_FORCE_RESET();
    __HAL_RCC_ADC_RELEASE_RESET();
    __HAL_RCC_ADC1_CLK_DISABLE();
    HAL_GPIO_DeInit(ADC_GPIO_Port, ADC_BATTERY_Pin | ADC_FUEL_Pin);
}

void HAL_UART_MspInit(UART_HandleTypeDef *uartHandle)
{
    GPIO_InitTypeDef g = {0};
    if (uartHandle->Instance != USART1) { return; }

    __HAL_RCC_USART1_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_DMA2_CLK_ENABLE();

    /* PA9 = USART1_TX, PA10 = USART1_RX (AF7). RX has a pull-up so an unconnected / powered-down
     * Raspberry Pi reads as idle-high (no framing-error storm). */
    g.Pin = USART1_TX_Pin;
    g.Mode = GPIO_MODE_AF_PP;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
    g.Alternate = GPIO_AF7_USART1;
    HAL_GPIO_Init(USART1_GPIO_Port, &g);
    g.Pin = USART1_RX_Pin;
    g.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(USART1_GPIO_Port, &g);

    /* DMA2 Stream2 Channel4 : USART1_RX, peripheral->memory, CIRCULAR, byte, MINC on, PINC off */
    hdma_usart1_rx.Instance                 = DMA2_Stream2;
    hdma_usart1_rx.Init.Channel             = DMA_CHANNEL_4;
    hdma_usart1_rx.Init.Direction           = DMA_PERIPH_TO_MEMORY;
    hdma_usart1_rx.Init.PeriphInc           = DMA_PINC_DISABLE;
    hdma_usart1_rx.Init.MemInc              = DMA_MINC_ENABLE;
    hdma_usart1_rx.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
    hdma_usart1_rx.Init.MemDataAlignment    = DMA_MDATAALIGN_BYTE;
    hdma_usart1_rx.Init.Mode                = DMA_CIRCULAR;
    hdma_usart1_rx.Init.Priority            = DMA_PRIORITY_HIGH;
    hdma_usart1_rx.Init.FIFOMode            = DMA_FIFOMODE_DISABLE;
    if (HAL_DMA_Init(&hdma_usart1_rx) != HAL_OK) { Error_Handler(); }
    __HAL_LINKDMA(uartHandle, hdmarx, hdma_usart1_rx);

    /* DMA2 Stream7 Channel4 : USART1_TX, memory->peripheral, NORMAL, byte, MINC on, PINC off */
    hdma_usart1_tx.Instance                 = DMA2_Stream7;
    hdma_usart1_tx.Init.Channel             = DMA_CHANNEL_4;
    hdma_usart1_tx.Init.Direction           = DMA_MEMORY_TO_PERIPH;
    hdma_usart1_tx.Init.PeriphInc           = DMA_PINC_DISABLE;
    hdma_usart1_tx.Init.MemInc              = DMA_MINC_ENABLE;
    hdma_usart1_tx.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
    hdma_usart1_tx.Init.MemDataAlignment    = DMA_MDATAALIGN_BYTE;
    hdma_usart1_tx.Init.Mode                = DMA_NORMAL;
    hdma_usart1_tx.Init.Priority            = DMA_PRIORITY_HIGH;
    hdma_usart1_tx.Init.FIFOMode            = DMA_FIFOMODE_DISABLE;
    if (HAL_DMA_Init(&hdma_usart1_tx) != HAL_OK) { Error_Handler(); }
    __HAL_LINKDMA(uartHandle, hdmatx, hdma_usart1_tx);

    /* Same NVIC priority as the DMA streams (>= configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY). */
    HAL_NVIC_SetPriority(USART1_IRQn, CDC_UART_NVIC_PRIO, 0);
    HAL_NVIC_EnableIRQ(USART1_IRQn);
}

void HAL_UART_MspDeInit(UART_HandleTypeDef *uartHandle)
{
    if (uartHandle->Instance != USART1) { return; }
    HAL_NVIC_DisableIRQ(USART1_IRQn);
    __HAL_RCC_USART1_CLK_DISABLE();
    HAL_GPIO_DeInit(USART1_GPIO_Port, USART1_TX_Pin | USART1_RX_Pin);
    HAL_DMA_DeInit(uartHandle->hdmarx);
    HAL_DMA_DeInit(uartHandle->hdmatx);
}
