/**
 * @file    main.c
 * @brief   Cockpit Domain Controller - STM32F446RE entry point.
 *          Clock tree (HSI -> PLL 168 MHz), GPIO, DMA, USART1 (+DMA) and FreeRTOS task creation.
 */
#include "main.h"
#include "FreeRTOS.h"
#include "task.h"
#include "app_config.h"
#include "cdc_comm.h"
#include "uart_transport.h"
#include "cdc_diag.h"
#include "vehicle_state.h"
#include "vehicle_adc.h"

ADC_HandleTypeDef  hadc1;
UART_HandleTypeDef huart1;
DMA_HandleTypeDef hdma_usart1_rx;
DMA_HandleTypeDef hdma_usart1_tx;

_Static_assert(CDC_UART_NVIC_PRIO >= configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY,
               "UART/DMA ISRs call FreeRTOS FromISR APIs: priority number must be >= configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY");

static void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_DMA_Init(void);

int main(void)
{
    TaskHandle_t h;

    HAL_Init();
    SystemClock_Config();
    MX_GPIO_Init();
    MX_DMA_Init();                      /* DMA clock + NVIC before the USART MSP links the streams */
    MX_USART1_UART_Init();

    vs_init();
    /* ADC1 is initialised before the scheduler starts. A failure is NOT fatal (Error_Handler would also kill the UART
     * link): the ADC task publishes the documented fail-safe values and retries the initialisation. */
    vehicle_adc_init(MX_ADC1_Init() == HAL_OK);
    cdc_comm_init();
    if (!uart_transport_init()) { Error_Handler(); }   /* BRR + circular RX DMA (ISRs tolerate no owner yet) */

    if (xTaskCreate(cdc_comm_task,       "uart_comm",  STACK_UART_COMM,     NULL, PRIO_UART_COMM,     &h) != pdPASS) { Error_Handler(); }
    diag_register_task(h);
    if (xTaskCreate(vehicle_sim_task,    "veh_sim",    STACK_VEHICLE_SIM,   NULL, PRIO_VEHICLE_SIM,   &h) != pdPASS) { Error_Handler(); }
    diag_register_task(h);
    if (xTaskCreate(vehicle_state_task,  "veh_state",  STACK_VEHICLE_STATE, NULL, PRIO_VEHICLE_STATE, &h) != pdPASS) { Error_Handler(); }
    diag_register_task(h);
    if (xTaskCreate(vehicle_adc_task,    "veh_adc",    STACK_VEHICLE_ADC,   NULL, PRIO_VEHICLE_ADC,   &h) != pdPASS) { Error_Handler(); }
    diag_register_task(h);
    if (xTaskCreate(telltale_task,       "telltale",   STACK_TELLTALE,      NULL, PRIO_TELLTALE,      &h) != pdPASS) { Error_Handler(); }
    diag_register_task(h);
    if (xTaskCreate(diagnostics_task,    "diag",       STACK_DIAGNOSTICS,   NULL, PRIO_DIAGNOSTICS,   &h) != pdPASS) { Error_Handler(); }
    diag_register_task(h);
    if (xTaskCreate(heartbeat_task,      "heartbeat",  STACK_HEARTBEAT,     NULL, PRIO_HEARTBEAT,     &h) != pdPASS) { Error_Handler(); }
    diag_register_task(h);

    vTaskStartScheduler();
    for (;;) { }
}

/** HSI 16 MHz -> PLL (M=8, N=168, P=2) = 168 MHz SYSCLK; AHB 168, APB1 42, APB2 84 MHz. */
static void SystemClock_Config(void)
{
    RCC_OscInitTypeDef osc = {0};
    RCC_ClkInitTypeDef clk = {0};

    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    osc.OscillatorType      = RCC_OSCILLATORTYPE_HSI;
    osc.HSIState            = RCC_HSI_ON;
    osc.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
    osc.PLL.PLLState        = RCC_PLL_ON;
    osc.PLL.PLLSource       = RCC_PLLSOURCE_HSI;
    osc.PLL.PLLM            = 8;
    osc.PLL.PLLN            = 168;
    osc.PLL.PLLP            = RCC_PLLP_DIV2;
    osc.PLL.PLLQ            = 7;
    osc.PLL.PLLR            = 2;
    if (HAL_RCC_OscConfig(&osc) != HAL_OK) { Error_Handler(); }

    clk.ClockType      = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource   = RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider  = RCC_SYSCLK_DIV1;
    clk.APB1CLKDivider = RCC_HCLK_DIV4;
    clk.APB2CLKDivider = RCC_HCLK_DIV2;
    if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_5) != HAL_OK) { Error_Handler(); }
}

/** USART1: 8N1, no flow control, TX+RX, 16x oversampling. The baud rate register is programmed again,
 *  correctly rounded, by uart_transport_init() (see program_baud() for the error analysis). */
void MX_USART1_UART_Init(void)
{
    huart1.Instance          = USART1;
    huart1.Init.BaudRate     = CDC_UART_BAUD;
    huart1.Init.WordLength   = UART_WORDLENGTH_8B;
    huart1.Init.StopBits     = UART_STOPBITS_1;
    huart1.Init.Parity       = UART_PARITY_NONE;
    huart1.Init.Mode         = UART_MODE_TX_RX;
    huart1.Init.HwFlowCtl    = UART_HWCONTROL_NONE;
    huart1.Init.OverSampling = UART_OVERSAMPLING_16;
    if (HAL_UART_Init(&huart1) != HAL_OK) { Error_Handler(); }
}

/** ADC1: 12 bit, right aligned, single ended, software trigger, single conversion, no scan, no DMA, no interrupt.
 *  ADCCLK = PCLK2/4 = 21 MHz (max 36 MHz). Channel / sampling time are selected per conversion in vehicle_adc.c.
 *  Returns HAL_OK on success. Also used to re-initialise the peripheral after a fault. */
HAL_StatusTypeDef MX_ADC1_Init(void)
{
    hadc1.Instance                   = ADC1;
    hadc1.Init.ClockPrescaler        = ADC_CLOCK_SYNC_PCLK_DIV4;
    hadc1.Init.Resolution            = ADC_RESOLUTION_12B;
    hadc1.Init.ScanConvMode          = DISABLE;
    hadc1.Init.ContinuousConvMode    = DISABLE;
    hadc1.Init.DiscontinuousConvMode = DISABLE;
    hadc1.Init.ExternalTrigConvEdge  = ADC_EXTERNALTRIGCONVEDGE_NONE;
    hadc1.Init.ExternalTrigConv      = ADC_SOFTWARE_START;
    hadc1.Init.DataAlign             = ADC_DATAALIGN_RIGHT;
    hadc1.Init.NbrOfConversion       = 1;
    hadc1.Init.DMAContinuousRequests = DISABLE;
    hadc1.Init.EOCSelection          = ADC_EOC_SINGLE_CONV;
    return HAL_ADC_Init(&hadc1);
}

/** DMA2 clock and interrupts. Priority 6 is numerically >= configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY (5),
 *  so these ISRs may call FreeRTOS *FromISR() APIs; they are masked by FreeRTOS critical sections. */
static void MX_DMA_Init(void)
{
    __HAL_RCC_DMA2_CLK_ENABLE();
    HAL_NVIC_SetPriority(DMA2_Stream2_IRQn, CDC_UART_NVIC_PRIO, 0);   /* USART1_RX */
    HAL_NVIC_EnableIRQ(DMA2_Stream2_IRQn);
    HAL_NVIC_SetPriority(DMA2_Stream7_IRQn, CDC_UART_NVIC_PRIO, 0);   /* USART1_TX */
    HAL_NVIC_EnableIRQ(DMA2_Stream7_IRQn);
}

static void MX_GPIO_Init(void)
{
    GPIO_InitTypeDef g = {0};

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();

    /* Heartbeat LED (PB7): output, idle LOW. USART1 pins are configured in HAL_UART_MspInit(). */
    HAL_GPIO_WritePin(HEARTBEAT_GPIO_Port, HEARTBEAT_Pin, GPIO_PIN_RESET);
    g.Pin = HEARTBEAT_Pin;
    g.Mode = GPIO_MODE_OUTPUT_PP;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(HEARTBEAT_GPIO_Port, &g);
}

void Error_Handler(void)
{
    __disable_irq();
    for (;;) { }
}

void vApplicationMallocFailedHook(void)
{
    Error_Handler();
}

void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
    (void)xTask; (void)pcTaskName;
    Error_Handler();
}

#ifdef USE_FULL_ASSERT
void assert_failed(uint8_t *file, uint32_t line)
{
    (void)file; (void)line;
    Error_Handler();
}
#endif
