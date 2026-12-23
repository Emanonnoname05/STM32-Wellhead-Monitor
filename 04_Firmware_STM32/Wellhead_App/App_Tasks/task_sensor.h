/**
 * @file    task_sensor.h
 * @brief   传感器周期采集任务接口 (ADS1115 / MAX31865 / 阀门 DI / RS485 / DS3231)
 */
#ifndef TASK_SENSOR_H
#define TASK_SENSOR_H

#include "app_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TASK_SENSOR_PRIORITY      (3U)
#define TASK_SENSOR_STACK_WORDS   (512U)

/**
 * @brief  创建并启动传感器采集任务
 * @return pdPASS 成功，pdFAIL 失败
 */
BaseType_t Task_Sensor_Start(void);

/**
 * @brief  获取传感器任务句柄（供监控任务查询栈高水位）
 */
TaskHandle_t Task_Sensor_GetHandle(void);

#ifdef __cplusplus
}
#endif

#endif /* TASK_SENSOR_H */
