/**
 * @file    ring_cache.c
 * @brief   W25Q64 外部 Flash 4MB 断网环形缓存队列实现
 *          每 4KB 扇区存放 64 条 64B 记录，周期性持久化读写指针元数据以延长 Flash 寿命
 */
#include "ring_cache.h"
#include "crc_utils.h"
#include "shared_flash_map.h"
#include "bsp_w25q64.h"
#include <stddef.h>
#include <string.h>

#define CACHE_META_MAGIC            0x43414348U  /* ASCII "CACH" */
#define CACHE_RECS_PER_SECTOR       (W25Q64_SECTOR_SIZE / EXT_FLASH_CACHE_REC_SIZE)
#define CACHE_META_FLUSH_INTERVAL   16U          /* 每 16 次操作持久化一次元数据 */

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint32_t write_idx;
    uint32_t read_idx;
    uint32_t count;
    uint32_t crc32;
} CacheMeta_t;

static uint32_t s_write_idx   = 0U;
static uint32_t s_read_idx    = 0U;
static uint32_t s_count       = 0U;
static uint32_t s_dirty_ops   = 0U;
static bool     s_initialized = false;

static bool lock_flash(void)
{
    if (g_flash_mutex != NULL) {
        return (xSemaphoreTake(g_flash_mutex, pdMS_TO_TICKS(2000U)) == pdTRUE);
    }
    return true;
}

static void unlock_flash(void)
{
    if (g_flash_mutex != NULL) {
        (void)xSemaphoreGive(g_flash_mutex);
    }
}

static uint32_t cache_meta_crc(const CacheMeta_t *m)
{
    return CRC32_Calc((const uint8_t *)m, (uint32_t)offsetof(CacheMeta_t, crc32));
}

static void cache_save_meta_locked(void)
{
    CacheMeta_t meta;
    meta.magic     = CACHE_META_MAGIC;
    meta.write_idx = s_write_idx;
    meta.read_idx  = s_read_idx;
    meta.count     = s_count;
    meta.crc32     = cache_meta_crc(&meta);

    BSP_W25Q64_EraseSector(EXT_FLASH_CACHE_META_ADDR);
    BSP_W25Q64_WriteBuffer(EXT_FLASH_CACHE_META_ADDR, (const uint8_t *)&meta, (uint32_t)sizeof(CacheMeta_t));
    s_dirty_ops = 0U;
}

static uint32_t cache_idx_to_addr(uint32_t idx)
{
    return EXT_FLASH_CACHE_BASE + (idx * EXT_FLASH_CACHE_REC_SIZE);
}

static bool cache_verify_rec(const WellRecord_t *rec)
{
    uint16_t expected = CRC16_Modbus((const uint8_t *)rec, (uint32_t)offsetof(WellRecord_t, crc16));
    return (rec->crc16 == expected);
}

bool RingCache_Init(void)
{
    CacheMeta_t meta;
    memset(&meta, 0, sizeof(meta));

    if (!lock_flash()) {
        return false;
    }

    BSP_W25Q64_Read(EXT_FLASH_CACHE_META_ADDR, (uint8_t *)&meta, (uint32_t)sizeof(CacheMeta_t));

    if (meta.magic == CACHE_META_MAGIC &&
        meta.crc32 == cache_meta_crc(&meta) &&
        meta.write_idx < EXT_FLASH_CACHE_CAPACITY &&
        meta.read_idx < EXT_FLASH_CACHE_CAPACITY &&
        meta.count <= EXT_FLASH_CACHE_CAPACITY) {
        s_write_idx = meta.write_idx;
        s_read_idx  = meta.read_idx;
        s_count     = meta.count;
        App_Log("[CACHE] 元数据恢复成功: count=%lu wr=%lu rd=%lu",
                (unsigned long)s_count, (unsigned long)s_write_idx, (unsigned long)s_read_idx);
    } else {
        s_write_idx = 0U;
        s_read_idx  = 0U;
        s_count     = 0U;
        cache_save_meta_locked();
        App_Log("[CACHE] 元数据无效或首次启动，已重置为空队列");
    }

    s_dirty_ops   = 0U;
    s_initialized = true;
    g_cache_count = s_count;
    unlock_flash();
    return true;
}

bool RingCache_Push(const WellRecord_t *rec)
{
    WellRecord_t tmp;
    uint32_t     addr;
    uint32_t     sector_base_idx;
    bool         force_save = false;

    if (rec == NULL) {
        return false;
    }
    if (!s_initialized) {
        (void)RingCache_Init();
    }

    memcpy(&tmp, rec, sizeof(WellRecord_t));
    tmp.crc16 = CRC16_Modbus((const uint8_t *)&tmp, (uint32_t)offsetof(WellRecord_t, crc16));

    if (!lock_flash()) {
        return false;
    }

    addr = cache_idx_to_addr(s_write_idx);

    /* 位于 4KB 扇区起始边界时先擦除整个扇区 */
    if ((addr % W25Q64_SECTOR_SIZE) == 0U) {
        BSP_W25Q64_EraseSector(addr);

        /* 若队满回绕且读指针恰好落入将被擦除的扇区，则整扇区推进 read_idx，防止读到 0xFF */
        if (s_count > 0U) {
            sector_base_idx = s_write_idx;
            if (s_read_idx >= sector_base_idx &&
                s_read_idx < (sector_base_idx + CACHE_RECS_PER_SECTOR)) {
                uint32_t dropped = (sector_base_idx + CACHE_RECS_PER_SECTOR) - s_read_idx;
                if (dropped > s_count) {
                    dropped = s_count;
                }
                s_read_idx = (sector_base_idx + CACHE_RECS_PER_SECTOR) % EXT_FLASH_CACHE_CAPACITY;
                s_count -= dropped;
                force_save = true;
            }
        }
    }

    BSP_W25Q64_WriteBuffer(addr, (const uint8_t *)&tmp, (uint32_t)sizeof(WellRecord_t));

    if (s_count == 0U) {
        force_save = true;
    }

    s_write_idx = (s_write_idx + 1U) % EXT_FLASH_CACHE_CAPACITY;
    if (s_count < EXT_FLASH_CACHE_CAPACITY) {
        s_count++;
    } else {
        /* 兜底保护：计数已满则同步推进读指针覆盖最旧一条 */
        s_read_idx = (s_read_idx + 1U) % EXT_FLASH_CACHE_CAPACITY;
    }

    g_cache_count = s_count;
    s_dirty_ops++;
    if (force_save || s_dirty_ops >= CACHE_META_FLUSH_INTERVAL) {
        cache_save_meta_locked();
    }

    unlock_flash();
    return true;
}

bool RingCache_Pop(WellRecord_t *out_rec)
{
    uint32_t addr;
    bool     valid = false;
    uint32_t tried = 0U;

    if (out_rec == NULL) {
        return false;
    }
    if (!s_initialized) {
        (void)RingCache_Init();
    }

    if (!lock_flash()) {
        return false;
    }

    /* 最多跳过少量损坏记录，直到找到 CRC16 有效的记录或队列为空 */
    while (s_count > 0U && tried < CACHE_RECS_PER_SECTOR) {
        addr = cache_idx_to_addr(s_read_idx);
        BSP_W25Q64_Read(addr, (uint8_t *)out_rec, (uint32_t)sizeof(WellRecord_t));

        s_read_idx = (s_read_idx + 1U) % EXT_FLASH_CACHE_CAPACITY;
        s_count--;
        s_dirty_ops++;
        tried++;

        if (cache_verify_rec(out_rec)) {
            valid = true;
            break;
        }
        App_Log("[CACHE] 跳过 CRC16 校验失败的损坏记录 (rd=%lu)", (unsigned long)s_read_idx);
    }

    g_cache_count = s_count;
    if (s_count == 0U || s_dirty_ops >= CACHE_META_FLUSH_INTERVAL) {
        cache_save_meta_locked();
    }

    unlock_flash();
    return valid;
}

uint32_t RingCache_Count(void)
{
    return s_count;
}
