/**
 * @file    task_monitor.h
 * @brief   多任务监控与独立看门狗 (IWDG) 协同喂狗任务接口
 */
#ifndef TASK_MONITOR_H
#define TASK_MONITOR_H

#include "app_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TASK_MONITOR_PRIORITY     (5U)
#define TASK_MONITOR_STACK_WORDS  (384U)

/**
 * @brief  创建并启动系统监控与看门狗任务
 * @return pdPASS 成功，pdFAIL 失败
 */
BaseType_t Task_Monitor_Start(void);

#ifdef __cplusplus
}
#endif

#endif /* TASK_MONITOR_H */
