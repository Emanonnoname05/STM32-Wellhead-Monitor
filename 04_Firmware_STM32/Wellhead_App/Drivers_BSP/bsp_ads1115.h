/**
 * @file    bsp_ads1115.h
 * @brief   ADS1115 16位 I2C ADC 驱动 (4~20mA 井口压力采集)
 */
#ifndef BSP_ADS1115_H
#define BSP_ADS1115_H

#include <stdbool.h>
#include "app_types.h"
#include "main.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ADS1115_I2C_ADDR_7BIT   0x48U
#define ADS1115_SHUNT_OHM       150.0f   /* 精密采样电阻: 4~20mA -> 0.6~3.0V */

/**
 * @brief  探测并初始化 ADS1115
 * @return true=器件在线, false=通信失败
 */
bool BSP_ADS1115_Init(void);

/**
 * @brief  单次触发采样 10 次并做去极值平均，换算为回路电流 (mA)
 * @param  out_ma 输出电流值 (mA)
 * @return true=采样成功, false=I2C异常
 */
bool BSP_ADS1115_ReadCurrentMa(float *out_ma);

/**
 * @brief  读取压力值并判断 4~20mA 断线/短路故障
 * @param  k         两点标定斜率 (MPa/mA)
 * @param  b         两点标定截距 (MPa)
 * @param  out_mpa   输出压力 (MPa)
 * @param  out_ma    输出电流 (mA)，可为 NULL
 * @param  out_fault 输出故障枚举，可为 NULL
 * @return true=采集成功, false=I2C异常
 */
bool BSP_ADS1115_ReadPressure(float k, float b, float *out_mpa,
                              float *out_ma, PressureFault_t *out_fault);

#ifdef __cplusplus
}
#endif

#endif /* BSP_ADS1115_H */
