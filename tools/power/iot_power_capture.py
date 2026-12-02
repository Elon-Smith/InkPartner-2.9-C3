"""Unattended, read-only capture from an IoT Power CC meter (no GUI needed).

Reads voltage/current packets over USB through the vendor's iot_parser.dll
(shipped with PowerAnalyzer / IoT Power). It never changes the meter's output
or any setting. Only one client may use the meter: disconnect or quit the
PowerAnalyzer software first.

  python iot_power_capture.py --dll <iot_parser.dll> --list
  python iot_power_capture.py --dll <iot_parser.dll> --seconds 28800 --out build/power/run1/capture [--wave]

A long capture must survive a USB hiccup, so the work is split in two:
the supervisor (this process, never loads the DLL) starts one child process
per *segment*; when a child ends early (meter closed, bad data, DLL crash) the
gap is recorded and a new segment starts after a short wait, until the time is
up or `<out>.stop` appears. Totals only cover the time actually sampled.

Files (prefix = --out):
  <prefix>.segNNN.csv          one row per 800-sample packet (80 ms); voltage min/max over 1 ms means
  <prefix>.segNNN.events.csv   activity above --active-ma (wakes), per event; min_v is the lowest 8 ms mean
  <prefix>.segNNN.wave.csv     with --wave: 1 ms means during activity
  <prefix>.segNNN.summary.json per-segment totals
  <prefix>.status.json         latest reading, rewritten every few seconds
  <prefix>.summary.json        whole run, written at the end
  <prefix>.stop                create this file to finish cleanly
"""

from __future__ import annotations

import argparse
import csv
import ctypes
import json
import math
import os
import queue
import subprocess
import sys
import threading
import time
from datetime import datetime, timezone
from pathlib import Path

SAMPLES = 800                 # samples per CC packet
RATE_HZ = 10_000              # nominal sample rate
PACKET_S = SAMPLES / RATE_HZ  # 0.08 s
BLOCK = 80                    # 8 ms blocks for activity detection
BLOCK_S = BLOCK / RATE_HZ
WAVE = 10                     # 1 ms means in the optional waveform file

# Child exit codes.
OK, CANNOT_OPEN, NO_ACK, NO_DATA, BROKEN = 0, 3, 4, 5, 7


def utc_now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec='milliseconds')


def write_json(path: Path, data: dict) -> None:
    """Replaces the file in one step so a reader never sees half of it."""
    tmp = path.with_name(path.name + '.tmp')
    tmp.write_text(json.dumps(data, ensure_ascii=False, indent=1), encoding='utf-8')
    for attempt in range(5):
        try:
            os.replace(tmp, path)
            return
        except OSError:  # the file is briefly open in a viewer / scanner
            if attempt == 4:
                raise
            time.sleep(0.2)


# ---------------------------------------------------------------- activity

class EventDetector:
    """Runs of 8 ms blocks whose mean current exceeds the threshold.

    Quiet stretches up to `merge_gap_s` stay inside the event (a wake has
    short pauses between its phases). A hole in the data ends the event and
    marks it truncated, since its charge is then only a lower bound.
    """

    def __init__(self, threshold_ma: float, merge_gap_s: float, sink):
        self.threshold = threshold_ma
        self.merge_gap = merge_gap_s
        self.sink = sink
        self.open = None
        self.quiet_s = 0.0
        self.quiet_charge = 0.0

    def active(self) -> bool:
        return self.open is not None

    def feed(self, t_s: float, utc: str, mean_ma: float, peak_ma: float, mean_v: float, min_v: float) -> None:
        if mean_ma > self.threshold:
            if self.open is None:
                self.open = {'start_utc': utc, 'start_s': t_s, 'end_s': t_s, 'charge_mas': 0.0,
                             'peak_ma': peak_ma, 'min_v': min_v, 'v_sum': 0.0, 'blocks': 0, 'truncated': 0}
            event = self.open
            event['charge_mas'] += self.quiet_charge + mean_ma * BLOCK_S
            self.quiet_s = self.quiet_charge = 0.0
            event['end_s'] = t_s + BLOCK_S
            event['peak_ma'] = max(event['peak_ma'], peak_ma)
            event['min_v'] = min(event['min_v'], min_v)
            event['v_sum'] += mean_v
            event['blocks'] += 1
        elif self.open is not None:
            self.quiet_s += BLOCK_S
            self.quiet_charge += mean_ma * BLOCK_S
            if self.quiet_s > self.merge_gap:
                self._close()

    def hole(self) -> None:
        if self.open is not None:
            self.open['truncated'] = 1
            self._close()

    def flush(self) -> None:
        if self.open is not None:
            self.open['truncated'] = 1  # cut by the end of the segment
            self._close()

    def _close(self) -> None:
        event, self.open = self.open, None
        self.quiet_s = self.quiet_charge = 0.0
        duration = event['end_s'] - event['start_s']
        self.sink({'start_utc': event['start_utc'], 'start_s': round(event['start_s'], 3),
                   'duration_s': round(duration, 3), 'charge_uah': event['charge_mas'] / 3.6,
                   'mean_ma': event['charge_mas'] / duration if duration else 0.0,
                   'peak_ma': event['peak_ma'], 'mean_v': event['v_sum'] / event['blocks'],
                   'min_v': event['min_v'], 'truncated': event['truncated']})


EVENT_FIELDS = ('start_utc', 'start_s', 'duration_s', 'charge_uah', 'mean_ma', 'peak_ma', 'mean_v', 'min_v',
                'truncated')
PACKET_FIELDS = ('host_utc', 't_s', 'packet_id', 'lost_packets_before', 'samples', 'mean_voltage_v',
                 'min_voltage_v', 'max_voltage_v', 'mean_current_ma', 'min_current_ma', 'max_current_ma',
                 'charge_mah', 'energy_mwh')


# ---------------------------------------------------------------- meter

def load_api(path: Path):
    api = ctypes.CDLL(str(path.resolve()))
    api.iot_usb_get_devices.restype = ctypes.c_void_p
    api.free_s.argtypes = [ctypes.c_void_p]
    api.iot_uart_open_usb.argtypes = [ctypes.c_char_p, ctypes.c_size_t]
    api.iot_uart_open_usb.restype = ctypes.c_uint8
    api.iot_parse.restype = ctypes.c_uint8
    api.iot_get_class.restype = ctypes.c_uint8
    api.iot_get_current.argtypes = [ctypes.c_int32]
    api.iot_get_current.restype = ctypes.c_double
    api.iot_get_voltage.argtypes = [ctypes.c_int32]
    api.iot_get_voltage.restype = ctypes.c_double
    api.iot_get_pack_id.restype = ctypes.c_uint32
    api.iot_get_set_current.restype = ctypes.c_uint16
    api.iot_get_set_voltage.restype = ctypes.c_uint16
    api.iot_get_power_on.restype = ctypes.c_uint8
    return api


def list_devices(api) -> list[str]:
    pointer = api.iot_usb_get_devices()
    if not pointer:
        return []
    try:
        return [name for name in ctypes.string_at(pointer).decode('utf-8').split(',') if name]
    finally:
        api.free_s(pointer)


class Reader(threading.Thread):
    """Blocks in the vendor parser and hands packets to the writer.

    A full queue drops the packet (counted) instead of ending the capture: a
    slow disk must not cost the rest of the night.
    """

    def __init__(self, api, out: queue.Queue):
        super().__init__(daemon=True)
        self.api = api
        self.out = out
        self.acknowledged = threading.Event()
        self.stopped = threading.Event()
        self.dropped = 0
        self.bad = 0

    def run(self) -> None:
        api = self.api
        try:
            while not self.stopped.is_set():
                kind = api.iot_parse()
                if kind == 0x04:
                    self.acknowledged.set()
                elif kind == 0x01:
                    if api.iot_get_class() != 4:
                        self.out.put(('error', 'connected device is not an IoT Power CC'))
                        return
                    packet_id = api.iot_get_pack_id()
                    currents = [api.iot_get_current(i) for i in range(SAMPLES)]
                    voltages = [api.iot_get_voltage(i) for i in range(SAMPLES)]
                    if not all(math.isfinite(x) for x in currents) or not all(math.isfinite(x) for x in voltages):
                        self.bad += 1
                        continue  # shows up as a lost packet
                    try:
                        self.out.put_nowait(('packet', utc_now(), packet_id, currents, voltages))
                    except queue.Full:
                        self.dropped += 1
                elif kind == 0xFF:
                    self.out.put(('error', 'meter USB connection closed'))
                    return
        except Exception as exc:  # noqa: BLE001 - report whatever the DLL wrapper raised
            self.out.put(('error', f'reader failed: {exc}'))


def run_segment(api, device: str, prefix: Path, segment: int, until_epoch: float, *, active_ma: float,
                merge_gap_s: float, wave: bool, status_every_s: float = 5.0, warmup_packets: int = 15,
                clock=time) -> int:
    """Captures until `until_epoch`, the stop file, or an error. Returns an exit code."""
    name = f'{prefix.name}.seg{segment:03d}'
    base = prefix.with_name(name)
    summary_path = base.with_name(name + '.summary.json')
    stop_file = prefix.with_name(prefix.name + '.stop')
    status_path = prefix.with_name(prefix.name + '.status.json')
    summary = {'segment': segment, 'device': device, 'opened_utc': utc_now(), 'packets': 0, 'lost': 0,
               'dropped': 0, 'bad': 0, 'valid_s': 0.0, 'charge_mah': 0.0, 'energy_mwh': 0.0, 'events': 0,
               'end': 'not started', 'error': ''}

    device_bytes = device.encode('utf-8')
    if api.iot_uart_open_usb(device_bytes, len(device_bytes)) != 1:
        summary.update(end='cannot open', error='meter busy or missing (is PowerAnalyzer connected?)')
        write_json(summary_path, summary)
        print(f'segment {segment}: cannot open meter', file=sys.stderr, flush=True)
        return CANNOT_OPEN

    events: queue.Queue = queue.Queue(maxsize=4096)
    reader = Reader(api, events)
    api.iot_uart_send_initial()
    reader.start()
    code = BROKEN
    try:
        for attempt in range(3):
            if attempt:
                api.iot_uart_send_initial()
            if reader.acknowledged.wait(2):
                break
        if not reader.acknowledged.is_set():
            summary.update(end='no acknowledge', error='meter did not answer the initial request')
            return NO_ACK
        summary['meter'] = {'output_on': int(api.iot_get_power_on()), 'set_voltage_mv': int(api.iot_get_set_voltage()),
                            'set_current_ma': int(api.iot_get_set_current())}
        print(f'segment {segment}: meter {summary["meter"]}', flush=True)

        # After (re)connecting the meter may send empty packets first.
        good, deadline = 0, clock.monotonic() + 6
        while good < warmup_packets and clock.monotonic() < deadline:
            try:
                item = events.get(timeout=2)
            except queue.Empty:
                continue
            if item[0] == 'error':
                summary.update(end='error', error=item[1])
                return BROKEN
            if sum(item[4]) / len(item[4]) > 1.0:
                good += 1
        if good < warmup_packets:
            summary.update(end='no data', error='too few valid packets after connecting')
            return NO_DATA

        packet_file = base.with_name(name + '.csv').open('x', encoding='utf-8', newline='')
        event_file = base.with_name(name + '.events.csv').open('x', encoding='utf-8', newline='')
        wave_file = base.with_name(name + '.wave.csv').open('x', encoding='utf-8', newline='') if wave else None
        with packet_file, event_file:
            packets_csv = csv.writer(packet_file)
            packets_csv.writerow(PACKET_FIELDS)
            events_csv = csv.DictWriter(event_file, EVENT_FIELDS)
            events_csv.writeheader()
            wave_csv = csv.writer(wave_file) if wave_file else None
            if wave_csv:
                wave_csv.writerow(('t_s', 'current_ma', 'voltage_v'))

            def on_event(event: dict) -> None:
                summary['events'] += 1
                events_csv.writerow({k: (f'{v:.6f}' if isinstance(v, float) else v) for k, v in event.items()})
                event_file.flush()

            detector = EventDetector(active_ma, merge_gap_s, on_event)
            first_id = previous_id = None
            current_sum = voltage_sum = 0.0
            peak = float('-inf')
            min_voltage = float('inf')
            charge_mah = energy_mwh = 0.0
            last_status = last_flush = clock.monotonic()
            summary['start_utc'] = utc_now()
            summary['end'] = 'running'
            previous_wave = None  # the packet before, for one packet of lead-in context
            while True:
                if clock.time() >= until_epoch:
                    summary['end'], code = 'time up', OK
                    break
                if stop_file.exists():
                    summary['end'], code = 'stop file', OK
                    break
                try:
                    item = events.get(timeout=1.0)
                except queue.Empty:
                    continue
                if item[0] == 'error':
                    summary.update(end='error', error=item[1])
                    code = BROKEN
                    break
                _, stamp, packet_id, currents, voltages = item
                if first_id is None:
                    first_id = packet_id
                gap = 0 if previous_id is None else (packet_id - previous_id - 1) & 0xFFFFFFFF
                if gap > 1_000_000:
                    summary.update(end='error', error='meter packet id jumped')
                    code = BROKEN
                    break
                previous_id = packet_id
                if gap:
                    summary['lost'] += gap
                    detector.hole()
                t_s = ((packet_id - first_id) & 0xFFFFFFFF) * PACKET_S
                was_active = detector.active()
                for start in range(0, SAMPLES, BLOCK):
                    block_i = currents[start:start + BLOCK]
                    block_v = voltages[start:start + BLOCK]
                    block_mean_v = sum(block_v) / BLOCK
                    # Voltage as the 8 ms mean: single samples carry spikes from the
                    # meter's range switching that are not supply sag.
                    detector.feed(t_s + start / RATE_HZ, stamp, sum(block_i) / BLOCK, max(block_i),
                                  block_mean_v, block_mean_v)
                packet_i, packet_v = sum(currents), sum(voltages)
                mean_ma, mean_v = packet_i / SAMPLES, packet_v / SAMPLES
                low_i, high_i = min(currents), max(currents)
                # Voltage extremes over 1 ms means, for the same reason as above.
                fine_v = [sum(voltages[k:k + WAVE]) / WAVE for k in range(0, SAMPLES, WAVE)]
                low_v, high_v = min(fine_v), max(fine_v)
                current_sum += packet_i
                voltage_sum += packet_v
                peak = max(peak, high_i)
                min_voltage = min(min_voltage, low_v)
                hours = PACKET_S / 3600
                charge_mah += mean_ma * hours
                energy_mwh += sum(i * v for i, v in zip(currents, voltages)) / SAMPLES * hours
                summary['packets'] += 1
                packets_csv.writerow((stamp, f'{t_s:.2f}', packet_id, gap, SAMPLES, f'{mean_v:.6f}', f'{low_v:.6f}',
                                      f'{high_v:.6f}', f'{mean_ma:.6f}', f'{low_i:.6f}', f'{high_i:.6f}',
                                      f'{charge_mah:.9f}', f'{energy_mwh:.9f}'))
                if wave_csv:
                    # Single samples exceed the threshold all the time (converter pulses),
                    # so only the 8 ms activity detector decides what is worth keeping.
                    busy = was_active or detector.active()
                    if busy:
                        todo = [(t_s, currents, voltages)]
                        if previous_wave is not None:
                            todo.insert(0, previous_wave)
                        for base_t, wave_i, wave_v in todo:
                            for start in range(0, SAMPLES, WAVE):
                                wave_csv.writerow((f'{base_t + start / RATE_HZ:.3f}',
                                                   f'{sum(wave_i[start:start + WAVE]) / WAVE:.4f}',
                                                   f'{sum(wave_v[start:start + WAVE]) / WAVE:.4f}'))
                        previous_wave = None
                    else:
                        previous_wave = (t_s, currents, voltages)
                now = clock.monotonic()
                if now - last_flush >= 4:
                    packet_file.flush()
                    if wave_file:
                        wave_file.flush()
                    last_flush = now
                if now - last_status >= status_every_s:
                    last_status = now
                    valid = summary['packets'] * PACKET_S
                    write_json(status_path, {
                        'updated_utc': utc_now(), 'segment': segment, 'packets': summary['packets'],
                        'valid_s': round(valid, 2), 'lost': summary['lost'], 'dropped': reader.dropped,
                        'bad': reader.bad, 'voltage_v': round(mean_v, 4), 'current_ma': round(mean_ma, 4),
                        'mean_ma': round(current_sum / (summary['packets'] * SAMPLES), 5),
                        'charge_mah': round(charge_mah, 6), 'events': summary['events']})
                    print(f'{stamp} seg{segment} {mean_v:.4f} V {mean_ma:.3f} mA packets={summary["packets"]} '
                          f'lost={summary["lost"]} dropped={reader.dropped} events={summary["events"]}', flush=True)
            detector.flush()
            samples = summary['packets'] * SAMPLES
            summary.update(valid_s=round(summary['packets'] * PACKET_S, 3), charge_mah=charge_mah,
                           energy_mwh=energy_mwh, end_utc=utc_now())
            if samples:
                summary.update(mean_ma=current_sum / samples, mean_v=voltage_sum / samples, peak_ma=peak,
                               min_v=min_voltage)
        if wave_file:
            wave_file.close()
        if not summary['packets'] and code == OK:
            code = NO_DATA
        return code
    finally:
        reader.stopped.set()
        try:
            api.iot_uart_request_close()
        except Exception:  # noqa: BLE001
            pass
        reader.join(timeout=3)
        summary.update(dropped=reader.dropped, bad=reader.bad)
        write_json(summary_path, summary)
        print(f'segment {segment} ended: {summary["end"]} {summary["error"]} packets={summary["packets"]} '
              f'lost={summary["lost"]}', flush=True)


# ---------------------------------------------------------------- supervisor

def combine(summaries: list[dict], wall_s: float) -> dict:
    """Totals over the segments that recorded data; gaps are the time between them."""
    used = [s for s in summaries if s.get('packets')]
    valid = sum(s['valid_s'] for s in used)
    total = {'segments': len(summaries), 'segments_with_data': len(used), 'gaps': max(0, len(used) - 1),
             'failed_starts': len(summaries) - len(used), 'wall_s': round(wall_s, 1), 'valid_s': round(valid, 2),
             'lost_packets': sum(s['lost'] for s in used), 'dropped_packets': sum(s['dropped'] for s in used),
             'bad_packets': sum(s['bad'] for s in used), 'charge_mah': sum(s['charge_mah'] for s in used),
             'energy_mwh': sum(s['energy_mwh'] for s in used), 'events': sum(s['events'] for s in used)}
    if valid:
        total['mean_ma'] = total['charge_mah'] / (valid / 3600)
        total['mah_per_day'] = total['mean_ma'] * 24
        total['mean_v'] = sum(s['mean_v'] * s['valid_s'] for s in used) / valid
        total['min_v'] = min(s['min_v'] for s in used)
        total['peak_ma'] = max(s['peak_ma'] for s in used)
    total['complete'] = bool(valid) and total['gaps'] == 0 and not total['lost_packets'] and \
        not total['dropped_packets'] and not total['bad_packets']
    return total


def retry_delay(failures: int) -> float:
    """2, 4, 8 ... capped at 60 s: a meter that is gone is polled gently."""
    return float(min(60, 2 ** min(failures, 6)))


def supervise(args, spawn=None, sleep=time.sleep, now=time.time) -> int:
    prefix: Path = args.out
    prefix.parent.mkdir(parents=True, exist_ok=True)
    if list(prefix.parent.glob(prefix.name + '.seg*')):
        print('output prefix already has segments; choose a new --out', file=sys.stderr)
        return 2
    stop_file = prefix.with_name(prefix.name + '.stop')
    started = now()
    until = started + args.seconds

    def default_spawn(segment: int) -> int:
        command = [sys.executable, '-u', '-X', 'utf8', str(Path(__file__).resolve()), '--dll', str(args.dll),
                   '--device', args.device, '--segment', str(segment), '--until-epoch', repr(until),
                   '--out', str(prefix), '--active-ma', str(args.active_ma), '--merge-gap', str(args.merge_gap)]
        if args.wave:
            command.append('--wave')
        return subprocess.call(command)

    spawn = spawn or default_spawn
    summaries: list[dict] = []
    failures = 0
    segment = 0
    while now() < until and not stop_file.exists():
        segment += 1
        code = spawn(segment)
        path = prefix.with_name(f'{prefix.name}.seg{segment:03d}.summary.json')
        summary = json.loads(path.read_text(encoding='utf-8')) if path.exists() else \
            {'segment': segment, 'packets': 0, 'end': f'child exit {code}', 'error': 'no summary written'}
        summaries.append(summary)
        if code == OK:
            break
        failures = 0 if summary.get('valid_s', 0) >= 10 else failures + 1
        delay = retry_delay(failures)
        print(f'{utc_now()} segment {segment} stopped early ({summary.get("end")}: {summary.get("error")}); '
              f'next attempt in {delay:.0f} s', flush=True)
        waited = 0.0
        while waited < delay and now() < until and not stop_file.exists():
            sleep(1.0)
            waited += 1.0
    total = combine(summaries, now() - started)
    total['started_utc'] = datetime.fromtimestamp(started, timezone.utc).isoformat(timespec='seconds')
    total['device'] = args.device
    write_json(prefix.with_name(prefix.name + '.summary.json'), total)
    if not total['valid_s']:
        print(f'No data recorded; {prefix}', file=sys.stderr)
        return 6
    print(f'Complete: {total["valid_s"]:.2f} s sampled of {total["wall_s"]:.0f} s, segments={total["segments_with_data"]} '
          f'gaps={total["gaps"]} lost={total["lost_packets"]} dropped={total["dropped_packets"]} '
          f'bad={total["bad_packets"]}; mean {total["mean_v"]:.4f} V / {total["mean_ma"]:.4f} mA '
          f'({total["mah_per_day"]:.2f} mAh/day), peak {total["peak_ma"]:.1f} mA, min {total["min_v"]:.3f} V; '
          f'{total["charge_mah"]:.6f} mAh / {total["energy_mwh"]:.6f} mWh; events={total["events"]}; {prefix}',
          flush=True)
    return 0 if total['complete'] else 5


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--dll', required=True, type=Path, help='path of iot_parser.dll on this PC')
    parser.add_argument('--list', action='store_true', help='only list the USB meters')
    parser.add_argument('--device', help='meter serial, e.g. CC-XXXXXXXXX (default: the only one found)')
    parser.add_argument('--seconds', type=float, default=300)
    parser.add_argument('--out', type=Path, help='output prefix, e.g. build/power/run1/capture')
    parser.add_argument('--wave', action='store_true', help='also save 1 ms means while the device is active')
    parser.add_argument('--active-ma', type=float, default=3.0, help='activity threshold on 8 ms means')
    parser.add_argument('--merge-gap', type=float, default=0.32, help='quiet time that still belongs to one event')
    parser.add_argument('--segment', type=int, help=argparse.SUPPRESS)       # child mode
    parser.add_argument('--until-epoch', type=float, help=argparse.SUPPRESS)  # child mode
    args = parser.parse_args()
    if not args.dll.is_file():
        parser.error('DLL file not found')
    args.dll = args.dll.resolve()

    if args.segment is not None:  # child: the only place the DLL is loaded for a capture
        return run_segment(load_api(args.dll), args.device, args.out, args.segment, args.until_epoch,
                           active_ma=args.active_ma, merge_gap_s=args.merge_gap, wave=args.wave)
    if args.list:
        names = list_devices(load_api(args.dll))
        print('\n'.join(names) if names else 'No IoT Power USB meter found')
        return 0
    if args.seconds <= 0 or args.out is None:
        parser.error('a capture needs a positive --seconds and --out')
    args.out = args.out.resolve()
    if not args.device:
        listed = subprocess.run([sys.executable, '-X', 'utf8', str(Path(__file__).resolve()), '--dll', str(args.dll),
                                 '--list'], capture_output=True, text=True, encoding='utf-8', timeout=60)
        names = [line.strip() for line in listed.stdout.splitlines() if line.strip().startswith('CC-')]
        if len(names) != 1:
            parser.error(f'select --device from the current meter list: {names}')
        args.device = names[0]
    return supervise(args)


if __name__ == '__main__':
    raise SystemExit(main())
