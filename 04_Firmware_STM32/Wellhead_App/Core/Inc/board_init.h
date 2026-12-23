/**
 * @file    board_init.h
 * @brief   Wellhead_App 板级外设初始化接口
 */
#ifndef BOARD_INIT_H
#define BOARD_INIT_H

#include "app_types.h"

#ifdef __cplusplus
extern "C" {
#endif

void Board_Init(void);
void SystemClock_Config(void);
void MX_GPIO_Init(void);
void MX_USART1_UART_Init(void);
void MX_USART2_UART_Init(void);
void MX_USART3_UART_Init(void);
void MX_SPI1_Init(void);
void MX_SPI2_Init(void);
void MX_SPI3_Init(void);
void MX_I2C1_Init(void);
void MX_I2C2_Init(void);
void MX_IWDG_Init(void);

#ifdef __cplusplus
}
#endif

#endif /* BOARD_INIT_H */
