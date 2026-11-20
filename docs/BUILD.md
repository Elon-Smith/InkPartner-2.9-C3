# 构建、烧录与测试

## 环境

| 组件 | 版本 |
|---|---|
| ESP-IDF | **5.5.x**（默认激活脚本 `C:\Espressif\tools\Microsoft.v5.5.5.PowerShell_profile.ps1`） |
| joltwallet/littlefs | **1.22.3**（与原 Arduino-ESP32 3.3.12 相同，保证读取设备上已有的文件系统） |
| 主机测试编译器 | 任意支持 C++20 的 g++（如 w64devkit / MSYS2） |

所有脚本使用 PowerShell 7。`tools/idf.ps1` 会加载 IDF 环境；其他激活脚本位置用环境变量 `WEATHER_IDF_PROFILE` 指定。不要在 Git Bash / MSYS 中运行 `idf.py`，它会拒绝该环境。

## 构建

### VS Code

可用 VS Code + **Espressif IDF** 扩展打开项目根目录，用底部状态栏选择 ESP-IDF 5.5、串口，再使用扩展自带的构建/烧录按钮。不要使用 PlatformIO，本项目是原生 ESP-IDF 工程。下文的 PowerShell 脚本是推荐入口，会额外检查分区布局和应用大小。

### 命令行

```powershell
./tools/build.ps1          # 增量构建，输出 build/
./tools/build.ps1 -Clean   # 完整重建
```

`sdkconfig.defaults` 是配置的唯一来源（`sdkconfig` 由构建生成，不提交）。修改默认值后删除 `sdkconfig` 再构建。项目选项在 menuconfig 的 “Weather station” 菜单：诊断日志、时区、引脚、两款屏幕的 SPI 时钟（2.9D 默认 1 MHz，即 Board1 实测值）。

## 烧录

### 可视化一键烧录（Windows）

双击根目录 `一键烧录.cmd` 或桌面 **InkPartner 2.9 快捷烧录**，核对串口，
点击 **一键清空并烧录**。单个 USB 串口自动选中；多个时手动选择。

**当前 GUI 是覆盖式重装，烧录按钮不编译。** 按用户 2026-11-19 的最新要求，
每次清空全部 4 MB Flash，删除旧程序、Wi-Fi 配置、NVS、出厂标志和资源，再写入完整固定包。
无需判断原资源是否有效或原分区表是否相同。烧录后必须重新配网。

流程：包哈希/源码指纹校验 → 检查 ESP32-C3 与 4 MB 容量 → 整片擦除并校验 →
写入 bootloader、分区表、应用和九项字体/图标资源 → 四段 MD5 校验 → 复位与启动回执。

- 擦除前打开全部镜像，包缺失/损坏、芯片不符、Flash 容量不符、加密或安全启动设备会停止。
- 整片擦除后验证全部 4 MB 为 0xFF；擦除失败不继续写入。
- 每次始终写齐四段，NVS/PHY 在启动前验证为空，固件随后可重新生成校准信息。
- 旧资源损坏、不同分区布局和首装中断均无需另行修复，重试再次清空并完整写入。
- 仍使用同一个串口句柄，写入断线不会自动重连到可能被更换的设备。
- 必须收到 `IP29_READY/1 display` 并继续观察至少三秒无启动故障；90 秒无回执报失败。
  不放置出厂等待标志，正常应直接显示配网画面，联网天气仍需用户设置 Wi-Fi。
- 失败显示原因及日志，支持一键重试；日志位于 `build/quick-flash-logs/`。
- 默认 460800 波特率；数据线不稳定可改为 115200。全过程不要拔线。

首次准备以及**固件源码改变后**，开发者只需执行一次：

```powershell
./tools/prepare_quick_flash.ps1
```

此命令构建并检查固件，以当前 LittleFS C 核心生成/重新挂载校验资源镜像，
只打包白名单字体/图标，不打包设备配置或出厂标志。固定包放在忽略的
`build/quick-flash-packages/`，全部成功后原子更新 `build/quick-flash-current.json`。
源代码变化后旧包会被拦截；不会在烧录时偷偷重新编译。

本机运行环境：Windows、Python 3 + Tkinter/pyserial、PowerShell 7、ESP-IDF 5.5 环境中的
esptool 4.12.0。准备包还需要主机 gcc（可用 WEATHER_HOST_CC 指定）。
日常烧录不调用编译器，不生成固件，也无需网络。
工具及包依赖本机项目位置，不是独立安装包。

只检查软件、不接触设备：

```powershell
python -m unittest discover -s tools -p test_quick_flash.py -v
./tools/quick_flash_run.ps1 -Port COM1 -CheckOnly
```

### 命令行三段升级（保留配置）

```powershell
./tools/flash.ps1 -Port COM8 -Monitor
```

只写 bootloader（0x0）、分区表（0x8000）、应用（0x10000）。脚本会先核对构建产物只有这三项、应用大小不越界，且分区表中 NVS 与 LittleFS 的位置与设备一致。串口日志为 UART0 115200（CH343）。

### 资源与出厂标签

Windows 量产烧录软件、首装包管理及安装包已按用户要求移除。`flash.ps1` 仍只写上述三段，不能为全空白板安装字体、图标或首次启用标志。

2026-11-19 新增的快捷烧录工具按最新授权改为整片清空重装，使用上文的固定烧录包；
不恢复历史量产软件，也不写入出厂等待标志。命令行 `flash.ps1` 的三段升级行为保持不变。

`assets/fs/` 保存九项字体/图标资源；`assets/factory/` 保存已确认的 IO0 品牌页及字体许可。`tools/artwork/generate_firmware_data.py` 可重建固件内嵌画面及资源校验表，详见[素材生成说明](../tools/artwork/README.md)。该工具不操作设备，也不生成或烧录首装包。

固件继续识别已有的 `factory.pending` / `factory.sleeping` 标志，保留品牌休眠及 IO0 首次启用行为。未经明确要求，不写 LittleFS、不擦除 NVS、不格式化资源区。

## 主机测试

```powershell
./tools/host_tests.ps1 -Cxx C:\path\to\g++.exe   # 或设置环境变量 WEATHER_HOST_CXX
```

直接编译真实的屏幕协议、布局、配置、天气解析、退避和配网草稿代码，只模拟 SPI 总线和时钟：

- 2.9D Reference 路径 / WX29 命令与数据字节流对照原驱动录制的 `tests/golden/trace-*.txt`；唯一预期增量是 2.9D 关屏前的 `PFS=0x30`（四帧关断）。原始黄金文件不修改，其余字节逐字节一致；Board1 选择的 ControllerDefault / 待机路径另行验证下述差异；
- 天气（显示/不显示时间）和 WX29 时钟窗口的帧缓冲与原固件渲染的 `tests/golden/frames/` 逐位一致；二维码配网页和通用天气错误页另行输出 `build/host-tests/*.pgm` 检查，不覆盖原始黄金文件；
- 2.9D 1440 次分钟更新（48 次维护全刷、1392 次局刷）的保留帧内容，BUSY 卡死与断电后 BUSY 延迟的边界；
- 2.9D 全刷、局刷和故障复位后的四帧关断、等待完成再深睡，正常关屏不额外复位且保留帧不变；
- Board1 的 2.9D POWER_OFF 待机模式跑完整日保留帧模拟；关断超时仍有界等待并进入原深睡兜底。WX29 保留原深睡流程；
- 2.9D 睡眠式 BUSY 等待（模拟 Board1 轻睡至 BUSY 就绪）与原 2 ms 轮询相比，除 `0x71` 次数外命令/数据一致、刷新不缩短、卡死仍有界；真实 `power.cpp` 轻睡保持屏幕控制线并清理唤醒源；真实 `app_main.cpp` 仅在 2.9D 且 Wi-Fi 未启动时启用；
- 2.9D ControllerDefault 电源策略的 1440 次分钟布局模拟，确认不发送固定电源/VCOM覆盖、原差分 LUT/PLL仍加载，保留帧一致且维护全刷计数不变；
- 原固件保存的 `config.json` 解析（含 v1/v2/v3→v4 迁移）、备份回退、免密钥天气解析、农历、退避、草稿失效和完成条件、DNS 报文。

主机测试不能代替实屏、联网与功耗验收。

新闻测试使用真实 RSS 解析、font12 字宽测量和 RTC 校验，覆盖分块输入、CDATA/XML 实体、长标题跳过、时区/过期、304、缓存失败回退及取消。应用流程验证分钟唤醒不请求新闻，新闻只在成功天气或配网完成后请求；HTTP Date 校时在新闻下载前应用，避免多出的下载时间造成时钟回退。

主机测试脚本还生成 `build/host-tests/news_probe.exe`，可离线检查实际 RSS 快照并输出两种布局 PGM：

```powershell
./build/host-tests/news_probe.exe assets/fs <RSS文件> <抓取时的Unix时间> build/news-acceptance/news
```

预览中的天气字段是排版测试样本，新闻标题来自输入 RSS；该工具不访问网络或设备。

另有独立主机可执行文件：`station_tests.exe` 编译真实 `station_attempt.cpp`，模拟 IDF 扫描、认证与 DHCP 事件；`power_tests.exe` 编译真实 `power.cpp`，验证定时器加 GPIO 双唤醒、仅 GPIO 睡眠、长按松手和上下拉；`app_tests.exe` 直接运行真实 `app_main.cpp`，注入网络/屏幕/睡眠边界，检查连续唤醒、配网超时、互联网/FS/BUSY 故障和按键恢复。`clock_tests.exe` 同样运行真实 `app_main.cpp`，让取天气和全刷消耗时间，检查全刷跨过分钟边界后 1 秒内更正时钟，而不是保留上一分钟。`contract_tests.exe` 按页面调用顺序运行真实配网处理器、草稿规则与配置保存（不回传密码、手机校时规则、完成前天气过期、旧接口）；`weather_tests.exe` 运行真实 `weather.cpp`，检查 404/302 地区失效、限流与临时故障的分类。断网截止时间、跨日重试、失时时钟页与内嵌休眠字形也在主机测试内。

### 日用省电选项

日用默认 `WEATHER_DIAGNOSTICS=n`、日志 Warn、`WEATHER_DYNAMIC_FREQUENCY=n`。启用诊断只提高应用详细日志，不增加启动延时。DFS 实验选项启用 `PM_ENABLE` 并设置 40–160MHz，自动轻睡始终关闭；未量得可重复的收益前不要将它改为日用默认。

`WEATHER_EPD_LIGHT_SLEEP=y`（默认）：2.9D 刷屏 BUSY 等待和 ≥10 ms 固定延时中 MCU 轻睡，仅在 Wi-Fi 未启动时使用；关闭后恢复原轮询等待，用于 A/B 功耗测量。`BOOTLOADER_SKIP_VALIDATE_IN_DEEP_SLEEP=y`：深睡唤醒不重新校验整个应用镜像（会保留 16 字节 RTC 内存），因此改动该项后必须连同引导程序一起烧录（`flash.ps1` 会写 0x0）。前提是不启用安全启动、不做 OTA 分区切换。

`ESP_SLEEP_GPIO_ENABLE_INTERNAL_RESISTORS` 必须关闭：GPIO0 无外部上拉，等待松手时使用 HIGH 唤醒，但仍须保留内部上拉；IDF 默认自动电阻逻辑会改成下拉。构建对此有检查，`sdkconfig.defaults` 已给出正确值。更改默认配置后必须核对 `build/config/sdkconfig.h`，旧 `sdkconfig` 不会自动采用所有新默认值。

## 配网页面浏览器测试

首次安装测试工具（只写入忽略的 build 目录）：

```powershell
npm install --prefix build/ui-test-tools --no-save --package-lock=false playwright
node tools/test_portal_ui.cjs
```

使用本机 Edge headless；其他 Chromium 路径用 `WEATHER_BROWSER` 指定。设备接口用模拟器响应，检查自动扫描、认证失败、地区搜索、草稿刷新恢复、开放隐藏网络、断连恢复、保存失败、完成响应丢失、加密网络空密码草稿刷新、完成时天气已过期后的重试入口与超时页，输出截图至 `build/portal-ui/`。这不替代 ESP32 的真实 AP+STA、TLS 或手机 captive portal 验证。

主任务栈为 16 KB（`sdkconfig.defaults`）：配网会话、天气 TLS 与新闻请求都在主任务上，不要调回 10 KB。

QR 依赖固定为 espressif/qrcode 0.2.0；第一次主机测试前需 IDF 构建下载依赖。构建使用完整 CA 证书包，应用仍须小于 0x1B0000。

### 即时按键与网络取消回归

主机测试另外编译真实 button.cpp、https.cpp、time_sync.cpp 和 portal.cpp：
button_tests 验证定时采样、跨睡眠事件和长按松手；network_tests 验证 DNS 迟到回调、
TLS/响应读取/持续流取消、证书配置、16 KB 限制及 SNTP 取消；
portal_tests 验证真实 HTTP handler 与会话循环的取消/保存先后、忙碌退出和超时。

tools/idf_tls_poll_fix.cmake 在构建目录生成 ESP-TLS 源码副本，仅为异步连接
select 每次重建 fd_set，避免 50ms 轮询超时后永远等不到慢连接。
不修改安装的 SDK；SDK 源码不再匹配时会停止构建，须先审查兼容性。
按键和取消延迟的主机模拟不代替实机计时。
