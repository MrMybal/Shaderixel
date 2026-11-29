"""Exercise supported uninstall/reinstall from an old suffixed folder, in a sandbox."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess

APP = 'mrmybal.shaderixel'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('original-release', 'release', 'work-dir'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    root = args.work_dir.resolve()
    assert not root.exists(), 'Choose a fresh isolated test directory'
    root.mkdir(parents=True)
    home = root / 'home';home.mkdir()
    box = root / 'sandbox'
    env = dict(os.environ, HOME=str(home), CYI_SANDBOX=str(box),
               CYI_RELEASES_DIR=str(root/'releases'), XDG_CONFIG_HOME=str(home/'.config'),
               XDG_DATA_HOME=str(home/'.local/share'), XDG_CACHE_HOME=str(home/'.cache'),
               XDG_STATE_HOME=str(home/'.local/state'))
    env.pop('SHADERIXEL_MCP_STATE_DIR', None)
    suffix = '.exe' if os.name == 'nt' else ''
    platform = 'win-x64' if os.name == 'nt' else 'linux-x64'
    version = json.loads((args.release/'update.json').read_text())['version']
    assert json.loads((args.original_release/'update.json').read_text())['version'] == version
    local = root/'releases/MrMybal/Shaderixel'/('v'+version);local.mkdir(parents=True)
    for name in ('update.json', 'cyinstaller.json'):
        shutil.copy2(args.release/name, local/name)
    checks = []
    def check(label, condition=True):
        assert condition, label
        checks.append(label);print('PASS: '+label, flush=True)
        (root/'results.json').write_text(json.dumps(checks, indent=2)+'\n')
    def run(exe, *arguments):
        result = subprocess.run([str(exe), *map(str, arguments)], cwd=home, env=env,
                                capture_output=True, text=True, encoding='utf-8', timeout=900)
        assert result.returncode == 0, (result.returncode, result.stdout[-5000:], result.stderr[-2000:])
    def setup(release):
        return release/f'Shaderixel-{version}-{platform}-setup{suffix if os.name == "nt" else ".run"}'
    run(setup(args.original_release.resolve()), '--silent')
    bindings = list(box.rglob('app-install.json'));assert len(bindings) == 1
    binding = bindings[0];before = binding.read_bytes();old = json.loads(before)
    original = Path(old['install_dir'])
    assert original.name == 'Shaderixel Alpha CyInstaller'
    new = original.parent/'Shaderixel'
    config = Path(old['paths']['config']);config.mkdir(parents=True, exist_ok=True)
    settings = config/'shaderixel_settings.json';settings.write_bytes(b'{"updates":{"checkAtStartup":false}}')
    data = Path(old['paths']['data']);(data/'Templates').mkdir(parents=True, exist_ok=True)
    library = data/'Templates/personal.sxl';library.write_bytes(b'personal library')
    project = root/'personal-project.sxl';project.write_bytes(b'personal project')
    backup = root/'external-backup';backup.mkdir()
    shutil.copy2(settings, backup/settings.name);shutil.copy2(library, backup/library.name)
    engine = original/'_cyinstall'/('cyinstall'+suffix)
    run(engine, '--json', 'update', '--version', version)
    check('same-version update leaves existing suffixed installation and its binding untouched',
          binding.read_bytes() == before and original.is_dir() and not new.exists())
    run(engine, '--json', 'uninstall', '--yes')
    check('supported old uninstaller preserves settings, library, external project and backup',
          settings.read_bytes() == (backup/settings.name).read_bytes() and library.is_file() and project.is_file())
    assert not new.exists()
    run(setup(args.release.resolve()), '--silent')
    updated = json.loads((new/'_cyinstall/app-install.json').read_text())
    manifest = json.loads((new/'_cyinstall/cyinstaller.json').read_text())
    check('corrected setup chooses canonical name under the original parent with the same identity and trust',
          updated['app_id'] == APP and updated['version'] == version and
          manifest['app']['name'] == 'Shaderixel' and manifest['signing'] == {'mode':'github'})
    check('reinstallation keeps original data locations and personal contents',
          updated['paths'] == old['paths'] and settings.read_bytes() == (backup/settings.name).read_bytes()
          and library.read_bytes() == b'personal library' and project.read_bytes() == b'personal project')
    engine = new/'_cyinstall'/('cyinstall'+suffix)
    run(engine, '--json', 'verify')
    run(engine, '--json', 'uninstall', '--yes')
    check('new installation verifies and uninstalls without removing personal data', settings.is_file() and library.is_file())


if __name__ == '__main__':
    main()
