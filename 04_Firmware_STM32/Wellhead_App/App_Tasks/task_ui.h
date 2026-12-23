/**
 * @file    task_ui.h
 * @brief   本地人机交互任务接口 (OLED 刷新 + 状态指示灯 + 声光蜂鸣告警)
 */
#ifndef TASK_UI_H
#define TASK_UI_H

#include "app_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TASK_UI_PRIORITY          (2U)
#define TASK_UI_STACK_WORDS       (512U)

/**
 * @brief  创建并启动本地 UI 与指示灯任务
 * @return pdPASS 成功，pdFAIL 失败
 */
BaseType_t Task_UI_Start(void);

/**
 * @brief  获取 UI 任务句柄（供监控任务查询栈高水位）
 */
TaskHandle_t Task_UI_GetHandle(void);

#ifdef __cplusplus
}
#endif

#endif /* TASK_UI_H */
