/**
 * @file    shared_flash_map.h
 * @brief   STM32F407VET6 内部 Flash 与 W25Q64 外部 Flash 统一分区契约
 *          Bootloader 与 App 工程共同包含此头文件，确保地址与元数据完全一致
 */
#ifndef SHARED_FLASH_MAP_H
#define SHARED_FLASH_MAP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * 1. STM32F407VET6 内部 Flash 分区（总计 512 KB: 0x08000000 ~ 0x0807FFFF）
 *    Sector 0~1 (32 KB) : Bootloader（固化不覆盖）
 *    Sector 2~7 (480 KB): App 主程序
 * ========================================================================= */
#define INT_FLASH_BOOT_ADDR       0x08000000U
#define INT_FLASH_BOOT_SIZE       (32U * 1024U)     /* 0x00008000 (32 KB) */

#define INT_FLASH_APP_ADDR        0x08008000U
#define INT_FLASH_APP_MAX_SIZE    (480U * 1024U)    /* 0x00078000 (480 KB) */
#define INT_FLASH_END_ADDR        0x08080000U

/* =========================================================================
 * 2. W25Q64 外部 SPI Flash 分区（总计 8 MB: 0x00000000 ~ 0x007FFFFF）
 *    按 4 KB 扇区对齐，避免擦写互相干扰
 * ========================================================================= */
#define W25Q64_TOTAL_SIZE         (8U * 1024U * 1024U)
#define W25Q64_SECTOR_SIZE        4096U
#define W25Q64_PAGE_SIZE          256U

/* 断网数据环形缓存区: 4 MB (65536 条 x 64 B) */
#define EXT_FLASH_CACHE_BASE      0x00000000U
#define EXT_FLASH_CACHE_SIZE      (4U * 1024U * 1024U)
#define EXT_FLASH_CACHE_REC_SIZE  64U
#define EXT_FLASH_CACHE_CAPACITY  (EXT_FLASH_CACHE_SIZE / EXT_FLASH_CACHE_REC_SIZE)

/* 环形队列读写指针元数据扇区: 4 KB */
#define EXT_FLASH_CACHE_META_ADDR 0x00400000U
#define EXT_FLASH_CACHE_META_SIZE 4096U

/* 系统掉电参数区: 4 KB */
#define EXT_FLASH_CFG_ADDR        0x00401000U
#define EXT_FLASH_CFG_SIZE        4096U

/* OTA 新固件下载暂存区: 512 KB (与内部 App 480 KB 对应并留余量) */
#define EXT_FLASH_OTA_BASE        0x00700000U
#define EXT_FLASH_OTA_MAX_SIZE    (512U * 1024U)

/* OTA 升级标志与元数据扇区: 4 KB */
#define EXT_FLASH_OTA_META_ADDR   0x007FF000U
#define EXT_FLASH_OTA_META_SIZE   4096U

/* =========================================================================
 * 3. OTA 升级标志与元数据结构体 (Bootloader 与 App 共用)
 * ========================================================================= */
#define OTA_META_MAGIC            0x4F544131U       /* ASCII "OTA1" */

#define OTA_FLAG_IDLE             0U
#define OTA_FLAG_READY            1U                /* 下载完成且 CRC32 校验通过，待 Bootloader 刷写 */
#define OTA_FLAG_DONE             2U                /* Bootloader 刷写并验证成功 */
#define OTA_FLAG_REJECT           3U                /* 校验失败，已拒刷防变砖 */

typedef struct __attribute__((packed)) {
    uint32_t magic;            /* 固定为 OTA_META_MAGIC */
    uint32_t flag;             /* OTA_FLAG_xxx */
    uint32_t fw_size;          /* 固件字节数 (<= INT_FLASH_APP_MAX_SIZE) */
    uint32_t fw_crc32;         /* 固件整包 IEEE CRC32 */
    uint32_t dl_offset;        /* 断点续传已下载字节偏移 */
    char     version[16];      /* 目标版本号字符串，如 "v1.1.0" */
    uint32_t meta_crc32;       /* 前面字段的 CRC32，防止掉电写半截 */
} OtaMeta_t;

#ifdef __cplusplus
}
#endif

#endif /* SHARED_FLASH_MAP_H */
