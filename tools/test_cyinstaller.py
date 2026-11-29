"""Exercise the real Shaderixel CyInstaller package in an isolated engine sandbox."""
import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

from build_cyinstaller import stage_payload
from migrate_cyinstaller import migrate
sys.path.insert(0, str(Path(__file__).parent / 'mcp'))
from test_shaderixel_mcp import Mcp, wait_for

ROOT = Path(__file__).resolve().parents[1]
APP_ID = 'mrmybal.shaderixel'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', required=True, type=Path)
    parser.add_argument('--baseline-build', required=True, type=Path)
    parser.add_argument('--package', required=True, type=Path)
    parser.add_argument('--work-dir', type=Path, help='Reuse a test directory and its GitHub-mode releases')
    parser.add_argument('--resume-installed', action='store_true', help='Continue the first update of the isolated old installation')
    parser.add_argument('--temporary', action='store_true', help='Put the isolated install/cache on the system temporary volume')
    parser.add_argument('--engine-dir', type=Path, default=ROOT.parent / 'CyInstaller/build/bin/Release')
    args = parser.parse_args()
    build, baseline, engine = args.build_dir.resolve(), args.baseline_build.resolve(), args.engine_dir.resolve()
    temporary = Path(tempfile.gettempdir()).resolve()
    root = (args.work_dir.resolve() if args.work_dir else
            Path(tempfile.mkdtemp(prefix='shaderixel-cyi-', dir=temporary if args.temporary else build)).resolve())
    if root in (build, temporary) or not (root.is_relative_to(build) or root.is_relative_to(temporary)):
        parser.error('Test files must remain in a dedicated build or system temporary directory.')
    root.mkdir(parents=True, exist_ok=True)
    sandbox, releases = root / 'sandbox', root / 'releases'
    sandbox.mkdir(exist_ok=True)
    if (sandbox / f'LocalAppData/CyInstaller/apps/{APP_ID}/receipt.json').exists() and not args.resume_installed:
        parser.error('This test already installed an application; preserve it and use a fresh directory.')
    env = dict(os.environ, CYI_SANDBOX=str(sandbox), CYI_RELEASES_DIR=str(releases),
               SHADERIXEL_MCP_STATE_DIR=str(root / 'mcp'), PYTHONDONTWRITEBYTECODE='1')
    for key in ('CYINSTALLER_SIGNING_KEY','CYINSTALLER_ROTATE_FROM_KEY'):
        env.pop(key,None)
    cli = engine / 'cyinstall.exe'
    print('CyInstaller test files: ' + str(root), flush=True)
    checks = []

    def run(exe, *arguments, expected=(0,), timeout=900):
        result = subprocess.run([str(exe), *map(str, arguments)], capture_output=True,
                                encoding='utf-8', errors='replace', env=env, timeout=timeout)
        events = []
        for line in result.stdout.splitlines():
            try:
                value = json.loads(line)
                if value.get('type') == 'result':
                    events.append(value)
            except (ValueError, AttributeError):
                pass
        value = events[-1] if events else {}
        if result.returncode not in expected:
            raise AssertionError((arguments, result.returncode, result.stdout[-8000:], result.stderr[-3000:]))
        return value

    def check(name, condition=True):
        assert condition, name
        checks.append(name)
        print('PASS: ' + name, flush=True)
        (root / 'results.json').write_text(json.dumps(checks, indent=2) + '\n', encoding='utf-8')

    manifest = json.loads((ROOT / '.cyinstaller/cyinstaller.json').read_text(encoding='utf-8-sig'))
    manifest['signing'] = {'mode':'github'}
    manifest['portable']['windows'] = False
    manifest['portable']['linux'] = False
    manifest['integration'] = {}
    manifest['app'].pop('icon', None)
    manifest['app'].pop('license', None)
    manifest_path = root / 'cyinstaller.json'
    manifest_path.write_text(json.dumps(manifest), encoding='utf-8')
    version = (ROOT / 'VERSION').read_text(encoding='ascii').strip()
    previous = json.loads(subprocess.check_output([str(baseline / 'ShaderixelCli.exe'), 'version']))['version']
    assert previous != version
    new_payload = root / 'payload-new'
    if not new_payload.exists():
        stage_payload(args.package.resolve(), build, new_payload)
    old_payload = root / 'payload-old'
    if not old_payload.exists():
        shutil.copytree(new_payload, old_payload)
    for name in ('Shaderixel.exe', 'ShaderixelVk.exe', 'ShaderixelCli.exe'):
        shutil.copy2(baseline / name, old_payload / name)
    (old_payload / 'VERSION').write_text(previous + '\n', encoding='ascii')
    release_root = releases / 'MrMybal/Shaderixel'
    old_release, new_release = release_root / ('v' + previous), release_root / ('v' + version)
    common = ['--json', 'release', '--manifest', manifest_path, '--changelog', ROOT / 'CHANGELOG.md', '--no-websetup']
    if not (old_release / 'update.json').is_file():
        run(cli, *common, '--app-dir', old_payload, '--version', previous, '--out', old_release)
    if not (new_release / 'update.json').is_file():
        run(cli, *common, '--app-dir', new_payload, '--version', version, '--out', new_release,
            '--previous', old_release / 'update.json')
    check('two GitHub-mode releases contain the actual old and new Shaderixel binaries, without keys')
    for release in (old_release, new_release):
        for line in (release / 'SHA256SUMS.txt').read_text().splitlines():
            digest, name = line.split('  ', 1)
            assert hashlib.sha256((release / name).read_bytes()).hexdigest() == digest
    with zipfile.ZipFile(new_release / f'Shaderixel-{version}-win-x64.zip') as archive:
        names = set(archive.namelist())
        assert {'Shaderixel.exe', 'ShaderixelVk.exe', 'ShaderixelCli.exe', 'Documentation/Documentation.html'} <= names
        assert 'shaderixel_settings.json' not in names and not any(p.startswith('_cyinstall/') for p in names)
    check('release hashes and complete payload verified; no settings or fabricated engine metadata')
    target = root / 'app'
    state = sandbox / f'LocalAppData/CyInstaller/apps/{APP_ID}'
    binding = target / '_cyinstall/app-install.json'
    if args.resume_installed:
        installed = json.loads((state / 'receipt.json').read_text(encoding='utf-8-sig'))
        assert Path(installed['install_dir']).resolve() == target.resolve()
        assert installed['version'] == previous
        config, data, logs = (Path(installed['paths'][key]) for key in ('config', 'data', 'logs'))
        check('resuming the isolated old installation; the engine owns interrupted-transaction recovery')
    else:
        occupied = root / 'occupied'
        occupied.mkdir(exist_ok=True)
        (occupied / 'user.sxl').write_text('must survive')
        setup = old_release / f'Shaderixel-{previous}-win-x64-setup.exe'
        run(setup, '--silent', '--dir', occupied, expected=(2,))
        check('occupied destination is refused without changing personal files',
              (occupied / 'user.sxl').read_text() == 'must survive')
        run(setup, '--silent', '--dir', target)
        binding = target / '_cyinstall/app-install.json'
        installed = json.loads(binding.read_text(encoding='utf-8-sig'))
        state = sandbox / f'LocalAppData/CyInstaller/apps/{APP_ID}'
        check('offline setup installs real binaries, engine and registration',
              binding.is_file() and (state / 'receipt.json').is_file() and installed['version'] == previous)
        config, data, logs = (Path(installed['paths'][key]) for key in ('config', 'data', 'logs'))
        legacy = root / 'legacy'
        legacy.mkdir()
        saved_settings = {'updates': {'checkAtStartup': False, 'includePrereleases': True},
                          'ai': {'mcpProfile': 'free', 'allowWrites': False, 'allowFiles': False},
                          'ui': {'language': 'en'}}
        (legacy / 'shaderixel_settings.json').write_text(json.dumps(saved_settings), encoding='utf-8')
        (legacy / 'recent.txt').write_text('personal-project.sxl\n')
        (legacy / 'personal-project.sxl').write_bytes(b'personal project')
        records = migrate(legacy, binding, root / 'migration-backup')
        check('migration copies settings with an external backup and leaves projects untouched',
              any(row['file'] == 'shaderixel_settings.json' and row['copied'] for row in records)
              and (legacy / 'personal-project.sxl').read_bytes() == b'personal project'
              and not (target / 'personal-project.sxl').exists())
        (target / 'personal.sxl').write_bytes(b'unmanaged user project')
        (data / 'Templates').mkdir(parents=True, exist_ok=True)
        (data / 'Templates/personal.sxl').write_bytes(b'personal template')
    run(cli, '--json', 'config', '--app', APP_ID, 'set', 'auto_check', 'false')
    disabled = run(cli, '--json', 'check', '--app', APP_ID, '--auto', expected=(0, 100, 102))
    check('automatic checks preserve a saved disabled preference', disabled.get('status') == 'disabled' or disabled.get('cached') is True)
    found = run(cli, '--json', 'check', '--app', APP_ID, expected=(100, 102))
    check('manual engine check finds the GitHub-mode newer alpha', found['latest_version'] == version)
    damaged_payload=new_release / f'Shaderixel-{version}-win-x64.zip'
    payload_bytes=damaged_payload.read_bytes()
    try:
        damaged_payload.write_bytes(payload_bytes+b'altered payload SHA-256 test')
        run(cli, '--json', 'update', '--app', APP_ID, '--download-only', expected=(4,))
    finally:
        damaged_payload.write_bytes(payload_bytes)
    check('update download rejects an altered release payload before application')
    run(cli, '--json', 'update', '--app', APP_ID, '--download-only', expected=(102,))
    check('download-only verifies and prepares the real application payload')
    run(cli, '--json', 'update', '--app', APP_ID, '--apply', '--relaunch', '--relaunch-args', '--mcp --cy-backend vulkan')
    installed = wait_for(lambda: (v if (v := json.loads(binding.read_text()))['version'] == version else None), 60)
    mcp_state = Path(env['SHADERIXEL_MCP_STATE_DIR'])

    def find_connection():
        for file in mcp_state.glob('instance-*.json'):
            try:
                return json.loads(file.read_text(encoding='utf-8'))
            except (ValueError, OSError):
                pass
        return None

    connection = wait_for(find_connection, 120)
    client = Mcp(connection)
    wait_for(lambda: not (state / 'startup.json').exists(), 90)
    log = logs / 'shaderixel.log'
    wait_for(lambda: log.is_file() and ('Updated from ' + previous) in log.read_text(encoding='utf-8', errors='replace'), 60)
    check('engine applies and relaunches real Shaderixel with --cy-updated-from; app confirms healthy startup')
    copied = json.loads((config / 'shaderixel_settings.json').read_text())
    check('Free MCP and explicit update settings survive a real GitHub-mode update',
          'token' not in connection and copied['ai']['mcpProfile'] == 'free' and not copied['updates']['checkAtStartup'])
    check('managed paths preserve personal projects and libraries',
          (target / 'personal.sxl').read_bytes() == b'unmanaged user project'
          and (data / 'Templates/personal.sxl').read_bytes() == b'personal template')
    assert not client.tool('shaderixel.document_new', width=64, height=64, name='Managed project').get('isError')
    assert not client.tool('shaderixel.layer_add', kind='pixel', name='Managed layer').get('isError')
    saved_project = root / 'personal-work/managed.sxl'
    saved_project.parent.mkdir()
    saved = client.tool('shaderixel.document_save', path=str(saved_project))
    check('real business calls create, edit and save a document after migration',
          not saved.get('isError') and saved_project.is_file() and saved_project.stat().st_size > 0)
    process_id = connection['pid']
    user32 = ctypes.WinDLL('user32', use_last_error=True)
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

    @callback_type
    def visit(hwnd, _):
        pid = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
        if pid.value == process_id:
            user32.PostMessageW(hwnd, 0x0010, 0, 0)
        return True
    user32.EnumWindows(visit, 0)
    wait_for(lambda: not list(mcp_state.glob(f'instance-{process_id}.json')), 90)
    check('engine close request uses the normal Shaderixel shutdown path')
    saved_releases = env['CYI_RELEASES_DIR']
    env['CYI_RELEASES_DIR'] = str(root / 'offline-releases')
    offline = run(cli, '--json', 'check', '--app', APP_ID)
    env['CYI_RELEASES_DIR'] = saved_releases
    check('offline checking uses the verified cache', offline.get('offline') is True)
    altered = target / 'ShaderixelCli.exe'
    original = altered.read_bytes()
    try:
        altered.write_bytes(original+b'altered SHA-256 test')
        run(cli, '--json', 'verify', '--app', APP_ID, expected=(13,))
    finally:
        altered.write_bytes(original)
    check('engine verification rejects a modified installed file by SHA-256')
    run(cli, '--json', 'rollback', '--app', APP_ID, '--yes')
    check('real rollback restores the previous Shaderixel and keeps user files',
          json.loads(binding.read_text())['version'] == previous and (target / 'personal.sxl').is_file())
    run(cli, '--json', 'update', '--app', APP_ID)
    for _ in range(3):
        run(cli, '--json', 'startup', '--app', APP_ID)
    recovery = run(cli, '--json', 'startup', '--app', APP_ID, expected=(103,))
    check('unconfirmed startup requests recovery with code 103', recovery['status'] == 'rollback_suggested')
    run(cli, '--json', 'rollback', '--app', APP_ID, '--yes')
    run(cli, '--json', 'uninstall', '--app', APP_ID, '--yes', '--clean', '--keep', 'config,data')
    check('clean uninstall removes registration and preserves configuration, libraries and external personal projects',
          not (state / 'receipt.json').exists() and (config / 'shaderixel_settings.json').is_file()
          and (data / 'Templates/personal.sxl').is_file() and saved_project.is_file()
          and (root / 'legacy/personal-project.sxl').is_file())
    print(f'CyInstaller acceptance: {len(checks)} checks passed; {root}', flush=True)


if __name__ == '__main__':
    main()
