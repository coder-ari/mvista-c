/**
 * @file    stm32f4xx_it.c
 * @brief   Interrupt service routines. SVC/PendSV are provided by the FreeRTOS port
 *          (mapped by FreeRTOSConfig.h). UART/DMA ISRs only record DMA positions / counters and notify the comm task (see uart_transport.c).
 */
#include "main.h"
#include "stm32f4xx_it.h"
#include "FreeRTOS.h"
#include "task.h"

extern void xPortSysTickHandler(void);

void NMI_Handler(void)        { for (;;) { } }
void HardFault_Handler(void)  { for (;;) { } }
void MemManage_Handler(void)  { for (;;) { } }
void BusFault_Handler(void)   { for (;;) { } }
void UsageFault_Handler(void) { for (;;) { } }
void DebugMon_Handler(void)   { }

void SysTick_Handler(void)
{
    HAL_IncTick();
    if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) {
        xPortSysTickHandler();
    }
}

void DMA2_Stream2_IRQHandler(void)   { HAL_DMA_IRQHandler(&hdma_usart1_rx); }   /* USART1_RX (circular) */
void DMA2_Stream7_IRQHandler(void)   { HAL_DMA_IRQHandler(&hdma_usart1_tx); }   /* USART1_TX            */
void USART1_IRQHandler(void)         { HAL_UART_IRQHandler(&huart1); }          /* IDLE, TC, errors     */
