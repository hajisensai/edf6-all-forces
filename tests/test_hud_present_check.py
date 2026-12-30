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

    def __init__(self, missing=None, infantry=False):
        self.infantry = infantry
        self.missing = missing

    def load(self):
        return self

    def __getitem__(self, xy):
        x, y = xy
        if x > 1140 and y < 20 and self.missing != 'radar':
            return 15, 225, 25, 255
        if 50 <= (x - 640)**2 + (y - 360)**2 <= 144 and self.missing != 'reticle':
            return (234, 15, 18, 255) if self.infantry else (240, 240, 240, 255)
        if self.infantry:
            if x < 440 and y < 100 and self.missing != 'armour':
                return 30, 185, 35, 255
            if x > 1100 and y > 555 and self.missing != 'weapon':
                return 20, 211, 50, 255
            return 55, 60, 59, 255
        if x < 40 and y > 685 and self.missing != 'armour':
            return 30, 185, 35, 255
        if 500 < x < 620 and y > 700 and self.missing != 'weapon':
            return 5, 205, 210, 255
        return 185, 185, 185, 255


class TestHud(unittest.TestCase):
    def test_both_layouts(self):
        for layout in ('tank', 'infantry'):
            infantry = layout == 'infantry'
            self.assertTrue(regions(Display(infantry=infantry), layout)['visible'])
            self.assertFalse(regions(Display(infantry=not infantry), layout)['visible'])
            for region in ('radar', 'armour', 'weapon', 'reticle'):
                evidence = regions(Display(region, infantry), layout)
                self.assertFalse(evidence['visible'])
                self.assertEqual(evidence[region], 0)

    def test_wide_broken_rifle_sight(self):
        class Rifle(Display):
            def __getitem__(self, xy):
                x, y = xy[0]-640, xy[1]-360
                if self.red(x, y, x*x+y*y):
                    return 228, 6, 10, 255
                return super().__getitem__(xy)
        fixture = Rifle(missing='reticle', infantry=True)
        for r in (54, 68, 94):
            fixture.red = lambda x, y, d: (r-1)**2 <= d <= (r+1)**2 and min(abs(x), abs(y)) > 10
            self.assertTrue(regions(fixture, 'infantry')['visible'])
            self.assertFalse(regions(fixture, 'tank')['visible'])
        # No fourth quadrant, or a broad patch of red instead of a ring.
        fixture.red = lambda x, y, d: 66**2 <= d <= 68**2 and (x < 0 or y < 0)
        self.assertFalse(regions(fixture, 'infantry')['visible'])
        fixture.red = lambda x, y, d: 48**2 <= d <= 94**2
        self.assertFalse(regions(fixture, 'infantry')['visible'])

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
