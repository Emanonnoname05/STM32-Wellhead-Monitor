# 基于 STM32 与 MQTT 的油气井场多参数无线监测节点设计

> **西南石油大学（SWPU）· 电子信息工程本科毕业设计**
> 校训：明德笃志，博学创新 | 大学精神：为祖国加油，为民族争气

一套面向分散式油气井场工业测控场景的低成本、高可靠无线监测节点全栈实现，涵盖 **STM32F407VET6 深度审计嵌入式固件（FreeRTOS + 双网主备 + 断网缓存）**、**独立 32KB 防变砖 OTA Bootloader**、**完整硬件电路/立创基础库 BOM/4 层 PCB 交互蓝图**、**内置 MQTT 3.1.1 Broker + FastAPI 后端 + SWPU SCADA 实时监控大屏**、**9/9 PASS 自动化验收测试套件**，以及 **全套正式 Word 文档包与零基础全链路通关宝典**。

---

## 目录结构与全部交付物

| 目录 | 核心内容 |
| :--- | :--- |
| `01_Docs_Planning/` | `00_毕设总规划_引脚表与采购清单.md`、`01_零基础吃透本毕设_全链路原理知识点通关宝典.docx` |
| `02_Visual_Diagrams/` | 4 份 100% 离线交互式 HTML 图解（系统联系图、PC817 光耦图解、10 模块百科、全链路知识地图 + 20 题闯关自测） |
| `03_Software_Installers/` | *（本地保留，不上传大 `.exe`）* 官方 Windows 开发调试软件安装包 |
| `04_Firmware_STM32/` | `Wellhead_Bootloader`（`13,120 / 32,768 B`）+ `Wellhead_App`（`64,332 / 491,520 B`）+ `Wellhead_Full_Image.bin` + `.ioc` + 一键构建脚本 |
| `05_Hardware_PCB/` | 11 模块原理图设计规范、立创商城基础库 BOM（CSV）、4 层 PCB 检查清单、离线原理图 & PCB 布局交互蓝图 HTML |
| `06_Server_Web/` | 内置 MQTT 3.1.1 Broker、FastAPI 后端、SQLite、SWPU SCADA 实时监控大屏（含 P&ID 组态）、虚拟井场节点、`test_e2e_acceptance.py`（9/9 PASS） |
| `07_Test_Reports_Thesis/` | 开题报告初稿、毕业设计说明书完整草稿、自动化测试报告、答辩 PPT 大纲与 30 题宝典（4 份 `.docx`）+ `e2e_test_results.json` |

---

## 快速运行

### 1. 一键启动 SWPU SCADA 监控大屏 + 虚拟井场节点（无需硬件）
```powershell
cd 06_Server_Web
pip install -r requirements.txt
.\start_all.ps1
```
浏览器打开 `http://127.0.0.1:8000` 即可体验实时曲线、井口采气树 P&ID 工艺组态图、阀门开关、拔网线切 WiFi、断网 8s 自动缓存补传、远程参数配置与一键 HTTP Range 分片 OTA 升级。

### 2. 一键运行 9 项自动化端到端验收测试
```powershell
cd 06_Server_Web
python test_e2e_acceptance.py
```

### 3. 一键拉取官方 SDK 并编译 STM32F407 固件（0 Errors）
```powershell
cd 04_Firmware_STM32
.\fetch_sdk.ps1   # 首次从 ST / FreeRTOS 官方 GitHub 拉取 HAL/CMSIS/FreeRTOS
.\build_all.ps1   # 调用 STM32CubeIDE 内置 arm-none-eabi-gcc 编译 Bootloader + App 并合成整片镜像
```
编译产物输出在 `04_Firmware_STM32/release/`：
- `Wellhead_Bootloader.bin`（烧录地址 `0x08000000`，13,120 / 32,768 B，40.0%）
- `Wellhead_App.bin`（烧录地址 `0x08008000`，64,332 / 491,520 B，13.1%）
- `Wellhead_Full_Image.bin`（整片合并镜像，97,100 B，烧录地址 `0x08000000`）
