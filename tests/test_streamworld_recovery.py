# Strict passive knockdown evidence, independent of any installed mission.
from pathlib import Path
import sys
import unittest

sys.path.insert(0,str(Path(__file__).resolve().parent/'autopilot'))
from streamworld_recovery_run import analyze  # noqa: E402


PILOT = '''CYCLE armed: leave and enter again 1 times
CYCLE 0/1 entered: the mission runs (row 5)
CYCLE result=2 ABORT
CYCLE 1/1 left: Result_Offline skipped
CYCLE done: left and entered again 1 times'''


def line(tag,t,down):
    return (f'[01:00:01.100] SWRECOVER {tag} ms={t} same=1 verified=18 mode1={0 if down else 18} '
            f'mode4={18 if down else 0} joined={18 if down else 0} queued=0 instances={0 if down else 18} '
            f'fallen={int(down)} support={int(not down)} hp={500 if tag=="ready" else 380} max=500 '
            'loss=120 hit_ms=1001 down_ms=1020 active_steps=7 moving_steps=4 speed=3.5 relative_m=0.048 '
            'standing_steps=20 stable_ms=325')


class RecoveryTest(unittest.TestCase):
    def test_controls(self):
        rows = [line('ready',1,False),line('fallen',1020,True),line('motion',1080,True),
                line('rising',2500,False),line('recovered',2825,False),
                '[01:00:01.500] PERFCOMBAT frames=30 enemies=2 rounds_player=0 enemy_hits=1']
        text='\n'.join(rows)
        self.assertTrue(analyze(text,PILOT)['verified'])
        for good,bad in [('same=1','same=0'),('verified=18','verified=17'),('mode4=18','mode4=17'),
                         ('queued=0','queued=1'),('moving_steps=4','moving_steps=1'),('relative_m=0.048','relative_m=0'),
                         ('stable_ms=325','stable_ms=110'),('max=500','max=700'),('hp=380','hp=500'),
                         ('rounds_player=0','rounds_player=1'),('enemy_hits=1','enemy_hits=0'),
                         ('[01:00:01.500]','[01:00:10.500]'),('SWRECOVER rising','other rising')]:
            self.assertFalse(analyze(text.replace(good,bad,1 if good=="max=500" else -1),PILOT)['verified'],good)
        self.assertFalse(analyze(text,PILOT.replace('ABORT','CLEAR'))['verified'])
        self.assertFalse(analyze(text,PILOT.replace('Result_Offline skipped','not verified'))['verified'])
        self.assertFalse(analyze(text+'\nSWRECOVER incomplete reason=identity',PILOT)['verified'])


if __name__=='__main__':
    unittest.main()
