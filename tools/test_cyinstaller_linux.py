"""Validate a real native Shaderixel setup in a fresh, isolated Linux profile.

Run under Xvfb. The setup uses the production GitHub verification mode without
keys. No personal installation, catalogue, GitHub release or workflow is touched.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import signal
import shutil
import subprocess
import sys
import tempfile
import urllib.request
import zipfile

sys.path.insert(0, str(Path(__file__).parent / 'mcp'))
from test_shaderixel_mcp import Mcp, wait_for

APP = 'mrmybal.shaderixel'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--release', required=True, type=Path)
    parser.add_argument('--engine-dir', required=True, type=Path)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    if sys.platform != 'linux':
        parser.error('Run the Linux acceptance test on Linux.')
    release, engine = args.release.resolve(), args.engine_dir.resolve()
    root = Path(tempfile.mkdtemp(prefix='shaderixel-linux-installer-')).resolve()
    sandbox, home = root/'sandbox', root/'home'
    sandbox.mkdir()
    home.mkdir()
    env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home/'.config'),
               XDG_DATA_HOME=str(home/'.local/share'), XDG_CACHE_HOME=str(home/'.cache'),
               XDG_STATE_HOME=str(home/'.local/state'), CYI_SANDBOX=str(sandbox),
               CYI_RELEASES_DIR=str(root/'releases'), SHADERIXEL_MCP_STATE_DIR=str(root/'mcp'))
    cli = engine/'cyinstall'
    checks = []
    print('Linux installer test files: ' + str(root), flush=True)

    def check(name, condition=True):
        assert condition, name
        checks.append(name)
        print('PASS: ' + name, flush=True)
        (root/'results.json').write_text(json.dumps(checks, indent=2)+'\n')

    def run(executable, *arguments, expected=(0,), timeout=600):
        result = subprocess.run([str(executable), *map(str, arguments)], env=env,
                                capture_output=True, text=True, timeout=timeout)
        (root/'commands.log').open('a').write(json.dumps({
            'argv': [str(executable), *map(str, arguments)], 'exit': result.returncode,
            'stdout': result.stdout, 'stderr': result.stderr})+'\n')
        assert result.returncode in expected, (arguments, result.returncode, result.stdout[-6000:], result.stderr[-3000:])
        events = []
        for line in result.stdout.splitlines():
            try:
                value = json.loads(line)
                if isinstance(value, dict) and value.get('type') == 'result':
                    events.append(value)
            except ValueError:
                pass
        return events[-1] if events else {}

    for line in (release/'SHA256SUMS.txt').read_text().splitlines():
        sha, name = line.split('  ', 1)
        assert Path(name).name == name and hashlib.sha256((release/name).read_bytes()).hexdigest() == sha
    payload = next(release.glob('Shaderixel-*-linux-x64.zip'))
    setup = next(release.glob('Shaderixel-*-linux-x64-setup.run'))
    with zipfile.ZipFile(payload) as archive:
        names = set(archive.namelist())
        check('complete native package with manual and plugins', {
            'Shaderixel', 'ShaderixelCli', 'plugins/Exemple/example_plugin.so',
            'Documentation/Documentation.html', 'ai/segment.py'} <= names)
        assert 'shaderixel_settings.json' not in names and not any(n.startswith('_cyinstall/') for n in names)
    check('all published local asset hashes match')
    occupied = root/'occupied'
    occupied.mkdir()
    (occupied/'personal.sxl').write_bytes(b'personal project')
    run(setup, '--silent', '--dir', occupied, expected=(2,))
    check('occupied destination refused without altering user files', (occupied/'personal.sxl').read_bytes() == b'personal project')
    target = root/'caf\u00e9 shared installation'
    run(setup, '--silent', '--dir', target)
    binding = target/'_cyinstall/app-install.json'
    receipt = json.loads(binding.read_text())
    check('offline setup installs native binaries and its own engine',
          receipt['app_id'] == APP and Path(receipt['install_dir']) == target and
          (target/'_cyinstall/cyinstall-ui').is_file() and os.access(target/'Shaderixel', os.X_OK))
    paths = {name: Path(receipt['paths'][name]) for name in ('config', 'data', 'cache', 'logs')}
    assert all(path.is_relative_to(sandbox) for path in paths.values()), paths
    config = paths['config']/'shaderixel_settings.json'
    config.parent.mkdir(parents=True, exist_ok=True)
    config.write_text(json.dumps({'ai': {'mcpProfile': 'free'}, 'updates': {'checkAtStartup': False}, 'ui': {'language': 'fr'}}))
    personal = paths['data']/'Templates/personal.sxl'
    personal.parent.mkdir(parents=True, exist_ok=True)
    personal.write_bytes(b'personal template')
    unmanaged = target/'personal.sxl'
    unmanaged.write_bytes(b'personal project')
    run(cli, '--json', 'verify', '--app', APP)
    check('installed hashes and desktop registration verify')
    version = json.loads(subprocess.check_output([str(target/'ShaderixelCli'), 'version'], env=env))
    expected = json.loads((release/'update.json').read_text())
    check('installed CLI matches the release and the pinned CyMCPSDK',
          version['version'] == expected['version'] and version['sdkVersion'] == '0.8.0' and
          version['sdkRevision'] == '721df76c33e49d7d7b05bb55dc388e2b2207184b')
    with (root/'app-process.log').open('wb') as log:
        process = subprocess.Popen([str(target/'Shaderixel'), '--mcp'], cwd=home, env=env, stdout=log, stderr=subprocess.STDOUT)
        try:
            descriptor = root/f'mcp/instance-{process.pid}.json'
            connection = wait_for(lambda: json.loads(descriptor.read_text()) if descriptor.is_file() else None, 120)
            assert 'token' not in connection
            with urllib.request.urlopen(connection['url']+'/.well-known/cymcp') as response:
                advertisement = json.load(response)
            check('installed Free MCP opens without a token and advertises publicly',
                  advertisement['name'] == 'Shaderixel' and not advertisement['requiresToken'] and advertisement['path'] == '/mcp')
            client = Mcp(connection)
            for operation, arguments in (
                ('document_new', {'width': 64, 'height': 64, 'name': 'Linux acceptance'}),
                ('layer_add', {'kind': 'pixel', 'name': 'Native Linux layer'})):
                result = client.tool('shaderixel.'+operation, **arguments)
                assert not result.get('isError'), result
            saved = root/'personal work/\u00e9t\u00e9.sxl'
            saved.parent.mkdir()
            assert not client.tool('shaderixel.document_save', path=str(saved)).get('isError')
            check('installed app creates, edits and saves a real Unicode project', saved.stat().st_size > 0)
            capture = subprocess.run([str(target/'ShaderixelCli'), 'invoke', 'shaderixel.ui_capture', '-'],
                                     input='{}', text=True, capture_output=True, env=env, check=True)
            uri = json.loads(capture.stdout)['reference']['uri']
            subprocess.run([str(target/'ShaderixelCli'), 'download', uri, str(root/'application.png')], env=env, check=True, capture_output=True)
            run(cli, '--json', 'config', '--app', APP, 'get', 'auto_check', expected=(0,))
            wait_for(lambda: (paths['config']/'cyinstaller-preferences-v1.json').is_file(), 30)
            check('application imports saved updater preference through native engine')
            # CyInstaller's Linux graceful close sends SIGTERM. Saved work closes normally.
            process.send_signal(signal.SIGTERM)
            assert process.wait(timeout=120) == 0
            check('installer close signal uses normal saved-document shutdown')
        finally:
            if process.poll() is None:
                process.kill()
                process.wait(timeout=20)
    original = (target/'logo.png').read_bytes()
    (target/'logo.png').write_bytes(b'damaged fixture')
    run(cli, '--json', 'verify', '--app', APP, expected=(13,))
    run(cli, '--json', 'repair', '--app', APP, '--payload', payload)
    check('repair restores damaged installed file', (target/'logo.png').read_bytes() == original)
    run(cli, '--json', 'verify', '--app', APP)
    check('repair preserves settings, shared user library and unmanaged project',
          json.loads(config.read_text())['ai']['mcpProfile'] == 'free' and personal.read_bytes() == b'personal template' and
          unmanaged.read_bytes() == b'personal project')
    published = root/'releases/MrMybal/Shaderixel'/('v'+version['version'])
    published.mkdir(parents=True)
    for name in ('update.json', 'cyinstaller.json'):
        shutil.copy2(release/name, published/name)
    current = run(cli, '--json', 'check', '--app', APP)
    check('manual updater check accepts the GitHub-mode current release', current.get('status') == 'up_to_date')
    altered = target/'ShaderixelCli'
    original = altered.read_bytes()
    try:
        altered.write_bytes(original+b'altered SHA-256 test')
        run(cli, '--json', 'verify', '--app', APP, expected=(13,))
    finally:
        altered.write_bytes(original)
    check('engine rejects a modified installed file by SHA-256')
    run(cli, '--json', 'uninstall', '--app', APP, '--yes')
    check('uninstall removes executables and keeps requested personal data',
          not (target/'Shaderixel').exists() and config.is_file() and personal.is_file() and saved.is_file() and unmanaged.is_file())
    # Exercise the actual graphical wizard, using CyInstaller's documented capture autopilot.
    gui_target = sandbox/'home/.local/opt/Shaderixel'
    captures = root/'installer-captures'
    run(setup, '--capture-dir', captures, '--lang', 'fr')
    check('graphical installer completes and renders its wizard',
          (gui_target/'Shaderixel').is_file() and len(list(captures.glob('*.png'))) >= 4)
    run(cli, '--json', 'uninstall', '--app', APP, '--yes', '--clean', '--keep', 'config,data')
    check('clean uninstall retains explicitly kept config/data and external project',
          config.is_file() and personal.is_file() and saved.is_file())
    summary = {'root': str(root), 'checks': checks, 'os': Path('/etc/os-release').read_text(),
               'kernel': os.uname().release, 'application': version, 'signing': 'github; no key',
               'updateFromEarlierLinuxRelease': 'covered separately by test_cyinstaller_portable.py'}
    if args.output:
        args.output.write_text(json.dumps(summary, indent=2)+'\n')
    print(json.dumps(summary), flush=True)


if __name__ == '__main__':
    main()
