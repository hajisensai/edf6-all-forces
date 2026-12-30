"""No game required. Separate audited intervals, controller overrides and subsystem totals."""
from __future__ import annotations

from copy import deepcopy
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import native_render_report as report
from test_perf_surface import EDGE_OUTPUT, EDGE_TARGETS, START, TARGETS, VIEW
from render_coverage import environment_digest

BEGIN = 'RCOV begin version=3 goal=1 sites=53 tap=1FFFFFFFFFFFFF owner=0 changed=0 failed=0 thread=4 delayMs=90 waitedMs=92'
OPS = ('RCOV ops frame=1 part=1 data=113EE08.1.9.3,113EE08.0.0.2,'
       '113EE08.1.2.9,1131660.1.7.14,0.4.7.4,0.2.3.3,0.6.0.1,')
PUBLISHED = 'RCOV published frame=1 part=1 data=113EE08.9.37.3,113EE08.2.1.9,'
FRAME = ('RCOV frame id=1 worlds=1 calls=36 rows=7 parts=1 untrusted=0 other=0 spill=0 conflict=0 '
         'credits=2 creditParts=1 badCredit=0')
END = 'RCOV end frames=1 goal=1 reason=complete losses=0 menu=0 otherWorld=0 otherPresent=0 lateOwners=0'


def digest(raw):
    return hashlib.sha256(raw).hexdigest()


def fixture(name='A', *, control=False, edit=None):
    if control:
        operations = ['RCOV ops frame=1 part=1 data=113EE08.0.0.43,10FF5C4.0.1.1,',
                      FRAME.replace('calls=36 rows=7','calls=44 rows=2').replace(
                          'credits=2 creditParts=1','credits=0 creditParts=0')]
    else:
        operations = [OPS,PUBLISHED,FRAME]
    lines = [*START,TARGETS,VIEW,'Scene '+name,BEGIN,*operations,END,
             'UI12 hud summary generation=2 attempted=1800 published=1701 stock=99 refused=0 '
             'indirect=1234 checkedInputs=1000 actualDraws=1294',
             'CLUSTER12 proof generation=3 n=2 lights=1 host=1 native=1',
             'MESH12 coverage pass=0 views=530 native=51237 replayed=71 refused=8']
    raw = ('\r\n'.join(lines)+'\r\n').encode()
    if edit:
        raw = edit(raw)
    target = dict(map=name,mission='range:1',key='EDF6/RANGE')
    active = ('e' if control else 'b')*64
    rec = dict(version=1, log_sha256=digest(raw), engine_sha256='c'*64, before_ini_sha256='9'*64,
               active_ini_sha256=active, expected_ini_sha256=active, environment_sha256='1'*64,
               autopilot_sha256='8'*64, fleet_sha256='d'*64, turret_sha256='5'*64,
               scenes=[dict(length=len(raw),index=0,log_sha256=digest(raw),final_ini_sha256=active)])
    data = dict(ok=True,rc=0,unrestored=[],game_running=False,placed_files_remaining=False,
                ini=['FrameD3D12=0','Debug=1','NativePresent12=1',f'NativeHud12={int(not control)}'],
                active_sha256='a'*64,crew_sha256='a'*64, render_capture=rec, targets=[target],
                fleet=dict(active_sha256='d'*64,sha256='d'*64,restored=True),
                entries=[dict(target=target,problems=[],entered=True)])
    return data,raw


class Audit(unittest.TestCase):
    def test_site_breakdown(self):
        a=report.audit(*fixture())
        self.assertTrue(a['verified'],a['problems'])
        t=a['trace']
        self.assertEqual(t['totals']['native12'], 23)
        self.assertEqual(t['totals']['by_path']['Native12'],26)
        self.assertEqual(t['totals']['replaced_inputs'],38)
        self.assertEqual(t['chain_api'],14)
        self.assertEqual(t['missing_original_counts'],0)
        self.assertEqual(t['support11'],8)
        at=next(s for s in t['sites'] if s['rva']=='0x113EE08')
        self.assertEqual([at[k] for k in ('host_frames','game11','peak_host','native12','indirect')],[1,2,2,9,3])
        self.assertEqual(at['state'],'mixed')
        self.assertTrue(any(s['state']=='unobserved' for s in t['sites']))
        latest={s['label']:s for s in a['latest_counters']}
        self.assertEqual(latest['MESH12 coverage pass=0']['replayed'],71)
        self.assertEqual(latest['UI12 hud summary']['stock'],99)
        self.assertNotIn('CLUSTER12 proof',latest)
        self.assertEqual(t['totals']['game11'],2)

    def test_independent_control(self):
        a=report.audit(*fixture())
        b=report.audit(*fixture(control=True))
        matched=report.compare(a,b)
        self.assertTrue(matched['matched'],matched['problems'])
        self.assertEqual(matched['control_game11'],44)
        self.assertEqual({s['rva']:s['input_delta'] for s in matched['sites']},{'0x10FF5C4':-1,'0x113EE08':-3})
        self.assertFalse(report.compare(a,a)['matched'])
        for key in ['scene','env','differentBase','differentNonRender','foreignFleet','foreignPilot','foreignEngine']:
            data,raw=fixture('X' if key=='scene' else 'A',control=True)
            cap=data['render_capture']
            if key=='env':cap['environment_sha256']='e'*64
            if key=='differentBase':cap['before_ini_sha256']='b'*64
            if key=='differentNonRender':data['ini'].append('TerrainDestruction=0')
            if key=='foreignFleet':data['fleet']['sha256']=data['fleet']['active_sha256']=cap['fleet_sha256']='7'*64
            if key=='foreignPilot':cap['autopilot_sha256']='e'*64
            if key=='foreignEngine':cap['engine_sha256']='f'*64
            q=report.compare(a,report.audit(data,raw))
            self.assertFalse(q['matched'],key)
            self.assertNotIn('sites',q)

    def test_profile_binding(self):
        a=report.audit(*fixture())
        b=report.audit(*fixture('B'))
        self.assertTrue(report.summary([a,b])['verified'])
        for issue in ('builds','profile_sha256'):
            c=deepcopy(b)
            if issue=='builds': c['identity']['builds']['crew']='8'*64
            else:c['identity'][issue]='a'*64
            self.assertFalse(report.summary([a,c])['verified'])
        self.assertFalse(report.summary([a,a])['verified'])
        with self.assertRaises(ValueError):
            report.summary([a,b],[a])

    def test_capture_corruption(self):
        for field in ('log_sha256','engine_sha256','active_ini_sha256','expected_ini_sha256',
                      'before_ini_sha256','fleet_sha256','autopilot_sha256','environment_sha256'):
            m,r=fixture()
            m['render_capture'][field]=''
            self.assertFalse(report.audit(m,r)['verified'],field)
        for field,value in (('placed_files_remaining', True),('unrestored',['a']),('rc',1),
                            ('game_running',True),('ok',False),('active_sha256','7'*64),('lifecycle_problems',['stale'])):
            m,r=fixture()
            m[field]=value
            self.assertFalse(report.audit(m,r)['verified'],field)
        for field,value in (('log_sha256','1'*64),('final_ini_sha256','d'*64),('index',2),('length',-1)):
            m,r=fixture()
            m['render_capture']['scenes'][0][field]=value
            self.assertFalse(report.audit(m,r)['verified'],field)
        m,r=fixture()
        del m['render_capture']
        self.assertFalse(report.audit(m,r)['verified'])
        m,r=fixture()
        m['ini'].append('FrameD3D12=1')
        self.assertFalse(report.audit(m,r)['verified'])

    def test_holes_do_not_establish_replacement(self):
        for a,b in ((b'badCredit=0',b'badCredit=1'),(b'losses=0',b'losses=1'),
                    (b'tap=1FFFFFFFFFFFFF owner=0 changed=0',b'tap=1FFFFFFFFFFFFE owner=0 changed=1'),
                    (b'.37.3,',b'.37.1,'),
                    (b'source_samples=8',b'source_samples=1'),(b'other=0',b'other=21'),
                    (b'worlds=1',b'worlds=2'),(b'lateOwners=0',b'lateOwners=1')):
            observed=report.audit(*fixture(edit=lambda s:s.replace(a,b)))
            self.assertFalse(observed['verified'],(a,b))

    def test_multiscene_split(self):
        m,r=fixture()
        r2=b'MESH12 coverage pass=0 views=1 native=12 replayed=991 refused=0\r\n'
        m['targets'].append(dict(map='other',mission='range:8'))
        m['entries'].append(dict(target=m['targets'][1],problems=[],entered=True))
        m['render_capture']['log_sha256']=digest(r+r2)
        m['render_capture']['scenes'].append(dict(length=len(r2),index=1,log_sha256=digest(r2),final_ini_sha256='b'*64))
        observed=report.audit(m,r+r2)
        self.assertTrue(observed['verified'])
        self.assertEqual(observed['identity']['map'],'A')
        self.assertEqual(next(r for r in observed['latest_counters'] if 'MESH12 coverage' in r['label'])['replayed'],71)
        cut=r.index(b'RCOV end')
        for name,pair in enumerate((r[:cut],r[cut:]+r2)):
            m['render_capture']['scenes'][name].update(length=len(pair),log_sha256=digest(pair))
        self.assertFalse(report.audit(m,r+r2)['verified'])

    def test_runtime_switches_are_bound_without_secrets(self):
        a={'EDF6_UI12':'native','EDF6_UI12_HUD':'1','OTHER':'not part of render profile'}
        self.assertEqual(environment_digest(a),environment_digest(dict(a,OTHER='changed')))
        for key in ('EDF6_INSTANCE12_PASS','EDF6_UI12_TRAILS','EDF6_RENDER_COVERAGE_DELAY_MS','EDF6_MEASURE_SURFACE',
                    'EDF6_EFS12','EDF6_PARTICLE_RING','EDF6_WIND_WINDOW_PROBE','EDF6_SW_ISLANDS'):
            self.assertNotEqual(environment_digest(a),environment_digest({**a,key:'1'}))

    def test_temporary_scene_files_are_bound_by_content(self):
        def traced(name='A', control=False, library='a', descriptor='b', **flags):
            meta,raw=fixture(name,control=control)
            assets=dict(active=True,restored=True,receipt='f'*64,
                        files={'MAP/AF_FRINGE.PROPS':library*64,'MAP/'+name+'.STREAM':descriptor*64})
            meta['render_assets']={**assets,**flags}
            return report.audit(meta,raw)
        base=traced()
        self.assertTrue(report.compare(base,traced(control=True))['matched'])
        self.assertFalse(report.compare(base,traced(control=True,descriptor='c'))['matched'])
        self.assertTrue(report.summary([base,traced('B',descriptor='c')])['verified'])
        self.assertFalse(report.summary([base,traced('B',library='d')])['verified'])
        for wrong in (dict(active=False),dict(restored=False),dict(receipt=None),dict(files={}),dict(files={'x':''})):
            self.assertFalse(traced(**wrong)['verified'])

    def test_no_capture_is_not_a_zero_frame(self):
        metadata,_=fixture()
        metadata.update(ok=False,entries=[])
        metadata['render_capture']['scenes']=[]
        raw=b'PRESENT12 direct 2944x1080 source_samples=8 format=28 status=00000000 active'
        metadata['render_capture']['log_sha256']=digest(raw)
        item=report.audit(metadata,raw)
        self.assertFalse(item['verified'])
        self.assertIsNone(item['trace'])
        self.assertEqual(item['identity']['output'],'2944x1080x8 fmt=28')
        combined=report.summary([item,report.audit(*fixture())])
        self.assertFalse(combined['verified'])
        self.assertIn('无记录','\\n'.join(report.markdown(combined)))
        self.assertFalse(report.compare(item,report.audit(*fixture(control=True)))['matched'])

    def test_transfer_accounting_never_rewrites_draw_coverage(self):
        def v5(raw, edges=True):
            if edges:
                pair = (EDGE_TARGETS + '\r\n' + EDGE_OUTPUT).encode()
                raw = (raw.replace(b'RCOV begin', pair+b'\r\nRCOV begin')
                       .replace(END.encode(), END.encode()+b'\r\n'+pair.replace(b'before',b'after')))
            return (raw.replace(b'version=3',b'version=5')
                       .replace(b'RCOV frame id=',b'RCOV host11 frame=1 part=1 data=7.0.4,7.3.5,8.8.6,\r\nRCOV frame id=')
                       .replace(b'badCredit=0',b'badCredit=0 transfers=15 hostRows=3 hostParts=1 failedSync=0 otherHost=0'))
        observed=report.audit(*fixture(edit=v5))
        self.assertTrue(observed['verified'],observed['problems'])
        self.assertTrue(observed['identity']['window_surface']['verified'])
        missing=report.audit(*fixture(edit=lambda raw:v5(raw,False)))
        self.assertTrue(missing['identity']['surface'])
        self.assertFalse(missing['verified'])
        self.assertEqual(observed['trace']['totals']['calls'],36)
        self.assertEqual(observed['trace']['host11']['data'],9)
        self.assertEqual(observed['trace']['host11']['synchronization'],6)
        self.assertEqual(observed['trace']['host11']['by_stage']['model']['CopyTiles'],5)
        other=report.audit(*fixture(edit=lambda raw:v5(raw).replace(b'otherHost=0',b'otherHost=1')))
        self.assertFalse(other['verified'])
        self.assertEqual(other['trace']['totals'],observed['trace']['totals'])

    def test_different_source_same_render_size_is_not_a_match(self):
        def full(raw):
            return (raw.replace(b'source=1920x1080',b'source=3840x2160')
                       .replace(b'client=1920x1080',b'client=3840x2160').replace(b'mode=2',b'mode=0'))
        base=report.audit(*fixture())
        peer=report.audit(*fixture('B',edit=full))
        control=report.audit(*fixture(control=True,edit=full))
        self.assertTrue(peer['verified'] and control['verified'])
        self.assertEqual(peer['identity']['output'],base['identity']['output'])
        self.assertFalse(report.summary([base,peer])['verified'])
        self.assertFalse(report.compare(base,control)['matched'])

    def test_same_size_different_format_is_not_a_match(self):
        other=report.audit(*fixture('B',edit=lambda r:r.replace(b'format=28',b'format=87')))
        self.assertTrue(other['verified'])
        self.assertFalse(report.summary([report.audit(*fixture()),other])['verified'])

    def test_cli_and_output(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder=Path(tmp)
            paths=[]
            for k in 'AB':
                path=folder/k
                path.mkdir()
                m,r=fixture(k)
                (path/'measurements.json').write_text(json.dumps(m),encoding='utf8')
                (path/'vehiclecrew.log').write_bytes(r)
                paths.append(str(path))
            args=['--json',str(folder/'summary.json'),'--markdown',str(folder/'summary.md'),'--strict']
            self.assertEqual(report.main(paths+args),0)
            self.assertEqual(report.main(paths[:1]*2+args),1)
            text=(folder/'summary.md').read_text(encoding='utf8')
            self.assertIn('原版 DX11',text)
            self.assertNotIn(str(folder),text)
            self.assertNotIn('%',text)
            self.assertEqual(json.loads((folder/'summary.json').read_text(encoding='utf8'))['maps'],1)


if __name__=='__main__':
    unittest.main()
