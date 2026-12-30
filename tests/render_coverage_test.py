'''Asset-free checks for the RCOV parser and its C++ wire format.'''
from __future__ import annotations

import json
from pathlib import Path
import re
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'pylib'))
import render_coverage as rc
sys.path.insert(0, str(ROOT / 'tools'))
import render_coverage_sources as scan
import srcscan


BEGIN = ('[12:34:56.789] RCOV begin version=1 goal=1 sites=52 tap=FFFFFFFFFFFFC '
         'owner=1 changed=2 failed=0 thread=112')
OPS1 = 'RCOV ops frame=1 part=1 data=10F8CE.0.1.2,10F8CE.1.3.6,10F8CE.7.3.6,10F8CE.4.7.1,'
OPS2 = 'RCOV ops frame=1 part=2 data=0.2.5.3,0.1.9.1,0.8.7.5,0.0.12.2,0.0.8.4,'
FRAME = 'RCOV frame id=1 worlds=2 calls=30 rows=9 parts=2 untrusted=5 other=9 spill=0 conflict=1'
END = 'RCOV end frames=1 goal=1 reason=complete losses=1 menu=2 otherWorld=0 otherPresent=0 lateOwners=0'
SAMPLE = [BEGIN, OPS1, 'other log line', OPS2, FRAME, END]


class Coverage(unittest.TestCase):
    def test_cpp_enum_order(self):
        header = (ROOT / 'src/render_coverage.h').read_text(encoding='utf-8-sig')
        for name, expected in [('Op', rc.OPS), ('Path', rc.PATHS), ('Channel',rc.CHANNELS),
                               ('HostStage',rc.HOST_STAGES), ('HostOp',rc.HOST_OPS)]:
            body = re.search(rf'enum class {name}\s*:\s*unsigned char\s*{{([^}}]+)}}', header)[1]
            self.assertEqual(tuple(x.strip() for x in body.split(',')), expected + ('Count',))

    def test_complete(self):
        s = rc.parse(SAMPLE)
        self.assertTrue(s['finished'])
        self.assertEqual(s['scope'], 'observed_calls_only')
        self.assertEqual(s['catalog'], dict(tap=50, owner=1, changed=1))
        self.assertEqual(s['sites'][0]['family'], 'unattributed')
        self.assertEqual(s['sites'][1]['family'], 'field')
        self.assertEqual(s['sites'][1]['rva'], '0x10F8CE')
        self.assertEqual(s['frames'][0]['worlds'], 2)
        totals = s['totals']
        self.assertEqual(totals['calls'], 30)
        self.assertEqual(totals['observed_main'], 12)
        self.assertEqual(totals['game11'], 6)  # DrawIndexed + DispatchIndirect, no list expansion
        self.assertEqual(totals['native12'], 6)  # excludes opaque indirect and proof
        self.assertEqual(totals['opaque'], 3)
        self.assertEqual(totals['unknown'], 5)
        self.assertEqual(totals['untrusted'], 5)
        self.assertEqual(totals['other'], 9)
        self.assertEqual(totals['conflict'], 1)
        self.assertEqual(totals['by_path']['Proof12'], 6)
        self.assertEqual(totals['by_op']['Dispatch']['Bridge11'], 1)
        self.assertEqual(sum(totals['by_path'].values()), totals['calls'])
        self.assertEqual(json.loads(json.dumps(s)), s)
        report = '\n'.join(rc.report(s))
        self.assertIn('changed | ? | ? | ?', report)
        self.assertNotIn('%', report)

    def test_v1_and_v2_masks_cover_the_same_original_sites(self):
        # The new list point precedes uploads and FXAA. Keep the old FXAA
        # owner bit in a v1 capture when the reader also knows the new site.
        old = ('RCOV begin version=1 goal=1 sites=52 tap=7FFCFFFFFFFF0 '
               'owner=800300000000F changed=0 failed=0 thread=70012')
        new = ('RCOV begin version=2 goal=1 sites=53 tap=FFFFF7FFFFFFF '
               'owner=10000080000000 changed=0 failed=0 thread=17 delayMs=5000 waitedMs=5014')
        empty = 'RCOV frame id=1 worlds=1 calls=0 rows=0 parts=0 untrusted=0 other=0 spill=0 conflict=0'
        old_result = rc.parse([old, empty, END])
        self.assertEqual(old_result['catalog'], {'tap': 45, 'owner': 7})
        previous = {s['rva']: s['disposition'] for s in old_result['sites']}
        self.assertNotIn('0x113D569', previous)
        self.assertEqual(previous['0x117884D'], 'owner')
        with self.assertRaises(ValueError):
            rc.parse([old.replace('sites=52', 'sites=53'), empty, END])
        new_result = rc.parse([new, empty, END])
        current = {s['rva']: s['disposition'] for s in new_result['sites']}
        self.assertEqual(current['0x117884D'], 'owner')
        self.assertIn('0x113D569', current)

    def test_v3_real_inputs_separate_from_api_work(self):
        begin = ('RCOV begin version=3 goal=1 sites=53 tap=1FFFFFFFFFFFFF '
                 'owner=0 changed=0 failed=0 thread=7 delayMs=5000 waitedMs=5014')
        packet = 'RCOV ops frame=1 part=1 data=113EE08.1.2.9,113EE08.1.9.2,113EE08.0.0.4,113EE08.7.2.9,'
        work = 'RCOV published frame=1 part=1 data=113EE08.2.1.9,113EE08.9.38.2,'
        close = ('RCOV frame id=1 worlds=1 calls=24 rows=4 parts=1 untrusted=0 other=0 spill=0 conflict=0 '
                 'credits=2 creditParts=1 badCredit=0')
        records = [begin, packet, work, close, END]
        result = rc.parse(records)
        totals = result['totals']
        self.assertEqual(totals['replaced_inputs'], 39)
        self.assertEqual(totals['credited_native'], 11)
        self.assertEqual(totals['native12'], 9)
        self.assertEqual(totals['opaque'], 2)
        self.assertEqual(totals['calls'], 24)
        self.assertEqual(totals['uncredited_native'], 0)
        self.assertEqual(totals['badCredit'], 0)
        self.assertEqual(result['frames'][0]['publications'][1], [0x113EE08, 'ExecuteIndirect', 38, 2])
        self.assertEqual(result['sites'][0]['replaced_inputs'],39)
        self.assertNotIn('replaced_inputs', rc.parse(SAMPLE)['totals'])
        signed = rc.parse([begin,packet,work.replace('.1.9,','.1.2,'),close,END])
        self.assertEqual(signed['totals']['uncredited_native'], 7)
        first = rc.parse(records[:3])
        self.assertEqual(first['partial_chunks'], 2)
        self.assertFalse(first['finished'])
        self.assertEqual(first['totals']['credited_native'], 0)
        for bad in ('113EE08.2.1.10,113EE08.9.38.2,', '113EE08.2.1.4,113EE08.2.1.4,',
                    '113EE08.2.0.9,113EE08.9.38.2,', '113EE08.2.1.9,113EE08.9.38.2',
                    '113EE08.2.1.9,113EE08.9.38.0,', '113EE08.0.1.4,113EE08.9.38.2,',
                    '113EE08.2.1.9,113EE08.9.18446744073709551616.2,', '0.2.1.1,113EE08.9.38.2,'):
            with self.subTest(packet=bad), self.assertRaises(ValueError):
                rc.parse([begin, packet, work.partition('data=')[0]+'data='+bad, close, END])
        for bad in ([begin,packet,close,END], [begin,work,packet,close,END],
                    [begin,packet,work,close.replace('creditParts=1','creditParts=2'),END],
                    [begin.replace('version=3','version=2'),packet,work,close,END]):
            with self.assertRaises(ValueError):
                rc.parse(bad)

    def test_v4_channels_preserve_the_zero_address_and_branch_totals(self):
        begin = ('RCOV begin version=4 goal=1 sites=53 tap=1FFFFFFFFFFFFF '
                 'owner=0 changed=0 failed=0 thread=7 delayMs=0 waitedMs=0')
        packet = ('RCOV ops frame=1 part=1 data=FF000001.0.1.3,FF000002.0.1.4,0.0.1.6,'
                  'FF000004.2.0.1,FF000016.3.2.1,FF000013.5.2.7,')
        close = ('RCOV frame id=1 worlds=1 calls=22 rows=6 parts=1 untrusted=0 other=0 spill=0 conflict=0 '
                 'credits=0 creditParts=0 badCredit=0')
        s = rc.parse([begin,packet,close,END])
        self.assertEqual(s['sites'][0]['rva'],'0x0')
        self.assertEqual(s['sites'][0]['game11'],13)
        self.assertEqual(s['totals']['no_rva'],22)
        self.assertEqual(s['totals']['calls'],22)
        self.assertEqual(s['totals']['tagged'],16)
        self.assertEqual(s['channels']['first_person']['game11'],3)
        self.assertEqual(s['channels']['skin']['game11'],4)
        self.assertEqual(s['channels']['ray_pack']['by_path']['Bridge12'],7)
        self.assertEqual(s['channels']['trails']['by_path']['Extra12'],1)
        self.assertEqual(len(s['frames'][0]['channels']),5)
        self.assertTrue(all(not r[0] for r in s['frames'][0]['events']))
        for bad in ['FF000000','FF000001','FF0000FE','FF010002']:
            with self.assertRaises(ValueError):
                rc.parse([begin,packet.replace('FF000002',bad),close,END])
        self.assertIn('zero-RVA', '\n'.join(rc.report(s)))

    def test_v5_transfers_are_separate_from_work_and_issuance(self):
        begin = ('RCOV begin version=5 goal=1 sites=53 tap=1FFFFFFFFFFFFF '
                 'owner=0 changed=0 failed=0 thread=7 delayMs=0 waitedMs=0')
        packet = 'RCOV ops frame=1 part=1 data=113EE08.1.9.1,FF000004.2.0.6,'
        credit = 'RCOV published frame=1 part=1 data=113EE08.9.128.1,'
        host = 'RCOV host11 frame=1 part=1 data=7.8.1,11.0.1,11.5.1,11.6.1,11.7.1,'
        close = ('RCOV frame id=1 worlds=1 calls=7 rows=2 parts=1 untrusted=0 other=0 spill=0 conflict=0 '
                 'credits=1 creditParts=1 badCredit=0 transfers=5 hostRows=5 hostParts=1 failedSync=1 otherHost=2')
        rows = [begin,packet,credit,host,close,END]
        s = rc.parse(rows)
        self.assertEqual(s['totals']['calls'],7)
        self.assertEqual(s['totals']['tagged'],6)
        self.assertEqual(s['totals']['replaced_inputs'],128)
        self.assertEqual(s['host11']['data'],2)
        self.assertEqual(s['host11']['synchronization'],3)
        self.assertEqual(s['host11']['failed_sync'],1)
        self.assertEqual(s['host11']['excluded'],2)
        self.assertEqual(s['host11']['by_stage']['model'],{'Flush':1})
        self.assertEqual(s['host11']['by_stage']['hud']['Signal'],1)
        self.assertEqual(rc.parse(rows[:-2])['partial_chunks'],3)
        self.assertEqual(rc.parse(rows[:-2])['host11']['data'],0)
        for before,after in [('7.8.1','11.5.1'), ('7.8.1','11.9.1'), ('7.8.1','33.0.1'),
                            ('7.8.1','7.8.0'), ('7.8.1','7.8.5'), ('11.7.1,','11.7.1'),
                            ('hostRows=5','hostRows=6'), ('hostParts=1','hostParts=2'),
                            ('transfers=5','transfers=4'), ('failedSync=1','failedSync=3'),
                            ('version=5','version=4')]:
            with self.subTest(change=after),self.assertRaises(ValueError):
                rc.parse([line.replace(before,after) for line in rows])
        for bad in ([begin,host,packet,credit,close,END],[begin,packet,credit,close,END],
                    [begin,packet,host,credit,close,END]):
            with self.assertRaises(ValueError):
                rc.parse(bad)

    def test_v2_opaque_and_invalid_lists(self):
        header = ('RCOV begin version=2 goal=1 sites=53 tap=1FFFFFFFFFFFFF '
                  'owner=0 changed=0 failed=0 thread=7 delayMs=5000 waitedMs=5014')
        packets = 'RCOV ops frame=1 part=1 data=113D569.0.12.4,113D569.8.12.1,10F8CE.1.3.3,'
        close = 'RCOV frame id=1 worlds=1 calls=8 rows=3 parts=1 untrusted=1 other=0 spill=0 conflict=0'
        result = rc.parse([header, packets, close, END])
        totals = result['totals']
        self.assertEqual(totals['calls'], 8)
        self.assertEqual(totals['opaque'], 5)
        self.assertEqual(totals['unknown'], 1)
        self.assertEqual(totals['untrusted'], 1)
        self.assertEqual(totals['observed_main'], 3)
        self.assertEqual(totals['game11'], 0)
        self.assertEqual(totals['by_op']['CommandList'], {'Game11': 4, 'Unknown': 1})
        self.assertIn('| 0x113D569 | deferred | CommandList | tap | 0 | 0 | 1 | 5 | 5 |', list(rc.report(result)))
        for wrong in [header.replace('waitedMs=5014', 'waitedMs=4999'),
                      header.replace('delayMs=5000', 'delayMs=600001'),
                      header.replace('sites=53', 'sites=52'), header.split(' delayMs=')[0]]:
            with self.assertRaises(ValueError):
                rc.parse([wrong, packets, close, END])

    def test_all_operations(self):
        rows = ''.join(f'0.2.{i}.1,' for i in range(len(rc.OPS)))
        log = [BEGIN, 'RCOV ops frame=1 part=1 data=' + rows,
               f'RCOV frame id=1 worlds=1 calls={len(rc.OPS)} rows={len(rc.OPS)} parts=1 '
               'untrusted=0 other=0 spill=0 conflict=0', END]
        totals = rc.parse(log)['totals']
        self.assertEqual(set(totals['by_op']), set(rc.OPS))
        self.assertEqual(totals['observed_main'], 0)
        self.assertEqual(totals['unknown'], 1)
        self.assertEqual(totals['opaque'], 3)

    def test_large_integer_and_spill(self):
        n = 4294967296
        log = [BEGIN, f'RCOV ops frame=1 part=1 data=0.1.3.{n},0.1.3.7,',
               f'RCOV frame id=1 worlds=1 calls={n + 7} rows=2 parts=1 '
               'untrusted=0 other=0 spill=7 conflict=0', END]
        totals = rc.parse(log)['totals']
        self.assertEqual(totals['native12'], n + 7)
        self.assertEqual(totals['spill'], 7)
        self.assertEqual(totals['no_rva'], n + 7)

    def test_no_evidence_is_not_a_zero_frame(self):
        for log in ([], ['unrelated log line'], SAMPLE[1:]):
            with self.assertRaises(ValueError):
                rc.parse(log)
        self.assertFalse(rc.parse([BEGIN])['finished'])
        empty = ('RCOV frame id=1 worlds=1 calls=0 rows=0 parts=0 untrusted=0 other=0 spill=0 conflict=0')
        self.assertEqual(rc.parse([BEGIN, empty, END])['totals']['calls'], 0)

    def test_source_review_does_not_count_comments_or_strings(self):
        fixture = """
        // c->DrawIndexed(3,0,0)
        const char* label = R"(queue->ExecuteCommandLists(1,cmd))";
        /* c->Dispatch(1,2,3) */
        c->Draw(3,0); dc->Dispatch(f(x,y),1,1); coverage::Count(0,op,path);
        list->DrawInstanced(3,1,0,0);
        queue->ExecuteCommandLists(1,&batch);
        labels->Draw(foo,bar,42);
        ctx->DrawInstancedIndirect(data,0);
        dc->DispatchIndirect(data,0);
        """
        rows = list(scan.inspect(Path('demo.cpp'), fixture))
        self.assertEqual([r['method'] for r in rows],
                         ['Draw', 'Dispatch', 'DrawInstanced', 'ExecuteCommandLists',
                          'Draw', 'DrawInstancedIndirect', 'DispatchIndirect'])
        self.assertEqual([r['stage'] for r in rows],
                         ['candidate', 'candidate', 'record', 'queue', 'other-arity', 'candidate', 'candidate'])
        self.assertEqual([r['nearby'] for r in rows], [False, True, False, False, False, False, False])

    def test_cpu_capture_has_no_gpu_query_dependency(self):
        def compact(source):
            return re.sub(r'\s+', '', srcscan.masked(source))

        plugin = srcscan.read('src/plugin.cpp')
        core = srcscan.read('src/render_coverage.cpp')
        game = srcscan.read('src/gpufx/gpufx.cpp')
        gpu = srcscan.read('src/gpufx/gpufx_gpu.cpp')
        self.assertNotIn('coverage::Install(', compact(plugin))
        table = compact(srcscan.read('src/module_table.h'))
        installs = table.split('InstallEntrykInstalls[]={', 1)[1].split('};', 1)[0]
        self.assertEqual(installs.count('coverage::Install('), 1)
        self.assertTrue(installs.endswith('{IP::kLast,Id::kRenderCoverage,[](constLoadContext&)noexcept{'
                                          'coverage::Install(Cfg().enabled&&Cfg().debug);}},'))
        tick = compact(srcscan.body(game, 'void Tick() noexcept'))
        self.assertIn('constboolcpuTrace=sessionConfig.debug&&coverage::Requested();', tick)
        revoke = compact(srcscan.body(game, 'void RevokeScene() noexcept'))
        gate = '!sceneReleased&&' if revoke else ''
        if revoke:
            self.assertIn('sceneReleased=true;', revoke)
            self.assertIn('coverage::Tick(false);', revoke)
            scene = game[game.index('void RevokeScene() noexcept'):]
            self.assertIn('sceneReleased=false;', compact(srcscan.body(scene, 'void Reset() noexcept')))
        self.assertRegex(tick, re.escape('constbooloffline=' + gate + 'sessionConfig.enabled&&(')
                         + r'[^;]+\|\|cpuTrace\|\|[^;]*\)&&ConfirmedOfflineSession\(\);')
        self.assertIn('constbooldebugSession=offline&&cpuTrace;', tick)
        self.assertIn('coverage::Tick(debugSession);', tick)
        self.assertNotRegex(srcscan.masked(core), r'\b(?:CreateQuery|CreateQueryHeap|BeginQuery|'
                                                 r'EndQuery|GetData|GetClockCalibration)\s*\(')
        # A selected capture stays CPU-only during warm-up and after the
        # final sample. Neither phase is represented by Enabled().
        self.assertIn('detail::configured.store(true', core)
        self.assertNotIn('detail::configured.store(false', core)
        install = srcscan.body(core, 'bool Install(bool debugRequested) noexcept')
        self.assertLess(install.index('!Prepare()'), install.index('configured.store(true'))
        self.assertLess(install.index('configured.store(true'), install.index('phase.store(Phase::Ready'))

        profile = srcscan.body(game, 'struct StockProfile')
        make = compact(srcscan.body(profile, 'bool Make(ID3D11DeviceContext* context) noexcept'))
        self.assertLess(make.index('if(coverage::Requested())returnfalse;'), make.index('CreateQuery('))
        begin = compact(srcscan.body(game, 'void WorldBegin('))
        end = compact(srcscan.body(game, 'void WorldEnd('))
        self.assertIn('&&!coverage::Requested())stockProfile.ViewBegins(context);', begin)
        self.assertIn('if(!coverage::Requested())stockProfile.ViewEnds(context);', end)
        self.assertIn('if(stockProfile.state==0&&!coverage::Requested())stockProfile.state=1;', end)
        self.assertIn('vp.profile=optProbe.load(std::memory_order_relaxed)&&!coverage::Requested();', end)

        voxel = srcscan.read('src/voxel_surface.cpp')
        block = compact(srcscan.body(voxel,'if(!coverage::Requested())'))
        self.assertEqual(block.count('CreateQuery('),3)
        self.assertEqual(block.count('CreateQuery('),voxel.count('CreateQuery('))
        self.assertIn('if(!s.timing||coverage::Requested())returntrue;',compact(voxel))
        self.assertIn('constbooltimed=!coverage::Requested()&&s.begin&&!s.timing;',compact(voxel))

        initialize = srcscan.body(gpu, 'bool Initialize(ID3D11DeviceContext* value) noexcept')
        optional = srcscan.body(initialize, 'if(!crew::coverage::Requested() && allowQueries)')
        self.assertTrue(optional and optional.count('CreateQuery(') == initialize.count('CreateQuery(') > 0)
        draw = compact(srcscan.body(gpu, 'bool Renderer::Draw('))
        self.assertIn('if(!crew::coverage::Requested()&&s.allowQueries)s.ResolveTiming(context);', draw)
        self.assertIn('constbooltimed=!crew::coverage::Requested()&&s.allowQueries&&!timing.pending;', draw)
        self.assertIn('constboolprofiled=timed&&view.profile&&', draw)
        self.assertEqual(draw.count('if(timed){'), 3)
        self.assertIn('if(timed){timing.used=0;timing.soot=false;}',draw)
        self.assertIn('constboolsootTimed=batch.soot&&timed&&!timing.soot;',draw)
        self.assertIn('if(sootTimed)context->End(timing.sootBegin.Get());',draw)
        self.assertIn('if(sootTimed){context->End(timing.sootEnd.Get());',draw)
        self.assertIn('if(timed){context->Begin(timing.disjoint.Get());', draw)
        self.assertIn('if(timed){context->End(timing.pipeline.Get());', draw)

    def test_newest_session_independent(self):
        log = SAMPLE + SAMPLE[:4]
        s = rc.parse(log)
        self.assertFalse(s['finished'])
        self.assertEqual(s['totals']['calls'], 0)
        self.assertEqual(s['partial_chunks'], 2)
        self.assertEqual(s['sessions'], 2)
        self.assertTrue(rc.parse(log, 0)['finished'])
        self.assertEqual(rc.parse(SAMPLE[:-1])['totals']['calls'], 30)
        self.assertFalse(rc.parse(SAMPLE[:-1])['finished'])

    def test_aborted(self):
        log = [row.replace('goal=1', 'goal=2').replace('reason=complete', 'reason=offline_exit') for row in SAMPLE]
        s = rc.parse(log)
        self.assertEqual(len(s['frames']), 1)
        self.assertFalse(s['finished'])
        self.assertIn('offline_exit', '\n'.join(rc.report(s)))

    def test_malformed(self):
        for old, new in [
            ('version=1', 'version=2'), ('sites=52', 'sites=53'),
            ('owner=1', 'owner=0'), ('failed=0', 'failed=1'), ('changed=2', 'changed=4'),
            ('thread=112', 'thread=0'), ('part=1', 'part=2'), ('part=2', 'part=1'),
            ('frame=1', 'frame=3'), ('calls=30', 'calls=29'), ('rows=9', 'rows=10'),
            ('untrusted=5', 'untrusted=6'), ('parts=2', 'parts=1'),
            ('worlds=2', 'worlds=0'), ('spill=0', 'spill=999'), ('frames=1', 'frames=2'),
            ('reason=complete', 'reason=stopped'), ('reason=complete', 'reason=good'),
            ('10F8CE.1.3.6', '10F8CE.1.14.6'), ('10F8CE.0.1.2', '10F8CE.0.0.2'),
            ('0.8.7.5', '0.9.7.5'), ('0.0.8.4,', '0.0.8.4'), ('0.0.8.4,', '0.0.8.0,'),
            ('10F8CE.7.3.6', '10F8CE.1.3.6'), ('0.0.8.4,', '0.0.8.18446744073709551616,'),
        ]:
            with self.subTest(old=old, new=new):
                with self.assertRaises(ValueError):
                    rc.parse([line.replace(old, new) for line in SAMPLE])
        for log in (SAMPLE + [END], [BEGIN, OPS2, FRAME, END], [BEGIN, OPS1, OPS2, END]):
            with self.assertRaises(ValueError):
                rc.parse(log)


if __name__ == '__main__':
    unittest.main()
