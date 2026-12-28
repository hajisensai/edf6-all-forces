"""Positive and deliberately corrupted Unit Lab journeys. No installed game required."""
from pathlib import Path
import math
import sys
import unittest

sys.path.insert(0,str(Path(__file__).resolve().parent/'autopilot'))
from streamworld_journey_analyze import analyze  # noqa: E402


def sample(distance=1000000,angle=0,projectile=False):
    """Synthetic epochs with 4 km samples and native-sized coordinate windows."""
    ux,uz = math.cos(math.radians(angle)),math.sin(math.radians(angle))
    settings = (f'SWRUN straight start dist={distance} speed=8000 alt=110 shiftat=24576 x=-252.000 z=225.000 '
                'epoch=0 half=65636 engage=0 hit=0 landing_v=2 reserve=0 pressure=0 projectiles=0 seam=0 '
                f'angle={angle} dir_x={ux:.9f} dir_z={uz:.9f} return=1 roundsync=0 journey=1')
    body = 'roots=1 original=1 retained=1 gone=0 outside=0 players=1 others=0 complete=1 traveller=1'
    lines = [settings, f'SWJOURNEY begin epoch=0 {body} half=65636']
    epoch = count = ox = oz = 0

    def point(t,s):
        nonlocal epoch,count,ox,oz
        x,z = -252+s*ux,225+s*uz
        if max(abs(x-ox),abs(z-oz))>24576:
            epoch += 1
            tx,tz = round(x/1024)*1024,round(z/1024)*1024
            active = int(projectile and epoch==1)
            shots = 3 if active else 0
            lines.extend([f'SWJOURNEY shift epoch={epoch} {body} worlds=2 added=124 moving=20 groups=1 fixed=0 shots={shots} '
                          f'anchor_room=63588 body_room=64611 flight_room={61000 if active else 65636} '
                          f'protected={61000 if active else 63588} half=65636',
                          f'SWFLIGHT epoch={epoch} seen={shots} inside={shots} margin=60900 horizon_ms=33.333',
                          f'SWMOTION epoch={epoch} world=0 slots=8192 moving=21 listed=20 unlisted=0 no_owner=1 no_wrapper=0 '
                          'stale=0 unknown=0 bad=0 old_out=0 exits=0 room=64612 box_room=64611',
                          f'SWMOTION epoch={epoch} world=1 slots=0 moving=0 listed=0 unlisted=0 no_owner=0 no_wrapper=0 '
                          'stale=0 unknown=0 bad=0 old_out=0 exits=0 room=inf box_room=inf'])
            if active:
                lines.append(f'SWSWEEP epoch={epoch} checked=3 integrated=1 curve=1 special=1 unknown=0 translated=3 '
                             'duplicates=0 history_mm=0.003 span_mm=0.003 detached=1 detached_moved=1 shared=0')
            lines.extend([f'SWPRECISION epoch={epoch} blocks=0 moved=1 measured=21 lost=0 native_mm=0.000000 '
                          'projection_mm=0.123456 second_out=0',
                          f'SWORIGIN epoch={epoch} from=({ox},{oz}) to=({tx},{tz}) player=({x:.3f},50,{z:.3f}) '
                          f'now=({x:.3f},50,{z:.3f}) objects=1 rounds={shots} out=0 late=0 unresolved=0 '
                          f'flight_checked={shots} flight_out=0 flight_mm=0.0045'])
            ox,oz = tx,tz
        lines.append(f'SWLINE t={t:.2f} s={s:.1f} x={x:.3f} y=50 z={z:.3f} put_x={x:.3f} put_z={z:.3f} '
                     f'lx={x-ox:.1f} lz={z-oz:.1f} epoch={epoch} ray=1.0001 surf=1.0000 pool=1 live=95')
        count += 1

    length = distance//4000
    target_x,target_z = -252+distance*ux,225+distance*uz
    for i in range(1,length):
        point(i*.5,i*4000)
    lines.append('SWJOURNEY observe ms=50000 hit=0 home=0')
    for i in range(200):
        point(length*.5+i*.25,distance)
    contact = 'SWLAND raw=1 stable_ms=2000 waited_ms=0 pool=1 ray=1.0001 gap=0.0800'
    lines.extend([contact,f'SWLINE landed ground=1 x={target_x:.3f} z={target_z:.3f} y=1.0801 surf=1',
                  f'SWRETURN start epoch={epoch} x={target_x:.3f} z={target_z:.3f} length={distance:.3f} '
                  f'dir_x={ux:.9f} dir_z={uz:.9f} speed=8000.000'])
    for i in range(1,length):
        point(length*.5+50+i*.5,distance-i*4000)
    lines.append('SWJOURNEY observe ms=3000 hit=0 home=1')
    for i in range(12):
        point(length+50+i*.25,0)
    lines.extend([contact,'SWLINE landed ground=1 x=-252 z=225 y=1.0801 surf=1',
                  f'SWJOURNEY home epoch={epoch} {body} half=65636',
                  f'SWRETURN done epoch={epoch} x=-252 z=225 origin_x={ox} origin_z={oz} gap=0',
                  f'SWRUN straight done flown={distance} shifts={epoch} epoch={epoch} samples={count+1} returned={distance}'])
    return '\n'.join(lines)


def with_standby(trace):
    rows=[]
    for line in trace.splitlines():
        if line.startswith('SWPRECISION epoch='):
            epoch=int(line.split('epoch=')[1].split()[0])
            if epoch<=3:
                for i in range(18):
                    slot=303+i
                    identity=0x1000000+slot
                    rows.append(f'SWDORM item epoch={epoch} world=0 slot={slot} id={identity} flags=0x20082 '
                                f'filter=0x8426 shape=2 link=0 hero=1 motion={i+2} part={i} mode=1 enabled=1 '
                                f'wrapper=1 users=1 joined=0 next={identity} status=1 speed=0.000000 '
                                'pose=(0,0.88790,0) centre=(0,0.88413,-0.03458) '
                                'box=(0.22,1.03,0.1,-0.17,-0.22,0.73) previous=1 empty=0 exits=0')
            rows.extend([f'SWDORM before epoch={epoch} world=0 slots=4096 motions=4096 fixed=18 inactive=18 '
                         'self=18 single=18 shared=0 active_motion=0 hero=18 no_owner=0 predicted_out=0 '
                         'parts=18 matched=18 verified=18 part_out=0 verified_out=0 fallen=0',
                         f'SWDORM after epoch={epoch} world=0 same=18 reused=0 activated=0 changed=0 actual_out=0 '
                         'motion_changed=0 box_changed=0 previous_changed=0 pose_mm=0.000000 motion_mm=0.000000',
                         f'SWSTANDBY epoch={epoch} eligible=18 matched=18 kept=18 activated=0 conflict=0 '
                         'pose_mm=0.000000 code=0x0'])
        rows.append(line)
    return '\n'.join(rows)


class JourneyTests(unittest.TestCase):
    def test_complete_routes(self):
        for distance,angle in [(1000000,0),(2000000,270),(5000000,225)]:
            report=analyze(sample(distance,angle),distance,angle)
            self.assertFalse(report['problems'])
            self.assertEqual(report['total_metres'],distance*2)
            self.assertEqual(report['physics']['moving_bodies'],report['shifts']*21)
            self.assertEqual(report['roster']['minimum_retained'],1)
            self.assertEqual(report['pool_hits'],report['checked'])
            self.assertFalse(report['flights']['observed'])
            self.assertEqual(report['observed_s'],49.75)

    def test_failure_preserves_independent_measurements(self):
        source=sample()
        label='SWORIGIN outside: 18 bodies, the first 303 flags=0x20082'
        trace=source.replace('SWPRECISION epoch=1 ',label+'\nSWPRECISION epoch=1 ',1)
        trace=trace.replace(' out=0 late=0',' out=18 late=0',3)
        report=analyze(trace,1000000,0)
        self.assertTrue(report['problems'])
        self.assertEqual(report['total_metres'],2000000.)
        self.assertEqual(report['physics']['outside_epochs'],3)
        self.assertEqual(report['physics']['maximum_outside_bodies'],18)
        self.assertEqual(report['physics']['first_outside_epoch'],1)
        self.assertEqual(report['physics']['first_outside_slot'],303)
        self.assertEqual(report['physics']['first_outside_flags'],'20082')
        self.assertGreater(report['pool_hits'],0)
        self.assertEqual(len(report['landings']),2)
        self.assertEqual(report['roster']['maximum_outside'],0)
        # A raw warning alone fails even if aggregate counters claim zero.
        self.assertTrue(analyze(trace.replace(' out=18 ',' out=0 '),1000000,0)['problems'])
        self.assertTrue(analyze(trace.replace(label,''),1000000,0)['problems'])

    def test_missing_or_mixed_evidence_fails(self):
        source=sample()
        self.assertTrue(analyze('',1000000,0)['problems'])
        self.assertTrue(analyze(source,1000000,90)['problems'])
        self.assertTrue(analyze(source,2000000,0)['problems'])
        for a,b in [('journey=1','journey=0'),('engage=0','engage=1'),('roots=1','roots=0'),
                    ('retained=1','retained=0'),('traveller=1','traveller=0'),('others=0','others=1'),
                    ('SWJOURNEY home','SWBACK home'),('SWJOURNEY shift epoch=1 ','missing epoch=1 '),
                    ('world=1 slots=0','world=0 slots=0'),('worlds=2','worlds=1'),
                    ('protected=63588','protected=63590'),('body_room=64611','body_room=2000'),
                    ('seen=0','seen=2'),('measured=21','measured=20'),('second_out=0','second_out=1'),
                    ('lost=0','lost=1'),('projection_mm=0.123456','projection_mm=7.82'),
                    ('native_mm=0.000000','native_mm=0.1'),('exits=0','exits=1'),
                    ('from=(0,0)','from=(0,1024)'),('put_x=3748.000','put_x=3748.100'),
                    ('s=4000.0','s=40000.0'),('ray=1.0001','ray=1.1500'),
                    ('stable_ms=2000','stable_ms=79'),('ms=50000','ms=49000'),
                    ('SWRETURN done','SWWIN hit\nSWRETURN done'),('origin_x=','bad_x='),
                    ('SWLAND raw=1','SWLAND raw=0'),('gap=0.0800','gap=0.2000'),
                    ('ground=1 x=-252','ground=0 x=-252'),('returned=1000000','returned=992000')]:
            self.assertIn(a,source)
            self.assertTrue(analyze(source.replace(a,b,1),1000000,0)['problems'],a)

    def test_standby_requires_full_per_epoch_evidence(self):
        old=sample()
        self.assertFalse(analyze(old,1000000,0)['problems'])
        self.assertTrue(analyze(old,1000000,0,require_standby=True)['problems'])
        trace=with_standby(old)
        result=analyze(trace,1000000,0,require_standby=True)
        self.assertFalse(result['problems'])
        evidence=result['standby']
        self.assertEqual(evidence['verified_epochs'],result['shifts'])
        self.assertEqual(evidence['minimum_kept'],18)
        self.assertEqual(evidence['preserved_observations'],18*result['shifts'])
        self.assertTrue(evidence['declared'] and evidence['required'])
        for a,b in [('SWSTANDBY epoch=1 ', 'missing epoch=1 '),
                    ('SWSTANDBY epoch=2 ', 'SWSTANDBY epoch=1 '),
                    ('SWDORM item epoch=3 ', 'absent epoch=3 '),
                    ('SWDORM before epoch=4 ', 'SWDORM before epoch=5 '),
                    ('SWDORM after epoch=2 ', 'no epoch=2 '),
                    ('kept=18', 'kept=17'),('eligible=18','eligible=19'),
                    ('code=0x0','code=0x6EC230'),('conflict=0','conflict=1'),
                    ('activated=0','activated=1'),('pose_mm=0.000000 code','pose_mm=0.003 code'),
                    ('shared=0 active_motion','shared=1 active_motion'),('part_out=0','part_out=18'),
                    ('predicted_out=0','predicted_out=18'),('actual_out=0','actual_out=18'),
                    ('part=0 mode=1','part=0 mode=4'),('previous_changed=0','previous_changed=1'),
                    ('motion=2 part=0','motion=3 part=0'),('wrapper=1 users=1','wrapper=0 users=1'),
                    ('next=16777519','next=33554735'),('status=1 speed=0','status=0 speed=0'),
                    ('pose=(0,','pose=(51000,'),('part=1 mode=1','part=0 mode=1'),
                    ('flags=0x20082','flags=0x2008A'),('out=0 late=0','out=18 late=0')]:
            self.assertIn(a,trace)
            bad=analyze(trace.replace(a,b,1),1000000,0)
            self.assertTrue(bad['problems'],a)
            self.assertEqual(bad['total_metres'],2000000.)
        # Explicitly announcing the new path is binding even without
        # any individual standby records or an external strict flag.
        self.assertTrue(analyze(old.replace('journey=1','journey=1 standby=1'),1000000,0)['problems'])

    def test_active_projectiles_require_both_endpoints(self):
        trace=sample(projectile=True)
        score=analyze(trace,1000000,0)
        self.assertFalse(score['problems'])
        self.assertTrue(score['flights']['observed'])
        self.assertEqual(score['flights']['checked'],3)
        for a,b in [('translated=3','translated=2'),('history_mm=0.003','history_mm=8'),
                    ('flight_out=0','flight_out=1'),('detached_moved=1','detached_moved=0'),
                    ('unknown=0 translated','unknown=1 translated'),('SWSWEEP epoch=1','gone epoch=1')]:
            self.assertTrue(analyze(trace.replace(a,b,1),1000000,0)['problems'],a)


if __name__=='__main__':
    unittest.main()
