/**
 * @file    board_init.c
 * @brief   Wellhead_App 外设句柄定义、时钟/GPIO/UART/SPI/I2C/IWDG 初始化与线程安全日志
 */
#include "board_init.h"
#include "main.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* ---------------- 全局外设句柄定义 ---------------- */
UART_HandleTypeDef huart1;   /* 调试串口 PA9/PA10 */
UART_HandleTypeDef huart2;   /* ESP32-C3 WiFi PA2/PA3 */
UART_HandleTypeDef huart3;   /* RS485 SP3485 PD8/PD9 */
SPI_HandleTypeDef  hspi1;    /* W5500 以太网 PA5/6/7 */
SPI_HandleTypeDef  hspi2;    /* W25Q64 Flash PB13/14/15 */
SPI_HandleTypeDef  hspi3;    /* MAX31865 PT100 PC10/11/12 */
I2C_HandleTypeDef  hi2c1;    /* ADS1115 + DS3231 PB6/PB7 */
I2C_HandleTypeDef  hi2c2;    /* OLED PB10/PB11 */
IWDG_HandleTypeDef hiwdg;    /* 独立看门狗 (4 s) */

void Board_Init(void)
{
    HAL_Init();
    SystemClock_Config();
    MX_GPIO_Init();
    MX_USART1_UART_Init();
    MX_USART2_UART_Init();
    MX_USART3_UART_Init();
    MX_SPI1_Init();
    MX_SPI2_Init();
    MX_SPI3_Init();
    MX_I2C1_Init();
    MX_I2C2_Init();
    MX_IWDG_Init();
}

void SystemClock_Config(void)
{
    RCC_OscInitTypeDef osc = {0};
    RCC_ClkInitTypeDef clk = {0};

    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    /* 优先 HSE 8MHz -> PLL 168MHz */
    osc.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    osc.HSEState       = RCC_HSE_ON;
    osc.PLL.PLLState   = RCC_PLL_ON;
    osc.PLL.PLLSource  = RCC_PLLSOURCE_HSE;
    osc.PLL.PLLM       = 4U;
    osc.PLL.PLLN       = 168U;
    osc.PLL.PLLP       = RCC_PLLP_DIV2;
    osc.PLL.PLLQ       = 7U;

    if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
        /* HSE 缺失或故障时回退到 HSI 16MHz -> PLL 168MHz */
        osc.OscillatorType      = RCC_OSCILLATORTYPE_HSI;
        osc.HSEState            = RCC_HSE_OFF;
        osc.HSIState            = RCC_HSI_ON;
        osc.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
        osc.PLL.PLLState        = RCC_PLL_ON;
        osc.PLL.PLLSource       = RCC_PLLSOURCE_HSI;
        osc.PLL.PLLM            = 8U;
        osc.PLL.PLLN            = 168U;
        osc.PLL.PLLP            = RCC_PLLP_DIV2;
        osc.PLL.PLLQ            = 7U;
        if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
            Error_Handler();
        }
    }

    clk.ClockType      = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK |
                         RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource   = RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider  = RCC_SYSCLK_DIV1;
    clk.APB1CLKDivider = RCC_HCLK_DIV4; /* 42 MHz */
    clk.APB2CLKDivider = RCC_HCLK_DIV2; /* 84 MHz */

    if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_5) != HAL_OK) {
        Error_Handler();
    }
}

void MX_GPIO_Init(void)
{
    GPIO_InitTypeDef gpio = {0};

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_GPIOD_CLK_ENABLE();
    __HAL_RCC_GPIOE_CLK_ENABLE();
    __HAL_RCC_GPIOH_CLK_ENABLE();

    /* 初始电平：所有片选拉高，控制/指示输出默认安全态 */
    HAL_GPIO_WritePin(GPIOA, BUZZER_Pin, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(GPIOA, ESP32_EN_Pin, GPIO_PIN_SET);
    HAL_GPIO_WritePin(GPIOB, W25Q64_CS_Pin, GPIO_PIN_SET);
    HAL_GPIO_WritePin(GPIOC, W5500_CS_Pin | W5500_RST_Pin, GPIO_PIN_SET);
    HAL_GPIO_WritePin(GPIOC, LED_RUN_Pin | LED_ETH_Pin | LED_WIFI_Pin | LED_ALARM_Pin, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(GPIOD, MAX31865_CS_Pin, GPIO_PIN_SET);
    HAL_GPIO_WritePin(GPIOD, RS485_DE_Pin, GPIO_PIN_RESET);

    /* PA1 (BUZZER), PA4 (ESP32_EN) */
    gpio.Pin   = BUZZER_Pin | ESP32_EN_Pin;
    gpio.Mode  = GPIO_MODE_OUTPUT_PP;
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOA, &gpio);

    /* PB0 (W5500_INT) */
    gpio.Pin   = W5500_INT_Pin;
    gpio.Mode  = GPIO_MODE_INPUT;
    gpio.Pull  = GPIO_PULLUP;
    HAL_GPIO_Init(W5500_INT_GPIO_Port, &gpio);

    /* PB12 (W25Q64_CS) */
    gpio.Pin   = W25Q64_CS_Pin;
    gpio.Mode  = GPIO_MODE_OUTPUT_PP;
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
    HAL_GPIO_Init(W25Q64_CS_GPIO_Port, &gpio);

    /* PC0..PC3 (LEDs) */
    gpio.Pin   = LED_RUN_Pin | LED_ETH_Pin | LED_WIFI_Pin | LED_ALARM_Pin;
    gpio.Mode  = GPIO_MODE_OUTPUT_PP;
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOC, &gpio);

    /* PC4 (W5500_CS), PC5 (W5500_RST) */
    gpio.Pin   = W5500_CS_Pin | W5500_RST_Pin;
    gpio.Mode  = GPIO_MODE_OUTPUT_PP;
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
    HAL_GPIO_Init(GPIOC, &gpio);

    /* PD0 (MAX31865_CS), PD10 (RS485_DE) */
    gpio.Pin   = MAX31865_CS_Pin | RS485_DE_Pin;
    gpio.Mode  = GPIO_MODE_OUTPUT_PP;
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOD, &gpio);

    /* PD1 (MAX31865_DRDY) */
    gpio.Pin   = MAX31865_DRDY_Pin;
    gpio.Mode  = GPIO_MODE_INPUT;
    gpio.Pull  = GPIO_PULLUP;
    HAL_GPIO_Init(MAX31865_DRDY_GPIO_Port, &gpio);

    /* PE2 (ADS1115_ALRT), PE3/PE4 (VALVE_DI1/2), PE5/PE6 (KEY_PAGE/CFG) */
    gpio.Pin   = ADS1115_ALRT_Pin | VALVE_DI1_Pin | VALVE_DI2_Pin | KEY_PAGE_Pin | KEY_CFG_Pin;
    gpio.Mode  = GPIO_MODE_INPUT;
    gpio.Pull  = GPIO_PULLUP;
    HAL_GPIO_Init(GPIOE, &gpio);
}

void MX_USART1_UART_Init(void)
{
    huart1.Instance          = USART1;
    huart1.Init.BaudRate     = 115200U;
    huart1.Init.WordLength   = UART_WORDLENGTH_8B;
    huart1.Init.StopBits     = UART_STOPBITS_1;
    huart1.Init.Parity       = UART_PARITY_NONE;
    huart1.Init.Mode         = UART_MODE_TX_RX;
    huart1.Init.HwFlowCtl    = UART_HWCONTROL_NONE;
    huart1.Init.OverSampling = UART_OVERSAMPLING_16;
    if (HAL_UART_Init(&huart1) != HAL_OK) {
        Error_Handler();
    }
}

void MX_USART2_UART_Init(void)
{
    huart2.Instance          = USART2;
    huart2.Init.BaudRate     = 115200U;
    huart2.Init.WordLength   = UART_WORDLENGTH_8B;
    huart2.Init.StopBits     = UART_STOPBITS_1;
    huart2.Init.Parity       = UART_PARITY_NONE;
    huart2.Init.Mode         = UART_MODE_TX_RX;
    huart2.Init.HwFlowCtl    = UART_HWCONTROL_NONE;
    huart2.Init.OverSampling = UART_OVERSAMPLING_16;
    if (HAL_UART_Init(&huart2) != HAL_OK) {
        Error_Handler();
    }
}

void MX_USART3_UART_Init(void)
{
    huart3.Instance          = USART3;
    huart3.Init.BaudRate     = 9600U;
    huart3.Init.WordLength   = UART_WORDLENGTH_8B;
    huart3.Init.StopBits     = UART_STOPBITS_1;
    huart3.Init.Parity       = UART_PARITY_NONE;
    huart3.Init.Mode         = UART_MODE_TX_RX;
    huart3.Init.HwFlowCtl    = UART_HWCONTROL_NONE;
    huart3.Init.OverSampling = UART_OVERSAMPLING_16;
    if (HAL_UART_Init(&huart3) != HAL_OK) {
        Error_Handler();
    }
}

void MX_SPI1_Init(void)
{
    /* W5500: SPI Mode 0, APB2 84MHz / 8 = 10.5 MHz */
    hspi1.Instance               = SPI1;
    hspi1.Init.Mode              = SPI_MODE_MASTER;
    hspi1.Init.Direction         = SPI_DIRECTION_2LINES;
    hspi1.Init.DataSize          = SPI_DATASIZE_8BIT;
    hspi1.Init.CLKPolarity       = SPI_POLARITY_LOW;
    hspi1.Init.CLKPhase          = SPI_PHASE_1EDGE;
    hspi1.Init.NSS               = SPI_NSS_SOFT;
    hspi1.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_8;
    hspi1.Init.FirstBit          = SPI_FIRSTBIT_MSB;
    hspi1.Init.TIMode            = SPI_TIMODE_DISABLE;
    hspi1.Init.CRCCalculation    = SPI_CRCCALCULATION_DISABLE;
    hspi1.Init.CRCPolynomial     = 10U;
    if (HAL_SPI_Init(&hspi1) != HAL_OK) {
        Error_Handler();
    }
}

void MX_SPI2_Init(void)
{
    /* W25Q64: SPI Mode 0, APB1 42MHz / 4 = 10.5 MHz */
    hspi2.Instance               = SPI2;
    hspi2.Init.Mode              = SPI_MODE_MASTER;
    hspi2.Init.Direction         = SPI_DIRECTION_2LINES;
    hspi2.Init.DataSize          = SPI_DATASIZE_8BIT;
    hspi2.Init.CLKPolarity       = SPI_POLARITY_LOW;
    hspi2.Init.CLKPhase          = SPI_PHASE_1EDGE;
    hspi2.Init.NSS               = SPI_NSS_SOFT;
    hspi2.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_4;
    hspi2.Init.FirstBit          = SPI_FIRSTBIT_MSB;
    hspi2.Init.TIMode            = SPI_TIMODE_DISABLE;
    hspi2.Init.CRCCalculation    = SPI_CRCCALCULATION_DISABLE;
    hspi2.Init.CRCPolynomial     = 10U;
    if (HAL_SPI_Init(&hspi2) != HAL_OK) {
        Error_Handler();
    }
}

void MX_SPI3_Init(void)
{
    /* MAX31865 PT100: SPI Mode 1 (CPOL=0, CPHA=1 / 2nd edge), APB1 42MHz / 16 = 2.625 MHz */
    hspi3.Instance               = SPI3;
    hspi3.Init.Mode              = SPI_MODE_MASTER;
    hspi3.Init.Direction         = SPI_DIRECTION_2LINES;
    hspi3.Init.DataSize          = SPI_DATASIZE_8BIT;
    hspi3.Init.CLKPolarity       = SPI_POLARITY_LOW;
    hspi3.Init.CLKPhase          = SPI_PHASE_2EDGE;
    hspi3.Init.NSS               = SPI_NSS_SOFT;
    hspi3.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_16;
    hspi3.Init.FirstBit          = SPI_FIRSTBIT_MSB;
    hspi3.Init.TIMode            = SPI_TIMODE_DISABLE;
    hspi3.Init.CRCCalculation    = SPI_CRCCALCULATION_DISABLE;
    hspi3.Init.CRCPolynomial     = 10U;
    if (HAL_SPI_Init(&hspi3) != HAL_OK) {
        Error_Handler();
    }
}

void MX_I2C1_Init(void)
{
    /* ADS1115 + DS3231: 100 kHz Standard Mode */
    hi2c1.Instance             = I2C1;
    hi2c1.Init.ClockSpeed      = 100000U;
    hi2c1.Init.DutyCycle       = I2C_DUTYCYCLE_2;
    hi2c1.Init.OwnAddress1     = 0U;
    hi2c1.Init.AddressingMode  = I2C_ADDRESSINGMODE_7BIT;
    hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
    hi2c1.Init.OwnAddress2     = 0U;
    hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
    hi2c1.Init.NoStretchMode   = I2C_NOSTRETCH_DISABLE;
    if (HAL_I2C_Init(&hi2c1) != HAL_OK) {
        Error_Handler();
    }
}

void MX_I2C2_Init(void)
{
    /* SSD1306 OLED: 400 kHz Fast Mode */
    hi2c2.Instance             = I2C2;
    hi2c2.Init.ClockSpeed      = 400000U;
    hi2c2.Init.DutyCycle       = I2C_DUTYCYCLE_2;
    hi2c2.Init.OwnAddress1     = 0U;
    hi2c2.Init.AddressingMode  = I2C_ADDRESSINGMODE_7BIT;
    hi2c2.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
    hi2c2.Init.OwnAddress2     = 0U;
    hi2c2.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
    hi2c2.Init.NoStretchMode   = I2C_NOSTRETCH_DISABLE;
    if (HAL_I2C_Init(&hi2c2) != HAL_OK) {
        Error_Handler();
    }
}

void MX_IWDG_Init(void)
{
    /* LSI ~32 kHz, Prescaler = 64 -> 500 Hz, Reload = 2000 -> 4.0 s timeout */
    hiwdg.Instance       = IWDG;
    hiwdg.Init.Prescaler = IWDG_PRESCALER_64;
    hiwdg.Init.Reload    = 2000U;
    if (HAL_IWDG_Init(&hiwdg) != HAL_OK) {
        Error_Handler();
    }
}

void App_Log(const char *fmt, ...)
{
    if (fmt == NULL) {
        return;
    }

    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    if (n <= 0) {
        return;
    }
    if ((size_t)n >= sizeof(buf)) {
        n = (int)(sizeof(buf) - 1U);
    }

    bool sched_running = (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING);
    if (sched_running && g_uart1_mutex != NULL) {
        if (xSemaphoreTake(g_uart1_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
            (void)HAL_UART_Transmit(&huart1, (uint8_t *)buf, (uint16_t)n, 100U);
            xSemaphoreGive(g_uart1_mutex);
        }
    } else {
        (void)HAL_UART_Transmit(&huart1, (uint8_t *)buf, (uint16_t)n, 100U);
    }
}
