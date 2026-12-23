/**
 * @file    bsp_rs485_modbus.h
 * @brief   RS485 Modbus RTU 主站驱动 (USART3 + PD10 DE)
 */
#ifndef BSP_RS485_MODBUS_H
#define BSP_RS485_MODBUS_H

#include <stdint.h>
#include <stdbool.h>
#include "app_types.h"
#include "main.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  初始化 RS485 为接收模式并开启 USART3 RXNE 中断
 */
void BSP_RS485_Init(void);

/**
 * @brief  USART3 中断服务入口 (须在 USART3_IRQHandler 中调用)
 *         处理 RXNE 环形缓冲写入并清除 ORE/FE/NE/PE 溢出错误标志
 */
void BSP_RS485_IRQHandler(void);

/**
 * @brief  使用 Modbus FC03 读取从站 0x0000 起的 2 个保持寄存器并解析流量 (m3/h)
 * @param  slave_addr   从站地址 (1~247)
 * @param  out_flow_m3h 输出流量值 (m3/h)
 * @return true=通信与 CRC 校验成功, false=超时或校验失败
 */
bool BSP_RS485_ReadFlow(uint8_t slave_addr, float *out_flow_m3h);

#ifdef __cplusplus
}
#endif

#endif /* BSP_RS485_MODBUS_H */
