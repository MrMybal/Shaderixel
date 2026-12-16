"""Exercise native surface production and the Ollama protocol, without downloading a model."""
from pathlib import Path
import argparse
import base64
import http.server
import json
import tempfile
import sys
import threading
import time
from unittest.mock import patch

import numpy as np
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'sdk'/'examples'))
from semantic_segments import assign
from test_api_decals import marker
from test_graph_access import run_instance
from test_material_inputs import checked, rgb
from test_shaderixel_mcp import provider


class LocalModel(http.server.BaseHTTPRequestHandler):
    installed = False
    invalid = False
    resume = threading.Event()

    def log_message(self, *args):
        pass

    def answer(self, data):
        payload = json.dumps(data).encode()
        self.send_response(200)
        self.send_header('Content-Type', 'application/json')
        self.send_header('Content-Length', str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def do_GET(self):
        assert self.path == '/api/tags'
        models = [dict(name='qwen3-vl:2b', digest='fixture-only')]
        if LocalModel.installed:
            models.append(dict(name='qwen3-vl:8b', size=2345, digest='offline'))
        self.answer(dict(models=models))

    def do_POST(self):
        p = json.loads(self.rfile.read(int(self.headers['content-length'])))
        assert p['model'] == 'qwen3-vl:8b'
        if self.path == '/api/pull':
            assert p['stream']
            self.send_response(200)
            self.send_header('Content-Type','application/x-ndjson')
            self.end_headers()
            self.wfile.write(b'{"status":"pulling","total":1000,"completed":250}\n')
            self.wfile.flush()
            if not LocalModel.resume.wait(8):
                return
            LocalModel.installed = True
            self.wfile.write(b'{"status":"success"}\n')
            return
        assert p['format']['type'] == 'object'
        props = p['format']['properties']
        if self.path == '/api/generate':
            assert p['raw'] and '[img-0]' in p['prompt'] and 'messages' not in p
            images = p['images']
            assert len(images) == 1 and base64.b64decode(images[0], validate=True).startswith(b'\x89PNG')
            assert 'industrial' in p['prompt']
            assert p['format']['additionalProperties'] is False
            assert set(p['format']['required']) == set(props)
            assert all(key.isdecimal() and 'clip' in field['enum'] for key, field in props.items())
            answer = {key: 'panel' for key in props}
            self.answer(dict(done=True, response=json.dumps(answer)))
            return
        assert self.path == '/api/chat'
        images = p['messages'][0]['images']
        assert 'clip' not in props['regions']['items']['properties']['role']['enum']
        assert len(images) == 4 and len(set(images)) == 4
        for i, image in enumerate(images):
            data = base64.b64decode(image, validate=True)
            assert data.startswith(b'\x89PNG')
            (self.server.root/f'view-{i}.png').write_bytes(data)
        answer = dict(regions=[dict(id=999 if LocalModel.invalid else 1, role='handle', confidence=.93),
                               dict(id=2, role='door', confidence=.4)])
        self.answer(dict(message=dict(content=json.dumps(answer))))


def exercise(build, backend, root, mock, asset):
    start = root/'marker.png'
    marker(start)

    def verify(client, cli):
        call = checked(client)

        def vision(action, **kw):
            result = call('paint3d.vision', action=action, **kw)
            for _ in range(300):
                if not result.get('running'):
                    return result
                time.sleep(.025)
                result = call('paint3d.vision', action='poll')
            raise TimeoutError(action)

        def material(mode, **kw):
            result = call('paint3d.studio', mode=mode, **kw)
            assert result['layers'] == len(result['materials']), result
            if result.get('baking'):
                for _ in range(1200):
                    if not call('paint3d.bake', action='status', kind='smart_masks')['running']:
                        break
                    time.sleep(.1)
                assert call('paint3d.info')['smartMaps']['available']
            print(mode, result['layers'])
            return result

        def preview(name):
            result = call('paint3d.preview', width=512, height=512, studio='softbox', supersample=2)
            path = root/(name+'.png')
            cli.download(result['reference']['uri'], path)
            a = rgb(path)
            assert np.ptp(a) > 15
            return a.astype(float)

        def mask(layer, name):
            response = call('paint3d.mask_preview', material=layer)
            path = root/(name+'.png')
            cli.download(response['reference']['uri'], path)
            a = rgb(path)
            print(name, int(a.min()), int(a.max()), round(a.mean(), 3))
            return a

        call('paint3d.new', mesh='cube', resolution=1024)
        assert vision('check', variant='2b')['digest'] == 'fixture-only'
        assert not vision('check')['installed']
        progress = call('paint3d.vision', action='pull')
        for _ in range(90):
            if progress.get('completed'):
                break
            time.sleep(.035)
            progress = call('paint3d.vision', action='poll')
        assert progress['completed']==250 and progress['total']==1000, progress
        LocalModel.resume.set()
        assert vision('poll')['digest']=='offline'
        info = call('paint3d.semantics', planes=True)
        assert info['total'] == 6
        views = root/'segmentation'
        result = call('paint3d.semantic_views', planes=True, folder=str(views))
        assert result['fingerprint'] == info['fingerprint']
        assert client.tool('paint3d.semantic_views', planes=True, folder=str(views)).get('isError')
        def segment(image, index):
            assert image.size == (640,640)
            return rgb(views/f'ids-{index}.png')[:,:,2] == 1
        proposed = assign(views,'handle',segment)
        assert proposed['assignments'] == [dict(id=1,role='handle',confidence=1)]
        assert call('paint3d.studio',**proposed)['layers'] > 0
        print("PASS external segmentation and region mapping")
        labels = vision('classify', planes=True)
        assert len(labels['assignments']) == 1 and len(labels['uncertain']) >= 1
        assert labels['fingerprint'] == info['fingerprint']
        assert not labels.get('hybrid')
        assert client.tool('paint3d.vision', action='classify', hybrid=True, context='bad').get('isError')
        hybrid = vision('classify', planes=True, hybrid=True, context='industrial')
        assert hybrid['hybrid'] and hybrid['context'] == 'industrial'
        assert hybrid['fingerprint'] == labels['fingerprint'] and hybrid['groups']
        assert hybrid['assignments'] and all(row['source']=='hybrid' for row in hybrid['assignments'])
        plan = call('paint3d.studio', mode='semantic', planes=True, dryRun=True,
                    assignments=hybrid['assignments'], fingerprint=info['fingerprint'])
        assert plan['semantics']['assignments'] and plan['layers'] > 0
        assert vision('classify', planes=True, hybrid=False)['assignments'] == labels['assignments']
        print('PASS optional hybrid recognition, compact schema and classic mode')
        LocalModel.invalid = True
        call('paint3d.vision', action='classify', planes=True)
        for _ in range(100):
            res = client.tool('paint3d.vision', action='poll')
            if res.get('isError'):
                assert 'VisionFormat' in str(res), res
                break
            time.sleep(.04)
        else:
            raise AssertionError('Invalid proposal accepted')
        assert client.tool('paint3d.studio', mode='semantic', assignments=labels['assignments'],
                           fingerprint='wrong', planes=True).get('isError')
        assignments = labels['assignments'] + [dict(id=i, role=k) for i,k in enumerate(['piston','hinge','exhaust','frame','door'],2)]
        result = material('semantic', planes=True, assignments=assignments, fingerprint=info['fingerprint'], age=9)
        assert call('paint3d.semantics')['regions'][0]['role'] == 'handle'
        assert np.ptp(mask(result['materials'][0], 'region-mask')) > 20
        assert np.ptp(mask(result['materials'][6], 'contact-mask')) > 20
        preview('wear')
        call('document.save', path=str(root/'semantic.sx3d'))
        print('PASS classification, review, region masks and wear')

        call('paint3d.new', mesh='cube', resolution=1024)
        result = material('hatches', age=0, seed=13)
        assert result['pomEnabled']
        with_pom = preview('hatches')
        call('paint3d.pom', enabled=False)
        assert np.mean(abs(with_pom-preview('hatches-flat'))) > .05
        call('paint3d.pom', enabled=True)
        for i,kind in enumerate(['serial','warning','arrow','code']):
            marks = call('decal.scatter', sign=kind, count=1, seed=42)
            assert marks['count'] == 1, marks
        assert not call('decal.scatter', sign='serial', height=.5, dryRun=True)['count']
        assert client.tool('decal.scatter', sign='serial', path=str(start)).get('isError')
        preview('signs')
        call('decal.add', path=str(start), center=[3,3,3], normal=[0,0,1])
        review = call('paint3d.review')
        assert any(i['code']=='decal_bounds' for i in review['findings']), review
        print('PASS POM, signs and QC', review)
        refs = call('paint3d.reference', images=[str(root/'wear.png'),str(root/'signs.png')])
        profile = refs['profile']
        assert refs['images'] == 2 and profile['low'] != profile['high']
        profile.update(metallic=.62, detailCm=6, variation=.12)
        (root/'profile.json').write_text(json.dumps(profile, indent=2))
        call('paint3d.new', mesh='sphere', resolution=1024)
        result = material('collection', profile=profile, seed=41)
        graph = call('paint3d.procedural', material=result['materials'][0])['graph']
        assert len(graph['nodes']) == 3 and abs(graph['pbr']['metallic']-.62)<.001
        preview('collection')
        for mode, kw in [('vascular',{}),('biomech',{}),('ecosystem',dict(age=20,moisture=.8))]:
            call('paint3d.new', mesh='sphere', resolution=1024)
            result = material(mode, seed=56, **kw)
            preview(mode)
            assert np.ptp(mask(result['materials'][1],mode+'-mask'))>10
            if mode=='ecosystem':
                before = mask(result['materials'][1],'moss')
                call('paint3d.generator', material=result['materials'][1], type='eco_moss', years=0)
                assert mask(result['materials'][1],'young').max() == 0 and before.max()>40
        for kind in ['roots','veins','ribs','crystals','coral','spines','nodules','filaments']:
            path = root/kind
            out = call('paint3d.growth', kind=kind, count=10, seed=14, folder=str(path))
            assert out['count'] and (path/'Growth.mtl').is_file()
            obj = Path(out['mesh']).read_text()
            assert 'vt ' in obj and 'f ' in obj and 'nan' not in obj
            assert client.tool('paint3d.growth',kind=kind,folder=str(path)).get('isError')
        coral = call('paint3d.growth',kind='coral',folder=str(root/'sample'),count=1,size=.12,seed=12)
        assert coral['count']==1
        call('paint3d.new',mesh='file',path=coral['mesh'],resolution=1024,preserveUvs=True)
        preview('coral-obj')
        print('PASS growth, ecology and editable reference graph')
        for age in [0,18]:
            call('paint3d.new',mesh='cube',resolution=1024)
            material('hatches', seed=13, age=age, moisture=.75)
            image = preview('age-'+str(age))
            if age==0:
                bare = image
            else:
                assert np.mean(abs(bare-image))>1
        print('PASS aging')
        if asset:
            call('paint3d.new', mesh='file', path=str(asset), resolution=1024, preserveUvs=True)
            regions = call('paint3d.semantics', limit=10)
            print('asset',regions['total'],[(r['id'],r['role']) for r in regions['regions']])
            if any(r['source']=='collision' for r in regions['regions']):
                review = call('paint3d.review')
                assert review['collisionParts'] and any(i['code']=='collision_proxy' for i in review['findings'])
                print('PASS collision volume warning',review['collisionParts'])
            material('hatches', age=4, frequency=1.5)
            preview('asset')

    run_instance(build,root,start,mock,backend,'free',256,verify)
    work=root/'reopened'
    work.mkdir()

    def reopen(client,cli):
        call=checked(client)
        regions=call('paint3d.semantics')
        assert regions['regions'][0]['role']=='handle', regions
        for _ in range(600):
            if not call('paint3d.bake',kind='smart_masks',action='status')['running']:
                break
            time.sleep(.1)
        result=call('paint3d.preview',width=512,height=512,studio='softbox',supersample=2)
        cli.download(result['reference']['uri'],work/'preview.png')
        assert np.mean(abs(rgb(work/'preview.png').astype(float)-rgb(root/'wear.png'))) < 1
        print('PASS semantic persistence')

    run_instance(build,work,root/'semantic.sx3d',mock,backend,'free',1024,reopen)


if __name__ == '__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('build',type=Path)
    parser.add_argument('--backend',default='d3d12',choices=['d3d12','vulkan'])
    parser.add_argument('--output',type=Path)
    parser.add_argument('--asset',type=Path)
    args=parser.parse_args()
    with tempfile.TemporaryDirectory(dir=args.build) as temp, provider() as mock:
        root=Path(temp)
        if args.output:
            root=args.output.resolve()
            root.mkdir(parents=True)
        with http.server.ThreadingHTTPServer(('127.0.0.1',0), LocalModel) as server:
            server.root=root
            threading.Thread(target=server.serve_forever,daemon=True).start()
            try:
                with patch.dict('os.environ',{'SHADERIXEL_OLLAMA_PORT':str(server.server_port)}):
                    exercise(args.build.resolve(),args.backend,root,mock,args.asset)
            finally:
                server.shutdown()
