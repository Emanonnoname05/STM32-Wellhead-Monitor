/**
 * @file    task_sensor.c
 * @brief   传感器周期采集任务实现
 *          每 cfg.period_sec 秒（默认 2s，限幅 1~60s）采样压力、温度、阀门、流量与时间戳，
 *          更新全局快照 g_latest_rec 与告警标志 g_alarm_active，入队 g_sensor_queue，并置位 WDG_BIT_SENSOR。
 */
#include "task_sensor.h"
#include "bsp_ads1115.h"
#include "bsp_max31865.h"
#include "bsp_valve.h"
#include "bsp_rs485_modbus.h"
#include "bsp_ds3231.h"
#include "sys_config.h"
#include <string.h>

#define SENSOR_PERIOD_DEFAULT_SEC   (2U)
#define SENSOR_PERIOD_MIN_SEC       (1U)
#define SENSOR_PERIOD_MAX_SEC       (60U)
#define SENSOR_SLEEP_SLICE_MS       (500U)

static TaskHandle_t s_sensor_task_handle = NULL;

/**
 * @brief  限幅采集周期，防止异常配置导致忙等或长时间不采样
 */
static uint16_t sensor_clamp_period(uint16_t period_sec)
{
    if (period_sec == 0U) {
        return SENSOR_PERIOD_DEFAULT_SEC;
    }
    if (period_sec < SENSOR_PERIOD_MIN_SEC) {
        return SENSOR_PERIOD_MIN_SEC;
    }
    if (period_sec > SENSOR_PERIOD_MAX_SEC) {
        return SENSOR_PERIOD_MAX_SEC;
    }
    return period_sec;
}

/**
 * @brief  将最新记录推入遥测队列；队列满时丢弃最旧一帧以保证实时性
 */
static void sensor_enqueue_record(const WellRecord_t *rec)
{
    WellRecord_t dropped;

    if (g_sensor_queue == NULL || rec == NULL) {
        return;
    }

    if (xQueueSend(g_sensor_queue, rec, 0U) != pdPASS) {
        (void)xQueueReceive(g_sensor_queue, &dropped, 0U);
        (void)xQueueSend(g_sensor_queue, rec, 0U);
    }
}

static void task_sensor_entry(void *arg)
{
    (void)arg;

    SysConfig_t cfg;
    WellRecord_t rec;
    uint32_t sample_cnt = 0U;

    App_Log("[SENSOR] task started (prio=%u, stack=%u words)\r\n",
            (unsigned)TASK_SENSOR_PRIORITY, (unsigned)TASK_SENSOR_STACK_WORDS);

    for (;;) {
        float mpa = 0.0f;
        float ma = 0.0f;
        float temp = 0.0f;
        float flow = 0.0f;
        uint32_t ts = 0U;
        PressureFault_t p_fault = PRESS_FAULT_NORMAL;
        TempFault_t t_fault = TEMP_FAULT_NORMAL;
        uint8_t valve = 0U;
        bool rs485_ok = false;
        bool p_high = false;
        bool t_high = false;
        bool fault_any = false;
        bool alarm = false;
        uint16_t period_sec;
        uint32_t remaining_ms;
        size_t free_heap;

        SysConfig_GetCopy(&cfg);
        period_sec = sensor_clamp_period(cfg.period_sec);

        /* 1. 采集各传感器 */
        (void)BSP_ADS1115_ReadPressure(cfg.press_k, cfg.press_b, &mpa, &ma, &p_fault);
        (void)BSP_MAX31865_ReadTemp(&temp, &t_fault);
        valve = BSP_Valve_ReadDebounced(0U);
        rs485_ok = (BSP_RS485_ReadFlow(cfg.modbus_addr, &flow) == 0);
        if (BSP_DS3231_GetUnixTime(&ts) != 0) {
            ts = HAL_GetTick() / 1000U;
        }

        /* 2. 组装 64 字节定长采集记录 */
        memset(&rec, 0, sizeof(rec));
        rec.ts             = ts;
        rec.pressure_mpa   = mpa;
        rec.pressure_ma    = ma;
        rec.temp_c         = temp;
        rec.flow_m3h       = rs485_ok ? flow : 0.0f;
        rec.uptime_s       = HAL_GetTick() / 1000U;
        free_heap          = xPortGetFreeHeapSize();
        rec.free_heap_kb10 = (uint16_t)((free_heap * 10U) / 1024U);
        rec.cache_count    = (uint16_t)((g_cache_count > 65535U) ? 65535U : g_cache_count);
        rec.valve          = valve;
        rec.pressure_fault = (uint8_t)p_fault;
        rec.temp_fault     = (uint8_t)t_fault;
        rec.rs485_ok       = rs485_ok ? 1U : 0U;
        rec.link           = (uint8_t)g_net_state;
        rec.history        = 0U;

        /* 3. 阈值与传感器故障告警判定 */
        p_high    = (p_fault == PRESS_FAULT_NORMAL) && (cfg.pressure_high_mpa > 0.0f) && (mpa > cfg.pressure_high_mpa);
        t_high    = (t_fault == TEMP_FAULT_NORMAL)  && (cfg.temp_high_c > 0.0f)       && (temp > cfg.temp_high_c);
        fault_any = (p_fault != PRESS_FAULT_NORMAL) || (t_fault != TEMP_FAULT_NORMAL);
        alarm     = p_high || t_high || fault_any;

        /* 4. 原子更新全局快照供 UI 与其他任务读取 */
        taskENTER_CRITICAL();
        g_latest_rec = rec;
        g_alarm_active = alarm;
        taskEXIT_CRITICAL();

        /* 5. 送往通信任务队列 */
        sensor_enqueue_record(&rec);

        /* 6. 每 10 帧输出一次简要采样日志 */
        sample_cnt++;
        if ((sample_cnt % 10U) == 1U) {
            App_Log("[SENSOR] P=%.3fMPa(%.2fmA,f=%u) T=%.2fC(f=%u) V=%u F=%.2f(ok=%u) alarm=%u\r\n",
                    (double)rec.pressure_mpa, (double)rec.pressure_ma, (unsigned)rec.pressure_fault,
                    (double)rec.temp_c, (unsigned)rec.temp_fault, (unsigned)rec.valve,
                    (double)rec.flow_m3h, (unsigned)rec.rs485_ok, (unsigned)alarm);
        }

        /* 7. 分片延时并在每片内签到，避免 period_sec > 3s 时触发看门狗超时 */
        remaining_ms = (uint32_t)period_sec * 1000U;
        while (remaining_ms > 0U) {
            uint32_t slice_ms = (remaining_ms > SENSOR_SLEEP_SLICE_MS) ? SENSOR_SLEEP_SLICE_MS : remaining_ms;
            if (g_wdg_events != NULL) {
                (void)xEventGroupSetBits(g_wdg_events, WDG_BIT_SENSOR);
            }
            vTaskDelay(pdMS_TO_TICKS(slice_ms));
            remaining_ms -= slice_ms;
        }
    }
}

BaseType_t Task_Sensor_Start(void)
{
    if (s_sensor_task_handle != NULL) {
        return pdPASS;
    }
    return xTaskCreate(task_sensor_entry,
                       "TaskSensor",
                       TASK_SENSOR_STACK_WORDS,
                       NULL,
                       TASK_SENSOR_PRIORITY,
                       &s_sensor_task_handle);
}

TaskHandle_t Task_Sensor_GetHandle(void)
{
    return s_sensor_task_handle;
}
