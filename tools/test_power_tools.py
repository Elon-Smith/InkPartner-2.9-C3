"""Tests for tools/power: the IoT Power capture (with a fake meter API, no USB
device) and the capture analysis.

  python -m unittest discover -s tools -p test_power_tools.py
"""
from __future__ import annotations

import csv
import json
import sys
import tempfile
import threading
import time
import types
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent / 'power'))
import analyze_capture as analysis  # noqa: E402
import iot_power_capture as cap  # noqa: E402


class FakeMeter:
    """Scripted stand-in for iot_parser.dll: 0x04 (ack), then packets."""

    def __init__(self, packets, forever=False, openable=True, ack=True):
        self.script = [0x04] if ack else []
        self.packets = list(packets)  # (id, current_ma, voltage_v) or (id, [800 currents], voltage_v)
        self.forever = forever
        self.openable = openable
        self.current = None
        self.closed = False
        self.next_id = 1000

    def iot_uart_open_usb(self, name, size):
        return 1 if self.openable else 0

    def iot_uart_send_initial(self):
        pass

    def iot_uart_request_close(self):
        self.closed = True

    def iot_parse(self):
        if self.script:
            return self.script.pop(0)
        if self.closed:
            return 0xFF
        if self.packets:
            self.current = self.packets.pop(0)
            return 0x01
        if self.forever:
            time.sleep(0.002)
            self.current = (self.next_id, 0.4, 4.0)
            self.next_id += 1
            return 0x01
        if not self.script and not self.packets:
            time.sleep(0.01)
            return 0xFF
        return 0

    def iot_get_class(self):
        return 4

    def iot_get_pack_id(self):
        return self.current[0]

    def iot_get_current(self, i):
        value = self.current[1]
        return value[i] if isinstance(value, list) else value

    def iot_get_voltage(self, i):
        return self.current[2]

    def iot_get_power_on(self):
        return 1

    def iot_get_set_voltage(self):
        return 4000

    def iot_get_set_current(self):
        return 1000


def rows(path: Path) -> list[dict]:
    with path.open(encoding='utf-8', newline='') as f:
        return list(csv.DictReader(f))


class EventDetectorTest(unittest.TestCase):
    def test_merges_short_pauses_and_splits_long_ones(self):
        found = []
        d = cap.EventDetector(3.0, 0.32, found.append)
        t = 0.0

        def feed(ma, blocks, volts=4.0):
            nonlocal t
            for _ in range(blocks):
                d.feed(t, 'utc', ma, ma + 1, volts, volts - 0.1)
                t += cap.BLOCK_S

        feed(0.4, 10)
        feed(20.0, 50)   # 0.4 s
        feed(0.4, 20)    # 0.16 s pause: same event
        feed(100.0, 25, volts=3.8)  # 0.2 s
        feed(0.4, 60)    # 0.48 s quiet: closes
        feed(20.0, 10)
        d.flush()
        self.assertEqual(len(found), 2)
        first = found[0]
        self.assertAlmostEqual(first['duration_s'], 0.76, places=2)
        expected_mas = 20.0 * 0.4 + 0.4 * 0.16 + 100.0 * 0.2
        self.assertAlmostEqual(first['charge_uah'], expected_mas / 3.6, places=4)
        self.assertAlmostEqual(first['peak_ma'], 101.0)
        self.assertAlmostEqual(first['min_v'], 3.7)  # the lowest block value fed in
        self.assertEqual(first['truncated'], 0)
        self.assertEqual(found[1]['truncated'], 1)  # cut by the end of the data

    def test_a_hole_in_the_data_truncates_the_event(self):
        found = []
        d = cap.EventDetector(3.0, 0.32, found.append)
        d.feed(0.0, 'utc', 20.0, 21.0, 4.0, 4.0)
        d.hole()
        self.assertEqual(len(found), 1)
        self.assertEqual(found[0]['truncated'], 1)
        self.assertFalse(d.active())


class SegmentTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.prefix = Path(self.dir.name) / 'capture'

    def tearDown(self):
        self.dir.cleanup()

    def run_segment(self, meter, until=None, **kw):
        return cap.run_segment(meter, 'CC-TEST', self.prefix, 1, until or time.time() + 30, active_ma=3.0,
                               merge_gap_s=0.32, wave=kw.pop('wave', False), **kw)

    def test_records_until_the_meter_closes_and_counts_losses(self):
        packets = [(i, 0.4, 4.0) for i in range(15)]             # warm-up, not recorded
        packets += [(100 + i, 0.5, 4.0) for i in range(10)]
        packets += [(111 + i, 0.5, 4.0) for i in range(5)]        # id 110 lost
        packets += [(116, [float('nan')] * 800, 4.0)]             # bad reading: skipped
        packets += [(117 + i, 0.5, 4.0) for i in range(4)]
        code = self.run_segment(FakeMeter(packets))
        self.assertEqual(code, cap.BROKEN)
        summary = json.loads((self.prefix.parent / 'capture.seg001.summary.json').read_text(encoding='utf-8'))
        self.assertEqual(summary['packets'], 19)
        self.assertEqual(summary['lost'], 2)   # id 110 and the bad packet 116
        self.assertEqual(summary['bad'], 1)
        self.assertEqual(summary['end'], 'error')
        self.assertAlmostEqual(summary['valid_s'], 19 * 0.08)
        self.assertAlmostEqual(summary['charge_mah'], 0.5 * 19 * 0.08 / 3600, places=9)
        self.assertAlmostEqual(summary['energy_mwh'], 2.0 * 19 * 0.08 / 3600, places=9)
        data = rows(self.prefix.parent / 'capture.seg001.csv')
        self.assertEqual(len(data), 19)
        self.assertEqual([r['lost_packets_before'] for r in data if r['lost_packets_before'] != '0'], ['1', '1'])
        self.assertEqual(data[-1]['t_s'], f'{(120 - 100) * 0.08:.2f}')

    def test_activity_becomes_an_event_with_waveform(self):
        wake = [0.4] * 80 + [25.0] * 640 + [0.4] * 80   # 64 ms at 25 mA inside one packet
        packets = [(i, 0.4, 4.0) for i in range(15)]
        packets += [(200, 0.4, 4.0), (201, wake, 3.9)] + [(202 + i, 0.4, 4.0) for i in range(8)]
        self.assertEqual(self.run_segment(FakeMeter(packets), wave=True), cap.BROKEN)
        events = rows(self.prefix.parent / 'capture.seg001.events.csv')
        self.assertEqual(len(events), 1)
        self.assertAlmostEqual(float(events[0]['duration_s']), 0.064, places=3)
        self.assertAlmostEqual(float(events[0]['charge_uah']), 25.0 * 0.064 / 3.6, places=4)
        self.assertEqual(events[0]['truncated'], '0')
        wave_rows = rows(self.prefix.parent / 'capture.seg001.wave.csv')
        self.assertGreaterEqual(len(wave_rows), 160)  # the active packet plus the one before it
        self.assertAlmostEqual(max(float(r['current_ma']) for r in wave_rows), 25.0)

    def test_stop_file_and_deadline_end_cleanly(self):
        meter = FakeMeter([(i, 0.4, 4.0) for i in range(15)], forever=True)
        stop = self.prefix.parent / 'capture.stop'
        threading.Timer(0.4, lambda: stop.write_text('stop')).start()
        self.assertEqual(self.run_segment(meter, status_every_s=0.1), cap.OK)
        summary = json.loads((self.prefix.parent / 'capture.seg001.summary.json').read_text(encoding='utf-8'))
        self.assertEqual(summary['end'], 'stop file')
        self.assertGreater(summary['packets'], 5)
        status = json.loads((self.prefix.parent / 'capture.status.json').read_text(encoding='utf-8'))
        self.assertAlmostEqual(status['current_ma'], 0.4)

    def test_busy_or_silent_meter_is_reported(self):
        self.assertEqual(self.run_segment(FakeMeter([], openable=False)), cap.CANNOT_OPEN)
        summary = json.loads((self.prefix.parent / 'capture.seg001.summary.json').read_text(encoding='utf-8'))
        self.assertEqual(summary['end'], 'cannot open')


class SupervisorTest(unittest.TestCase):
    def test_restarts_after_a_broken_segment_and_reports_the_gap(self):
        with tempfile.TemporaryDirectory() as folder:
            prefix = Path(folder) / 'capture'
            clock = {'now': 1000.0}
            outcomes = [(cap.BROKEN, 120.0), (cap.CANNOT_OPEN, 0.0), (cap.OK, 300.0)]
            slept = []

            def spawn(segment):
                code, valid = outcomes[segment - 1]
                packets = int(valid / 0.08)
                cap.write_json(prefix.with_name(f'capture.seg{segment:03d}.summary.json'), {
                    'segment': segment, 'packets': packets, 'lost': 0, 'dropped': 0, 'bad': 0, 'valid_s': valid,
                    'charge_mah': 0.5 * valid / 3600, 'energy_mwh': 2.0 * valid / 3600, 'events': 2 if packets else 0,
                    'mean_v': 4.0, 'min_v': 3.9, 'peak_ma': 300.0, 'end': 'x', 'error': ''})
                clock['now'] += valid
                return code

            def sleep(seconds):
                slept.append(seconds)
                clock['now'] += seconds

            args = types.SimpleNamespace(out=prefix, seconds=3600.0, dll=Path('x.dll'), device='CC-TEST', wave=False,
                                         active_ma=3.0, merge_gap=0.32)
            code = cap.supervise(args, spawn=spawn, sleep=sleep, now=lambda: clock['now'])
            total = json.loads(prefix.with_name('capture.summary.json').read_text(encoding='utf-8'))
            self.assertEqual(code, 5)  # data, but not one unbroken record
            self.assertEqual(total['segments'], 3)
            self.assertEqual(total['segments_with_data'], 2)
            self.assertEqual(total['gaps'], 1)
            self.assertEqual(total['failed_starts'], 1)
            self.assertAlmostEqual(total['valid_s'], 420.0)
            self.assertAlmostEqual(total['mean_ma'], 0.5)
            self.assertAlmostEqual(total['mah_per_day'], 12.0)
            self.assertFalse(total['complete'])
            # After a segment with data the next attempt comes quickly; a failed start waits longer.
            self.assertEqual(sum(slept[:1]), 1.0)
            self.assertEqual(len(slept), 1 + 2)

    def test_retry_delay_is_bounded(self):
        self.assertEqual([cap.retry_delay(n) for n in (0, 1, 2, 3, 10)], [1.0, 2.0, 4.0, 8.0, 60.0])


class AnalysisTest(unittest.TestCase):
    def test_classifies_wakes_and_projects_a_day(self):
        with tempfile.TemporaryDirectory() as folder:
            prefix = Path(folder) / 'capture'
            # One hour: floor 0.40 mA, 60 clock wakes, 2 full refreshes, 1 network wake.
            with prefix.with_name('capture.seg001.csv').open('w', encoding='utf-8', newline='') as f:
                w = csv.writer(f)
                w.writerow(cap.PACKET_FIELDS)
                for i in range(45000):
                    # Sleep packets still show converter pulses of 15 mA; 2% of the packets are wakes.
                    mean = '9.000000' if i % 50 == 0 else '0.400000'
                    w.writerow(('utc', f'{i * 0.08:.2f}', i, 0, 800, '4.000000', '3.990000', '4.010000',
                                mean, '0.300000', '15.000000', '0', '0'))
            with prefix.with_name('capture.seg001.events.csv').open('w', encoding='utf-8', newline='') as f:
                w = csv.DictWriter(f, cap.EVENT_FIELDS)
                w.writeheader()
                for i in range(60):
                    w.writerow({'start_utc': 'u', 'start_s': i * 60, 'duration_s': 0.8, 'charge_uah': 1.75,
                                'mean_ma': 7.9, 'peak_ma': 40, 'mean_v': 4.0, 'min_v': 3.98, 'truncated': 0})
                for i in range(2):
                    w.writerow({'start_utc': 'u', 'start_s': 1800 * i + 5, 'duration_s': 3.9, 'charge_uah': 10.0,
                                'mean_ma': 9.2, 'peak_ma': 45, 'mean_v': 4.0, 'min_v': 3.97, 'truncated': 0})
                w.writerow({'start_utc': 'u', 'start_s': 3000, 'duration_s': 6.8, 'charge_uah': 45.0,
                            'mean_ma': 23.8, 'peak_ma': 350, 'mean_v': 3.95, 'min_v': 3.71, 'truncated': 0})
                w.writerow({'start_utc': 'u', 'start_s': 3100, 'duration_s': 0.008, 'charge_uah': 0.02,
                            'mean_ma': 7.9, 'peak_ma': 31, 'mean_v': 3.96, 'min_v': 3.85, 'truncated': 0})
            cap.write_json(prefix.with_name('capture.seg001.summary.json'), {
                'segment': 1, 'packets': 45000, 'lost': 0, 'dropped': 0, 'bad': 0, 'valid_s': 3600.0,
                'charge_mah': 0.4 + (60 * 1.75 + 2 * 10 + 45) / 1000, 'energy_mwh': 2.3, 'events': 63, 'mean_v': 4.0,
                'min_v': 3.71, 'peak_ma': 350.0, 'mean_ma': 0.57, 'end': 'time up', 'error': ''})
            report = analysis.analyze(prefix)
            self.assertAlmostEqual(report['floor_ma'], 0.4, places=3)
            kinds = {k['kind']: k for k in report['kinds']}
            self.assertEqual(kinds['clock']['count'], 60)
            self.assertEqual(kinds['blip']['count'], 1)
            self.assertAlmostEqual(report['quiet_fraction'], 0.98, places=3)
            self.assertEqual(kinds['refresh']['count'], 2)
            self.assertEqual(kinds['network']['count'], 1)
            self.assertAlmostEqual(kinds['network']['min_v'], 3.71)
            # Charge above the floor: 1.75 uAh minus 0.8 s of 0.4 mA.
            self.assertAlmostEqual(kinds['clock']['net_uah_each'], 1.75 - 0.4 * 0.8 / 3.6, places=3)
            self.assertAlmostEqual(report['floor_mah_per_day'], 0.4 * 24, places=2)
            self.assertAlmostEqual(report['mah_per_day'], report['mean_ma'] * 24)
            text = analysis.render(report)
            self.assertIn('mAh/day', text)
            self.assertIn('network', text)


if __name__ == '__main__':
    unittest.main()
