/**
 * @file    task_monitor.c
 * @brief   系统监控与协同看门狗任务实现
 *          - 等待最多 3000ms 直至 g_wdg_events 中 WDG_BIT_ALL 全部置位
 *          - 仅当全部 3 个工作任务均正常签到后才执行 HAL_IWDG_Refresh(&hiwdg)
 *          - 每 30 秒打印一次堆剩余内存与各任务栈高水位 (Stack High Water Mark)
 */
#include "task_monitor.h"
#include "task_sensor.h"
#include "task_comm.h"
#include "task_ui.h"

#define MONITOR_WAIT_TIMEOUT_MS   (3000U)
#define MONITOR_REPORT_PERIOD_MS  (30000U)

static TaskHandle_t s_monitor_task_handle = NULL;

static void monitor_log_health(void)
{
    TaskHandle_t h_sensor = Task_Sensor_GetHandle();
    TaskHandle_t h_comm   = Task_Comm_GetHandle();
    TaskHandle_t h_ui     = Task_UI_GetHandle();
    UBaseType_t hwm_sensor  = (h_sensor != NULL) ? uxTaskGetStackHighWaterMark(h_sensor) : 0U;
    UBaseType_t hwm_comm    = (h_comm != NULL)   ? uxTaskGetStackHighWaterMark(h_comm)   : 0U;
    UBaseType_t hwm_ui      = (h_ui != NULL)     ? uxTaskGetStackHighWaterMark(h_ui)     : 0U;
    UBaseType_t hwm_monitor = (s_monitor_task_handle != NULL)
                              ? uxTaskGetStackHighWaterMark(s_monitor_task_handle) : 0U;
    size_t free_heap = xPortGetFreeHeapSize();

    App_Log("[MON] heap=%uB cache=%lu link=%u | HWM(words): sensor=%lu comm=%lu ui=%lu mon=%lu\r\n",
            (unsigned)free_heap,
            (unsigned long)g_cache_count,
            (unsigned)g_net_state,
            (unsigned long)hwm_sensor,
            (unsigned long)hwm_comm,
            (unsigned long)hwm_ui,
            (unsigned long)hwm_monitor);
}

static void task_monitor_entry(void *arg)
{
    (void)arg;

    uint32_t last_report_tick = HAL_GetTick();

    App_Log("[MON] task started (prio=%u, stack=%u words)\r\n",
            (unsigned)TASK_MONITOR_PRIORITY, (unsigned)TASK_MONITOR_STACK_WORDS);

    for (;;) {
        EventBits_t bits = 0U;

        if (g_wdg_events != NULL) {
            bits = xEventGroupWaitBits(g_wdg_events,
                                       WDG_BIT_ALL,
                                       pdTRUE,   /* 退出时自动清除已满足位 */
                                       pdTRUE,   /* 等待全部位同时置位 */
                                       pdMS_TO_TICKS(MONITOR_WAIT_TIMEOUT_MS));
        }

        if ((bits & WDG_BIT_ALL) == WDG_BIT_ALL) {
            (void)HAL_IWDG_Refresh(&hiwdg);
        } else {
            EventBits_t missing = (~bits) & WDG_BIT_ALL;
            App_Log("[MON] WDG timeout! got=0x%02lX missing=0x%02lX (S=%u C=%u U=%u)\r\n",
                    (unsigned long)bits,
                    (unsigned long)missing,
                    (unsigned)((bits & WDG_BIT_SENSOR) ? 1U : 0U),
                    (unsigned)((bits & WDG_BIT_COMM)   ? 1U : 0U),
                    (unsigned)((bits & WDG_BIT_UI)     ? 1U : 0U));
        }

        if ((HAL_GetTick() - last_report_tick) >= MONITOR_REPORT_PERIOD_MS) {
            last_report_tick = HAL_GetTick();
            monitor_log_health();
        }
    }
}

BaseType_t Task_Monitor_Start(void)
{
    if (s_monitor_task_handle != NULL) {
        return pdPASS;
    }
    return xTaskCreate(task_monitor_entry,
                       "TaskMonitor",
                       TASK_MONITOR_STACK_WORDS,
                       NULL,
                       TASK_MONITOR_PRIORITY,
                       &s_monitor_task_handle);
}
