"""Exercise the generated geometry without requiring a local game archive."""
import unittest

import numpy as np

import centipede_model
import dragonfly_model
import procmesh


class PrimerModels(unittest.TestCase):
    def test_skin_and_vertex_frames(self):
        for model in (dragonfly_model, centipede_model):
            for part in model.parts():
                with self.subTest(model=model.__name__, material=part.material, tint=part.tint):
                    self.assertEqual(len(part.pos), len(part.skin))
                    self.assertEqual(len(part.pos), len(part.uv))
                    for skin in part.skin:
                        self.assertAlmostEqual(sum(weight for _, weight in skin), 1.)
                        self.assertTrue(all(0 <= bone < len(model.BONE) and weight > 0
                                            for bone, weight in skin))
                    vertices = np.asarray(part.pos, dtype=np.float32)
                    with np.errstate(all='raise'):
                        for frame in procmesh.frames(vertices, np.asarray(part.tris)):
                            self.assertTrue(np.isfinite(frame).all())
                            np.testing.assert_allclose(np.linalg.norm(frame, axis=1), 1., atol=1e-5)
