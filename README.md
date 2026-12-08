**简体中文** | [English](README.en.md)

# InkPartner 2.9 · ESP32-C3 墨水屏天气时钟

基于 ESP32-C3 与 2.9 寸墨水屏的低功耗天气时钟，原生 **ESP-IDF 5.5** 工程。显示实时天气、今明两天预报、空气质量、农历日期、分钟时钟和一条新闻要闻。天气数据来自中国天气网，**无需申请 API Key**；不刷新时芯片深度睡眠。

<p align="center"><img src="docs/images/inkpartner-29.webp" alt="InkPartner 2.9 实拍" width="560"></p>

## 功能

- **天气**：当前天气、温度、湿度、空气质量，今天 / 明天的天气与温度范围。
- **时钟与日历**：公历日期、农历，每分钟局部刷新时钟（可在设置中关闭）。
- **要闻**：联网更新天气时顺带获取一条中新网要闻，失败时显示天气摘要。
- **手机配网**：连接设备热点后自动弹出设置页，扫描 Wi-Fi、定位城市并验证天气后才保存。
- **低功耗**：两次刷新之间深睡；刷屏等待期间 MCU 轻睡。
- **双屏幕支持**：EPD_2IN9D 与 HINK-E029A01，首次配网时自动识别屏幕型号。

## 硬件

| 项目 | 说明 |
|---|---|
| 主控 | ESP32-C3，4 MB Flash，CH343 USB 转串口，USB 供电 |
| 屏幕 | 2.9 寸 128×296：**EPD_2IN9D**（`epd2in9d`，已实测）或 **HINK-E029A01**（`wx29`，已实测全刷） |
| 按键 | 右侧 IO0（设置 / 刷新），左侧 EN（重启） |

引脚与屏幕差异见 [docs/HARDWARE.md](docs/HARDWARE.md)。引脚可在 menuconfig “Weather station → Board pins” 中修改。

## 快速开始

### 1. 准备环境（Windows）

- [ESP-IDF 5.5](https://docs.espressif.com/projects/esp-idf/zh_CN/v5.5/esp32c3/get-started/)（PowerShell 环境）
- PowerShell 7
- 可选：Python 3（含 tkinter、pyserial）用于图形化一键烧录；主机 gcc / g++ 用于生成烧录包和运行主机测试

### 2. 编译

```powershell
./tools/build.ps1
```

### 3. 烧录

**全新设备（含字体与图标资源）**：先生成一次烧录包，再双击根目录 `一键烧录.cmd`，选择串口后点击“一键清空并烧录”。

```powershell
./tools/prepare_quick_flash.ps1
```

> 一键烧录会**整片擦除** 4 MB Flash，旧的 Wi-Fi 与设置都会被清除。两种模式：**出货**（默认）显示品牌页后休眠，用户按一下右侧 IO0 才进入配网；**测试**直接进入配网。详见 [docs/BUILD.md](docs/BUILD.md)。

**已有设备升级固件（保留设置）**：只写入引导程序、分区表和应用程序。

```powershell
./tools/flash.ps1 -Port COM3 -Monitor
```

更多说明见 [docs/BUILD.md](docs/BUILD.md)。

## 使用

1. 设备上电后，若尚未配置，屏幕会显示配网二维码。
2. 用手机连接热点 **EPD29-XXXX**，设置页会自动弹出；如未弹出，请在浏览器中打开 `http://192.168.4.1/`。
3. 选择 2.4 GHz Wi-Fi、确认天气地区，点击 **完成设置** 保存。屏幕型号已自动预选，也可以在“更多设置”中修改。

| 操作 | 效果 |
|---|---|
| 短按 IO0 | 立即刷新天气 |
| 长按 IO0 约 3 秒 | 进入配网（10 分钟；5 分钟内没有手机连上热点则提前关闭） |
| 配网中短按 IO0 | 退出配网，不保存草稿 |
| 按 EN | 重启，保留已有设置 |

设置页的使用流程见 [docs/PORTAL.md](docs/PORTAL.md)。

## 开发与测试

```powershell
./tools/host_tests.ps1 -Cxx C:\path\to\g++.exe
```

主机测试在电脑上编译真实的屏幕协议、界面布局、配置、天气解析与配网代码，与原固件录制的黄金数据逐字节对照。主机测试不能替代实机验证。

## 目录结构

```text
main/            应用：唤醒流程、Wi-Fi、天气、要闻、配网页面、界面布局
components/epd/  屏幕驱动：EPD_2IN9D、HINK-E029A01、型号识别、帧缓冲
components/uzlib gzip 解压（第三方）
assets/fs/       LittleFS 资源：字体与天气图标
assets/factory/  出厂品牌页与资源校验数据
tests/           主机测试与黄金数据
tools/           构建、烧录、一键烧录、主机测试脚本
docs/            构建、硬件、配网与项目说明
```

架构与运行细节见 [docs/PROJECT.md](docs/PROJECT.md)。

## 致谢与许可

本项目源自 duck531a98 的 [ESP8266 墨水屏天气站](https://github.com/duck531a98/esp8266-weather-station-epaper)（[4.2 寸硬件 · 立创开源平台](https://oshwhub.com/duck/4-2-cun-mo-shui-ping-ri-li)），感谢 duck531a98 以及 Mike、Daniel、Fred 在原 ESP8266 天气站、JSON 与墨水屏方面的工作。

- EPD_2IN9D 屏幕时序改编自 Waveshare（MIT 许可）。
- gzip 解压使用 uzlib（Zlib 许可）。
- 本项目以 [GPL-3.0](LICENSE) 许可发布。

请勿提交 Wi-Fi 密码、设备配置文件或生成的固件。
