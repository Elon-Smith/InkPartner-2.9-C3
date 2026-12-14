"""One connection: erase all Flash, install all four images, verify and check boot.

Destructive by design: the user explicitly requested replacement of all device data.
Modes: ship writes the resource image holding factory.pending, so the board shows
the brand page and deep-sleeps until the first IO0 press; test boots into setup.
"""
import argparse
from contextlib import ExitStack
import hashlib
import re
import sys
import time
from types import SimpleNamespace
from flash_package import MODES, images, load_package

def write_arguments(images):
    return SimpleNamespace(chip='esp32c3', addr_filename=images, flash_mode='dio', flash_freq='40m', flash_size='4MB',
        compress=True, no_compress=False, no_stub=False, force=False, encrypt=False,
        encrypt_files=None, ignore_flash_encryption_efuse_setting=False, erase_all=False)

FLASH_SIZE = 0x400000

def blank_gaps(spans, size=FLASH_SIZE):
    """Ranges no image covers, given (address, length) spans; NVS/PHY is always one."""
    gaps, cursor = [], 0
    for address, length in sorted(spans):
        if address > cursor:
            gaps.append((cursor, address - cursor))
        cursor = max(cursor, address + length)
    if cursor < size:
        gaps.append((cursor, size - cursor))
    return gaps

def rewrite_flash(esptool, esp, folder, mode):
    # Open all package images before erasing. No legacy partition/resource gate:
    # this entry point always replaces the entire Flash, including NVS/config.
    selected = images(mode)
    with ExitStack() as stack:
        files = [(address, stack.enter_context((folder / name).open('rb')))
                 for name, (address, _) in selected.items()]
        gaps = blank_gaps([(address, (folder / name).stat().st_size) for name, (address, _) in selected.items()])
        print('INK29_STAGE:ERASE', flush=True)
        print('正在清空全部 4 MB Flash：旧程序、Wi-Fi 设置、NVS 和资源将被删除。', flush=True)
        esptool.erase_flash(esp, SimpleNamespace(force=False))
        print('INK29_STAGE:FLASH', flush=True)
        # esptool verifies each written image's MD5 on the device ("Hash of data verified").
        esptool.write_flash(esp, write_arguments(files))
    # Every byte is now either a verified image or must still be blank, which
    # proves the old program, NVS/PHY and settings are gone without hashing 4 MB twice.
    for address, length in gaps:
        if esp.flash_md5sum(address, length) != hashlib.md5(b'\xff' * length).hexdigest():
            raise RuntimeError(f'空白区校验失败（0x{address:06x}–0x{address + length:06x}），旧数据可能未清除。请重试。')
    print('四段写入校验与空白区校验均通过；旧程序和旧设置已清空。', flush=True)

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

# Seconds to wait, before anything is erased, for a port another program holds
# ('busy') or one that is not usable yet or dropped while connecting ('gone').
# 45 outlasts the longest foreign probe seen (Hachimodock: 40 s on a silent board).
PORT_WAITS = {'busy': 45, 'gone': 10}
PORT_NOTES = {
    'busy': '串口 {port} 暂时被其他程序占用，正在等待释放（最多 {limit} 秒）…',
    'gone': '串口 {port} 暂时不可用（设备可能仍在被系统识别），正在等待（最多 {limit} 秒）…'}
PORT_ERRORS = {
    'busy': '串口 {port} 一直被其他程序占用（已等待 {limit} 秒）。请退出正在使用或会自动探测串口的程序'
            '（串口监视器、设备伴侣类桌面软件等）后重试；不必重新插拔 USB。',
    'gone': '串口 {port} 无法使用或连接反复中断（已等待 {limit} 秒）。请确认设备仍然连接、数据线可靠，'
            '并在串口列表中重新选择后重试。'}

def open_port(port):
    """Open the way esptool does, keeping the handle so a failed attempt can be closed and retried."""
    import serial
    handle = serial.serial_for_url(port, exclusive=True, do_not_open=True)
    if sys.platform == 'win32':
        # RTS/DTR are active low; released lines keep the open itself from resetting the chip.
        handle.rts = False
        handle.dtr = False
    handle.open()
    return handle

def prepare(esptool, handle, baud):
    """Chip checks and stub start on an open port; returns the stub loader at `baud`."""
    esp = esptool.detect_chip(handle, baud=115200)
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
    return esp

def connect(esptool, port, baud, opener=open_port, clock=time.monotonic, sleep=time.sleep):
    """Open `port` and return the stub loader, waiting out a busy or still-enumerating port.

    A freshly plugged board is often held for a few seconds by other software that
    probes new serial ports, or drops once while Windows finishes installing it.
    Nothing has been erased yet, so reopening the same port cannot hit a half-written
    board. Chip-level failures (no response, wrong chip) are not retried.
    """
    import serial
    since = {}
    while True:
        handle = None
        try:
            handle = opener(port)
            return prepare(esptool, handle, baud)
        except BaseException as exc:
            if handle is not None:
                try:
                    handle.close()
                except Exception:
                    pass  # A vanished device must not hide the original error.
            if not isinstance(exc, serial.SerialException):
                raise
            # pyserial folds the OS error into the text. Only a refused open means
            # "in use"; the same code after the open means the device went away.
            kind = 'busy' if handle is None and 'PermissionError' in str(exc) else 'gone'
            limit = PORT_WAITS[kind]
            if kind not in since:
                since[kind] = clock()
                print('INK29_NOTE:' + PORT_NOTES[kind].format(port=port, limit=limit), flush=True)
                print(f'等待原因（原始错误）：{exc}', flush=True)  # tells a refused open from a dead device
            elif clock() - since[kind] >= limit:
                raise RuntimeError(PORT_ERRORS[kind].format(port=port, limit=limit) + f'\n原始错误：{exc}') from exc
        sleep(0.5)

MAC = re.compile(r'"mac":"[^"]+"')

def boot_lines(pending, chunk):
    """Complete device lines with MACs redacted, and the unfinished rest.

    A read can end mid-line; redacting each read on its own would let a split
    "mac" value through, and passing CR LF on doubles every line in the log.
    """
    lines = (pending + chunk).split('\n')
    return [MAC.sub('"mac":"[redacted]"', line.rstrip('\r')) for line in lines[:-1]], lines[-1]

def flash(port, baud, folder, manifest, mode):
    import esptool
    if esptool.__version__ != '4.12.0':
        raise RuntimeError('本工具需要已验证的 esptool 4.12.0')
    print('INK29_STAGE:CONNECT', flush=True)
    esp = connect(esptool, port, baud)
    try:
        rewrite_flash(esptool, esp, folder, mode)
        print('INK29_STAGE:BOOT', flush=True)
        # Keep the same serial handle: no gap that could miss early boot failures.
        esp._port.baudrate = 115200
        esp._port.timeout = 0.2
        esp._port.reset_input_buffer()
        esp.hard_reset()
        text, tail, ready_at, status = '', '', None, None
        deadline = time.monotonic() + 90
        while time.monotonic() < deadline:
            lines, tail = boot_lines(tail, esp._port.read(4096).decode('utf-8', 'replace'))
            if lines:
                print('\n'.join(lines), flush=True)
                text = (text + '\n'.join(lines) + '\n')[-20000:]
                status = boot_status(text, mode)
                if status and ready_at is None:
                    ready_at = time.monotonic()
            if ready_at and time.monotonic() - ready_at >= 3:
                print('INK29_BOOT:' + status, flush=True)
                print(f'屏幕驱动与电池 ADC 检测均通过（电池 {battery_mv(text) / 1000:.2f} V）。', flush=True)
                if mode == 'ship':
                    print('品牌页已显示，设备已进入仅 IO0 唤醒的出货休眠。可直接拔线装箱；'
                          '重新通电仍保持休眠，用户按一下右侧 IO0 后进入配网。', flush=True)
                print('INK29_RESULT:FLASH_OK', flush=True)
                return
        if tail:
            print(MAC.sub('"mac":"[redacted]"', tail), flush=True)
        receipt = '品牌页休眠' if mode == 'ship' else '刷屏完成'
        raise RuntimeError(f'固件已写入，但 90 秒内未收到{receipt}回执；未判定成功。请检查设备按键、电源及日志。')
    finally:
        esp._port.close()

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--port', required=True)
    parser.add_argument('--baud', type=int, choices=(115200, 460800, 921600, 1500000, 2000000), default=921600)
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
