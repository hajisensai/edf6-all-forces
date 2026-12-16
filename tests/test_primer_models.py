"""Exercise the generated geometry without requiring a local game archive."""
import unittest

import numpy as np

import centipede_model
import dragonfly_model
import procmesh
import moth_model
import insect_skin


class PrimerModels(unittest.TestCase):
    def test_skin_and_vertex_frames(self):
        models = [(m.__name__,m.parts(),len(m.BONE)) for m in (dragonfly_model,centipede_model)]
        models += [(k,moth_model.parts(k),len(moth_model.joints(k))) for k in ('hawkmoth','emperor')]
        for name, parts, bones in models:
            for part in parts:
                with self.subTest(model=name, material=part.material):
                    self.assertIn(part.material, range(len(insect_skin.PALETTE['emperor'])))
                    self.assertTrue(np.all((np.asarray(part.uv)>=0)&(np.asarray(part.uv)<=1)))
                    self.assertEqual(len(part.pos), len(part.skin))
                    self.assertEqual(len(part.pos), len(part.uv))
                    for skin in part.skin:
                        self.assertAlmostEqual(sum(weight for _, weight in skin), 1.)
                        self.assertTrue(all(0 <= bone < bones and weight > 0
                                            for bone, weight in skin))
                    vertices = np.asarray(part.pos, dtype=np.float32)
                    with np.errstate(all='raise'):
                        for frame in procmesh.frames(vertices, np.asarray(part.tris)):
                            self.assertTrue(np.isfinite(frame).all())
                            np.testing.assert_allclose(np.linalg.norm(frame, axis=1), 1., atol=1e-5)
