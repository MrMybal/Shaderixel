"""Build a curved, bevelled POM test target through the public API (requires numpy)."""
import argparse
from pathlib import Path
import struct
import tempfile
import zlib

import numpy as np

from test_graph_access import run_instance
from test_shaderixel_mcp import provider


def png(path, *channels):
    def chunk(tag, data):
        return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data))

    data = np.stack(np.broadcast_arrays(*channels), axis=-1)
    pixels = np.clip(np.rint(data * 255), 0, 255).astype('uint8')
    height, width, n = pixels.shape
    rows = b''.join(b'\0' + row.tobytes() for row in pixels)
    path.write_bytes(b'\x89PNG\r\n\x1a\n' +
                     chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, {1: 0, 3: 2, 4: 6}[n], 0, 0, 0)) +
                     chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))
    return str(path)


def smooth(v):
    x = np.clip(v, 0, 1)
    return x*x*(3-2*x)


def target(work, size=1024):
    # Signed distances give the shape, bevel and coverage separate widths.
    axis = (np.arange(size, dtype='float32') + .5)/size - .5
    x, y = np.meshgrid(axis, axis)
    r = np.hypot(x, y)
    angle = np.arctan2(y, x)
    outer = .465-r
    ring = .024 - abs(r-.425)
    chevron = np.minimum(.236-abs(x), (.091-abs(y+.17-.93*abs(x)))*.73)
    bar = np.minimum(.137-abs(x), .043-abs(y-.20))
    ticks = np.minimum(.018-abs(r-.355), .0045-abs(np.sin(angle*24)*.0148))
    def mask(sdf):
        return smooth(.5 + sdf * size / 2)
    def bevel(sdf, width):
        return smooth(.5 + sdf / width)
    gold = mask(np.maximum(ring, bar))
    ivory = mask(chevron)
    rim = mask(ticks)
    base = [.038, .092, .139]
    rgb = [(v+.03*(1-r)+rim*.23)*(1-gold-ivory) + gold*g + ivory*f
           for v, g, f in zip(base, [1., .62, .13], [.98, .948, .835])]
    color = png(work/'Badge.png', *rgb, mask(outer))
    # A shallow plate with broader bevels than the colour transitions.
    z = (.28 + .15*bevel(outer, .027) + .36*bevel(ring, .028) +
         .43*bevel(chevron, .034) + .34*bevel(bar, .030) + .05*bevel(ticks, .011))
    relief = .047
    gy, gx = np.gradient(z, 1/size)
    nx, ny = -gx*relief, gy*relief
    inv = 1/np.sqrt(1+nx*nx+ny*ny)
    maps = dict(heightMap=png(work/'Relief.png', z),
                normal=png(work/'Normal.png', .5+.5*nx*inv, .5+.5*ny*inv, .5+.5*inv),
                orm=png(work/'ORM.png', .96, .43-.15*gold, .15+.64*gold-.10*ivory),
                emissive=png(work/'Emission.png', .06*gold, .03*gold, .012*rim),
                pom=dict(enabled=True, scale=relief, minSteps=10, maxSteps=56))
    # Independent height on the receiver, deliberately away from the badges.
    band = abs(y)
    grooves = .58 - .29*bevel(.0055-abs(band-.184), .008) - .16*bevel(.002-abs(band-.202), .005)
    return Path(color), maps, png(work/'Shell.png', grooves)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('destination', type=Path)
    parser.add_argument('--backend', choices=['d3d12', 'vulkan'], default='d3d12')
    args = parser.parse_args()
    build = args.build.resolve()
    dest = args.destination.resolve()
    dest.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix='pom-', dir=build) as temp, provider() as mock:
        work = Path(temp)
        image, maps, shell = target(work)

        def create(client, cli):
            def call(op, **params):
                result = client.tool(op, **params)
                assert not result.get('isError'), (op, str(result)[:600])
                return result['structuredContent']
            badge = call('decal.publish', folder=str(dest/'Badge'), **maps)
            call('paint3d.new', mesh='sphere', name='DecalLab', resolution=1024,
                 channels=['base_color', 'normal', 'roughness', 'metallic', 'height'])
            call('paint3d.material', action='fill', name='Shell', baseColor=[.18, .35, .39],
                 metallic=.32, roughness=.38, height=.5)
            call('paint3d.pom', enabled=True, heightMap=shell, scale=.012, minSteps=8, maxSteps=48)
            call('paint3d.camera', preset='front', distance=2.7)
            for x, mode, angle in [(.4, 'mesh', 25), (-.4, 'projected', 0)]:
                call('decal.add', path=badge['native'], mode=mode, name=mode.title(), center=[x,0,-.87],
                     normal=[x,0,-.92], width=.73, height=.73, depth=.49, rotation=angle)
            call('document.save', path=str(dest/'DecalLab.sx3d'))
            print(call('paint3d.export_unreal', folder=str(dest/'Unreal')))
            assert not cli('shaderixel.shader_errors', {})['failed']

        run_instance(build, work, image, mock, args.backend, 'free', 1024, create)


if __name__ == '__main__':
    main()
