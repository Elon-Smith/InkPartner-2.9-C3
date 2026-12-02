"""Long serial record of the device without resetting it, and a summary of it.

  python tools/serial_soak.py record --port COM23 --out build/soak/run1.log [--hours 10]
  python tools/serial_soak.py summary build/soak/run1.log [--json out.json]

`record` releases DTR/RTS before opening the port (so the board is not reset,
unless --reset-first asks for one reset to capture the cold-boot lines),
stamps every line with UTC and elapsed seconds, and reopens the port when it
disappears (cable, sleep of the USB hub) instead of ending the record. Create
`<out>.stop` to finish early. Needs pyserial (the ESP-IDF Python has it).

`summary` counts wakes by reset reason, reads the IP29_WAKE lines of a bench
build (tools/build.ps1 -Bench trace) for awake and radio times per path, and
lists what should not be there: resets other than deep sleep, watchdog and
panic text, long gaps between wakes, error-level log lines.
"""
from __future__ import annotations

import argparse
import json
import re
import statistics
import sys
import time
from collections import Counter
from datetime import datetime, timezone
from pathlib import Path

LINE = re.compile(r'^(\S+) +(-?\d+\.\d+) (.*)$')
RESET = re.compile(r'rst:0x[0-9a-f]+ \(([A-Z0-9_]+)\)')
WAKE = re.compile(r'IP29_WAKE/1 (.*)')
POWER = re.compile(r'IP29_POWER/1 mv=(\d+)')
DIAG = re.compile(r'IP29_DIAG/1 (.*)')
LOG = re.compile(r'^([EW]) \(\d+\) ([^:]+): (.*)$')
# Expected ways to start: a timed or button wake, and power being applied.
NORMAL_RESETS = {'DSLEEP', 'POWERON'}
TROUBLE = ('Guru Meditation', 'abort() was called', 'Backtrace', 'Brownout detector', 'wake budget exceeded',
           'safe sleep', 'IP29_CUSTOM_FAULT', 'IP29_INJECT', 'Stack overflow', 'assert failed')
GAP_S = 90.0  # with the minute clock on, wakes are at most about a minute apart


def record(args) -> int:
    import serial  # pyserial

    out: Path = args.out
    out.parent.mkdir(parents=True, exist_ok=True)
    stop = out.with_name(out.name + '.stop')
    end = time.monotonic() + args.hours * 3600
    start = time.monotonic()

    def stamp(text: str) -> str:
        now = datetime.now(timezone.utc).isoformat(timespec='milliseconds')
        return f'{now} {time.monotonic() - start:10.2f} {text}\n'

    with out.open('a', encoding='utf-8') as f:
        f.write(stamp(f'# record started on {args.port}'))
        port = None
        buffer = b''
        reset_done = False
        while time.monotonic() < end and not stop.exists():
            if port is None:
                try:
                    port = serial.Serial()
                    port.port = args.port
                    port.baudrate = args.baud
                    port.timeout = 0.2
                    port.dtr = False  # opening must not reset the board
                    port.rts = False
                    port.open()
                    f.write(stamp('# port open'))
                    if args.reset_first and not reset_done:
                        # One reset through the auto-reset circuit (RTS pulls EN
                        # low, DTR stays released so it boots normally), to
                        # have the cold-boot report in the record.
                        port.rts = True
                        time.sleep(0.12)
                        port.rts = False
                        reset_done = True
                        f.write(stamp('# board reset by the recorder'))
                    f.flush()
                except (serial.SerialException, OSError) as exc:
                    port = None
                    f.write(stamp(f'# port unavailable: {exc}'))
                    f.flush()
                    time.sleep(5)
                    continue
            try:
                chunk = port.read(4096)
            except (serial.SerialException, OSError) as exc:
                f.write(stamp(f'# port lost: {exc}'))
                f.flush()
                try:
                    port.close()
                except Exception:  # noqa: BLE001
                    pass
                port = None
                buffer = b''
                time.sleep(2)
                continue
            if not chunk:
                continue
            buffer += chunk
            while b'\n' in buffer:
                line, buffer = buffer.split(b'\n', 1)
                f.write(stamp(line.decode('utf-8', 'replace').rstrip()))
            f.flush()
        if port is not None:
            port.close()
        f.write(stamp('# record ended'))
    return 0


def fields(text: str) -> dict:
    return dict(part.split('=', 1) for part in text.split() if '=' in part)


def spread(values: list[float]) -> dict:
    ordered = sorted(values)
    return {'n': len(ordered), 'min': ordered[0], 'median': statistics.median(ordered),
            'p95': ordered[min(len(ordered) - 1, int(len(ordered) * 0.95))], 'max': ordered[-1]}


def summarize(lines) -> dict:
    resets: Counter = Counter()
    boots: list[float] = []
    paths: dict[str, dict] = {}
    results: Counter = Counter()
    causes: Counter = Counter()
    trouble: list[str] = []
    logs: Counter = Counter()
    millivolts: list[int] = []
    port_losses = 0
    ready = 0
    diag = ''
    first = last = None
    heap_min = stack_min = None
    for raw in lines:
        m = LINE.match(raw.rstrip('\n'))
        if not m:
            continue
        seconds, text = float(m.group(2)), m.group(3)
        first = seconds if first is None else first
        last = seconds
        if text.startswith('#'):
            port_losses += 'port lost' in text or 'port unavailable' in text
            continue
        if (r := RESET.search(text)):
            resets[r.group(1)] += 1
            boots.append(seconds)
            if r.group(1) not in NORMAL_RESETS:
                trouble.append(f'{m.group(1)} reset {r.group(1)}')
        if (w := WAKE.search(text)):
            f = fields(w.group(1))
            entry = paths.setdefault(f.get('path', '?'), {'awake_ms': [], 'radio_ms': [], 'conn_ms': []})
            entry['awake_ms'].append(float(f.get('awake_ms', 0)))
            if float(f.get('radio_ms', 0)) > 0:
                entry['radio_ms'].append(float(f['radio_ms']))
            if float(f.get('conn_ms', 0)) > 0:
                entry['conn_ms'].append(float(f['conn_ms']))
            results[f.get('result', '?')] += 1
            causes[f.get('cause', '?')] += 1
            if 'heap_min' in f:
                heap_min = int(f['heap_min']) if heap_min is None else min(heap_min, int(f['heap_min']))
            if 'stack_min' in f:
                stack_min = int(f['stack_min']) if stack_min is None else min(stack_min, int(f['stack_min']))
        if (p := POWER.search(text)):
            millivolts.append(int(p.group(1)))
        if (d := DIAG.search(text)):
            diag = d.group(1)
            if fields(diag).get('faults', '0') != '0':
                trouble.append(f'{m.group(1)} stored faults: {diag}')
        if 'IP29_READY/1' in text:
            ready += 1
        if any(key in text for key in TROUBLE):
            trouble.append(f'{m.group(1)} {text[:160]}')
        if (g := LOG.match(text)):
            logs[f'{g.group(1)} {g.group(2)}: {re.sub(r"[0-9]+", "N", g.group(3))[:90]}'] += 1
    gaps = [b - a for a, b in zip(boots, boots[1:])]
    long_gaps = [g for g in gaps if g > GAP_S]
    report = {
        'duration_s': (last - first) if first is not None else 0.0, 'wakes': len(boots), 'resets': dict(resets),
        'full_refreshes': ready, 'port_losses': port_losses, 'causes': dict(causes), 'results': dict(results),
        'gaps_over_90s': len(long_gaps), 'longest_gap_s': max(gaps) if gaps else 0.0,
        'paths': {name: {key: spread(vals) for key, vals in entry.items() if vals} for name, entry in paths.items()},
        'battery_mv': {'first': millivolts[0], 'last': millivolts[-1], 'min': min(millivolts), 'max': max(millivolts),
                       'n': len(millivolts)} if millivolts else {},
        'heap_min': heap_min, 'stack_min': stack_min, 'stored_faults': diag, 'trouble': trouble,
        'log_lines': dict(logs.most_common(12)),
    }
    report['clean'] = not trouble and not port_losses
    return report


def render(r: dict) -> str:
    out = [f'记录时长 {r["duration_s"] / 3600:.2f} h，唤醒 {r["wakes"]} 次，全刷 {r["full_refreshes"]} 次，'
           f'串口中断 {r["port_losses"]} 次',
           '复位原因：' + ('，'.join(f'{k} {v}' for k, v in sorted(r['resets'].items())) or '无'),
           f'相邻唤醒间隔超过 90 秒：{r["gaps_over_90s"]} 次（最长 {r["longest_gap_s"]:.0f} 秒）']
    if r['paths']:
        out += ['', '| 路径 | 次数 | 清醒时间 ms（最小 / 中位 / 95% / 最大） | 射频时间 ms（中位 / 最大） | 连接 ms（中位 / 最大） |',
                '|---|---|---|---|---|']
        for name, entry in sorted(r['paths'].items()):
            a = entry['awake_ms']
            radio = entry.get('radio_ms')
            conn = entry.get('conn_ms')
            out.append(f'| {name} | {a["n"]} | {a["min"]:.0f} / {a["median"]:.0f} / {a["p95"]:.0f} / {a["max"]:.0f} | '
                       + (f'{radio["median"]:.0f} / {radio["max"]:.0f}' if radio else '—') + ' | '
                       + (f'{conn["median"]:.0f} / {conn["max"]:.0f}' if conn else '—') + ' |')
        out.append('结果：' + '，'.join(f'{k} {v}' for k, v in sorted(r['results'].items())))
        out.append(f'堆最低水位 {r["heap_min"]} 字节，主任务栈最小余量 {r["stack_min"]} 字节')
    else:
        out.append('没有 IP29_WAKE 行（不是带唤醒记录的构建），无法给出清醒时间。')
    if r['battery_mv']:
        b = r['battery_mv']
        out.append(f'电压读数 {b["n"]} 次：首 {b["first"]} mV，末 {b["last"]} mV，最低 {b["min"]} mV')
    if r['stored_faults']:
        out.append(f'设备保存的故障记录：{r["stored_faults"]}')
    out.append('')
    if r['trouble']:
        out.append(f'需要关注的 {len(r["trouble"])} 条：')
        out += [f'- {item}' for item in r['trouble'][:40]]
    else:
        out.append('没有异常复位、看门狗、崩溃或故障休眠的记录。')
    if r['log_lines']:
        out += ['', '出现最多的警告 / 错误日志：'] + [f'- {count} 次：{text}' for text, count in r['log_lines'].items()]
    return '\n'.join(out)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='command', required=True)
    rec = sub.add_parser('record')
    rec.add_argument('--port', required=True)
    rec.add_argument('--out', required=True, type=Path)
    rec.add_argument('--hours', type=float, default=12.0)
    rec.add_argument('--baud', type=int, default=115200)
    rec.add_argument('--reset-first', action='store_true',
                     help='reset the board once when the port opens, to record its cold-boot lines')
    summ = sub.add_parser('summary')
    summ.add_argument('log', type=Path)
    summ.add_argument('--json', type=Path)
    args = parser.parse_args()
    if args.command == 'record':
        return record(args)
    with args.log.open(encoding='utf-8', errors='replace') as f:
        report = summarize(f)
    if args.json:
        args.json.write_text(json.dumps(report, ensure_ascii=False, indent=1), encoding='utf-8')
    sys.stdout.reconfigure(encoding='utf-8')
    print(render(report))
    return 0 if report['clean'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
