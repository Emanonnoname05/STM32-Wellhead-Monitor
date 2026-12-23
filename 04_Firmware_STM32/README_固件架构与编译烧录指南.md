# STM32F407VET6 油气井口无线监测终端 — 固件架构与编译烧录指南

本目录包含油气井口监测终端的双工程固件：**Bootloader（32 KB）** 与 **FreeRTOS App 主程序（480 KB）**，共用同一份 Flash 分区契约头文件 `Common/shared_flash_map.h`。

---

## 1. Flash 分区表

### 1.1 STM32F407VET6 内部 Flash（总计 512 KB）

| 分区 | 起始地址 | 结束地址 | 大小 | 扇区 | 说明 |
|------|----------|----------|------|------|------|
| **Bootloader** | `0x08000000` | `0x08007FFF` | 32 KB | Sector 0~1 | 上电检测 OTA 标志、CRC32 校验、安全搬运与跳转 App（固化不覆盖） |
| **App 主程序** | `0x08008000` | `0x0807FFFF` | 480 KB | Sector 2~7 | FreeRTOS 业务主程序，向量表偏移 `VTOR = 0x08008000` |

### 1.2 W25Q64 外部 SPI Flash（总计 8 MB）

| 分区 | 起始地址 | 大小 | 说明 |
|------|----------|------|------|
| **断网数据环形缓存区** | `0x00000000` | 4 MB | 存储 65536 条 × 64 字节 `WellRecord_t` 定长记录 |
| **环形队列元数据扇区** | `0x00400000` | 4 KB | 读写指针与校验信息 |
| **系统掉电参数区** | `0x00401000` | 4 KB | `SysConfig_t`（上报周期、阈值、标定参数、MQTT/WiFi 配置） |
| **OTA 固件下载暂存区** | `0x00700000` | 512 KB | 远程升级下载的新版 `Wellhead_App.bin` |
| **OTA 元数据与标志区** | `0x007FF000` | 4 KB | `OtaMeta_t`（Magic、状态标志、大小、IEEE CRC32、版本号） |

---

## 2. 工程目录与模块映射

```text
04_Firmware_STM32/
├── Common/
│   └── shared_flash_map.h          # Bootloader 与 App 共用的 Flash 分区与 OtaMeta_t 契约
├── Wellhead_Bootloader/            # 独立 Bootloader 工程 (0x08000000, <= 32 KB)
├── Wellhead_App/                   # FreeRTOS App 主工程 (0x08008000, <= 480 KB)
│   ├── Core/Inc/app_types.h        # 全局数据结构、枚举、队列/互斥锁/事件组 extern 声明
│   ├── BSP/                        # 硬件驱动层
│   │   ├── bsp_ads1115.h/.c        # 4~20mA 压力采集与断线/短路故障诊断 (I2C1)
│   │   ├── bsp_max31865.h/.c       # PT100 管线温度采集 (SPI3)
│   │   ├── bsp_valve.h/.c          # 阀门开关量 DI 防抖采集
│   │   ├── bsp_rs485.h/.c          # RS485 Modbus RTU 流量表轮询 (USART3)
│   │   ├── bsp_ds3231.h/.c         # DS3231 RTC Unix 时间戳 (I2C1)
│   │   └── bsp_oled.h/.c           # 本地 OLED 刷新显示 (I2C2)
│   ├── App_Services/               # 业务服务层
│   │   ├── sys_config.h/.c         # 系统参数 W25Q64 读写与默认恢复
│   │   ├── ring_cache.h/.c         # W25Q64 掉电环形缓存队列 (Push/Pop/Count)
│   │   ├── net_mgr.h/.c            # W5500 以太网优先 + ESP32-C3 WiFi 热备管理
│   │   ├── mqtt_client.h/.c        # MQTT 报文收发、JSON 编解码与指令解析
│   │   └── ota_manager.h/.c        # OTA 分片下载、CRC32 校验与元数据置位
│   └── App_Tasks/                  # FreeRTOS 多任务调度层
│       ├── task_sensor.h/.c        # 优先级 3 | 栈 512 words | 周期采集、告警判定、入队、WDG_BIT_SENSOR
│       ├── task_comm.h/.c          # 优先级 4 | 栈 1024 words | 双链路保活、MQTT 遥测/补传、配置/OTA 下行、WDG_BIT_COMM
│       ├── task_ui.h/.c            # 优先级 2 | 栈 512 words | 500ms OLED 刷新、LED(PC0~3)、蜂鸣器(PA1)、WDG_BIT_UI
│       └── task_monitor.h/.c       # 优先级 5 | 栈 384 words | 3000ms 协同喂狗 (IWDG)、每 30s 打印堆与栈高水位
├── release/                        # 编译输出目录（由 build_all.ps1 自动生成）
│   ├── Wellhead_Bootloader.bin
│   ├── Wellhead_App.bin
│   └── Wellhead_Full_Image.bin     # Bootloader(0xFF 填充至 32KB) + App 合并镜像
└── build_all.ps1                   # 一键编译、体积校验、打包并拷贝至服务端 OTA 目录
```

---

## 3. 一键编译命令

脚本自动将 STM32CubeIDE 2.0.0 内置的 `arm-none-eabi-gcc` 与 `make.exe` 加入当前终端 `PATH`，依次编译两个工程、输出 Flash/RAM 占用，校验体积限制，并生成 `release/` 目录下的全部镜像：

```powershell
# 常规增量编译
powershell -ExecutionPolicy Bypass -File "D:\STM32_Wellhead_Bishe\04_Firmware_STM32\build_all.ps1"

# 全量清理后重编
powershell -ExecutionPolicy Bypass -File "D:\STM32_Wellhead_Bishe\04_Firmware_STM32\build_all.ps1" -Clean
```

编译成功后，若 `D:\STM32_Wellhead_Bishe\06_Server_Web\ota_files\` 目录存在，脚本会自动将新版 `Wellhead_App.bin` 复制为 `Wellhead_App_v1.0.0.bin`。

---

## 4. ST-Link 烧录地址说明

推荐使用 **STM32CubeProgrammer** 通过 ST-Link SWD 接口烧录：

### 方式 A：首次整片烧录（推荐）
- 文件：`release/Wellhead_Full_Image.bin`
- 起始地址：`0x08000000`
- 说明：一次性写入 Bootloader 与 App，烧录后复位即可直接运行。

### 方式 B：分开烧录
1. **Bootloader**：`release/Wellhead_Bootloader.bin` -> 起始地址 **`0x08000000`**（<= 32 KB）
2. **App 主程序**：`release/Wellhead_App.bin` -> 起始地址 **`0x08008000`**（<= 480 KB）

> **注意**：单独烧录 `Wellhead_App.bin` 时切勿写入 `0x08000000`，且在 STM32CubeProgrammer 中不要勾选全片擦除（Full Chip Erase），以免抹掉已固化的 Bootloader。

---

## 5. 硬件上电与联调 Bring-up 顺序

1. **电源与最小系统检查**
   - 测量 `3.3V` / `5V` 电源轨无短路、纹波正常；连接 ST-Link 确认能识别 STM32F407VET6。
   - 连接 `USART1`（`PA9/PA10`，`115200 8N1`）打开串口助手，观察启动日志。
2. **Bootloader 单独验证**
   - 烧录 `Wellhead_Bootloader.bin` 至 `0x08000000`，确认串口正常打印 Bootloader 启动信息与跳转提示（未烧 App 时停留在安全等待状态）。
3. **App 启动与本地外设验证**
   - 烧录 `Wellhead_App.bin` 至 `0x08008000`，观察：
     - `PC0` 运行心跳灯按 500ms 间隔闪烁；
     - `I2C2` OLED 正常点亮并显示版本号 `v1.0.0` 及实时采集数值；
     - `I2C1` DS3231 时间戳与 ADS1115 压力电流（4~20mA）读数正常；断开信号线验证断线故障（`PRESS_FAULT_OPEN`）及 `PC3` 告警灯 + `PA1` 蜂鸣器响应；
     - `SPI3` MAX31865 PT100 温度与阀门开关量 DI 防抖响应正常。
4. **外部存储与参数掉电验证**
   - 验证 `SPI2` W25Q64 读写、默认参数加载以及 `TaskMonitor` 每 30 秒输出的堆剩余与任务栈高水位日志。
5. **RS485 流量计与双链路通信联调**
   - 接入 `USART3`（`PD8/PD9`）SP3485 总线，确认 Modbus RTU 从站流量读数（`rs485_ok=1`）。
   - 接入 `W5500` 以太网验证 `PC1` 常亮并上报 MQTT 主题 `well/node01/telemetry`；拔掉网线验证自动切换至 ESP32-C3 WiFi（`PC2` 常亮）。
6. **断网缓存补传与远程 OTA 闭环测试**
   - 同时断开 ETH 与 WiFi，确认 `cache_count` 递增；恢复网络后确认历史记录先通过 `well/node01/history` 补传，随后恢复实时上报。
   - 通过服务端下发 `well/node01/cmd/config` 验证参数修改与 `config_ack`；下发 `well/node01/cmd/ota` 验证下载、CRC32 校验、自动复位由 Bootloader 刷写升级至新版本。
