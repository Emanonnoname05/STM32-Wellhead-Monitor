/**
 * @file    sys_config.h
 * @brief   系统掉电参数持久化管理接口 (存储于 W25Q64 EXT_FLASH_CFG_ADDR)
 *          使用 Magic + IEEE CRC32 双重校验防止掉电写半截损坏配置
 */
#ifndef SYS_CONFIG_H
#define SYS_CONFIG_H

#include <stdbool.h>
#include "app_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  填充默认系统配置到目标结构体（包含 magic 与 crc32 计算）
 * @param  cfg  输出配置结构体指针
 */
void SysConfig_LoadDefault(SysConfig_t *cfg);

/**
 * @brief  初始化系统配置模块：从外部 Flash 读取校验，若无效则写入默认参数
 * @return true 初始化成功，false Flash 读写失败（仍会加载默认参数到内存）
 */
bool SysConfig_Init(void);

/**
 * @brief  校验并保存配置到外部 Flash（自动计算 crc32、擦除 4KB 扇区、回写并更新 g_sys_cfg）
 * @param  cfg  待保存的新配置结构体指针
 * @return true 保存成功，false 参数非法或 Flash 操作失败
 */
bool SysConfig_Save(const SysConfig_t *cfg);

/**
 * @brief  线程安全地获取当前全局系统配置副本
 * @param  out  接收副本的目标结构体指针
 */
void SysConfig_GetCopy(SysConfig_t *out);

#ifdef __cplusplus
}
#endif

#endif /* SYS_CONFIG_H */
