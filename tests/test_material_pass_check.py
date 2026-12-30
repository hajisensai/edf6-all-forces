"""Publication evidence is independent of registration and diagnostic replay."""
import unittest

from material_pass_check import review


def targets(mask):
    return [f"FIELDCOLOR12 MRT slot={i} format={fmt} 64x32 shared=1"
            for i, fmt in enumerate((26, 26, 10, 34, 10, 26, 26)) if mask & (1 << i)]


PLANT = [
    "PLANT12 installed=1 offlineOnly=1 survey=0 privateDepth=1 sharedColour=1",
    "MATERIAL12 shaders=1 layouts=1 requested=1F surfaces=1", *targets(0x1f),
    "PLANT12 survey=15F227 pass=2 generation=3 calls=1 withGrid=1 samples=1 indices=84 vs=0DDFBB26 "
    "ps=47AD7F91 gs=1 sys=1 wind=1 volume=2/2 bound=1/1 dims=48x48 topo=5 ib=57+0/131060/0 pred=0 status=observed",
    "PLANT12 bindings=15F227 pass=2 cb=608/64/64 ps=608/0/64/0 gs=608/24672 vs0=33280/416/80",
    "PLANT12 targets=15F227 pass=2 mrt=26/26/10/34/10/26/26/0 depth=40/39/0/64x32/1 z=1/1/4/0",
    "PLANT12 proof=15F227 pass=2 generation=3 n=1 extent=64x32 slice=0 mrt=5 volume=2/2 indices=84 "
    "compared=65536 changed=27/27 different=0/0 first=0,0/00000000/00000000 approved=1 status=proof hr=00000000",
    "PLANT12 draw=15F227 pass=2 generation=3 calls=1 native=0 proof=1 fallback=0 approved=1 withGrid=1 uploads=1 "
    "direct=0 extra=0 indices=0 extent=64x32 slice=0 mrt=5 bytes=59448 status=proof hr=00000000",
    "PLANT12 draw=15F227 pass=2 generation=3 calls=2 native=1 proof=1 fallback=0 approved=1 withGrid=2 uploads=1 "
    "direct=1 extra=0 indices=84 extent=64x32 slice=0 mrt=5 bytes=59448 status=active hr=00000000",
    "RCOV ops frame=1 part=1 data=15F227.1.3.1,15F227.7.3.1,15F227.0.1.1,",
]
MARKS = [
    "MARKS12 installed=1 verified=1 offlineOnly=1 survey=0 ordered=1",
    "MATERIAL12 shaders=1 layouts=1 requested=6F surfaces=1", *targets(0x6f),
    "MARKS12 survey=6 generation=3 calls=1 indices=35 vs=782A3258 ps=5631F0B2 layout=1 topo=5 "
    "vb=24+0/576 ib=57+0/70 cb=608/64/608/272 gs=0 pred=0",
    *[f"MARKS12 input=6 slot={i} kind=4 format={fmt}/{fmt} extent=64x32 layers=1 mips=1 shared=0"
      for i, fmt in enumerate((10, 71, 77, 71, 71, 41))],
    "MARKS12 targets=6 formats=26/26/10/34/0/26/26/0 shared=6F depth=40/39/0/64x32 z=1/0/5/0",
    "MARKS12 proof generation=3 list=1 draws=7 recorded=7 original=7 executed=7 profiles=40 inputs=05 "
    "extent=64x32 compared=57344 changed=16 different=1 slots=1 first=0/14,4 "
    "approved=1 status=proof hr=00000000 rounded=1 unsafe=0 visibility=0 maxSteps=1",
    "MARKS12 draw generation=3 lists=1 calls=7 native=0 proof=7 fallback=0 extra=0 profiles=00 last=0/7 "
    "recorded=7 inputs=05 textures=4 bytes=1320 status=proof hr=00000000",
    "MARKS12 draw generation=3 lists=2 calls=10 native=3 proof=7 fallback=0 extra=0 profiles=40 last=3/3 "
    "recorded=3 inputs=05 textures=4 bytes=560 status=active hr=00000000",
    "MARKS12 observed generation=3 groups=2 calls=10 last=3 longest=7 splash=0 projected=0 snow=0 rain=0 bullet=10 "
    "explosion=0 unknown=0",
    "RCOV ops frame=5 part=1 data=2D47C0.0.1.7,2D47C0.7.3.7,2D47C0.1.3.3,",
]


def audit(rows):
    return review("\n".join("[14:32:30.078] " + row for row in rows))


class MaterialCheck(unittest.TestCase):
    def test_publication(self):
        a, b = audit(PLANT), audit(MARKS)
        self.assertTrue(a["verified"], a["problems"])
        self.assertTrue(b["verified"], b["problems"])
        self.assertEqual(a["plant"]["native_profiles"], ["15F227"])
        self.assertEqual(a["marks"]["state"], "unobserved")
        self.assertEqual(b["marks"]["native_profiles"], [6])
        self.assertEqual(b["marks"]["unobserved"], [0, 1, 2, 3, 7])
        self.assertFalse(b["complete"])
        self.assertEqual(b["coverage"]["2D47C0"]["native"], 3)
        self.assertTrue(b["marks"]["sampled"])
        self.assertTrue(audit(MARKS[:-1])["verified"])
        both = [PLANT[0], MARKS[0], PLANT[1].replace("1F", "7F"), *targets(0x7f), *PLANT[7:], *MARKS[8:]]
        result = audit(both)
        self.assertTrue(result["verified"], result["problems"])
        self.assertEqual(result["plant"]["native"], 1)
        self.assertEqual(result["marks"]["native"], 3)

    def test_shared_registrations_not_shared_images_or_tickets(self):
        header = '\n'.join(MARKS[:2])+'\n'
        body = '\n'.join(MARKS[2:])+'\n'
        newer = body.replace('generation=3','generation=4')
        first = header+'STREAMWORLD map A: launch\n'+body+'STREAMWORLD map A: reload\n'
        result = review(first+newer, ('marks',))
        self.assertTrue(result['verified'],result)
        self.assertEqual([s['marks']['native'] for s in result['scopes']],[3,3])
        missing = review(first,('marks',))
        self.assertFalse(missing['verified'])
        self.assertEqual(missing['scopes'][1]['state'],'unobserved')
        self.assertEqual(missing['marks']['native'],0)
        self.assertIn('missing native material publication for marks',missing['scopes'][1]['problems'])
        for broken in (body,newer.replace('generation=4','generation=2'),header+newer,
                       '\n'.join(newer.splitlines()[6:]),newer.replace('layout=1','layout=0'),
                       newer.replace('visibility=0','visibility=15')):
            self.assertFalse(review(first+broken,('marks',))['verified'],broken)
        self.assertFalse(review(first+newer,('plant','marks'))['verified'])

    def test_inputs_and_programs(self):
        for rows, original, bad in [
            (PLANT, "bound=1/1", "bound=1/0"),
            (PLANT, "volume=2/2", "volume=2/0"),
            (PLANT, "vs0=33280/416/80", "vs0=320/416/80"),
            (PLANT, "ps=47AD7F91", "ps=FFFFFFFF"),
            (PLANT, "privateDepth=1", "privateDepth=0"),
            (MARKS, "slot=0 kind=4 format=10/10", "slot=0 kind=4 format=41/41"),
            (MARKS, "slot=5 kind=4 format=41/41 extent=64x32", "slot=5 kind=4 format=41/41 extent=63x32"),
            (MARKS, "layout=1", "layout=0"),
            (MARKS, "inputs=05", "inputs=03"),
            (MARKS, "cb=608/64/608/272", "cb=608/64/608/256"),
            (MARKS, "inputs=05", "inputs=05 inputs=05"),
            (MARKS, "ordered=1", "ordered=0"),
        ]:
            with self.subTest(original=original, bad=bad):
                text = "\n".join(rows)
                self.assertIn(original, text)
                self.assertFalse(review(text.replace(original, bad))["verified"])

    def test_outputs(self):
        for rows, original, bad in [
            (PLANT, "changed=27/27", "changed=0/0"),
            (PLANT, "different=0/0", "different=0/1"),
            (PLANT, "compared=65536", "compared=65535"),
            (PLANT, "direct=1", "direct=0"),
            (MARKS, "formats=26/26/10/34/0", "formats=26/26/10/34/10"),
            (MARKS, "z=1/0/5/0", "z=1/1/5/0"),
            (MARKS, "shared=6F", "shared=4F"),
            (MARKS, "slot=6 format=26 64x32 shared=1", "slot=6 format=26 64x32 shared=0"),
            (MARKS, "compared=57344", "compared=65536"),
            (MARKS, "visibility=0", "visibility=1"),
            (MARKS, "maxSteps=1", "maxSteps=2"),
            (MARKS, "slots=1", "slots=40"),
            (MARKS, "unsafe=0", "unsafe=1"),
            (MARKS, "original=7", "original=6"),
            (MARKS, "profiles=40 last", "profiles=42 last"),
            (MARKS, "last=3/3", "last=3/4"),
            (MARKS, "native=3", "native=4"),
            (MARKS, "2D47C0.1.3.3", "2D47C0.7.3.3"),
            (MARKS, "lists=2 calls=10", "lists=2 calls=11"),
        ]:
            with self.subTest(original=original, bad=bad):
                text = "\n".join(rows)
                self.assertIn(original, text)
                self.assertFalse(review(text.replace(original, bad))["verified"])

    def test_proof_alone_and_generation(self):
        self.assertFalse(review("")["verified"])
        self.assertFalse(audit(MARKS[:-3])["verified"])
        self.assertFalse(audit(PLANT[:-2])["verified"])
        text = "\n".join(MARKS).replace("generation=3 lists=2", "generation=4 lists=2")
        self.assertFalse(review(text)["verified"])
        text = "\n".join(PLANT).replace("generation=3 calls=2", "generation=5 calls=2")
        self.assertFalse(review(text)["verified"])
        self.assertFalse(audit([line for line in MARKS if "slot=5 kind" not in line])["verified"])


if __name__ == "__main__":
    unittest.main()
