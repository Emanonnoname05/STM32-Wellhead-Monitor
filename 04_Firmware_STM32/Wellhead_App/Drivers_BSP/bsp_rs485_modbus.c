/**
 * @file    bsp_rs485_modbus.c
 * @brief   RS485 Modbus RTU 主站驱动实现 (含 ORE 清除与 200ms 接收超时)
 */
#include "bsp_rs485_modbus.h"
#include "crc_utils.h"
#include <string.h>
#include <math.h>

#define RS485_RX_BUF_SIZE       128U
#define RS485_RX_TIMEOUT_MS     200U
#define RS485_FC03_RESP_LEN     9U

#define RS485_DE_TX()           HAL_GPIO_WritePin(RS485_DE_GPIO_Port, RS485_DE_Pin, GPIO_PIN_SET)
#define RS485_DE_RX()           HAL_GPIO_WritePin(RS485_DE_GPIO_Port, RS485_DE_Pin, GPIO_PIN_RESET)

static volatile uint8_t  s_rx_buf[RS485_RX_BUF_SIZE];
static volatile uint16_t s_rx_head = 0;
static volatile uint16_t s_rx_tail = 0;

static void rs485_flush_rx(void)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    s_rx_head = 0;
    s_rx_tail = 0;
    __set_PRIMASK(primask);
}

static bool rs485_pop_byte(uint8_t *out_byte)
{
    if (s_rx_head == s_rx_tail) {
        return false;
    }
    *out_byte = s_rx_buf[s_rx_tail];
    s_rx_tail = (uint16_t)((s_rx_tail + 1U) % RS485_RX_BUF_SIZE);
    return true;
}

static void rs485_delay_ms(uint32_t ms)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        vTaskDelay(pdMS_TO_TICKS(ms));
    } else {
        HAL_Delay(ms);
    }
}

void BSP_RS485_Init(void)
{
    RS485_DE_RX();
    rs485_flush_rx();
    __HAL_UART_CLEAR_OREFLAG(&huart3);
    __HAL_UART_ENABLE_IT(&huart3, UART_IT_RXNE);
}

void BSP_RS485_IRQHandler(void)
{
    uint32_t sr = huart3.Instance->SR;

    /* 发生溢出/帧/噪声/奇偶错误时按 STM32F4 手册顺序读 SR 再读 DR 清除 */
    if ((sr & (USART_SR_ORE | USART_SR_FE | USART_SR_NE | USART_SR_PE)) != 0U) {
        volatile uint32_t dummy = huart3.Instance->DR;
        (void)dummy;
    }

    if ((sr & USART_SR_RXNE) != 0U) {
        uint8_t ch = (uint8_t)(huart3.Instance->DR & 0xFFU);
        uint16_t next = (uint16_t)((s_rx_head + 1U) % RS485_RX_BUF_SIZE);
        if (next != s_rx_tail) {
            s_rx_buf[s_rx_head] = ch;
            s_rx_head = next;
        }
    }
}

bool BSP_RS485_ReadFlow(uint8_t slave_addr, float *out_flow_m3h)
{
    if (out_flow_m3h == NULL || slave_addr == 0U || slave_addr > 247U) {
        return false;
    }

    uint8_t req[8];
    req[0] = slave_addr;
    req[1] = 0x03U;  /* FC03: 读保持寄存器 */
    req[2] = 0x00U;  /* 起始地址高字节 */
    req[3] = 0x00U;  /* 起始地址低字节 */
    req[4] = 0x00U;  /* 寄存器数量高字节 */
    req[5] = 0x02U;  /* 读取 2 个寄存器 (4 字节) */
    uint16_t crc = CRC16_Modbus(req, 6);
    req[6] = (uint8_t)(crc & 0xFFU);
    req[7] = (uint8_t)((crc >> 8) & 0xFFU);

    rs485_flush_rx();
    __HAL_UART_CLEAR_OREFLAG(&huart3);

    /* 切发送方向并发送 8 字节请求帧 */
    RS485_DE_TX();
    HAL_StatusTypeDef st = HAL_UART_Transmit(&huart3, req, sizeof(req), 50);

    /* 等待最后一字节完全移出 (TC=1) 后再切回接收，避免截断末尾 CRC */
    uint32_t tc_start = HAL_GetTick();
    while (__HAL_UART_GET_FLAG(&huart3, UART_FLAG_TC) == RESET) {
        if ((HAL_GetTick() - tc_start) > 20U) {
            break;
        }
    }
    RS485_DE_RX();

    if (st != HAL_OK) {
        return false;
    }

    /* 等待 9 字节应答帧: [addr][03][04][b0][b1][b2][b3][crcL][crcH] */
    uint8_t resp[RS485_FC03_RESP_LEN];
    uint16_t idx = 0;
    uint32_t start = HAL_GetTick();

    while ((HAL_GetTick() - start) < RS485_RX_TIMEOUT_MS) {
        uint8_t ch = 0;
        if (rs485_pop_byte(&ch)) {
            if (idx == 0U && ch != slave_addr) {
                continue;
            }
            resp[idx++] = ch;
            if (idx >= RS485_FC03_RESP_LEN) {
                break;
            }
        } else {
            rs485_delay_ms(2);
        }
    }

    if (idx != RS485_FC03_RESP_LEN) {
        return false;
    }
    if (resp[0] != slave_addr || resp[1] != 0x03U || resp[2] != 0x04U) {
        return false;
    }

    uint16_t calc_crc = CRC16_Modbus(resp, 7);
    uint16_t recv_crc = (uint16_t)resp[7] | ((uint16_t)resp[8] << 8);
    if (calc_crc != recv_crc) {
        return false;
    }

    /* 优先按 IEEE754 大端浮点 (ABCD) 解析，若超出合理范围则回退 uint32/100.0 */
    uint32_t raw_u32 = ((uint32_t)resp[3] << 24) |
                       ((uint32_t)resp[4] << 16) |
                       ((uint32_t)resp[5] << 8)  |
                       ((uint32_t)resp[6]);
    float fval = 0.0f;
    memcpy(&fval, &raw_u32, sizeof(float));

    if (!isnan(fval) && !isinf(fval) && fval >= 0.0f && fval <= 100000.0f) {
        *out_flow_m3h = fval;
    } else {
        *out_flow_m3h = (float)raw_u32 * 0.01f;
    }
    return true;
}
