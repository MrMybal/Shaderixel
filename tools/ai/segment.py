"""Subject mask for Shaderixel's Select > Subject.

    python segment.py input.png output_mask.png --model-path <shared ONNX file>

Uses rembg's ISNet session with the exact read-only path resolved by the C++ Hub client.
No model is downloaded, copied, registered or removed here. Exit codes:
0 ok, 2 bad arguments, 3 rembg not installed, 4 failure.
Install: python -m pip install rembg onnxruntime   (onnxruntime-gpu for CUDA)
"""
import sys
import os
from pathlib import Path


def shared_session(model_path):
    """Keep rembg's original preprocessing, inference and mask handling; replace its fetch hook."""
    import onnxruntime as ort
    from rembg.sessions import sessions_class
    path = Path(model_path)
    if not path.is_absolute() or not path.is_file() or path.suffix.lower() != '.onnx':
        raise ValueError('an absolute, existing shared ONNX model path is required')
    base = next((session for session in sessions_class if session.name() == 'isnet-general-use'), None)
    if base is None:
        raise ValueError('this rembg version does not provide isnet-general-use')

    class SharedISNet(base):
        @classmethod
        def download_models(cls, *args, **kwargs):
            # BaseSession passes this path directly to onnxruntime.InferenceSession.
            return str(path)

    options = ort.SessionOptions()
    if 'OMP_NUM_THREADS' in os.environ:
        options.inter_op_num_threads = options.intra_op_num_threads = int(os.environ['OMP_NUM_THREADS'])
    return SharedISNet('isnet-general-use', options)


def main():
    if len(sys.argv) != 5 or sys.argv[3] != '--model-path':
        print('usage: segment.py input.png output_mask.png --model-path <shared ONNX file>')
        return 2
    try:
        from PIL import Image
        from rembg import remove
    except ImportError as e:
        print('missing module:', e)
        return 3
    try:
        session = shared_session(sys.argv[4])
        img = Image.open(sys.argv[1]).convert('RGB')
        mask = remove(img, session=session, only_mask=True, post_process_mask=True)
        mask.convert('L').save(sys.argv[2])
    except Exception as e:  # model download, inference...
        print('segmentation failed:', e)
        return 4
    return 0


if __name__ == '__main__':
    sys.exit(main())
