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

### 一条命令的检查（不接设备）

```powershell
./tools/check.ps1 -Cxx C:\path\to\g++.exe
```

依次做：发布版构建、主机测试、工具的 Python 测试，并确认 `tests/golden` 没有改动。它不打开串口，也不代替实屏、联网和功耗验收。

### 台架构建（不是发布版）

```powershell
./tools/build.ps1 -Bench trace              # 每次入睡前多输出一行 IP29_WAKE，产物在 build-bench/trace/
./tools/build.ps1 -Bench inject -Inject 1   # 烧录后的第一次定时唤醒时制造一次故障，产物在 build-bench/inject1/
./tools/build.ps1 -Bench diag               # IP29_WAKE 加 INFO 日志（含每次 NTP 的拨动量和学到的走时速率），产物在 build-bench/diag/
./tools/build.ps1 -Bench offline            # 同 diag，时间可信且学到第一个走时速率后改为扫描一个不存在的热点名（真实射频，等同路由器断电）（手机设时则立即），验收离线运行与走时补偿，产物在 build-bench/offline/
./tools/build.ps1 -Bench offline-now        # 同 offline，但第一次天气下载完成后立即“断网”，几小时内看完 5 分钟复查和每小时重试，产物在 build-bench/offline-now/
./tools/flash_app.ps1 -Port COM23 -BuildDir build-bench/trace   # 只写 0x10000
```

台架构建有自己的目录和 `sdkconfig`，不会影响 `build/` 里的发布配置；`build.ps1` 在发布构建结束时会检查没有带上这些台架选项（`WEATHER_WAKE_TRACE`、`WEATHER_FAULT_INJECT`、`WEATHER_BENCH_OFFLINE`）。`-Inject` 的取值：1 主任务不结束（验证唤醒看门狗），2 定时器任务也卡住（验证 RTC 看门狗），3 直接崩溃，4 屏幕通电时崩溃，5 显示低电量提示页。每个取值只触发一次（记在 NVS 里）。`IP29_WAKE/1` 的字段：`cause`（cold/timer/button/abnormal/brownout）、`path`（clock/weather/local/stock/portal/fault/lowbat）、`awake_ms`、`radio_ms`、`conn_ms`、`result`、`mv`、`heap_min`、`stack_min`、`sleep_s`。

## 烧录

### 可视化一键烧录（Windows）

双击根目录 `一键烧录.cmd` 或桌面 **InkPartner 2.9 快捷烧录**，核对串口和烧录模式，
点击 **一键清空并烧录**。单个 USB 串口自动选中；多个时手动选择。

**当前 GUI 是覆盖式重装，烧录按钮不编译。** 按用户 2026-11-19 的要求，
每次清空全部 4 MB Flash，删除旧程序、Wi-Fi 配置、NVS、出厂标志和资源，再写入完整固定包。
无需判断原资源是否有效或原分区表是否相同。

两种模式（2026-11-21 起，默认出货）只差资源镜像里是否带 `factory.pending`，程序完全相同：

| 模式 | 写入的资源镜像 | 烧录后设备 | 成功回执 |
|---|---|---|---|
| **出货**（默认） | `resources-ship.bin`（九项资源 + `factory.pending`） | 全刷品牌页 → 标志改为 `factory.sleeping` → 仅 IO0 唤醒的深睡 | `IP29_BATTERY/1 status=ok`，依次出现 `RESOURCES_OK`、`DISPLAY_OK`、`SLEEP_ARMED`，此后 3 秒无故障 |
| 测试 | `resources.bin`（只有九项资源） | 直接进入配网 | `IP29_BATTERY/1 status=ok` 与 `IP29_READY/1 display`，此后 3 秒无故障 |

**电池 ADC 检测**（2026-11-22 起，两种模式都要求）：固件每次冷启动（含烧录后的复位）先测一次 GPIO1 电池分压，输出 `IP29_BATTERY/1 status=<ok|clipped|range|error> mv=<毫伏|clipped|error>`。只有 `ok`（换算电芯电压 2.5–4.5 V）才算通过；`clipped`（引脚超出 ADC 量程，如 R15 虚焊或缺件）、`error`、`range` 或屏幕已显示却没有这一行都判定失败，并提示检查电池与 R12/R15。烧录时插着 USB，读到的是充电电压，所以这一步只检验分压与 ADC 通路，不检验电池容量。成功后工具打印测得的电压。

出货流程：样机测试完毕 → 选“出货模式”重新烧录 → 品牌页出现、工具报成功后直接拔线装箱。
物流途中不供电，墨水屏保持品牌页；用户接电后固件复核标志与资源后继续深睡（不刷屏、不开射频），
断电重连或按 EN 都继续等待；**只有按一下右侧 IO0** 才会复核资源、删除标志并进入 10 分钟配网。
激活后行为与日常使用完全一致。出货模式收到 `IP29_READY/1 display`（说明没有进入休眠）、
`WAITING`（刚清空的芯片不应已武装）或任何 `"event":"FAIL"` 都判定失败。

流程：包哈希/源码指纹校验 → 检查 ESP32-C3 与 4 MB 容量 → 整片擦除 →
写入 bootloader、分区表、应用和所选模式的资源镜像（esptool 逐段 MD5 校验）→ 未写入区域空白校验 → 复位与启动回执。

- 擦除前打开全部镜像，包缺失/损坏、芯片不符、Flash 容量不符、加密或安全启动设备会停止。
- 擦除失败不继续写入。写入后每段由 esptool 在设备端比对 MD5，其余未写入区域（含 NVS/PHY）逐段验证为 0xFF，
  因此 4 MB 中每个字节要么是已校验的镜像，要么是已校验的空白；固件随后可重新生成校准信息。
- 每次始终写齐四段。
- 旧资源损坏、不同分区布局和首装中断均无需另行修复，重试再次清空并完整写入。
- 窗口空闲时会先占住选中的串口（每 150 ms 刷新一次列表，设备插上约 0.2 秒内打开，提示行显示“已为烧录占住 COMx”），
  点击时再交给烧录进程。原因：有的软件会探测每个新出现的串口并长时间占用——本机的 Hachimodock 每 3 秒扫描一次，
  以 4000000 波特率探测，新板约 8 秒放弃，已烧好处于休眠、没有输出的板子要占满 40 秒超时
  （它的记录在 `%LOCALAPPDATA%\com.petmanager.desktop\logs\usb-transfer.jsonl`）。
  窗口开着期间其他工具打不开这个串口；刚烧录成功的那块板不再占用。
- 没抢到时，连接阶段（擦除之前）自动等待：串口被占用最多等 45 秒，不存在或连接中断最多等 10 秒，
  窗口显示“正在等待”并在日志里记下原始错误；超时才报失败，并说明是占用还是掉线。不必重新插拔。
  首次插入的新序列号在 Windows 装好驱动前也会短暂掉线。芯片无响应、型号或容量不符不重试。
- 擦除开始后仍使用同一个串口句柄，写入断线不会自动重连到可能被更换的设备。
- 必须收到所选模式的成功回执（见上表，含电池 ADC 检测）并继续观察至少三秒无启动故障；90 秒无回执报失败。
- 失败显示原因及日志，支持一键重试；换板后（原串口消失）窗口恢复“准备就绪”，上一块板的结果只留一行备注。
  日志位于 `build/quick-flash-logs/`，开头记录目标串口、波特率和模式，每行带相对时间，
  结尾汇总各阶段用时，只保留最近 30 份。
- 默认 921600 波特率（另有 2000000、1500000、460800、115200）。单板约 54 秒，其中串口传输约 15 秒，
  提高波特率只缩短这一段（2000000 预计省约 8 秒，尚待实板验证后再定是否改默认）；
  Flash 写入约 20 秒和设备端校验约 13 秒与波特率无关。数据线不稳定时改为 460800 或 115200。全过程不要拔线。
- 工具直接调用 ESP-IDF 5.5 的 venv Python（`C:\Espressif\tools\python\v5.5*\venv`，可用 `WEATHER_IDF_PYTHON` 指定），
  不再激活整套 IDF 环境。

首次准备以及**固件源码改变后**，开发者只需执行一次：

```powershell
./tools/prepare_quick_flash.ps1
```

此命令构建并检查固件，以当前 LittleFS C 核心生成/重新挂载校验两份资源镜像：
测试镜像只含白名单字体/图标并确认无出厂标志；出货镜像另含 `factory.pending`，内容取自
`main/factory/generated.h` 的 `kMarker`（固件主机测试使用的同一字符串）。两份都确认不含
`factory.sleeping` 和任何 `config.*`；还会按固件资源校验表核对九项资源的大小与 CRC32，
不一致时拒绝打包，避免出货启动报 `FAIL`。不打包设备配置。固定包放在忽略的
`build/quick-flash-packages/`，全部成功后原子更新 `build/quick-flash-current.json`，再删除其余旧包。
源代码变化后旧包会被拦截；不会在烧录时偷偷重新编译。
烧录包在 `build/` 里：整个删除或 `fullclean` 重建 `build/` 后，一键烧录会在“校验”一步报“尚未准备烧录包”，重新运行上面的命令即可（2026-12-08 实际遇到过）。

本机运行环境：Windows、Python 3 + Tkinter/pyserial、ESP-IDF 5.5 venv 中的 esptool 4.12.0
（命令行入口 `quick_flash_run.ps1` 需要 PowerShell 7）。准备包还需要主机 gcc：`-Cc path	o\gcc.exe`，或环境变量 `WEATHER_HOST_CC`，或 `WEATHER_HOST_CXX` 所在目录的 gcc，或 PATH 中的 gcc；在构建前就检查，找不到时立即退出、旧包不变。
2026-11-21 前准备的旧包（manifest schema 1，没有出货镜像）会被拦截，需重新运行一次上面的命令。

命令行也可直接运行：`./tools/quick_flash_run.ps1 -Port COM7 -Mode ship`（`-Mode test` 为测试模式；省略时为出货）。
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

2026-11-19 新增的快捷烧录工具按授权整片清空重装，使用上文的固定烧录包；不恢复历史量产软件。
2026-11-21 起其“出货模式”（默认）在资源镜像中写入 `factory.pending`，恢复品牌页休眠与 IO0 首次启用；
“测试模式”保持直接配网。命令行 `flash.ps1` 的三段升级行为保持不变，不写标志。

`assets/fs/` 保存九项字体/图标资源；`assets/factory/` 保存已确认的 IO0 品牌页及字体许可。`tools/artwork/generate_firmware_data.py` 可重建固件内嵌画面及资源校验表，详见[素材生成说明](../tools/artwork/README.md)。该工具不操作设备，也不生成或烧录首装包。

固件识别 `factory.pending` / `factory.sleeping` 标志，提供品牌休眠及 IO0 首次启用行为；标志只由快捷烧录的出货模式写入。除快捷烧录的整片重装外，未经明确要求，不写 LittleFS、不擦除 NVS、不格式化资源区。

## 自定义页预览与 WorkBuddy 技能包（2026-12-01）

技能包（`skill/inkpartner-29/`、`tools/package_skill.py`、`tools/test_skill_scripts.py`）随硬件提供，不在公开仓库中。没有这个目录时，`host_tests.ps1` 跳过技能模板的渲染测试，`check.ps1` 跳过技能脚本测试，其余不受影响；本节的命令需要有该目录。

自定义页只写在 `main/custom/**`，接口见 `main/kit/kit.h` 与 `skill/inkpartner-29/references/page-api.md`。
技能脚本用 Python（不依赖 PowerShell 7），在任一工作区上运行：

```powershell
$env:IP29_WORKSPACE = (Get-Location).Path; $env:IP29_HOME = "$PWD/build/skill-acceptance/home"
python skill/inkpartner-29/scripts/pages.py add --template countdown --slug demo   # 从模板加页面
python skill/inkpartner-29/scripts/preview.py --time 2026-12-24T08:00             # build/preview/*.png
python skill/inkpartner-29/scripts/build.py                                       # IDF 编译并存档到 $IP29_HOME/history
python skill/inkpartner-29/scripts/flash.py --port COM23                          # 只写 0x10000
```

开发仓库的 `main/custom` 必须保持出厂状态（只含 `pages.def`、`settings.h`、`weather_footer.cpp`、`fonts.json` 与两个 README），试验请复制到别的工作区。
预览程序 `tools/preview/preview_main.cpp` 只编译 canvas、kit、custom、布局和 qrcode，不需要 IDF 或 cJSON，但需要一次 IDF 构建生成的 `managed_components/`。

```powershell
python -m unittest discover -s tools -p test_skill_scripts.py -v   # 脚本测试（假 esptool，不接设备）
python tools/package_skill.py                                       # dist/ 下的技能包与工作区包
```

工作区包含完整 GPL-3.0 源码、`assets/fs` 字库、`assets/factory/fonts`（OFL）、`managed_components` 与 `.ip29/base_manifest.json`，
`build.py` 据此拒绝构建改动过 `main/custom/**` 以外文件的工作区。发布前检查见 `skill/inkpartner-29/references/release-checklist.md`
（`scripts/env_manifest.json` 的下载校验值尚未固定）。固件版本取自根目录 `version.txt`；源码变化后快捷烧录包需重新 `prepare_quick_flash.ps1`。

## 长时间记录：串口与电量（2026-12-01）

串口（不复位设备，掉线自动重连）：

```powershell
python tools/serial_soak.py record --port COM23 --out build/soak/run1.log --hours 10
python tools/serial_soak.py summary build/soak/run1.log
```

汇总给出各类复位的次数、相邻唤醒超过 90 秒的次数、异常文字（看门狗、崩溃、故障休眠）、出现最多的警告，以及带 `IP29_WAKE` 的构建里各路径的清醒时间和射频时间。

电量（合宙 IoT Power CC 表，不开 PowerAnalyzer 界面）：

```powershell
$py = 'C:\Users\<你>\AppData\Local\Programs\Python\Python311\python.exe'   # 64 位 Python
& $py tools/power/iot_power_capture.py --dll D:\path\iot_parser.dll --list
& $py tools/power/iot_power_capture.py --dll D:\path\iot_parser.dll --seconds 28800 --out build/power/run1/capture --wave
& $py tools/power/analyze_capture.py build/power/run1/capture
```

- 通过软件附带的 `iot_parser.dll` 直接读 USB 数据，只读，不调压、不控制供电。仪表同一时间只允许一个客户端，先让 PowerAnalyzer 断开或退出。
- 长时间采集由一个不加载 DLL 的主进程看管：采集子进程中途出错（USB 断开、读数异常、DLL 崩溃）就记下缺口并重新开一段，直到时间到或出现 `<前缀>.stop` 文件。结束时的 `Complete` 行报告有效采样时长、段数、缺口和丢包；累计电量只对实际采到的时间成立。
- 每 80 ms 一行统计，另存“活动事件”表（8 ms 均值超过 3 mA 的连续区间，即一次唤醒）和可选的 1 ms 均值波形。电压的最小值按 1 ms / 8 ms 均值取，单个采样点上有仪表换量程的毛刺，不代表供电跌落。
- 分析脚本按波形把事件分为分钟局刷、无联网全刷、联网三类（峰值超过 150 mA 视为联网），给出底电流和各类每天的电量，口径与 `docs/validation/WAKE-POWER-2026-11-11.md` 相同。深睡的判定用“80 ms 均值接近中位数”，不能用峰值：DC-DC 以十几毫安的短脉冲补电，单点峰值一直很高。
- 设备插着 USB 时由 USB 供电，仪表上的电流没有意义，所以串口记录和电量采集不能同时做。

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

- 手机设置的四个内置页（2026-12-01）：旧固件可读的配置写法（`pages` / `page_order`）、各字段的上限与中文提示、每种情况的渲染（含照片、农历、当天与过期），以及全部 494 联内置诗句用真实字库渲染时无缺字、无截断；
- 股票页保存画面（`frame_cache`）：只在同一页面、同一标识、未到下次刷新时间时复用；损坏或截短的文件被拒绝。

主机测试不能代替实屏、联网与功耗验收。

新闻测试使用真实 RSS 解析、font12 字宽测量和 RTC 校验，覆盖分块输入、CDATA/XML 实体、长标题跳过、时区/过期、304、缓存失败回退及取消。应用流程验证分钟唤醒不请求新闻，新闻只在成功天气或配网完成后请求；HTTP Date 校时在新闻下载前应用，避免多出的下载时间造成时钟回退。

主机测试脚本还生成 `build/host-tests/news_probe.exe`，可离线检查实际 RSS 快照并输出两种布局 PGM：

```powershell
./build/host-tests/news_probe.exe assets/fs <RSS文件> <抓取时的Unix时间> build/news-acceptance/news
```

预览中的天气字段是排版测试样本，新闻标题来自输入 RSS；该工具不访问网络或设备。

另有独立主机可执行文件：`station_tests.exe` 编译真实 `station_attempt.cpp`，模拟 IDF 扫描、认证与 DHCP 事件；`power_tests.exe` 编译真实 `power.cpp`，验证定时器加 GPIO 双唤醒、仅 GPIO 睡眠、长按松手和上下拉；`app_tests.exe` 直接运行真实 `app_main.cpp`，注入网络/屏幕/睡眠边界，检查连续唤醒、配网超时、互联网/FS/BUSY 故障和按键恢复，以及即时切页（短按回到天气页重画快照、本地页先画后校时、切到股票页直接显示保存的画面且过了刷新点重新下载）。`clock_tests.exe` 同样运行真实 `app_main.cpp`，让取天气和全刷消耗时间，检查全刷跨过分钟边界后 1 秒内更正时钟，而不是保留上一分钟。`contract_tests.exe` 按页面调用顺序运行真实配网处理器、草稿规则与配置保存（不回传密码、手机校时规则、完成前天气过期、旧接口，以及页面内容、设备端预览和照片的保存与删除）；`weather_tests.exe` 运行真实 `weather.cpp`，检查 404/302 地区失效、限流与临时故障的分类。断网重试（5 分钟复查、之后在天气时段内每小时）、跨零点本地重画、离线天气画面按天顺延、走时速率的学习与补偿、失时时钟页与内嵌提示字形也在主机测试内。

### 日用省电选项

日用默认 `WEATHER_DIAGNOSTICS=n`、日志 Warn、`WEATHER_DYNAMIC_FREQUENCY=n`。启用诊断只提高应用详细日志，不增加启动延时。DFS 实验选项启用 `PM_ENABLE` 并设置 40–160MHz，自动轻睡始终关闭；未量得可重复的收益前不要将它改为日用默认。

`WEATHER_EPD_LIGHT_SLEEP=y`（默认）：2.9D 刷屏 BUSY 等待和 ≥10 ms 固定延时中 MCU 轻睡，仅在 Wi-Fi 未启动时使用；关闭后恢复原轮询等待，用于 A/B 功耗测量。`BOOTLOADER_SKIP_VALIDATE_IN_DEEP_SLEEP=y`：深睡唤醒不重新校验整个应用镜像（会保留 16 字节 RTC 内存），因此改动该项后必须连同引导程序一起烧录（`flash.ps1` 会写 0x0）。前提是不启用安全启动、不做 OTA 分区切换。

`ESP_SLEEP_GPIO_ENABLE_INTERNAL_RESISTORS` 必须关闭：GPIO0 无外部上拉，等待松手时使用 HIGH 唤醒，但仍须保留内部上拉；IDF 默认自动电阻逻辑会改成下拉。构建对此有检查，`sdkconfig.defaults` 已给出正确值。更改默认配置后必须核对 `build/config/sdkconfig.h`，旧 `sdkconfig` 不会自动采用所有新默认值。

## 配网页面本地模拟（2026-12-01）

不接设备也能在电脑浏览器里打开配网页，用来改页面文案和样式：

```powershell
$env:WEATHER_HOST_CXX = 'C:\path	o\g++.exe'
python tools/portal_mock/server.py --port 8765    # 浏览器打开 http://localhost:8765
```

`server.py` 提供 `main/portal/index.html` 和模拟的 `/api/v1`（Wi-Fi 与天气立即成功）。页面预览由真实的绘制代码生成：脚本用主机 g++ 编译 `tools/portal_mock/feature_render.cpp`，需要 IDF 自带的 cJSON（`$IDF_PATH` 或 `C:/esp/v5.5.5/esp-idf`）。在 Claude 桌面应用里可用 `.claude/launch.json` 的 `portal-mock` 配置启动。它不替代真实设备上的热点、TLS 和保存流程。

## 配网页面浏览器测试

首次安装测试工具（只写入忽略的 build 目录）：

```powershell
npm install --prefix build/ui-test-tools --no-save --package-lock=false playwright
node tools/test_portal_ui.cjs
```

使用本机 Edge headless；其他 Chromium 路径用 `WEATHER_BROWSER` 指定。设备接口用模拟器响应，检查自动扫描、认证失败、地区搜索、草稿刷新恢复、开放隐藏网络、断连恢复、保存失败、完成响应丢失、加密网络空密码草稿刷新、完成时天气已过期后的重试入口与超时页，输出截图至 `build/portal-ui/`。这不替代 ESP32 的真实 AP+STA、TLS 或手机 captive portal 验证。

主任务栈为 16 KB（`sdkconfig.defaults`）：配网会话、天气 TLS 与新闻请求都在主任务上，不要调回 10 KB。

QR 依赖固定为 espressif/qrcode 0.2.0；第一次主机测试前需 IDF 构建下载依赖。构建使用完整 CA 证书包，应用仍须小于 0x1B0000（1,769,472 字节）。2026-12-01 加入手机设置页、内置诗句和即时切页后，应用为 1,312,624 字节，占 74.2%；加入异常保护后为 1,316,736 字节，占 74.4%。

### 即时按键与网络取消回归

主机测试另外编译真实 button.cpp、https.cpp、time_sync.cpp 和 portal.cpp：
button_tests 验证定时采样、跨睡眠事件和长按松手；network_tests 验证 DNS 迟到回调、
TLS/响应读取/持续流取消、证书配置、16 KB 限制及 SNTP 取消；
portal_tests 验证真实 HTTP handler 与会话循环的取消/保存先后、忙碌退出和超时。

tools/idf_tls_poll_fix.cmake 在构建目录生成 ESP-TLS 源码副本，仅为异步连接
select 每次重建 fd_set，避免 50ms 轮询超时后永远等不到慢连接。
不修改安装的 SDK；SDK 源码不再匹配时会停止构建，须先审查兼容性。
按键和取消延迟的主机模拟不代替实机计时。
