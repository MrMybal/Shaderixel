"""Fetch the locked native Slang SDK and BC decoder used by Linux builds.

The editor's existing external/ source integration is preserved. Existing SDK
directories are checked, never reset or replaced. No CI or publication is used.
"""
import hashlib
import json
from pathlib import Path
import tarfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
LOCK = json.loads((ROOT / 'cmake/dependencies.json').read_text(encoding='utf-8'))


def download(url, path, sha256):
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.exists():
        if hashlib.sha256(path.read_bytes()).hexdigest() != sha256:
            raise SystemExit(f'Preserve the modified file before retrying: {path}')
        return
    request = urllib.request.Request(url, headers={'User-Agent': 'Shaderixel-dependency-setup'})
    with urllib.request.urlopen(request, timeout=120) as response:
        data = response.read()
    if hashlib.sha256(data).hexdigest() != sha256:
        raise SystemExit('Dependency checksum mismatch: ' + url)
    path.write_bytes(data)


def main():
    bcdec = LOCK['bcdec']
    for name, sha in bcdec['files'].items():
        download(f"https://raw.githubusercontent.com/iOrange/bcdec/{bcdec['revision']}/{name}",
                 ROOT / 'external/bcdec' / name, sha)
    (ROOT / 'external/bcdec/REVISION').write_text(bcdec['revision'] + '\n')
    slang = LOCK['slang_linux']
    destination = ROOT / 'external/slang-linux'
    marker = destination / '.shaderixel-sdk.json'
    if destination.exists():
        if not marker.is_file() or json.loads(marker.read_text()) != slang:
            raise SystemExit('Preserve the existing Slang directory or pass -DSLANG_DIR=/path/to/your/sdk.')
    else:
        archive = ROOT / 'external/.downloads' / slang['url'].rsplit('/', 1)[1]
        download(slang['url'], archive, slang['sha256'])
        destination.mkdir()
        with tarfile.open(archive) as package:
            package.extractall(destination, filter='data')
        marker.write_text(json.dumps(slang, indent=2) + '\n')
    print('Linux dependencies: Slang', slang['version'], 'and bcdec', bcdec['revision'])


if __name__ == '__main__':
    main()
