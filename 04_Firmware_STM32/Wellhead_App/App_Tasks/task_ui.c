/**
 * @file    task_ui.c
 * @brief   本地 UI 任务实现
 *          - 每 500ms 刷新一次 OLED 屏幕
 *          - PC0: 运行心跳灯翻转
 *          - PC1: ETH 在线指示灯
 *          - PC2: WiFi 在线指示灯
 *          - PC3: 告警指示灯
 *          - PA1: 告警蜂鸣器脉冲驱动
 *          - 周期置位 WDG_BIT_UI
 */
#include "task_ui.h"
#include "bsp_oled.h"

#define UI_REFRESH_PERIOD_MS      (500U)

/* 硬件引脚映射 (如使用低电平点亮 LED，可对调 ON/OFF 宏) */
#define LED_GPIO_PORT             GPIOC
#define LED_RUN_PIN               GPIO_PIN_0
#define LED_ETH_PIN               GPIO_PIN_1
#define LED_WIFI_PIN              GPIO_PIN_2
#define LED_ALARM_PIN             GPIO_PIN_3

#define BUZZER_GPIO_PORT          GPIOA
#define BUZZER_PIN                GPIO_PIN_1

#define LED_STATE_ON              GPIO_PIN_SET
#define LED_STATE_OFF             GPIO_PIN_RESET

static TaskHandle_t s_ui_task_handle = NULL;

static void task_ui_entry(void *arg)
{
    (void)arg;

    WellRecord_t snap;
    bool blink_phase = false;
    NetLinkState_t link_state;
    bool alarm_active;

    App_Log("[UI] task started (prio=%u, stack=%u words)\r\n",
            (unsigned)TASK_UI_PRIORITY, (unsigned)TASK_UI_STACK_WORDS);

    for (;;) {
        blink_phase = !blink_phase;

        /* 1. 原子拷贝最新记录快照与状态标志 */
        taskENTER_CRITICAL();
        snap = g_latest_rec;
        link_state = g_net_state;
        alarm_active = g_alarm_active;
        taskEXIT_CRITICAL();

        /* 2. 刷新 OLED 显示屏 */
        (void)BSP_OLED_RefreshScreen(&snap, FW_VERSION_STR);

        /* 3. 更新状态指示灯 */
        HAL_GPIO_WritePin(LED_GPIO_PORT, LED_RUN_PIN,
                          blink_phase ? LED_STATE_ON : LED_STATE_OFF);
        HAL_GPIO_WritePin(LED_GPIO_PORT, LED_ETH_PIN,
                          (link_state == NET_LINK_ETH) ? LED_STATE_ON : LED_STATE_OFF);
        HAL_GPIO_WritePin(LED_GPIO_PORT, LED_WIFI_PIN,
                          (link_state == NET_LINK_WIFI) ? LED_STATE_ON : LED_STATE_OFF);
        HAL_GPIO_WritePin(LED_GPIO_PORT, LED_ALARM_PIN,
                          alarm_active ? LED_STATE_ON : LED_STATE_OFF);

        /* 4. 告警蜂鸣器脉冲控制 (PA1) */
        if (alarm_active) {
            HAL_GPIO_WritePin(BUZZER_GPIO_PORT, BUZZER_PIN,
                              blink_phase ? GPIO_PIN_SET : GPIO_PIN_RESET);
        } else {
            HAL_GPIO_WritePin(BUZZER_GPIO_PORT, BUZZER_PIN, GPIO_PIN_RESET);
        }

        /* 5. 看门狗签到并延时 500ms */
        if (g_wdg_events != NULL) {
            (void)xEventGroupSetBits(g_wdg_events, WDG_BIT_UI);
        }
        vTaskDelay(pdMS_TO_TICKS(UI_REFRESH_PERIOD_MS));
    }
}

BaseType_t Task_UI_Start(void)
{
    if (s_ui_task_handle != NULL) {
        return pdPASS;
    }
    return xTaskCreate(task_ui_entry,
                       "TaskUI",
                       TASK_UI_STACK_WORDS,
                       NULL,
                       TASK_UI_PRIORITY,
                       &s_ui_task_handle);
}

TaskHandle_t Task_UI_GetHandle(void)
{
    return s_ui_task_handle;
}
