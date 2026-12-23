/**
 * @file    net_manager.h
 * @brief   双链路统一传输抽象层接口 (W5500 以太网主链路 + ESP32-C3 WiFi 备链路)
 *          对外屏蔽底层 SPI/UART 差异，支持网线拔出自动无缝切换与模块硬复位恢复
 */
#ifndef NET_MANAGER_H
#define NET_MANAGER_H

#include <stdbool.h>
#include <stdint.h>
#include "app_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  初始化双链路网络管理器（重置状态机与故障计数器）
 */
void NetMgr_Init(void);

/**
 * @brief  确保当前存在可用 TCP 连接（优先以太网，失败自动降级 WiFi，连续 3 次 WiFi 失败硬复位）
 * @param  broker_ip  目标服务器 IPv4 字符串，如 "192.168.1.100"
 * @param  port       目标 TCP 端口，如 1883
 * @return 当前有效链路状态: NET_LINK_ETH / NET_LINK_WIFI / NET_LINK_OFFLINE
 */
NetLinkState_t NetMgr_EnsureConnected(const char *broker_ip, uint16_t port);

/**
 * @brief  通过当前活跃链路发送 TCP 字节流
 * @param  data  待发送数据缓冲区指针
 * @param  len   发送字节数
 * @return true 发送成功，false 离线或发送失败（失败会自动标记离线）
 */
bool NetMgr_Send(const uint8_t *data, uint16_t len);

/**
 * @brief  从当前活跃链路接收 TCP 字节流
 * @param  buf         接收缓冲区指针
 * @param  max_len     最大可接收字节数
 * @param  timeout_ms  超时时间 (ms)
 * @return >0 实际接收字节数，0 超时无数据，<0 链路断开或错误
 */
int NetMgr_Recv(uint8_t *buf, uint16_t max_len, uint32_t timeout_ms);

/**
 * @brief  主动关闭当前活跃 TCP 连接并置状态为离线
 */
void NetMgr_Close(void);

/**
 * @brief  获取当前活跃链路状态
 * @return NetLinkState_t
 */
NetLinkState_t NetMgr_GetState(void);

#ifdef __cplusplus
}
#endif

#endif /* NET_MANAGER_H */
