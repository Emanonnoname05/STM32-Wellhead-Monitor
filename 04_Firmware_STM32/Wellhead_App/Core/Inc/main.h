/**
 * @file    main.h
 * @brief   Wellhead_App 全局外设引脚宏定义 (STM32F407VET6 LQFP100 零冲突分配)
 */
#ifndef __MAIN_H
#define __MAIN_H

#ifdef __cplusplus
extern "C" {
#endif

#include "stm32f4xx_hal.h"

/* ---------------- 通信与外设控制引脚 ---------------- */
/* ESP32-C3 WiFi (USART2: PA2/PA3) */
#define ESP32_EN_Pin           GPIO_PIN_4
#define ESP32_EN_GPIO_Port     GPIOA

/* RS485 SP3485 (USART3: PD8/PD9) */
#define RS485_DE_Pin           GPIO_PIN_10
#define RS485_DE_GPIO_Port     GPIOD

/* W5500 以太网 (SPI1: PA5/PA6/PA7) */
#define W5500_CS_Pin           GPIO_PIN_4
#define W5500_CS_GPIO_Port     GPIOC
#define W5500_RST_Pin          GPIO_PIN_5
#define W5500_RST_GPIO_Port    GPIOC
#define W5500_INT_Pin          GPIO_PIN_0
#define W5500_INT_GPIO_Port    GPIOB

/* W25Q64 外部 Flash (SPI2: PB13/PB14/PB15) */
#define W25Q64_CS_Pin          GPIO_PIN_12
#define W25Q64_CS_GPIO_Port    GPIOB

/* MAX31865 PT100 (SPI3: PC10/PC11/PC12, Mode 1) */
#define MAX31865_CS_Pin        GPIO_PIN_0
#define MAX31865_CS_GPIO_Port  GPIOD
#define MAX31865_DRDY_Pin      GPIO_PIN_1
#define MAX31865_DRDY_GPIO_Port GPIOD

/* ADS1115 Alert / 阀门限位 / 按键 */
#define ADS1115_ALRT_Pin       GPIO_PIN_2
#define ADS1115_ALRT_GPIO_Port GPIOE
#define VALVE_DI1_Pin          GPIO_PIN_3
#define VALVE_DI1_GPIO_Port    GPIOE
#define VALVE_DI2_Pin          GPIO_PIN_4
#define VALVE_DI2_GPIO_Port    GPIOE
#define KEY_PAGE_Pin           GPIO_PIN_5
#define KEY_PAGE_GPIO_Port     GPIOE
#define KEY_CFG_Pin            GPIO_PIN_6
#define KEY_CFG_GPIO_Port      GPIOE

/* ---------------- 声光指示输出 ---------------- */
#define BUZZER_Pin             GPIO_PIN_1
#define BUZZER_GPIO_Port       GPIOA

#define LED_RUN_Pin            GPIO_PIN_0
#define LED_RUN_GPIO_Port      GPIOC
#define LED_ETH_Pin            GPIO_PIN_1
#define LED_ETH_GPIO_Port      GPIOC
#define LED_WIFI_Pin           GPIO_PIN_2
#define LED_WIFI_GPIO_Port     GPIOC
#define LED_ALARM_Pin          GPIO_PIN_3
#define LED_ALARM_GPIO_Port    GPIOC

void Error_Handler(void);

#ifdef __cplusplus
}
#endif

#endif /* __MAIN_H */
