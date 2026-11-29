"""Validate the final production-manifest offline setup in a temporary CyInstaller sandbox."""
import argparse
import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time
import shutil
if os.name == 'nt':
    import winreg

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--release', required=True, type=Path)
    parser.add_argument('--engine-dir', type=Path, default=ROOT.parent / 'CyInstaller/build/bin/Release')
    parser.add_argument('--location', choices=('default','custom'), default='custom')
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    release = args.release.resolve()
    manifest = json.loads((release / 'cyinstaller.json').read_text(encoding='utf-8-sig'))
    version = json.loads((release / 'update.json').read_text())['version']
    root = Path(tempfile.mkdtemp(prefix='shaderixel-production-setup-'))
    env = dict(os.environ, CYI_SANDBOX=str(root / 'sandbox'), CYI_RELEASES_DIR=str(root / 'offline-releases'))
    env.pop('SHADERIXEL_MCP_STATE_DIR', None)
    target = (root / 'sandbox/LocalAppData/Programs/Shaderixel' if args.location == 'default'
              else root / 'custom location/caf\u00e9 choisi')
    cli = args.engine_dir.resolve() / 'cyinstall.exe'
    setup = release / f'Shaderixel-{version}-win-x64-setup.exe'
    checks = []

    def check(text, condition=True):
        assert condition, text
        checks.append(text)
        print('PASS: ' + text, flush=True)

    def run(exe, *arguments, expected=(0,)):
        result = subprocess.run([str(exe), *map(str, arguments)], env=env, capture_output=True,
                                text=True, encoding='utf-8', errors='replace', timeout=900)
        assert result.returncode in expected, (result.returncode, result.stdout[-6000:], result.stderr)
        return result.stdout

    print('Production setup test: ' + str(root), flush=True)
    destination = [] if args.location == 'default' else ['--dir', target]
    run(setup, '--silent', *destination, '--log', root / 'setup.log')
    binding = json.loads((target / '_cyinstall/app-install.json').read_text())
    state = root / 'sandbox/LocalAppData/CyInstaller/apps' / manifest['app']['id']
    installed_manifest = json.loads((target / '_cyinstall/cyinstaller.json').read_text())
    assert manifest['app']['name'] == installed_manifest['app']['name'] == 'Shaderixel'
    assert manifest['install']['allow_custom_dir'] is True
    assert Path(binding['install_dir']).resolve() == target.resolve()
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r'Software\CyInstaller-Sandbox\HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\mrmybal.shaderixel') as key:
        assert winreg.QueryValueEx(key,'DisplayName')[0] == 'Shaderixel'
    check(args.location + ' destination, Shaderixel shortcut and Windows uninstall display name',
          bool(list((root/'sandbox').rglob('Shaderixel.lnk'))))
    check('production offline setup installs and keeps explicit GitHub verification without a key',
          installed_manifest['signing'] == manifest['signing'] == {'mode':'github'}
          and binding['version'] == version and (state / 'receipt.json').is_file())
    run(cli, '--json', 'verify', '--app', manifest['app']['id'])
    check('installed production payload passes engine verification')
    local = root/'offline-releases/MrMybal/Shaderixel'/('v'+version)
    local.mkdir(parents=True)
    for name in ('update.json','cyinstaller.json'):
        shutil.copy2(release/name,local/name)
    run(cli,'--json','update','--app',manifest['app']['id'],'--version',version)
    check('same-version update check preserves the recorded destination',
          Path(json.loads((target/'_cyinstall/app-install.json').read_text())['install_dir']).resolve()==target.resolve())
    config, data = (Path(binding['paths'][key]) for key in ('config', 'data'))
    config.mkdir(parents=True, exist_ok=True)
    (config / 'shaderixel_settings.json').write_text(json.dumps({'updates': {
        'checkAtStartup': False, 'includePrereleases': True}}), encoding='utf-8')
    (target / 'personal.sxl').write_bytes(b'personal file in install directory')
    run(setup, '--silent', '--dir', target, expected=(18,))
    check('repeated setup recognizes the managed install and preserves existing files',
          (target / 'personal.sxl').is_file())
    startup=subprocess.STARTUPINFO()
    startup.dwFlags|=subprocess.STARTF_USESHOWWINDOW
    startup.wShowWindow=7
    process = subprocess.Popen([str(target / 'Shaderixel.exe'), '--mcp'], env=env, cwd=target,startupinfo=startup)
    try:
        connection_file = data / 'Mcp' / f'instance-{process.pid}.json'
        deadline = time.monotonic() + 90
        while not connection_file.is_file():
            assert process.poll() is None, process.returncode
            assert time.monotonic() < deadline
            time.sleep(.1)
        connection = json.loads(connection_file.read_text())
        check('GUI publishes Free MCP in the actual managed data directory', 'token' not in connection)
        app_cli = target / 'ShaderixelCli.exe'
        result = json.loads(run(app_cli, 'invoke', 'shaderixel.document_new', json.dumps({'width': 64, 'height': 64})))
        assert result['width'] == 64
        assert json.loads(run(app_cli, 'invoke', 'shaderixel.document_info'))['width'] == 64
        saved = root / 'external-project.sxl'
        assert json.loads(run(app_cli, 'invoke', 'shaderixel.document_save', json.dumps({'path': str(saved)})))['path'] == str(saved)
        check('native CLI discovers the managed MCP instance and saves a real document', saved.stat().st_size > 0)
        user32 = ctypes.WinDLL('user32', use_last_error=True)
        callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
        @callback_type
        def close(hwnd, _):
            pid = wintypes.DWORD()
            user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
            if pid.value == process.pid:
                user32.PostMessageW(hwnd, 0x0010, 0, 0)
            return True
        user32.EnumWindows(close, 0)
        assert process.wait(timeout=60) == 0
    finally:
        if process.poll() is None:
            process.terminate()
            process.wait(timeout=30)
    run(cli, '--json', 'uninstall', '--app', manifest['app']['id'], '--yes')
    check('normal uninstall removes binaries and registration, keeping config and personal files',
          not (state / 'receipt.json').exists() and not (target / 'Shaderixel.exe').exists()
          and (target / 'personal.sxl').is_file() and (config / 'shaderixel_settings.json').is_file()
          and (root / 'external-project.sxl').is_file())
    (args.output or ROOT / 'build/cyinstaller-production-setup-results.json').write_text(
        json.dumps({'passed': True, 'checks': checks, 'testRoot': str(root)}, indent=2) + '\n', encoding='utf-8')
    print(f'Production setup: {len(checks)} checks passed', flush=True)


if __name__ == '__main__':
    main()
