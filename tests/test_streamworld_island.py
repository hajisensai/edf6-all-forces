"""No game or installation is required."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0,str(Path(__file__).resolve().parent/'autopilot'))
from streamworld_island_analyze import _dispatch,_residence,analyze


DETAIL=('SWISLAND ray epoch=34 fired=33 serial=1 step=101 age=1 team=0 source=(1000,0) cell=(1000,0) '
        'filter=13 offered=2 allowed=2 all=2885681153 original=2902458370 selected=2902458370 '
        'visited=3 excluded=2 actor=1 fixed=0 same=1 error_mm=0.0000')
CASE='\n'.join(('SWRUN straight start dist=516000 engage=1 hit=0',
                'SWISLAND begin offline=1 read_only=1 epoch=33 thread=22',
                'SWORIGIN epoch=34',DETAIL,'SWRUN straight done flown=516000',
                'SWISLAND done steps=3 casts=3 source=3 stale=0 lost=0 skipped=0 unsupported=0 rays=1 empty=0 '
                'original=1 matched=1 mismatch=0 actors=1 fixed=0 occluded=1 other_cell=0 faults=0 '
                'born=1 unbound=0 changed=0 other_epoch=1'))


class Islands(unittest.TestCase):
    def test_positive(self):
        result=analyze(CASE,require_crossing=True,require_actor=True)
        self.assertEqual(result['problems'],[])
        self.assertEqual(result['crossed_hits'],1)
        self.assertTrue(result['verified'])

    def test_negatives(self):
        for x,y in [('hit=0','hit=1'),('offline=1','offline=0'),('SWORIGIN epoch=34',''),
                    ('read_only=1','read_only=0'),('age=1','age=-1'),('actor=1','actor=0'),
                    ('allowed=2','allowed=3'),('excluded=2','excluded=3'),('same=1','same=0'),
                    ('error_mm=0.0000','error_mm=2.1'),('2902458370','4294967295'),
                    ('selected=2902458370','selected=2885681153'),('filter=13','filter=13 filter=11'),
                    ('faults=0','faults=1'),('source=(1000,0)',''),('original=1','original=0'),
                    ('other_epoch=1','other_epoch=0'),('born=1','born=0'),('changed=0','changed=1'),
                    ('mismatch=0','mismatch=1'),('SWISLAND done','ignored'),('SWISLAND begin','ignored'),
                    ('SWRUN straight done','missing'),(DETAIL,''),(DETAIL,DETAIL+'\n'+DETAIL)]:
            with self.subTest(field=x):
                self.assertFalse(analyze(CASE.replace(x,y),require_crossing=True,require_actor=True)['verified'])

    def test_before_reset(self):
        contact=('SWISLAND contact epoch=34 fired=33 serial=1 step=101 age=1 team=2 target_team=1 '
                 'source=(1000,0) cell=(1000,0) filter=11 id=2902458370 ray=0 original=1')
        evidence=CASE.replace('thread=22','thread=22 witness=1').replace(DETAIL,contact+'\n'+DETAIL)
        evidence+=' before_shape=1 before_reset=0 contacts=1 crossed_contacts=1 missing=0 unobserved_empty=2 peak=33'
        result=analyze(evidence,require_contact=True)
        self.assertTrue(result['verified'],result)
        self.assertEqual(result['registered_contacts'],1)
        for old,new in [(contact,''),(contact,contact+'\n'+contact),('crossed_contacts=1','crossed_contacts=0'),
                        ('before_shape=1','before_shape=0'),('missing=0','missing=1'),('id=2902458370','id=4294967295')]:
            self.assertFalse(analyze(evidence.replace(old,new),require_contact=True)['verified'])
        self.assertFalse(analyze(evidence+'\nSWISLAND gap serial=2')['verified'])

    def test_reinforcement(self):
        event=('SWISLAND arrival epoch=34 fired=33 serial=1 step=101 age=1 team=0 target_team=1 '
               'source=(1000,0) cell=(1000,0) filter=11 id=2902458370 ray=0 original=0')
        p=CASE.replace('thread=22','thread=22 witness=1 late=1').replace(DETAIL,event+'\n'+DETAIL)
        p+=' before_shape=1 before_reset=0 contacts=0 crossed_contacts=0 missing=0 unobserved_empty=0 peak=1'
        p+=' recordings=2 offered_hits=2 registered=1 arrivals=1 crossed_arrivals=1'
        result=analyze(p,require_arrival=True)
        self.assertTrue(result['verified'],result)
        self.assertEqual(result['reinforcement_hits'],1)
        self.assertEqual(result['registered_contacts'],0)
        self.assertFalse(analyze(p,require_contact=True)['verified'])
        for old,new in ((event,''),(event,event+'\n'+event),('arrival epoch','contact epoch'),
                        ('original=0','original=1'),('registered=1','registered=0'),
                        ('recordings=2','recordings=1'),('offered_hits=2','offered_hits=0'),
                        ('crossed_arrivals=1','crossed_arrivals=0'),('late=1','late=0')):
            with self.subTest(name=old):
                self.assertFalse(analyze(p.replace(old,new),require_arrival=True)['verified'])

    def test_partition(self):
        event=DETAIL+' domains=2 domain_hits=2 ties=1 destination=(999,0) routed=2902458370 exact=1'
        p=CASE.replace('thread=22','thread=22 targeted=1 witness=1 partition=1').replace(DETAIL,event)
        p+=' before_shape=1 before_reset=0 contacts=0 crossed_contacts=0 missing=0 unobserved_empty=0 peak=2'
        p+=' routed=1 groups=2 candidates=2 group_hits=2 multi=1 multi_hits=1 foreign=1 away=1 ties=1 route_errors=0'
        result=analyze(p,require_partition=True)
        self.assertTrue(result['verified'],result)
        self.assertEqual(result['multi_domain_hits'],1)
        self.assertEqual(result['foreign_hits'],1)
        self.assertFalse(analyze(CASE,require_partition=True)['verified'])
        for old,new in (('destination=(999,0)',''),('domain_hits=2','domain_hits=3'),
                        ('route_errors=0','route_errors=1'),('multi_hits=1','multi_hits=0'),
                        ('routed=2902458370','routed=2885681153'),('exact=1','exact=0'),
                        ('groups=2','groups=1'),('routed=1','routed=0'),('candidates=2','candidates=1'),
                        ('ties=1','ties=2'),('foreign=1','foreign=0'),('away=1','away=0'),
                        ('targeted=1','targeted=0'),('partition=1','partition=0')):
            with self.subTest(name=old):
                self.assertFalse(analyze(p.replace(old,new),require_partition=True)['verified'])

    def test_directory(self):
        physical='SWORIGIN epoch=34 from=(0,0) to=(1024,0)'
        primary=('SWISLAND_DIR epoch=34 world=0 slots=8192 added=5 inactive=3 fixed=2 boxes=1 empty=0 '
                 'linked=3 unlisted=0 independent=1 anonymous=1 bad=0 layers=7 masks=7 checked=5 '
                 'overlap=0 groups=2 handoffs=1 reach=2048.0000 status=0 complete=1')
        accessory=('SWISLAND_DIR epoch=34 world=1 slots=0 added=0 inactive=0 fixed=0 boxes=0 empty=0 '
                   'linked=0 unlisted=0 independent=0 anonymous=0 bad=0 layers=0 masks=0 checked=0 '
                   'overlap=0 groups=0 handoffs=0 reach=0.0000 status=0 complete=1')
        census='SWMOTION epoch=34 world=0 slots=8192 roots=4 moving=3 boxes=1 listed=2'
        other='SWMOTION epoch=34 world=1 slots=0 roots=4 moving=0 boxes=0 listed=0'
        report='\n'.join((primary,accessory,census,other,physical,'SWORIGIN epoch=35 from=(1024,0) to=(1024,0)'))
        p=CASE.replace('thread=22','thread=22 directory=1').replace('SWORIGIN epoch=34',report)
        result=analyze(p,require_directory=True)
        self.assertTrue(result['verified'],result)
        self.assertEqual(result['directory'],dict(translations=1,observations=2,max_groups=2,inspected=5,handoffs=1))
        self.assertFalse(analyze(CASE,require_directory=True)['verified'])
        for old,new in ((primary,''),(accessory,''),(census,''),(other,''),(primary,primary+'\n'+primary),
                        ('directory=1','directory=0'),('checked=5','checked=4'),('masks=7','masks=6'),
                        ('bad=0','bad=1'),('slots=8192','slots=7'),('anonymous=1','anonymous=0'),
                        ('moving=3','moving=2'),('listed=2','listed=4'),('status=0','status=1'),
                        ('2048.0000','259172.0010'),('groups=2','groups=5'),('groups=2','groups=1'),
                        ('overlap=0','overlap=1'),('complete=1','complete=0'),('from=(0,0)','from=(1024,0)')):
            with self.subTest(old=old):
                self.assertFalse(analyze(p.replace(old,new),require_directory=True)['verified'])

        survey=('SWISLAND_CAST epoch=34 groups=2 sites=2 issued=4 crossing=2 candidates=7 hits=4 misses=0 '
                'mismatch=0 failed=0 shared=1 longest=516000.0000 error_mm=0.0000 ms=1.2000')
        run=p.replace('directory=1','directory=1 casts=1').replace(primary,survey+'\n'+primary)
        result=analyze(run,require_casts=True)
        self.assertTrue(result['verified'],result)
        self.assertEqual(result['world_casts']['crossing'],2)
        tree=survey+' rows=10 nodes=28 visits=6 routed=7 missed=0'
        indexed=run.replace('directory=1','directory=1 trees=1').replace(survey,tree)
        audit=analyze(indexed,require_casts=True,require_trees=True)
        self.assertTrue(audit['verified'],audit)
        self.assertEqual(audit['world_casts']['routed_ids'],7)
        component=('SWPROJECTION epoch=34 sample=4 full=2902458370 selected=2902458370 key=1201 other_key=1201 '
                   'material=77 other_material=77 tag=15 other_tag=15 flags=2 other_flags=2 normal=1 axes=1 '
                   't=1064304640 u=1064304641 competitor=4294967295 next=1073741824 '
                   'sx=3363510272 sy=0 sz=0 ex=1216079872 ey=0 ez=0 bx=1213988864 by=0 bz=0 '
                   'px=1214019584 py=0 pz=0 qx=1214019586 qy=0 qz=0 nx=3212836864 ny=0 nz=0 '
                   'c0=1065353216 c1=0 c2=0 c3=0 c4=1065353216 c5=0 c6=0 c7=0 c8=1065353216 '
                   'error_mm=31.250000 bound_mm=108.856201 clear=1 accepted=1')
        listed=tree.replace('error_mm=0.0000','error_mm=31.2500')+' strict=3 over2=1 projected=1'
        measured=indexed.replace('trees=1','trees=1 projection=1').replace(tree,component+'\n'+listed)
        tested=analyze(measured,require_trees=True)
        self.assertTrue(tested['verified'],tested)
        self.assertEqual(tested['world_casts']['strict_hits'],3)
        self.assertEqual(tested['world_casts']['projected_hits'],1)
        self.assertEqual(tested['world_casts']['over_2mm'],1)
        for old,new in ((component,''),(component,component+'\n'+component),('projection=1','projection=0'),
                        ('other_key=1201','other_key=1200'),('strict=3','strict=4'),('over2=1','over2=0'),
                        ('other_material=77','other_material=74'),('u=1064304641','u=1064304642'),
                        ('bound_mm=108.856201','bound_mm=109.000000'),('qx=1214019586','qx=1214019590'),
                        ('normal=1','normal=0'),('nx=3212836864','nx=0'),('axes=1','axes=0'),
                        ('other_flags=2','other_flags=4'),('other_tag=15','other_tag=17'),('c4=1065353216','c4=0'),
                        ('competitor=4294967295 next=1073741824','competitor=2902458372 next=1064304642')):
            with self.subTest(projection=old):
                self.assertFalse(analyze(measured.replace(old,new),require_trees=True)['verified'])
        self.assertFalse(analyze(run,require_trees=True)['verified'])
        for old,new in (('rows=10','rows=15'),('nodes=28','nodes=1'),('visits=6','visits=5'),
                        ('routed=7','routed=6'),('missed=0','missed=1'),('trees=1','trees=0')):
            with self.subTest(tree=old):
                self.assertFalse(analyze(indexed.replace(old,new),require_trees=True)['verified'])
        self.assertFalse(analyze(p,require_casts=True)['verified'])
        for old,new in ((survey,''),(survey,survey+'\n'+survey),('groups=2 sites','groups=3 sites'),
                        ('sites=2','sites=0'),('candidates=7','candidates=5'),('shared=1','shared=0'),
                        ('failed=0','failed=1'),('crossing=2','crossing=1'),('hits=4','hits=3'),
                        ('issued=4','issued=3'),('516000.0000','0.0000'),('error_mm=0.0000','error_mm=2.1')):
            with self.subTest(old=old):
                self.assertFalse(analyze(run.replace(old,new),require_casts=True)['verified'])

        prepare=('SWTRANSFER prepare epoch=34 groups=2 actors=2 original=1 bodies=3 moved=1 active=1 '
                 'unbound=0 rounds=1 ready=1')
        apply=('SWTRANSFER apply epoch=34 groups=2 actors=2 original=1 bodies=3 moved=1 rounds=1 actor_faults=0 '
               'body_faults=0 pose_faults=0 velocity_faults=0 shot_faults=0 published=1')
        cast='SWTRANSFER cast epoch=34 fired=33 serial=1 step=101 group=1 witness=2902458370 ids=2 carried=1'
        total=('SWTRANSFER done attempts=1 accepted=1 declined=0 switched=1 decisions=2 owned=2 '
               'dispatched=1 carried=1 fallback=1 wrong=0 clear=1')
        events='\n'.join((prepare,apply,physical+' rounds=2',cast))
        run=p.replace('directory=1','directory=1 transfers=1').replace(physical,events)
        run=run.replace('SWISLAND done ',total+'\nSWISLAND done ')
        result=analyze(run,require_transfers=True)
        self.assertTrue(result['verified'],result)
        self.assertEqual(result['transfers']['carried'],1)
        linked=run.replace('transfers=1','transfers=1 seats=1')
        linked=linked.replace(prepare,'SWBACK s=516000.0 original=1\n'+prepare+
                              ' riders=1 motion=1 unresolved=0 current=0 independent=0 roster=1 retired=0')
        linked=linked.replace(apply,apply+' riders=1 motion=1')
        self.assertEqual(analyze(linked,require_seats=True)['problems'],[])
        for old,new in (('riders=1','riders=0'),('unresolved=0','unresolved=1'),('motion=1','motion=0'),
                        ('current=0','current=1'),('roster=1','roster=2'),('retired=0','retired=1')):
            self.assertFalse(analyze(linked.replace(old,new),require_seats=True)['verified'])
        for old,new in ((prepare,''),(apply,''),(cast,''),(total,''),('ready=1','ready=0'),
                        ('active=1','active=2'),('rounds=2','rounds=0'),('published=1','published=0'),
                        ('actor_faults=0','actor_faults=1'),('velocity_faults=0','velocity_faults=1'),
                        ('shot_faults=0','shot_faults=1'),('switched=1','switched=0'),
                        ('carried=1','carried=0'),('fired=33','fired=34'),('clear=1','clear=0'),
                        ('fallback=1','fallback=0'),(cast,cast+'\n'+cast)):
            with self.subTest(transfer=old):
                self.assertFalse(analyze(run.replace(old,new),require_transfers=True)['verified'])

    def test_delayed(self):
        event='SWBIRTH adopted epoch=34 fired=33 serial=1 step=101 prior=100 age=1 filter=11'
        complete='SWBIRTH done batches=1 seen=2 eligible=2 delayed=2 adopted=1 discarded=1 remaining=0 failed=0 ms=0.1'
        p=CASE.replace('thread=22','thread=22 birth=1').replace(DETAIL,'\n'.join((event,DETAIL,complete)))
        self.assertTrue(analyze(p,require_birth=True)['verified'])
        for old,new in ((event,''),(complete,''),('delayed=2','delayed=1'),('prior=100','prior=101'),
                        ('age=1','age=0'),('remaining=0','remaining=1'),('failed=0','failed=1')):
            self.assertFalse(analyze(p.replace(old,new),require_birth=True)['verified'])

    def test_residence(self):
        publish='SWTRANSFER apply epoch=34 groups=2 published=1'
        sample='SWRESIDE batch epoch=34 groups=2 cells=4 routes=43 fallback=2 players=1 riders=1 physics=1 committed=1'
        total='SWRESIDE done scans=3 shared=1 before=2 dual=3 routes=129 fallback=6 players=3 riders=3 failed=0 stale=0'
        cut='\n'.join(('SWISLAND begin offline=1 dispatch=1',publish,sample,total,'SWISLAND done'))
        issues=[]
        self.assertEqual(_residence(cut,issues,True)['routes'],129)
        self.assertEqual(issues,[])
        for old,new in ((publish,''),(sample,''),(total,''),('committed=1','committed=0'),
                        ('before=2','before=1'),('groups=2 cells','groups=3 cells'),('cells=4','cells=60'),
                        ('riders=3','riders=0'),('players=3','players=0'),('failed=0','failed=1')):
            with self.subTest(old=old):
                bad=[]
                _residence(cut.replace(old,new),bad,True)
                self.assertTrue(bad)

    def test_command_dispatch(self):
        begin='SWDISPATCH installed ray=1 sphere=1 original=1'
        apply='SWTRANSFER apply epoch=34 published=1'
        cast=('SWDISPATCH load epoch=34 serial=1 step=101 group=1 witness=2902458370 sphere=0 '
              'carried=1 source=3 command=2 checked=1')
        sweep=cast.replace('sphere=0','sphere=1').replace('source=3','source=2')
        end=('SWDISPATCH done offers=4 issued=2 loaded=2 ray=1 sphere=1 carried=2 full=1 reduced=1 '
             'removed=1 verified=1 blocked=0 errors=0 changed=0 unclaimed=2 peak=3 pending=0')
        events='\n'.join((begin,'SWISLAND begin offline=1 dispatch=1 read_only=0',apply,
                          cast,sweep,end,'SWISLAND done'))
        issues=[]
        self.assertEqual(_dispatch(events,issues,True)['loaded'],2)
        self.assertFalse(issues)
        for old,new in ((begin,''),(end,''),(apply,''),(sweep,''),(cast,cast+'\n'+cast),
                        ('checked=1','checked=0'),('verified=1','verified=0'),('pending=0','pending=1'),
                        ('source=2','source=3'),('loaded=2','loaded=3'),('changed=0','changed=1'),
                        ('errors=0','errors=1'),('blocked=0','blocked=1')):
            with self.subTest(old=old):
                failures=[]
                _dispatch(events.replace(old,new),failures,True)
                self.assertTrue(failures)
        a=cast.replace('command=2','command=0')+' clear=1'
        b=sweep+' clear=0'
        c=end.replace('removed=1','removed=3')+' empty=1 ground=3 above=3 no_hit=3 extra=0'
        clear=events.replace(cast,a).replace(sweep,b).replace(end,c)
        valid=[]
        self.assertEqual(_dispatch(clear,valid,True,True)['empty'],1)
        self.assertFalse(valid)
        for old,new in (('clear=1','clear=0'),('no_hit=3','no_hit=2'),('ground=3','ground=2'),
                        ('empty=1','empty=2'),('sphere=0','sphere=1')):
            bad=[]
            _dispatch(clear.replace(old,new),bad,True,True)
            self.assertTrue(bad)
        current=('SWDISPATCH transfer epoch=34 token=1 step=101 group=1 witness=2902458370 sphere=1 '
                 'source=2 command=2 first_age=11 current_age=13 checked=1')
        start='SWTRANSFER prepare epoch=34 current=1 ready=1'
        final=end.replace('carried=2','carried=1')+' continued=1'
        rolling=events.replace(sweep,current).replace(apply,start+'\n'+apply).replace(end,final)
        cases=[]
        self.assertEqual(_dispatch(rolling,cases,True,False,True,True)['continued'],1)
        self.assertFalse(cases)
        for old,new in ((start,''),(current,current+'\n'+current),('current_age=13','current_age=10'),
                        ('first_age=11','serial=1 first_age=11'),('token=1','token=2'),
                        ('continued=1','continued=2'),('source=2','source=3')):
            bad=[]
            _dispatch(rolling.replace(old,new),bad,True,False,True,True)
            self.assertTrue(bad)
        self.assertFalse(analyze(CASE,require_dispatch=True)['verified'])
        self.assertFalse(analyze(CASE.replace('read_only=1','read_only=0 dispatch=1'))['verified'])

    def test_sphere(self):
        record=('SWISLAND arrival epoch=34 fired=33 serial=1 step=101 age=1 team=0 target_team=1 '
                'source=(1000,0) cell=(1000,0) filter=11 id=2902458370 ray=0 original=0')
        ball=('SWBALL hit epoch=34 fired=33 serial=1 step=101 source=(1000,0) cell=(1000,0) filter=11 '
              'ids=2 groups=2 original=2902458370 whole=2902458370 selected=2902458370 paired=1 same=1 '
              'radius=0.10000000 error_mm=0.00000')
        summary='SWBALL done recorded=1 invalid=0 expired=0 errors=0 matched=1 mismatch=0 through=1 foreign=0 multi=1 ms=0.05'
        p=CASE.replace('thread=22','thread=22 witness=1 late=1 balls=1').replace(DETAIL,'\n'.join((record,ball,DETAIL,summary)))
        p+=' before_shape=1 before_reset=0 contacts=0 crossed_contacts=0 missing=0 unobserved_empty=0 peak=1'
        p+=' recordings=2 offered_hits=2 registered=1 arrivals=1 crossed_arrivals=1'
        self.assertEqual(analyze(p,require_sweeps=True)['problems'],[])
        self.assertFalse(analyze(CASE,require_sweeps=True)['verified'])
        for old,new in ((ball,''),(ball,ball+'\n'+ball),(record,''),(summary,''),('paired=1','paired=0'),
                        ('whole=2902458370','whole=2902458371'),('ray=0','ray=1'),('radius=0.1','radius=-0.1'),
                        ('groups=2','groups=3'),('expired=0','expired=1'),('through=1','through=0')):
            with self.subTest(name=old):
                self.assertFalse(analyze(p.replace(old,new),require_sweeps=True)['verified'])

    def test_batch(self):
        p=CASE.replace('thread=22','thread=22 witness=1 batch=1').replace('rays=1','rays=3')
        p+=' before_shape=1 before_reset=0 contacts=0 crossed_contacts=0 missing=0 unobserved_empty=1 peak=2'
        p+=' scans=1 scanned=2 empty_seen=1 cleared=1 scan_ms=0.0001 replay_ms=0.0100 peak_ms=0.0050'
        result=analyze(p)
        self.assertTrue(result['verified'],result)
        for old,new in (('scans=1','scans=0'),('scanned=2','scanned=0'),('scans=1','scans=4'),
                        ('peak_ms=0.0050','peak_ms=0.1000'),('scan_ms=0.0001','scan_ms=-0.1'),
                        ('cleared=1','cleared=0'),('empty_seen=1','empty_seen=2'),
                        ('unobserved_empty=1','unobserved_empty=0')):
            with self.subTest(old=old):
                self.assertFalse(analyze(p.replace(old,new))['verified'])

    def test_coverage(self):
        same=CASE.replace('fired=33','fired=34').replace('other_epoch=1','other_epoch=0')
        self.assertTrue(analyze(same)['verified'])
        self.assertFalse(analyze(same,require_crossing=True)['verified'])
        fixed=CASE.replace('actor=1 fixed=0','actor=0 fixed=1').replace('actors=1 fixed=0','actors=0 fixed=1')
        self.assertTrue(analyze(fixed)['verified'])
        self.assertFalse(analyze(fixed,require_actor=True)['verified'])


if __name__=='__main__':
    unittest.main()
