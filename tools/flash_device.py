"""One connection: erase all Flash, install all four images, verify and check boot.

Destructive by design: the user explicitly requested replacement of all device data.
"""
import argparse
from contextlib import ExitStack
import hashlib
import re
import time
from types import SimpleNamespace
from flash_package import IMAGES, load_package

def write_arguments(images):
    return SimpleNamespace(chip='esp32c3', addr_filename=images, flash_mode='dio', flash_freq='40m', flash_size='4MB',
        compress=True, no_compress=False, no_stub=False, force=False, encrypt=False,
        encrypt_files=None, ignore_flash_encryption_efuse_setting=False, erase_all=False)

def rewrite_flash(esptool, esp, folder):
    # Open all package images before erasing. No legacy partition/resource gate:
    # this entry point always replaces the entire Flash, including NVS/config.
    with ExitStack() as stack:
        images = [(address, stack.enter_context((folder / name).open('rb')))
                  for name, (address, _) in IMAGES.items()]
        print('INK29_STAGE:ERASE', flush=True)
        print('正在清空全部 4 MB Flash：旧程序、Wi-Fi 设置、NVS 和资源将被删除。', flush=True)
        esptool.erase_flash(esp, SimpleNamespace(force=False))
        if esp.flash_md5sum(0, 0x400000) != hashlib.md5(b'\xff' * 0x400000).hexdigest():
            raise RuntimeError('整片擦除校验失败，已停止写入。请重试。')
        print('整片擦除校验通过。', flush=True)
        print('INK29_STAGE:FLASH', flush=True)
        esptool.write_flash(esp, write_arguments(images))
    for name, (offset, _) in IMAGES.items():
        expected_md5 = hashlib.md5((folder / name).read_bytes()).hexdigest()
        if esp.flash_md5sum(offset, (folder / name).stat().st_size) != expected_md5:
            raise RuntimeError('写入后校验失败：' + name)
    # NVS and PHY start clean; the firmware may regenerate calibration on boot.
    if esp.flash_md5sum(0x9000, 0x7000) != hashlib.md5(b'\xff' * 0x7000).hexdigest():
        raise RuntimeError('NVS/PHY 清空校验失败')
    print('四段写入与设备端校验通过；旧设置已清空。', flush=True)

def boot_status(text):
    if re.search(r'LittleFS mount failed|safe sleep|Guru Meditation|panic|Brownout|invalid header|IP29_FACTORY/1.*"event":"FAIL"', text, re.I):
        raise RuntimeError('启动失败：' + text.strip()[-1400:])
    if 'IP29_READY/1 display' in text:
        return 'display'
    if 'IP29_FACTORY/1' in text and '"event":"WAITING"' in text:
        raise RuntimeError('启动出现非预期的出厂等待状态，未判定成功。')
    return None

def flash(port, baud, folder, manifest):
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
        rewrite_flash(esptool, esp, folder)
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
                status = boot_status(text)
                if status and ready_at is None:
                    ready_at = time.monotonic()
            if ready_at and time.monotonic() - ready_at >= 3:
                print('\nINK29_BOOT:' + status, flush=True)
                print('INK29_RESULT:FLASH_OK', flush=True)
                return
        raise RuntimeError('固件已写入，但 90 秒内未收到刷屏完成回执；未判定成功。请检查设备按键、电源及日志。')
    finally:
        esp._port.close()

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--port', required=True)
    parser.add_argument('--baud', type=int, choices=(115200, 460800), default=460800)
    parser.add_argument('--check-only', action='store_true')
    args = parser.parse_args()
    if not re.fullmatch(r'COM[1-9][0-9]*', args.port):
        raise RuntimeError('串口名称无效')
    print('INK29_STAGE:CHECK', flush=True)
    folder, manifest = load_package()
    print('固定烧录包：' + folder.name + '；版本：' + manifest['version'], flush=True)
    if args.check_only:
        print('INK29_RESULT:CHECK_OK'); return
    flash(args.port, args.baud, folder, manifest)

if __name__ == '__main__':
    try:
        main()
    except Exception as exc:
        print('\nINK29_ERROR: ' + str(exc), flush=True)
        raise SystemExit(1)
