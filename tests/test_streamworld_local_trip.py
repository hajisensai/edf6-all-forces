"""Exercise both native departures, the empty ledger and both replays without launching a game."""
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0,str(Path(__file__).resolve().parent/'autopilot'))
import streamworld_local_trip as trip  # noqa: E402

INFO = dict(buildings=268,groups=21,roads=1085,wet=12638,hash='B8A784C724B488E8')
IDENT = '2305843013507612672'
HOME = 'SWPROP Earth survey=AF_PLACE_EARTHLOCAL buildings=268 props=268 fars=21 blocks=4 spill=0.000 distance=0.0'
READY = 'SWPROP ready block=(-1,0) props=108 singles=108 fars=0 skipped=0 failed=0 own_bodies=204'


def floor(x,z):
    return (f'STREAMWORLD under the player ({x}, {z}): ray 490.9800 (a pool block) sample 490.9841 surface 490.9805: '
            "ray-sample -0.0041 ray-surface -0.0005 (half a step 0.0305); the player's feet 490.9782")


def trace():
    rows = ['STREAMWORLD OSM roads=1085 wet=12638 hash=B8A784C724B488E8',HOME,READY,floor(-251.74,224.76),
            f'SWPTEST survey target={IDENT} model=bd_earthlocal_m1_0_0042 survey=4096 distance=302.3',
            f'SWPTEST destroyed id={IDENT} block=(-1,0) group=2 flag=1 gr=0 hull=8',
            f'SWPROP fell id={IDENT} block=(-1,0) obstacle=1',
            f'SWPROP state id={IDENT} kind=3 hp=0.0 parts=0x0 seq=1']
    for k in range(2):
        rows.extend([f'SWBATTLE {trip.LEGS[k*2]} to (6768.0,11.1,6768.0)',
                     'SWPROP Earth leaving=4096 entering=0 blocks=2 states=1',
                     'SWPROP gone block=(-1,0) items=32 ms=1 own_bodies=0 stuck=0',
                     'SWPROP gone block=(0,0) items=61 ms=1 own_bodies=0 stuck=0',
                     'SWPROP Earth active=0 props=0 previous=268 states=1 ground_blocks=27 worker_index_ms=1.04 activate_us=19.4',
                     f'SWPTEST empty id={IDENT} survey=0 blocks=0 jobs=0 retired=0 left=0 state_destroyed=1'])
        if not k:
            rows.append(floor(6768.,6768.))
        rows.extend([f'SWBATTLE {trip.LEGS[2*k+1]} to (-251.7,-3.7,224.8)',HOME,
                     'SWPROP Earth leaving=0 entering=4096 blocks=0 states=1',
                     'SWPROP Earth active=4096 props=268 previous=0 states=1 ground_blocks=28 worker_index_ms=2.11 activate_us=24.8',
                     READY])
        if k:
            rows.append('SWBATTLE over')
        rows.extend([floor(-251.7,224.9),f'SWPROP replay id={IDENT} block=(-1,0) destroyed=1 none=1'])
    return '\n'.join(rows)+'\n'


class LocalTrip(unittest.TestCase):
    def test_two_physical_visits(self):
        r = trip.analyze_trip(trace(),INFO)
        self.assertEqual(r['problems'],[])
        self.assertEqual([item['destination'] for item in r['transitions']],[0,4096,0,4096])
        self.assertEqual(len(r['damage']['replays']),2)
        self.assertEqual(r['damage']['away_observations'],2)
        self.assertEqual(len(r['ground']),4)

    def test_refuses_incomplete_native_evidence(self):
        text = trace()
        for old,new in [('wet=12638','wet=120'),('buildings=268','buildings=267'),('fars=21','fars=18'),
                        ('(6768.0,11.1','(4720.0,11.1'),('SWBATTLE quick back','absent'),('local_m1_','foreign_'),
                        ('survey=4096','survey=7'),('distance=302.3','distance=350'),('flag=1','flag=0'),
                        ('SWPROP fell','ignored'),('kind=3','kind=2'),('gone block=(-1,0)','gone block=(2,3)'),
                        ('own_bodies=0','own_bodies=1'),('entering=0','entering=7'),('props=0 previous=268','props=1 previous=268'),
                        ('blocks=2 states=1','blocks=3 states=1'),('jobs=0','jobs=1'),('retired=0','retired=1'),
                        ('state_destroyed=1','state_destroyed=0'),('left=0','left=2'),('ground_blocks=28','ground_blocks=0'),
                        ('SWPTEST empty','ignored'),('SWPROP replay','ignored'),('destroyed=1 none=1','destroyed=0 none=0'),
                        ('failed=0','failed=1'),('a pool block','not a pool block'),('ray 490.9800','ray 490.6800'),
                        ('feet 490.9782','feet 421.0'),('SWBATTLE over','unfinished')]:
            with self.subTest(old=old):
                self.assertIn(old,text)
                self.assertTrue(trip.analyze_trip(text.replace(old,new,1),INFO)['problems'])
        for old in ('empty id=', 'replay id=', 'destroyed id=', 'fell id=', 'state id='):
            changed = text.replace(old+IDENT,old+str(int(IDENT)+1),1)
            self.assertTrue(trip.analyze_trip(changed,INFO)['problems'],old)
        self.assertTrue(trip.analyze_trip(text.rsplit('SWPROP replay',1)[0],INFO)['problems'])
        self.assertTrue(trip.analyze_trip(text.replace(IDENT,str(int(IDENT)+268)),INFO)['problems'])

    def test_real_driver_command_order_with_delayed_final_replay(self):
        text = trace()
        commands = []
        def strike():
            commands.append('strike')
        def read():
            return text.encode()
        with patch.object(trip.time,'sleep'):
            r = trip.travel(commands.append,read,lambda:True,180,strike,INFO)
        self.assertEqual(r['problems'],[])
        self.assertEqual(commands,['status','strike','away','status','status','status'])

    def test_no_shot_when_local_catalogue_or_session_is_missing(self):
        with self.assertRaises(ValueError):
            trip.travel(self.fail,self.fail,self.fail,180,self.fail,{})
        with self.assertRaises(RuntimeError):
            trip.travel(self.fail,self.fail,lambda:False,180,self.fail,INFO)
        with self.assertRaises(RuntimeError):
            trip.travel(self.fail,lambda:b'SWPTEST survey refused',lambda:True,180,self.fail,INFO)


if __name__=='__main__':
    unittest.main()
