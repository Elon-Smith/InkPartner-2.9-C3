"""Tests for the summary of tools/serial_soak.py (no serial port needed).

  python -m unittest discover -s tools -p test_serial_soak.py
"""
from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import serial_soak as soak  # noqa: E402


def log(entries) -> list[str]:
    return [f'2026-12-01T12:00:00.000+00:00 {seconds:10.2f} {text}\n' for seconds, text in entries]


class SummaryTest(unittest.TestCase):
    def test_counts_wakes_paths_and_reports_nothing_when_clean(self):
        entries = [(0.0, '# record started on COM23'), (0.1, '# port open')]
        for minute in range(60):
            t = 5 + minute * 60
            entries.append((t, 'rst:0x5 (DSLEEP),boot:0xf (SPI_FAST_FLASH_BOOT)'))
            if minute == 30:
                entries.append((t + 6.5, 'IP29_POWER/1 mv=4012 bars=5'))
                entries.append((t + 10.2, 'IP29_READY/1 display'))
                entries.append((t + 10.3, 'IP29_WAKE/1 cause=timer path=weather awake_ms=10300 radio_ms=2900 conn_ms=1400 '
                                          'result=ok mv=4012 heap_min=181000 stack_min=9200 sleep_s=49'))
            else:
                entries.append((t + 0.8, f'IP29_WAKE/1 cause=timer path=clock awake_ms={780 + minute} radio_ms=0 conn_ms=0 '
                                         'result=ok mv=0 heap_min=250000 stack_min=11000 sleep_s=59'))
        report = soak.summarize(log(entries))
        self.assertEqual(report['wakes'], 60)
        self.assertEqual(report['resets'], {'DSLEEP': 60})
        self.assertEqual(report['full_refreshes'], 1)
        self.assertEqual(report['gaps_over_90s'], 0)
        self.assertEqual(report['paths']['clock']['awake_ms']['n'], 59)
        self.assertEqual(report['paths']['clock']['awake_ms']['min'], 780)
        self.assertEqual(report['paths']['weather']['radio_ms']['max'], 2900)
        self.assertEqual(report['paths']['weather']['conn_ms']['median'], 1400)
        self.assertNotIn('radio_ms', report['paths']['clock'])
        self.assertEqual(report['battery_mv']['min'], 4012)
        self.assertEqual(report['heap_min'], 181000)
        self.assertEqual(report['stack_min'], 9200)
        self.assertTrue(report['clean'])
        text = soak.render(report)
        self.assertIn('| clock | 59 |', text)
        self.assertIn('没有异常复位', text)

    def test_flags_resets_faults_gaps_and_port_loss(self):
        entries = [
            (1.0, 'rst:0x5 (DSLEEP),boot:0xf (SPI_FAST_FLASH_BOOT)'),
            (61.0, 'rst:0x5 (DSLEEP),boot:0xf (SPI_FAST_FLASH_BOOT)'),
            (62.0, 'E (310) power: wake budget exceeded'),
            (63.0, 'rst:0x5 (DSLEEP),boot:0xf (SPI_FAST_FLASH_BOOT)'),
            (63.5, 'E (512) app: wake budget exceeded; safe sleep'),
            (3700.0, 'rst:0x10 (RTCWDT_RTC_RST),boot:0xf (SPI_FAST_FLASH_BOOT)'),
            (3700.4, 'IP29_DIAG/1 faults=2 wake_timeout=1 panic=0 wdt=1 brownout=0 panel=0 fs=0 lowbat=0 last=wdt '
                     'last_at=1790000000 last_mv=3990'),
            (3700.6, 'W (420) wifi: connection failed class=3 stage=2 reason=201 after 10012ms'),
            (3701.0, '# port lost: device disconnected'),
            (3720.0, 'rst:0x1 (POWERON),boot:0xf (SPI_FAST_FLASH_BOOT)'),
            (3720.3, 'IP29_DIAG/1 faults=0'),
        ]
        report = soak.summarize(log(entries))
        self.assertEqual(report['resets'], {'DSLEEP': 3, 'RTCWDT_RTC_RST': 1, 'POWERON': 1})
        self.assertEqual(report['gaps_over_90s'], 1)
        self.assertAlmostEqual(report['longest_gap_s'], 3637.0)
        self.assertEqual(report['port_losses'], 1)
        self.assertFalse(report['clean'])
        joined = '\n'.join(report['trouble'])
        self.assertIn('reset RTCWDT_RTC_RST', joined)
        self.assertIn('wake budget exceeded', joined)
        self.assertIn('stored faults: faults=2', joined)
        self.assertNotIn('POWERON', joined)
        self.assertEqual(report['stored_faults'], 'faults=0')  # the latest line
        self.assertIn('W wifi: connection failed class=N stage=N reason=N after Nms', report['log_lines'])
        self.assertIn('需要关注', soak.render(report))


if __name__ == '__main__':
    unittest.main()
