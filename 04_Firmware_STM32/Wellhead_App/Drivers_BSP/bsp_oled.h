/**
 * @file    bsp_oled.h
 * @brief   SSD1306 128x64 I2C2 OLED 驱动 (0x3C)
 */
#ifndef BSP_OLED_H
#define BSP_OLED_H

#include <stdint.h>
#include <stdbool.h>
#include "app_types.h"
#include "main.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OLED_I2C_ADDR_7BIT    0x3CU
#define OLED_WIDTH            128U
#define OLED_PAGES            8U

bool BSP_OLED_Init(void);
void BSP_OLED_Clear(void);
void BSP_OLED_ShowString(uint8_t x, uint8_t page, const char *str);
void BSP_OLED_RefreshScreen(const WellRecord_t *rec, const char *fw_ver);

#ifdef __cplusplus
}
#endif

#endif /* BSP_OLED_H */
