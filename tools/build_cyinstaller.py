"""Build a GitHub-mode CyInstaller release locally. No keys or remote workflow."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from cyui_notices import copy_cyui_notices
from fetch_cyinstaller import engine as verified_engine

ROOT = Path(__file__).resolve().parents[1]
CONTENT_DIRS = ('ai', 'assets', 'functions', 'IA', 'lang', 'layouts', 'licences', 'plugins',
                'scenes', 'SDK', 'shaders', 'smartmaterials', 'swatches', 'templates', 'Unreal', 'Exemples')
BINARIES = ('Shaderixel.exe', 'ShaderixelVk.exe', 'ShaderixelCli.exe', 'dxcompiler.dll', 'dxil.dll',
            'slang.dll', 'slang-compiler.dll', 'slang-glslang.dll', 'slang-rt.dll')
sys.path.insert(0, str(ROOT / '.CyDocBuild'))
from build_manual import copy_manual, validate_generated
from package_readme import copy_readme


def find_crt():
    vswhere = Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)')) / 'Microsoft Visual Studio/Installer/vswhere.exe'
    vs = subprocess.check_output([str(vswhere), '-latest', '-products', '*',
                                 '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
                                 '-property', 'installationPath'], text=True).strip()
    for directory in sorted((Path(vs) / 'VC/Redist/MSVC').glob('*/x64/Microsoft.VC143.CRT'), reverse=True):
        if (directory / 'msvcp140.dll').is_file():
            return directory
    raise RuntimeError('Visual Studio x64 CRT redistributables were not found; use --crt-dir.')


def stage_payload(package, build, stage, crt=None):
    """Stage actual application content; exclude runtime state and engine metadata."""
    package, build, stage = map(Path, (package, build, stage))
    if stage.exists():
        raise ValueError('Staging directory already exists: ' + str(stage))
    for relative in ('LICENSE', 'shaders', 'functions', 'lang/en.json'):
        if not (package / relative).exists():
            raise ValueError('Missing package content: ' + relative)
    for name in BINARIES:
        if not (build / name).is_file():
            raise ValueError('Missing built binary: ' + str(build / name))
    stage.mkdir(parents=True)
    for directory in CONTENT_DIRS:
        source = package / directory
        if source.is_dir():
            shutil.copytree(source, stage / directory,
                            ignore=shutil.ignore_patterns('__pycache__', '*.pdb', '*.ilk', '*.log', '_espace_*.ini', 'shadercache', '_cyinstall'))
    for name in BINARIES:
        shutil.copy2(build / name, stage / name)
    # Instrumented builds share one optional runtime across application and SDK.
    if (build / 'CyInsightLib.dll').is_file():
        shutil.copy2(build / 'CyInsightLib.dll', stage / 'CyInsightLib.dll')
    # Match the shared-model command line expected by the new executables, even
    # when the reusable content package predates the CyModelHub integration.
    (stage / 'ai').mkdir(exist_ok=True)
    shutil.copy2(ROOT / 'tools/ai/segment.py', stage / 'ai/segment.py')
    (stage / 'SDK/examples').mkdir(parents=True, exist_ok=True)
    for name in ('paint3d_batch.py', 'Paint3DBatch.md', 'verify_unreal.py', 'surface_tools.py', 'semantic_segments.py', 'audit_projects.py'):
        shutil.copy2(ROOT / 'sdk/examples' / name, stage / 'SDK/examples' / name)
    shutil.copytree(build / 'lang', stage / 'lang', dirs_exist_ok=True)
    for plugin in (stage / 'plugins').rglob('*.dll'):
        current = build / 'plugins' / plugin.relative_to(stage / 'plugins')
        if current.is_file():
            shutil.copy2(current, plugin)
    copy_readme(stage)
    copy_manual(stage)
    (stage / 'licences/cyinstaller').mkdir(parents=True, exist_ok=True)
    shutil.copy2(ROOT / '.cyinstaller/assets/CyInstaller-LICENSE', stage / 'licences/cyinstaller/LICENSE')
    for name in ('VERSION', 'VERSION.md', 'VERSION.fr.md', 'LICENSE', 'CHANGELOG.md'):
        shutil.copy2(ROOT / name, stage / name)
    shutil.copy2(ROOT / 'docs/ASSISTANT_MCP.fr.md', stage / 'Assistant-MCP.fr.md')
    shutil.copy2(ROOT / 'docs/PRESETS.md', stage / 'PRESETS.md')
    shutil.copytree(build / 'cymcp-licenses', stage / 'licences/cymcp', dirs_exist_ok=True)
    shutil.copytree(build / 'cymodelhub-licenses', stage / 'licences/cymodelhub', dirs_exist_ok=True)
    copy_cyui_notices(stage)
    for folder in ('docs/screenshots', 'docs/images'):
        shutil.copytree(ROOT / folder, stage / folder, dirs_exist_ok=True)
    crt = Path(crt) if crt else find_crt()
    for name in ('msvcp140.dll', 'vcruntime140.dll', 'vcruntime140_1.dll'):
        if not (crt / name).is_file():
            raise ValueError('Missing x64 CRT: ' + name)
    for dll in crt.glob('*.dll'):
        shutil.copy2(dll, stage / dll.name)
    (stage / 'licences/Microsoft-Visual-C++-Runtime.txt').write_text(
        'Microsoft Visual C++ Runtime (x64)\nCopyright Microsoft Corporation. All rights reserved.\n'
        'https://visualstudio.microsoft.com/license-terms/\n'
        'https://learn.microsoft.com/cpp/windows/redistributing-visual-cpp-files\n', encoding='utf-8')
    return stage


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--package', required=True, type=Path)
    parser.add_argument('--version', help='Must match VERSION; defaults to VERSION')
    parser.add_argument('--build-dir', type=Path, default=ROOT / 'build/Release')
    parser.add_argument('--engine-dir', type=Path, help='Must match the pinned published engine')
    parser.add_argument('--crt-dir', type=Path)
    parser.add_argument('--previous', type=Path, help='Previous compatible GitHub-mode CyInstaller update.json')
    parser.add_argument('--out', type=Path)
    parser.add_argument('--no-build', action='store_true', help='Use already compiled binaries after validation')
    args = parser.parse_args()
    version = (ROOT / 'VERSION').read_text(encoding='ascii').strip()
    if args.version and args.version != version:
        parser.error('Release version must match VERSION.')
    engine = verified_engine('win-x64',args.engine_dir)
    for name in ('cyinstall.exe', 'cyinstall-ui.exe'):
        if not (engine / name).is_file():
            parser.error('Missing trusted local engine: ' + str(engine / name))
    policy = json.loads((ROOT/'.cyinstaller/cyinstaller.json').read_text(encoding='utf-8'))['signing']
    if policy != {'mode':'github'}:
        parser.error('This distribution requires explicit signing.mode=github and no signing key.')
    out = (args.out or ROOT / 'dist/cyinstaller' / ('v' + version)).resolve()
    if out.exists():
        parser.error('Release output already exists; preserve it and choose a fresh --out.')
    if not args.no_build:
        subprocess.run(['cmd', '/c', str(ROOT / 'build.bat'), 'Release'], cwd=ROOT, check=True)
        if args.build_dir.resolve() != (ROOT / 'build/Release').resolve():
            parser.error('For another build directory, build it explicitly and use --no-build.')
    build = args.build_dir.resolve()
    metadata = json.loads(subprocess.check_output([str(build / 'ShaderixelCli.exe'), 'version'], encoding='utf-8'))
    if metadata['version'] != version:
        parser.error('Built application version does not match VERSION.')
    validate_generated()
    manifest = ROOT / '.cyinstaller/cyinstaller.json'
    subprocess.run([str(engine / 'cyinstall.exe'), 'manifest', 'validate', str(manifest)], check=True)
    # Assets are source files, not a fabricated installed _cyinstall folder.
    stage = stage_payload(args.package.resolve(), build, out.parent / (out.name + '-payload'), args.crt_dir)
    command = [str(engine / 'cyinstall.exe'), '--json', 'release', '--manifest', str(manifest),
               '--changelog', str(ROOT / 'CHANGELOG.md'), '--app-dir', str(stage), '--version', version,
               '--out', str(out), '--notes-file', str(out.parent / (out.name + '-notes.txt'))]
    if args.previous:
        command += ['--previous', str(args.previous.resolve())]
    release_env={k:v for k,v in os.environ.items() if k not in ('CYINSTALLER_SIGNING_KEY','CYINSTALLER_ROTATE_FROM_KEY')}
    subprocess.run(command, check=True, env=release_env)
    sums = out / 'SHA256SUMS.txt'
    for line in sums.read_text(encoding='utf-8').splitlines():
        checksum, name = line.split('  ', 1)
        asset = out / name
        if asset.parent != out or hashlib.sha256(asset.read_bytes()).hexdigest() != checksum:
            raise RuntimeError('Release checksum mismatch: ' + name)
    (out / 'build-provenance.json').write_text(json.dumps({
        'application': metadata,
        'cyinstallerVersion': subprocess.check_output([str(engine / 'cyinstall.exe'), '--version'], text=True).strip(),
        'engineSha256': {name: hashlib.sha256((engine / name).read_bytes()).hexdigest()
                         for name in ('cyinstall.exe', 'cyinstall-ui.exe')},
        'manifestSha256': hashlib.sha256(manifest.read_bytes()).hexdigest(),
    }, indent=2) + '\n', encoding='utf-8')
    print('GitHub-mode local release: ' + str(out), flush=True)


if __name__ == '__main__':
    main()
