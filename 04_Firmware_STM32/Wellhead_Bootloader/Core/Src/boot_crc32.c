/**
 * @file    boot_crc32.c
 * @brief   Standard IEEE 802.3 CRC32 implementation (compact bit-by-bit, flash-friendly)
 */
#include "boot_crc32.h"

#define CRC32_POLY_REFLECTED  0xEDB88320U

uint32_t boot_crc32_init(void)
{
    return 0xFFFFFFFFU;
}

uint32_t boot_crc32_update(uint32_t crc, const uint8_t *data, size_t len)
{
    if (data == NULL) {
        return crc;
    }

    for (size_t i = 0U; i < len; i++) {
        crc ^= (uint32_t)data[i];
        for (uint8_t b = 0U; b < 8U; b++) {
            if ((crc & 1U) != 0U) {
                crc = (crc >> 1) ^ CRC32_POLY_REFLECTED;
            } else {
                crc >>= 1;
            }
        }
    }
    return crc;
}

uint32_t boot_crc32_final(uint32_t crc)
{
    return crc ^ 0xFFFFFFFFU;
}

uint32_t boot_crc32_calc(const uint8_t *data, size_t len)
{
    uint32_t crc = boot_crc32_init();
    crc = boot_crc32_update(crc, data, len);
    return boot_crc32_final(crc);
}
