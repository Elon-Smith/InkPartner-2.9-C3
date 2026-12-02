# 移植说明：换引脚、换芯片、加屏幕

> 2026-12-01。按当时的代码审查整理，改动前请以代码为准。本工程目前只在 ESP32-C3 Board1 加 EPD_2IN9D（T5）上持续验证。

## 先说边界在哪

| 层 | 位置 | 说明 |
|---|---|---|
| 板级 | `main/board/` | 引脚、深睡与唤醒、电池 ADC、按键、RTC 保留区、看门狗、故障记录 |
| 屏幕 | `components/epd/` | 总线接口 `Bus`、SPI 实现 `SpiBus`、每款屏一个 `Panel` 子类、帧缓冲与字库 |
| 应用 | `main/app_main.cpp` 及其余目录 | 唤醒调度、联网、页面 |

边界并不完全干净，移植时要知道这几处：

- `main/board/retained.h` 包含了联网、新闻、天气快照的类型，板级层因此依赖应用层的头文件。
- `main/board/power.cpp` 里“深睡时保持的引脚”就是屏幕的五根控制线（`kHeldPins`），电源层知道屏幕的存在。
- `components/epd/src/panel_2in9d.cpp` 把 4.7 KB 的整帧放在 RTC 内存里（`RTC_DATA_ATTR`），屏幕组件因此用到了芯片的 RTC 内存。
- `main/app_main.cpp` 里有 2.9D 专用的时钟局刷分支（`refreshClock`、`usesDClock`、`panel2in9d.hasClockFrame()` 等）。

## 只换引脚（同一款芯片）

只改配置，不改代码：

1. `idf.py menuconfig` →“Weather station → Board pins”（`main/Kconfig.projbuild`），或直接改 `sdkconfig.defaults`。代码只通过 `main/board/board.h` 使用引脚。
2. 电池分压比例不同就改 `WEATHER_BATTERY_SCALE_X1000`；电池引脚必须在 ADC1 上（`main/board/battery.cpp`）。
3. 主机测试里有两份假的 `sdkconfig.h`（`tests/host/app_fake/`、`tests/host/power_fake/`），引脚值要一起改，否则电源测试的断言对不上。
4. 删除根目录的 `sdkconfig` 再构建，旧文件不会自动采用新的默认值。

## 换芯片（例如 ESP32-C6 / S3）

| 要改的地方 | 文件 | 原因 |
|---|---|---|
| 目标芯片、Flash 大小、控制台 | `sdkconfig.defaults` | 目前写死 esp32c3、4 MB、UART 控制台 |
| 按键唤醒 | `main/board/power.cpp`（`prepareSleep`、`deepSleepShipping`） | 用的是 `esp_deep_sleep_enable_gpio_wakeup`，S3 没有这个接口，要改用 ext0/ext1 |
| 深睡引脚保持 | `main/board/power.cpp`（`gpio_hold_en`、`gpio_deep_sleep_hold_en`） | 各芯片可保持的引脚范围不同 |
| 轻睡时保持屏幕控制线 | `main/board/power.cpp`（`lightSleep`） | 依赖 `gpio_sleep_sel_dis`，并且构建检查要求关闭 `ESP_SLEEP_GPIO_ENABLE_INTERNAL_RESISTORS` |
| 电池 ADC | `main/board/battery.cpp` | ADC 单元、衰减和校准方式（现在是曲线拟合）因芯片而异 |
| SPI 主机 | `components/epd/src/spi_bus.cpp` | 写死 `SPI2_HOST` |
| 入睡前等串口发完 | `main/board/power.cpp`（`uart_wait_tx_idle_polling`） | 假定控制台是 UART；改用 USB-JTAG 控制台时要换掉 |
| RTC 看门狗兜底 | `main/board/backstop.cpp` | 用的是 `hal/wdt_hal.h` 的 RWDT，换芯片后要确认慢时钟频率的取法和复位动作 |
| RTC 内存预算 | 见下一节 | 不同芯片的 RTC 内存大小不同 |
| CPU 频率 | `sdkconfig.defaults`、`power.cpp` 的 DFS 选项 | 现在固定 160 MHz |

移植后至少要重新确认：深睡电流、按键唤醒与“松手再布防”、轻睡期间屏幕控制线电平、掉电复位和看门狗复位的分类（`power::wakeReason`）。

## RTC 内存里放了什么

ESP32-C3 约有 8 KB，2026-12-01 时已用约 5.7 KB。

| 内容 | 位置 | 大小 | 掉电 / 深睡 / 崩溃后 |
|---|---|---|---|
| 运行状态 `RetainedState` | `main/board/retained.cpp` | 约 0.9 KB | 只有深睡唤醒才保留，带版本号和校验 |
| 2.9D 整帧缓存 | `components/epd/src/panel_2in9d.cpp` | 约 4.75 KB | 同上，BUSY 故障时作废 |
| 自定义页崩溃保护 | `main/kit/registry.cpp` | 20 字节 | 崩溃后也保留，掉电清除 |
| 屏幕未断电标记、待处理故障、掉电计数、低电量状态 | `main/board/health.cpp` | 16 字节 | 崩溃和掉电复位后也保留，完全断电清除 |

`RetainedState` 的布局就是格式：改结构时必须同时改 `retained.cpp` 里的 `kVersion` 和它旁边 `static_assert` 的大小，编译器会在忘记时报错。

## 加一款屏幕

1. 在 `components/epd/` 新建一个 `Panel` 子类（接口见 `include/epd/panel.h`：`initFull`、`initPartial`、`displayFull`、`displayPartial`、`sleep`）。**不要**复用别的屏的 BUSY 极性、LUT、刷新和断电时序。所有 BUSY 等待必须有上限，`sleep()` 在故障后也要先复位再断电。
2. 给它一个型号值（`epd::Model`），并把“型号 ↔ 配置字符串”的映射补齐。现在这个映射分散在四处，要一起改：
   - `main/config/app_config.cpp`（`modelForType`）
   - `main/app_main.cpp`（`panelFor`，以及配网前把型号变回字符串的地方）
   - `components/epd/src/detect.cpp`（自动识别与日志）
   - `main/kit/kit.h`（传给自定义页的屏幕名）
3. 在 `main/Kconfig.projbuild` 加它的 SPI 时钟选项，`beginPanel` 里选用。
4. 配网页“屏幕型号”的选项在 `main/portal/index.html` 和 `main/portal/portal_state.cpp`。
5. 如果它也要分钟局刷，时钟逻辑在 `main/app_main.cpp` 的 `refreshClock`，目前按屏型分支。
6. 用原厂驱动录一份命令/数据字节流放进 `tests/golden/`，在 `tests/host/test_epd.cpp` 里对照；黄金文件一旦录好就不再修改。
7. 帧缓冲格式（128×296，1 bpp）与现有两款屏共用，页面代码不需要改。

## 换开发电脑

| 写死的东西 | 位置 | 怎么改 |
|---|---|---|
| ESP-IDF 激活脚本 `C:\Espressif\...v5.5.5...ps1` | `tools/idf.ps1` | 设环境变量 `WEATHER_IDF_PROFILE` |
| IDF 源码目录 `C:\esp\v5.5.5\esp-idf`（主机测试用它的 cJSON） | `tools/host_tests.ps1` | 设 `IDF_PATH` |
| 主机测试的 g++ | `tools/host_tests.ps1`、`tools/check.ps1` | 传 `-Cxx` 或设 `WEATHER_HOST_CXX` |
| IoT Power 的 `iot_parser.dll` | `tools/power/iot_power_capture.py` | 命令行 `--dll` |
| 串口号 | 各烧录与记录脚本 | 命令行参数 |

脚本需要 PowerShell 7。没有 CI：`./tools/check.ps1` 是不接设备时的一条命令检查（构建、主机测试、工具的 Python 测试、黄金数据未变）。

## 加一个内置页面要动哪些文件

页面枚举与页名（`main/config/app_config.h`、`app_config.cpp`）、内容字段与上限（`main/config/features.*`）、页面分类（`main/kit/rotation.cpp`）、绘制（`main/ui/feature_pages.cpp` 或 `pages.cpp`）、`app_main.cpp` 的分发、配网页与接口（`main/portal/index.html`、`portal.cpp`、`portal_state.cpp`）、`docs/PORTAL.md`、本地模拟（`tools/portal_mock/`），以及测试（`tests/host/test_features.cpp`、`test_pages.cpp`、`test_portal_contract.cpp`，和 `test_app_flow.cpp` 里假页面的页号范围）。不改固件就能加的页面请用 `main/custom/`（见 `main/kit/kit.h`）。
