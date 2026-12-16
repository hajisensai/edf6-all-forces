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

    def test_release_bundle_round_trip_and_path_guard(self):
        import zipfile
        import model_bundle
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            data = b'v 1.0 2.0 3.0\n' * 8192
            (root / 'mesh.obj').write_bytes(data)
            with zipfile.ZipFile(root / 'outer.zip', 'w') as z:
                model_bundle.write(z, [(root / 'mesh.obj', 'models/fixture/mesh.obj')])
            with zipfile.ZipFile(root / 'outer.zip') as z:
                packed = z.extract('models/fixture.afmodels', root)
            decoded = Path(model_bundle.unpack(packed))
            self.assertEqual((decoded / 'mesh.obj').read_bytes(), data)
            with zipfile.ZipFile(root / 'bad.afmodels', 'w') as z:
                z.writestr('../outside', data)
            with self.assertRaises(ValueError):
                model_bundle.unpack(root / 'bad.afmodels')

    def test_lab_is_empty_and_resource_hashes_match(self):
        import combined_arms_mission as lab
        import hashlib
        row = lab.lab_row()
        files = lab.lab_files()
        self.assertNotIn(b'CreateEnemy', files[lab.LAB_SCRIPT])
        self.assertIn(b'CreatePlayer("player")', files[lab.LAB_SCRIPT])
        for rel, data in files.items():
            self.assertEqual(row['sha'][Path(rel).name], hashlib.sha256(data).hexdigest())
