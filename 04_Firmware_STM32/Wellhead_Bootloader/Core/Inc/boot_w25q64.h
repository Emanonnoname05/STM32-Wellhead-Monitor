/**
 * @file    boot_w25q64.h
 * @brief   Minimal SPI2 W25Q64 NOR Flash driver for Wellhead_Bootloader
 */
#ifndef BOOT_W25Q64_H
#define BOOT_W25Q64_H

#include "stm32f4xx_hal.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

bool     boot_w25q64_init(SPI_HandleTypeDef *hspi);
uint32_t boot_w25q64_read_id(void);
bool     boot_w25q64_read_buffer(uint32_t addr, uint8_t *buf, size_t len);
bool     boot_w25q64_erase_sector_4k(uint32_t addr);
bool     boot_w25q64_write_page(uint32_t addr, const uint8_t *buf, size_t len);
bool     boot_w25q64_write_buffer(uint32_t addr, const uint8_t *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* BOOT_W25Q64_H */
