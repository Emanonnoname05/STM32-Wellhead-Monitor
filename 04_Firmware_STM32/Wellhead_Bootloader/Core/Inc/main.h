/**
 * @file    main.h
 * @brief   Wellhead_Bootloader 引脚定义与全局函数声明
 */
#ifndef __MAIN_H
#define __MAIN_H

#ifdef __cplusplus
extern "C" {
#endif

#include "stm32f4xx_hal.h"

/* Bootloader 用到的外设引脚定义 */
#define W25Q64_CS_Pin        GPIO_PIN_12
#define W25Q64_CS_GPIO_Port  GPIOB

#define LED_RUN_Pin          GPIO_PIN_0
#define LED_RUN_GPIO_Port    GPIOC

#define UART1_TX_Pin         GPIO_PIN_9
#define UART1_RX_Pin         GPIO_PIN_10
#define UART1_GPIO_Port      GPIOA

#define SPI2_SCK_Pin         GPIO_PIN_13
#define SPI2_MISO_Pin        GPIO_PIN_14
#define SPI2_MOSI_Pin        GPIO_PIN_15
#define SPI2_GPIO_Port       GPIOB

void Error_Handler(void);
void Boot_Log(const char *msg);

#ifdef __cplusplus
}
#endif

#endif /* __MAIN_H */
