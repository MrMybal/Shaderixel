"""Exercise graph operations and Unreal export on an isolated Shaderixel instance."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from test_shaderixel_mcp import Mcp, SUFFIX, make_png, phase_fixture, provider, wait_for


def check(client, cli, saved):
    def call(operation, **args):
        reply = client.tool(operation, **args)
        assert not reply.get('isError'), (operation, reply)
        return reply['structuredContent']

    def rejected(operation, **args):
        reply = client.tool(operation, **args)
        assert reply.get('isError') and 'InvalidParameters' in str(reply), reply

    catalog = {row['kind']: row['creatable'] for row in call('graph.catalog', family='nodes')['items']}
    assert len(catalog) == 16 and sum(catalog.values()) == 12 and not catalog['output']
    add = call('graph.catalog', family='math', id='add')['items'][0]
    assert len(add['inputs']) == 2 and add['outputs'][0]['type'] == 'Float'
    call('document.new', width=128, height=128, mode='nodes')
    literal = call('node.add', kind='value', value={'type': 'Float', 'f': 0.25})
    calc = call('node.add', kind='math', op='add')
    call('node.link', to=calc['id'], input=0, **{'from': literal['id']})
    call('node.update', id=calc['id'], input=1, value={'type': 'Float', 'f': 0.75})
    rejected('node.update', id=calc['id'], input=0, value={'type': 'Float', 'f': 1})
    rejected('node.add', kind='math', op='missing-op')
    rejected('node.add', kind='value', value={'type': 'Float', 'f': 'oops'})
    split = call('node.add', kind='split')
    assert len(split['outputs']) == 4
    relay = call('node.add', kind='reroute')
    call('node.link', to=relay['id'], output=2, **{'from': split['id']})
    rejected('node.link', to=relay['id'], output=4, **{'from': split['id']})
    nodes = {n['id']: n for n in call('graph.info')['nodes']}
    assert nodes[calc['id']]['inputs'][1]['value']['f'][0] == 0.75
    assert nodes[relay['id']]['inputs'][0]['output'] == 2
    assert nodes[relay['id']]['outputs'][0]['type'] == 'Canal'
    print('PASS typed values, math, channel selection and invalid links', flush=True)

    assert call('node.add', kind='tool', op='bake')['op'] == 'bake'
    rejected('node.add', kind='tool', op='missing')
    event = call('node.add', kind='event', name='Test')
    action = call('node.add', kind='action', op='print')
    rejected('node.add', kind='action', op='missing')
    call('node.link', to=action['id'], **{'from': event['id']})
    call('node.update', id=action['id'], input=1, value={'type': 'String', 's': 'OK'})
    var = call('node.add', kind='varget', op='Factor', value={'type': 'Float', 'f': 0.3})
    setter = call('node.add', kind='varset', op='Factor')
    rejected('node.add', kind='varget', op='Factor', value={'type': 'Float', 'f': 0})
    call('node.update', id=setter['id'], value={'type': 'Float', 'f': 0.125})
    nodes = {n['id']: n for n in call('graph.info')['nodes']}
    assert nodes[var['id']]['value']['f'][0] == 0.125
    assert nodes[action['id']]['inputs'][0]['from'] == event['id']
    print('PASS events, actions, tools and shared variables', flush=True)

    fx = call('node.add', kind='effect', code='float4 Effect(EffectContext ctx) { return 1; }')
    graph = {'name': 'Wear test', 'nodes': [
        {'id': 1, 'op': 'param', 'name': 'Wear', 'value': [0.25, 0, 0, 0]},
        {'id': 2, 'op': 'output', 'in': [[1, 0]]}]}
    call('effect.graph_set', node=fx['id'], graph=graph)
    call('node.update', id=fx['id'], params={'P_Wear': 0.75})
    args = dict(node=fx['id'], mode='coating', parent='M_Example', instance='MI_Example')
    transfer = call('effect.graph_unreal', instanceOnly=True, **args)
    assert '"Wear": 0.75' in transfer['python'] and 'hlsl' not in transfer
    assert 'create_material_expression' not in transfer['python']
    compile(transfer['python'], 'transfer.py', 'exec')
    rejected('effect.graph_unreal', **dict(args, paletteNode=relay['id']))
    rejected('effect.graph_unreal', **dict(args, parent='MI_Example'))
    full = cli('shaderixel.effect_graph_unreal', args)
    compile(full['python'], 'coating.py', 'exec')
    assert 'MATUSAGE_NANITE' in full['python'] and 'P_Wear' in full['hlsl']
    assert cli('effect.graph_get', {'node': fx['id']})['params']['P_Wear'] == 0.75
    script = """const r = await tools.call('effect.graph_unreal', input);
                return {parent:r.parent, instance:r.instance, script:r.python.length};"""
    chain = call('cy_tools_execute', code=script, input=args)
    assert chain['calls'] == 1 and chain['result']['parent'] == full['parent'], chain
    assert chain['result']['script'] == len(full['python'])
    print('PASS current parameters, Unreal script, MCP Code Mode and CLI', flush=True)

    rejected('effect.graph_set', layer=1, node=fx['id'], graph=graph)
    rejected('node.update', id=fx['id'], paramPin='missing')
    wired = call('node.update', id=fx['id'], paramPin='P_Wear')
    pin = next(x['index'] for x in wired['inputs'] if x.get('param') == 'P_Wear')
    call('node.link', to=calc['id'], input=0, **{'from': var['id']})
    call('node.link', to=fx['id'], input=pin, **{'from': calc['id']})
    rejected('node.update', id=fx['id'], paramPin='P_Wear', visible=False)
    assert call('effect.graph_get', node=fx['id'])['params']['P_Wear'] == 0.875
    assert '"Wear": 0.875' in call('effect.graph_unreal', instanceOnly=True, **args)['python']
    cli('document.save', {'path': str(saved)})
    call('node.link', to=fx['id'], input=pin, **{'from': 0})
    hidden = call('node.update', id=fx['id'], paramPin='P_Wear', visible=False)
    assert len(hidden['inputs']) == len(wired['inputs']) - 1
    assert call('effect.graph_get', node=fx['id'])['params']['P_Wear'] == 0.75
    print('PASS Unreal export uses evaluated links and restores the local setting after unlinking', flush=True)

    call('document.new', width=128, height=128, mode='layers')
    layer = call('layer.add', kind='pixel')['id']
    index = call('shaderixel.filter_add', layer=layer, effect='vibrance')['index']
    target = dict(layer=layer, filter=index)
    call('effect.graph_set', graph=graph, **target)
    rejected('effect.graph_get', layer=layer, filter=index + 1)
    assert call('effect.graph_get', **target)['params']['P_Wear'] == 0.25
    assert '"Wear": 0.25' in call('effect.graph_unreal', mode='base', parent='M_Example',
                                instance='MI_Example', instanceOnly=True, **target)['python']
    print('PASS layer filter targeting and export', flush=True)
    return args


def check_protected(client, args):
    # Reload the linked graph with an authenticated, read-only MCP session.
    result = client.tool('effect.graph_unreal', instanceOnly=True, **args)
    assert '"Wear": 0.875' in result['structuredContent']['python'], result
    for operation in ('node.add', 'shaderixel.node_add'):
        denied = client.tool(operation, kind='event')
        assert denied.get('isError') and 'AccessDenied' in str(denied), denied
    code = """try { await tools.call('node.update', {id:input.node, params:{P_Wear:0}}); }
              catch(e) { return e.code; }"""
    response = client.tool('cy_tools_execute', code=code, input=args)
    assert response['structuredContent']['result'] == 'AccessDenied', response
    print('PASS linked graph after reopening, protected reads and blocked writes', flush=True)


def run_instance(build, work, fixture, mock, backend, access, width, test):
    profile, state, _, env, argv = phase_fixture(build, work, fixture, mock, backend,
                                                access_profile=access, code_mode=True)
    proc = subprocess.Popen(argv, cwd=profile, env=env)
    try:
        descriptor = state / f'instance-{proc.pid}.json'
        wait_for(descriptor.is_file)
        client = Mcp(json.loads(descriptor.read_text(encoding='utf-8')))
        def ready():
            info = client.tool('document.info').get('structuredContent', {})
            # Large material stacks exceed MCP's inline response limit.
            if 'resource' in info and fixture.suffix.lower() == '.sx3d':
                info = client.tool('paint3d.info').get('structuredContent', {})
            return info.get('width') == width
        wait_for(ready)

        def cli(name, params):
            result = subprocess.run([str(build / ('ShaderixelCli' + SUFFIX)), '--instance', str(proc.pid),
                                     'invoke', name, '-'], env=env, input=json.dumps(params), text=True,
                                    encoding='utf-8', check=True, capture_output=True, timeout=30)
            return json.loads(result.stdout)

        def download(uri, path):
            subprocess.run([str(build / ('ShaderixelCli' + SUFFIX)), '--instance', str(proc.pid),
                            'download', uri, str(path)], env=env, check=True, capture_output=True, timeout=30)
        cli.download = download
        cli.pid = proc.pid
        return test(client, cli)
    finally:
        if proc.poll() is None:
            proc.kill()
        proc.wait(timeout=45)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('build', type=Path)
    parser.add_argument('--backend', choices=['d3d12', 'vulkan'], default='d3d12')
    args = parser.parse_args()
    build = args.build.resolve()
    with tempfile.TemporaryDirectory(prefix='graph-access-', dir=build) as temp, provider() as mock:
        work = Path(temp)
        image = work / 'start.png'
        make_png(image, 64)
        saved = work / 'linked.sxl'
        export_args = run_instance(build, work, image, mock, args.backend, 'free', 64,
                                   lambda client, cli: check(client, cli, saved))
        run_instance(build, work, saved, mock, args.backend, 'protected', 128,
                     lambda client, _: check_protected(client, export_args))


if __name__ == '__main__':
    main()
