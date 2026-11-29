"""Test the native model picker and subject-path boundary through Shaderixel's own UI API.

The real Hub owns an isolated fictitious catalogue. rembg/ORT are doubles: this
tests path transport and applying a returned mask, not neural inference.
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import shlex
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools/mcp'))
from test_shaderixel_mcp import SUFFIX, make_png, phase_fixture, provider, wait_for


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('--service', required=True, type=Path)
    parser.add_argument('--catalogue-profile', required=True, type=Path)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    build, service = args.build.resolve(), args.service.resolve()
    root = Path(tempfile.mkdtemp(prefix='modelhub-ui-', dir=build))
    if os.name != 'nt':
        launcher = root/'isolated-modelhub-service'
        launcher.write_text('#!/bin/sh\nexec '+shlex.quote(str(service))+' --port 0 "$@"\n')
        launcher.chmod(0o700)
        service = launcher
    fixture = root/'input.png'
    make_png(fixture, 128)
    results = []
    startup = None
    if os.name == 'nt':
        startup = subprocess.STARTUPINFO()
        startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        startup.wShowWindow = 7
    cases = [('ready', 'vulkan'), ('absent', 'vulkan'), ('unavailable', 'vulkan')]
    if os.name == 'nt':
        cases = [('ready', 'd3d12'), ('ready-vulkan', 'vulkan'), ('absent', 'd3d12'), ('unavailable', 'd3d12')]
    for case, backend in cases:
        work = root/case
        work.mkdir()
        hub_profile = args.catalogue_profile.resolve() if case.startswith('ready') else work/'hub'
        (hub_profile/'home').mkdir(parents=True, exist_ok=True)
        executable = service if case != 'unavailable' else work/'missing/CyModelHubService.exe'
        with provider() as mock:
            profile, state, _, env, argv = phase_fixture(build, work, fixture, mock, backend, access_profile='free')
            config = profile if os.name == 'nt' else profile/'config/Shaderixel'
            settings_path = config/'shaderixel_settings.json'
            settings = json.loads(settings_path.read_text())
            settings['ai']['modelHubService'] = str(executable)
            settings['ai']['python'] = sys.executable
            settings_path.write_text(json.dumps(settings), encoding='utf-8')
            shutil.copytree(ROOT/'tools/ai', profile/'ai')
            fake = work/'fake-python'
            (fake/'rembg').mkdir(parents=True)
            (fake/'onnxruntime.py').write_text('''import json, os
class SessionOptions: pass
def InferenceSession(path, **kwargs):
    with open(os.environ['SHADERIXEL_SHARED_PATH_REPORT'], 'w', encoding='utf-8') as out:
        json.dump({'path': path}, out)
    return object()
''', encoding='utf-8')
            (fake/'rembg/__init__.py').write_text('''from PIL import Image, ImageDraw
def remove(image, **kwargs):
    mask = Image.new('L', image.size)
    ImageDraw.Draw(mask).ellipse((16, 16, image.width-16, image.height-16), fill=255)
    return mask
''', encoding='utf-8')
            (fake/'rembg/sessions.py').write_text('''import onnxruntime as ort
class ISNet:
    @classmethod
    def name(cls): return 'isnet-general-use'
    def __init__(self, name, options):
        self.inner_session = ort.InferenceSession(self.download_models(), sess_options=options)
    @classmethod
    def download_models(cls): raise AssertionError('Unexpected private model download')
sessions_class = [ISNet]
''', encoding='utf-8')
            report = work/'shared-path.json'
            env.update(CYMODELHUB_DATA=str(hub_profile/'data'), CYMODELHUB_SERVICE=str(executable),
                       HF_HUB_CACHE=str(hub_profile/'hf'), OLLAMA_MODELS=str(hub_profile/'ollama'),
                       USERPROFILE=str(hub_profile/'home'), HOME=str(hub_profile/'home'), HF_TOKEN='',
                       PYTHONPATH=str(fake), SHADERIXEL_SHARED_PATH_REPORT=str(report))
            argv += ['--focus', 'Assistant IA']
            with (profile/'process.log').open('wb') as output:
                process = subprocess.Popen(argv, cwd=profile, env=env, startupinfo=startup, stdout=output, stderr=subprocess.STDOUT)
                try:
                    wait_for(lambda: (state/f'instance-{process.pid}.json').is_file())

                    def invoke(name, arguments=None, optional=False):
                        result = subprocess.run([str(build/('ShaderixelCli'+SUFFIX)), 'invoke', 'shaderixel.'+name, '-'],
                            input=json.dumps(arguments or {}), env=env, capture_output=True,
                            text=True, encoding='utf-8', timeout=45)
                        if result.returncode:
                            if optional and json.loads(result.stderr)['error']['code'] in ('Busy', 'StaleControl', 'UnknownControl'):
                                return None
                            raise AssertionError(result.stderr)
                        return json.loads(result.stdout)

                    def click(label):
                        snapshot = invoke('ui_state', {'query': label, 'limit': 200})
                        if snapshot['indexing']:
                            return None
                        control = next((c for c in snapshot['controls'] if c['label'] == label and not c['disabled']), None)
                        if control is None:
                            return None
                        return invoke('ui_input', {'actions': [{'action': 'click', 'id': control['id'], 'frame': snapshot['frame']}]}, True)

                    wait_for(lambda: click('Actualiser le catalogue'))
                    # A second UI request is handled while catalogue I/O runs on its worker.
                    assert invoke('ui_state')['width'] > 0
                    if case.startswith('ready'):
                        wait_for(lambda: click('Shaderixel fictitious subject (onnx)'))
                        wait_for(lambda: click('Utiliser pour la sélection du sujet'))
                        wait_for(lambda: json.loads(settings_path.read_text())['ai'].get('subjectModelId'))
                    elif case == 'unavailable':
                        wait_for(lambda: click('Fermer'))
                    wait_for(lambda: invoke('ui_activate', {'kind': 'menu', 'label': 'Sujet', 'path': ['Sélection']}, True))
                    if case.startswith('ready'):
                        wait_for(report.is_file)
                        expected = hub_profile/'shared modèle/isnet-general-use.onnx'
                        assert Path(json.loads(report.read_text(encoding='utf-8'))['path']).resolve() == expected.resolve()
                        wait_for(lambda: invoke('document_info')['hasSelection'])
                    else:
                        def message():
                            log = profile/'shaderixel.log' if os.name == 'nt' else profile/'logs/Shaderixel/logs/shaderixel.log'
                            text = log.read_text(encoding='utf-8', errors='replace') if log.exists() else ''
                            return ('Modèle absent du catalogue' in text if case == 'absent' else 'CyModelHub indisponible' in text)
                        wait_for(message)
                        assert not report.exists()
                    if case == 'unavailable':
                        wait_for(lambda: any(c['label'] == 'Ouvrir le setup officiel'
                                             for c in invoke('ui_state', {'query': 'setup officiel'})['controls']))
                    shot = invoke('ui_capture')
                    subprocess.run([str(build/('ShaderixelCli'+SUFFIX)), 'download', shot['reference']['uri'], str(work/'capture.png')],
                                   env=env, check=True, capture_output=True, timeout=45)
                    if case == 'unavailable':
                        wait_for(lambda: click('Fermer'))
                    # Graceful application close, including the ordinary unsaved-document prompt.
                    try:
                        try:
                            invoke('ui_activate', {'kind': 'menu', 'label': 'Quitter', 'path': ['Fichier']}, True)
                        except AssertionError:
                            pass  # The HTTP bridge may close before its quit reply is delivered.
                        deadline = time.monotonic()+10
                        while process.poll() is None and time.monotonic() < deadline:
                            try:
                                click('Ne pas enregistrer')
                            except AssertionError:
                                if process.poll() is None:
                                    time.sleep(.1)
                            time.sleep(.1)
                        process.wait(timeout=10)
                    except (subprocess.TimeoutExpired, AssertionError):
                        raise AssertionError('Shaderixel did not close gracefully')
                    assert process.returncode == 0, process.returncode
                    if case != 'unavailable':
                        alive = subprocess.run([str(build/('ShaderixelModelHubTests'+SUFFIX)), 'alive', str(service), str(hub_profile)],
                                               env=env, capture_output=True, timeout=30)
                        assert alive.returncode == 0, alive.stderr
                    results.append({'case': case, 'backend': backend, 'exit': 0})
                    print(json.dumps(results[-1]), flush=True)
                finally:
                    if process.poll() is None:
                        process.kill()
                        process.wait(timeout=30)
                    if case != 'unavailable':
                        subprocess.run([str(build/('ShaderixelModelHubTests'+SUFFIX)), 'stop', str(service), str(hub_profile)],
                                       env=env, capture_output=True, timeout=30)
    summary = {'root': str(root), 'results': results, 'inference': 'simulated; real Hub and native application'}
    if args.output:
        args.output.write_text(json.dumps(summary, indent=2)+'\n', encoding='utf-8')
    print(json.dumps(summary), flush=True)


if __name__ == '__main__':
    main()
