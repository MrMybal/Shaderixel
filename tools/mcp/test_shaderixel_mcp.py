"""Local end-to-end test against a real Shaderixel executable and a mock chat provider."""

import argparse
import contextlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import random
import shutil
import struct
import subprocess
import tempfile
import threading
import time
import urllib.error
import urllib.request
import zlib

ROOT = Path(__file__).resolve().parents[2]
SUFFIX = '.exe' if os.name == 'nt' else ''
MODEL = 'shaderixel-test-model'
LAYER = 'CyMCP integration layer'


def wait_for(predicate, timeout=45):
    until = time.monotonic() + timeout
    while time.monotonic() < until:
        value = predicate()
        if value:
            return value
        time.sleep(0.12)
    raise RuntimeError('Timed out waiting for Shaderixel')


def make_png(path, side):
    rng = random.Random(414)
    pixels = b''.join(b'\0' + rng.randbytes(side * 4) for _ in range(side))

    def chunk(kind, payload):
        return (struct.pack('>I', len(payload)) + kind + payload
                + struct.pack('>I', zlib.crc32(kind + payload)))

    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', side, side, 8, 6, 0, 0, 0))
                     + chunk(b'IDAT', zlib.compress(pixels, 1)) + chunk(b'IEND', b''))


class Provider(BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def do_GET(self):
        if self.path != '/v1/models':
            self.send_error(404)
            return
        data = json.dumps({'object': 'list', 'data': [{'id': MODEL, 'object': 'model'}]}).encode()
        self.send_response(200)
        self.send_header('Content-Type', 'application/json')
        self.send_header('Content-Length', str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_POST(self):
        if self.path != '/v1/chat/completions':
            self.send_error(404)
            return
        request = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
        messages = request['messages']
        self.send_response(200)
        self.send_header('Content-Type', 'text/event-stream')
        self.end_headers()

        def delta(data, reason=None):
            envelope = {'id': 'fixture', 'object': 'chat.completion.chunk', 'model': MODEL,
                        'choices': [{'index': 0, 'delta': data, 'finish_reason': reason}]}
            self.wfile.write(('data: ' + json.dumps(envelope) + '\n\n').encode())
            self.wfile.flush()

        try:
            if 'fixture-cancel-turn' in str(messages[-1].get('content', '')):
                delta({'role': 'assistant', 'content': 'Interrompre'})
                time.sleep(3)
                delta({'content': ' suite'})
            elif messages[-1]['role'] == 'tool':
                self.server.tool_answer = messages[-1]['content']
                delta({'role': 'assistant', 'content': 'Contrôle'})
                time.sleep(0.75)
                delta({'content': ' réussi'})
            else:
                tools = {entry['function']['name'] for entry in request.get('tools', [])}
                if 'cy_tools_call' not in tools:
                    raise AssertionError(f'Compact tools not present: {tools}')
                args = json.dumps({'name': 'shaderixel.layer_add', 'arguments': {'kind': 'pixel', 'name': LAYER}})
                delta({'role': 'assistant', 'tool_calls': [
                    {'index': 0, 'id': 'call_shaderixel_layer', 'type': 'function',
                     'function': {'name': 'cy_tools_call', 'arguments': args}}
                ]})
                delta({}, 'tool_calls')
                self.wfile.write(b'data: [DONE]\n\n')
                return
            delta({}, 'stop')
            self.wfile.write(b'data: [DONE]\n\n')
        except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
            return


@contextlib.contextmanager
def provider():
    server = ThreadingHTTPServer(('127.0.0.1', 0), Provider)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        yield server
    finally:
        server.shutdown()
        server.server_close()
        thread.join()


class Mcp:
    timeout = 35

    def __init__(self, connection):
        self.url = connection['url'] + '/mcp'
        self.headers = {'Accept': 'application/json, text/event-stream', 'Content-Type': 'application/json'}
        if 'token' in connection:
            self.headers['Authorization'] = 'Bearer ' + connection['token']
        self.sequence = 0
        reply, headers = self.call('initialize', {'protocolVersion': '2025-06-18',
                                                 'capabilities': {},
                                                 'clientInfo': {'name': 'shaderixel-test', 'version': '1'}})
        self.headers['Mcp-Session-Id'] = headers['Mcp-Session-Id']
        self.headers['MCP-Protocol-Version'] = reply['result']['protocolVersion']
        self.call('notifications/initialized', {}, notification=True)
        catalogue = self.call('tools/list')[0]['result']['tools']
        self.gateway = 'cy_tools_call' in {tool['name'] for tool in catalogue}

    def call(self, method, params=None, notification=False):
        self.sequence += 1
        payload = {'jsonrpc': '2.0', 'method': method, 'params': params or {}}
        if not notification:
            payload['id'] = self.sequence
        req = urllib.request.Request(self.url, data=json.dumps(payload).encode(), headers=self.headers)
        with urllib.request.urlopen(req, timeout=self.timeout) as response:
            body = response.read()
            return (json.loads(body) if body else None), response.headers

    def tool(self, tool_name, **arguments):
        operation = tool_name
        if self.gateway and not operation.startswith('cy_'):
            operation, arguments = 'cy_tools_call', {'name': operation, 'arguments': arguments}
        value = self.call('tools/call', {'name': operation, 'arguments': arguments})[0]
        return value['result']


def phase_fixture(build, test_root, fixture, mock, backend, *, access_profile=None, chat=False, code_mode=False, defaults=False):
    profile = test_root / (access_profile or 'legacy-free')
    profile.mkdir()
    source_name = ('ShaderixelVk.exe' if backend == 'vulkan' else 'Shaderixel.exe') if os.name == 'nt' else 'Shaderixel'
    # The executable keeps its actual filename, settings and resources in this isolated copy.
    for filename in build.glob('*.dll'):
        shutil.copy2(filename, profile / filename.name)
    if os.name != 'nt':
        shutil.copytree(build / 'lib', profile / 'lib')
    exe = profile / source_name
    shutil.copy2(build / source_name, exe)
    (profile / 'Documentation').mkdir()
    for name in ('AssistantGuide.md', 'DocAI.md', 'Manual.en.md', 'Manual.fr.md', 'Documentation.html'):
        source = build / 'Documentation' / name
        if source.is_file():
            shutil.copy2(source, profile / 'Documentation' / name)
    shutil.copytree(ROOT / 'library/lang', profile / 'lang')
    shutil.copytree(build / 'plugins', profile / 'plugins')
    shader_folder = profile / 'shaders'
    shutil.copytree(ROOT / 'shaders', shader_folder)
    state = profile / 'state'
    report = profile / 'chat-report.json'
    settings = {
        'updates': {'checkAtStartup': False},
        'ai': {
            'allowWrites': False,
            'allowFiles': False,
            'assistantConnector': 'openai-compatible',
            'assistantModel': MODEL,
            'assistantEndpoint': f'http://127.0.0.1:{mock.server_port}/v1',
            'compactTools': True,
            'codeMode': code_mode,
            'documentationIndex': True,
            'keepChatHistory': True,
            'contextKiB': 8,
            'measureCalls': True,
            'spoolResults': True,
        },
    }
    if defaults:
        settings['ai'].pop('codeMode', None)
        settings['ai'].pop('documentationIndex', None)
    if access_profile is not None:
        settings['ai']['mcpProfile'] = access_profile
    config = profile if os.name == 'nt' else profile / 'config/Shaderixel'
    config.mkdir(parents=True, exist_ok=True)
    (config / 'shaderixel_settings.json').write_text(json.dumps(settings), encoding='utf-8')
    env = dict(os.environ, SHADERIXEL_MCP_STATE_DIR=str(state), SHADERIXEL_LINK_DISABLE='1',
               SX_SMARTUSERDIR=str(profile / 'user-materials'), SHADERIXEL_DATA_DIR=str(profile / 'data'))
    if os.name != 'nt':
        env.update(HOME=str(profile / 'home'), XDG_CONFIG_HOME=str(profile / 'config'),
                   XDG_DATA_HOME=str(profile / 'data'), XDG_CACHE_HOME=str(profile / 'cache'),
                   XDG_STATE_HOME=str(profile / 'logs'))

    arguments = [str(exe), '--mcp', str(fixture)]
    if chat:
        env['SX_MCP_CHAT_RESULT'] = str(report)
        arguments += ['--ai-test', '--focus', 'Assistant IA']
    return profile, state, report, env, arguments


def check_instance(build, test_root, fixture, mock, backend, access_profile, hub=None, probe_executable=None, code_mode=False, defaults=False):
    chat_enabled = access_profile is None
    require_token = access_profile in ('protected', 'token_only')
    controlled = access_profile in ('protected', 'local_controlled')
    profile, state, report, env, argv = phase_fixture(
        build, test_root, fixture, mock, backend, access_profile=access_profile, chat=chat_enabled, code_mode=code_mode, defaults=defaults)
    cli = build / ('ShaderixelCli' + SUFFIX)
    with (profile / 'process.log').open('wb') as log:
        proc = subprocess.Popen(argv, cwd=profile, env=env, stdout=log, stderr=subprocess.STDOUT)
        try:
            def command(*args, input=None, error=None):
                result = subprocess.run([str(cli), *args], input=input, capture_output=True,
                                        text=True, encoding='utf-8', env=env, timeout=90)
                if error:
                    assert result.returncode != 0 and not result.stdout, result
                    assert json.loads(result.stderr)['error']['code'] == error, result
                    return None
                assert result.returncode == 0 and not result.stderr, result
                return json.loads(result.stdout)

            def connection_ready():
                file = state / f'instance-{proc.pid}.json'
                if proc.poll() is not None:
                    raise RuntimeError(f'Shaderixel exited early ({proc.returncode}): {profile}')
                if not file.is_file():
                    return None
                try:
                    return json.loads(file.read_text(encoding='utf-8'))
                except (OSError, ValueError):
                    return None

            connection = wait_for(connection_ready)
            assert connection['url'].startswith('http://127.0.0.1:')
            assert ('token' in connection) == require_token
            version = command('version')
            assert version['sdkVersion'] == '0.8.0', version
            assert version['sdkRevision'] == '721df76c33e49d7d7b05bb55dc388e2b2207184b', version
            def advertisement_ready():
                assert proc.poll() is None, 'Shaderixel exited before its MCP listener became ready'
                try:
                    with urllib.request.urlopen(connection['url'] + '/.well-known/cymcp', timeout=2) as response:
                        body = response.read()
                        assert response.status == 200 and response.headers['Cache-Control'] == 'no-store'
                        return body
                except urllib.error.HTTPError:
                    raise  # A real HTTP policy failure is not a startup retry.
                except (ConnectionError, TimeoutError, urllib.error.URLError):
                    return None
            advertisement_bytes = wait_for(advertisement_ready, timeout=60)
            assert json.loads(advertisement_bytes) == {
                'protocol': 'mcp', 'path': '/mcp', 'name': 'Shaderixel',
                'version': version['sdkVersion'], 'requiresToken': require_token,
            }
            if require_token:
                assert connection['token'].encode() not in advertisement_bytes
            for headers in ({'Origin': 'http://localhost'}, {'Host': 'example.invalid'}):
                request = urllib.request.Request(connection['url'] + '/.well-known/cymcp', headers=headers)
                try:
                    with urllib.request.urlopen(request, timeout=15):
                        raise AssertionError('Advertisement accepted an invalid Origin or Host')
                except urllib.error.HTTPError as e:
                    assert e.code == 403
            def probe_ready():
                probe = subprocess.run([str(probe_executable or build / ('ShaderixelMcpProbe' + SUFFIX)), connection['url'] + '/mcp'],
                                       check=True, capture_output=True, text=True, timeout=15)
                discovered = json.loads(probe.stdout)
                # The HTTP listener can precede completion of startup under load.
                return discovered if discovered['status'] != 'unverified' else None
            discovered = wait_for(probe_ready, timeout=20)
            assert discovered['name'] == 'Shaderixel' and discovered['version'] == version['sdkVersion'], discovered
            assert discovered['status'] == ('authentication_required' if require_token else 'active'), discovered
            if require_token:
                assert discovered['advertised'], discovered
            if hub:
                inventory = subprocess.run([str(hub), '--workspace', str(profile), '--config',
                                            str(profile / 'hub-test.json'), '--list'], cwd=profile,
                                           env=dict(env, CYMCP_HUB_DATA=str(profile / 'hub-data')),
                                           check=True, capture_output=True, text=True, encoding='utf-8', timeout=90)
                inventory = json.loads(inventory.stdout)
                (profile / 'hub-inventory.json').write_text(json.dumps(inventory, indent=2), encoding='utf-8')
                matches = [entry for entry in inventory['servers']
                           if entry.get('connection', {}).get('url') == connection['url'] + '/mcp']
                assert matches and any(entry.get('name') == 'Shaderixel' for entry in matches), matches
                assert any(entry['status'] == ('authentication_required' if require_token else 'verified')
                           and entry.get('serverVersion') == version['sdkVersion'] for entry in matches), matches
                print(f'CyMCPHub / {access_profile or "Free"}: Shaderixel identified', flush=True)
            client = Mcp(connection)
            assert ('Authorization' in client.headers) == require_token
            catalog = client.call('tools/list')[0]['result']['tools']
            assert len(catalog) == (6 if code_mode else 5), catalog
            gateway_schema = command('describe', 'cy_tools_search')
            assert {'categories', 'documentation'} <= set(gateway_schema['inputSchema']['properties']['view']['enum'])
            listed = command('list')['operations']
            discovered_tools = []
            cursor = None
            while True:
                page = client.tool('cy_tools_search', **({'cursor': cursor} if cursor else {}))['structuredContent']
                discovered_tools.extend(page['tools'])
                cursor = page.get('nextCursor')
                if cursor is None:
                    break
            names = {t['name'] for t in discovered_tools}
            assert {t['name'] for t in listed} == names
            # Every offline character operation must also be discoverable through MCP,
            # both by its full name and by the short name used in the guides.
            character = {t['name'] for t in command('--headless', 'list')}
            assert character and character <= names
            assert {name.removeprefix('shaderixel.') for name in character} <= names
            # The expanded registry spans multiple pages even in the categories view.
            categories = {}
            cursor = None
            while True:
                page = client.tool('cy_tools_search', view='categories',
                                   **({'cursor': cursor} if cursor else {}))['structuredContent']
                assert page['total_functions'] == len(listed), page
                assert page['categories'], page
                for category in page['categories']:
                    assert category['name'] not in categories, category
                    categories[category['name']] = category['functions']
                cursor = page.get('nextCursor')
                if cursor is None:
                    break
            assert len(categories) == page['total_categories'], categories
            assert sum(categories.values()) == len(listed), categories
            assert {'document', 'layer', 'shaderixel', 'api', 'decal', 'graph'} <= categories.keys(), categories
            selected = client.tool('cy_tools_search', category='document', query='info')['structuredContent']
            assert any(t['name'] == 'document.info' for t in selected['tools']), selected
            docs = client.tool('cy_tools_search', view='documentation')['structuredContent']['documentation']
            assert next(d for d in docs if d['kind'] == 'ai')['readable']
            assert next(d for d in docs if d['format'] == 'cydoc')['readable'] is False
            guide = client.tool('cy_resources_read', uri='shaderixel://assistant/guide')
            assert 'Shaderixel assistant guide' in json.dumps(guide), guide
            assert all(d['readable'] for d in docs if d['format'] == 'markdown'), docs
            manual = client.tool('cy_resources_read', uri='shaderixel://documentation/manual-en')
            assert 'firstUri' in json.dumps(manual), manual
            manual_grep = client.tool('cy_resources_grep', uri='shaderixel://documentation/manual-en', text='Shaderixel', limit=1)
            assert manual_grep['structuredContent']['matches'], manual_grep
            schema = command('describe', 'shaderixel.document_info')
            assert schema['outputSchema']['properties']['layers']['type'] == 'array'
            assert command('instances')[0]['pid'] == proc.pid
            # /mcp only accepts MCP JSON-RPC. The CLI API keeps its own /v1 route.
            request = urllib.request.Request(connection['url'] + '/mcp', data=b'{"method":"describe"}',
                                             headers=client.headers)
            try:
                urllib.request.urlopen(request, timeout=15)
                raise AssertionError('/mcp accepted a CLI request')
            except urllib.error.HTTPError as e:
                assert e.code == 400
            if require_token:
                for token in (None, 'invalid-token'):
                    try:
                        Mcp({'url': connection['url'], **({'token': token} if token else {})})
                        raise AssertionError('MCP initialized without a valid token')
                    except urllib.error.HTTPError as e:
                        assert e.code == 401
            request = urllib.request.Request(connection['url'] + '/v1', data=b'{"method":"describe"}',
                                             headers={'Content-Type': 'application/json'})
            if require_token:
                try:
                    with urllib.request.urlopen(request, timeout=15):
                        raise AssertionError('The CLI endpoint accepted a request without a token')
                except urllib.error.HTTPError as e:
                    assert e.code == 401
            else:
                with urllib.request.urlopen(request, timeout=15) as response:
                    assert json.loads(response.read())['operations']

            def opened():
                reply = client.tool('shaderixel.document_info')
                value = reply.get('structuredContent', {})
                return value if not reply.get('isError') and value.get('width') == 768 else None

            doc = wait_for(opened)
            assert client.tool('document.info')['structuredContent']['width'] == 768
            grep_options = {'text': 'name', 'limit': 1, 'context_lines': 1, 'ignore_case': True}
            page = client.tool('cy_tools_call', name='effect.list', arguments={'limit': 3}, grep=grep_options)['structuredContent']
            retained = page['resource']['uri']
            hits = len(page['matches'])
            while page.get('nextCursor'):
                page = client.tool('cy_resources_grep', uri=retained, cursor=page['nextCursor'], **grep_options)['structuredContent']
                hits += len(page['matches'])
            assert hits >= 3, hits
            if code_mode:
                chain = client.tool('cy_tools_execute', code="const d = await tools.call('document.info', {}); const e = await tools.call('effect.list', {limit:2}); return {width:d.width,count:e.effects.length};")
                assert chain['structuredContent'] == {'calls': 2, 'result': {'width': 768, 'count': 2}}, chain
            info = command('--instance', str(proc.pid), 'invoke', 'shaderixel.document_info', '-', input='{}')
            assert doc['name'] == info['name'] and info['width'] == 768
            if controlled:
                forbidden = client.tool('shaderixel.layer_add', kind='pixel', name='forbidden')
                assert forbidden.get('isError') and 'AccessDenied' in json.dumps(forbidden), forbidden
                command('invoke', 'shaderixel.layer_add', '-', input='{"kind":"pixel"}', error='AccessDenied')
                command('invoke', 'shaderixel.document_save', '-',
                        input=json.dumps({'path': str(profile / 'forbidden.sxl')}), error='AccessDenied')
                assert not (profile / 'forbidden.sxl').exists()
                denied_alias = client.tool('layer.add', kind='pixel', name='forbidden')
                assert denied_alias.get('isError') and 'AccessDenied' in json.dumps(denied_alias)
                if code_mode:
                    denied_script = client.tool('cy_tools_execute', code="try { await tools.call('layer.add', {kind:'pixel',name:'forbidden'}); } catch(e) { return e.code; }")
                    assert denied_script['structuredContent'] == {'calls': 1, 'result': 'AccessDenied'}, denied_script
                if 'shaderixel.ui_input' in {t['name'] for t in catalog}:
                    command('invoke', 'shaderixel.ui_input', '-', input='{"actions":[{"action":"key","key":"z"}]}',
                            error='AccessDenied')
            else:
                invalid = client.tool('shaderixel.layer_add', kind=42)
                assert invalid.get('isError') and 'InvalidParameters' in json.dumps(invalid), invalid
                response = client.tool('shaderixel.layer_add', kind='pixel', name='external-layer')
                assert 'id' in response.get('structuredContent', {}), response
                command('invoke', 'shaderixel.layer_update', '-', input=json.dumps(
                    {'id': response['structuredContent']['id'], 'name': 'cli-layer'}))
                edited = client.tool('shaderixel.document_info')['structuredContent']
                assert 'cli-layer' in {layer['name'] for layer in edited['layers']}
                path = profile / 'profile-save.sxl'
                assert command('invoke', 'shaderixel.document_save', '-',
                               input=json.dumps({'path': str(path)}))['path'] == str(path)
                assert path.is_file() and path.stat().st_size > 0
            if access_profile == 'protected':
                effects = command('invoke', 'shaderixel.effects_list', '-', input='{"limit":3}')
                assert len(effects['effects']) == 3 and effects['nextOffset'] == 3
                assert command('invoke', 'cy_resources_grep', '-', input=json.dumps(
                    {'text': 'calques', 'uri': 'shaderixel://assistant/guide'}))['matches'] == []
                assert command('grep', 'document')['matches']
                render = command('invoke', 'shaderixel.render')
                uri = render['reference']['uri']
                assert render['reference']['chunked'] and render['reference']['bytes'] > 1024 * 1024, render
                downloaded = profile / 'composite.png'
                stats = command('download', uri, str(downloaded))
                assert stats['bytes'] == render['reference']['bytes'] == downloaded.stat().st_size
                with downloaded.open('rb') as file:
                    assert file.read(8) == b'\x89PNG\r\n\x1a\n'
                    file.seek(16)
                    assert struct.unpack('>II', file.read(8)) == (768, 768)
                other = client.call('resources/read', {'uri': uri})[0]['result']
                assert json.loads(other['contents'][0]['text'])['size'] == stats['bytes']
                assert any(state.glob('results-*/cymcp-results-*/*')), 'Large result did not spool to disk'
            if chat_enabled:
                chat = wait_for(lambda: json.loads(report.read_text(encoding='utf-8')) if report.is_file() else None, 140)
                assert chat['ok'] and chat['streamed'], chat
                assert getattr(mock, 'tool_answer', None), 'The local provider did not receive a tool result'
                info = command('invoke', 'shaderixel.document_info')
                names = {layer['name'] for layer in info['layers']}
                assert {LAYER, 'cli-layer'} <= names, names
                path = profile / 'saved.sxl'
                save = json.dumps({'path': str(path)})
                assert command('invoke', 'shaderixel.document_save', '-', input=save)['path'] == str(path)
                assert path.is_file() and path.stat().st_size > 0
                command('invoke', 'shaderixel.document_save', '-', input=save, error='ConfirmationRequired')
                command('invoke', 'shaderixel.document_save', '-', input=json.dumps({'path': str(profile / 'missing' / 'failed.sxl')}),
                        error='WriteFailed')
                files = list((state / 'conversations').glob('assistant-*.json'))
                assert files and 'fixture-tool-turn' in files[0].read_text(encoding='utf-8')
                metrics = wait_for(lambda: next((p for p in state.glob('performance-*.jsonl')
                                                  if p.stat().st_size > 0), None))
                contents = metrics.read_text(encoding='utf-8')
                assert 'shaderixel.layer_add' in contents and 'fixture-tool-turn' not in contents
                assert LAYER not in contents
                (test_root / 'cli-example.json').write_text(json.dumps(info, ensure_ascii=False), encoding='utf-8')
        finally:
            if proc.poll() is None:
                proc.terminate() if os.name == "nt" else proc.kill()  # Only the isolated test copy.
                proc.wait(timeout=45)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('build', type=Path)
    parser.add_argument('--backend', choices=('d3d12', 'vulkan'), default='d3d12')
    parser.add_argument('--probe', type=Path, help='Test-only native discovery probe kept outside the distributed payload')
    parser.add_argument('--hub', type=Path, help='Optional CyMCPHubMcp executable for real port discovery')
    parser.add_argument('--code-mode', action='store_true', help='Exercise the embedded gateway (requires a Code Mode build)')
    parser.add_argument('--defaults', action='store_true', help='Verify startup without explicit Code Mode or documentation settings')
    args = parser.parse_args()
    build = args.build.resolve()
    test_root = Path(tempfile.mkdtemp(prefix='mcp-e2e-', dir=build))
    print(f'Test files: {test_root}', flush=True)
    cli = build / ('ShaderixelCli' + SUFFIX)
    help_result = subprocess.run([str(cli), '--help'], check=True, capture_output=True, text=True)
    assert 'invoke NAME' in help_result.stdout
    version = subprocess.run([str(cli), 'version'], check=True, capture_output=True, text=True)
    print(version.stdout.strip(), flush=True)
    fixture = test_root / 'mcp-fixture.png'
    make_png(fixture, 768)
    with provider() as mock:
        for access_profile, checks in (
            ('protected', 'HTTP 401 without token, authenticated read, permissions and chunked PNG'),
            ('local_controlled', 'tokenless read and permission checks'),
            ('token_only', 'HTTP 401 without token, authenticated read and write'),
            ('free', 'explicit Free setting, tokenless read and write'),
            (None, 'legacy settings use Free, tokenless read and write, validation, CLI and chat'),
        ):
            check_instance(build, test_root, fixture, mock, args.backend, access_profile,
                           args.hub.resolve() if args.hub else None, args.probe.resolve() if args.probe else None, args.code_mode, args.defaults)
            print(f'{args.backend} / {access_profile or "Free"}: {checks}', flush=True)


if __name__ == '__main__':
    main()
