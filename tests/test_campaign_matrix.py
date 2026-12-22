import sys
from pathlib import Path
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'tools'))
import campaign_matrix as m


class MatrixTest(unittest.TestCase):
    def test_counts(self):
        self.assertEqual([m.scale_count(10,n) for n in range(1,9)], [10,10,10,10,12,14,16,18])
        self.assertEqual(m.scale_count(3,5),4)

    def test_plan(self):
        tasks = list(m.plan(['example'],True))
        self.assertEqual(len(set(tasks)),185)
        self.assertEqual(len([t for t in tasks if t[1]=='npc']),5)
        self.assertEqual(len(list(m.plan(range(203),False))),447)

    def test_intent(self):
        easy = dict(pack=0,number=2)
        hard = dict(pack=0,number=147)
        a,b = (m.band(meta,'solo','hard','regular') for meta in [easy,hard])
        self.assertGreater(a[0],b[1])
        self.assertEqual(m.judge(dict(friend=25,draw=0),100,a),'harder')
        self.assertEqual(m.judge(dict(friend=25,draw=0),100,b),'in_band')
        self.assertEqual(m.judge(dict(friend=98,draw=0),100,b),'easier')
        self.assertEqual(m.judge(dict(friend=98,draw=0),100,a),'in_band')
        self.assertEqual(m.judge(dict(friend=0,draw=80),100,a),'timeout')
        self.assertEqual(m.judge(dict(friend=0,draw=0),2,a),'uncertain')

    def test_simultaneous_outcome_is_not_timeout(self):
        result = dict(friend=0,draw=1,unresolved=0)
        self.assertEqual(m.judge(result,2,(.55,.85)),'uncertain')
        result['unresolved'] = 1
        self.assertEqual(m.judge(result,2,(.55,.85)),'timeout')

    def test_bounds(self):
        for pack,(_,size) in enumerate(m.cr.PACKS):
            for i in range(1,size+1):
                for diff in m.DIFF:
                    for skill in m.SKILLS:
                        lo,hi = m.band(dict(pack=pack,number=i),'net8',diff,skill)
                        self.assertTrue(0<=lo<hi<=1)


if __name__=='__main__':
    unittest.main()
