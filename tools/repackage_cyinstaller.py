"""Repackage a verified release without compiling or changing native binaries."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import zipfile

from fetch_cyinstaller import engine as verified_engine
from package_readme import copy_readme

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / '.CyDocBuild'))
from build_manual import copy_manual


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def native_hashes(folder):
    result = {}
    for path in folder.rglob('*'):
        if not path.is_file():
            continue
        with path.open('rb') as stream:
            magic = stream.read(4)
        if magic.startswith(b'MZ') or magic == b'\x7fELF':
            result[path.relative_to(folder).as_posix()] = digest(path)
    return result


def prepare(release, platform, payload):
    version = (ROOT / 'VERSION').read_text(encoding='ascii').strip()
    update = json.loads((release / 'update.json').read_text(encoding='utf-8'))
    expected = dict((name, sha) for sha, name in
                    (line.split('  ', 1) for line in (release / 'SHA256SUMS.txt').read_text().splitlines()))
    for name in ('update.json', 'cyinstaller.json'):
        assert digest(release / name) == expected[name], name
    assert digest(release / 'cyinstaller.json') == update['manifest']['sha256']
    current = json.loads((ROOT / '.cyinstaller/cyinstaller.json').read_text(encoding='utf-8'))
    previous = json.loads((release / 'cyinstaller.json').read_text(encoding='utf-8'))
    assert update['version'] == version
    assert previous['app']['id'] == current['app']['id'] == 'mrmybal.shaderixel'
    assert previous['signing'] == current['signing'] == {'mode': 'github'}
    for key in ('paths', 'portable', 'source'):
        assert previous[key] == current[key], key
    asset = update['assets'][platform]['payload']
    assert Path(asset['file']).name == asset['file']
    archive = release / asset['file']
    assert digest(archive) == asset['sha256']
    assert not payload.exists(), 'Choose a fresh payload directory'
    payload.mkdir(parents=True)
    with zipfile.ZipFile(archive) as package:
        for entry in package.infolist():
            path = payload / entry.filename
            assert path.resolve().is_relative_to(payload.resolve()), entry.filename
            mode = entry.external_attr >> 16
            assert not stat.S_ISLNK(mode), entry.filename
            assert not entry.filename.startswith('_cyinstall/'), entry.filename
            package.extract(entry, payload)
            if os.name != 'nt' and mode and not entry.is_dir():
                path.chmod(mode & 0o777)
    binaries = native_hashes(payload)
    assert ('Shaderixel.exe' if platform == 'win-x64' else 'Shaderixel') in binaries
    copy_readme(payload)
    copy_manual(payload)
    shutil.copy2(ROOT / 'CHANGELOG.md', payload / 'CHANGELOG.md')
    assert native_hashes(payload) == binaries, 'Native binaries changed during repackaging'
    proof = {'version': version, 'platform': platform, 'originalPayloadSha256': asset['sha256'],
             'nativeBinaries': binaries, 'recompiled': False}
    payload.with_name(payload.name + '-reuse.json').write_text(json.dumps(proof, indent=2) + '\n', encoding='utf-8')
    return proof


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--release-dir', required=True, type=Path)
    parser.add_argument('--platform', required=True, choices=('win-x64', 'linux-x64'))
    parser.add_argument('--payload', required=True, type=Path)
    parser.add_argument('--out', type=Path)
    parser.add_argument('--engine-dir', type=Path)
    parser.add_argument('--prepare-only', action='store_true')
    args = parser.parse_args()
    proof = prepare(args.release_dir.resolve(), args.platform, args.payload.resolve())
    if args.prepare_only:
        print(json.dumps(proof, indent=2))
        return
    native = 'win-x64' if os.name == 'nt' else 'linux-x64'
    if args.platform != native or args.out is None:
        parser.error('Release generation requires the matching native OS and --out; use --prepare-only to stage elsewhere.')
    assert not args.out.exists(), 'Choose a fresh release output directory'
    engine = verified_engine(native, args.engine_dir)
    cli = engine / ('cyinstall.exe' if os.name == 'nt' else 'cyinstall')
    manifest = ROOT / '.cyinstaller/cyinstaller.json'
    subprocess.run([str(cli), 'manifest', 'validate', str(manifest)], check=True)
    app_cli = args.payload.resolve() / ('ShaderixelCli.exe' if os.name == 'nt' else 'ShaderixelCli')
    assert json.loads(subprocess.check_output([str(app_cli), 'version'], encoding='utf-8'))['version'] == proof['version']
    env = {k: v for k, v in os.environ.items() if k not in ('CYINSTALLER_SIGNING_KEY', 'CYINSTALLER_ROTATE_FROM_KEY')}
    command = [str(cli), '--json', 'release', '--manifest', str(manifest),
               '--changelog', str(ROOT / 'CHANGELOG.md'), '--app-dir', str(args.payload.resolve()),
               '--version', proof['version'], '--out', str(args.out.resolve())]
    if native == 'linux-x64':
        command.append('--no-websetup')
    subprocess.run(command, check=True, env=env)
    assert native_hashes(args.payload) == proof['nativeBinaries']
    print('Repackaged verified native binaries without compilation: ' + str(args.out), flush=True)


if __name__ == '__main__':
    main()
