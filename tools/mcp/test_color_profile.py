"""An image in another color space than sRGB keeps its profile when it is exported (PNG, JPEG, 16-bit TIFF).

python tools/mcp/test_color_profile.py <app folder> [--vulkan] [--keep folder]
Runs in a private instance, without mouse or keyboard input.
"""
import argparse
from pathlib import Path
import sys
import tempfile
import time

import numpy as np
from PIL import Image, ImageCms

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/'sdk/examples'))
import paint3d_batch  # noqa: E402


def profile(size=0):
    """A valid RGB profile under another name than sRGB (which the editor takes for its own space)."""
    data = ImageCms.ImageCmsProfile(ImageCms.createProfile('sRGB')).tobytes()
    for name in (b'sRGB', 'sRGB'.encode('utf-16-be'), 'sRGB'.encode('utf-16-le')):
        data = data.replace(name, name.replace(b's', b'x'))
    data += bytes(i*7 % 251 for i in range(max(0, size-len(data))))
    return len(data).to_bytes(4, 'big')+data[4:]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('app', type=Path)
    parser.add_argument('--vulkan', action='store_true')
    parser.add_argument('--keep', type=Path)
    args = parser.parse_args()
    root = (args.keep or Path(tempfile.mkdtemp(prefix='color-profile-')))
    root.mkdir(parents=True, exist_ok=True)
    root = root.resolve()
    worker = paint3d_batch.Worker(args.app.resolve(), Path(tempfile.mkdtemp(prefix='profile-profile-')), vulkan=args.vulkan)
    worker.deadline = time.monotonic()+200
    call = worker.invoke
    failures = []
    pixels = np.dstack([np.tile(np.arange(64, dtype=np.uint8)*4, (48, 1)), np.full((48, 64), 90, np.uint8), np.full((48, 64), 200, np.uint8)])

    def check(what, ok, detail=''):
        print('ok  ' if ok else 'FAIL', what, detail, flush=True)
        if not ok:
            failures.append(what)

    try:
        while not worker.descriptor.is_file():
            time.sleep(.1)
        # Without a profile, a small one, and one too long for a single JPEG segment.
        for name, icc in (('none', b''), ('small', profile()), ('long', profile(150000))):
            source = root/f'{name}.png'
            Image.fromarray(pixels).save(source, **({'icc_profile': icc} if icc else {}))
            call('document.open', path=str(source))
            for extension in ('png', 'jpg', 'tif'):
                out = root/f'{name}_out.{extension}'
                out.unlink(missing_ok=True)
                try:
                    call('document.save', path=str(out))
                except RuntimeError as error:
                    check(f'{name}, {extension}', False, str(error)[:160])
                    continue
                with Image.open(out) as image:
                    image.load()
                    kept = image.info.get('icc_profile', b'') or b''
                    shown = np.asarray(image.convert('RGB'), float)
                check(f'{name}, {extension}: profile', kept == icc, f'{len(kept)} bytes, {len(icc)} expected')
                difference = np.abs(shown-pixels).max() if shown.shape == pixels.shape else shown.shape
                check(f'{name}, {extension}: pixels', shown.shape == pixels.shape and difference <= (12 if extension == 'jpg' else 1), str(difference))
    finally:
        worker.close()
    print('FAILED: '+', '.join(failures) if failures else 'PASS')
    return 1 if failures else 0


if __name__ == '__main__':
    raise SystemExit(main())
