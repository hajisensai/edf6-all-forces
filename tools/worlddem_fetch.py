"""Prepare an optional offline EarthRange height archive from public Copernicus COGs.

Only the explicitly requested region is prefetched. No runtime HTTP. The game
uses its existing terrain where a source sheet or a complete block is absent.
Source conventions: https://copernicus-dem-30m.s3.amazonaws.com/readme.html
"""
from __future__ import annotations

import argparse
from collections import OrderedDict
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import struct
import tempfile
import zlib

import numpy as np

import _paths  # noqa: F401
import cogread
from earth_ranges import MissingTile, RangeCache

PACK = 'EDF6VehicleCrew.worlddem.bin'
HEADER = struct.Struct('<4s7IQQIIII')
ENTRY = struct.Struct('<IIQII')
SIDE, DENSITY, BLOCKS, SCALE, BIAS = 225, 3600, 16, 4, 500
MAX_BLOCKS = 2048
NX, NY = 360*BLOCKS, 180*BLOCKS
CREDIT = ('Copernicus Digital Elevation Model GLO-30 Public / GLO-90. '
          'Produced using Copernicus WorldDEM-30 © DLR e.V. 2010-2014 and © Airbus Defence and Space '
          'GmbH 2014-2018 provided under COPERNICUS by the European Union and ESA; all rights reserved. '
          'The organisations in charge of the Copernicus programme by law or by delegation do not incur '
          'any liability for any use of the Copernicus WorldDEM-30. '
          'https://registry.opendata.aws/copernicus-dem/ '
          'https://dataspace.copernicus.eu/explore-data/data-collections/copernicus-contributing-missions/'
          'collections-description/COP-DEM '
          'Subset, bilinear resampling onto a one arc-second lattice and rounding to 0.25 m. '
          'Surface heights may include canopy and buildings. Not for navigation.')


def url_for(south: int, west: int, resolution: int) -> str:
    if not (-90 <= south < 90 and -180 <= west < 180 and resolution in (30,90)):
        raise ValueError('invalid Copernicus sheet')
    lat,lon = ('N' if south >= 0 else 'S'), ('E' if west >= 0 else 'W')
    name = f'Copernicus_DSM_COG_{resolution//3}_{lat}{abs(south):02d}_00_{lon}{abs(west):03d}_00_DEM'
    return f'https://copernicus-dem-{resolution}m.s3.eu-central-1.amazonaws.com/{name}/{name}.tif'


def region(lat: float, lon: float, radius_km: float) -> list[tuple[int,int]]:
    # A spherical bounding box and enough context for the 16" feather plus interpolation.
    if not (-90 < lat < 90 and -180 <= lon <= 180 and 0 < radius_km <= 100):
        raise ValueError('expected an off-pole coordinate and 0 < radius_km <= 100')
    angle = radius_km/6371.0088
    dy = math.degrees(angle)
    dx = (180. if abs(lat)+dy >= 90. else
          math.degrees(math.asin(min(1.,math.sin(angle)/math.cos(math.radians(lat))))))
    margin = 18./DENSITY
    y0 = max(0,math.floor((90-lat-dy-margin)*BLOCKS))
    y1 = min(NY-1,math.floor((90-lat+dy+margin)*BLOCKS))
    x0 = math.floor((lon+180-dx-margin)*BLOCKS)
    x1 = math.floor((lon+180+dx+margin)*BLOCKS)
    if min(NX,x1-x0+1)*(y1-y0+1) > MAX_BLOCKS:
        raise ValueError('region spans too many blocks, use a smaller radius')
    return [(bx,by) for by in range(y0,y1+1) for bx in sorted({i % NX for i in range(x0,x1+1)})]


def parse_sheet(head: bytes, south: int, west: int, resolution: int) -> cogread.Tiff:
    if len(head) != cogread.HEADER_BYTES:
        raise ValueError('incomplete Copernicus header')
    try:
        t = cogread.Tiff.open(lambda a,b:head[a:b+1])
        ox,oy = t.origin()
    except (IndexError, KeyError, TypeError, OverflowError, ZeroDivisionError, struct.error) as e:
        raise ValueError('malformed Copernicus header') from e
    div = resolution//30
    expected_h, tile = 3600//div, 1024 if div == 1 else 2048
    band = abs(south+.5)
    expected_w = next(w for limit,w in ((50,3600),(60,2400),(70,1800),(80,1200),(85,720),(90,360)) if band < limit)
    if (t.height != expected_h or t.width*div != expected_w
            or (t.tile_w,t.tile_h) != (tile,tile) or t.samples != 1 or t.bits != 32
            or t.predictor != 3 or t.compression not in (8,32946) or t.sample_format != 3
            or t.keys.get(2048) != 4326 or len(t.offsets) != t.tiles_across*t.tiles_down
            or len(t.counts) != len(t.offsets)
            or not all(abs(a-b) <= 1.e-8 for a,b in ((ox,west),(oy,south+1),(t.scale[0]*t.width,1.),
                                                    (t.scale[1]*t.height,1.)))):
        raise ValueError('unexpected Copernicus raster grid, origin or data type')
    return t


class Terrain:
    """Sample each source row in its own latitude band.

    Pixel zero is the north-west point, not the centre of a one-degree
    box. The final east and south nodes belong to the adjacent sheets.
    """
    def __init__(self, cache: RangeCache):
        self.cache = cache
        self.sheets: dict[str,cogread.Tiff] = {}
        self.missing: set[str] = set()
        self.sources: dict[str,dict] = {}
        self.tiles = OrderedDict()
        self.used = set()

    def sheet(self, south: int, west: int, resolution: int) -> tuple[str,cogread.Tiff]:
        if south < -90:
            raise MissingTile('no grid beyond the South Pole')
        url = url_for(south,west,resolution)
        if url in self.missing:
            raise MissingTile(url)
        if url not in self.sheets:
            try:
                data = self.cache.range(url,0,cogread.HEADER_BYTES)
            except MissingTile:
                self.missing.add(url)
                raise
            t = self.sheets[url] = parse_sheet(data,south,west,resolution)
            self.sources[url] = dict(grid=[t.width,t.height], header_sha256=hashlib.sha256(data).hexdigest(), ranges={})
        self.used.add(url)
        return url,self.sheets[url]

    def tile(self, url: str, t: cogread.Tiff, tx: int, ty: int):
        key = url,tx,ty
        if key in self.tiles:
            self.tiles.move_to_end(key)
            return self.tiles[key]
        off,n = t.tile_range(tx,ty)
        if type(off) is not int or type(n) is not int or off < 8 or not 0 < n <= 4*t.tile_w*t.tile_h+65536:
            raise ValueError('invalid elevation tile coordinates')
        data = self.cache.range(url,off,n)
        try:
            block = t.decode_tile(data)
        except zlib.error as exc:
            raise ValueError('invalid Copernicus tile') from exc
        if len(self.tiles) >= 4:
            self.tiles.popitem(last=False)
        self.tiles[key] = block
        self.sources[url]['ranges'][f'{off}+{n}'] = hashlib.sha256(data).hexdigest()
        return block

    def nodes(self, south, west, resolution, x, y):
        """Fetch a Cartesian product of integer indices from at most two east-west sheets."""
        result = np.empty((len(y),len(x)),np.float64)
        _,first = self.sheet(south,west,resolution)
        for next_sheet in (False,True):
            columns = (x >= first.width) == next_sheet
            if not columns.any():
                continue
            url,t = self.sheet(south, (west + int(next_sheet)+180)%360-180, resolution)
            if t.width != first.width:
                raise ValueError('inconsistent GLO sheet widths in one band')
            ix = x[columns] % t.width
            tx,ty = ix//t.tile_w,y//t.tile_h
            for i in np.unique(tx):
                cx = tx == i
                for j in np.unique(ty):
                    cy = ty == j
                    plane = self.tile(url,t,int(i),int(j))
                    raw = plane[np.ix_(y[cy] % t.tile_h, ix[cx] % t.tile_w)]
                    if ((t.nodata is not None and (raw == t.nodata).any()) or not np.isfinite(raw).all()
                            or raw.min() < -BIAS or raw.max() > 10000.):
                        raise MissingTile('incomplete elevation data')
                    result[np.ix_(cy,np.flatnonzero(columns)[cx])] = raw
        return result

    def row_grid(self, south, west, resolution, ix, iy):
        """Horizontal interpolation, including non-integer 1.5 arc-second spacing."""
        _,t = self.sheet(south,west,resolution)
        left,rem = np.divmod(ix*t.width,DENSITY)
        a = self.nodes(south,west,resolution,left,iy)
        if rem.any():
            b = self.nodes(south,west,resolution,left+(rem != 0),iy)
            a += (b-a)*(rem/DENSITY)
        return a

    def block(self,bx: int,by: int,resolution: int):
        self.used.clear()
        south,west = 89-by//BLOCKS, bx//BLOCKS-180
        ix = bx%BLOCKS*SIDE+np.arange(SIDE,dtype=np.int64)
        iy = by%BLOCKS*SIDE+np.arange(SIDE,dtype=np.int64)
        stride = resolution//30
        top,rem = np.divmod(iy,stride)
        a = self.row_grid(south,west,resolution,ix,top)
        if rem.any():
            bottom = top+(rem != 0)
            b = np.empty_like(a)
            for below in (False,True):
                part = (bottom >= DENSITY//stride) == below
                if part.any():
                    b[part] = self.row_grid(south-int(below),west,resolution,ix,bottom[part]%(DENSITY//stride))
            a += (b-a)*(rem/stride)[:,None]
        return np.floor((a+BIAS)*SCALE+.5).astype('<u2')


def center_sample(blocks,lat,lon):
    """Bilinear height of the quantised archive, independent of the in-game projection."""
    x = ((lon+180.)%360.)*DENSITY
    y = (90.-lat)*DENSITY
    col,row = math.floor(x),math.floor(y)
    value = 0.
    for dy,fy in enumerate((1.-(y-row),y-row)):
        for dx,fx in enumerate((1.-(x-col),x-col)):
            if fx*fy == 0.:
                continue
            bx,px = divmod((col+dx)%(NX*SIDE),SIDE)
            by,py = divmod(row+dy,SIDE)
            if (bx,by) not in blocks:
                raise ValueError('no complete elevation block at the requested coordinate')
            value += (int(blocks[bx,by][py,px])/SCALE-BIAS)*fx*fy
    return value


def _write(directory: Path, body, entries, credit: bytes) -> Path:
    if not entries or len(entries) > MAX_BLOCKS or not 0 < len(credit) <= 8*1024**2:
        raise ValueError('unexpected elevation archive size')
    start = HEADER.size+len(entries)*ENTRY.size+len(credit)
    index = b''.join(ENTRY.pack(bx,by,start+off,n,crc) for bx,by,off,n,crc in entries)
    head = HEADER.pack(b'EDWG',1,SIDE,DENSITY,SCALE,len(entries),ENTRY.size,len(credit),
                       HEADER.size,start+body.tell(),zlib.crc32(index),zlib.crc32(credit),BIAS,0)
    path = directory/PACK
    temp = None
    try:
        with tempfile.NamedTemporaryFile(dir=directory,prefix=PACK+'.',suffix='.part',delete=False) as out:
            temp = Path(out.name)
            out.write(head)
            out.write(index)
            out.write(credit)
            body.seek(0)
            shutil.copyfileobj(body,out)
        os.replace(temp,path)
    finally:
        if temp is not None:
            temp.unlink(missing_ok=True)
    return path


def build(cache: Path, output: Path, lat: float, lon: float, radius_km: float = 6., *,
          online: bool = False, max_bytes: int = 64*1024**2, resolution: str = 'auto',
          extra: tuple[tuple[float,float],...] = ()) -> dict:
    points = ((lat,lon),*extra)
    if len(points) > 128 or resolution not in ('auto','30','90'):
        raise ValueError('invalid resolution or too many centres')
    want = {p for a,b in points for p in region(a,b,radius_km)}
    if len(want) > MAX_BLOCKS:
        raise ValueError('too many elevation blocks')
    net = RangeCache(cache,online,max_bytes)
    source = Terrain(net)
    rows,skipped = [],[]
    used = set()
    low_res = []
    centers = {((math.floor(((b+180.)%360)*DENSITY)+dx)//SIDE%NX,
                (math.floor((90.-a)*DENSITY)+dy)//SIDE) for a,b in points for dx in (0,1) for dy in (0,1)}
    samples = {}
    output.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryFile(dir=output) as body:
        for bx,by in sorted(want,key=lambda k:(k[1],k[0])):
            for res in ((30,90) if resolution == 'auto' else (int(resolution),)):
                try:
                    block = source.block(bx,by,res)
                except MissingTile:
                    continue
                if (bx,by) in centers:
                    samples[bx,by] = block
                used.update(source.used)
                if res == 90:
                    low_res.append([bx,by])
                data = zlib.compress(block.tobytes(),6)
                rows.append((bx,by,body.tell(),len(data),zlib.crc32(data)))
                body.write(data)
                break
            else:
                skipped.append([bx,by])
        heights = [center_sample(samples,a,b) for a,b in points]
        metadata = dict(attribution=CREDIT,sources={k:source.sources[k] for k in sorted(used)},glo90=low_res,
                        omitted=skipped,units='0.25 m with -500 m offset',points='NW inclusive, SE exclusive')
        credit = json.dumps(metadata,sort_keys=True,ensure_ascii=False,separators=(',',':')).encode('utf8')
        path = _write(output,body,rows,credit)
    with path.open('rb') as f:
        digest = hashlib.file_digest(f,'sha256').hexdigest()
    return dict(file=path.name,sha256=digest,bytes=path.stat().st_size,tiles=len(rows),missing=len(skipped),
                glo30=len(rows)-len(low_res),glo90=len(low_res),sheets=len(used),elevations_m=heights,
                downloaded_bytes=net.bytes_down,requests=net.requests)


def read_center(path: Path,lat: float,lon: float) -> dict:
    """Independently parse the staged archive to verify the configured in-game coordinate."""
    if not (-90 < lat < 90 and -180 <= lon <= 180):
        raise ValueError('invalid DEM validation coordinate')
    lat,lon = float(np.float32(lat)),float(np.float32(lon))
    cells = {((math.floor(((lon+180.)%360)*DENSITY)+dx)//SIDE%NX,
              (math.floor((90.-lat)*DENSITY)+dy)//SIDE) for dx in (0,1) for dy in (0,1)}
    selected = {}
    with path.open('rb') as f:
        raw = f.read(HEADER.size)
        if len(raw) != HEADER.size:
            raise ValueError('short elevation header')
        h = HEADER.unpack(raw)
        if (h[:5] != (b'EDWG',1,SIDE,DENSITY,SCALE) or not 0 < h[5] <= MAX_BLOCKS or h[6] != ENTRY.size
                or not 0 < h[7] <= 8*1024**2 or h[8] != HEADER.size or h[9] != path.stat().st_size or h[12:] != (BIAS,0)):
            raise ValueError('unexpected elevation header')
        index,meta = f.read(ENTRY.size*h[5]),f.read(h[7])
        if (len(index) != h[5]*ENTRY.size or len(meta) != h[7] or zlib.crc32(index) != h[10]
                or zlib.crc32(meta) != h[11] or not json.loads(meta.decode('utf8')).get('attribution')):
            raise ValueError('invalid elevation directory or credit')
        previous = (-1,-1)
        for bx,by,off,n,crc in ENTRY.iter_unpack(index):
            if ((by,bx) <= previous or bx >= NX or by >= NY or not 0 < n <= 2*SIDE*SIDE+1024
                    or off != f.tell() or off+n > h[9]):
                raise ValueError('invalid elevation entry')
            data = f.read(n)
            if len(data) != n or zlib.crc32(data) != crc:
                raise ValueError('invalid elevation checksum')
            previous = (by,bx)
            if (bx,by) in cells:
                dec = zlib.decompressobj()
                plain = dec.decompress(data,2*SIDE*SIDE+1)
                if len(plain) != 2*SIDE*SIDE or not dec.eof or dec.unused_data or dec.unconsumed_tail:
                    raise ValueError('bad elevation block')
                arr = np.frombuffer(plain,dtype='<u2').reshape(SIDE,SIDE)
                if arr.max() > (BIAS+10000)*SCALE:
                    raise ValueError('out of range elevation value')
                selected[bx,by] = arr
        if f.tell() != h[9]:
            raise ValueError('trailing elevation payload')
    return dict(tiles=h[5],lat=lat,lon=lon,raw_m=center_sample(selected,lat,lon))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('output',type=Path)
    ap.add_argument('lat',type=float)
    ap.add_argument('lon',type=float)
    ap.add_argument('--also',nargs=2,metavar=('LAT','LON'),type=float,action='append',default=[])
    ap.add_argument('--radius-km',type=float,default=6.)
    ap.add_argument('--cache',type=Path)
    ap.add_argument('--online',action='store_true',help='allow bounded public raster requests for these regions')
    ap.add_argument('--max-mib',type=int,default=64)
    ap.add_argument('--resolution',choices=('auto','30','90'),default='auto')
    args = ap.parse_args()
    try:
        result = build(args.cache or args.output/'cache',args.output,args.lat,args.lon,args.radius_km,
                       online=args.online,max_bytes=args.max_mib*1024**2,resolution=args.resolution,
                       extra=tuple(tuple(p) for p in args.also))
    except (ValueError,OSError) as error:
        ap.error(str(error))
    print(json.dumps(result,ensure_ascii=False))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
