"""Compile the library effects with Shaderixel's prelude without a GPU."""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
compiler = Path(sys.argv[1]).resolve()
shaders = root / 'shaders'
env = dict(os.environ, PATH=str(Path.cwd()) + os.pathsep + os.environ['PATH'])
targets = [('spirv', 'spirv_1_5')]
if os.name == 'nt':
    targets.append(('dxil', 'sm_6_5'))

with tempfile.TemporaryDirectory() as tmp:
    for name in ('Character_Skin_Realistic', 'Character_Skin_Stylized', 'Character_Eye'):
        material = json.loads((root / 'library/smartmaterials' / (name + '.json')).read_text('utf8'))
        assert material['layers'][0]['characterEffect'] == name
        effect = (shaders / 'effects' / (name + '.slang')).read_text('utf8')
        params = dict(re.findall(r'^//@param (\w+) (\w+)', effect, re.M))
        assert set(material['dna']) <= set(params)
        fields = []
        for i, (key, kind) in enumerate(params.items()):
            if kind == 'color':
                fields.append(f'float4 {key};')
            else:
                t = 'float' if kind == 'float' else 'int'
                fields.append(f'{t} {key}; {t}3 pad{i};')
        src = '#define EFFECT_PREMULTIPLIED 0\n#include "effect_common.slang"\n'
        src += 'cbuffer EffectParams : register(b1) {\n' + '\n'.join(fields) + '\n};\n'
        src += effect + """
[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID) {
    EffectContext ctx;
    ctx.px = gOrigin + int2(id.xy);
    ctx.size = float2(gDocSize);
    ctx.texel = 1.0 / ctx.size;
    ctx.uv = (float2(ctx.px) + 0.5) * ctx.texel;
    ctx.pass = gPass;
    gOut[id.xy] = ToStorage(Effect(ctx));
}
"""
        path = Path(tmp) / (name + '.slang')
        path.write_text(src, encoding='utf8')
        for target, profile in targets:
            args = [compiler, path, '-I', shaders, '-entry', 'main', '-stage', 'compute',
                    '-target', target, '-profile', profile, '-o', path.with_suffix('.' + target)]
            if target == 'spirv':
                args += ['-fvk-use-dx-layout', '-fvk-t-shift', '0', '0', '-fvk-u-shift', '16', '0', '-fvk-b-shift', '32', '0',
                         '-fvk-s-shift', '48', '0']
            subprocess.run(args, check=True, env=env)
            print(name, target, 'OK')
