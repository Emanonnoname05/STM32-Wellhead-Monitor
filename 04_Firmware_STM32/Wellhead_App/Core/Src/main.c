/**
 * @file    main.c
 * @brief   Wellhead_App 主入口 — 向量表重映射、RTOS 对象创建、配置/缓存初始化与任务启动
 */
#include "main.h"
#include "app_types.h"
#include "board_init.h"

/* ---------------- BSP Drivers ---------------- */
#include "bsp_w25q64.h"
#include "bsp_ads1115.h"
#include "bsp_max31865.h"
#include "bsp_valve.h"
#include "bsp_rs485_modbus.h"
#include "bsp_ds3231.h"
#include "bsp_oled.h"
#include "bsp_w5500.h"
#include "bsp_esp32c3.h"

/* ---------------- Middleware & Task external entry declarations ---------------- */
extern void SysConfig_Init(void);
extern void RingCache_Init(void);
extern void Task_Sensor_Start(void);
extern void Task_Comm_Start(void);
extern void Task_UI_Start(void);
extern void Task_Monitor_Start(void);

/* ---------------- 全局 RTOS 对象定义 ---------------- */
QueueHandle_t       g_sensor_queue = NULL;
QueueHandle_t       g_ota_queue    = NULL;
SemaphoreHandle_t   g_i2c1_mutex   = NULL;
SemaphoreHandle_t   g_flash_mutex  = NULL;
SemaphoreHandle_t   g_cfg_mutex    = NULL;
SemaphoreHandle_t   g_uart1_mutex  = NULL;
EventGroupHandle_t  g_wdg_events   = NULL;

/* ---------------- 全局业务状态定义 ---------------- */
SysConfig_t             g_sys_cfg;
volatile WellRecord_t   g_latest_rec;
volatile NetLinkState_t g_net_state    = NET_LINK_OFFLINE;
volatile uint32_t       g_cache_count  = 0U;
volatile bool           g_alarm_active = false;
volatile uint8_t        g_ota_progress = 0U;

int main(void)
{
    /* 从 Bootloader 跳转过来后立即重定位向量表并开启全局中断 */
    SCB->VTOR = INT_FLASH_APP_ADDR;
    __DSB();
    __ISB();
    __enable_irq();

    Board_Init();

    App_Log("\r\n========================================\r\n");
    App_Log("[APP] Wellhead Monitor %s (Node: %s)\r\n", FW_VERSION_STR, NODE_ID_STR);
    App_Log("[APP] SYSCLK = %lu Hz, VTOR = 0x%08lX\r\n",
            (unsigned long)SystemCoreClock, (unsigned long)SCB->VTOR);

    /* 创建全局队列、互斥锁与看门狗签到事件组 */
    g_sensor_queue = xQueueCreate(16U, sizeof(WellRecord_t));
    g_ota_queue    = xQueueCreate(4U, sizeof(OtaCmd_t));
    g_i2c1_mutex   = xSemaphoreCreateMutex();
    g_flash_mutex  = xSemaphoreCreateMutex();
    g_cfg_mutex    = xSemaphoreCreateMutex();
    g_uart1_mutex  = xSemaphoreCreateMutex();
    g_wdg_events   = xEventGroupCreate();

    if (g_sensor_queue == NULL || g_ota_queue == NULL ||
        g_i2c1_mutex == NULL || g_flash_mutex == NULL ||
        g_cfg_mutex == NULL || g_uart1_mutex == NULL ||
        g_wdg_events == NULL) {
        App_Log("[APP] FATAL: RTOS object allocation failed!\r\n");
        Error_Handler();
    }

    /* 先初始化外部 Flash (W25Q64)，必须早于 SysConfig_Init / RingCache_Init */
    bool w25q_ok = BSP_W25Q64_Init();
    App_Log("[BSP] W25Q64   : %s (ID=0x%06lX)\r\n",
            w25q_ok ? "OK" : "ABSENT/ERR", (unsigned long)BSP_W25Q64_ReadID());

    /* 初始化掉电参数与断网环形缓存 (此时调度器尚未启动，内部直接访问 W25Q64) */
    SysConfig_Init();
    RingCache_Init();

    /* 初始化其余 8 个板级外设驱动 (台架缺件时非致命，仅打印告警) */
    bool ads_ok = BSP_ADS1115_Init();
    bool max_ok = BSP_MAX31865_Init();
    BSP_Valve_Init();
    BSP_RS485_Init();
    bool rtc_ok = BSP_DS3231_Init();
    bool oled_ok = BSP_OLED_Init();
    bool w5500_ok = BSP_W5500_Init();
    BSP_ESP32_Init();

    App_Log("[BSP] ADS1115  : %s\r\n", ads_ok   ? "OK" : "ABSENT/ERR");
    App_Log("[BSP] MAX31865 : %s\r\n", max_ok   ? "OK" : "ABSENT/ERR");
    App_Log("[BSP] Valve DI : OK\r\n");
    App_Log("[BSP] RS485    : OK (IRQ enabled)\r\n");
    App_Log("[BSP] DS3231   : %s\r\n", rtc_ok   ? "OK" : "ABSENT (fallback clock)");
    App_Log("[BSP] OLED     : %s\r\n", oled_ok  ? "OK" : "ABSENT/ERR");
    App_Log("[BSP] W5500    : %s\r\n", w5500_ok ? "OK" : "ABSENT/ERR");
    App_Log("[BSP] ESP32-C3 : OK (IRQ enabled)\r\n");

    /* 启动 4 个核心 FreeRTOS 任务 */
    Task_Sensor_Start();
    Task_Comm_Start();
    Task_UI_Start();
    Task_Monitor_Start();

    App_Log("[APP] Starting FreeRTOS scheduler...\r\n");
    vTaskStartScheduler();

    /* 不应执行到此处 */
    Error_Handler();
    while (1) {
    }
}

void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
    (void)xTask;
    App_Log("[FATAL] Stack overflow in task: %s\r\n", pcTaskName ? pcTaskName : "?");
    taskDISABLE_INTERRUPTS();
    while (1) {
        HAL_GPIO_TogglePin(LED_ALARM_GPIO_Port, LED_ALARM_Pin);
        for (volatile uint32_t i = 0U; i < 400000U; i++) {
        }
    }
}

void vApplicationMallocFailedHook(void)
{
    App_Log("[FATAL] FreeRTOS pvPortMalloc failed!\r\n");
    taskDISABLE_INTERRUPTS();
    while (1) {
        HAL_GPIO_TogglePin(LED_ALARM_GPIO_Port, LED_ALARM_Pin);
        for (volatile uint32_t i = 0U; i < 400000U; i++) {
        }
    }
}

void Error_Handler(void)
{
    __disable_irq();
    while (1) {
        HAL_GPIO_TogglePin(LED_ALARM_GPIO_Port, LED_ALARM_Pin);
        for (volatile uint32_t i = 0U; i < 800000U; i++) {
        }
    }
}
