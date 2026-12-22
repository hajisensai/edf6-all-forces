"""Long-bodied reef predator. Authored in metres along -Z, facing EDF's +Z."""
from __future__ import annotations

from dataclasses import replace
import math
import struct

import numpy as np

import cas_legacy
import dsgo
import graft_pure
import mab_legacy
import mdb
import mushroom_animation
import mushroom_hitbox
import mushroom_model
import obj_model
import rootcpk
import sgo
import texfile
import texfile_accel

BONES = tuple(f'reef_spine_{i:02}' for i in range(22))
STEP = 4.
Y = 2.6
LENGTH = 86.
PALETTE = {'hide': (24, 59, 75), 'belly': (92, 143, 143), 'plate': (26, 42, 60),
           'fin': (35, 116, 131), 'signal': (92, 246, 255), 'eye': (254, 153, 44),
           'ink': (6, 12, 22), 'ivory': (216, 211, 163)}
# Retain the donor's physical root at its bind point (also drives globalSRT).
PROXIES = ('kao', 'kosi', 'hara', 'siri', 'ago_l', 'ago_r', 'syokaku1_l', 'syokaku2_l',
           'syokaku1_r', 'syokaku2_r', *(f'{leg}{j}_{s}' for leg in ('maeasi', 'nakaasi', 'usiroasi')
                                         for s in ('l', 'r') for j in (1, 2)))


def axes(s):
    w = np.interp(s, [0, .4, 1.3, 3, 6, 9, 17, 37, 58, 72, 80, 85, 86],
                  [.08, 1.16, 2.02, 2.65, 2.9, 2.45, 2.36, 2.08, 1.59, 1.03, .57, .21, .045])
    return w, w * (.79 + .38 * min(1, s / 23))


def surface(name, mat, rows, cols, point, reverse=False):
    pos = np.asarray([point(i / rows, j / cols) for i in range(rows+1) for j in range(cols+1)])
    faces = []
    for i in range(rows):
        for j in range(cols):
            a = i*(cols+1)+j
            b = a+cols+1
            faces.extend(((a, b, a+1), (a+1, b, b+1)))
    tri = np.asarray(faces)
    if reverse:
        tri = tri[:, ::-1]
    normals = np.zeros_like(pos)
    face = np.cross(pos[tri[:, 1]]-pos[tri[:, 0]], pos[tri[:, 2]]-pos[tri[:, 0]])
    for k in tri.T:
        np.add.at(normals, k, face)
    normals /= np.maximum(1.e-12, np.linalg.norm(normals, axis=1)[:, None])
    verts = [obj_model.Vertex(tuple(p), tuple(n), (i//(cols+1)/rows * max(1, rows//24), (i%(cols+1))/cols))
             for i, (p, n) in enumerate(zip(pos, normals))]
    return obj_model.Part(name, mat, verts, list(map(tuple, tri.tolist())))


def oval(name, mat, center, radii, sweep=0.):
    def point(u, v):
        a, b = math.pi*(u-.5), math.tau*v
        x = radii[0]*math.cos(a)*math.cos(b)
        return (center[0]+x, center[1]+radii[1]*math.cos(a)*math.sin(b),
                center[2]+radii[2]*math.sin(a)+x*sweep)
    # At the two poles the UV seam creates zero-area triangles. Use the
    # gradient of the sheared ellipsoid for a single normal on every seam.
    part = surface(name, mat, 10, 20, point, True)
    local = np.asarray(part.positions()) - center
    local[:,2] -= local[:,0]*sweep
    grad = local / np.square(radii)
    grad[:,0] -= grad[:,2]*sweep
    grad /= np.linalg.norm(grad, axis=1)[:,None]
    part.verts = [replace(v, normal=tuple(n)) for v,n in zip(part.verts,grad)]
    part.tris = [tri for tri in part.tris if sum(i//21 in (0,10) for i in tri)<2]
    return part


def geometry():
    def ring(s, a):
        w, h = axes(s)
        # The cheek rolls into the upper palate, leaving space for the mobile jaw.
        y = h*math.sin(a)
        y = max(y, -.36-.78*max(0.,s-2.1))
        return (w*math.cos(a), Y+y, 4.-s)
    parts = []
    for mat, start, arc, count in [('hide', -.66, math.pi+1.32, 36), ('belly', math.pi+.66, math.pi-1.32, 16)]:
        parts.append(surface(mat, mat, 344, count, lambda u, v: ring(u*LENGTH, start+arc*v)))
    # The anal fin is the long propulsive ribbon. Two offset faces meet at a swept edge.
    for top, begin, end, deep in [(1, 7, 85.7, 1.36), (-1, 17, 85.7, 1.03)]:
        def fin(u, v):
            s = begin + u*(end-begin)
            w, h = axes(s)
            fan = math.sin(math.pi*u)**.56
            edge = deep*fan*(.91+.11*math.cos(3.5*s))
            return ((.09*math.sin(1.8*s)*v+side*.14*(1-v))*w,
                    Y+top*(.91*h+v*edge), 4-s-v*fan*1.4)
        for side in (-1, 1):
            parts.append(surface(f'ribbon{top}_{side}', 'fin', 260, 4, fin, side != top))
    for side in (-1, 1):
        def pod(mat, name, p, r, sweep=0):
            parts.append(oval(name+str(side), mat, (p[0]*side, p[1]+Y, p[2]), r, side*sweep))
        pod('plate', 'brow', (2.21,.68,1.11), (.44,.54,1.45), -.36)
        pod('eye', 'iris', (2.57,.61,1.30), (.2,.29,.38), -.3)
        pod('ink', 'pupil', (2.74,.61,1.36), (.07,.24,.10))
        pod('signal', 'glint', (2.79,.73,1.41), (.03,.06,.06))
        pod('plate', 'cheek', (1.91,-.2,1.14), (.50,.36,1.26), -.43)
        pod('ink', 'nostril', (1.18,.49,3.44), (.22,.097,.18), -.32)
        pod('fin', 'paddle', (3.52,-.35,-6.9), (1.65,.25,2.04), -1.6)
        for j in range(4):
            pod('plate', f'gill{j}', (2.61-.09*j,.09,-1.45-.93*j), (.54,1.53,.48), -1.4)
            pod('signal', f'slit{j}', (2.95-.09*j,.16,-2.24-.93*j), (.17,1.06,.13), -1.1)
        for j in range(35):
            s = 10+j*2.04
            w,h = axes(s)
            pod('signal', f'node{j}', (.963*w,.23*h,4-s), (.097*w,.088*h,.21*w))
            pod('signal', f'dot{j}', (.813*w,.578*h,3.36-s), (.049*w,.054*h,.085*w))
    parts.extend([oval('mouth','ink',(0,Y-.38,2.18),(2.23,.19,1.84)),
                  oval('throat','ink',(0,Y-.90,1.24),(1.95,1.04,1.03)),
                  oval('jaw','belly',(0,Y-1.02,1.83),(2.22,.65,2.17)),
                  oval('jaw_gum','ink',(0,Y-.78,2.27),(2.10,.36,1.67))])
    for j in range(-6,7):
        for sign in (-1,1):
            x = j*.292 + .072*sign
            z = 3.81-.29*x*x
            size = .55 if abs(j) in (3,5) else .31
            def tooth(u,v):
                r = .115*(1-u)+.004
                return (x+r*math.cos(math.tau*v), Y-.51+sign*(-.27+size*u),
                        z+r*math.sin(math.tau*v)-u*u*.14)
            parts.append(surface(('fang' if sign>0 else 'upper')+str(j),'ivory',5,10,tooth,sign<0))
    return parts


def skin(z):
    t = max(0., min(len(BONES)-1., (4-z)/STEP))
    a = int(t)
    return [(i, 1-abs(i-t)) for i in (a,a+1) if abs(i-t)<1]


def pose(clip, phase, successive=False):
    """Integrate unit tangents. A larger wave travels toward the tail without stretching the spine."""
    name = clip.name.lower()
    strike = name.startswith('capture') or name == 'gisan'
    rest = name.startswith(('stand','add_', 'ac_'))
    turn = (int('_l' in name)-int('_r' in name)) if name.startswith('turn_') else 0
    amplitude = .15 if rest else .48
    if 'angle' in name:
        amplitude = .0
    if name == 'death':
        amplitude *= (1-phase)**2
    pulse = math.sin(math.pi*phase)**2
    lift = (3.8 if strike else .42)*pulse
    x, y, z = 0., Y+lift, 4.
    tracks = {}
    last = None
    for i,bone in enumerate(BONES):
        t = i/(len(BONES)-1)
        a = math.tau*(phase-1.57*t)
        yaw = amplitude*(.12+.88*t**.7)*math.sin(a) + turn*.52*t*pulse
        pitch = -.103*lift*math.exp(-9*t) + amplitude*.105*math.sin(a+.75)
        tangent = (-math.sin(yaw)*math.cos(pitch), math.sin(pitch), -math.cos(yaw)*math.cos(pitch))
        if last is not None:
            v = tuple(p+q for p,q in zip(last,tangent))
            f = STEP/math.sqrt(sum(r*r for r in v))
            x,y,z = x+v[0]*f, y+v[1]*f, z+v[2]*f
        last = tangent
        tracks[bone+'_translation'] = (x,y,z)
        tracks[bone] = cas_legacy.euler_to_quat((pitch, yaw, .05*math.sin(a)*amplitude))
    tracks['reef_jaw'] = cas_legacy.euler_to_quat((.46*pulse if strike else .042*pulse,0.,0.))
    return tracks


def add_bones(md):
    for i,name in enumerate((*BONES,'reef_jaw')):
        jaw = name == 'reef_jaw'
        b = md.bones[mdb.insert_bone(md,name,BONES[0] if jaw else 'ari')]
        world = mdb.ident()
        world[12:15] = [0., Y-.54, .22] if jaw else [0., Y, 4-i*STEP]
        b.local = mdb.mmul(world,md.bones[b.parent].inv_bind)
        b.inv_bind = mdb.inverse_affine(world)
        b.kind, b.bounded = 3, 1


def texture(mat):
    rgb = np.asarray(PALETTE[mat])
    if mat not in ('hide','belly','plate','fin'):
        return texfile.solid_dxt1(tuple(rgb.tolist()))
    x,y = np.indices((256,256))/256
    # Small overlapping skin folds, with a wet highlight at the rim of each scale.
    cos = np.vectorize(math.cos)   # numpy's own is dispatched by CPU: every machine must build the same file
    ridge = cos(2*math.pi*(10*x+.18*cos(2*math.pi*20*y)))
    noise = np.random.default_rng(84).normal(0,.045,x.shape)
    gain = 1+noise+.14*ridge+.18*np.maximum(0,ridge)**10
    pixels = np.empty((256,256,4),np.uint8)
    pixels[:,:,:3] = (gain[:,:,None]*rgb).clip(0,255)
    pixels[:,:,3] = 255
    return texfile_accel.dxt1_dds(texfile.Image(256,256,bytearray(pixels.tobytes())))


def archive(donor, original, md, parts):
    host = original.objects[0]
    meshes = []
    textures = {'te_flat.dds':texfile.solid_bc5(),'te_wet.dds':texfile.solid_dxt1((104,0,255))}
    indices = [mdb.bone_named(md,n) for n in BONES]
    for mat in PALETTE:
        file = 'te_'+mat+'.dds'
        textures[file] = texture(mat)
        md,mi = obj_model.add_material(md,original,'ari1','te_'+mat,
            {'albedo':file,'normal':'te_flat.dds','param_r_m_occ_hr':'te_wet.dds'})
        if mat in ('signal','eye'):
            diffuse = next(p for p in md.materials[mi].params if p.name=='diffuse')
            diffuse.value = [1.65]*3 + diffuse.value[3:]
        pieces = []
        for part in parts:
            if part.material != mat:
                continue
            if part.name.startswith(('jaw','fang')):
                weights = obj_model.rigid(part,mdb.bone_named(md,'reef_jaw'))
            else:
                weights = [[(indices[i],w) for i,w in skin(v.pos[2])] for v in part.verts]
            pieces.append((part,weights))
        meshes.extend(obj_model.build_meshes(host.meshes[0],pieces,mi,extent=LENGTH))
    md.objects = [mdb.Object(host.name,mdb.bone_named(md,'ari'),[replace(m,mesh_index=i) for i,m in enumerate(meshes)])]
    md = graft_pure.recompute_bounds(md)
    rab = mdb.Rab(donor.version,list(donor.folders),[])
    def add(name, data):
        mdb.insert_member(rab,mdb.RabFile(name,rab.folders.index('MODEL'),0,mdb.cmpl_compress(data)))
    add('tide_eel.mdb',mdb.mdb_write(md))
    lookup = {p.name:p for p in parts}
    for i, key in enumerate(('jaw','gill0-1','gill01','paddle-1','paddle1'),1):
        source = next(f for f in donor.files if f.name.lower()==f'ant_debris{i:02d}.mdb')
        add(source.name,mushroom_model._debris(lookup[key],mdb.mdb_read(source.data),md,'te_'))
    graft_pure.copy_texture_members(rab,donor,[t.filename for t in md.textures if t.filename not in textures])
    for file,data in textures.items():
        obj_model.add_texture(rab,file,data)
    problems = obj_model.texture_problems(rab,md,'tide_eel.mdb')
    if problems:
        raise ValueError(problems)
    return mdb.rab_write(rab)


def locators(raw):
    data = bytearray(raw)
    changes = {}
    anchors = {'蟻酸':(0.,-.36,.28), '捕食判定':(0.,-.36,.45),
               '捕食固定位置':(0.,-.5,.78), 'ターゲット':(0.,.35,-2.4)}
    for (_,r),(_,loc) in zip(mab_legacy._records(raw)[1],mab_legacy.mab_locators(raw)):
        changes[r+4] = BONES[0]
        at = r+struct.unpack_from('<i',raw,r+12)[0]
        struct.pack_into('<3f',data,at,*anchors[loc.name])
    if len(changes)!=len(anchors):
        raise ValueError('unexpected GiantAnt locators')
    return mab_legacy.mab_set_strings(bytes(data),changes)


def build(root):
    game = rootcpk.Game(root)
    donor = mdb.rab_read(game.read('OBJECT','GIANTANT.MRAB'))
    original = mdb.mdb_read(next(f.data for f in donor.files if f.name=='ari.mdb'))
    md = mdb.Mdb(original.version,list(original.names),[replace(b) for b in original.bones],[],[],[])
    add_bones(md)
    parts = geometry()
    doc = dsgo.parse(game.read('OBJECT','GIANTANT01.SGO'))
    anim = doc.root.get('animation_model').items
    anim[0].items[:2] = ['app:/Object/AF_TIDE_EEL.MRAB','tide_eel.mdb']
    for lod in anim[0].items[2].items:
        lod.items[0] = 'tide_eel.mdb'
    anim[1] = 'app:/Object/AF_TIDE_EEL.CAS'
    anim[2].data = locators(anim[2].data)
    limits = anim[3].items
    limits[1].items = [-51.,-15.,-86.]
    limits[2].items = [51.,20.,10.]
    doc.root.set('game_object_durability',3600.)
    points = np.vstack([p.positions() for p in parts if p.material in ('hide','belly','fin')])
    groups = {}
    for i,proxy in enumerate(PROXIES):
        band = points[np.abs(points[:,2]-(4-i*STEP)) <= STEP*.56]
        groups[proxy] = (BONES[i], [band])
    rag = doc.root.get('ragdoll').items
    # The ant's six distal proxies also map to unweighted toes. Only the primary
    # link may drive each reef segment, in both animation and ragdoll mode.
    version, links = sgo.read(rag[1].data)
    for key in ('animation_from_ragdoll', 'ragdoll_from_animation'):
        links[key] = [row for row in links[key] if not any('asi3_' in n for n in row[0])]
    rag[1].data = sgo.write_depth_first(version, links)
    shkt, rag[1].data = mushroom_hitbox.fit_proxies(md,game.read('OBJECT',mushroom_hitbox.DONOR),
                                                  rag[1].data,groups,('reef_spine_',))
    rag[0] = 'app:/Object/AF_TIDE_EEL.SHKT'
    cas = mushroom_animation.bake_channels(game.read('OBJECT','GIANTANT01.CAS'),None,sample=pose)
    return {'OBJECT/AF_TIDE_EEL.'+ext:data for ext,data in
            [('MRAB',archive(donor,original,md,parts)),('CAS',cas),('SHKT',shkt),('SGO',dsgo.compact(doc))]}
