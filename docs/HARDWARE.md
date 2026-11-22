# Board1 硬件

ESP32-C3（rev 0.4，4 MB Flash，DIO 40 MHz，CPU 160 MHz），CH343 USB 转串口接 UART0（TX GPIO21 / RX GPIO20，115200）。电池经 DC-DC 供电，GPIO1 接 2 倍电池分压（用户 2026-11-22 确认，原理图：BAT → R12 300 kΩ → GPIO1 → R15 300 kΩ → GND，C18 1 µF 并在 GPIO1 对地；4.2 V 时引脚约 2.1 V）。没有 VBUS 检测、充电状态脚、外部 RTC、I²C 传感器和屏幕电源开关。

| 信号 | GPIO | 说明 |
|---|---|---|
| EPD SCLK | 6 | SPI2，模式 0 |
| EPD MOSI | 7 | |
| EPD CS | 10 | 软件片选；深睡时保持高 |
| EPD DC | 4 | 深睡时保持 |
| EPD RST | 5 | 深睡时保持当前电平 |
| EPD BUSY | 3 | 输入；2.9D 低电平忙，WX29 高电平忙 |
| 配置键 | 0 | 低有效，内部上拉；唤醒时按住进入配网 |
| 电池分压 | 1 | ADC1，12 dB 衰减，曲线拟合校准；倍率 2（`WEATHER_BATTERY_SCALE_X1000`）。2026-11-22：COM8 那块板插 USB 读 4122 mV，合理；COM4 那块板插 USB 和仅电池时都读满量程（原始值 4095，换算 5882 mV），开内部约 45 kΩ 下拉后仍有 2855 mV。引脚 ≥2.9 V 超出分压在 4.2 V 时的约 2.1 V，与原理图不符，疑为这块板贴片或焊接异常（如 R15 未贴或虚焊，引脚只经 R12 接电池），尚未用万用表确认；下拉测试受 C18 放电时间影响（RC 约数十毫秒），不能据此判断节点阻抗。待测：仅电池时 BAT 与 C18 上端对地电压（正常应为一半），断电量 R15。用户实测分压处 3.28 V，插拔 USB 相同：符合 R15 开路时 GPIO1 经 R12 被芯片钳到约 3.3 V 的情况。固件把满量程读数记为 `clipped`，不显示图标 |
| USB 检测 | — | 无。GPIO20 只作 UART0 RX（接 CH343 TXD）。2026-11-22 试过用它判断 USB（短暂下拉 RX，再把本机 TX 拉低 300 ms 看 RX 是否回落）：COM4、COM10 两块板仅电池供电时 RX 都保持高，说明 CH343 的 IO 在无 USB 时仍有电，判断无效，已从固件移除。需要区分 USB 时只能加检测线，例如 USB 5V → 100 kΩ → 空闲 GPIO（如未连接的 GPIO18）→ 150 kΩ → GND（引脚约 3.0 V，高于 0.75×VDD） |

引脚在 menuconfig “Weather station → Board pins” 中配置（`main/Kconfig.projbuild`），代码只通过 `main/board/board.h` 使用。

## 屏幕

| 型号 | 配置值 | 控制器特性 | 状态 |
|---|---|---|---|
| EPD_2IN9D（WFS0290CF19LW / WF0290T6PCF） | `epd2in9d`（10） | BUSY 低忙，用 0x71 查询并 20 ms 复查；深睡丢失 RAM，由 RTC 保留整帧并在局刷前恢复两个图层；SPI 1 MHz | Board1 已实测 |
| HINK-E029A01 | `wx29`（0） | BUSY 高忙；深睡模式 1 保留 RAM，只刷时钟窗口；SPI 20 MHz | Board1 已实测全刷；未配置型号时自动识别 |

两款屏幕共用 128×296 帧缓冲格式（`components/epd/include/epd/canvas.h`），但协议、时序和刷新策略各自独立实现。
