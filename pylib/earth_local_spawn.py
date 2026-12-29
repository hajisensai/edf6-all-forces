"""Offline, mission-bound spawn clearance for a compiled local EarthRange package.

Reads the owner's mission, SGO and Havok geometry. Emits a small translation
receipt, never a map, original model or mission. The armament and the script
are untouched. A caller may stage apply()'s bytes in a reversible session.
"""
from __future__ import annotations

import argparse
from collections import Counter
import hashlib
import json
import math
from pathlib import Path
import re
import struct
import sys

import numpy as np

import building_gen as bg
import building_hk
import building_plan
import detmath
import earth_local_files
import hkshape
import rmpa
import shkt_check as sc
import streamworld_props as swp
import worldsurface as ws

RANGE = Path('MISSION/EDF6/EDF6TR_RANGE')
ROOM = 'AF_PLACE_EARTHLOCAL'
CALL = re.compile(r'^\s*(CreateVehicle2|CreateFriend)\(\s*"([^"]+)"\s*,\s*"app:/object/([A-Za-z0-9_]+\.sgo)"\s*,',re.M|re.I)
CLEARANCE = .30
MAX_MOVE = 24
VERSION = 1


def sha(data):
    return hashlib.sha256(data).hexdigest()


def check(ok,what):
    if not ok:
        raise ValueError('EarthRange spawn: '+what)


def bindings(source: bytes, mission: bytes):
    text = mission.decode('utf-8-sig')
    rows = rmpa._records(source)
    counts = Counter(p.name for _,p in rows)
    points = {p.name:(off,p) for off,p in rows}
    out = []
    for i,(kind,key,model) in enumerate(CALL.findall(text)):
        check(key in points,'missing named transform')
        off,p = points[key]
        movable = counts[key]==1 and text.count('"'+key+'"')==1
        out.append((i+1,kind,key,model,off,p,movable))
    check(out,'no direct vehicle spawns')
    return out


def frame(p,*,zero=False):
    # The three constructors call the yaw-only named pose reader.
    dx,dz = (float(np.float32(p.face[i]-p.pos[i])) for i in (0,2))
    if zero and p.pos==p.face:
        # EDF.dll 0x6F83B0 explicitly initializes yaw to zero before
        # checking the XZ direction. Equal endpoints keep this branch.
        return np.eye(3)
    check(abs(dx)+abs(dz)>1.e-6,'undefined heading')
    yaw = float(np.float32(math.atan2(dx,dz)))
    c,s = math.cos(yaw),math.sin(yaw)
    return np.array([[c,0,-s],[0,1,0],[s,0,c]])


def shifted(p,dx,dz,*,zero=False):
    limit=256 if zero and p.pos==p.face else MAX_MOVE
    check(all(type(v) is int for v in (dx,dz)) and 0<dx*dx+dz*dz<=limit**2,'bad displacement')
    def at(v):
        return float(np.float32(v[0]+dx)),v[1],float(np.float32(v[2]+dz))
    xyz,face = at(p.pos),at(p.face)
    check(all(b-a==step for old,new in ((p.pos,xyz),(p.face,face)) for a,b,step in zip(old,new,(dx,0,dz))),
          'translation cannot be stored losslessly')
    return xyz,face


def layer(folder,dem):
    if str(Path(__file__).resolve().parents[1]/'tools') not in sys.path:
        sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
    import earth_local_osm as osm
    receipt = json.loads((folder/'survey.json').read_bytes())
    lat,lon = receipt['latitude'],receipt['longitude']
    files,stats = earth_local_files.validate(folder,dem,lat,lon)
    data = (folder/(ROOM+'.BLDG')).read_bytes()
    plan = building_plan.load(data)
    body = files['MAP/'+ROOM+'.PROPS'].read_bytes()
    table = swp.read(body)
    rows = list(table.props())
    spots = {p.pos()[::2]:p for p in plan.placed}
    check(len(spots)==len(plan.placed)==len(rows) and bool(spots),'incomplete footprints')
    shapes = []
    for row in rows:
        t=spots.get((row.x,row.z))
        check(t is not None and abs(t.dy-row.dy)<.001,'wrong footprint placement')
        shapes.append(t)
    cover = ws.Pack(files['MAP/'+ROOM+'.EDWS'].read_bytes())
    terrain = np.zeros((1537,1537),np.uint8)
    for j in range(12):
        for i in range(12):
            terrain[j*128:j*128+129,i*128:i*128+129] = cover.block(stats['terrain_key'],i-6,j-6).depth
    grid = osm.Ground(dem,lat,lon,max(768,receipt['half']),type('Bed',(),{'depth':terrain}))
    evidence = dict(survey=sha((folder/'survey.json').read_bytes()),plan=sha(data),props=sha(body),
                    lat=lat,lon=lon,terrain_key=stats['terrain_key'],grid=stats['hash'])
    grid.half = receipt['half']
    grid.cover = terrain
    grid.rectangles = []
    for p in rows:
        hull=np.asarray(table.templates[p.template].hull)
        if len(hull):
            grid.rectangles.append([p.x,p.z,math.cos(p.yaw),math.sin(p.yaw),*hull.min(0)[::2],*hull.max(0)[::2]])
    grid.rectangles=np.asarray(grid.rectangles)
    return grid,shapes,evidence


class Town:
    def __init__(self,terrain,buildings):
        self.terrain = terrain
        self.buildings = buildings
        self.surfaces = {}
        rows = [building_plan.outline(t) for t in buildings]
        self.low = np.array([[a[:,0].min(),t.ground-t.shape.skirt,a[:,1].min()] for t,a in zip(buildings,rows)])
        self.high = np.array([[a[:,0].max(),t.ground+t.height,a[:,1].max()] for t,a in zip(buildings,rows)])

    def height(self,p,x,z):
        return float(self.terrain.bed(np.array([-x]),np.array([z]))[0])+p.pos[1]

    def blocked(self,x,z):
        # Use the runtime's own spawn exclusion rectangle as a second
        # gate. Do not let its point correction undo the full-hull test.
        if self.terrain.cover[round(z/8)+768,round(x/8)+768]:
            return True
        if not len(self.terrain.rectangles):
            return False
        cx,cz,c,s,u0,v0,u1,v1=self.terrain.rectangles.T
        u,v=(x-cx)*c-(z-cz)*s,(x-cx)*s+(z-cz)*c
        return bool(((u>=u0-.6)&(u<=u1+.6)&(v>=v0-.6)&(v<=v1+.6)).any())

    def triangles(self,row):
        if row not in self.surfaces:
            t = self.buildings[row]
            ys = building_hk.pieces(t.shape,'check').ys
            v = np.concatenate([bg.collision_triangles(bg.slab_parts(t.shape,ys,i)) for i in range(len(ys)-1)]).astype(float)
            c,s = detmath.turn(t.yaw)
            points = v@np.array([[c,0,-s],[0,1,0],[s,0,c]])+t.pos()
            self.surfaces[row] = points,points.min(1),points.max(1)
        return self.surfaces[row]

    def hits(self,vehicle,anchor,*,clearance=0.,first=False):
        cloud,lo,hi,rad = vehicle
        a = lo+anchor-clearance
        b = hi+anchor+clearance
        rows = np.flatnonzero(((self.high>=a.min(0)) & (self.low<=b.max(0))).all(1))
        hits = []
        for r in rows:
            possible = np.flatnonzero(((a<=self.high[r]) & (b>=self.low[r])).all(1))
            if not len(possible):
                continue
            triangles,low,high = self.triangles(int(r))
            for k in possible:
                ids=np.flatnonzero(((low<=b[k]) & (high>=a[k])).all(1))
                if not len(ids):
                    continue
                v=(cloud[k]+anchor).tolist()
                for j in ids:
                    if sc.gjk_distance(v,triangles[j].tolist()) <= rad[k]+clearance:
                        hits.append((int(r),int(k)))
                        if first:
                            return hits
                        break
        return hits


def geometry(raw):
    if raw[:8]==sc.PACKFILE_MAGIC:
        import hkp_legacy
        original=hkp_legacy.read(raw)
        check(not original.dropped_by_migration,'unknown legacy shape')
        pieces=[]
        for b in original.bodies:
            if not b.leaves:
                continue
            check(not len(b.leaves.triangles),'legacy triangle soup')
            for leaf in b.leaves.convex:
                points=leaf.points@b.rotation.T+b.position
                check(len(points) and np.isfinite(points).all() and 0<=leaf.radius<10,'invalid legacy shape')
                pieces.append((points,leaf.radius))
        check(pieces,'no legacy convex shapes')
        return pieces
    systems = sc.Shkt(raw).systems
    check(len(systems)==1,'non-unique rigid body system')
    pieces = []
    for body in systems[0].bodies:
        if not body.shape:
            continue
        if body.shape.type.full_name in ('hknpCompoundShape','hknpCompressedMeshShape'):
            check(all(tuple(scale)==(1.,1.,1.) for _,_,scale,_ in hkshape.instances(body.shape)),
                  'non-unit instance scale')
        for pts,r in sc.pieces(body):
            v = np.asarray(pts)
            check(len(v) and np.isfinite(v).all() and 0<=r<10,'invalid convex geometry')
            pieces.append((v,r))
    check(bool(pieces),'empty rigid body assembly')
    return pieces


def vehicle(pieces,p,*,zero=False):
    rot = frame(p,zero=zero)
    cloud=[v@rot for v,r in pieces]
    rad=np.array([r for v,r in pieces])
    lo=np.array([q.min(0) for q in cloud])-rad[:,None]
    hi=np.array([q.max(0) for q in cloud])+rad[:,None]
    return cloud,lo,hi,rad



def _flight_parts(raw,spec):
    # body506.cpp installs just the tagged compound. Its points are
    # relative to the SGO centre. The other seven bodies are proxies.
    raw_centre=spec['heli_rigid_body'][0]
    centre=np.array([float(getattr(q,'value',q)) for q in raw_centre])
    check(centre.shape==(3,) and np.isfinite(centre).all(),'invalid airframe centre')
    systems=sc.Shkt(raw).systems
    check(len(systems)==1,'ambiguous airframe')
    bodies=[b for b in systems[0].bodies if b.name=='RagDollProxys.body']
    check(len(bodies)==1 and bodies[0].shape.type.full_name=='hknpCompoundShape','no flight compound')
    parts=sc.pieces(bodies[0])
    instances=hkshape.instances(bodies[0].shape)
    check(len(parts)==len(instances)>0 and all(tuple(scale)==(1.,1.,1.) for _,_,scale,_ in instances),
          'incomplete flight hull')
    return [(np.asarray(points)+centre,r) for points,r in parts]


def _surface_gap(terrain,v,at):
    """Conservative vertical separation for every proxy over every folded grid triangle.

    The maximum of a planar triangle clipped by a rectangle is attained
    at a corner, a grid vertex or an intersection of their edges.
    """
    xs,zs,levels=[],[],[]
    for lo,hi in zip(v[1]+at,v[2]+at):
        xx=[lo[0],hi[0],*range(4*math.ceil(lo[0]/4.),4*math.floor(hi[0]/4.)+1,4)]
        zz=[lo[2],hi[2],*range(4*math.ceil(lo[2]/4.),4*math.floor(hi[2]/4.)+1,4)]
        points=[(x,z) for x in xx for z in zz]
        for k in range(math.ceil((lo[0]+lo[2])/4.),math.floor((hi[0]+hi[2])/4.)+1):
            points.extend((x,4*k-x) for x in xx if lo[2]<=4*k-x<=hi[2])
            points.extend((4*k-z,z) for z in zz if lo[0]<=4*k-z<=hi[0])
        for x,z in points:
            xs.append(x)
            zs.append(z)
            levels.append(lo[1])
    return float(np.min(np.asarray(levels)-terrain.bed(-np.asarray(xs),np.asarray(zs))))


def _parked_points(town,v,p,others):
    """Reject occupied intervals in bulk before exact convex/triangle queries."""
    import earth_local_osm as osm
    limit=min(256,town.terrain.half)
    x0,_,z0=p.pos
    low,high=v[1].min(0),v[2].max(0)
    axis=np.arange(-limit,limit+1)
    dx,dz=np.meshgrid(axis,axis)
    x,z=dx+x0,dz+z0
    keep=((dx*dx+dz*dz>0)&(dx*dx+dz*dz<=limit*limit)&(x+low[0]>-limit)&(x+high[0]<limit)&
          (z+low[2]>-limit)&(z+high[2]<limit))
    x,z=x[keep],z[keep]
    if not len(x):
        return
    y=town.terrain.bed(-x,z)+p.pos[1]
    ok=town.terrain.cover[np.rint(z/8).astype(int)+768,np.rint(x/8).astype(int)+768]==0
    for a,b in others:
        ok &= ((x+high[0]+.38<a[0])|(x+low[0]-.38>b[0])|(z+high[2]+.38<a[2])|(z+low[2]-.38>b[2]))
    x,y,z=x[ok],y[ok],z[ok]
    # Screen by interior points. A hull enclosed in a closed building
    # must be refused even when none of its edges crosses an outer face.
    lattice=ws.Lattice(limit+4,1)
    raster=np.zeros((lattice.n,lattice.n),np.uint16)
    for i,t in enumerate(town.buildings):
        c,s=detmath.turn(t.yaw)
        holes=[np.column_stack([-t.centre[0]+c*r[:,0]-s*r[:,1],t.centre[1]-s*r[:,0]-c*r[:,1]])
               for r in t.shape.holes()]
        osm.stamp(raster,lattice,[building_plan.outline(t),*holes],i+1)
    floor=np.r_[np.nan,town.low[:,1]]
    roof=np.r_[np.nan,[t.ground+t.shape.height for t in town.buildings]]
    for q in v[0]:
        a,b,c=q.mean(0)
        index=raster[np.rint(z+c).astype(int)-lattice.lo,np.rint(x+a).astype(int)-lattice.lo]
        ok=(index==0)|(y+b<floor[index])|(y+b>roof[index])
        x,y,z=x[ok],y[ok],z[ok]
    # A positive separation of 8 cm covers two independent 3.05 cm
    # quantisation errors, one at the anchor and one at the wheel.
    for i in np.argsort(v[1][:,1],kind='stable'):
        lo,hi=v[1][i],v[2][i]
        for ux in (lo[0],hi[0]):
            for uz in (lo[2],hi[2]):
                if not len(x):
                    return
                ok=town.terrain.bed(-x-ux,z+uz)+.08 <= y+lo[1]
                x,y,z=x[ok],y[ok],z[ok]
    order=np.lexsort((z,x,(x-x0)**2+(z-z0)**2))
    for i in order:
        at=np.array([x[i],y[i],z[i]])
        if town.blocked(x[i],z[i]) or town.hits(v,at,clearance=.38,first=True):
            continue
        gap=_surface_gap(town.terrain,v,at)
        if .08<=gap<=1.0:
            yield int(x[i]-x0),int(z[i]-z0),gap


def _players(source,mission,town):
    keys=re.findall(r'^\s*CreatePlayer\(\s*"([^"]+)"',mission.decode('utf-8-sig'),re.M)
    named={p.name:p for p in rmpa.points(source)}
    check(keys and all(k in named for k in keys),'unresolved mission player')
    out=[]
    for key in keys:
        p=named[key]
        x,_,z=p.pos
        y=town.height(p,x,z)
        out.append((np.array([x-.6,y-1.,z-.6]),np.array([x+.6,y+1.8,z+.6])))
    return out

def inventory(mods,bindings,parked=False):
    import rootcpk
    archive = None
    def read(name):
        nonlocal archive
        check(re.fullmatch(r'[A-Za-z0-9_.-]+',name) and '..' not in name,'invalid reference')
        local=mods/'OBJECT'/name
        if local.is_file():
            return local.read_bytes()
        if archive is None:
            archive=rootcpk.Game(str(mods.parent))
        return archive.read('OBJECT',name)
    cached = {}
    result = []
    for slot,kind,name,model,off,p,movable in bindings:
        try:
            zero=bool(parked and movable and kind=='CreateVehicle2' and p.pos==p.face)
            frame(p,zero=zero)
            doc = read(model)
            spec = sc.load_plain(doc)
            ref = spec['ragdoll'][0].split('/')[-1]
            check(ref.lower().endswith('.shkt'),'unknown body package')
            flight=bool(parked and ref.lower().endswith('_airframe.shkt') and 'heli_rigid_body' in spec)
            check(not zero or (flight and '_parked_' in model.lower()),'unknown coincident point')
            cache_key=(ref,model if flight else None)
            if cache_key not in cached:
                data = read(ref)
                parts=_flight_parts(data,spec) if flight else geometry(data)
                cached[cache_key] = (parts,sha(data),data[:8]==sc.PACKFILE_MAGIC)
            pcs,digest,legacy = cached[cache_key]
            v = vehicle(pcs,p,zero=zero)
            proof = dict(slot=slot,model=model,sgo=sha(doc),rig=ref,rig_hash=digest,pieces=len(pcs),legacy=legacy)
            if parked:
                proof.update(zero=zero,flight=flight)
        except (KeyError,IndexError,TypeError,AttributeError,ValueError,OSError,struct.error) as error:
            v = None
            proof = dict(slot=slot,model=model,unsupported=type(error).__name__)
        result.append((v,proof))
    return result


def locations(p,others,vehicle,town):
    x0,_,z0 = p.pos
    _,lo,hi,_ = vehicle
    low,high=lo.min(0),hi.max(0)
    moves=sorted((dx*dx+dz*dz,dx,dz) for dx in range(-MAX_MOVE,MAX_MOVE+1) for dz in range(-MAX_MOVE,MAX_MOVE+1)
                 if 0<dx*dx+dz*dz<=MAX_MOVE**2)
    for _,dx,dz in moves:
        try:
            shifted(p,dx,dz)
        except ValueError:
            continue
        x,z=x0+dx,z0+dz
        if town.blocked(x,z):
            continue
        y=town.height(p,x,z)
        candidate=np.array([x,y,z])
        if any(((other_lo<=high+candidate+CLEARANCE)&(other_hi>=low+candidate-CLEARANCE)).all()
               for other_lo,other_hi in others):
            continue
        if not town.hits(vehicle,candidate,clearance=CLEARANCE,first=True):
            return dx,dz
    return None


def prepare(mods: Path,folder: Path,dem: Path,*,parked: bool=False) -> dict:
    site=mods/RANGE
    source=(site/'MISSION.RMPA').read_bytes()
    mission=(site/'MISSION.AC').read_bytes()
    specs=bindings(source,mission)
    terrain,buildings,evidence=layer(folder,dem)
    town=Town(terrain,buildings)
    fleet=inventory(mods,specs,parked)
    people=_players(source,mission,town) if parked else []
    occupied=[]
    for (_,_,_,_,_,p,_),(v,_) in zip(specs,fleet):
        x,_,z=p.pos
        a=np.array([x,town.height(p,x,z),z])
        occupied.append((a+v[1].min(0),a+v[2].max(0)) if v else (a,a))
    changes = []
    for index,((slot,kind,name,model,off,p,movable),(v,record)) in enumerate(zip(specs,fleet)):
        if not v:
            continue
        x,_,z=p.pos
        a=np.array([x,town.height(p,x,z),z])
        evidence_rows=town.hits(v,a)
        if not evidence_rows:
            continue
        record['intersecting']=len(evidence_rows)
        record['building_rows']=sorted({r for r,k in evidence_rows})
        # The legacy reader polygonises cylinders. Use that geometry as
        # an occupancy check only, never as the reason to move an actor.
        if not movable or record['legacy']:
            continue
        others=occupied[:index]+occupied[index+1:]+people
        if record.get('zero'):
            if not all(u for u,q in fleet):
                continue
            fit=next(_parked_points(town,v,p,others),None)
            if not fit:
                continue
            dx,dz,gap=fit
            record.update(ground_gap_m=round(gap,5),distance_m=round(math.hypot(dx,dz),5))
        else:
            delta=locations(p,others,v,town)
            if not delta:
                continue
            dx,dz=delta
        to=np.array([x+dx,town.height(p,x+dx,z+dz),z+dz])
        occupied[index]=tuple(bound+to-a for bound in occupied[index])
        record.update(after=len(town.hits(v,to)),clearance_hits=len(town.hits(v,to,clearance=CLEARANCE)),
                      heading_error_rad=0.,height_change=0.,clearance_m=CLEARANCE)
        changes.append(dict(slot=slot,name=name,offset=off,model=model,dx=dx,dz=dz))
    unresolved=[r['slot'] for _,r in fleet if 'unsupported' in r or ('intersecting' in r and 'after' not in r)]
    receipt=dict(version=VERSION,original=sha(source),mission=sha(mission),profile=evidence,vehicles=len(specs),
                 moves=changes,checks=[record for _,record in fleet],examined=sum(v is not None for v,r in fleet),
                 unresolved=unresolved)
    if parked:
        receipt['parked']=True
    receipt['active']=sha(_translate(source,mission,receipt))
    return receipt


def _translate(source,mission,receipt):
    """Make only the four allowed float-field edits in each selected 0x2c point record."""
    check(receipt['version']==VERSION and receipt['original']==sha(source) and receipt['mission']==sha(mission),
          'the source mission has changed')
    specs=bindings(source,mission)
    checks=receipt['checks']
    check(len(specs)==len(checks)==receipt['vehicles'],'vehicle census')
    changed,permitted={},set()
    for (_,_,_,model,_,_,_),proof in zip(specs,checks):
        check(model==proof['model'],'changed actor model')
    for item in receipt['moves']:
        slot=item['slot']
        check(type(slot) is int and 1<=slot<=len(specs),'changed script slot')
        _,kind,name,model,off,p,movable=specs[slot-1]
        proof=checks[slot-1]
        check(movable and name not in changed and name==item['name'] and off==item['offset'] and model==item['model'],
              'aliased or unverified point')
        check(proof['slot']==slot and not proof.get('legacy') and 'unsupported' not in proof and proof['pieces']>0 and proof['intersecting']>0
              and proof['building_rows'] and proof['after']==proof['clearance_hits']==0,
              'no demonstrated overlap or new clearance')
        check(proof['heading_error_rad']==0 and proof['height_change']==0,'rotation or authored altitude changed')
        zero=bool(proof.get('zero'))
        if zero:
            check(receipt.get('parked') is True and kind=='CreateVehicle2' and p.face==p.pos
                  and proof['flight'] and '_parked_' in model.lower() and .08<=proof['ground_gap_m']<=1.,
                  'unsupported zero-vector translation')
        changed[name]=shifted(p,item['dx'],item['dz'],zero=zero)
        permitted.update(off+field+i for field in (4,12,20,28) for i in range(4))
    result=rmpa.moved(source,changed)
    check(len(source)==len(result) and all(a==b or i in permitted for i,(a,b) in enumerate(zip(source,result))),
          'bytes outside the selected translations changed')
    original=rmpa._records(source)
    moved=rmpa._records(result)
    check(len(original)==len(moved),'point count changed')
    for (a,p),(b,q) in zip(original,moved):
        check(a==b and p.name==q.name,'point identity changed')
        if p.name in changed:
            check((q.pos,q.face)==changed[p.name] and np.array_equal(frame(p,zero=p.pos==p.face),frame(q,zero=p.pos==p.face)) and p.pos[1]==q.pos[1]
                  and p.face[1]==q.face[1],'non-translation')
        else:
            check(p==q,'an unrelated point changed')
    return result


def apply(source: bytes,receipt: dict,*,mission: bytes,folder: Path,dem: Path,mods: Path|None=None) -> bytes:
    """Verify mission and urban receipts. With mods, re-read the original SGO and shapes and solve again."""
    folder,dem=Path(folder),Path(dem)
    try:
        check(isinstance(receipt,dict) and isinstance(source,bytes) and isinstance(mission,bytes),'missing input')
        candidate=_translate(source,mission,receipt)
        check(sha(candidate)==receipt['active'],'unrecognised candidate')
        _,_,profile=layer(folder,dem)
        check(profile==receipt['profile'],'local terrain or catalogue changed')
        if mods is not None:
            check(prepare(Path(mods),folder,dem,parked=receipt.get('parked') is True)==receipt,'collision or reference geometry changed')
        return candidate
    except (KeyError,IndexError,AttributeError,TypeError,OverflowError,struct.error) as error:
        raise ValueError('malformed local spawn receipt') from error


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('mods',type=Path)
    ap.add_argument('folder',type=Path)
    ap.add_argument('dem',type=Path)
    ap.add_argument('output',type=Path)
    ap.add_argument('--parked',action='store_true',help='use flight compound centres and verify coincident parked aircraft')
    args=ap.parse_args()
    try:
        receipt=prepare(args.mods,args.folder,args.dem,parked=args.parked)
        site=args.mods/RANGE
        apply((site/'MISSION.RMPA').read_bytes(),receipt,mission=(site/'MISSION.AC').read_bytes(),
              folder=args.folder,dem=args.dem)
        args.output.parent.mkdir(parents=True,exist_ok=True)
        with args.output.open('x',encoding='utf8',newline='\n') as f:
            f.write(json.dumps(receipt,ensure_ascii=False,indent=2)+'\n')
    except (ValueError,OSError) as error:
        ap.error(str(error))
    print(json.dumps({k:receipt[k] for k in ('vehicles','examined','moves','active','unresolved')},ensure_ascii=False))


if __name__=='__main__':
    main()
