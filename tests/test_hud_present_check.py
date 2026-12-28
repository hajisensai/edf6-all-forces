"""The overlay has to survive the final resolve, with all three readouts."""
import unittest

from hud_present_check import assess, regions


TARGET = ("FLIP HUD samples installed=1\n"
          "FLIP HUD allocate extent=3840x2160 samples=8/4294967295 format=28\n"
          "FLIP HUD refresh extent=3840x2160 samples=8/4294967295 format=28\n")
DIRECT = ("PRESENT12 direct 3840x2160 source_samples=8 format=28 status=00000000 active\n"
          "PRESENT12 direct frames=5 ring_waits=0\n")
FLIP = "FLIP resolved 3840x2160 MSAA 8 to presentation buffer\n"
GOOD = [dict(visible=True) for _ in range(3)]


class Display:
    size = (1280, 720)
    mode = 'RGBA'

    def __init__(self, missing=None):
        self.missing = missing

    def load(self):
        return self

    def __getitem__(self, xy):
        x, y = xy
        if x > 1140 and y < 20 and self.missing != 'radar':
            return 15, 225, 25, 255
        if x < 40 and y > 685 and self.missing != 'armour':
            return 30, 185, 35, 255
        if 500 < x < 620 and y > 700 and self.missing != 'weapon':
            return 5, 205, 210, 255
        return 185, 185, 185, 255


class TestHud(unittest.TestCase):
    def test_three_regions(self):
        self.assertTrue(regions(Display())['visible'])
        for region in ('radar', 'armour', 'weapon'):
            evidence = regions(Display(region))
            self.assertFalse(evidence['visible'])
            self.assertEqual(evidence[region], 0)

    def test_actual_chain(self):
        self.assertTrue(assess(TARGET + DIRECT, GOOD)['verified'])
        self.assertTrue(assess(TARGET + FLIP, GOOD, direct=False)['verified'])
        self.assertFalse(assess(TARGET + FLIP, GOOD)['verified'])
        self.assertFalse(assess(TARGET + FLIP + DIRECT, GOOD, direct=False)['verified'])

    def test_stale_or_empty(self):
        for text in (TARGET + DIRECT.replace('frames=5', 'frames=0'),
                     TARGET.replace('allocate', 'missing') + DIRECT,
                     TARGET.replace('samples=8/', 'samples=1/') + DIRECT,
                     TARGET + DIRECT.replace('format=28', 'format=24'),
                     TARGET + DIRECT.replace('3840x2160', '2560x1440'),
                     TARGET + DIRECT + 'PRESENT12 submission failed'):
            self.assertFalse(assess(text, GOOD)['verified'], text)
        self.assertFalse(assess(TARGET + DIRECT, GOOD[:2])['verified'])
        self.assertFalse(assess(TARGET + DIRECT, GOOD + [dict(visible=False)])['verified'])


if __name__ == '__main__':
    unittest.main()
