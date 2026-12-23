/**
 * @file    ring_cache.h
 * @brief   W25Q64 外部 Flash 4MB 断网环形缓存队列接口
 *          总容量: 65,536 条 x 64 B 定长 WellRecord_t，元数据存于 EXT_FLASH_CACHE_META_ADDR
 */
#ifndef RING_CACHE_H
#define RING_CACHE_H

#include <stdbool.h>
#include <stdint.h>
#include "app_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  初始化环形缓存队列：读取并校验元数据扇区，恢复读写指针与计数并同步 g_cache_count
 * @return true 初始化完成（含首次空队列重置），false 互斥锁超时
 */
bool RingCache_Init(void);

/**
 * @brief  向环形缓存写入一条 64B 记录（自动计算 CRC16、扇区边界擦除、满队列覆盖最旧扇区）
 * @param  rec  待写入记录指针（内部会复制并填入 crc16）
 * @return true 写入成功，false 参数非法或 Flash 锁获取失败
 */
bool RingCache_Push(const WellRecord_t *rec);

/**
 * @brief  从环形缓存弹出最旧一条记录并校验 CRC16
 * @param  out_rec  输出记录指针
 * @return true 成功读取到有效记录，false 队列为空或参数非法
 */
bool RingCache_Pop(WellRecord_t *out_rec);

/**
 * @brief  获取当前待补传记录总数
 * @return 缓存记录条数 (0 ~ EXT_FLASH_CACHE_CAPACITY)
 */
uint32_t RingCache_Count(void);

#ifdef __cplusplus
}
#endif

#endif /* RING_CACHE_H */
