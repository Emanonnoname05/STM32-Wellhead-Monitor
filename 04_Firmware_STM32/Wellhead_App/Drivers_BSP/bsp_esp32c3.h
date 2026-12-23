/**
 * @file    bsp_esp32c3.h
 * @brief   ESP32-C3 WiFi AT 模组驱动 (USART2 + PA4 EN, 1024B ISR 环形缓冲)
 */
#ifndef BSP_ESP32C3_H
#define BSP_ESP32C3_H

#include <stdint.h>
#include <stdbool.h>
#include "app_types.h"
#include "main.h"

#ifdef __cplusplus
extern "C" {
#endif

void    BSP_ESP32_Init(void);
void    BSP_ESP32_IRQHandler(void);
void    BSP_ESP32_HardReset(void);
bool    BSP_ESP32_SendAT(const char *cmd, const char *expect, uint32_t timeout_ms);
bool    BSP_ESP32_ConnectWiFi(const char *ssid, const char *pass);
bool    BSP_ESP32_TcpConnect(const char *host, uint16_t port);
int32_t BSP_ESP32_TcpSend(const uint8_t *data, uint16_t len);
int32_t BSP_ESP32_TcpRecv(uint8_t *buf, uint16_t max_len, uint32_t timeout_ms);
void    BSP_ESP32_TcpClose(void);

#ifdef __cplusplus
}
#endif

#endif /* BSP_ESP32C3_H */
