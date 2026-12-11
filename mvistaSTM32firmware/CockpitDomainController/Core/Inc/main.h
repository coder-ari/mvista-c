/**
 * @file    main.h
 * @brief   Board level definitions - Cockpit Domain Controller (STM32F446RE)
 */
#ifndef MAIN_H
#define MAIN_H

#ifdef __cplusplus
extern "C" {
#endif

#include "stm32f4xx_hal.h"

/* ---- USART1 (full duplex, 3.3 V TTL): PA9 = TX (AF7), PA10 = RX (AF7) -------------------------------
 * NUCLEO-F446RE: PA9/PA10 are NOT connected to the ST-LINK VCP (that one is USART2 on PA2/PA3), so no solder
 * bridge change is needed. PA9/PA10 are on Arduino D8 / D2 and the morpho connector (verify in UM1724).
 * USART1 sits on APB2 (84 MHz) and its DMA is DMA2 (USART1_RX: S2/CH4, USART1_TX: S7/CH4).           */
#define USART1_TX_Pin          GPIO_PIN_9
#define USART1_RX_Pin          GPIO_PIN_10
#define USART1_GPIO_Port       GPIOA

/* ---- Heartbeat LED (kept on PB7 so the pin map of the existing board wiring is unchanged) ------ */
#define HEARTBEAT_Pin          GPIO_PIN_7     /* PB7, connect an external LED       */
#define HEARTBEAT_GPIO_Port    GPIOB

/* ---- Onboard ADC (ADC1, software triggered, polling, no DMA): battery on PA0 (IN0, Arduino A0), fuel on PA1 (IN1, Arduino A1).
 * Analog inputs must stay within 0..3.3 V. Wiper of a 10 k potentiometer (outer legs 3V3 / GND), common ground.   */
#define ADC_BATTERY_Pin        GPIO_PIN_0
#define ADC_FUEL_Pin           GPIO_PIN_1
#define ADC_GPIO_Port          GPIOA

extern ADC_HandleTypeDef hadc1;
extern UART_HandleTypeDef huart1;
extern DMA_HandleTypeDef hdma_usart1_rx;     /* DMA2 Stream2 Channel4, peripheral->memory, circular */
extern DMA_HandleTypeDef hdma_usart1_tx;     /* DMA2 Stream7 Channel4, memory->peripheral, normal   */

void MX_USART1_UART_Init(void);
HAL_StatusTypeDef MX_ADC1_Init(void);   /* returns HAL status: an ADC failure is not fatal for the UART link */
void Error_Handler(void);

#ifdef __cplusplus
}
#endif
#endif /* MAIN_H */
