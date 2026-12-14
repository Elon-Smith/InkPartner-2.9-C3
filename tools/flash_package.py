"""Prepare once; immutable firmware/resources packages used by the quick flasher.

Each package holds one firmware and two resource images: a shipping image with
the factory.pending marker and a test image without it.
"""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import uuid
import zlib
from datetime import datetime, timezone

ROOT = Path(__file__).resolve().parents[1]
POINTER = ROOT / 'build/quick-flash-current.json'
NAMES = ('font10', 'font12', 'font32', 'font60', 'font70', 'weathericon', 'weathericon32', 'weathericon50', 'weathericon80')
FIRMWARE = {'bootloader.bin': (0, 0x8000), 'partition-table.bin': (0x8000, 0x1000),
            'firmware.bin': (0x10000, 0x1B0000)}
RESOURCE_ADDRESS, RESOURCE_SIZE = 0x1C0000, 0x240000
# ship: resources + factory.pending -> brand page, IO0-only sleep, IO0 activates setup.
# test: resources only -> straight into setup (developer bench use).
RESOURCES = {'ship': 'resources-ship.bin', 'test': 'resources.bin'}
MODES = tuple(RESOURCES)
MARKER = 'factory.pending'
GENERATED = ROOT / 'main/factory/generated.h'


def images(mode):
    """The four images written for one mode, in address order."""
    if mode not in RESOURCES:
        raise ValueError('未知烧录模式：' + str(mode))
    return {**FIRMWARE, RESOURCES[mode]: (RESOURCE_ADDRESS, RESOURCE_SIZE)}


def marker_valid(data: bytes) -> bool:
    """Same rule as markerValid() in main/factory/shipping.cpp."""
    prefix = b'INKPARTNER_FACTORY_V1\n'
    return (len(prefix) + 2 <= len(data) <= len(prefix) + 65 and data.startswith(prefix)
            and data.endswith(b'\n') and re.fullmatch(rb'[A-Za-z0-9._-]+', data[len(prefix):-1]) is not None)


def firmware_marker() -> bytes:
    """The marker the firmware's own host tests accept (factory::kMarker)."""
    match = re.search(r'kMarker\[\] = "([A-Za-z0-9._\\-]+)";', GENERATED.read_text(encoding='utf-8'))
    data = match.group(1).replace('\\n', '\n').encode('ascii') if match else b''
    if not marker_valid(data):
        raise RuntimeError('main/factory/generated.h 中的出厂标志格式无效')
    return data


def check_resource_table(directory):
    """Shipping boots only when every resource matches factory::kResources."""
    table = dict((name, (int(size), int(crc, 16))) for name, size, crc in
                 re.findall(r'\{"(\w+)", (\d+), 0x([0-9a-f]+)U\}', GENERATED.read_text(encoding='utf-8')))
    if set(table) != set(NAMES):
        raise RuntimeError('main/factory/generated.h 资源校验表与九项资源不一致')
    for name in NAMES:
        data = (Path(directory) / name).read_bytes()
        if (len(data), zlib.crc32(data)) != table[name]:
            raise RuntimeError('资源与固件校验表不一致（出货启动会失败）：' + name)

def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()

def source_digest():
    files = []
    for directory in ('main', 'components', 'assets/fs'):
        files.extend(p for p in (ROOT / directory).rglob('*') if p.is_file() and p.suffix not in ('.pyc',))
    files.extend(ROOT / p for p in ('CMakeLists.txt', 'partitions.csv', 'sdkconfig.defaults', 'dependencies.lock', 'tools/idf_tls_poll_fix.cmake'))
    h = hashlib.sha256()
    for p in sorted(files):
        if p.exists():
            h.update(p.relative_to(ROOT).as_posix().encode()); h.update(p.read_bytes())
    return h.hexdigest()

def load_package(check_source=True):
    if not POINTER.exists():
        raise RuntimeError('尚未准备烧录包。请先运行 tools/prepare_quick_flash.ps1 一次。')
    folder = (ROOT / json.loads(POINTER.read_text(encoding='utf-8'))['folder']).resolve()
    if not folder.is_relative_to((ROOT / 'build/quick-flash-packages').resolve()):
        raise RuntimeError('烧录包路径无效')
    manifest = json.loads((folder / 'manifest.json').read_text(encoding='utf-8'))
    expected = set(FIRMWARE) | set(RESOURCES.values()) | {'fscheck.exe', MARKER} | {'assets/' + n for n in NAMES}
    if manifest.get('schema') != 2 or set(manifest['files']) != expected:
        raise RuntimeError('烧录包是旧格式或不完整（缺少出货镜像）。请运行 tools/prepare_quick_flash.ps1 重新准备一次。')
    for name, item in manifest['files'].items():
        file = folder / name
        if file.stat().st_size != item['size'] or sha(file) != item['sha256']:
            raise RuntimeError('烧录包文件损坏：' + name)
    for name, (_, limit) in FIRMWARE.items():
        if not 0 < (folder / name).stat().st_size <= limit:
            raise RuntimeError('烧录包大小越界：' + name)
    for name in RESOURCES.values():
        if (folder / name).stat().st_size != RESOURCE_SIZE:
            raise RuntimeError('资源镜像大小错误：' + name)
    if not marker_valid((folder / MARKER).read_bytes()):
        raise RuntimeError('烧录包出厂标志无效')
    if check_source and manifest['source_sha256'] != source_digest():
        raise RuntimeError('固件源码已变化。请运行 tools/prepare_quick_flash.ps1 更新烧录包一次；日常烧录无需编译。')
    return folder, manifest

def prune_packages(current, root=None):
    """Remove every package folder except `current`, including leftovers of failed runs."""
    root = Path(root or ROOT / 'build/quick-flash-packages')
    removed = 0
    for entry in root.iterdir():
        if entry.is_dir() and entry.resolve() != Path(current).resolve():
            shutil.rmtree(entry)
            removed += 1
    return removed

def host_cc():
    """Native gcc for the resource checker: WEATHER_HOST_CC, the gcc next to the
    host-test g++ (WEATHER_HOST_CXX), or gcc on PATH."""
    if os.environ.get('WEATHER_HOST_CC'):
        return os.environ['WEATHER_HOST_CC']
    cxx = os.environ.get('WEATHER_HOST_CXX')
    if cxx:
        sibling = Path(cxx).with_name('gcc' + Path(cxx).suffix)
        if sibling.is_file():
            return str(sibling)
    return shutil.which('gcc')

def prepare():
    folder = ROOT / 'build/quick-flash-packages' / (datetime.now().strftime('%Y%m%d-%H%M%S-') + uuid.uuid4().hex[:6])
    (folder / 'assets').mkdir(parents=True)
    for name in NAMES:
        shutil.copyfile(ROOT / 'assets/fs' / name, folder / 'assets' / name)
    for source, target in [('bootloader/bootloader.bin','bootloader.bin'), ('partition_table/partition-table.bin','partition-table.bin'), ('weather_epaper.bin','firmware.bin')]:
        shutil.copyfile(ROOT / 'build' / source, folder / target)
    cc = host_cc()
    if not cc:
        raise SystemExit('Host gcc not found: pass -Cc to prepare_quick_flash.ps1, set WEATHER_HOST_CC, or add gcc to PATH')
    lfs = ROOT / 'managed_components/joltwallet__littlefs/src/littlefs'
    subprocess.run([cc, '-O2', '-DLFS_NO_DEBUG', '-DLFS_NO_WARN', '-DLFS_NO_ERROR', '-I' + str(lfs), str(ROOT / 'tools/flash_resources.c'), str(lfs / 'lfs.c'), str(lfs / 'lfs_util.c'), '-o', str(folder / 'fscheck.exe')], check=True)
    check_resource_table(folder / 'assets')
    (folder / MARKER).write_bytes(firmware_marker())
    for operation in ('create', 'check'):
        for mode, name in RESOURCES.items():
            marker = [str(folder / MARKER)] if mode == 'ship' else []
            subprocess.run([str(folder / 'fscheck.exe'), operation, str(folder / name), str(folder / 'assets')] + marker, check=True)
    files = {p.relative_to(folder).as_posix(): {'size':p.stat().st_size, 'sha256':sha(p)} for p in folder.rglob('*') if p.is_file()}
    desc = json.loads((ROOT / 'build/project_description.json').read_text())
    manifest = {'schema':2, 'version':desc['project_version'], 'created':datetime.now(timezone.utc).isoformat(),
                'source_sha256':source_digest(), 'files':files}
    (folder / 'manifest.json').write_text(json.dumps(manifest, indent=2), encoding='utf-8')
    temp = POINTER.with_suffix('.tmp')
    temp.write_text(json.dumps({'folder':folder.relative_to(ROOT).as_posix()}), encoding='utf-8')
    os.replace(temp, POINTER)
    load_package()
    # Only after the new package is published and re-verified.
    removed = prune_packages(folder)
    print('烧录包已准备完成（后续烧录不再编译）：' + str(folder) + (f'；已删除 {removed} 个旧包' if removed else ''))

if __name__ == '__main__':
    prepare()
