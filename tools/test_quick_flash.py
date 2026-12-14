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
    def run_child(self, source, **options):
        events = []
        with tempfile.TemporaryDirectory() as directory:
            log = Path(directory) / "flash.log"
            qf.execute([sys.executable, "-u", "-c", source], log, lambda *event: events.append(event), **options)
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

    DENIED = "PermissionError(13, '拒绝访问。', None, 5)"

    def test_raw_serial_errors_are_interpreted_on_chinese_windows(self):
        # The OS text is Chinese here; it must not pass as one of the worker's own messages.
        busy = qf.diagnose("CONNECT", "INK29_ERROR: Could not open COM9, the port is busy or doesn't exist.\n"
                                      f"(could not open port 'COM9': {self.DENIED})")
        self.assertIn("占用", busy)
        self.assertIn("不必重新插拔", busy)  # replugging restarts whatever probes the port
        self.assertNotIn("Could not open", busy)
        missing = qf.diagnose("CONNECT", "INK29_ERROR: Could not open COM18, the port is busy or doesn't exist.\n"
                                         "(could not open port 'COM18': FileNotFoundError(2, '系统找不到指定的文件。', None, 2))")
        self.assertIn("串口不存在", missing)
        dropped = qf.diagnose("FLASH", f"INK29_ERROR: ClearCommError failed ({self.DENIED})")
        self.assertIn("中断", dropped)
        self.assertNotIn("占用", dropped)
        own = "电池 ADC 检测失败（clipped，读数 clipped）"
        self.assertEqual(qf.diagnose("BOOT", "INK29_ERROR: " + own), own)

    def connect(self, opener, prepare):
        """Run flash_device.connect on a fake clock; returns (result or error, opens, output, seconds)."""
        import contextlib
        import io
        import flash_device as fd
        now, opened, output = [0.0], [], io.StringIO()
        def open_once(port):
            opened.append(port)
            return opener(len(opened))
        def sleep(seconds):
            now[0] += seconds
        with patch.object(fd, 'prepare', side_effect=prepare), contextlib.redirect_stdout(output):
            try:
                result = fd.connect(None, 'COM9', 921600, opener=open_once, clock=lambda: now[0], sleep=sleep)
            except Exception as exc:
                result = exc
        return result, opened, output.getvalue(), now[0]

    def test_connect_waits_for_a_port_another_program_holds(self):
        import serial
        from unittest.mock import Mock
        handle = Mock()
        def opener(attempt):
            if attempt < 4:
                raise serial.SerialException(f"could not open port 'COM9': {self.DENIED}")
            return handle
        result, opened, output, waited = self.connect(opener, lambda esptool, port, baud: 'stub')
        self.assertEqual(result, 'stub')
        self.assertEqual(len(opened), 4)
        self.assertEqual(output.count('INK29_NOTE:'), 1)
        self.assertIn('占用', output)
        self.assertEqual(waited, 1.5)
        handle.close.assert_not_called()  # the job keeps this handle

    def test_connect_gives_up_on_a_port_that_stays_busy(self):
        import serial
        def opener(attempt):
            raise serial.SerialException(f"could not open port 'COM9': {self.DENIED}")
        result, opened, _, waited = self.connect(opener, None)
        self.assertIsInstance(result, RuntimeError)
        self.assertRegex(str(result), '^串口 COM9 一直被其他程序占用')
        self.assertIn('不必重新插拔', str(result))
        self.assertEqual(qf.diagnose("CONNECT", "INK29_ERROR: " + str(result)), str(result))
        self.assertGreaterEqual(waited, 45)  # longer than the longest foreign probe seen (40 s)
        self.assertLess(waited, 47)

    def test_connect_reopens_after_the_device_drops_and_closes_the_dead_handle(self):
        import serial
        from unittest.mock import Mock
        handles, calls = [], []
        def opener(attempt):
            if attempt == 1:
                raise serial.SerialException("could not open port 'COM9': FileNotFoundError(2, '系统找不到指定的文件。', None, 2)")
            handles.append(Mock())
            return handles[-1]
        def prepare(esptool, port, baud):
            calls.append(port)
            if len(calls) == 1:  # same OS code as "busy", but after the open: the device went away
                raise serial.SerialException(f"ClearCommError failed ({self.DENIED})")
            return 'stub'
        result, opened, output, _ = self.connect(opener, prepare)
        self.assertEqual(result, 'stub')
        self.assertEqual(len(opened), 3)
        handles[0].close.assert_called_once()
        handles[1].close.assert_not_called()
        self.assertEqual(output.count('INK29_NOTE:'), 1)
        self.assertNotIn('占用', output)
        # A port that never comes back is given up sooner than a busy one.
        result, _, _, waited = self.connect(lambda attempt: handles[0], lambda *a: (_ for _ in ()).throw(
            serial.SerialException("WriteFile failed")))
        self.assertRegex(str(result), '^串口 COM9 无法使用')
        self.assertGreaterEqual(waited, 10)
        self.assertLess(waited, 12)

    def test_connect_does_not_retry_chip_failures(self):
        from unittest.mock import Mock
        handle = Mock()
        for error in (RuntimeError('Failed to connect to Espressif device: No serial data received.'),
                      RuntimeError('仅支持未加密的 ESP32-C3 Board1')):
            with self.subTest(error=str(error)):
                handle.reset_mock()
                result, opened, output, waited = self.connect(lambda attempt: handle, lambda *a: (_ for _ in ()).throw(error))
                self.assertIs(result, error)
                self.assertEqual((len(opened), waited, output), (1, 0.0, ''))
                handle.close.assert_called_once()

    def test_boot_log_is_handled_line_by_line(self):
        from flash_device import boot_lines
        lines, rest = boot_lines('', 'ESP-ROM:esp32c3\r\nIP29_FACTORY/1 {"event":"BEGIN","ma')
        self.assertEqual((lines, rest), (['ESP-ROM:esp32c3'], 'IP29_FACTORY/1 {"event":"BEGIN","ma'))
        # A MAC split across two reads is still redacted, and CR LF does not double lines.
        lines, rest = boot_lines(rest, 'c":"AA:BB:CC:DD:EE:FF"}\r\nIP29_READY/1 display\r')
        self.assertEqual(lines, ['IP29_FACTORY/1 {"event":"BEGIN","mac":"[redacted]"}'])
        lines, rest = boot_lines(rest, '\n')
        self.assertEqual((lines, rest), (['IP29_READY/1 display'], ''))
        self.assertEqual(boot_lines('', ''), ([], ''))

    def test_rejects_invalid_parameters(self):
        for port, baud in [("COM1; exit", 460800), ("COM0", 460800), ("COM8", 999)]:
            with self.assertRaises(ValueError):
                qf.command(port, baud)
        with self.assertRaises(ValueError):
            qf.command("COM8", 460800, mode="ship; exit")
        with tempfile.TemporaryDirectory() as directory, patch.dict(qf.os.environ, {}, clear=False), \
                patch.object(qf, "IDF_PYTHON_ROOT", Path(directory)):
            qf.os.environ.pop("WEATHER_IDF_PYTHON", None)
            with self.assertRaisesRegex(RuntimeError, "ESP-IDF 5.5 的 Python"):
                qf.command("COM8", 460800)

    def test_worker_runs_idf_python_directly_at_supported_speeds(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for version in ("v5.5.2", "v5.5.10", "v5.4.9"):
                python = root / version / "venv/Scripts/python.exe"
                python.parent.mkdir(parents=True)
                python.write_bytes(b"")
            with patch.dict(qf.os.environ, {}, clear=False), patch.object(qf, "IDF_PYTHON_ROOT", root):
                qf.os.environ.pop("WEATHER_IDF_PYTHON", None)
                # Newest 5.5 venv wins by numeric version, not by string order.
                self.assertEqual(Path(qf.idf_python()), root / "v5.5.10/venv/Scripts/python.exe")
                args = qf.command("COM8", 921600)
                self.assertEqual(args[1:3], ["-u", str(qf.ROOT / "tools/flash_device.py")])
                self.assertNotIn("pwsh", " ".join(args).lower())
            with patch.dict(qf.os.environ, {"WEATHER_IDF_PYTHON": str(root / "v5.4.9/venv/Scripts/python.exe")}):
                self.assertEqual(Path(qf.idf_python()), root / "v5.4.9/venv/Scripts/python.exe")
        self.assertEqual(qf.BAUDS[0], 921600)
        self.assertIn(2000000, qf.BAUDS)
        runner = (qf.ROOT / 'tools/quick_flash_run.ps1').read_text(encoding='utf-8')
        for baud in qf.BAUDS:  # the command-line entry accepts every speed the window offers
            self.assertRegex(runner, rf'ValidateSet\([^)]*\b{baud}\b')
        with patch.object(qf, "idf_python", return_value="python.exe"):
            for baud in qf.BAUDS:
                self.assertIn(str(baud), qf.command("COM8", baud))
            self.assertEqual(qf.command("COM8", 921600, check_only=True)[-1], "--check-only")
        from flash_device import main
        for baud in qf.BAUDS:
            with self.subTest(baud=baud), patch.object(sys, 'argv', ['flash_device.py', '--port', 'COM99', '--baud', str(baud), '--check-only']):
                main()

    def test_old_logs_are_pruned(self):
        with tempfile.TemporaryDirectory() as directory:
            logs = Path(directory)
            for i in range(35):
                (logs / f"20261202-1100{i:02d}-000000.log").write_text("x")
            qf.prune_logs(logs)
            kept = sorted(p.name for p in logs.glob("*.log"))
            self.assertEqual(len(kept), qf.LOG_KEEP - 1)  # room for the next run's log
            self.assertEqual(kept[0], "20261202-110006-000000.log")

    def test_old_packages_are_pruned_after_publish(self):
        from flash_package import prune_packages
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name in ("old-a", "old-b", "failed", "current"):
                (root / name / "assets").mkdir(parents=True)
            (root / "stray.json").write_text("{}")
            self.assertEqual(prune_packages(root / "current", root), 3)
            self.assertEqual(sorted(p.name for p in root.iterdir()), ["current", "stray.json"])

    def test_log_records_stage_durations(self):
        events, log = self.run_child("print('INK29_STAGE:CHECK'); print('INK29_STAGE:CONNECT'); print('INK29_NOTE:等待串口'); "
                                     "print('INK29_STAGE:FLASH'); print('INK29_RESULT:FLASH_OK')",
                                     target="COM7  ·  CH343 | 921600 baud | 出货")
        summary = [data for kind, data in events if kind == "line" and data.startswith("阶段用时")]
        self.assertEqual(len(summary), 1)
        for name in ("校验", "连接", "写入", "合计"):
            self.assertEqual(summary[0].count(name), 1)  # the worker's own CHECK marker adds no second entry
        self.assertRegex(log, r"\[\s*\d+\.\ds\] INK29_STAGE:FLASH")
        self.assertIn("Target: COM7  ·  CH343 | 921600 baud", log)  # which board a log belongs to
        self.assertIn(("note", "等待串口"), events)
        self.assertTrue(events[-1][1][0])

    def test_result_of_the_previous_board_is_cleared_when_it_is_unplugged(self):
        import tkinter
        from types import SimpleNamespace
        port = lambda n, serial: SimpleNamespace(device=f"COM{n}", description=f"USB-Enhanced-SERIAL CH343 (COM{n})",
                                                 hwid=f"USB VID:PID=1A86:55D3 SER={serial}", vid=0x1A86)
        present = [port(9, "A")]
        try:
            window = tkinter.Tk()
        except tkinter.TclError as exc:
            self.skipTest(f"no display: {exc}")
        window.withdraw()
        from unittest.mock import Mock
        keeper = qf.PortKeeper(Mock(), start=False)  # never a real port
        try:
            with patch("serial.tools.list_ports.comports", side_effect=lambda: list(present)):
                app = qf.FlashApp(window, keeper=keeper)
                self.assertTrue(app.port.get().startswith("COM9"))
                self.assertEqual(keeper.target, "COM9")  # taken as soon as it is chosen
                keeper.step()
                app.keep()
                self.assertIn("已为烧录占住 COM9", app.hint.cget("text"))
                app.job = ("COM9", present[0].hwid)
                app.events.put(("done", (True, "ok")))
                app.poll()
                app.keep()
                self.assertIsNone(keeper.target)  # a board that passed is left alone
                app.events.put(("done", (False, "电池 ADC 检测失败\n进程退出码：1")))
                app.poll()
                app.keep()
                self.assertEqual(keeper.target, "COM9")  # a failed one is kept for the retry
                self.assertIn("操作失败", app.status.cget("text"))
                app.refresh_ports()  # nothing changed: the result stays
                self.assertIn("操作失败", app.status.cget("text"))
                present[:] = [port(13, "B")]  # the next board has its own serial number and COM number
                chosen = app.port.get()
                app.start()  # clicked before the list caught up: asks for one look, starts nothing
                self.assertFalse(app.busy)
                self.assertEqual(app.status.cget("text"), "请核对设备串口")
                self.assertIn("COM13", app.reason.cget("text"))
                self.assertNotEqual(app.port.get(), chosen)
                app.result = ("COM9", "USB VID:PID=1A86:55D3 SER=A", False, "电池 ADC 检测失败\n进程退出码：1")
                present[:] = [port(17, "C")]
                app.refresh_ports()
                self.assertEqual(app.status.cget("text"), "准备就绪")
                self.assertEqual(app.start_button.cget("text"), "一键清空并烧录")
                self.assertIn("COM17", app.reason.cget("text"))
                self.assertIn("上一块板（COM9）：操作失败 — 电池 ADC 检测失败", app.reason.cget("text"))
                self.assertNotIn("退出码", app.reason.cget("text"))
                app.keep()
                self.assertEqual(keeper.target, "COM17")
                app.busy = True  # the worker owns the port while a job runs
                app.keep()
                self.assertIsNone(keeper.target)
        finally:
            window.destroy()

    def test_port_keeper_takes_the_port_first_and_lets_go_on_demand(self):
        import serial
        from unittest.mock import Mock, PropertyMock
        handles = []
        failures = [serial.SerialException(f"could not open port 'COM9': {self.DENIED}")]
        def opener(device):
            if failures:
                raise failures.pop()
            handles.append(Mock(in_waiting=0, device=device))
            return handles[-1]
        keeper = qf.PortKeeper(opener, start=False)
        keeper.step()
        self.assertEqual((keeper.state, handles), ("idle", []))  # nothing chosen, nothing opened
        keeper.want("COM9")
        keeper.step()
        self.assertEqual(keeper.state, "busy")  # another program got there first: keep trying
        keeper.step()
        keeper.step()
        self.assertEqual((keeper.state, len(handles)), ("held", 1))  # opened once, then only kept
        # Unplugged: the dead handle is closed at once so the port can come back.
        type(handles[0]).in_waiting = PropertyMock(side_effect=serial.SerialException("ClearCommError failed"))
        failures.append(serial.SerialException("could not open port 'COM9': FileNotFoundError(2, 'x', None, 2)"))
        keeper.step()
        handles[0].close.assert_called_once()
        self.assertEqual(keeper.state, "missing")
        keeper.step()
        self.assertEqual((keeper.state, len(handles)), ("held", 2))
        keeper.want("COM13")  # another board chosen
        keeper.step()
        handles[1].close.assert_called_once()
        self.assertEqual((keeper.state, handles[2].device), ("held", "COM13"))
        keeper.release()  # the click: the worker needs the port now
        handles[2].close.assert_called_once()
        keeper.step()
        self.assertEqual((keeper.state, len(handles)), ("idle", 3))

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
                checked = []
                def md5(a, n):
                    checked.append((a, n))
                    return hashlib.md5(memory[a:a+n]).hexdigest()
                esp = SimpleNamespace(flash_md5sum=md5)
                rewrite_flash(SimpleNamespace(erase_flash=erase, write_flash=write), esp, folder, mode)
                self.assertEqual(events, ['erase', 'write'])
                self.assertEqual(memory[0x9000:0x10000], b"\xff" * 0x7000)
                self.assertEqual(memory[0x1c0000:], (folder / RESOURCES[mode]).read_bytes())
                # Only unwritten gaps are hashed (esptool verifies each image), and they
                # cover NVS/PHY and everything else no image occupies.
                self.assertTrue(any(a <= 0x9000 and a + n >= 0x10000 for a, n in checked))
                covered = sum(n for _, n in checked) + sum((folder / name).stat().st_size for name in images(mode))
                self.assertEqual(covered, 0x400000)
        with self.assertRaises(ValueError):
            rewrite_flash(SimpleNamespace(), SimpleNamespace(), folder, 'other')

    def test_stale_data_left_in_a_gap_is_rejected(self):
        from flash_device import rewrite_flash
        from flash_package import load_package
        from types import SimpleNamespace
        import hashlib
        folder, _ = load_package()
        for start in (0x9000, 0x1b0000):
            with self.subTest(start=hex(start)):
                memory = bytearray(b"\xff" * 0x400000)
                def write(esp, args):
                    for address, file in args.addr_filename:
                        data = file.read()
                        memory[address:address + len(data)] = data
                    memory[start:start + 16] = b"\x37" * 16  # an erase that missed old data
                esp = SimpleNamespace(flash_md5sum=lambda a, n: hashlib.md5(memory[a:a+n]).hexdigest())
                with self.assertRaisesRegex(RuntimeError, '空白区校验失败'):
                    rewrite_flash(SimpleNamespace(erase_flash=lambda *a: None, write_flash=write), esp, folder, 'ship')

    def test_erase_or_image_failure_stops_before_writing(self):
        from flash_device import rewrite_flash
        from flash_package import load_package
        from unittest.mock import Mock
        folder, _ = load_package()
        api = Mock()
        esp = Mock()
        esp.flash_md5sum.return_value = 'wrong'
        with self.assertRaisesRegex(RuntimeError, '空白区校验失败'):
            rewrite_flash(api, esp, folder, 'ship')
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
        with patch.object(qf, "idf_python", return_value="python.exe"):
            self.assertEqual(qf.command("COM8", 921600)[-2:], ["--mode", "ship"])
            self.assertEqual(qf.command("COM8", 921600, mode="test")[-2:], ["--mode", "test"])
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
