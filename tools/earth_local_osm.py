"""Prepare real, local Overpass outlines over an offline EarthRange EDWG.

  python -B tools/earth_local_osm.py INPUT OUTPUT LAT LON --half 256 [--dem FILE] [--game GAME]

INPUT contains unmodified buildings.json, roads.json and water.json from
Overpass out geom, plus <name>.query.txt with the source, date and ODbL
notice. This program never contacts a service or installs anything.
Only --game builds EDF's local collision and object packs. Keep those
packs on the player's machine. Outputs use the EarthRange sphere, not the
ellipsoidal transverse Mercator grid of a named survey.
"""
from __future__ import annotations

import argparse
from collections import Counter
from dataclasses import replace
import hashlib
import json
import math
from pathlib import Path
import re
import struct
import zlib

import numpy as np

import _paths  # noqa: F401
import building_far
import building_footprints as bf
import building_gen as bg
import building_plan
import geoproj
import worlddem_fetch as dem
import worldsurface as ws

SITE = 'EARTHLOCAL'
NAME = 'AF_PLACE_' + SITE
RADIUS = 6371008.8
ATTRIBUTION = ('© OpenStreetMap contributors. Roads, water and building outlines derived from OSM. '
               'https://www.openstreetmap.org/copyright ODbL 1.0 https://opendatacommons.org/licenses/odbl/1-0/ . '
               'Selected geometry, reprojected and quantised. Storey-based heights, building details, road widths '
               'where missing and water depths are approximations. Not for navigation.')


def coordinate(lat: float, lon: float) -> tuple[float,float]:
    if not (abs(lat) < 89 and abs(lon) <= 180):
        raise ValueError('invalid local geographic coordinate')
    return float(np.float32(lat)) or 0., float(np.float32(lon)) or 0.


def bits(deg: float) -> int:
    return struct.unpack('<i',struct.pack('<f',deg))[0]


def sphere(lat,lon,a,b):
    """East and north in the exact rotation used by Earth::Coordinates."""
    phi = np.radians(lat)
    c,s = np.cos(phi),np.sin(phi)
    sa,ca = math.sin(math.radians(a)),math.cos(math.radians(a))
    d = np.radians(lon-b)
    x0,y = c*np.cos(d),c*np.sin(d)
    x,z = ca*x0+sa*s,-sa*x0+ca*s
    return RADIUS*np.arctan2(y,x),RADIUS*np.arctan2(z,np.hypot(x,y))


def geographic(e,n,a,b):
    x,y,z = np.cos(n/RADIUS)*np.cos(e/RADIUS),np.cos(n/RADIUS)*np.sin(e/RADIUS),np.sin(n/RADIUS)
    sa,ca = math.sin(math.radians(a)),math.cos(math.radians(a))
    u = ca*x-sa*z
    lat = np.degrees(np.arctan2(sa*x+ca*z,np.hypot(u,y)))
    lon = b+np.degrees(np.arctan2(y,u))
    return np.round(lat,10), (np.round(lon,10)+180.)%360.-180.


def project(paths,lat,lon,west):
    """Preserve OSM parser semantics. Those readers return local WGS84 TM coordinates."""
    if not paths:
        return
    p = np.vstack(paths)
    sign = -1 if west else 1
    la,lo = geoproj.tm_inverse(sign*p[:,0],p[:,1],lat,lon)
    e,n = sphere(la,lo,lat,lon)
    if not np.isfinite(e+n).all():
        raise ValueError('invalid projection')
    rows = np.column_stack((sign*e,n))
    start = 0
    for path in paths:
        path[:] = rows[start:start+len(path)]
        start += len(path)


def read_source(directory: Path, kind: str, lat: float, lon: float) -> tuple[dict,dict]:
    path = directory/(kind+'.json')
    note = directory/(kind+'.query.txt')
    if path.stat().st_size > 64*1024**2 or note.stat().st_size > 64*1024:
        raise ValueError(f'{kind} snapshot too large')
    evidence = note.read_text(encoding='utf-8-sig')
    if not all(p in evidence for p in ('ODbL','out geom','OpenStreetMap')):
        raise ValueError(f'{kind} missing provenance or out geom')
    boxes = re.findall(r'\(\s*(-?[\d.]+),\s*(-?[\d.]+),\s*(-?[\d.]+),\s*(-?[\d.]+)\)',evidence)
    if not any(south<=lat<=north and (west<=lon<=east if west<east else lon>=west or lon<=east)
               for south,west,north,east in (map(float,box) for box in boxes)):
        raise ValueError(f'{kind} receipt excludes the configured centre')
    raw = path.read_bytes()
    sha = hashlib.sha256(raw).hexdigest()
    stated = re.findall(r'\b[0-9a-fA-F]{64}\b',evidence)
    if stated and sha not in (s.lower() for s in stated):
        raise ValueError(f'{kind} hash disagrees with the local receipt')
    doc = json.loads(raw)
    rows = doc.get('elements') if isinstance(doc,dict) else None
    if not isinstance(rows,list) or len(rows)>100000 or doc.get('remark'):
        raise ValueError(f'{kind} incomplete or invalid Overpass response')
    ids = set()
    points = 0
    for item in rows:
        if not isinstance(item,dict) or not isinstance(item.get('tags',{}),dict):
            raise ValueError(f'invalid {kind} record')
        key = item.get('type'),item.get('id')
        if (key[0] not in ('way','relation') or type(key[1]) is not int or key[1]<=0 or key in ids):
            raise ValueError(f'invalid or duplicate {kind} identity')
        ids.add(key)
        members = item.get('members') if key[0]=='relation' else [item]
        if not isinstance(members,list) or len(members)>8192:
            raise ValueError('malformed multipolygon')
        for part in members:
            if not isinstance(part,dict):
                raise ValueError('bad relation member')
            if part.get('type') != 'way':
                continue
            line = part.get('geometry')
            if not isinstance(line,list) or not 2<=len(line)<=32768:
                raise ValueError(f'missing or invalid {kind} way geometry')
            points += len(line)
            if points>1500000:
                raise ValueError('too many points for a local survey')
            for point in line:
                if (not isinstance(point,dict) or type(point.get('lat')) not in (int,float)
                        or type(point.get('lon')) not in (int,float) or not abs(point['lat'])<=90
                        or not abs(point['lon'])<=180):
                    raise ValueError('invalid geographic coordinates')
    return doc,dict(sha256=sha,elements=len(rows),vertices=points,
                    timestamp=doc.get('osm3s',{}).get('timestamp_osm_base',''))


def stamp(field,lattice,rings,value,only_empty=False):
    """Even-odd polygon fill on the affected grid subset. No expansion of sub-grid footprints."""
    pts = np.vstack(rings)
    lo = np.floor((np.min(pts,axis=0)-lattice.lo)/lattice.step).astype(int).clip(0,lattice.n)
    hi = (np.ceil((np.max(pts,axis=0)-lattice.lo)/lattice.step).astype(int)+1).clip(0,lattice.n)
    if not (hi>lo).all():
        return 0
    span = hi-lo
    box = ws.Lattice(int((max(span)//2)*lattice.step),lattice.step)
    shift = lattice.lo+lo*lattice.step-box.lo
    dst = field[lo[1]:hi[1],lo[0]:hi[0]]
    mask = ws.fill_areas(box,[r-shift for r in rings])[:span[1],:span[0]]
    if only_empty:
        mask &= dst==0
    dst[mask] = value
    return int(np.count_nonzero(mask))


def ground_outlines(surface,rows,lat,lon,half):
    """Missing vertical observations contribute only an optional 2D land-use layer.

    Discard the generic heights that the shared OSM footprint parser assigns
    to unmeasured buildings. No model, rigid body or destruction id is made.
    """
    lattice = ws.near_lattice()
    shapes = bf.from_overpass(dict(elements=rows),lat,lon)
    project([p for fp in shapes for p in [fp.outer,*fp.holes]],lat,lon,False)
    total = painted = nodes = 0
    for fp in shapes:
        if np.abs(fp.outer).max()>half:
            continue
        area = [r*[-1.,1.] for r in [fp.outer,*fp.holes]]
        extra = stamp(surface.cls,lattice,area,ws.BUILT,True)
        total += 1
        painted += int(extra>0)
        nodes += extra
    return dict(complete=total,represented=painted,nodes=nodes)


def make_surface(roads,areas,rivers,lat,lon):
    project([r.pts for r in roads]+[p for ar in areas for p in ar]+[p for p,_ in rivers],lat,lon,True)
    lattice = ws.near_lattice()
    wet = np.zeros((lattice.n,lattice.n),bool)
    bridge = np.zeros_like(wet)
    wide = np.zeros_like(wet)
    lines = []
    for r in roads:
        if np.any(np.abs(r.pts)>100000.):
            raise ValueError('road extends too far from the local grid')
        road = ws.cut_road(r)
        if len(road.pts)<2:
            continue
        # Preserve the previous and next vertex at every block boundary.
        if np.min(np.max(np.abs(road.pts),axis=1)) > 6400:
            continue
        lines.append(road)
        if road.flags & ws.FLAG_BRIDGE:
            ws.near_line(lattice,road.pts,road.width/2.+4.,bridge)
        if road.kind==ws.ROAD_ASPHALT and road.width>=ws.PAINT_ROADS_FROM:
            ws.near_line(lattice,road.pts,road.width*.5,wide)
    for rings in areas:
        if any(np.any(np.abs(ring)>500000.) for ring in rings):
            raise ValueError('water polygon does not fit the local projection')
        stamp(wet,lattice,rings,True)
    for line,width in rivers:
        ws.near_line(lattice,line,max(width/2.,lattice.step*.75),wet)
    wet &= ~bridge
    # The optional layer cannot carve a depth step at the edge of EDWS.
    wet[[0,-1],:] = False
    wet[:,[0,-1]] = False
    mask = np.zeros(wet.shape,np.uint8)
    mask[wide] = ws.ASPHALT
    mask[wet] = ws.WATER
    mask[bridge] = ws.PAINT
    near_tint = ws.near_lattice(ws.TINT_NODE).n
    far = ws.FAR_NODES
    return ws.Surface(bits(lat),bits(lon),mask,ws.water_depth(wet),
                      np.zeros((near_tint,near_tint,3),np.uint8),np.zeros((far,far),np.uint8),
                      np.zeros((far,far,3),np.uint8),lines)


def source_nodes(path: Path, x, y):
    """Window of actual EDWG nodes. Require the 16" interpolation feather too."""
    lo_x,hi_x = int(x.min())-17,int(x.max())+18
    lo_y,hi_y = int(y.min())-17,int(y.max())+18
    if hi_x-lo_x>4096 or hi_y-lo_y>4096:
        raise ValueError('elevation window exceeds local survey grid')
    a = np.empty((hi_y-lo_y+1,hi_x-lo_x+1),np.uint16)
    side = dem.SIDE
    with path.open('rb') as src:
        head = dem.HEADER.unpack(src.read(dem.HEADER.size))
        index = {(bx,by):(off,n,crc) for bx,by,off,n,crc in
                 dem.ENTRY.iter_unpack(src.read(head[5]*dem.ENTRY.size))}
        for by in range(lo_y//side,hi_y//side+1):
            for bx in range(lo_x//side,hi_x//side+1):
                item = index.get((bx%dem.NX,by))
                if not item:
                    raise ValueError('building grid touches absent or feathered terrain, fetch a wider DEM')
                off,n,crc = item
                if not 0<n<=side*side*2+1024:
                    raise ValueError('invalid terrain tile size')
                src.seek(off)
                block = src.read(n)
                if len(block)!=n or zlib.crc32(block)!=crc:
                    raise ValueError('invalid terrain checksum')
                reader = zlib.decompressobj()
                decoded = reader.decompress(block,side*side*2+1)
                if len(decoded)!=side*side*2 or not reader.eof or reader.unused_data or reader.unconsumed_tail:
                    raise ValueError('bad terrain payload')
                tile = np.frombuffer(decoded,dtype='<u2').reshape(side,side)
                if tile.max()>(dem.BIAS+10000)*dem.SCALE:
                    raise ValueError('height out of range')
                y0,x0 = max(by*side,lo_y),max(bx*side,lo_x)
                y1,x1 = min(by*side+side,hi_y+1),min(bx*side+side,hi_x+1)
                a[y0-lo_y:y1-lo_y,x0-lo_x:x1-lo_x] = tile[y0-by*side:y1-by*side,x0-bx*side:x1-bx*side]
    return a.astype(np.int64),x-lo_x,y-lo_y,head[10]


class Ground:
    """The same 4 m vertices, 16.16 sampling and triangle diagonal as SiteTerrain."""
    def __init__(self, path,lat,lon,half,surface):
        dem.read_center(path,lat,lon)
        self.count = math.ceil((half+136.)/4.)
        steps = np.arange(-self.count,self.count+1,dtype=np.int64)
        gx,gz = np.meshgrid(steps,steps)
        la,lo = geographic(-4.*gx,4.*gz,lat,lon)
        lo = lon+(lo-lon+180.)%360.-180.
        unit = 65536
        u = np.floor((lo+180.)*(3600*unit)+.5).astype(np.int64)
        v = np.floor((90.-la)*(3600*unit)+.5).astype(np.int64)
        cells,x,y,self.crc = source_nodes(path,u>>16,v>>16)
        fx,fy = u&65535,v&65535
        top = cells[y,x]*(unit-fx)+cells[y,x+1]*fx
        bot = cells[y+1,x]*(unit-fx)+cells[y+1,x+1]*fx
        self.height = ((top*(unit-fy)+bot*fy+(1<<17))>>18)/unit-dem.BIAS
        self.floor = self.height-ws.depth_at(surface,gx,gz)/unit

    def sample(self,field,e,n):
        x,z = -e/4.,n/4.
        i,j = np.floor(x).astype(int),np.floor(z).astype(int)
        fx,fz = x-i,z-j
        i,j = i+self.count,j+self.count
        if i.min()<0 or j.min()<0 or i.max()>=2*self.count or j.max()>=2*self.count:
            raise ValueError('building exceeds terrain stencil')
        a,b,c,d = field[j,i],field[j,i+1],field[j+1,i],field[j+1,i+1]
        return np.where(fx+fz<=1.,a+fx*(b-a)+fz*(c-a),d+(1.-fx)*(c-d)+(1.-fz)*(b-d))

    def __call__(self,e,n):
        return self.sample(self.height,e,n)

    def bed(self,e,n):
        return self.sample(self.floor,e,n)


def plan_buildings(doc,lat,lon,half,ground,region,unmeasured=None):
    keep = []
    basis = {}
    drops = Counter()
    for item in sorted(doc['elements'],key=lambda r:(r['type'],r['id'])):
        tags = item.get('tags',{})
        height = bf._num(tags.get('height'))
        levels = bf._num(tags.get('building:levels'))
        if height and bf.MIN_HEIGHT<=height<bf.MAX_HEIGHT:
            how = 'height'
        elif levels and levels.is_integer() and 1<=levels<bf.MAX_HEIGHT/bf.STOREY_M:
            how = 'levels'
        else:
            drops['no_vertical_measurement'] += 1
            if unmeasured is not None:
                unmeasured.append(item)
            continue
        basis[f"osm:{item['type'][0]}{item['id']}"] = how
        keep.append(item)
    stats = bf.Stats()
    footprints = bf.from_overpass(dict(elements=keep),lat,lon,stats)
    project([ring for fp in footprints for ring in [fp.outer,*fp.holes]],lat,lon,False)
    accepted,errors,counts = [],[],Counter()
    seen = set()
    for fp in sorted(footprints,key=lambda f:f.key):
        if np.abs(fp.outer).max()>half:
            drops['outside_complete_box'] += 1
            continue
        try:
            placed = bg.place(fp,region,ground)
        except ValueError:
            drops['unsupported_geometry'] += 1
            continue
        if fp.roof=='flat' and placed.shape.roof!='flat':
            # Place() normally picks a regional default. Do not invent a pitched roof.
            placed.shape = replace(placed.shape,roof='flat',roof_height=0.,roof_tex='roof_flat')
            placed.height = placed.shape.height
        error = bg.placement_error(fp,placed)
        if (error[0]>.75 or error[1]>.12 or error[2]>.26 or len(fp.holes)!=len(placed.shape.holes())
                or placed.shape.skirt>=bg.SKIRT_MAX):
            drops['quantisation_or_slope'] += 1
            continue
        key = (tuple(placed.centre),placed.shape.rings,placed.yaw)
        if key in seen:
            drops['duplicate_outline'] += 1
            continue
        seen.add(key)
        errors.append(error)
        accepted.append(placed)
        counts[basis[fp.key.split('.')[0]]] += 1
    if len(accepted)>2048:
        raise ValueError('more than 2048 local buildings, use a smaller --half')
    groups = building_far.groups(accepted,bg.block_of,ground.bed)
    msg = '' if accepted else 'No complete OSM footprints with usable heights'
    placement = building_plan.Plan(SITE.lower(),'osm' if accepted else '',half,msg,accepted,groups)
    return placement,dict(buildings=len(accepted),groups=len(groups),height_basis=dict(counts),
                          skipped=dict(drops+stats.dropped),max_outline_error_m=max((p[0] for p in errors),default=0.),
                          max_wall_error_m=max((p[2] for p in errors),default=0.))


def native_files(plan: bytes, game: Path):
    """Compile locally against the owner's original physics and record envelopes."""
    import edf41_maps
    import streamworld_props as swp
    import streamworld_props_buildings as spb
    import worldbuildings_pack as wb
    source = edf41_maps.Archives(str(game))
    wood = dict(format=bg.FORMAT,version=bg.VERSION,data_version=bg.DATA_VERSION,block_m=swp.BLOCK,
                models={},packs=[],blocks=[],far=[])
    files = wb.make(SITE,plan,building_plan.dump_woods(wood),source.read(bg.DONOR_MAD),
                    source.read(f'{spb.DONOR_MAP}.MAC'))
    table = swp.read(files[NAME+'.PROPS'])
    if len(list(table.props()))!=len(building_plan.load(plan).placed) or not table.templates:
        raise ValueError('native properties did not retain all selected buildings')
    if not all(k==NAME+'.PROPS' or k.startswith('EDF6BLD_EARTHLOCAL_') for k in files):
        raise ValueError('unsupported local asset name')
    return files


def build(directory: Path, output: Path, lat: float, lon: float, *, height: Path | None=None,
          half: int=256, region: str='eu', game: Path | None=None, outlines: bool=False):
    import worldbuildings_pack as wb
    if not 48<=half<=1024 or region not in ('jp','eu'):
        raise ValueError('expected 48..1024 m half extent and supported region')
    lat,lon = coordinate(lat,lon)
    if output.exists():
        raise ValueError('choose an unused output folder')
    docs,refs = {},{}
    for kind in ('buildings','roads','water'):
        docs[kind],refs[kind] = read_source(directory,kind,lat,lon)
    roads = ws.read_roads(docs['roads'],lat,lon,0,0)
    areas,rivers = ws.read_water(docs['water'],lat,lon,0,0)
    surface = make_surface(roads,areas,rivers,lat,lon)
    ground = Ground(height or directory/dem.PACK,lat,lon,half,surface)
    unmeasured = [] if outlines else None
    plan,report = plan_buildings(docs['buildings'],lat,lon,half,ground,region,unmeasured)
    if outlines:
        report['outlines_only'] = ground_outlines(surface,unmeasured,lat,lon,half)
    if not (surface.roads or surface.cls.any() or plan.placed):
        raise ValueError('no measured urban features at this coordinate')
    data = building_plan.dump(plan)
    tag = f'OSM1_{ground.crc:08X}_' + ('B' if plan.placed else 'S')
    cover = ws.pack({tag:surface},json.dumps(dict(credit=ATTRIBUTION,sources=refs),ensure_ascii=False,sort_keys=True))
    if len(cover)>32*1024**2:
        raise ValueError('EDWS local layer too large')
    files = native_files(data,game) if game and plan.placed else {}
    files[NAME+'.EDWS'] = cover
    if game and plan.placed:
        files[NAME+'.PACKS'] = wb.pack_list({k:(len(v),zlib.crc32(v)) for k,v in files.items()})
    report.update(latitude=lat,longitude=lon,half=half,terrain_key=tag,roads=len(surface.roads),water_areas=len(areas),
                  rivers=len(rivers),wet=int(np.count_nonzero(surface.depth)),bridges=sum(bool(r.flags&ws.FLAG_BRIDGE)
                  for r in surface.roads),center_m=float(ground.height[ground.count,ground.count]),native=bool(game),
                  attribution=ATTRIBUTION,sources=refs,modeling='Generated walls, facade and roof. Levels use 3 m/storey.')
    report['files'] = {k:dict(bytes=len(v),sha256=hashlib.sha256(v).hexdigest()) for k,v in sorted(files.items())}
    folder = output/'MAP'
    folder.mkdir(parents=True,exist_ok=False)
    (output/(NAME+'.BLDG')).write_bytes(data)
    for key,raw in files.items():
        (folder/key).write_bytes(raw)
    (output/'survey.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf8')
    return report


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('input',type=Path)
    ap.add_argument('output',type=Path)
    ap.add_argument('latitude',type=float)
    ap.add_argument('longitude',type=float)
    ap.add_argument('--dem',type=Path)
    ap.add_argument('--game',type=Path,help='only for the local offline native package')
    ap.add_argument('--region',choices=('eu','jp'),default='eu')
    ap.add_argument('--half',type=int,default=256)
    ap.add_argument('--outlines',action='store_true',help='mark unmeasured outlines on the 8 m ground grid only')
    args = ap.parse_args()
    try:
        report = build(args.input,args.output,args.latitude,args.longitude,height=args.dem,game=args.game,
                       half=args.half,region=args.region,outlines=args.outlines)
    except (KeyError,ValueError,OSError,struct.error,zlib.error) as e:
        ap.error(str(e))
    print(json.dumps({k:v for k,v in report.items() if k not in ('files','sources','attribution')},ensure_ascii=False))


if __name__=='__main__':
    main()
