/**
 * @file    bsp_w25q64.h
 * @brief   W25Q64 8MB SPI Flash 驱动 (SPI2, CS=PB12)
 */
#ifndef BSP_W25Q64_H
#define BSP_W25Q64_H

#include <stdint.h>
#include <stdbool.h>
#include "app_types.h"
#include "main.h"

#ifdef __cplusplus
extern "C" {
#endif

#define W25Q64_PAGE_SIZE      256U
#define W25Q64_SECTOR_SIZE    4096U
#define W25Q64_TOTAL_SIZE     (8U * 1024U * 1024U)
#define W25Q64_JEDEC_ID       0x00EF4017U

bool     BSP_W25Q64_Init(void);
uint32_t BSP_W25Q64_ReadID(void);
bool     BSP_W25Q64_Read(uint32_t addr, uint8_t *buf, uint32_t len);
bool     BSP_W25Q64_EraseSector(uint32_t addr);
bool     BSP_W25Q64_WritePage(uint32_t addr, const uint8_t *buf, uint32_t len);
bool     BSP_W25Q64_WriteBuffer(uint32_t addr, const uint8_t *buf, uint32_t len);

#ifdef __cplusplus
}
#endif

#endif /* BSP_W25Q64_H */
