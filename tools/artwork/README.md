# 品牌页与资源校验数据

此目录仅生成固件素材，不连接串口、不烧录设备。Windows 量产烧录工具已按用户要求移除。

- `generate_firmware_data.py`：从已确认的 `assets/factory/shipping-screen.png` 和九项 `assets/fs/` 资源生成 `main/factory/generated.h` 及资源校验清单。需要 Python + Pillow。

当前固件保留出厂标签等待及右侧 IO0 首次启用逻辑。出货烧录（整片重装 + `factory.pending`）由根目录 `一键烧录.cmd` 的“出货模式”完成，见 `docs/BUILD.md`；它的标志内容取自此处生成的 `kMarker`。日常应用更新使用 `tools/flash.ps1`，只写引导程序、分区表和应用，不写 LittleFS 或 NVS。此目录本身不连接设备。
