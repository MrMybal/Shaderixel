"""Stage the native Linux application and build a local CyInstaller release.

Run on Linux after building Shaderixel. Uses a verified published CyInstaller
engine in explicit GitHub mode. Nothing is uploaded or published.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / '.CyDocBuild'))
from build_manual import copy_manual, validate_generated
from cyui_notices import copy_cyui_notices
from package_readme import copy_readme
from fetch_cyinstaller import engine as verified_engine


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def stage_payload(build, destination, slang):
    if sys.platform != 'linux':
        raise ValueError('Build the Linux payload on Linux.')
    if not shutil.which('patchelf'):
        raise ValueError('Install patchelf to make bundled library paths portable.')
    if destination.exists():
        raise ValueError('Choose a fresh payload directory: ' + str(destination))
    validate_generated()
    destination.mkdir(parents=True)
    subprocess.run(['cmake', '--install', str(build), '--prefix', str(destination)], check=True)
    for name in ('Shaderixel', 'ShaderixelCli'):
        if not (destination / name).is_file():
            raise ValueError('Missing native application: ' + name)
    lib = destination / 'lib'
    lib.mkdir()
    # Preserve the matching compiler, SPIR-V/GLSL helper and runtime. LLVM/CUDA
    # components are not used by the Vulkan engine.
    for source in (slang / 'lib').glob('libslang*.so*'):
        if 'llvm' not in source.name and not source.name.endswith('.debug'):
            shutil.copyfile(source, lib / source.name)
    # Bundle the editor's ordinary shared libraries, retaining the system's
    # glibc, C++ runtime, display server and GPU driver.
    queue = [destination / 'Shaderixel', destination / 'ShaderixelCli', *lib.iterdir()]
    visited = set()
    while queue:
        binary = queue.pop()
        if binary in visited:
            continue
        visited.add(binary)
        result = subprocess.run(['ldd', str(binary)], capture_output=True, text=True)
        if result.returncode:
            raise ValueError('Cannot inspect native dependencies: ' + str(binary))
        for line in result.stdout.splitlines():
            if 'not found' in line:
                raise ValueError('Missing runtime dependency: ' + line.strip())
            match = re.match(r'\s*(\S+) => (/\S+)', line)
            if not match:
                continue
            name, source = match.groups()
            if name.startswith(('libc.so', 'libm.so', 'libpthread.so', 'libdl.so', 'librt.so',
                                'libstdc++.so', 'libgcc_s.so', 'ld-linux',
                                'libX', 'libxcb', 'libwayland-', 'libxkbcommon', 'libdecor-',
                                'libdrm', 'libgbm', 'libGL', 'libEGL', 'libvulkan', 'libLLVM',
                                'libxshmfence', 'libglapi', 'libudev', 'libsystemd', 'libdbus-1')):
                continue
            target = lib / name
            if not target.exists():
                shutil.copyfile(source, target)
                queue.append(target)
    # Distribution libraries may contain an absolute RUNPATH (e.g. PulseAudio).
    # Every bundled library must resolve its peers beside itself on another OS.
    for binary in lib.iterdir():
        subprocess.run(['patchelf', '--set-rpath', '$ORIGIN', str(binary)], check=True)
    for binary in (destination/'Shaderixel', destination/'ShaderixelCli', *lib.iterdir()):
        result = subprocess.run(['ldd', str(binary)], capture_output=True, text=True, check=True)
        if 'not found' in result.stdout:
            raise ValueError('Staged dependency cannot resolve its runtime: '+str(binary)+'\n'+result.stdout)
    for name in ('functions', 'templates', 'scenes', 'smartmaterials', 'swatches', 'layouts', 'IA'):
        source = ROOT / 'library' / name
        if source.is_dir():
            shutil.copytree(source, destination / name)
    for source, name in ((ROOT / 'shaders', 'shaders'), (ROOT / 'assets', 'assets'),
                         (ROOT / 'sdk', 'SDK'), (ROOT / 'examples', 'Exemples/2D'),
                         (ROOT / 'unreal/ShaderixelLink', 'Unreal/ShaderixelLink'),
                         (build / 'lang', 'lang'), (build / 'plugins', 'plugins')):
        shutil.copytree(source, destination / name,
                        ignore=shutil.ignore_patterns('__pycache__', '*.dll', '*.exe', '*.pdb', '*.log'))
    (destination / 'ai').mkdir()
    shutil.copyfile(ROOT / 'tools/ai/segment.py', destination / 'ai/segment.py')
    for name in ('LICENSE', 'VERSION', 'CHANGELOG.md'):
        shutil.copyfile(ROOT / name, destination / name)
    shutil.copyfile(ROOT / 'assets/logo.png', destination / 'logo.png')
    copy_readme(destination)
    for source, name in (('docs/ASSISTANT_MCP.fr.md', 'Assistant-MCP.fr.md'),
                         ('docs/CYMODELHUB.fr.md', 'CyModelHub.fr.md')):
        shutil.copyfile(ROOT/source, destination/name)
    licenses = destination / 'licences'
    licenses.mkdir(exist_ok=True)
    (licenses/'cyinstaller').mkdir()
    shutil.copyfile(ROOT/'.cyinstaller/assets/CyInstaller-LICENSE',licenses/'cyinstaller/LICENSE')
    for name in ('cymcp', 'cymodelhub'):
        shutil.copytree(build / (name + '-licenses'), licenses / name)
    copy_cyui_notices(destination)
    for directory, filenames in {
        'bcdec': ('LICENSE', 'REVISION'), 'LibRaw': ('LICENSE.LGPL', 'LICENSE.CDDL', 'COPYRIGHT'),
        'imgui': ('LICENSE.txt',), 'stb': ('LICENSE',), 'xatlas': ('LICENSE',),
        'ufbx': ('LICENSE',), 'volk': ('LICENSE.md',), 'vulkan-headers': ('LICENSE.md',),
    }.items():
        for filename in filenames:
            source = ROOT / 'external' / directory / filename
            if source.is_file():
                target = licenses / directory / filename
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(source, target)
    for source in slang.glob('**/LICENSE*'):
        if source.is_file():
            target = licenses / 'slang' / source.relative_to(slang)
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, target)
    # Keep distribution copyright/notice files for bundled system libraries.
    notices = licenses / 'system'
    notices.mkdir()
    packages = set()
    for binary in lib.iterdir():
        result = subprocess.run(['dpkg-query', '-S', binary.name], capture_output=True, text=True)
        for line in result.stdout.splitlines():
            if ': /' in line:
                packages.add(line.split(': /', 1)[0])
    for package in packages:
        name = package.split(':', 1)[0]
        source = Path('/usr/share/doc') / name / 'copyright'
        if source.is_file():
            shutil.copyfile(source, notices / (name + '.copyright'))
    copy_manual(destination)
    metadata = json.loads(subprocess.check_output([str(destination / 'ShaderixelCli'), 'version']))
    return metadata


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', type=Path, required=True)
    parser.add_argument('--slang-dir', type=Path, required=True)
    parser.add_argument('--engine-dir', type=Path, help='Must match the pinned published engine')
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--manifest', type=Path, default=ROOT / '.cyinstaller/cyinstaller.linux.json')
    args = parser.parse_args()
    args.engine_dir=verified_engine('linux-x64',args.engine_dir)
    if json.loads(args.manifest.read_text(encoding='utf-8'))['signing'] != {'mode':'github'}:
        parser.error('This distribution requires explicit signing.mode=github and no signing key.')
    compiled=json.loads(subprocess.check_output([str(args.build_dir.resolve()/'ShaderixelCli'),'version']))
    if compiled['version'] != (ROOT/'VERSION').read_text(encoding='ascii').strip():
        parser.error('Built application version does not match VERSION.')
    output = args.out.resolve()
    if output.exists():
        parser.error('Choose a fresh output directory.')
    metadata = stage_payload(args.build_dir.resolve(), output.with_name(output.name + '-payload'), args.slang_dir.resolve())
    cli = args.engine_dir.resolve() / 'cyinstall'
    subprocess.run([str(cli), 'manifest', 'validate', str(args.manifest)], check=True)
    subprocess.run([str(cli), '--json', 'release', '--manifest', str(args.manifest),
                    '--changelog', str(ROOT / 'CHANGELOG.md'), '--app-dir', str(output.with_name(output.name + '-payload')),
                    '--version', metadata['version'], '--out', str(output), '--no-websetup'], check=True,
                   env={k:v for k,v in os.environ.items() if k not in ('CYINSTALLER_SIGNING_KEY','CYINSTALLER_ROTATE_FROM_KEY')})
    for line in (output / 'SHA256SUMS.txt').read_text().splitlines():
        expected, name = line.split('  ', 1)
        if Path(name).name != name or digest(output / name) != expected:
            raise ValueError('Release checksum mismatch: ' + name)
    (output / 'build-provenance.json').write_text(json.dumps({
        'application': metadata, 'manifestSha256': digest(args.manifest),
        'engineSha256': {name: digest(args.engine_dir / name) for name in ('cyinstall', 'cyinstall-ui')},
        'engineVersion': subprocess.check_output([str(cli), '--version'], text=True).strip(),
    }, indent=2) + '\n')
    print('Local Linux release:', output)


if __name__ == '__main__':
    main()
