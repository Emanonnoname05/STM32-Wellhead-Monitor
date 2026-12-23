# 基于 STM32 与 MQTT 的油气井场多参数无线监测节点设计

> **西南石油大学（SWPU）· 电子信息工程本科毕业设计**
> 校训：明德笃志，博学创新 | 大学精神：为祖国加油，为民族争气

一套面向分散式油气井场工业测控场景的低成本、高可靠无线监测节点全栈实现，涵盖 **STM32F407VET6 嵌入式固件（FreeRTOS + 双网主备 + 断网缓存）**、**独立 32KB 防变砖 OTA Bootloader**、**内置 MQTT 3.1.1 Broker + FastAPI 后端** 与 **西南石油大学风格 SCADA 实时监控大屏**。

---

## 目录结构

| 目录 | 说明 |
| :--- | :--- |
| `01_Docs_Planning/` | 毕设总规划、11 周排期、STM32F407 零冲突引脚总表、淘宝 BOM 采购清单 |
| `02_Visual_Diagrams/` | 3 份可离线双击打开的交互式 HTML 图解（系统联系图、PC817 光耦图解、10 模块图解百科） |
| `03_Software_Installers/` | *（本地保留，不上传大 `.exe`）* 官方 Windows 开发调试软件安装包 |
| `04_Firmware_STM32/` | `Wellhead_Bootloader`（32KB）+ `Wellhead_App`（FreeRTOS 19 模块）+ `Wellhead_App.ioc` + 一键构建脚本 |
| `05_Hardware_PCB/` | 后续立创 EDA 专业版原理图、4 层 PCB、BOM 与 Gerber 文件 |
| `06_Server_Web/` | 内置 MQTT 3.1.1 Broker、FastAPI 后端、SQLite、离线 ECharts SWPU SCADA 大屏与虚拟井场节点 |
| `07_Test_Reports_Thesis/` | 后续压力标定表、72 小时烤机日志、演示视频与毕业设计说明书 |

---

## 快速运行

### 1. 一键启动 SCADA 监控大屏 + 虚拟井场节点（无需硬件）
```powershell
cd 06_Server_Web
pip install -r requirements.txt
.\start_all.ps1
```
浏览器打开 `http://127.0.0.1:8000` 即可体验实时曲线、井口采气树 P&ID 工艺组态图、阀门开关、拔网线切 WiFi、断网 8s 自动缓存补传、远程参数配置与一键 HTTP Range 分片 OTA 升级。

### 2. 一键拉取官方 SDK 并编译 STM32F407 固件（0 Errors）
```powershell
cd 04_Firmware_STM32
.\fetch_sdk.ps1   # 首次从 ST / FreeRTOS 官方 GitHub 拉取 HAL/CMSIS/FreeRTOS
.\build_all.ps1   # 调用 STM32CubeIDE 内置 arm-none-eabi-gcc 编译 Bootloader + App 并合成整片镜像
```
编译产物输出在 `04_Firmware_STM32/release/`：
- `Wellhead_Bootloader.bin`（烧录地址 `0x08000000`，≤ 32 KB）
- `Wellhead_App.bin`（烧录地址 `0x08008000`，≤ 480 KB）
- `Wellhead_Full_Image.bin`（整片合并镜像，烧录地址 `0x08000000`）
