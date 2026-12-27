"""Offline EDWG checks using public-format synthetic COGs and known functions."""
from __future__ import annotations

import hashlib
import io
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch
import zlib

import numpy as np

import cogread
from earth_ranges import CacheMiss, MissingTile, RangeCache, _NoRedirect
import worlddem_fetch as dem


def header(lat,lon,n,*,width=3600,height=3600,side=1024):
    count = ((width+side-1)//side)*((height+side-1)//side)
    fields = {
        256:(4,[width]),257:(4,[height]),258:(3,[32]),259:(3,[8]),317:(3,[3]),339:(3,[3]),
        322:(4,[side]),323:(4,[side]),324:(4,[65536+i*n for i in range(count)]),325:(4,[n]*count),
        33550:(12,[1/width,1/height,0]),33922:(12,[0,0,0,lon,lat+1,0]),
        34735:(3,[1,1,0,2,1025,0,1,2,2048,0,1,4326])}
    data = bytearray(65536)
    struct.pack_into('<2sHIH',data,0,b'II',42,8,len(fields))
    end = 14+12*len(fields)
    for i,(key,(kind,items)) in enumerate(fields.items()):
        v = struct.pack('<'+{3:'H',4:'I',12:'d'}[kind]*len(items),*items)
        if len(v)>4:
            data[end:end+len(v)] = v
            v,end = struct.pack('<I',end),end+len(v)
        struct.pack_into('<HHI4s',data,10+12*i,key,kind,len(items),v)
    return bytes(data)


def flat(value,side=1024):
    planes = b''.join(bytes([x])*side for x in struct.pack('>f',value))
    predictor = bytes([(a-b)%256 for a,b in zip(planes,b'\0'+planes)])
    return zlib.compress(predictor*side)


class Network(unittest.TestCase):
    url = dem.url_for(-34,18,30)

    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = Path(d.name)

    class Reply(io.BytesIO):
        def __init__(self,data=b'abc',interval='bytes 9-11/600',status=206,tag='"acde"'):
            super().__init__(data)
            self.status = status
            self.headers = {'Content-Length':'3','Content-Range':interval,'ETag':tag}

    def test_offline_or_invalid_never_sends(self):
        with patch('urllib.request.build_opener',side_effect=AssertionError):
            with self.assertRaises(CacheMiss):
                RangeCache(self.root).range(self.url,9,3)
            for u,off,n in [(self.url,9,0),(self.url,-1,3),(self.url,0,2**30),
                             (self.url+'?x',9,3),(self.url.replace('https','http'),9,3),
                             (self.url.replace('30m','90m'),9,3),(self.url.replace('18','19',1),9,3),
                             (self.url.replace('.com/','.com.invalid/'),9,3)]:
                with self.assertRaises(ValueError):
                    RangeCache(self.root,True).range(u,off,n)
        self.assertIsNone(_NoRedirect().redirect_request(None,None,301,'',{},'https://example.org/'))

    def test_exact_range_cache_integrity_and_limits(self):
        with patch('urllib.request.build_opener') as m:
            net = RangeCache(self.root,True,3)
            m.return_value.open.return_value = self.Reply()
            self.assertEqual(net.range(self.url,9,3),b'abc')
            req = m.return_value.open.call_args.args[0]
            self.assertEqual((req.get_method(),req.full_url,req.get_header('Range')),('GET',self.url,'bytes=9-11'))
            self.assertEqual(RangeCache(self.root).range(self.url,9,3),b'abc')
            with self.assertRaises(ValueError):
                net.range(self.url,12,3)
            self.assertEqual((net.requests,net.bytes_down),(1,3))
            next(self.root.rglob('*.bin')).write_bytes(b'xyz')
            with self.assertRaises(ValueError):
                net.range(self.url,9,3)
            m.return_value.open.assert_called_once()

    def test_wrong_or_truncated_ranges_rejected(self):
        for response in (self.Reply(b'ab'),self.Reply(status=200),self.Reply(interval='bytes 0-2/12'),
                         self.Reply(interval='bytes 9-11/11')):
            with patch('urllib.request.build_opener') as m:
                m.return_value.open.return_value = response
                with self.assertRaises(ValueError):
                    RangeCache(self.root,True).range(self.url,9,3)
        self.assertFalse((self.root/'manifest.jsonl').exists())

    def test_reject_mixed_versions_and_keep_missing_sheet_offline(self):
        with patch('urllib.request.build_opener') as m:
            net = RangeCache(self.root,True)
            m.return_value.open.side_effect = [self.Reply(),self.Reply(interval='bytes 12-14/600',tag='"bcde"')]
            net.range(self.url,9,3)
            with self.assertRaisesRegex(ValueError,'raster changed'):
                net.range(self.url,12,3)
        with patch.object(RangeCache,'_download',side_effect=MissingTile):
            with self.assertRaises(MissingTile):
                RangeCache(self.root,True).range(self.url,0,65536)
        with self.assertRaises(MissingTile):
            RangeCache(self.root).range(self.url,0,65536)


class Grid(unittest.TestCase):
    def test_dateline_and_limits(self):
        self.assertEqual(dem.region(-5,180,5),dem.region(-5,-180,5))
        self.assertEqual({x for x,_ in dem.region(-5,180,5)},{0,dem.NX-1})
        self.assertIn((0,0),dem.region(89.95,-179.99,.1))
        for lat,lon,r in ((float('nan'),1,2),(90,0,2),(-90,0,1),(0,181,1),(0,0,0),(89.99,0,6)):
            with self.assertRaises(ValueError):
                dem.region(lat,lon,r)

    def test_sheet_origin_and_latitude_bands(self):
        for lat,width in ((-34,3600),(-54,2400),(60,1800),(79,1200),(-83,720),(89,360)):
            for res in (30,90):
                div = res//30
                head = header(lat,-123,441,width=width//div,height=3600//div,side=1024 if div==1 else 2048)
                sheet = dem.parse_sheet(head,lat,-123,res)
                self.assertEqual(sheet.origin(),(-123,lat+1))
                with self.assertRaises(ValueError):
                    dem.parse_sheet(head,lat,-122,res)
        with self.assertRaises(ValueError):
            dem.parse_sheet(header(68,20,44,width=3600),68,20,30)
        with self.assertRaises(ValueError):
            dem.parse_sheet(bytes(65536),0,0,30)

    def test_linear_grid_with_narrower_northern_and_wider_southern_sheet(self):
        # Use exact rational lattice values. The last two rows of the 90 m
        # grid must read the southern neighbour with its own width.
        class Linear(dem.Terrain):
            def sheet(self,south,west,resolution):
                div = resolution//30
                url = dem.url_for(south,west,resolution)
                w = (2400 if south >= 50 else 3600)//div
                return url,cogread.Tiff(None,width=w,height=3600//div,tile_h=2048,tile_w=2048)

            def tile(self,url,t,tx,ty):
                self.used.add(url)
                base_x = 3600 if 'W180' in url else 0
                base_y = 3600 if 'N49' in url else 0
                xx = (np.arange(2048)+tx*2048)*(3600/t.width)
                yy = (np.arange(2048)+ty*2048)*(3600/t.height)
                return 20.+(base_x+xx+(base_y+yy[:,None])*2)*.25

        t = Linear(None)
        q = t.block(dem.NX-1,40*16-1,90)
        xy = np.arange(3375,3600)
        np.testing.assert_array_equal(q,2080+xy+2*xy[:,None])
        self.assertEqual(t.used,{dem.url_for(y,x,90) for y in (49,50) for x in (179,-180)})

    def test_bounded_raster_inflate(self):
        t = cogread.Tiff(None,tile_h=3,tile_w=3)
        for payload in (zlib.compress(b'x'*10),zlib.compress(b'x'*8),zlib.compress(b'x'*9)+b'x',
                        zlib.compress(b'x'*9)[:-1]):
            with self.assertRaises(ValueError):
                t.decode_tile(payload)
        t.tile_h = 2**30
        with self.assertRaises(ValueError):
            t.decode_tile(zlib.compress(b''))


class Pack(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = Path(d.name)
        self.dest = self.root/'out'
        self.path = self.dest/dem.PACK
        self.cache = self.root/'cache'

    def make(self,lat=-33.96,lon=18.41,expected=-82.5,res=30):
        tile = flat(expected,1024 if res==30 else 2048)
        def read(cache,url,off,n):
            if f'-{res}m.' not in url:
                raise MissingTile(url)
            south = -35 if 'S35_00_E018' in url and res == 90 else -34
            self.assertEqual(url,dem.url_for(south,18,res))
            if not off:
                return (header(south,18,len(tile)) if res==30 else header(south,18,len(tile),width=1200,height=1200,side=2048)),''
            self.assertEqual(n,len(tile))
            return tile,''
        with patch.object(RangeCache,'_download',read):
            return dem.build(self.cache,self.dest,lat,lon,.5,online=True)

    def test_cached_source_roundtrip(self):
        for res in (30,90):
            with self.subTest(res=res),tempfile.TemporaryDirectory(dir=self.root) as folder:
                self.cache = Path(folder)/'cache'
                receipt = self.make(res=res)
                self.assertEqual(receipt['elevations_m'],[-82.5])
                self.assertEqual(receipt['sheets'],2 if res==90 else 1)
                self.assertEqual(receipt[f'glo{res}'],receipt['tiles'])
                archive = dem.read_center(self.path,-33.96,18.41)
                self.assertAlmostEqual(archive['raw_m'],-82.5,places=6)
                with patch('urllib.request.build_opener',side_effect=AssertionError):
                    repacked = dem.build(self.cache,self.dest,-33.96,18.41,.5)
                self.assertEqual((repacked['requests'],repacked['sha256']),(0,receipt['sha256']))
                self.assertEqual(hashlib.sha256(self.path.read_bytes()).hexdigest(),receipt['sha256'])

    def test_partial_or_unsupported_center_does_not_replace_current_pack(self):
        self.make()
        original = self.path.read_bytes()
        with patch.object(RangeCache,'_download',side_effect=MissingTile):
            with self.assertRaisesRegex(ValueError,'no complete'):
                dem.build(self.cache,self.dest,-33.96,18.41,.5,online=True,extra=((10,30),))
        self.assertEqual(self.path.read_bytes(),original)
        for i in (0,50,64,93,len(original)-1):
            changed = bytearray(original)
            changed[i] ^= 1
            self.path.write_bytes(changed)
            with self.assertRaises(ValueError):
                dem.read_center(self.path,-33.96,18.41)

    def test_corrupt_float_rejected(self):
        for v in (-501,10003,float('nan')):
            with tempfile.TemporaryDirectory(dir=self.root) as folder:
                self.cache = Path(folder)
                with self.assertRaisesRegex(ValueError,'no complete'):
                    self.make(expected=v)
        self.assertFalse(self.path.exists())


if __name__ == '__main__':
    unittest.main()
