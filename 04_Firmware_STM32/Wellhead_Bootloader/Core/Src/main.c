/**
 * @file    main.c
 * @brief   Wellhead_Bootloader — 防变砖 OTA Bootloader (STM32F407VET6, 0x08000000, 32 KB)
 *
 * 启动流程：
 *   1. 初始化 HAL、时钟 (优先 HSE 8MHz -> 168MHz，失败自动回退 HSI 16MHz -> 168MHz)、
 *      PC0 运行指示灯、USART1 调试日志 (115200)、SPI2 W25Q64。
 *   2. 从 W25Q64 EXT_FLASH_OTA_META_ADDR 读取 OtaMeta_t 并校验 magic 与 meta_crc32。
 *   3. 若 flag == OTA_FLAG_READY 且 0 < fw_size <= INT_FLASH_APP_MAX_SIZE：
 *      - 流式校验外部 Flash 固件整包 IEEE CRC32；
 *      - 失败则置 flag = OTA_FLAG_REJECT，保留原 App 不变；
 *      - 成功则解锁内部 Flash、擦除 Sector 2~7 (0x08008000~0x0807FFFF)、
 *        按字写入新固件、回读内部 Flash 校验 CRC32，再更新 flag = OTA_FLAG_DONE。
 *   4. 校验 App 向量表栈顶 MSP 合法性，干净关闭中断/SysTick/NVIC 并跳转至 INT_FLASH_APP_ADDR。
 *   5. 若无合法 App，PC0 LED 慢闪并持续打印提示。
 */
#include "main.h"
#include "shared_flash_map.h"
#include "boot_crc32.h"
#include "boot_w25q64.h"

#include <stdio.h>
#include <stddef.h>
#include <string.h>

typedef void (*pFunction)(void);

#define OTA_STREAM_CHUNK_SIZE  1024U

static UART_HandleTypeDef huart1;
static SPI_HandleTypeDef  hspi2;
static uint8_t s_stream_buf[OTA_STREAM_CHUNK_SIZE];

static void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_USART1_UART_Init(void);
static void MX_SPI2_Init(void);

static bool ota_meta_read(OtaMeta_t *meta);
static bool ota_meta_write(OtaMeta_t *meta);
static bool ota_verify_ext_flash(uint32_t fw_size, uint32_t expected_crc);
static bool ota_verify_int_flash(uint32_t fw_size, uint32_t expected_crc);
static bool ota_erase_app_sectors(void);
static bool ota_copy_ext_to_int(uint32_t fw_size);
static void ota_process_if_needed(void);
static void jump_to_app(void);

void Boot_Log(const char *msg)
{
    if (msg == NULL) {
        return;
    }
    (void)HAL_UART_Transmit(&huart1, (uint8_t *)msg, (uint16_t)strlen(msg), 200U);
}

static void boot_log_u32(const char *prefix, uint32_t val, const char *suffix)
{
    char buf[96];
    (void)snprintf(buf, sizeof(buf), "%s0x%08lX%s", prefix, (unsigned long)val, suffix);
    Boot_Log(buf);
}

int main(void)
{
    HAL_Init();
    SystemClock_Config();
    MX_GPIO_Init();
    MX_USART1_UART_Init();
    MX_SPI2_Init();

    Boot_Log("\r\n========================================\r\n");
    Boot_Log("[BOOT] Wellhead Bootloader v1.0.0\r\n");

    if (boot_w25q64_init(&hspi2)) {
        boot_log_u32("[BOOT] W25Q64 JEDEC ID: ", boot_w25q64_read_id(), "\r\n");
        ota_process_if_needed();
    } else {
        Boot_Log("[BOOT] WARN: W25Q64 init failed, skip OTA check\r\n");
    }

    jump_to_app();

    /* 如果没有合法 App 或跳转失败，慢闪 PC0 指示灯 */
    Boot_Log("[BOOT] ERR: No valid App at 0x08008000!\r\n");
    while (1) {
        HAL_GPIO_TogglePin(LED_RUN_GPIO_Port, LED_RUN_Pin);
        HAL_Delay(500);
        Boot_Log("[BOOT] Waiting for valid App...\r\n");
    }
}

static bool ota_meta_read(OtaMeta_t *meta)
{
    if (meta == NULL) {
        return false;
    }
    if (!boot_w25q64_read_buffer(EXT_FLASH_OTA_META_ADDR, (uint8_t *)meta, sizeof(OtaMeta_t))) {
        return false;
    }
    if (meta->magic != OTA_META_MAGIC) {
        return false;
    }
    uint32_t calc = boot_crc32_calc((const uint8_t *)meta, offsetof(OtaMeta_t, meta_crc32));
    return (calc == meta->meta_crc32);
}

static bool ota_meta_write(OtaMeta_t *meta)
{
    if (meta == NULL) {
        return false;
    }
    meta->magic = OTA_META_MAGIC;
    meta->meta_crc32 = boot_crc32_calc((const uint8_t *)meta, offsetof(OtaMeta_t, meta_crc32));

    if (!boot_w25q64_erase_sector_4k(EXT_FLASH_OTA_META_ADDR)) {
        return false;
    }
    return boot_w25q64_write_buffer(EXT_FLASH_OTA_META_ADDR, (const uint8_t *)meta, sizeof(OtaMeta_t));
}

static bool ota_verify_ext_flash(uint32_t fw_size, uint32_t expected_crc)
{
    uint32_t crc = boot_crc32_init();
    uint32_t offset = 0U;

    while (offset < fw_size) {
        uint32_t chunk = fw_size - offset;
        if (chunk > OTA_STREAM_CHUNK_SIZE) {
            chunk = OTA_STREAM_CHUNK_SIZE;
        }
        if (!boot_w25q64_read_buffer(EXT_FLASH_OTA_BASE + offset, s_stream_buf, chunk)) {
            return false;
        }
        crc = boot_crc32_update(crc, s_stream_buf, chunk);
        offset += chunk;
    }

    uint32_t actual = boot_crc32_final(crc);
    if (actual != expected_crc) {
        boot_log_u32("[BOOT] Ext CRC mismatch! calc=", actual, "\r\n");
        boot_log_u32("[BOOT] Ext CRC expected=", expected_crc, "\r\n");
        return false;
    }
    return true;
}

static bool ota_verify_int_flash(uint32_t fw_size, uint32_t expected_crc)
{
    uint32_t actual = boot_crc32_calc((const uint8_t *)INT_FLASH_APP_ADDR, fw_size);
    if (actual != expected_crc) {
        boot_log_u32("[BOOT] Int CRC mismatch! calc=", actual, "\r\n");
        return false;
    }
    return true;
}

static bool ota_erase_app_sectors(void)
{
    FLASH_EraseInitTypeDef erase = {0};
    uint32_t sector_error = 0U;

    erase.TypeErase    = FLASH_TYPEERASE_SECTORS;
    erase.VoltageRange = FLASH_VOLTAGE_RANGE_3; /* 2.7V - 3.6V */
    erase.Sector       = FLASH_SECTOR_2;        /* 0x08008000 */
    erase.NbSectors    = 6U;                    /* Sector 2..7 -> 480 KB */

    if (HAL_FLASHEx_Erase(&erase, &sector_error) != HAL_OK) {
        boot_log_u32("[BOOT] ERR: Erase failed at sector=", sector_error, "\r\n");
        return false;
    }
    return true;
}

static bool ota_copy_ext_to_int(uint32_t fw_size)
{
    uint32_t offset = 0U;

    while (offset < fw_size) {
        uint32_t chunk = fw_size - offset;
        if (chunk > OTA_STREAM_CHUNK_SIZE) {
            chunk = OTA_STREAM_CHUNK_SIZE;
        }
        /* 用 0xFF 填充尾部以支持非 4 字节对齐的固件 */
        memset(s_stream_buf, 0xFF, OTA_STREAM_CHUNK_SIZE);
        if (!boot_w25q64_read_buffer(EXT_FLASH_OTA_BASE + offset, s_stream_buf, chunk)) {
            return false;
        }

        uint32_t words = (chunk + 3U) / 4U;
        for (uint32_t i = 0U; i < words; i++) {
            uint32_t word = 0xFFFFFFFFU;
            memcpy(&word, &s_stream_buf[i * 4U], 4U);
            uint32_t dst = INT_FLASH_APP_ADDR + offset + (i * 4U);
            if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, dst, word) != HAL_OK) {
                boot_log_u32("[BOOT] ERR: Flash program fail at ", dst, "\r\n");
                return false;
            }
        }
        offset += chunk;
        HAL_GPIO_TogglePin(LED_RUN_GPIO_Port, LED_RUN_Pin);
    }
    return true;
}

static void ota_process_if_needed(void)
{
    OtaMeta_t meta;
    if (!ota_meta_read(&meta)) {
        Boot_Log("[BOOT] No valid OTA meta, booting App directly\r\n");
        return;
    }

    if (meta.flag != OTA_FLAG_READY) {
        return;
    }

    if (meta.fw_size == 0U || meta.fw_size > INT_FLASH_APP_MAX_SIZE) {
        Boot_Log("[BOOT] OTA REJECT: invalid fw_size\r\n");
        meta.flag = OTA_FLAG_REJECT;
        (void)ota_meta_write(&meta);
        return;
    }

    Boot_Log("[BOOT] OTA_FLAG_READY detected, verifying ext Flash CRC32...\r\n");
    if (!ota_verify_ext_flash(meta.fw_size, meta.fw_crc32)) {
        Boot_Log("[BOOT] OTA REJECT: CRC32 check failed, keeping old App!\r\n");
        meta.flag = OTA_FLAG_REJECT;
        (void)ota_meta_write(&meta);
        return;
    }

    Boot_Log("[BOOT] Ext CRC32 OK! Erasing & programming internal Flash...\r\n");
    HAL_FLASH_Unlock();
    __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_EOP | FLASH_FLAG_OPERR | FLASH_FLAG_WRPERR |
                           FLASH_FLAG_PGAERR | FLASH_FLAG_PGPERR | FLASH_FLAG_PGSERR);

    bool ok = ota_erase_app_sectors() && ota_copy_ext_to_int(meta.fw_size);
    HAL_FLASH_Lock();

    if (!ok) {
        Boot_Log("[BOOT] ERR: Internal Flash update failed!\r\n");
        meta.flag = OTA_FLAG_REJECT;
        (void)ota_meta_write(&meta);
        return;
    }

    if (!ota_verify_int_flash(meta.fw_size, meta.fw_crc32)) {
        Boot_Log("[BOOT] ERR: Internal Flash CRC verify failed!\r\n");
        meta.flag = OTA_FLAG_REJECT;
        (void)ota_meta_write(&meta);
        return;
    }

    meta.flag = OTA_FLAG_DONE;
    (void)ota_meta_write(&meta);
    Boot_Log("[BOOT] OTA UPDATE SUCCESS (OTA_FLAG_DONE)!\r\n");
}

static void jump_to_app(void)
{
    uint32_t app_msp = *(volatile uint32_t *)INT_FLASH_APP_ADDR;
    uint32_t app_rst = *(volatile uint32_t *)(INT_FLASH_APP_ADDR + 4U);

    /* Validate initial MSP points into SRAM (0x20000000 ~ 0x2003FFFF) */
    if ((app_msp & 0x2FFC0000U) != 0x20000000U) {
        boot_log_u32("[BOOT] Invalid App MSP: ", app_msp, "\r\n");
        return;
    }

    /* Validate Reset_Handler points into App Flash range with Thumb bit set */
    if ((app_rst & 1U) == 0U ||
        app_rst < INT_FLASH_APP_ADDR ||
        app_rst >= INT_FLASH_END_ADDR) {
        boot_log_u32("[BOOT] Invalid App Reset_Handler: ", app_rst, "\r\n");
        return;
    }

    Boot_Log("[BOOT] Jumping to App @ 0x08008000...\r\n");
    HAL_Delay(5); /* Wait for UART TX shift register to drain */

    __disable_irq();

    /* Stop SysTick completely */
    SysTick->CTRL = 0U;
    SysTick->LOAD = 0U;
    SysTick->VAL  = 0U;

    /* Clear all NVIC interrupt enables & pending flags */
    for (uint32_t i = 0U; i < 8U; i++) {
        NVIC->ICER[i] = 0xFFFFFFFFU;
        NVIC->ICPR[i] = 0xFFFFFFFFU;
    }

    HAL_DeInit();

    /* Set vector table offset & MSP, then branch to App Reset_Handler */
    SCB->VTOR = INT_FLASH_APP_ADDR;
    __DSB();
    __ISB();
    __set_MSP(app_msp);

    pFunction app_entry = (pFunction)app_rst;
    app_entry();
}

static void SystemClock_Config(void)
{
    RCC_OscInitTypeDef osc = {0};
    RCC_ClkInitTypeDef clk = {0};

    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    /* 优先尝试 HSE 8MHz -> PLL 168MHz */
    osc.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    osc.HSEState       = RCC_HSE_ON;
    osc.PLL.PLLState   = RCC_PLL_ON;
    osc.PLL.PLLSource  = RCC_PLLSOURCE_HSE;
    osc.PLL.PLLM       = 4U;
    osc.PLL.PLLN       = 168U;
    osc.PLL.PLLP       = RCC_PLLP_DIV2;
    osc.PLL.PLLQ       = 7U;

    if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
        /* 无外部晶振或 HSE 失效时，自动回退至 HSI 16MHz -> PLL 168MHz */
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

static void MX_GPIO_Init(void)
{
    GPIO_InitTypeDef gpio = {0};

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();

    /* Default outputs */
    HAL_GPIO_WritePin(W25Q64_CS_GPIO_Port, W25Q64_CS_Pin, GPIO_PIN_SET);
    HAL_GPIO_WritePin(LED_RUN_GPIO_Port, LED_RUN_Pin, GPIO_PIN_RESET);

    /* PB12: W25Q64 CS */
    gpio.Pin   = W25Q64_CS_Pin;
    gpio.Mode  = GPIO_MODE_OUTPUT_PP;
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
    HAL_GPIO_Init(W25Q64_CS_GPIO_Port, &gpio);

    /* PC0: LED_RUN */
    gpio.Pin   = LED_RUN_Pin;
    gpio.Mode  = GPIO_MODE_OUTPUT_PP;
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(LED_RUN_GPIO_Port, &gpio);
}

static void MX_USART1_UART_Init(void)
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

static void MX_SPI2_Init(void)
{
    hspi2.Instance               = SPI2;
    hspi2.Init.Mode              = SPI_MODE_MASTER;
    hspi2.Init.Direction         = SPI_DIRECTION_2LINES;
    hspi2.Init.DataSize          = SPI_DATASIZE_8BIT;
    hspi2.Init.CLKPolarity       = SPI_POLARITY_LOW;
    hspi2.Init.CLKPhase          = SPI_PHASE_1EDGE;
    hspi2.Init.NSS               = SPI_NSS_SOFT;
    hspi2.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_4; /* 10.5 MHz @ APB1 42MHz */
    hspi2.Init.FirstBit          = SPI_FIRSTBIT_MSB;
    hspi2.Init.TIMode            = SPI_TIMODE_DISABLE;
    hspi2.Init.CRCCalculation    = SPI_CRCCALCULATION_DISABLE;
    hspi2.Init.CRCPolynomial     = 10U;
    if (HAL_SPI_Init(&hspi2) != HAL_OK) {
        Error_Handler();
    }
}

void Error_Handler(void)
{
    __disable_irq();
    while (1) {
        HAL_GPIO_TogglePin(LED_RUN_GPIO_Port, LED_RUN_Pin);
        for (volatile uint32_t i = 0U; i < 1000000U; i++) {
        }
    }
}
