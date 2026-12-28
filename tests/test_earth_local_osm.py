"""Synthetic offline fixtures for the optional EarthRange OSM overlay.
Pass streamworld_surface_check.exe for the C++ directory and origin checks.
"""
from __future__ import annotations

import hashlib
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
import zlib

import numpy as np

import building_plan
import earth_local_osm as local
import worlddem_fetch as dem
import worldsurface as ws

EXE = ''
LAT,LON = 35.03125,135.03125


def height_file(folder: Path,metres: int=42):
    bx,by = int((180+LON)*16),int((90-LAT)*16)
    q = np.full((225,225),4*(metres+500),dtype='<u2')
    compressed = zlib.compress(q.tobytes())
    data = io.BytesIO()
    data.write(compressed)
    return dem._write(folder,data,[(bx,by,0,len(compressed),zlib.crc32(compressed))],
                      b'{"attribution":"synthetic test only"}')


def line(i,tags,points):
    xy = np.array(points,dtype=float)
    lat,lon = local.geographic(-xy[:,0],xy[:,1],LAT,LON)
    return dict(type='way',id=i,tags=tags,geometry=[dict(lat=y,lon=x) for y,x in zip(lat,lon)])


def records(folder,kind,items):
    raw = json.dumps(dict(elements=items)).encode()
    (folder/f'{kind}.json').write_bytes(raw)
    (folder/f'{kind}.query.txt').write_text(
        f'OpenStreetMap ODbL synthetic test only (35,135,35.1,135.1);out geom;\n{hashlib.sha256(raw).hexdigest()}',encoding='utf8')


def sample(root):
    records(root,'roads',[
        line(3,dict(highway='primary',lanes='3',bridge='yes'),[(-70,8),(70,8)]),
        line(4,dict(highway='primary',tunnel='yes'),[(32,32),(40,40)]),
    ])
    records(root,'water',[line(6,dict(natural='water'),[(-32,-40),(32,-40),(32,48),(-32,48),(-32,-40)])])
    records(root,'buildings',[
        line(10,dict(building='yes',height='10 m'),[(-66,-24),(-50,-24),(-50,-12),(-66,-12),(-66,-24)]),
        line(11,{'building':'yes','building:levels':'3'},[(60,30),(75,30),(75,45),(60,45),(60,30)]),
        line(12,dict(building='yes'),[(60,-30),(75,-30),(75,-45),(60,-45),(60,-30)]),
        line(13,dict(building='yes',height='11'),[(90,90),(96,90),(96,91)]),
        line(14,dict(building='yes',height='9'),[(110,48),(129,48),(129,72),(110,72),(110,48)]),
    ])
    return height_file(root)


class Projection(unittest.TestCase):
    def test_rotated_sphere_round_trip(self):
        for a,b in ((LAT,LON),(-33.,18.),(65.,-20.),(0.,179.999),(-14.,-179.999)):
            e,n = np.meshgrid([-2048.,0.,1024.],[-4096.,512.,6000.])
            x,y = local.sphere(*local.geographic(e,n,a,b),a,b)
            np.testing.assert_allclose(x,e,atol=1.e-5,rtol=0.)
            np.testing.assert_allclose(y,n,atol=1.e-5,rtol=0.)

    def test_origin_uses_the_game_float_configuration(self):
        a,b = local.coordinate(48.8107,14.3150)
        self.assertNotEqual(a,48.8107)
        self.assertEqual(local.bits(b),local.bits(14.3150))
        self.assertEqual(local.bits(local.coordinate(-0.,-0.)[0]),0)
        for p in ((90.,1.),(float('nan'),0.),(1.,181.)):
            with self.assertRaises(ValueError):
                local.coordinate(*p)


class LocalSurvey(unittest.TestCase):
    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.root = Path(t.name)
        self.dest = self.root/'local'
        self.height = sample(self.root)

    def make(self):
        with mock.patch.object(local,'native_files',side_effect=AssertionError):
            return local.build(self.root,self.dest,LAT,LON,half=120)

    def test_uses_complete_outlines_with_source_heights(self):
        report = self.make()
        self.assertFalse(report['native'])
        self.assertEqual(set(report['files']),{local.NAME+'.EDWS'})
        self.assertEqual(report['height_basis'],{'height':1,'levels':1})
        self.assertEqual(report['skipped']['no_vertical_measurement'],1)
        self.assertEqual(report['skipped']['outside_complete_box'],1)
        self.assertEqual(report['skipped']['open_way'],1)
        self.assertEqual((report['buildings'],report['roads'],report['bridges']),(2,1,1))
        self.assertEqual(report['center_m'],42.)
        plan = building_plan.load((self.dest/(local.NAME+'.BLDG')).read_bytes())
        self.assertEqual({p.source for p in plan.placed},{'osm:w10','osm:w11'})
        own = next(p for p in plan.placed if p.source=='osm:w10')
        np.testing.assert_allclose(own.pos(),[-58.,42.,-18.],atol=.01)
        self.assertEqual((own.shape.height,own.shape.roof_height),(10.,0.))
        self.assertLess(report['max_outline_error_m'],.01)
        with self.assertRaises(ValueError):
            self.make()

    def test_bridge_and_shore_are_shared_by_neighbouring_blocks(self):
        report = self.make()
        layer = ws.Pack((self.dest/'MAP'/(local.NAME+'.EDWS')).read_bytes())
        key = report['terrain_key']
        a,b = layer.block(key,-1,0),layer.block(key,0,0)
        np.testing.assert_array_equal(a.depth[:,-1],b.depth[:,0])
        np.testing.assert_array_equal(a.cls[:,-1],b.cls[:,0])
        self.assertEqual(b.cls[1,0],ws.PAINT)
        self.assertEqual(b.depth[1,0],0)
        self.assertEqual(b.cls[4,1],ws.WATER)
        self.assertGreater(b.depth[4,1],0)
        self.assertEqual(b.cls[14,15],0)
        np.testing.assert_array_equal(a.roads[0].pts,b.roads[0].pts)
        np.testing.assert_array_equal(a.roads[0].pts,[[-70.,8.],[70.,8.]])
        self.assertGreater(report['wet'],0)

    def test_bad_inputs_leave_no_partial_map(self):
        path = self.root/'buildings.json'
        path.write_bytes(path.read_bytes()+b' ')
        with self.assertRaisesRegex(ValueError,'hash'):
            self.make()
        self.assertFalse(self.dest.exists())
        records(self.root,'buildings',[dict(type='way',id=1,tags=dict(building='yes'))])
        with self.assertRaisesRegex(ValueError,'geometry'):
            self.make()
        records(self.root,'buildings',[])
        with self.assertRaisesRegex(ValueError,'centre'):
            local.build(self.root,self.dest,45.,2.)
        self.assertFalse(self.dest.exists())

    def test_terrain_checksum_is_required(self):
        b = bytearray(self.height.read_bytes())
        b[-1] ^= 1
        self.height.write_bytes(b)
        with self.assertRaisesRegex(ValueError,'checksum'):
            self.make()
        self.assertFalse(self.dest.exists())

    def test_runtime_obeys_origin_directory_and_mesh_coverage(self):
        report = self.make()
        path = self.dest/'MAP'/(local.NAME+'.EDWS')
        if not EXE:
            return
        def run(lat=LAT,lon=LON):
            return subprocess.run([EXE,'earthlocal',str(self.height),str(path),str(lat),str(lon)],
                                  capture_output=True,text=True)
        r = run()
        self.assertEqual(r.returncode,0,r.stdout)
        self.assertIn(f'wet={report["wet"]} buildings=1',r.stdout)
        self.assertEqual(run(LAT+0.00005).returncode,1)
        self.assertEqual(run(LAT,LON-0.001).returncode,1)
        height_file(self.root,43)
        self.assertEqual(run().returncode,1)
        height_file(self.root)
        raw = bytearray(path.read_bytes())
        raw[-1] ^= 1
        path.write_bytes(raw)
        self.assertEqual(run().returncode,1)


if __name__=='__main__':
    if len(sys.argv)>1 and not sys.argv[1].startswith('-'):
        EXE=sys.argv.pop(1)
    unittest.main()
