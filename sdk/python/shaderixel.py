"""Shaderixel without its window: every operation of the editor, from a Python script (Windows, standard library only).

    from shaderixel import Shaderixel

    with Shaderixel() as sx:
        wall = sx.surface.generate(recipe="facade_brick", folder="D:/Out", size=200, width=2048)
        print(wall["files"], wall["stats"]["roughness"]["mean"])

A private and hidden Shaderixel is started with a temporary profile: the editor of the user, its documents and its
settings are left alone. sx.call("paint3d.new", mesh="plane") and sx.paint3d.new(mesh="plane") are the same call.
sx.operations() lists the operations, sx.describe("surface.generate") gives the parameters of one of them.
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
import urllib.error
import urllib.request

__all__ = ['Shaderixel', 'ShaderixelError', 'find_application']


class ShaderixelError(RuntimeError):
    """code is stable (InvalidParameters, ConfirmationRequired, NotReady...), message explains."""

    def __init__(self, op, code, message):
        super().__init__(f'{op}: {code}: {message}')
        self.op, self.code, self.message = op, code, message


def find_application(folder=None):
    """Folder of Shaderixel.exe: the one given, SHADERIXEL_HOME, the package around this file, then the installed one."""
    here = Path(__file__).resolve()
    candidates = [folder, os.environ.get('SHADERIXEL_HOME'), *here.parents[1:4], here.parents[2]/'build'/'Release']
    local = Path(os.environ.get('LOCALAPPDATA', ''))
    try:
        receipt = json.loads((local/'CyInstaller'/'apps'/'mrmybal.shaderixel'/'receipt.json').read_text('utf-8-sig'))
        candidates.append(receipt['install_dir'])
    except (OSError, ValueError, KeyError, TypeError):
        pass  # not installed with the installer
    candidates.append(local/'Programs'/'Shaderixel')
    for candidate in candidates:
        if candidate and (Path(candidate)/'Shaderixel.exe').is_file():
            return Path(candidate)
        if folder and candidate == folder:
            break  # an explicit folder is never replaced by another version
    raise FileNotFoundError('Shaderixel.exe not found: give its folder, or set SHADERIXEL_HOME')


class _Group:
    def __init__(self, owner, name):
        self._owner, self._name = owner, name

    def __getattr__(self, name):
        if name.startswith('_'):
            raise AttributeError(name)
        op = f'{self._name}.{name}'
        return lambda **args: self._owner.call(op, **args)


class Shaderixel:
    """A private worker. timeout: seconds allowed for the start and for each call."""

    def __init__(self, folder=None, *, vulkan=False, timeout=900):
        self.timeout = timeout
        self.folder = find_application(folder)
        self.profile = Path(tempfile.mkdtemp(prefix='shaderixel-'))
        self.process = None
        try:
            (self.profile/'batch-worker.json').write_text('{}', encoding='utf-8')
            (self.profile/'config').mkdir()
            (self.profile/'config'/'shaderixel_settings.json').write_text(
                json.dumps({'updates': {'checkAtStartup': False}, 'ai': {'mcpProfile': 'free'}}), encoding='utf-8')
            env = dict(os.environ, SHADERIXEL_BATCH_PROFILE=str(self.profile), SHADERIXEL_LINK_DISABLE='1',
                       SHADERIXEL_MCP_STATE_DIR=str(self.profile/'state'))
            executable = self.folder/('ShaderixelVk.exe' if vulkan else 'Shaderixel.exe')
            self.process = subprocess.Popen([str(executable), '--mcp'], cwd=self.profile, env=env)
            self._connect()
        except BaseException:
            self.close()
            raise

    def _connect(self):
        descriptor = self.profile/'state'/f'instance-{self.process.pid}.json'
        deadline = time.monotonic() + min(self.timeout, 180)
        while True:
            if self.process.poll() is not None:
                raise ShaderixelError('start', 'Stopped', f'Shaderixel stopped at startup (code {self.process.returncode})')
            if time.monotonic() > deadline:
                raise ShaderixelError('start', 'Timeout', 'Shaderixel did not start')
            try:
                data = json.loads(descriptor.read_text(encoding='utf-8'))
                break
            except (OSError, ValueError):
                time.sleep(.05)
        if not data['url'].startswith('http://127.0.0.1:'):
            raise ShaderixelError('start', 'InvalidInstance', 'Unexpected address')
        self._url, self._token = data['url'] + '/v1', data.get('token', '')
        self._http = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        if not self.call('api.status').get('batchWorker'):
            raise ShaderixelError('start', 'NotIsolated', 'This version of Shaderixel does not confirm its isolation')

    def _send(self, op, message):
        headers = {'Content-Type': 'application/json'}
        if self._token:
            headers['Authorization'] = 'Bearer ' + self._token
        body = json.dumps(message, default=str).encode('utf-8')
        try:
            with self._http.open(urllib.request.Request(self._url, body, headers), timeout=self.timeout) as reply:
                return json.loads(reply.read().decode('utf-8'))
        except urllib.error.HTTPError as error:
            text = error.read().decode('utf-8', 'replace')
            try:
                detail = json.loads(text)['error']
            except (ValueError, KeyError, TypeError):
                detail = {}
            raise ShaderixelError(op, detail.get('code', 'NetworkError'), detail.get('message', text[:800])) from None
        except (urllib.error.URLError, OSError) as error:
            state = 'Shaderixel stopped' if self.process.poll() is not None else str(error)
            raise ShaderixelError(op, 'NetworkError', state) from None

    def call(self, op, /, **args):
        """Runs an operation and returns its result. Raises ShaderixelError when it is refused or fails."""
        deadline = time.monotonic() + self.timeout
        while True:
            try:
                return self._send(op, {'method': 'invoke', 'name': op, 'arguments': args})
            except ShaderixelError as error:
                # Reads whose pixels are not there yet. A write is never sent twice.
                if error.code != 'NotReady' or op not in ('api.status', 'paint3d.preview', 'paint3d.preview_parts') or time.monotonic() > deadline:
                    raise
            time.sleep(.2)

    def __getattr__(self, name):
        if name.startswith('_'):
            raise AttributeError(name)
        return _Group(self, name)

    def operations(self):
        """[{name, description, inputSchema...}] of every operation."""
        return self._send('describe', {'method': 'describe'})['operations']

    def describe(self, op):
        return self._send(op, {'method': 'describe', 'name': op})

    def close(self):
        """Stops this worker, and only it, then removes its temporary profile."""
        if self.process and self.process.poll() is None:
            self.process.terminate()
            self.process.wait(timeout=20)
        shutil.rmtree(self.profile, ignore_errors=True)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()
