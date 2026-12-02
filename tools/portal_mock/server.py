"""Developer mock of the device's setup page (no device needed).

Serves main/portal/index.html and a simulated /api/v1 (Wi-Fi and weather
succeed at once). Page previews are drawn by the real feature page code
(feature_render.exe, built here with the host g++), so what the browser shows
matches the panel pixel for pixel.
  python tools/portal_mock/server.py [--port 8765]
Needs WEATHER_HOST_CXX (g++) and ESP-IDF's cJSON ($IDF_PATH or C:/esp/v5.5.5/esp-idf).
"""
from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import tempfile
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / 'build' / 'portal-mock'
EXE = OUT / 'feature_render.exe'


def build() -> None:
    cxx = os.environ.get('WEATHER_HOST_CXX') or 'g++'
    cc = str(Path(cxx).with_name('gcc.exe')) if Path(cxx).with_name('gcc.exe').is_file() else 'gcc'
    idf = Path(os.environ.get('IDF_PATH', 'C:/esp/v5.5.5/esp-idf'))
    cjson = idf / 'components/json/cJSON'
    qr = ROOT / 'managed_components/espressif__qrcode'
    OUT.mkdir(parents=True, exist_ok=True)
    subprocess.run([cc, '-c', '-O1', str(cjson / 'cJSON.c'), '-o', str(OUT / 'cJSON.o')], check=True)
    subprocess.run([cc, '-c', '-O1', str(qr / 'qrcodegen.c'), '-o', str(OUT / 'qrcodegen.o')], check=True)
    sources = ['tools/portal_mock/feature_render.cpp', 'main/config/features.cpp', 'main/ui/feature_pages.cpp',
               'main/ui/poems.cpp', 'main/kit/kit.cpp', 'components/epd/src/canvas.cpp', 'main/calendar/cn_calendar.cpp',
               'main/weather/weather_util.cpp', 'main/ui/layout.cpp', 'main/ui/bitmaps.cpp']
    subprocess.run([cxx, '-std=gnu++20', '-O1', '-finput-charset=UTF-8', '-I', str(ROOT / 'main'),
                    '-I', str(ROOT / 'components/epd/include'), '-I', str(cjson), '-I', str(qr),
                    *[str(ROOT / s) for s in sources], str(OUT / 'cJSON.o'), str(OUT / 'qrcodegen.o'), '-o', str(EXE)],
                   check=True)


class Device:
    def __init__(self):
        self.config = {'wifi_ssid': 'Home', 'has_wifi_password': True, 'open_network': False, 'location_auto': True,
                       'location_id': '', 'location_name': '', 'screen': 'epd2in9d', 'showtime': 1,
                       'interval_minutes': 60, 'start': 0, 'end': 24, 'pages': 'weather,calendar', 'stocks': 'sh000001',
                       'countdown': {'name': '', 'date': '', 'lunar': False, 'lunar_month': 0, 'lunar_day': 0,
                                     'yearly': False, 'motto': ''},
                       'anniversary': {'title': '', 'date': '', 'note': '', 'photo': False},
                       'card': {'name': '', 'role': '', 'line': '', 'qr': '', 'qr_caption': ''},
                       'quote': {'enabled': False, 'mine': False, 'source': True, 'lines': []},
                       'poem_count': 494}
        self.photo: bytes | None = None
        self.wifi = self.weather = False
        self.job = {'id': 0, 'kind': '', 'state': 'idle', 'error': ''}
        self.phase = 'open'
        self.deadline = time.time() + 600

    def status(self):
        return {'remaining_seconds': max(0, int(self.deadline - time.time())), 'phase': self.phase, 'busy': False,
                'wifi_ready': self.wifi, 'weather_ready': self.weather, 'revision': 1, 'job': self.job,
                'networks': [{'ssid': 'Home', 'rssi': -45, 'secure': True}], 'results': [{'id': '101010100', 'name': '北京'}],
                'location': {'name': '北京' if self.weather else '', 'weather': '晴 · 3℃' if self.weather else ''}}

    def run_job(self, kind):
        self.job = {'id': self.job['id'] + 1, 'kind': kind, 'state': 'done', 'error': ''}
        if kind == 'connect':
            self.wifi = True
        if kind == 'location':
            self.weather = True
            self.config['location_name'] = '北京'
        return {'job_id': self.job['id']}

    def preview(self, body):
        req = dict(body)
        for k in ('countdown', 'anniversary', 'card', 'quote'):
            req[k] = self.config[k]
        if self.photo:
            req['photo_hex'] = self.photo.hex()
        with tempfile.NamedTemporaryFile('w', suffix='.json', delete=False, encoding='utf-8') as f:
            json.dump(req, f, ensure_ascii=False)
        r = subprocess.run([str(EXE), str(ROOT), f.name], capture_output=True, text=True, encoding='utf-8')
        os.unlink(f.name)
        if r.returncode:
            return 400, {'error': '没有这个页面'}
        return 200, json.loads(r.stdout)


DEVICE = Device()
LIMITS = {'countdown': {'name': 8, 'motto': 12}, 'anniversary': {'title': 6, 'note': 16},
          'card': {'name': 6, 'role': 10, 'line': 28, 'qr_caption': 6}}


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def send(self, code, data, ctype='application/json; charset=utf-8'):
        body = data if isinstance(data, bytes) else json.dumps(data, ensure_ascii=False).encode('utf-8')
        self.send_response(code)
        self.send_header('Content-Type', ctype)
        self.send_header('Cache-Control', 'no-store')
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def body(self):
        n = int(self.headers.get('Content-Length') or 0)
        return self.rfile.read(n) if n else b''

    def do_GET(self):
        path = self.path.split('?')[0]
        if not path.startswith('/api/'):
            return self.send(200, (ROOT / 'main/portal/index.html').read_bytes(), 'text/html; charset=utf-8')
        p = path[len('/api/v1'):]
        if p == '/status':
            return self.send(200, DEVICE.status())
        if p == '/config':
            return self.send(200, DEVICE.config)
        if p == '/wifi/scan':
            return self.send(202, DEVICE.run_job('scan'))
        if p == '/location':
            return self.send(202, DEVICE.run_job('location'))
        if p == '/location/search':
            return self.send(202, DEVICE.run_job('search'))
        if p == '/photo':
            return self.send(200, DEVICE.photo, 'application/octet-stream') if DEVICE.photo else self.send(404, {'error': '还没有照片'})
        self.send(400, {'error': '接口已更新，请刷新设置页面'})

    def do_POST(self):
        p = self.path.split('?')[0][len('/api/v1'):]
        raw = self.body()
        if p == '/photo':
            if len(raw) != 2048:
                return self.send(400, {'error': '照片数据不完整，请重新选择'})
            DEVICE.photo = raw
            DEVICE.config['anniversary']['photo'] = True
            return self.send(200, DEVICE.config)
        data = json.loads(raw or b'{}')
        if p == '/config':
            for key, value in data.items():
                if key in LIMITS:
                    for field, limit in LIMITS[key].items():
                        if len(value.get(field, '')) > limit:
                            return self.send(400, {'error': f'最多 {limit} 个字'})
                    photo = DEVICE.config['anniversary']['photo']
                    DEVICE.config[key] = {**DEVICE.config[key], **value}
                    DEVICE.config['anniversary']['photo'] = photo
                elif key in ('quote',):
                    DEVICE.config[key] = {**DEVICE.config[key], **value}
                elif key != 'password' and key != 'invalidate_network':
                    DEVICE.config[key] = value
            return self.send(200, DEVICE.config)
        if p == '/photo/remove':
            DEVICE.photo = None
            DEVICE.config['anniversary']['photo'] = False
            return self.send(200, DEVICE.config)
        if p == '/preview':
            return self.send(*DEVICE.preview(data))
        if p == '/wifi/connect':
            return self.send(202, DEVICE.run_job('connect'))
        if p == '/location':
            return self.send(202, DEVICE.run_job('location'))
        if p == '/time/sync':
            return self.send(200, {'applied': False})
        if p == '/finish':
            DEVICE.phase = 'finished'
            (OUT / 'saved-config.json').write_text(json.dumps(DEVICE.config, ensure_ascii=False, indent=1), encoding='utf-8')
            return self.send(200, {})
        if p == '/finish/ack':
            return self.send(200, {})
        self.send(400, {'error': '接口已更新，请刷新设置页面'})


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--port', type=int, default=8765)
    args = ap.parse_args()
    build()
    print(f'http://localhost:{args.port}/', flush=True)
    ThreadingHTTPServer(('127.0.0.1', args.port), Handler).serve_forever()


if __name__ == '__main__':
    sys.exit(main())
