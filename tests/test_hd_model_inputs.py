"""Resolution and format contracts for developer-supplied model inputs."""
import gzip
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest

from PIL import Image

import arsenal_blend
import land_battleship
import obj_model
import salvo_model
import texfile
import texfile_accel


class ModelInputs(unittest.TestCase):
    def test_independent_dimensions_and_channel_order(self):
        with TemporaryDirectory() as tmp:
            folder = Path(tmp)
            for kind, width in [('d', 4096), ('n', 2048), ('mrec', 1024)]:
                Image.new('RGB', (width, 64), (80, 115, 192)).save(folder / f'm101_{kind}.raw', 'PNG')
            arsenal_blend._maps(folder, 'm101')
            with Image.open(folder / 'm101_df.jpg') as colour:
                self.assertEqual(colour.size, (4096, 64))
            with Image.open(folder / 'm101_nm.png') as normal:
                self.assertEqual(normal.size, (2048, 64))
                self.assertEqual(normal.getpixel((0, 0)), (80, 115, 192))
            surface = salvo_model._image(folder, 'm101_rml.png')
            self.assertEqual(surface.width, 1024)
            self.assertEqual(tuple(surface.rgba[:4]), (115, 80, 0, 255))

    def test_compressed_obj_preserves_vertices(self):
        with TemporaryDirectory() as tmp:
            obj = Path(tmp) / 'm101.obj'
            obj.write_bytes(b'o wing\nv 0.12345678 0 0\nv 0 1 0\nv 0 0 1\nf 1 2 3\n')
            packed = obj.with_suffix('.obj.gz')
            packed.write_bytes(gzip.compress(obj.read_bytes()))
            original = obj_model.read_obj(str(obj))
            restored = obj_model.read_obj(str(packed))
            self.assertEqual(original.positions, restored.positions)
            self.assertEqual(original.objects, restored.objects)

    def test_preserve_bc1_top_and_generate_mips(self):
        image = texfile.Image(4096, 32, bytearray((45, 90, 130, 255)) * (4096 * 32))
        source = texfile_accel.dxt1_dds(image)
        encoded = land_battleship._encoded_albedo(SimpleNamespace(texture=source), None)
        info = texfile.dds_info(encoded)
        self.assertEqual((info.width, info.height, info.mips), (4096, 32, 13))
        end = 128 + texfile.level_size(info, info.width, info.height)
        self.assertEqual(encoded[128:end], source[128:end])
