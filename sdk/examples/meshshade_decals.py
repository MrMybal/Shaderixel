"""Import a Shaderixel Paint 3D package into MeshShade 0.12 via its Python SDK.

Put MeshShade's bin/resources on PYTHONPATH. A new scene is built in a separate
CLI process. Keep the referenced PNGs with the project. Full POM parameters
remain in the original Shaderixel files.
"""
import argparse
import json
import math
from pathlib import Path

from meshshade_sdk import Client


def local(folder, name):
    file = (folder / name).resolve(strict=True)
    file.relative_to(folder)
    return file


def z_up(v, scale=1):
    return [v[0]*scale, -v[2]*scale, v[1]*scale]


def rotation(decal):
    # Object rotation Rz Ry Rx. The columns are +U, +V and the outward normal.
    u, v, n = [z_up(decal[key]) for key in ('right', 'up', 'normal')]
    horizontal = math.hypot(u[0], u[1])
    y = math.atan2(-u[2], horizontal)
    x, z = ((math.atan2(v[2], n[2]), math.atan2(u[1], u[0])) if horizontal > 1e-6
            else (0, math.atan2(-v[0], v[1])))
    return list(map(math.degrees, (x, y, z)))


def obj(client, file, name, scale):
    # Shaderixel exports one UV per vertex, triangles, OBJ bottom-left V.
    vertices, uv, indices = [], [], []
    with file.open(encoding='utf-8') as stream:
        for line in stream:
            fields = line.split()
            if not fields:
                continue
            if fields[0] == 'v':
                vertices.append(z_up(list(map(float, fields[1:4])), scale))
            elif fields[0] == 'vt':
                uv.append(list(map(float, fields[1:3])))
            elif fields[0] == 'f':
                if len(fields) != 4:
                    raise ValueError('Expected triangulated Shaderixel OBJ')
                for item in fields[1:]:
                    a, b, _ = item.split('/')
                    if a != b:
                        raise ValueError('Expected shared vertex and UV indices')
                    indices.append(int(a)-1)
    return client.invoke('mesh.create', name=name, positions=vertices, uv=uv, indices=indices)['id']


def import_model(client, file):
    file = Path(file).resolve()
    model = json.loads(file.read_text(encoding='utf-8'))
    if model['format'] != 'shaderixel-material' or model['mesh']['axes'] != 'obj-y-up':
        raise ValueError('Expected a Shaderixel .sxmat.json with an OBJ receiver')
    manifest = local(file.parent, model['decalManifest'])
    folder = manifest.parent
    pack = json.loads(manifest.read_text(encoding='utf-8'))
    if (pack['format'] != 'shaderixel-decals' or pack['version'] != 1 or pack['axes'] != 'obj-y-up'
            or pack['importScale'] != model['mesh']['importScale']):
        raise ValueError('Incompatible placement manifest')
    metres = pack['importScale']*.01
    receiver = obj(client, local(file.parent, model['mesh']['file']), model['name'], metres)
    roles = {'BaseColor': 'base_color', 'ORM': 'orm', 'Normal': 'normal', 'Emissive': 'emissive'}
    maps = {roles[t['role']]: str(local(file.parent, t['file'])) for t in model['textures'] if t['role'] in roles}
    maps['directx_normal'] = True
    client.invoke('material.shaderixel_textures', id=receiver, maps=maps)
    for decal in pack['decals']:
        preset = local(folder, decal['preset'])
        options = dict(order=decal['order'], name=decal['name'] or 'Decal')
        if decal['mode'] == 'projected':
            size = [decal[k]*metres for k in ('width', 'height', 'depth')]
            client.project_decal(receiver, preset, z_up(decal['center'], metres), size, rotation=rotation(decal),
                                 angle=math.degrees(math.acos(.001)), offset=decal['offset']*metres, **options)
        elif decal['mode'] == 'mesh':
            # OBJ already includes the offset, translation and rotation.
            mesh = obj(client, local(folder, decal['obj']), options['name'], metres)
            client.mesh_decal(preset, obj=mesh, **options)
        else:
            raise ValueError('Unknown placement mode')
    return receiver


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('cli', type=Path)
    parser.add_argument('manifest', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--exchange', type=Path, help='Also export MeshShade.Decals.1 and a static GLB')
    args = parser.parse_args()
    if args.output.exists() or (args.exchange and args.exchange.exists()):
        parser.error('Choose unused output paths')
    with Client(str(args.cli.resolve())) as c:
        import_model(c, args.manifest)
        c.invoke('scene.save', path=str(args.output.resolve()))
        if args.exchange:
            print(c.export_decals(args.exchange, glb=True, unreal=False))
