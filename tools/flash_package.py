"""Prepare once; immutable firmware/resources packages used by the quick flasher."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import uuid
from datetime import datetime, timezone

ROOT = Path(__file__).resolve().parents[1]
POINTER = ROOT / 'build/quick-flash-current.json'
NAMES = ('font10', 'font12', 'font32', 'font60', 'font70', 'weathericon', 'weathericon32', 'weathericon50', 'weathericon80')
IMAGES = {'bootloader.bin': (0, 0x8000), 'partition-table.bin': (0x8000, 0x1000),
          'firmware.bin': (0x10000, 0x1B0000), 'resources.bin': (0x1C0000, 0x240000)}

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
    expected = set(IMAGES) | {'fscheck.exe'} | {'assets/' + n for n in NAMES}
    if manifest.get('schema') != 1 or set(manifest['files']) != expected:
        raise RuntimeError('烧录包清单不完整')
    for name, item in manifest['files'].items():
        file = folder / name
        if file.stat().st_size != item['size'] or sha(file) != item['sha256']:
            raise RuntimeError('烧录包文件损坏：' + name)
    for name, (_, limit) in IMAGES.items():
        if not 0 < (folder / name).stat().st_size <= limit:
            raise RuntimeError('烧录包大小越界：' + name)
    if (folder / 'resources.bin').stat().st_size != 0x240000:
        raise RuntimeError('资源镜像大小错误')
    if check_source and manifest['source_sha256'] != source_digest():
        raise RuntimeError('固件源码已变化。请运行 tools/prepare_quick_flash.ps1 更新烧录包一次；日常烧录无需编译。')
    return folder, manifest

def prepare():
    folder = ROOT / 'build/quick-flash-packages' / (datetime.now().strftime('%Y%m%d-%H%M%S-') + uuid.uuid4().hex[:6])
    (folder / 'assets').mkdir(parents=True)
    for name in NAMES:
        shutil.copyfile(ROOT / 'assets/fs' / name, folder / 'assets' / name)
    for source, target in [('bootloader/bootloader.bin','bootloader.bin'), ('partition_table/partition-table.bin','partition-table.bin'), ('weather_epaper.bin','firmware.bin')]:
        shutil.copyfile(ROOT / 'build' / source, folder / target)
    cc = os.environ.get('WEATHER_HOST_CC') or shutil.which('gcc')
    if not cc:
        raise SystemExit('Host gcc not found: add it to PATH or set WEATHER_HOST_CC')
    lfs = ROOT / 'managed_components/joltwallet__littlefs/src/littlefs'
    subprocess.run([cc, '-O2', '-DLFS_NO_DEBUG', '-DLFS_NO_WARN', '-DLFS_NO_ERROR', '-I' + str(lfs), str(ROOT / 'tools/flash_resources.c'), str(lfs / 'lfs.c'), str(lfs / 'lfs_util.c'), '-o', str(folder / 'fscheck.exe')], check=True)
    for mode in ('create', 'check'):
        subprocess.run([str(folder / 'fscheck.exe'), mode, str(folder / 'resources.bin'), str(folder / 'assets')], check=True)
    files = {p.relative_to(folder).as_posix(): {'size':p.stat().st_size, 'sha256':sha(p)} for p in folder.rglob('*') if p.is_file()}
    desc = json.loads((ROOT / 'build/project_description.json').read_text())
    manifest = {'schema':1, 'version':desc['project_version'], 'created':datetime.now(timezone.utc).isoformat(),
                'source_sha256':source_digest(), 'files':files}
    (folder / 'manifest.json').write_text(json.dumps(manifest, indent=2), encoding='utf-8')
    temp = POINTER.with_suffix('.tmp')
    temp.write_text(json.dumps({'folder':folder.relative_to(ROOT).as_posix()}), encoding='utf-8')
    os.replace(temp, POINTER)
    load_package()
    print('烧录包已准备完成（后续烧录不再编译）：' + str(folder))

if __name__ == '__main__':
    prepare()
