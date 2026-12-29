"""Turn stock one-piece buildings with authored rigid fragment skins into native multi-part placements."""
from __future__ import annotations

from collections import defaultdict
from dataclasses import dataclass, field, replace
import struct

import numpy as np

import bigmap
import building_geometry
import hkfile
import hkcms
import hkcms_build
import map_legacy
import map_underlay
import map_retile
import mdb

# MAPB type 1 also covers garden fences, rocks, vehicles and the non-playable skyline.
# These playable building assets have an authored collision body and a rigidly skinned
# alternate model for destruction. Each conversion verifies the mapping from the data.
BUILDINGS = frozenset({'nw_sou_soukos1', 'com_ym_gasstation01', 'ksm_nw_monostation',
                       'kkj_ym_station01', 'ktg_sk_stationdome1', 'ktg_sk_stationden1'})


@dataclass
class Piece:
    name: str
    node: str
    body: int
    pos: tuple
    rot: tuple
    mesh: bytes
    intact: bytes = b''
    collision: list = field(default_factory=list)


def candidates(mb):
    out = defaultdict(list)
    mixed = set()
    for i in range(mb.rec_n):
        k = mb.def_index(i)
        name = mb.def_name(k).lower()
        if name.endswith('.mdx') and name[:-4] in BUILDINGS:
            if mb.def_type(k) == 1 and not struct.unpack_from('<i', mb.raw, mb.rec_off + i*bigmap.REC + 0x44)[0]:
                out[name[:-4]].append(i)
            else:
                mixed.add(name[:-4])
    return {stem: indices for stem, indices in out.items() if stem not in mixed}


def _indices(mesh):
    ids = np.frombuffer(mesh.indices, '<u2')
    if mesh.flags[0]:
        if len(ids) < 3:
            return np.empty((0,3), dtype=np.uint16)
        tri = np.column_stack((ids[:-2], ids[1:-1], ids[2:]))
        # Restart-relative parity, required for the original front face winding.
        start = np.maximum.accumulate(np.where(ids == 65535, np.arange(len(ids)) + 1, 0))
        odd = (np.arange(len(tri)) - start[:-2]) % 2 == 1
        tri[odd] = tri[odd][:, (1,0,2)]
        return tri[(tri != 65535).all(axis=1) & (tri[:,0] != tri[:,1]) &
                   (tri[:,1] != tri[:,2]) & (tri[:,2] != tri[:,0])]
    return ids.reshape(-1,3)


def _vectors(raw, elem):
    dtype, n = {1:('<f4',4), 4:('<f4',3), 7:('<f2',4)}[elem.fmt]
    span = raw[:,elem.offset:elem.offset+np.dtype(dtype).itemsize*n]
    return span.view(dtype).reshape(len(raw),n)


def _partition(tri, owner):
    """Subdivide large faces across fragment boundaries, keeping barycentric coordinates for every vertex."""
    index=np.arange(len(tri))
    weights=np.broadcast_to(np.eye(3),(len(tri),3,3)).copy()
    split=np.array([[[1,0,0],[.5,.5,0],[.5,0,.5]], [[.5,.5,0],[0,1,0],[0,.5,.5]],
                    [[.5,0,.5],[0,.5,.5],[0,0,1]], [[.5,.5,0],[0,.5,.5],[.5,0,.5]]])
    for depth in range(7):
        if not len(index):break
        xyz=weights @ tri[index]
        selected=owner(xyz.mean(axis=1))
        ids=owner(xyz.reshape(-1,3)).reshape(-1,3)
        edge=np.linalg.norm(xyz-np.roll(xyz,1,axis=1),axis=2).max(axis=1)
        divide=(depth<6) & (edge>2.) & ((ids!=selected[:,None]).any(axis=1) | (edge>12.))
        yield index[~divide],weights[~divide],selected[~divide]
        index=np.repeat(index[divide],4)
        weights=(split[None] @ weights[divide,None]).reshape(-1,3,3)


def _source_meshes(model,group,owner):
    """The intact geometry, independently drawn by each part. Retain material seams and every vertex channel."""
    per_part=[[] for _ in group]
    for ob in model.objects:
        for mesh in ob.meshes:
            if not mesh.nverts:continue
            raw=np.frombuffer(mesh.vdata,np.uint8).reshape(mesh.nverts,mesh.vsize)
            attrs={e.name.lower():e for e in mesh.elems if e.channel==0}
            if 'position' not in attrs or any(e.fmt not in (1,4,7,12,21) for e in mesh.elems):
                return False
            pos=_vectors(raw,attrs['position'])[:,:3].astype(np.float64)
            normal_matrix=np.eye(3)
            if not mesh.flags[1] and 0<=ob.bone<len(model.bones):
                bind=np.asarray(mdb.bind_world(model)[ob.bone]).reshape(4,4)
                pos=pos@bind[:3,:3]+bind[3,:3]
                normal_matrix=np.linalg.inv(bind[:3,:3]).T
            faces=_indices(mesh)
            rows=defaultdict(list)
            for idx,weights,owners in _partition(pos[faces], owner):
                for i in np.unique(owners):
                    j=owners==i
                    rows[i].append((idx[j],weights[j]))
            for i,batches in rows.items():
                idx=np.concatenate([x[0] for x in batches])
                w=np.concatenate([x[1] for x in batches])
                part=group[i]
                rot=map_underlay._quat_mat(part.rot)
                ids=faces[idx]
                # All indexed attributes in this new mesh belong to vertices of this source mesh.
                # Keep uninterpreted padding from the closest source corner.
                nearest=np.take_along_axis(ids,np.argmax(w,axis=2),axis=1)
                dst=raw[nearest.ravel()].copy()
                for e in mesh.elems:
                    role=e.name.lower()
                    if role=='position':
                        target=_vectors(dst,e)
                        target[:,:3]=((w @ pos[ids]).reshape(-1,3)-part.pos) @ rot
                        continue
                    dtype,ncol={1:('<f4',4),4:('<f4',3),7:('<f2',4),12:('<f4',2),21:('u1',4)}[e.fmt]
                    width=np.dtype(dtype).itemsize*ncol
                    target=dst[:,e.offset:e.offset+width].view(dtype).reshape(-1,ncol)
                    if role=='blendindices':target[:]=0;continue
                    if role=='blendweight':target[:]=[1,0,0,0];continue
                    src=raw[:,e.offset:e.offset+width].view(dtype).reshape(mesh.nverts,ncol)
                    v=(w @ src[ids]).reshape(-1,ncol)
                    if role in ('normal','tangent','binormal'):
                        v[:,:3]=v[:,:3] @ normal_matrix @ rot
                        length=np.linalg.norm(v[:,:3],axis=1,keepdims=True)
                        v[:,:3]/=np.maximum(length,1e-12)
                    target[:]=np.rint(v) if dtype=='u1' else v
                for begin in range(0,len(dst),65535):
                    # 65535 is divisible by three. Weld complete vertex bytes, preserving UV/material seams.
                    block=dst[begin:begin+65535].copy()
                    _,first,ind=np.unique(block.view(np.dtype((np.void,mesh.vsize))).ravel(),
                                          return_index=True,return_inverse=True)
                    per_part[i].append(replace(mesh,flags=bytes((0,*mesh.flags[1:])),
                        mesh_index=len(per_part[i]),vdata=block[first].tobytes(),indices=ind.astype('<u2').tobytes()))
    for part,meshes in zip(group,per_part):
        if not meshes:continue
        local=[]
        for mesh in meshes:
            v=np.frombuffer(mesh.vdata,np.uint8).reshape(mesh.nverts,mesh.vsize)
            elem=next(e for e in mesh.elems if e.name.lower()=='position')
            local.append(_vectors(v,elem)[:,:3].astype(np.float64))
        pos=np.concatenate(local);lo,hi=pos.min(axis=0),pos.max(axis=0)
        names=model.names+[part.node];ni=len(names)-1
        bone=mdb.Bone(0,-1,-1,-1,ni,0,2,1,1,0,0,mdb.ident(),mdb.ident(),
                      [*((hi-lo)*.5),1.],[*((hi+lo)*.5),1.])
        out=replace(model,names=names,bones=[bone],objects=[mdb.Object(ni,0,meshes)],buffer_order=None)
        part.intact=mdb.cmpl_compress(mdb.mdb_write(out))
    return True


def _owner_of(group):
    clouds=[building_geometry.placed(building_geometry.surface_samples(mdb.mdb_read(p.mesh)),p.pos,p.rot)
            for p in group]
    pts=np.concatenate(clouds)
    owners=np.repeat(np.arange(len(group)),[len(c) for c in clouds])
    origin=pts.min(axis=0)
    pitch=max(.65, float(np.ptp(pts,axis=0).max())/80)
    cells=np.rint((pts-origin)/pitch).astype(np.int32)
    shape=tuple(cells.max(axis=0)+1)
    flat=np.ravel_multi_index(cells.T,shape)
    error=((pts - (origin+cells*pitch))**2).sum(axis=1)
    order=np.lexsort((owners,error,flat))
    chosen=order[np.r_[True, flat[order[1:]]!=flat[order[:-1]]]]
    label=np.zeros(shape,dtype=np.int32)
    cost=np.full(shape,1_000_000,dtype=np.int32)
    label.flat[flat[chosen]]=owners[chosen]
    cost.flat[flat[chosen]]=0
    # Squared Euclidean distance is separable. Carry the source owner through each
    # one-dimensional minimization; the installer already bundles NumPy.
    for axis in range(3):
        src=np.moveaxis(cost,axis,-1)
        ids=np.moveaxis(label,axis,-1)
        best=np.empty_like(src)
        out=np.empty_like(ids)
        grid=np.arange(src.shape[-1],dtype=np.int32)
        for j in range(len(grid)):
            d=src+(grid-j)**2
            index=d.argmin(axis=-1)[...,None]
            best[...,j]=np.take_along_axis(d,index,axis=-1)[...,0]
            out[...,j]=np.take_along_axis(ids,index,axis=-1)[...,0]
        cost=np.moveaxis(best,-1,axis)
        label=np.moveaxis(out,-1,axis)
    def nearest(points):
        index=np.clip(np.rint((points-origin)/pitch).astype(np.int32),0,np.array(shape)-1)
        return label[tuple(index.T)]
    return nearest


def complete_surfaces(group,model):
    if not _source_meshes(model,group,_owner_of(group)):return []
    return [p for p in group if p.intact]


def _stationary(group, scene, ids, builder):
    nearest=_owner_of(group)
    for source in ids:
        name,item,body_pos,body_q=scene.bodies[source]
        ty=scene.tag.item(item)[0]
        obj=None
        if ty=='hknpCompressedMeshShape':
            obj=hkcms.Cms(scene.tag,scene.buf,item)
        elif ty=='hknpCompoundShape' and hkcms.compound_unsupported(scene.tag,scene.buf,item) is None:
            obj=hkcms.Compound(scene.tag,scene.buf,item)
        triangles=scene.body(source)[0]
        if not len(triangles):return False
        if obj is not None:
            val=obj.triangle_values()
        elif ty=='hknpCompoundShape':
            # The railway platform uses a compound with a single convex hull, carrying one shape
            # tag for the whole surface. Recover it from the native instance alongside Shapes.body's triangles.
            tag=scene.tag
            _,at,_=tag.item(item)
            _,instance,count=tag.item(tag.u32(at+tag.offset('hknpCompoundShape','instances')))
            if count!=1 or tag.item(tag.u32(instance+scene.io['shape']))[0]!='hknpConvexShape':
                return False
            shape_tag=struct.unpack_from('<H',scene.buf,instance+tag.offset('hknpShapeInstance','shapeTag'))[0]
            val=np.full(len(triangles),shape_tag,dtype=np.uint16)
        else:
            # Keep a special box's exact native shape, filter, material and transforms (e.g. gas station sensors).
            p=group[nearest(triangles.mean(axis=(0,1))[None,:])[0]]
            xyz=-np.asarray(p.rot[:3])
            other=np.asarray(body_q[:3])
            # inv(part rotation) * original body's rotation (xyzw quaternion).
            q=(*((p.rot[3]*other)+(body_q[3]*xyz)+np.cross(xyz,other)),
               p.rot[3]*body_q[3]-np.dot(xyz,other))
            local=(np.asarray(body_pos)-p.pos) @ map_underlay._quat_mat(p.rot)
            p.collision.append((source,None,local,q,name.partition('.')[2]))
            continue
        if len(val)!=len(triangles):return False
        batches=defaultdict(list)
        for ix,w,owners in _partition(triangles,nearest):
            for i in np.unique(owners):
                keep=owners==i
                batches[i].append((w[keep] @ triangles[ix[keep]],val[ix[keep]]))
        for i,rows in batches.items():
            p=group[i]
            tri=(np.concatenate([t for t,_ in rows])-p.pos) @ map_underlay._quat_mat(p.rot)
            values=np.concatenate([v for _,v in rows])
            meshes=map_retile._make_meshes(tri,values)
            if meshes:
                sh=map_retile._compound(builder,meshes,p.name)
                p.collision.append((source,sh,(0.,0.,0.),(0.,0.,0.,1.),p.node))
    return True


def pieces(stem, model, bodies):
    """Keep each textured triangle on the bone it actually follows. Refuse mixed weights or missing body bindings."""
    by_bone = defaultdict(list)
    for obj in model.objects:
        for mesh in obj.meshes:
            if not mesh.nverts:
                continue
            el = {e.name.lower():e for e in mesh.elems if e.channel == 0}
            if ('blendindices' not in el or el['blendindices'].fmt != 21 or 'blendweight' not in el
                    or el['blendweight'].fmt not in (1,7) or 'position' not in el):
                return []
            raw = np.frombuffer(mesh.vdata,np.uint8).reshape(mesh.nverts,mesh.vsize)
            weights = _vectors(raw,el['blendweight'])
            if not np.allclose(weights, [1,0,0,0], atol=1e-4):
                return []
            tri = _indices(mesh)
            if not len(tri):
                continue
            skin = raw[:,el['blendindices'].offset][tri]
            if not np.all(skin==skin[:,:1]):
                return []
            for bone in np.unique(skin[:,0]):
                if bone >= len(model.bones):
                    return []
                node = model.name_of(model.bones[bone].name)
                if bodies.get(node.lower()) is None:
                    return []
                j, pos, q = bodies[node.lower()]
                # A MAPO part applies translation/rotation to model space. Bake its inverse into
                # this fragment's positions and directions; the paired HKT shape now has identity pose.
                rot = map_underlay._quat_mat(q)
                use, local = np.unique(tri[skin[:,0]==bone],return_inverse=True)
                v = raw[use].copy()
                for elem in mesh.elems:
                    role = elem.name.lower()
                    if role in ('normal','tangent','binormal','position'):
                        if elem.fmt not in (1,4,7):
                            return []
                        vec = _vectors(v,elem)
                        points = vec[:,:3].astype(np.float64)
                        vec[:,:3] = (points-pos if role=='position' else points) @ rot
                bi = el['blendindices'].offset
                v[:,bi:bi+4] = 0
                flags = bytes((0,*mesh.flags[1:]))
                by_bone[node].append(replace(mesh, mesh_index=len(by_bone[node]), flags=flags,
                    indices=local.astype('<u2').tobytes(),vdata=v.tobytes()))
    if len(by_bone)<2 or len(by_bone)>512:
        return []
    out=[]
    for i,(node,meshes) in enumerate(sorted(by_bone.items())):
        pos = np.concatenate([_vectors(np.frombuffer(me.vdata,np.uint8).reshape(me.nverts,me.vsize),
                              next(e for e in me.elems if e.name.lower()=='position'))[:,:3] for me in meshes])
        lo,hi=pos.min(axis=0).astype(float),pos.max(axis=0).astype(float)
        # Keep material/name table indices and original vertex layouts intact.
        ni=model.names.index(node)
        bone=replace(model.bones[model.bone_index(node)],index=0,parent=-1,child=-1,sibling=-1,
                     name=ni,kind=2,depth_delta=1,child_count=0,local=mdb.ident(),inv_bind=mdb.ident(),
                     bounded=1,half=[*((hi-lo)*.5),1.],centre=[*((hi+lo)*.5),1.])
        source=replace(model,bones=[bone],objects=[mdb.Object(ni,0,meshes)],buffer_order=None)
        j,xyz,q=bodies[node.lower()]
        out.append(Piece(f'{stem}_edfrubble{i:03}',node,j,xyz,q,mdb.cmpl_compress(mdb.mdb_write(source))))
    return out


def _write_mapo(mo, mb, records, by_model):
    raw = bytearray(mo.raw)
    if mo.pool_off+mo.pool_n*2 != len(raw):
        raise ValueError('cannot extend MAPO with a nonterminal string pool')
    locations = {}
    for group in by_model.values():
        for piece in group:
            for filename in (piece.name+'.hkt',piece.name+'.mdb',piece.name+'_hk.hkt',piece.name+'_hk.mdb'):
                locations[filename]=len(raw);raw.extend(filename.encode('utf-16-le') + b'\0\0')
    struct.pack_into('<i',raw,0x4c,(len(raw)-mo.pool_off)//2)
    raw.extend(bytes(-len(raw)%16))
    # New contiguous arrays retain the original indices. The original arrays still occupy
    # their old addresses; the copy's relative pointers must target the live arrays.
    sizes = {0x20:60,0x28:4,0x30:12,0x38:16}
    tables = {f:struct.unpack_from('<ii',mo.raw,f) for f in sizes}
    pieces_in_order = [p for group in by_model.values() for p in group]
    offset = {}
    for f,stride in sizes.items():
        old,n=tables[f]
        offset[f]=len(raw)
        raw+=mo.raw[old:old+n*stride] + bytes(len(pieces_in_order)*stride)
        struct.pack_into('<ii',raw,f,offset[f],n+len(pieces_in_order))
    def dest(at, field):
        return offset[field] + at - tables[field][0]
    def new(f,j):
        return offset[f]+(tables[f][1]+j)*sizes[f]
    for i in range(tables[0x20][1]):
        old=tables[0x20][0]+60*i; new_at=offset[0x20]+60*i
        for field in (*map_legacy.OBJ_STR_FIELDS,*map_legacy.OBJ_VEC_FIELDS):
            v=struct.unpack_from('<i',mo.raw,old+field)[0]
            if v:
                target=old+v
                if field in (8,12):
                    target=dest(target,0x38 if field==8 else 0x30)
                struct.pack_into('<i',raw,new_at+field,target-new_at)
    for i in range(tables[0x28][1]):
        old=tables[0x28][0]+4*i; new_at=offset[0x28]+4*i
        rel=struct.unpack_from('<i',mo.raw,old)[0]
        if rel:
            struct.pack_into('<i',raw,new_at,dest(old+rel,0x20)-new_at)
    for i in range(mo.ent_n):
        e=mo.ent_off+i*bigmap.ENT
        rel=struct.unpack_from('<i',mo.raw,e+4)[0]
        if rel:struct.pack_into('<i',raw,e+4,dest(e+rel,0x28)-e)
    j=0
    for stem,group in by_model.items():
        first=new(0x28,j)
        for p in group:
            at=new(0x20,j); ptr=new(0x28,j); pos=new(0x30,j);rot=new(0x38,j)
            struct.pack_into('<i',raw,ptr,at-ptr)
            struct.pack_into('<3f',raw,pos,*p.pos);struct.pack_into('<4f',raw,rot,*p.rot)
            struct.pack_into('<4i',raw,at,0,locations[p.name+'.hkt']-at if p.collision else 0,rot-at,pos-at)
            for field,suffix in ((0x14,'_hk.mdb'),(0x18,'_hk.hkt'),(0x20,'.mdb')):
                struct.pack_into('<i',raw,at+field,locations[p.name+suffix]-at)
            struct.pack_into('<f',raw,at+0x24,-1.)
            j+=1
        for i in records[stem]:
            e=mo.ent_off+i*bigmap.ENT
            distance=struct.unpack_from('<f',mb.raw,mb.def_off+mb.def_index(i)*bigmap.DEF+0x1c)[0]
            struct.pack_into('<iif',raw,e+4,first-e,len(group),distance)
    return bytes(raw)


def convert(mac, rab, mad):
    """Return an unchanged archive triple for a map without a verified single-part building."""
    marc=bigmap.Marc.parse(mac)
    mb=bigmap.MapB(marc.get('map.mapb'))
    candidates_by_name=candidates(mb)
    if not candidates_by_name:return mac,rab,mad
    ma=bigmap.Marc.parse(mad);hkt=ma.get('collision.hkt');tf=hkfile.read(hkt);system,ci=map_underlay._cinfos(tf)
    scene=map_underlay.Shapes(hkt);builder=hkcms_build.Builder(tf)
    rabdata=mdb.rab_read(rab);files={f.name.lower():f for f in rabdata.files};by_model={}
    casings=defaultdict(dict)
    stationary=defaultdict(list)
    for j in range(ci.count):
        base,_,node=ci[j]['name'].string().partition('.')
        if base.lower() in candidates_by_name:
            stationary[base.lower()].append(j)
        if base.lower().endswith('_hk') and base.lower()[:-3] in candidates_by_name:
            group=casings[base.lower()[:-3]]
            pose=(j,ci[j]['position'].vec(3),ci[j]['orientation'].vec(4))
            # Some MAD exporters put the scene hierarchy in the node name. A leaf alias binds
            # only when unique (the station's 79 '..._HK_BB|Ekisya01_HKnnn' bodies).
            for key in {node.lower(), node.rsplit('|',1)[-1].lower()}:
                group[key]=None if key in group else pose
    for stem in sorted(candidates_by_name):
        f=files.get(stem+'_hk.mdb')
        if f and casings[stem] and stem in stationary:
            group=pieces(stem,mdb.mdb_read(f.data),casings[stem])
            if group and stem+'.mdb' in files:
                group=complete_surfaces(group,mdb.mdb_read(files[stem+'.mdb'].data))
            if group and _stationary(group,scene,stationary[stem],builder):by_model[stem]=group
    if not by_model:return mac,rab,mad
    rb=bytearray(mb.raw)
    pool_at,pool_n=struct.unpack_from('<ii',rb,8)
    if pool_at+2*pool_n!=len(rb):raise ValueError('cannot extend MAPB with a nonterminal string pool')
    # Each definition's original SGO, MAPB records, transforms and mission object IDs stay valid.
    for k in range(mb.def_n):
        stem=mb.def_name(k).lower().removesuffix('.mdx')
        if stem not in by_model:continue
        field=mb.def_off+k*bigmap.DEF+12
        struct.pack_into('<i',rb,field,len(rb)-field)
        rb.extend((stem+'_edfparts.mosb').encode('utf-16-le')+b'\0\0')
    struct.pack_into('<i',rb,12,(len(rb)-pool_at)//2)
    marc.put('map.mapb',bytes(rb))
    marc.put('map.mapo',_write_mapo(bigmap.MapO(marc.get('map.mapo')),mb,candidates_by_name,by_model))
    count=sum(1+len(p.collision) for group in by_model.values() for p in group)
    output=tf.new(ci.type,ci.count+count)
    for j in range(ci.count):ci.copy_element(j,output,j)
    j=ci.count
    for stem,group in by_model.items():
        template=files[stem+'_hk.mdb']
        for piece in group:
            for suffix in ('', '_hk'):
                mdb.insert_member(rabdata,replace(template,name=piece.name+suffix+'.mdb',
                                                  stored=piece.mesh if suffix else piece.intact))
            bodies = [(source,sh,pos,q,piece.name+'.'+node) for source,sh,pos,q,node in piece.collision]
            bodies.append((piece.body,None,(0.,0.,0.),(0.,0.,0.,1.),piece.name+'_hk.'+piece.node))
            for source,sh,pos,q,name in bodies:
                ci.copy_element(source,output,j)
                if sh is not None:output[j]['shape'].set_target(sh)
                output[j]['name'].set_target(tf.string(name))
                output[j]['position'].set_vec([*pos,1.])
                output[j]['orientation'].set_vec(q)
                j+=1
    system.value['bodyCinfos'].set_target(output);ma.put('collision.hkt',tf.write())
    return marc.build(),mdb.rab_write(rabdata),ma.build()
