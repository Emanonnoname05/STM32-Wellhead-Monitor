/**
 * @file    crc_utils.h
 * @brief   CRC16-Modbus 与 IEEE 802.3 CRC32 校验工具接口
 *          全静态无动态内存分配，兼容 Python zlib.crc32 校验结果
 */
#ifndef CRC_UTILS_H
#define CRC_UTILS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  计算 Modbus RTU 标准 CRC16 校验值 (初值 0xFFFF, 反射多项式 0xA001)
 * @param  data  待校验数据指针
 * @param  len   数据字节长度
 * @return 16 位 CRC 校验值（小端低字节在前）
 */
uint16_t CRC16_Modbus(const uint8_t *data, uint32_t len);

/**
 * @brief  初始化流式 IEEE 802.3 CRC32 状态值
 * @return 初始状态 0xFFFFFFFFU
 */
uint32_t CRC32_Init(void);

/**
 * @brief  流式更新 IEEE 802.3 CRC32 状态值 (多项式 0xEDB88320U)
 * @param  crc   上一阶段返回的 CRC 状态
 * @param  data  本次输入数据指针
 * @param  len   本次输入字节数
 * @return 更新后的中间 CRC 状态
 */
uint32_t CRC32_Update(uint32_t crc, const uint8_t *data, uint32_t len);

/**
 * @brief  结束流式 CRC32 计算并执行最终异或
 * @param  crc  CRC32_Update 返回的中间状态
 * @return 最终 32 位 IEEE CRC32 值（与 Python zlib.crc32 一致）
 */
uint32_t CRC32_Final(uint32_t crc);

/**
 * @brief  一次性计算缓冲区 IEEE 802.3 CRC32 校验值
 * @param  data  待校验数据指针
 * @param  len   数据字节长度
 * @return 最终 32 位 IEEE CRC32 值
 */
uint32_t CRC32_Calc(const uint8_t *data, uint32_t len);

#ifdef __cplusplus
}
#endif

#endif /* CRC_UTILS_H */
