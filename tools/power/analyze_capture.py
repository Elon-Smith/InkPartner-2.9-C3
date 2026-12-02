"""Turns an iot_power_capture.py run into the table used in the power records:
deep-sleep floor current, and per kind of wake its count, charge and share of
a day (same method as docs/validation/WAKE-POWER-2026-11-11.md).

  python analyze_capture.py build/power/run1/capture [--json out.json]

Kinds are told apart by the waveform alone, not by firmware state:
  network  peak above 150 mA (Wi-Fi transmitting): weather / stock / time sync
  refresh  no radio, 2 s or longer: a full refresh (maintenance or a local page)
  clock    no radio, shorter: the minute partial refresh, or an idle wake
  blip     under 0.1 s: a supply pulse that happened to cross the threshold

Deep sleep is not judged by a packet's peak: the DC-DC converter refills in
short pulses of 10-20 mA, so single samples are high all the time. A packet
counts as asleep when its *mean* is close to the median packet mean (the
device sleeps about 98% of the time, so the median is the sleep current).
"""
from __future__ import annotations

import argparse
import csv
import json
import statistics
import sys
from pathlib import Path

NETWORK_PEAK_MA = 150.0
REFRESH_MIN_S = 2.0
BLIP_MAX_S = 0.1


def quiet_limit(median_ma: float) -> float:
    """Packet means up to this are deep sleep (median plus a margin for noise)."""
    return max(2 * median_ma, median_ma + 0.3)


def segments(prefix: Path) -> list[Path]:
    return sorted(prefix.parent.glob(prefix.name + '.seg[0-9][0-9][0-9].csv'))


def kind_of(event: dict) -> str:
    if event['duration_s'] < BLIP_MAX_S:
        return 'blip'
    if event['peak_ma'] > NETWORK_PEAK_MA:
        return 'network'
    return 'refresh' if event['duration_s'] >= REFRESH_MIN_S else 'clock'


def analyze(prefix: Path) -> dict:
    files = segments(prefix)
    if not files:
        raise SystemExit(f'no segments found for {prefix}')
    valid_s = charge_mah = 0.0
    lost = 0
    means: list[float] = []
    v_sum = 0.0
    packets = 0
    min_v = float('inf')
    events: list[dict] = []
    for path in files:
        summary_path = path.with_name(path.name[:-4] + '.summary.json')
        summary = json.loads(summary_path.read_text(encoding='utf-8')) if summary_path.exists() else {}
        with path.open(encoding='utf-8', newline='') as f:
            segment_charge = 0.0
            for row in csv.DictReader(f):
                packets += 1
                mean = float(row['mean_current_ma'])
                seconds = int(row['samples']) / 10_000
                valid_s += seconds
                segment_charge += mean * seconds / 3600
                lost += int(row['lost_packets_before'])
                v_sum += float(row['mean_voltage_v'])
                min_v = min(min_v, float(row['min_voltage_v']))
                means.append(mean)
        charge_mah += segment_charge
        events_path = path.with_name(path.name[:-4] + '.events.csv')
        if events_path.exists():
            with events_path.open(encoding='utf-8', newline='') as f:
                for row in csv.DictReader(f):
                    event = {k: (row[k] if k == 'start_utc' else float(row[k])) for k in row}
                    event['segment'] = summary.get('segment', 0)
                    events.append(event)
    if not packets:
        raise SystemExit('the capture holds no packets')
    hours = valid_s / 3600
    limit = quiet_limit(statistics.median(means))
    quiet = [m for m in means if m <= limit]
    quiet_count = len(quiet)
    floor = statistics.fmean(quiet) if quiet else 0.0
    mean_ma = charge_mah / hours
    report = {'prefix': str(prefix), 'segments': len(files), 'valid_s': round(valid_s, 2), 'lost_packets': lost,
              'mean_v': v_sum / packets, 'min_v': min_v, 'mean_ma': mean_ma, 'mah_per_day': mean_ma * 24,
              'floor_ma': floor, 'floor_mah_per_day': floor * 24,
              'floor_share': floor / mean_ma if mean_ma else 0.0,
              'quiet_fraction': quiet_count / packets, 'truncated_events': sum(1 for e in events if e['truncated']),
              'kinds': []}
    whole = [e for e in events if not e['truncated']]
    for kind in ('clock', 'refresh', 'network', 'blip'):
        chosen = [e for e in whole if kind_of(e) == kind]
        if not chosen:
            continue
        net = [e['charge_uah'] - floor * e['duration_s'] / 3.6 for e in chosen]
        durations = [e['duration_s'] for e in chosen]
        per_day = len(chosen) / hours * 24
        report['kinds'].append({
            'kind': kind, 'count': len(chosen), 'per_day': per_day,
            'duration_s': statistics.fmean(durations), 'duration_min_s': min(durations),
            'duration_max_s': max(durations), 'uah_each': statistics.fmean(e['charge_uah'] for e in chosen),
            'net_uah_each': statistics.fmean(net), 'net_uah_max': max(net),
            'mah_per_day': per_day * statistics.fmean(net) / 1000,
            'peak_ma': max(e['peak_ma'] for e in chosen), 'min_v': min(e['min_v'] for e in chosen)})
    report['events_mah_per_day'] = sum(k['mah_per_day'] for k in report['kinds'])
    return report


def render(report: dict) -> str:
    lines = [
        f'采样 {report["valid_s"] / 3600:.2f} h（{report["segments"]} 段，丢包 {report["lost_packets"]}，'
        f'被截断的事件 {report["truncated_events"]}）',
        f'平均 {report["mean_ma"]:.4f} mA = **{report["mah_per_day"]:.2f} mAh/day**，'
        f'电压平均 {report["mean_v"]:.3f} V、最低 {report["min_v"]:.3f} V',
        '',
        '| 类别 | 次数 | 折合每天 | 单次时长 | 单次电量（扣除底电流） | 每天 | 峰值 | 最低电压 |',
        '|---|---|---|---|---|---|---|---|',
        f'| 深睡底电流 | {report["quiet_fraction"] * 100:.1f}% 时间 | — | — | {report["floor_ma"]:.4f} mA | '
        f'{report["floor_mah_per_day"]:.2f} mAh（{report["floor_share"] * 100:.0f}%） | — | — |']
    names = {'clock': '分钟局刷 / 空转 (clock)', 'refresh': '全刷，无联网 (refresh)', 'network': '联网 + 全刷 (network)',
             'blip': '供电脉冲，非唤醒 (blip)'}
    for k in report['kinds']:
        lines.append(
            f'| {names[k["kind"]]} | {k["count"]} | {k["per_day"]:.0f} | {k["duration_s"]:.2f} s '
            f'（{k["duration_min_s"]:.2f}–{k["duration_max_s"]:.2f}） | {k["net_uah_each"]:.2f} µAh | '
            f'{k["mah_per_day"]:.2f} mAh | {k["peak_ma"]:.0f} mA | {k["min_v"]:.3f} V |')
    return '\n'.join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('prefix', type=Path, help='the --out prefix given to iot_power_capture.py')
    parser.add_argument('--json', type=Path, help='also write the numbers as JSON')
    args = parser.parse_args()
    report = analyze(args.prefix.resolve())
    if args.json:
        args.json.write_text(json.dumps(report, ensure_ascii=False, indent=1), encoding='utf-8')
    sys.stdout.reconfigure(encoding='utf-8')
    print(render(report))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
