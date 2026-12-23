/**
 * @file    app_types.h
 * @brief   Wellhead_App 全局数据结构、状态枚举、RTOS 句柄与外设 extern 声明
 */
#ifndef APP_TYPES_H
#define APP_TYPES_H

#include <stdint.h>
#include <stdbool.h>
#include "stm32f4xx_hal.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "event_groups.h"
#include "shared_flash_map.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FW_VERSION_STR            "v1.0.0"
#define NODE_ID_STR               "node01"

/* =========================================================================
 * 1. 业务状态枚举
 * ========================================================================= */
typedef enum {
    NET_LINK_OFFLINE = 0,
    NET_LINK_ETH     = 1,
    NET_LINK_WIFI    = 2
} NetLinkState_t;

typedef enum {
    PRESS_FAULT_NORMAL = 0,
    PRESS_FAULT_OPEN   = 1,   /* < 2 mA 传感器断线 */
    PRESS_FAULT_SHORT  = 2    /* > 22 mA 线路短路 */
} PressureFault_t;

typedef enum {
    TEMP_FAULT_NORMAL = 0,
    TEMP_FAULT_OPEN   = 1     /* PT100 探头开路或芯片故障 */
} TempFault_t;

/* =========================================================================
 * 2. 64 字节定长采集记录 (RAM 传输与 W25Q64 环形队列存储共用)
 * ========================================================================= */
typedef struct __attribute__((packed)) {
    uint32_t ts;              /* Unix 秒级时间戳 (DS3231 RTC) */
    float    pressure_mpa;    /* 井口压力 (MPa) */
    float    pressure_ma;     /* 4~20mA 回路电流 (mA) */
    float    temp_c;          /* 管线温度 (℃) */
    float    flow_m3h;        /* RS485 仪表流量 (m3/h) */
    uint32_t uptime_s;        /* 系统运行时长 (s) */
    uint16_t free_heap_kb10;  /* 剩余堆内存 * 10 (KB) */
    uint16_t cache_count;     /* 当时待补传记录数 */
    uint8_t  valve;           /* 阀门状态: 1=OPEN, 0=CLOSE */
    uint8_t  pressure_fault;  /* PressureFault_t */
    uint8_t  temp_fault;      /* TempFault_t */
    uint8_t  rs485_ok;        /* 1=通信正常, 0=超时 */
    uint8_t  link;            /* NetLinkState_t */
    uint8_t  history;         /* 1=离线补传帧, 0=实时帧 */
    uint8_t  reserved[28];    /* 对齐填充至 64 字节 */
    uint16_t crc16;           /* 前 62 字节 CRC16-Modbus 校验 */
} WellRecord_t;

_Static_assert(sizeof(WellRecord_t) == 64U, "WellRecord_t must be exactly 64 bytes");

/* =========================================================================
 * 3. 系统掉电参数结构体 (存于 W25Q64 0x00401000 扇区)
 * ========================================================================= */
#define SYS_CFG_MAGIC             0xA55A1234U

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t period_sec;          /* 上报周期 1~60 s */
    uint16_t broker_port;         /* MQTT 端口 (默认 1883) */
    float    pressure_high_mpa;   /* 高压告警阈值 */
    float    temp_high_c;         /* 高温告警阈值 */
    uint8_t  modbus_addr;         /* RS485 从站地址 1~247 */
    uint8_t  reserved[3];
    float    press_k;             /* 两点标定斜率 k */
    float    press_b;             /* 两点标定截距 b */
    char     wifi_ssid[32];
    char     wifi_pass[32];
    char     broker_ip[24];
    uint32_t crc32;               /* 前面所有字段 IEEE CRC32 */
} SysConfig_t;

/* =========================================================================
 * 4. 下行 OTA 指令结构体
 * ========================================================================= */
typedef struct {
    char     cmd_id[24];
    char     version[16];
    char     url[128];
    uint32_t size;
    char     crc32_hex[12];
} OtaCmd_t;

/* =========================================================================
 * 5. 看门狗多任务签到标志位 (EventGroup)
 * ========================================================================= */
#define WDG_BIT_SENSOR            (1U << 0)
#define WDG_BIT_COMM              (1U << 1)
#define WDG_BIT_UI                (1U << 2)
#define WDG_BIT_ALL               (WDG_BIT_SENSOR | WDG_BIT_COMM | WDG_BIT_UI)

/* =========================================================================
 * 6. 外设句柄与全局 RTOS 对象 extern 声明 (由 board_init.c / main.c 定义)
 * ========================================================================= */
extern UART_HandleTypeDef  huart1;   /* 调试串口 PA9/PA10 */
extern UART_HandleTypeDef  huart2;   /* ESP32-C3 WiFi PA2/PA3 */
extern UART_HandleTypeDef  huart3;   /* RS485 SP3485 PD8/PD9 */
extern SPI_HandleTypeDef   hspi1;    /* W5500 以太网 PA5/6/7 */
extern SPI_HandleTypeDef   hspi2;    /* W25Q64 Flash PB13/14/15 */
extern SPI_HandleTypeDef   hspi3;    /* MAX31865 PT100 PC10/11/12 */
extern I2C_HandleTypeDef   hi2c1;    /* ADS1115 + DS3231 PB6/PB7 */
extern I2C_HandleTypeDef   hi2c2;    /* OLED PB10/PB11 */
extern IWDG_HandleTypeDef  hiwdg;    /* 独立看门狗 */

extern QueueHandle_t       g_sensor_queue;   /* Sensor -> Comm 遥测队列 */
extern QueueHandle_t       g_ota_queue;      /* Comm -> OTA 指令队列 */
extern SemaphoreHandle_t   g_i2c1_mutex;     /* I2C1 互斥锁 */
extern SemaphoreHandle_t   g_flash_mutex;    /* W25Q64 互斥锁 */
extern SemaphoreHandle_t   g_cfg_mutex;      /* g_sys_cfg 互斥锁 */
extern SemaphoreHandle_t   g_uart1_mutex;    /* 调试打印互斥锁 */
extern EventGroupHandle_t  g_wdg_events;     /* 多任务存活签到表 */

extern SysConfig_t         g_sys_cfg;
extern volatile WellRecord_t g_latest_rec;
extern volatile NetLinkState_t g_net_state;
extern volatile uint32_t   g_cache_count;
extern volatile bool       g_alarm_active;
extern volatile uint8_t    g_ota_progress;

/* 线程安全日志输出 (由 board_init.c 实现) */
void App_Log(const char *fmt, ...);

#ifdef __cplusplus
}
#endif

#endif /* APP_TYPES_H */
