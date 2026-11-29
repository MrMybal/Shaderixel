"""Check the rembg boundary without weights, network access or a Python installation change."""
import importlib.util
import os
from pathlib import Path
import sys
import tempfile
import types
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('shaderixel_segment', ROOT/'tools/ai/segment.py')
segment = importlib.util.module_from_spec(spec)
spec.loader.exec_module(segment)


class SharedPath(unittest.TestCase):
    def test_exact_path_without_download_or_copy(self):
        observed = []

        class ISNet:
            @classmethod
            def name(cls):
                return 'isnet-general-use'

            @classmethod
            def download_models(cls, *args, **kwargs):
                raise AssertionError('the original download path must never be called')

            def __init__(self, name, options):
                observed.append(self.download_models())

        modules = {
            'onnxruntime': types.SimpleNamespace(SessionOptions=lambda: types.SimpleNamespace()),
            'rembg': types.ModuleType('rembg'),
            'rembg.sessions': types.SimpleNamespace(sessions_class=[ISNet]),
        }
        with tempfile.TemporaryDirectory(prefix='shaderixel-shared-') as directory:
            path = Path(directory)/'shared modèle.onnx'
            path.write_bytes(b'fictitious weights')
            before = path.read_bytes()
            with patch.dict(sys.modules, modules), patch.dict(os.environ, {}, clear=True):
                session = segment.shared_session(str(path))
                self.assertIsInstance(session, ISNet)
                self.assertEqual(observed, [str(path)])
                with self.assertRaises(ValueError):
                    segment.shared_session('relative.onnx')
                self.assertEqual(path.read_bytes(), before)
            self.assertEqual(list(Path(directory).iterdir()), [path])

    def test_model_path_is_required(self):
        with patch.object(sys, 'argv', ['segment.py', 'in.png', 'out.png']):
            self.assertEqual(segment.main(), 2)


if __name__ == '__main__':
    unittest.main()
