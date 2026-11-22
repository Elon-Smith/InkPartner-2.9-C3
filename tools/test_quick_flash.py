"""Run with python -m unittest discover -s tools -p test_quick_flash.py -v.

Process fixtures never access serial ports. Resource checks use the real firmware LittleFS core.
"""
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import quick_flash as qf


class FlashTests(unittest.TestCase):
    def run_child(self, source):
        events = []
        with tempfile.TemporaryDirectory() as directory:
            log = Path(directory) / "flash.log"
            qf.execute([sys.executable, "-u", "-c", source], log, lambda *event: events.append(event))
            return events, log.read_text(encoding="utf-8")

    def test_success_requires_marker_and_zero_exit(self):
        for source, expected in [
            ("print('INK29_RESULT:FLASH_OK')", True),
            ("print('finished')", False),
            ("print('INK29_RESULT:FLASH_OK'); exit(1)", False),
            ("print('INK29_RESULT:CHECK_OK')", False),
        ]:
            with self.subTest(source=source):
                events, log = self.run_child(source)
                self.assertEqual(events[-1][1][0], expected)
                self.assertIn("Exit code:", log)

    def test_connection_error_is_actionable_and_preserved(self):
        events, log = self.run_child("print('INK29_STAGE:FLASH'); print('Failed to connect: No serial data received'); exit(2)")
        self.assertIn(("stage", "FLASH"), events)
        self.assertIn("重新插拔 USB", events[-1][1][1])
        self.assertNotIn("按住 IO0，按一下 EN", events[-1][1][1])
        self.assertIn("Failed to connect", log)
        self.assertIn("退出码：2", events[-1][1][1])

    def test_spawn_failure_is_reported(self):
        events = []
        with tempfile.TemporaryDirectory() as directory:
            qf.execute([str(Path(directory) / "missing.exe")], Path(directory) / "log", lambda *e: events.append(e))
        self.assertFalse(events[-1][1][0])
        self.assertIn("无法完成操作", events[-1][1][1])

    def test_diagnostics(self):
        for stage, text, expected in [
            ("FLASH", "PermissionError: Access is denied", "占用"),
            ("FLASH", "Invalid head of packet", "115200"),
            ("CHECK", "Partition table mismatch", "安全检查"),
            ("BUILD", "ESP-IDF activation script not found", "ESP-IDF 5.5"),
            ("BUILD", "compilation terminated", "尚未开始烧录"),
        ]:
            with self.subTest(text=text):
                self.assertIn(expected, qf.diagnose(stage, text))

    def test_rejects_invalid_parameters(self):
        for port, baud in [("COM1; exit", 460800), ("COM0", 460800), ("COM8", 999)]:
            with self.assertRaises(ValueError):
                qf.command(port, baud)
        with self.assertRaises(ValueError):
            qf.command("COM8", 460800, mode="ship; exit")
        with patch.object(qf.shutil, "which", return_value=None):
            with self.assertRaisesRegex(RuntimeError, "PowerShell 7"):
                qf.command("COM8", 460800)

    def test_full_reinstall_erases_first_and_always_writes_four_images(self):
        from flash_device import rewrite_flash
        from flash_package import load_package, images, RESOURCES
        from types import SimpleNamespace
        import hashlib
        folder, _ = load_package()
        for mode in ('ship', 'test'):
            with self.subTest(mode=mode):
                # Arbitrary previous data/layout: the workflow must not read or gate on it.
                memory = bytearray(b"\x37" * 0x400000)
                events = []
                def erase(esp, args):
                    events.append('erase')
                    memory[:] = b"\xff" * len(memory)
                def write(esp, args):
                    events.append('write')
                    self.assertEqual([a for a, f in args.addr_filename], [a for a, _ in images(mode).values()])
                    self.assertEqual(memory, b"\xff" * len(memory))
                    for address, file in args.addr_filename:
                        data = file.read()
                        memory[address:address + len(data)] = data
                esp = SimpleNamespace(flash_md5sum=lambda a,n: hashlib.md5(memory[a:a+n]).hexdigest())
                rewrite_flash(SimpleNamespace(erase_flash=erase, write_flash=write), esp, folder, mode)
                self.assertEqual(events, ['erase', 'write'])
                self.assertEqual(memory[0x9000:0x10000], b"\xff" * 0x7000)
                self.assertEqual(memory[0x1c0000:], (folder / RESOURCES[mode]).read_bytes())
        with self.assertRaises(ValueError):
            rewrite_flash(SimpleNamespace(), SimpleNamespace(), folder, 'other')

    def test_erase_or_image_failure_stops_before_writing(self):
        from flash_device import rewrite_flash
        from flash_package import load_package
        from unittest.mock import Mock
        folder, _ = load_package()
        api = Mock()
        esp = Mock()
        esp.flash_md5sum.return_value = 'wrong'
        with self.assertRaisesRegex(RuntimeError, '整片擦除校验失败'):
            rewrite_flash(api, esp, folder, 'ship')
        api.write_flash.assert_not_called()
        api.reset_mock()
        api.erase_flash.side_effect = RuntimeError('erase failed')
        with self.assertRaisesRegex(RuntimeError, 'erase failed'):
            rewrite_flash(api, esp, folder, 'ship')
        api.write_flash.assert_not_called()
        api.reset_mock(side_effect=True)
        with tempfile.TemporaryDirectory() as directory:
            with self.assertRaises(FileNotFoundError):
                rewrite_flash(api, esp, Path(directory), 'ship')
        api.erase_flash.assert_not_called()

    BATTERY_OK = "IP29_BATTERY/1 status=ok mv=3987\n"

    def test_boot_requires_positive_receipt_and_rejects_faults(self):
        from flash_device import boot_status
        self.assertIsNone(boot_status("Hash of data verified."))
        self.assertIsNone(boot_status("ESP-ROM:esp32c3"))
        self.assertIsNone(boot_status(self.BATTERY_OK))
        self.assertEqual(boot_status(self.BATTERY_OK + "IP29_READY/1 display"), "display")
        with self.assertRaises(RuntimeError):
            boot_status('IP29_FACTORY/1 {"event":"WAITING"}')
        for text in ("LittleFS mount failed", "safe sleep", "Guru Meditation", "IP29_READY/1 display\nsafe sleep"):
            with self.assertRaises(RuntimeError):
                boot_status(text)

    def test_boot_requires_valid_battery_adc(self):
        from flash_device import battery_mv, boot_status
        self.assertEqual(battery_mv(self.BATTERY_OK), 3987)
        self.assertIsNone(battery_mv("ESP-ROM:esp32c3"))
        # Screen works but the divider check failed or never printed: not a pass.
        for battery in ("IP29_BATTERY/1 status=clipped mv=clipped\n",  # open R15: pin above range
                        "IP29_BATTERY/1 status=error mv=error\n",
                        "IP29_BATTERY/1 status=range mv=5100\n", ""):
            for mode, receipt in (("test", "IP29_READY/1 display"), ("ship", self.ARMED)):
                with self.subTest(battery=battery, mode=mode), self.assertRaisesRegex(RuntimeError, '电池 ADC'):
                    boot_status(battery + receipt, mode)
        # A bad divider fails at once, without waiting for the display receipt.
        with self.assertRaisesRegex(RuntimeError, 'R12/R15'):
            boot_status("IP29_BATTERY/1 status=clipped mv=clipped\n", 'ship')

    @staticmethod
    def factory_event(name, detail='x'):
        return 'IP29_FACTORY/1 {"event":"%s","detail":"%s","mac":"[redacted]"}\n' % (name, detail)

    ARMED = ''.join('IP29_FACTORY/1 {"event":"%s","detail":"x","mac":"[redacted]"}\n' % name
                    for name in ('BEGIN', 'RESOURCES_OK', 'DISPLAY_OK', 'SLEEP_ARMED'))

    def test_shipping_boot_requires_full_factory_sequence(self):
        from flash_device import boot_status
        event = self.factory_event
        armed = self.BATTERY_OK + self.ARMED
        self.assertEqual(boot_status(armed, 'ship'), 'shipping-sleep')
        # Partial progress is not success: the label refresh or the marker arm may still fail.
        self.assertIsNone(boot_status(self.BATTERY_OK + event('BEGIN') + event('RESOURCES_OK') + event('DISPLAY_OK'), 'ship'))
        self.assertIsNone(boot_status('ESP-ROM:esp32c3', 'ship'))
        for text in (armed + event('FAIL', 'marker-arm'), event('FAIL', 'font12'),
                     event('FAIL', 'panel-refresh-or-poweroff'), event('WAITING'),
                     'IP29_READY/1 display', armed + 'Guru Meditation'):
            with self.subTest(text=text), self.assertRaises(RuntimeError):
                boot_status(text, 'ship')
        # A shipping receipt never satisfies the test mode, and vice versa.
        self.assertIsNone(boot_status(armed, 'test'))

    def test_shipping_marker_matches_firmware_rule(self):
        import flash_package as fp
        folder, _ = fp.load_package()
        marker = (folder / fp.MARKER).read_bytes()
        self.assertEqual(marker, fp.firmware_marker())
        self.assertTrue(marker.startswith(b'INKPARTNER_FACTORY_V1\n'))
        for bad in (b'', b'INKPARTNER_FACTORY_V1\n\n', b'INKPARTNER_FACTORY_V1\nab c\n',
                    b'INKPARTNER_FACTORY_V1\nabc', b'INKPARTNER_FACTORY_V1\n' + b'a' * 65 + b'\n'):
            self.assertFalse(fp.marker_valid(bad), bad)
        self.assertTrue(fp.marker_valid(b'INKPARTNER_FACTORY_V1\n' + b'a' * 64 + b'\n'))
        fp.check_resource_table(folder / 'assets')

    def test_only_shipping_image_carries_marker(self):
        from flash_package import load_package, MARKER
        folder, _ = load_package()
        check = lambda image, *marker: subprocess.run(
            [str(folder / 'fscheck.exe'), 'check', str(folder / image), str(folder / 'assets'), *marker], capture_output=True)
        marker = str(folder / MARKER)
        self.assertEqual(check('resources-ship.bin', marker).returncode, 0)
        self.assertNotEqual(check('resources-ship.bin').returncode, 0)   # marker present -> not a test image
        self.assertEqual(check('resources.bin').returncode, 0)
        self.assertNotEqual(check('resources.bin', marker).returncode, 0)  # test image has no marker
        with tempfile.TemporaryDirectory() as directory:
            other = Path(directory) / 'other'
            other.write_bytes(b'INKPARTNER_FACTORY_V1\nsomething-else\n')
            self.assertNotEqual(check('resources-ship.bin', str(other)).returncode, 0)

    def test_gui_defaults_to_shipping_and_passes_mode(self):
        with patch.object(qf.shutil, "which", return_value="pwsh.exe"):
            self.assertEqual(qf.command("COM8", 460800)[-2:], ["-Mode", "ship"])
            self.assertEqual(qf.command("COM8", 460800, mode="test")[-2:], ["-Mode", "test"])
        events, _ = self.run_child("print('INK29_RESULT:FLASH_OK')")
        self.assertIn("IO0", events[-1][1][1])
        source = (qf.ROOT / 'tools/quick_flash.py').read_text(encoding='utf-8')
        self.assertIn('tk.StringVar(value="ship")', source)

    def test_package_and_resource_image(self):
        from flash_package import load_package
        folder, _ = load_package()
        result = subprocess.run([str(folder / 'fscheck.exe'), 'check', str(folder / 'resources.bin'), str(folder / 'assets')], capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        with tempfile.TemporaryDirectory() as directory:
            blank = Path(directory) / 'blank.bin'
            blank.write_bytes(b"\xff" * 0x240000)
            before = blank.read_bytes()
            result = subprocess.run([str(folder / 'fscheck.exe'), 'check', str(blank), str(folder / 'assets')], capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(blank.read_bytes(), before)

    def test_worker_has_no_build_and_check_only_never_connects(self):
        from flash_device import main
        with patch.object(sys, 'argv', ['flash_device.py', '--port', 'COM99', '--check-only']), patch('flash_device.flash') as flash:
            main()
            flash.assert_not_called()
        worker = (qf.ROOT / 'tools/quick_flash_run.ps1').read_text()
        self.assertNotIn('build.ps1', worker)
        self.assertNotIn('prepare_quick_flash', worker)

    def test_real_esptool_bootloader_header_adapter(self):
        # Exercise the actual pinned esptool code, without opening any serial port.
        script = '''
from flash_device import write_arguments
from flash_package import load_package
from esptool.cmds import _update_image_flash_params
from esptool.targets.esp32c3 import ESP32C3ROM
folder, _ = load_package()
image = (folder / 'bootloader.bin').read_bytes()
rom = ESP32C3ROM.__new__(ESP32C3ROM)
assert _update_image_flash_params(rom, 0, write_arguments([]), image) == image
'''
        python = Path(r'C:/Espressif/tools/python/v5.5.5/venv/Scripts/python.exe')
        if not python.exists():
            self.skipTest('Pinned ESP-IDF Python not installed on this host')
        result = subprocess.run([str(python), '-c', script], cwd=qf.ROOT / 'tools', capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_stale_or_damaged_package_blocks_before_connection(self):
        from flash_device import main
        for target, value in [('flash_package.source_digest', 'changed-source'), ('flash_package.sha', 'bad-file-hash')]:
            with self.subTest(target=target), patch(target, return_value=value), patch.object(sys, 'argv', ['flash_device.py', '--port', 'COM99']), patch('flash_device.flash') as flash:
                with self.assertRaises(RuntimeError):
                    main()
                flash.assert_not_called()


if __name__ == "__main__":
    unittest.main()
