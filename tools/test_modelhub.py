"""Exercise Shaderixel's compiled CyModelHub adapter with isolated synthetic data."""
import argparse
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
import shlex
from pathlib import Path
import subprocess
import tempfile
import threading
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--probe', required=True, type=Path)
    parser.add_argument('--service', required=True, type=Path)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    root = Path(tempfile.mkdtemp(prefix='shaderixel-modelhub-'))
    service, probe = args.service.resolve(), args.probe.resolve()
    if not service.is_file():
        raise SystemExit('CyModelHubService is required for isolated integration tests: ' + str(service))
    if os.name != 'nt':
        # The SDK listener enables SO_REUSEPORT on Linux. Temporary catalogues
        # must use independent ephemeral listeners, including during shutdown.
        launcher = root/'isolated-modelhub-service'
        launcher.write_text('#!/bin/sh\nexec '+shlex.quote(str(service))+' --port 0 "$@"\n')
        launcher.chmod(0o700)
        service = launcher
    results = []

    def profile(name, executable=service):
        folder = root / name
        (folder / 'home').mkdir(parents=True)
        env = dict(os.environ, CYMODELHUB_DATA=str(folder/'data'), CYMODELHUB_SERVICE=str(executable),
                   HF_HUB_CACHE=str(folder/'hf'), OLLAMA_MODELS=str(folder/'ollama'),
                   USERPROFILE=str(folder/'home'), HOME=str(folder/'home'), HF_TOKEN='')
        return folder, env

    def run(mode, folder, env, executable=service, *extra):
        result = subprocess.run([str(probe), mode, str(executable), str(folder), *extra],
                                env=env, text=True, encoding='utf-8', errors='replace', capture_output=True, timeout=100)
        print(result.stdout, end='', flush=True)
        if result.returncode:
            raise AssertionError(result.stderr or result.stdout)
        results.append(mode)

    for name in ('catalogue', 'install'):
        folder, env = profile(name)
        try:
            if name == 'catalogue':
                run('catalogue', folder, env)
            else:
                data = b'Shaderixel fictitious ONNX fixture\n' + b'X'*300000
                counts = {'downloads': 0, 'ranges': []}

                class Fixture(BaseHTTPRequestHandler):
                    def log_message(self, *_):
                        pass

                    def do_GET(self):
                        requested = self.headers.get('Range')
                        counts['ranges'].append(requested)
                        first, last = 0, len(data)-1
                        if requested:
                            start, _, end = requested.removeprefix('bytes=').partition('-')
                            first, last = int(start), int(end) if end else last
                        if last-first > 1:
                            counts['downloads'] += 1
                        self.send_response(206 if requested else 200)
                        if requested:
                            self.send_header('Content-Range', f'bytes {first}-{last}/{len(data)}')
                        self.send_header('Content-Length', str(last-first+1))
                        self.send_header('Accept-Ranges', 'bytes')
                        self.end_headers()
                        if last-first > 1:
                            time.sleep(.4)  # leave time for the application to join the first installation
                        self.wfile.write(data[first:last+1])

                server = ThreadingHTTPServer(('127.0.0.1', 0), Fixture)
                thread = threading.Thread(target=server.serve_forever, daemon=True)
                thread.start()
                try:
                    run('install', folder, env, service,
                        f'http://127.0.0.1:{server.server_port}/isnet-general-use.onnx', hashlib.sha256(data).hexdigest())
                    assert counts['downloads'] == 1, counts
                    print('PASS: one shared transfer (metadata range probes excluded): ' + json.dumps(counts), flush=True)
                    results.append('single_shared_download')
                finally:
                    server.shutdown()
                    thread.join()
                    server.server_close()
            # The application/adapter process exited. Its Client destructors left the service running.
            run('alive', folder, env)
        finally:
            # Stop only this temporary service. Never address the user's catalogue or service.
            subprocess.run([str(probe), 'stop', str(service), str(folder)], env=env,
                           capture_output=True, timeout=30)
    unavailable, env = profile('unavailable', root/'missing/CyModelHubService.exe')
    run('unavailable', unavailable, env, root/'missing/CyModelHubService.exe')
    summary = {'profile': str(root), 'passed': results, 'user_models_read': False, 'remote_downloads': False}
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(summary, indent=2)+'\n', encoding='utf-8')
    print(json.dumps(summary), flush=True)


if __name__ == '__main__':
    main()
