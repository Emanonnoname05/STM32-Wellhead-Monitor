/**
 * @file    bsp_esp32c3.c
 * @brief   ESP32-C3 AT 模组驱动实现 (1024B 环形缓冲 + +IPD 粘包/拆包解析)
 */
#include "bsp_esp32c3.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define ESP32_RX_RING_SIZE     1024U
#define ESP32_RESP_BUF_SIZE    512U
#define ESP32_TCP_CACHE_SIZE   512U

static volatile uint8_t  s_rx_ring[ESP32_RX_RING_SIZE];
static volatile uint16_t s_rx_head = 0;
static volatile uint16_t s_rx_tail = 0;

/* 用于 +IPD 载荷暂存，避免 MQTT 分次读取时丢字节 */
static uint8_t  s_ipd_cache[ESP32_TCP_CACHE_SIZE];
static uint16_t s_ipd_head = 0;
static uint16_t s_ipd_tail = 0;

static void esp_delay_ms(uint32_t ms)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        vTaskDelay(pdMS_TO_TICKS(ms));
    } else {
        HAL_Delay(ms);
    }
}

static void esp_flush_rx(void)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    s_rx_head = 0;
    s_rx_tail = 0;
    __set_PRIMASK(primask);
}

static void esp_flush_ipd(void)
{
    s_ipd_head = 0;
    s_ipd_tail = 0;
}

static bool esp_ring_pop(uint8_t *out_byte)
{
    if (s_rx_head == s_rx_tail) {
        return false;
    }
    *out_byte = s_rx_ring[s_rx_tail];
    s_rx_tail = (uint16_t)((s_rx_tail + 1U) % ESP32_RX_RING_SIZE);
    return true;
}

static uint16_t esp_ipd_avail(void)
{
    return (uint16_t)(s_ipd_head - s_ipd_tail);
}

static void esp_ipd_compact(void)
{
    if (s_ipd_tail == 0U) {
        return;
    }
    uint16_t rem = esp_ipd_avail();
    if (rem > 0U) {
        memmove(s_ipd_cache, &s_ipd_cache[s_ipd_tail], rem);
    }
    s_ipd_tail = 0;
    s_ipd_head = rem;
}

static void esp_uart_send(const uint8_t *data, uint16_t len)
{
    (void)HAL_UART_Transmit(&huart2, (uint8_t *)data, len, 200);
}

static bool esp_wait_str(const char *expect, uint32_t timeout_ms)
{
    char resp[ESP32_RESP_BUF_SIZE];
    uint16_t idx = 0;
    uint32_t start = HAL_GetTick();
    resp[0] = '\0';

    while ((HAL_GetTick() - start) < timeout_ms) {
        uint8_t ch = 0;
        if (esp_ring_pop(&ch)) {
            if (idx < (ESP32_RESP_BUF_SIZE - 1U)) {
                resp[idx++] = (char)ch;
                resp[idx] = '\0';
            } else {
                /* 窗口滑动保留后半段，防止超长响应错过关键字 */
                memmove(resp, &resp[128], idx - 128U);
                idx -= 128U;
                resp[idx++] = (char)ch;
                resp[idx] = '\0';
            }

            if (expect != NULL && strstr(resp, expect) != NULL) {
                return true;
            }
            if (strstr(resp, "ERROR\r\n") != NULL || strstr(resp, "FAIL\r\n") != NULL) {
                return false;
            }
        } else {
            esp_delay_ms(2);
        }
    }
    return false;
}

void BSP_ESP32_Init(void)
{
    esp_flush_rx();
    esp_flush_ipd();
    HAL_GPIO_WritePin(ESP32_EN_GPIO_Port, ESP32_EN_Pin, GPIO_PIN_SET);
    __HAL_UART_CLEAR_OREFLAG(&huart2);
    __HAL_UART_ENABLE_IT(&huart2, UART_IT_RXNE);
}

void BSP_ESP32_IRQHandler(void)
{
    uint32_t sr = huart2.Instance->SR;

    /* 发生溢出/帧/噪声/奇偶错误时按 STM32F4 顺序读 SR 再读 DR 清除 */
    if ((sr & (USART_SR_ORE | USART_SR_FE | USART_SR_NE | USART_SR_PE)) != 0U) {
        volatile uint32_t dummy = huart2.Instance->DR;
        (void)dummy;
    }

    if ((sr & USART_SR_RXNE) != 0U) {
        uint8_t ch = (uint8_t)(huart2.Instance->DR & 0xFFU);
        uint16_t next = (uint16_t)((s_rx_head + 1U) % ESP32_RX_RING_SIZE);
        if (next != s_rx_tail) {
            s_rx_ring[s_rx_head] = ch;
            s_rx_head = next;
        }
    }
}

void BSP_ESP32_HardReset(void)
{
    HAL_GPIO_WritePin(ESP32_EN_GPIO_Port, ESP32_EN_Pin, GPIO_PIN_RESET);
    esp_delay_ms(200);
    esp_flush_rx();
    esp_flush_ipd();
    HAL_GPIO_WritePin(ESP32_EN_GPIO_Port, ESP32_EN_Pin, GPIO_PIN_SET);
    esp_delay_ms(1200);
    (void)BSP_ESP32_SendAT("ATE0", "OK", 1000);
}

bool BSP_ESP32_SendAT(const char *cmd, const char *expect, uint32_t timeout_ms)
{
    if (cmd == NULL) {
        return false;
    }
    esp_flush_rx();
    esp_uart_send((const uint8_t *)cmd, (uint16_t)strlen(cmd));
    esp_uart_send((const uint8_t *)"\r\n", 2);
    return esp_wait_str((expect != NULL) ? expect : "OK", timeout_ms);
}

bool BSP_ESP32_ConnectWiFi(const char *ssid, const char *pass)
{
    if (ssid == NULL || ssid[0] == '\0') {
        return false;
    }
    if (!BSP_ESP32_SendAT("AT", "OK", 1000)) {
        return false;
    }
    (void)BSP_ESP32_SendAT("ATE0", "OK", 1000);
    if (!BSP_ESP32_SendAT("AT+CWMODE=1", "OK", 1500)) {
        return false;
    }

    char cmd[128];
    snprintf(cmd, sizeof(cmd), "AT+CWJAP=\"%s\",\"%s\"", ssid, (pass != NULL) ? pass : "");
    return BSP_ESP32_SendAT(cmd, "WIFI GOT IP", 15000);
}

bool BSP_ESP32_TcpConnect(const char *host, uint16_t port)
{
    if (host == NULL || host[0] == '\0' || port == 0U) {
        return false;
    }
    esp_flush_ipd();
    (void)BSP_ESP32_SendAT("AT+CIPCLOSE", "OK", 500);

    char cmd[128];
    snprintf(cmd, sizeof(cmd), "AT+CIPSTART=\"TCP\",\"%s\",%u", host, (unsigned)port);
    return BSP_ESP32_SendAT(cmd, "CONNECT", 8000);
}

int32_t BSP_ESP32_TcpSend(const uint8_t *data, uint16_t len)
{
    if (data == NULL || len == 0U) {
        return -1;
    }

    char cmd[32];
    snprintf(cmd, sizeof(cmd), "AT+CIPSEND=%u", (unsigned)len);
    esp_flush_rx();
    esp_uart_send((const uint8_t *)cmd, (uint16_t)strlen(cmd));
    esp_uart_send((const uint8_t *)"\r\n", 2);

    if (!esp_wait_str(">", 2000)) {
        return -1;
    }

    esp_uart_send(data, len);
    if (!esp_wait_str("SEND OK", 5000)) {
        return -1;
    }
    return (int32_t)len;
}

int32_t BSP_ESP32_TcpRecv(uint8_t *buf, uint16_t max_len, uint32_t timeout_ms)
{
    if (buf == NULL || max_len == 0U) {
        return -1;
    }

    /* 先消费暂存缓冲里的剩余字节 */
    if (esp_ipd_avail() > 0U) {
        uint16_t n = esp_ipd_avail();
        if (n > max_len) n = max_len;
        memcpy(buf, &s_ipd_cache[s_ipd_tail], n);
        s_ipd_tail += n;
        if (s_ipd_tail == s_ipd_head) {
            esp_flush_ipd();
        }
        return (int32_t)n;
    }

    /* 扫描 "+IPD,<len>:<payload>" 帧 */
    static const char ipd_tag[] = "+IPD,";
    uint8_t match_idx = 0;
    char len_str[8];
    uint8_t len_idx = 0;
    bool in_len = false;
    uint32_t start = HAL_GetTick();

    while ((HAL_GetTick() - start) < timeout_ms) {
        uint8_t ch = 0;
        if (!esp_ring_pop(&ch)) {
            esp_delay_ms(2);
            continue;
        }

        if (!in_len) {
            if (ch == (uint8_t)ipd_tag[match_idx]) {
                match_idx++;
                if (match_idx == 5U) {
                    in_len = true;
                    len_idx = 0;
                }
            } else {
                match_idx = (ch == (uint8_t)ipd_tag[0]) ? 1U : 0U;
            }
        } else {
            if (ch == ':') {
                len_str[len_idx] = '\0';
                uint16_t pkt_len = (uint16_t)atoi(len_str);
                uint16_t copied = 0;
                esp_ipd_compact();

                uint32_t data_start = HAL_GetTick();
                while (pkt_len > 0U && (HAL_GetTick() - data_start) < 500U) {
                    uint8_t d = 0;
                    if (esp_ring_pop(&d)) {
                        if (copied < max_len) {
                            buf[copied++] = d;
                        } else if (s_ipd_head < ESP32_TCP_CACHE_SIZE) {
                            s_ipd_cache[s_ipd_head++] = d;
                        }
                        pkt_len--;
                    } else {
                        esp_delay_ms(1);
                    }
                }
                return (int32_t)copied;
            } else if (ch >= '0' && ch <= '9' && len_idx < (sizeof(len_str) - 1U)) {
                len_str[len_idx++] = (char)ch;
            } else {
                in_len = false;
                match_idx = 0;
            }
        }
    }

    return 0;
}

void BSP_ESP32_TcpClose(void)
{
    esp_flush_ipd();
    (void)BSP_ESP32_SendAT("AT+CIPCLOSE", "OK", 1000);
}
