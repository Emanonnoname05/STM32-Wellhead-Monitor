/**
 * @file    task_comm.h
 * @brief   双链路网络通信与 MQTT/OTA 调度任务接口
 */
#ifndef TASK_COMM_H
#define TASK_COMM_H

#include "app_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TASK_COMM_PRIORITY        (4U)
#define TASK_COMM_STACK_WORDS     (1024U)

/**
 * @brief  创建并启动通信任务
 * @return pdPASS 成功，pdFAIL 失败
 */
BaseType_t Task_Comm_Start(void);

/**
 * @brief  获取通信任务句柄（供监控任务查询栈高水位）
 */
TaskHandle_t Task_Comm_GetHandle(void);

#ifdef __cplusplus
}
#endif

#endif /* TASK_COMM_H */
