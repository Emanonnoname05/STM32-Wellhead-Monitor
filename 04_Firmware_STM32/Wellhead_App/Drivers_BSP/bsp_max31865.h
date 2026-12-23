/**
 * @file    bsp_max31865.h
 * @brief   MAX31865 3线制 PT100 温度采集驱动 (SPI3, Mode 1)
 */
#ifndef BSP_MAX31865_H
#define BSP_MAX31865_H

#include <stdbool.h>
#include "app_types.h"
#include "main.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MAX31865_RREF       430.0f   /* 板载参考电阻 (Ω) */
#define MAX31865_RNOMINAL   100.0f   /* PT100 0℃ 标称阻值 (Ω) */

/**
 * @brief  初始化 MAX31865 为 3 线制模式并清除历史故障位
 * @return true=成功
 */
bool BSP_MAX31865_Init(void);

/**
 * @brief  触发一次单次温度转换并读取摄氏温度与故障状态
 * @param  out_temp_c 输出温度 (℃)
 * @param  out_fault  输出故障状态，可为 NULL
 * @return true=正常读出, false=探头/芯片故障或 SPI 异常
 */
bool BSP_MAX31865_ReadTemp(float *out_temp_c, TempFault_t *out_fault);

#ifdef __cplusplus
}
#endif

#endif /* BSP_MAX31865_H */
