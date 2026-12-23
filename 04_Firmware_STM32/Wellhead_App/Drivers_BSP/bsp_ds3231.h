/**
 * @file    bsp_ds3231.h
 * @brief   DS3231 高精度 I2C RTC 驱动 (I2C1, 0x68)
 */
#ifndef BSP_DS3231_H
#define BSP_DS3231_H

#include <stdint.h>
#include <stdbool.h>
#include "app_types.h"
#include "main.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DS3231_I2C_ADDR_7BIT    0x68U

bool BSP_DS3231_Init(void);
bool BSP_DS3231_GetUnixTime(uint32_t *out_ts);
bool BSP_DS3231_SetUnixTime(uint32_t ts);

#ifdef __cplusplus
}
#endif

#endif /* BSP_DS3231_H */
