/**
 * @file    ota_downloader.h
 * @brief   基于 HTTP Range 断点续传的 OTA 固件下载与校验接口
 *          每片 2048 B 直写 W25Q64 EXT_FLASH_OTA_BASE，全包 IEEE CRC32 校验防变砖
 */
#ifndef OTA_DOWNLOADER_H
#define OTA_DOWNLOADER_H

#include <stdbool.h>
#include "app_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  OTA 进度与结果回调函数类型（与 MQTT_FormatAckJson 参数对齐）
 */
typedef void (*OtaProgressCb_t)(const char *type,
                                const char *cmd_id,
                                const char *status,
                                const char *msg,
                                int progress);

/**
 * @brief  执行一次完整的 OTA 断点续传下载、全包 CRC32 校验与元数据提交
 *         - 校验失败：写入 OTA_FLAG_REJECT，调用错误回调，保留旧固件不变，返回 false
 *         - 校验通过：写入 OTA_FLAG_READY，调用完成回调，延时后执行 NVIC_SystemReset() 交由 Bootloader 刷写
 * @param  cmd          已解析的 OTA 指令结构体指针
 * @param  progress_cb  进度/状态回调（可为 NULL）
 * @return true 校验通过即将复位，false 参数非法、网络中断或校验拒绝
 */
bool OTA_Execute(const OtaCmd_t *cmd, OtaProgressCb_t progress_cb);

#ifdef __cplusplus
}
#endif

#endif /* OTA_DOWNLOADER_H */
