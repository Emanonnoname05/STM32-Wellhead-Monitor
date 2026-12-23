/**
 * @file    bsp_valve.h
 * @brief   井口阀门限位开关输入驱动 (PE3/PE4, 低电平有效: 0V=OPEN=1)
 */
#ifndef BSP_VALVE_H
#define BSP_VALVE_H

#include <stdint.h>
#include "app_types.h"
#include "main.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  初始化阀门 DI 状态消抖记录
 */
void BSP_Valve_Init(void);

/**
 * @brief  非阻塞 20ms 状态消抖读取阀门限位
 * @param  channel 0=VALVE_DI1(PE3), 1=VALVE_DI2(PE4)
 * @return 1=OPEN(0V有效), 0=CLOSE
 */
uint8_t BSP_Valve_ReadDebounced(uint8_t channel);

#ifdef __cplusplus
}
#endif

#endif /* BSP_VALVE_H */
