"""One connection: erase all Flash, install all four images, verify and check boot.

Destructive by design: the user explicitly requested replacement of all device data.
Modes: ship writes the resource image holding factory.pending, so the board shows
the brand page and deep-sleeps until the first IO0 press; test boots into setup.
"""
import argparse
from contextlib import ExitStack
import hashlib
import re
import time
from types import SimpleNamespace
from flash_package import MODES, images, load_package

def write_arguments(images):
    return SimpleNamespace(chip='esp32c3', addr_filename=images, flash_mode='dio', flash_freq='40m', flash_size='4MB',
        compress=True, no_compress=False, no_stub=False, force=False, encrypt=False,
        encrypt_files=None, ignore_flash_encryption_efuse_setting=False, erase_all=False)

def rewrite_flash(esptool, esp, folder, mode):
    # Open all package images before erasing. No legacy partition/resource gate:
    # this entry point always replaces the entire Flash, including NVS/config.
    selected = images(mode)
    with ExitStack() as stack:
        files = [(address, stack.enter_context((folder / name).open('rb')))
                 for name, (address, _) in selected.items()]
        print('INK29_STAGE:ERASE', flush=True)
        print('正在清空全部 4 MB Flash：旧程序、Wi-Fi 设置、NVS 和资源将被删除。', flush=True)
        esptool.erase_flash(esp, SimpleNamespace(force=False))
        if esp.flash_md5sum(0, 0x400000) != hashlib.md5(b'\xff' * 0x400000).hexdigest():
            raise RuntimeError('整片擦除校验失败，已停止写入。请重试。')
        print('整片擦除校验通过。', flush=True)
        print('INK29_STAGE:FLASH', flush=True)
        esptool.write_flash(esp, write_arguments(files))
    for name, (offset, _) in selected.items():
        expected_md5 = hashlib.md5((folder / name).read_bytes()).hexdigest()
        if esp.flash_md5sum(offset, (folder / name).stat().st_size) != expected_md5:
            raise RuntimeError('写入后校验失败：' + name)
    # NVS and PHY start clean; the firmware may regenerate calibration on boot.
    if esp.flash_md5sum(0x9000, 0x7000) != hashlib.md5(b'\xff' * 0x7000).hexdigest():
        raise RuntimeError('NVS/PHY 清空校验失败')
    print('四段写入与设备端校验通过；旧设置已清空。', flush=True)

BATTERY = re.compile(r'IP29_BATTERY/1 status=(\w+) mv=(\w+)')

def battery_mv(text):
    """Cell millivolts from the cold-boot divider check; None before it is printed.

    The firmware prints it first on every cold boot (before the display), so a
    display receipt without it means it will not come.
    """
    match = BATTERY.search(text)
    if not match:
        return None
    status, mv = match.groups()
    if status != 'ok':
        raise RuntimeError(f'电池 ADC 检测失败（{status}，读数 {mv}）：GPIO1 分压读数不是电池电压。'
                           '请检查电池是否接好、分压电阻 R12/R15 是否虚焊或缺件（正常分压点约 2 V）。')
    return int(mv)

def boot_status(text, mode='test'):
    if re.search(r'LittleFS mount failed|safe sleep|Guru Meditation|panic|Brownout|invalid header|IP29_FACTORY/1.*"event":"FAIL"', text, re.I):
        raise RuntimeError('启动失败：' + text.strip()[-1400:])
    if 'IP29_FACTORY/1' in text and '"event":"WAITING"' in text:
        # A freshly erased board holds a pending marker, never an armed one.
        raise RuntimeError('启动出现非预期的出厂等待状态，未判定成功。')
    battery = battery_mv(text)
    if mode == 'ship':
        if 'IP29_READY/1 display' in text:
            raise RuntimeError('出货镜像没有进入品牌页休眠，而是显示了其他画面；未判定成功。')
        # Firmware order: battery check -> BEGIN -> RESOURCES_OK -> DISPLAY_OK -> SLEEP_ARMED -> deep sleep.
        if not all(f'"event":"{event}"' in text for event in ('RESOURCES_OK', 'DISPLAY_OK', 'SLEEP_ARMED')):
            return None
        status = 'shipping-sleep'
    elif 'IP29_READY/1 display' in text:
        status = 'display'
    else:
        return None
    if battery is None:
        raise RuntimeError('屏幕已正常显示，但没有收到电池 ADC 检测结果（IP29_BATTERY）；未判定成功。')
    return status

def flash(port, baud, folder, manifest, mode):
    import esptool
    if esptool.__version__ != '4.12.0':
        raise RuntimeError('本工具需要已验证的 esptool 4.12.0')
    print('INK29_STAGE:CONNECT', flush=True)
    esp = esptool.detect_chip(port, baud=115200)
    try:
        if esp.CHIP_NAME != 'ESP32-C3' or esp.secure_download_mode or esp.get_secure_boot_enabled() or esp.get_flash_encryption_enabled():
            raise RuntimeError('仅支持未加密的 ESP32-C3 Board1')
        esp = esp.run_stub()
        # A disconnect must end this job; never reconnect and accidentally write a swapped board.
        esp.WRITE_FLASH_ATTEMPTS = 1
        esp.change_baud(baud)
        esp.flash_spi_attach(0)
        if esptool.detect_flash_size(esp) != '4MB':
            raise RuntimeError('设备 Flash 容量不是 4 MB')
        esp.flash_set_parameters(0x400000)
        rewrite_flash(esptool, esp, folder, mode)
        print('INK29_STAGE:BOOT', flush=True)
        # Keep the same serial handle: no gap that could miss early boot failures.
        esp._port.baudrate = 115200
        esp._port.timeout = 0.2
        esp._port.reset_input_buffer()
        esp.hard_reset()
        text, ready_at, status = '', None, None
        deadline = time.monotonic() + 90
        while time.monotonic() < deadline:
            chunk = esp._port.read(4096).decode('utf-8', 'replace')
            if chunk:
                chunk = re.sub(r'"mac":"[^"]+"', '"mac":"[redacted]"', chunk)
                print(chunk, end='', flush=True)
                text = (text + chunk)[-20000:]
                status = boot_status(text, mode)
                if status and ready_at is None:
                    ready_at = time.monotonic()
            if ready_at and time.monotonic() - ready_at >= 3:
                print('\nINK29_BOOT:' + status, flush=True)
                print(f'屏幕驱动与电池 ADC 检测均通过（电池 {battery_mv(text) / 1000:.2f} V）。', flush=True)
                if mode == 'ship':
                    print('品牌页已显示，设备已进入仅 IO0 唤醒的出货休眠。可直接拔线装箱；'
                          '重新通电仍保持休眠，用户按一下右侧 IO0 后进入配网。', flush=True)
                print('INK29_RESULT:FLASH_OK', flush=True)
                return
        receipt = '品牌页休眠' if mode == 'ship' else '刷屏完成'
        raise RuntimeError(f'固件已写入，但 90 秒内未收到{receipt}回执；未判定成功。请检查设备按键、电源及日志。')
    finally:
        esp._port.close()

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--port', required=True)
    parser.add_argument('--baud', type=int, choices=(115200, 460800), default=460800)
    parser.add_argument('--mode', choices=MODES, default='ship')
    parser.add_argument('--check-only', action='store_true')
    args = parser.parse_args()
    if not re.fullmatch(r'COM[1-9][0-9]*', args.port):
        raise RuntimeError('串口名称无效')
    print('INK29_STAGE:CHECK', flush=True)
    folder, manifest = load_package()
    label = '出货（品牌页休眠，IO0 激活）' if args.mode == 'ship' else '测试（直接配网）'
    print('固定烧录包：' + folder.name + '；版本：' + manifest['version'] + '；模式：' + label, flush=True)
    if args.check_only:
        print('INK29_RESULT:CHECK_OK'); return
    flash(args.port, args.baud, folder, manifest, args.mode)

if __name__ == '__main__':
    try:
        main()
    except Exception as exc:
        print('\nINK29_ERROR: ' + str(exc), flush=True)
        raise SystemExit(1)
