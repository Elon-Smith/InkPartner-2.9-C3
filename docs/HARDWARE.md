# Board1 硬件

ESP32-C3（rev 0.4，4 MB Flash，DIO 40 MHz，CPU 160 MHz），CH343 USB 转串口接 UART0（TX GPIO21 / RX GPIO20，115200），仅 USB 供电。没有外部 RTC、I²C 传感器和屏幕电源开关；GPIO1 的 2 倍电池分压不使用。

| 信号 | GPIO | 说明 |
|---|---|---|
| EPD SCLK | 6 | SPI2，模式 0 |
| EPD MOSI | 7 | |
| EPD CS | 10 | 软件片选；深睡时保持高 |
| EPD DC | 4 | 深睡时保持 |
| EPD RST | 5 | 深睡时保持当前电平 |
| EPD BUSY | 3 | 输入；2.9D 低电平忙，WX29 高电平忙 |
| 配置键 | 0 | 低有效，内部上拉；唤醒时按住进入配网 |

引脚在 menuconfig “Weather station → Board pins” 中配置（`main/Kconfig.projbuild`），代码只通过 `main/board/board.h` 使用。

## 屏幕

| 型号 | 配置值 | 控制器特性 | 状态 |
|---|---|---|---|
| EPD_2IN9D（WFS0290CF19LW / WF0290T6PCF） | `epd2in9d`（10） | BUSY 低忙，用 0x71 查询并 20 ms 复查；深睡丢失 RAM，由 RTC 保留整帧并在局刷前恢复两个图层；SPI 1 MHz | Board1 已实测 |
| HINK-E029A01 | `wx29`（0） | BUSY 高忙；深睡模式 1 保留 RAM，只刷时钟窗口；SPI 20 MHz | Board1 已实测全刷；未配置型号时自动识别 |

两款屏幕共用 128×296 帧缓冲格式（`components/epd/include/epd/canvas.h`），但协议、时序和刷新策略各自独立实现。
