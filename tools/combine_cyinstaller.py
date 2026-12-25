"""Combine fresh Windows and Linux CyInstaller releases for Shaderixel."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import zipfile

from fetch_cyinstaller import engine, sha256

ROOT = Path(__file__).resolve().parents[1]
MANIFEST = ROOT / '.cyinstaller/cyinstaller.json'
PLATFORMS = {'win-x64', 'linux-x64'}


def verified_files(folder, platform, version):
    prefix = f'Shaderixel-{version}-{platform}'
    names = {prefix + ext for ext in ('.zip', '-portable.zip', '-portable-payload.zip')}
    names.add(f'cyinstall-{platform}.zip')
    if platform == 'win-x64':
        names.update((prefix + '-setup.exe', 'Shaderixel-win-x64-websetup.exe'))
    else:
        names.update((prefix + '-setup.run', prefix + '.deb'))
    sums = {}
    for line in (folder / 'SHA256SUMS.txt').read_text(encoding='utf-8').splitlines():
        checksum, name = line.split('  ', 1)
        sums[name] = checksum
    for name in sorted(names | {'cyinstaller.json', 'update.json'}):
        if sums.get(name) != sha256(folder / name):
            raise ValueError(f'Checksum failed for {folder / name}')
    # A missing built-in pattern may be regenerated outside the installer receipt
    # and then block restoration of the previous managed file on rollback.
    for name in (prefix + ext for ext in ('.zip', '-portable.zip', '-portable-payload.zip')):
        with zipfile.ZipFile(folder / name) as package:
            for pattern in ('Briques', 'Bruit', 'Damier', 'Grille', 'Pois', 'Rayures'):
                path = f'shaders/patterns/{pattern}.png'
                if path not in package.namelist() or package.read(path) != (ROOT / path).read_bytes():
                    raise ValueError(f'Missing or changed built-in pattern in {name}: {path}')
    metadata = json.loads((folder / 'update.json').read_bytes())
    if (metadata['version'] != version or metadata['app_id'] != 'mrmybal.shaderixel'
            or metadata['signing'] != {'mode': 'github'} or platform not in metadata['assets']
            or (folder / 'cyinstaller.json').read_bytes() != MANIFEST.read_bytes()):
        raise ValueError(f'Incompatible application or manifest in {folder}')
    lock = json.loads((ROOT / '.cyinstaller/engine-lock.json').read_bytes())
    archive = f'cyinstall-{platform}.zip'
    if sums[archive] != lock['assets'][archive]['sha256']:
        raise ValueError(f'Unexpected CyInstaller engine for {platform}')
    return names


def combine(windows, linux, out):
    version = (ROOT / 'VERSION').read_text(encoding='ascii').strip()
    channel = 'beta' if '-' in version.partition('+')[0] else 'stable'
    if out.exists():
        raise FileExistsError(f'Choose a new release directory: {out}')
    cli = engine('win-x64') / 'cyinstall.exe' if os.name == 'nt' else engine('linux-x64') / 'cyinstall'
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out.parent) as temp:
        stage = Path(temp) / 'assets'
        stage.mkdir()
        shutil.copyfile(MANIFEST, stage / 'cyinstaller.json')
        for folder, platform in ((windows, 'win-x64'), (linux, 'linux-x64')):
            for name in verified_files(folder, platform, version):
                shutil.copyfile(folder / name, stage / name)
        subprocess.run([str(cli), 'release-manifest', '--manifest', str(MANIFEST),
                        '--changelog', str(ROOT / 'CHANGELOG.md'), '--version', version,
                        '--assets', str(stage)], check=True)
        update = json.loads((stage / 'update.json').read_bytes())
        if (set(update['assets']) != PLATFORMS or update['version'] != version
                or update['channel'] != channel or update['signing'] != {'mode': 'github'}):
            raise ValueError('Unexpected update channel, version, platforms or signing mode')
        hashes = {p.name: sha256(p) for p in sorted(stage.iterdir())}
        for platform, entries in update['assets'].items():
            required = {'setup', 'engine', 'payload', 'portable', 'portable_payload'}
            if platform == 'linux-x64':
                required.add('deb')
            if not required.issubset(entries):
                raise ValueError(f'Incomplete update assets for {platform}')
            for asset in [update['manifest'], *entries.values()]:
                name = asset['file']
                if hashes[name] != asset['sha256'] or (stage / name).stat().st_size != asset['size']:
                    raise ValueError(f'Incorrect update metadata for {name}')
        (stage / 'SHA256SUMS.txt').write_text(
            ''.join(f'{value}  {name}\n' for name, value in hashes.items()), encoding='ascii', newline='\n')
        stage.rename(out)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--windows', required=True, type=Path)
    parser.add_argument('--linux', required=True, type=Path)
    parser.add_argument('--out', required=True, type=Path)
    args = parser.parse_args()
    combine(args.windows, args.linux, args.out.resolve())
