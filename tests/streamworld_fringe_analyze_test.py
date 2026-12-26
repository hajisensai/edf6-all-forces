"""Synthetic log and pack tests for the offscreen streaming verification driver."""
from __future__ import annotations

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent / 'autopilot'))
import streamworld_fringe_run as tour  # noqa: E402
from streamworld_fringe_analyze import FAULT, analyze, ready  # noqa: E402

CITY = dict(map='NW_DANTI01', pool=100, ring=25, profile=dict(kind=1, streamed_core=False, cols=8, rows=7,
                                                            mask_size=56, bounds=[-120., -110., 120., 110., 0.]))
BIND = 'SWATLAS first streaming FMEX bound both private arrays'
TILES = 'WIND tiles regions=1 active=9 surveyed=4608 asleep=0 restored=0 retained=0 work_ms=3.2'
AIR = '\n'.join([f'WIND map serial={i} grid=96x10x96 bounds=(-1409,-1347,2860,2719) terrain=9216/9216 '
                 'obstacles=5859 houses=1220 open=12/8677 flowing=11 jet=2.15 impulses=20 lost=0 failures=0'
                 for i in (1, 28)])
HIT = ('STREAMWORLD under the player (-4.00, 9.00): ray 42.0000 (not a pool block) sample 39.0000 '
       "surface 37.0000: ray-sample 3.0000 ray-surface 5.0000 (half a step 0.0305); the player's feet 41.9957")
SHARED = '\n'.join(['STREAMWORLD map NW_DANTI01: d:/Game/Mods/MAP/NW_DANTI01.STREAM, 100 blocks (25 in the ring), room data 08ABC',
                    'TERRAINDIG map NW_DANTI01: 0 FMB pieces (0 placed once, dug), 4 model blocks',
                    "STREAMWORLD live on NW_DANTI01: the player's block (-1,0) laid in 16.3 ms under (-251.7, 224.8)",
                    'STREAMWORLD the ring filled: 15 blocks live 390.3 ms after the player',
                    'STREAMWORLD status: phase 2, origin (0.00, 0.00, 0.00), 0 edits',
                    HIT, AIR, TILES])
LOG = '\n'.join(['STREAMWORLD footprint NW_DANTI01 kind=1 full=0 region=(-120.0,-110.0,120.0,110.0) samples=8x7 mask=56',
                 SHARED, BIND, 'AIR buildings: 1272 indexed, 20626 blocks, 8677 openings and fittings, 11 clear of 823 collision candidates',
                 'SWPROP table NW_DANTI01 templates=15 buckets=0 props=0 fars=0 (on=1 near=300 tick_us=800)'])


class Mission(unittest.TestCase):
    def test_real_residential_startup_does_not_report_a_refusal(self):
        # The first SWPROP update captured during the NW_DANTI01 load.
        ok = ('[18:12:24.920] SWPROP summary blocks leasing=1 live=0 tearing=0 failed=0 stuck=0 singles=0 '
              'fars=0 going=0 attached=0 awayin=0 ready=0 worst_ready_ms=0 worst_frame_us=0 torn=0 events=0 '
              'states=0 obstacles_live=0 obstacles_in=0 obstacles_out=0 ground_opened=0 leaked_bodies=0 '
              'near_miss_frames=0 near_miss_most=0 retired=0 retired_freed=0 retired_culled=0 regs=0 reg_ids=0 '
              'reg_orphans=0 probe_regs=0 collapse_states=0 wards=0 ward_singles=0 wards_refused=0 put_out=0 '
              'came_up=0 obstacles_owed=0 owed_most=0 ai_behind_ms=0')
        self.assertIsNone(FAULT.search(ok))
        self.assertEqual(analyze(LOG + '\n' + ok, CITY)['prop_stats'][0]['wards_refused'], 0)
        self.assertIsNone(FAULT.search('STREAMWORLD status: 0 queued (0 refused, the queue full), 0 dug, 0 due'))
        for counter in ('failed', 'stuck', 'reg_orphans', 'leaked_bodies', 'wards_refused'):
            self.assertIsNotNone(FAULT.search(ok.replace(counter + '=0', counter + '=10')), counter)
        for failure in ('SWPROP table PROFILE refused: layout', 'SWPROP CreateThread failed',
                        'SWPROP district A: missing or incompatible AF_FRINGE.PROPS',
                        'STREAMWORLD slot 92: a build failed (out of memory)',
                        'STREAMWORLD status: 0 queued (2 refused, the queue full), 0 dug, 0 due',
                        'STREAMWORLD MAP: private atlas hook unavailable', 'SWRUN request refused'):
            self.assertIsNotNone(FAULT.search(failure), failure)

    def test_path_and_installed_list(self):
        class Catalog(tour.Catalog):
            def __init__(self):
                pass

            def table(self, pack):
                return [[0, 'app:/Mission/EDF41/M515', 'EDF41/M515']]

            def read(self, folder, name):
                return 'app:/Map/NW_HILLYCITY_LIGHT.mac'.encode('utf-16le') if name == 'MISSION.BVM' else b''

        self.assertEqual(Catalog().resolve('edf41:0')['map'], 'NW_HILLYCITY_LIGHT')
        with self.assertRaises(ValueError):
            Catalog().resolve('edf41:1')
        with self.assertRaises(ValueError):
            Catalog().resolve('edf41:0\nquit')
        self.assertEqual(tour.names(b'app:/Map/af_steeltide.MAC app:/Map/AF_STEELTIDE.mac'), ['AF_STEELTIDE'])

    def test_loaded(self):
        self.assertTrue(ready(LOG, CITY['map'], False))
        self.assertFalse(ready(LOG, 'NW_DANTI601', False))
        evidence = analyze(LOG, CITY)
        self.assertEqual(evidence['problems'], [])
        self.assertEqual(evidence['rays'][0]['feet'], 41.9957)
        self.assertEqual(evidence['tiles'][0]['surveyed'], 4608)
        self.assertEqual(evidence['air'][-1]['flowing'], 11)

    def test_cannot_inherit_previous_maps_evidence(self):
        old = '\n'.join([BIND, TILES, HIT, AIR]) + '\n'
        for token in (BIND, TILES, HIT, AIR):
            self.assertTrue(analyze(old + LOG.replace(token, ''), CITY)['problems'], token)
        self.assertFalse(ready(old + LOG.replace(AIR, ''), CITY['map'], False))

    def test_collision_material_flow_and_lifecycle_faults(self):
        for bad in (LOG.replace('mask=56', 'mask=55'), LOG.replace('full=0', 'full=1'),
                    LOG.replace('not a pool block', 'a pool block'), LOG.replace('lost=0', 'lost=2'),
                    LOG.replace('100 blocks', '30 blocks'), LOG.replace('on=1', 'on=0'),
                    LOG + '\nSWPROP ready block=(-1,1) props=10 skipped=0 failed=1',
                    LOG + '\nSWATLAS unavailable: invalid field package', LOG + '\nCRASH unhandled',
                    LOG + '\nSTREAMWORLD map OTHER: no OTHER.STREAM: not streamed'):
            self.assertTrue(analyze(bad, CITY)['problems'])

    def test_underground_is_not_a_failed_surface_map(self):
        cave = dict(map='IG_CAVE604_2', profile=dict(kind=5))
        text = ('STREAMWORLD underground IG_CAVE604_2: original cave collision, navigation and volumes\n'
                'STREAMWORLD map IG_CAVE604_2: no IG_CAVE604_2.STREAM: not streamed\n'
                'TERRAINDIG map IG_CAVE604_2: 1 FMB pieces\n' + AIR)
        self.assertTrue(ready(text, cave['map'], True))
        self.assertEqual(analyze(text, cave)['problems'], [])
        self.assertTrue(analyze(text + '\n' + BIND, cave)['problems'])

    def test_real_place_and_original_range(self):
        target = dict(map='AF_STREAM_RANGE', pool=100, ring=25)
        text = SHARED.replace('NW_DANTI01', target['map'])
        self.assertEqual(analyze(text, target)['problems'], [])
        target['map'] = 'AF_PLACE_SHINJUKU'
        text = text.replace('AF_STREAM_RANGE', target['map']).replace(', room data', ', a real place on site chiyoda, room data')
        self.assertTrue(analyze(text, target)['problems'])
        text += "\nSTREAMWORLD place shinjuku: site chiyoda's heights and cover read in 50 ms"
        self.assertEqual(analyze(text, target)['problems'], [])


if __name__ == '__main__':
    unittest.main()
