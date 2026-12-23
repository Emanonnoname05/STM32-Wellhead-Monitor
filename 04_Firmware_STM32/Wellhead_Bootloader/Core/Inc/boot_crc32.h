/**
 * @file    boot_crc32.h
 * @brief   Standard IEEE 802.3 CRC32 (polynomial 0xEDB88320, reflected)
 */
#ifndef BOOT_CRC32_H
#define BOOT_CRC32_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

uint32_t boot_crc32_init(void);
uint32_t boot_crc32_update(uint32_t crc, const uint8_t *data, size_t len);
uint32_t boot_crc32_final(uint32_t crc);
uint32_t boot_crc32_calc(const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* BOOT_CRC32_H */
