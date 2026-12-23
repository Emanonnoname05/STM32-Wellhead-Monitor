/**
 * @file    bsp_w5500.h
 * @brief   W5500 硬件协议栈寄存器级驱动 (SPI1, Socket 0 TCP 客户端，零第三方库依赖)
 */
#ifndef BSP_W5500_H
#define BSP_W5500_H

#include <stdint.h>
#include <stdbool.h>
#include "app_types.h"
#include "main.h"

#ifdef __cplusplus
extern "C" {
#endif

bool    BSP_W5500_Init(void);
bool    BSP_W5500_IsPhyLinkUp(void);
void    BSP_W5500_SetStaticNet(const uint8_t ip[4], const uint8_t gw[4],
                               const uint8_t mask[4], const uint8_t mac[6]);
bool    BSP_W5500_TcpConnect(const uint8_t ip[4], uint16_t port, uint32_t timeout_ms);
int32_t BSP_W5500_TcpSend(const uint8_t *data, uint16_t len);
int32_t BSP_W5500_TcpRecv(uint8_t *buf, uint16_t max_len, uint32_t timeout_ms);
void    BSP_W5500_TcpClose(void);

#ifdef __cplusplus
}
#endif

#endif /* BSP_W5500_H */
