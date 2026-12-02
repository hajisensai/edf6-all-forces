"""A jet model's box and bounds (pylib/jet_models.py model_box / model_bounds) are measured once per model made, not once
per jet SGO that asks (vcobjects.jet_sgo): the test range's checks made each jet SGO several times and every one walked
all of its model's vertices twice (about a minute of every reinstall, 2026-12-02). A model put in place of the made one
(tools/make_jets.py, make_c130.py, make_helicarrier.py fill _MODELS_MADE) is measured again. No game: the model is a
stand-in and the vertex walk is counted."""
from __future__ import annotations

import sys
import unittest

import jet_models


class Game:
    root = ''


class ExtentsOnce(unittest.TestCase):
    def setUp(self) -> None:
        self.saved = jet_models.bind_positions
        self.walks: list[object] = []

        def bind_positions(md, bones=None):  # noqa: ANN001, ANN202
            self.walks.append(md)
            return md.points

        jet_models.bind_positions = bind_positions
        self.game = Game()

    def tearDown(self) -> None:
        jet_models.bind_positions = self.saved
        for table in (jet_models._MODELS_MADE, jet_models._EXTENTS):
            for key in [k for k in table if k[0] == id(self.game)]:
                del table[key]

    def model(self, size: float) -> object:
        md = type('Md', (), {})()
        md.points = [(-size, 0.0, -1.0), (size, 2.0, 1.0)]
        jet_models._MODELS_MADE[(id(self.game), 'TEST.MRAB')] = md
        return md

    def test_measured_once_per_model(self) -> None:
        md = self.model(3.0)
        box = jet_models.model_box(self.game, 'TEST.MRAB')
        self.assertEqual(box, jet_models.rigid_box(md.points, None))
        box[0][0] = 99.0                                     # a caller's copy: not the memo's
        self.assertEqual(jet_models.model_box(self.game, 'TEST.MRAB'), jet_models.rigid_box(md.points, None))
        self.assertEqual(jet_models.model_bounds(self.game, 'TEST.MRAB'), ((-3.0, 0.0, -1.0), (3.0, 2.0, 1.0)))
        self.assertEqual(self.walks, [md])

    def test_a_model_put_in_its_place_is_measured_again(self) -> None:
        self.model(3.0)
        jet_models.model_box(self.game, 'TEST.MRAB')
        other = self.model(5.0)
        self.assertEqual(jet_models.model_bounds(self.game, 'TEST.MRAB'), ((-5.0, 0.0, -1.0), (5.0, 2.0, 1.0)))
        self.assertIs(self.walks[-1], other)
        self.assertEqual(len(self.walks), 2)


if __name__ == '__main__':
    sys.exit(0 if unittest.main(exit=False).result.wasSuccessful() else 1)
