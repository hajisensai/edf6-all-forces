"""Visual rig for three cargo planes and the GR036 landing jets."""
from dataclasses import replace
from pathlib import Path
import numpy as np
from scipy.spatial import cKDTree
from scipy.sparse import coo_matrix
from scipy.sparse.csgraph import connected_components
import c130_model as cargo
import gltf
import mdb
import obj_model as om
import texfile
import texfile_accel


def sockets(shift):
    for bank, side in [('L', 1), ('R', -1)]:
        for row, direction in [('1', 1), ('2', -1)]:
            for part, x, y, z in [('01',17.5,22,57.5), ('02',17.5,22,66.5), ('03',22,22,61.5),
                                   ('Cover',14.5,17.5,63), ('Unit',19.5,24,62.5)]:
                yield f'{bank}{row}_{part}', shift + (side*x, y, direction*z + (.5 if row=='2' else 0))


def validate(md):
    names = ['flight', 'sling', 'flame', *(key for key, _ in sockets(np.zeros(3))),
             *(f'prop_{i}_{j}' for i in range(3) for j in range(1, 5))]
    expected = {mdb.bone_named(md, 'ls_' + name) for name in names}
    used = set()
    for obj in md.objects:
        for mesh in obj.meshes:
            joint = next(e for e in mesh.elems if e.name.lower() == 'blendindices')
            if joint.fmt != 21:
                raise ValueError('Unexpected airlift skin index format')
            # Every visual in this rig uses one rigid joint per vertex.
            used.update(mesh.vdata[joint.offset:mesh.vsize*mesh.nverts:mesh.vsize])
    if len(expected) != 35 or not expected <= used:
        missing = [name for name in names if mdb.bone_named(md, 'ls_'+name) not in used]
        raise ValueError(f'Missing weighted airlift parts: {missing}')


def bind(md, parent, shift):
    origin = np.array(mdb.bind_world(md)[mdb.bone_named(md,parent)][12:15])
    pivots = dict(sockets(shift))
    pivots.update(flight=(0,96,0), sling=(0,96,0), flame=(0,15.55,0))
    for plane,z in enumerate((-146.,0.,146.)):
        for j,x in enumerate((42.230515,21.182015,-21.181585,-42.230085),1):
            pivots[f'prop_{plane}_{j}']=(x,113.608543,z+24.265674)
    for name,pivot in pivots.items():
        b = md.bones[mdb.insert_bone(md,'ls_'+name,parent)]
        b.local[12:15] = list(pivot-origin)
        b.inv_bind = mdb.inverse_affine(mdb.bind_world(md)[b.index])
        b.kind, b.bounded = 3, 1


def skin_thrusters(part, skins, md, folder, shift):
    # Weld UV seams for membership only. Match complete HD shells against the
    # independent AC8 parts using both the original UV sheet and position.
    pos, uv = np.array(part.positions()), np.array([v.uv for v in part.verts])
    tri = np.array(part.tris)
    _, inv = np.unique(np.round(pos,3),axis=0,return_inverse=True)
    t = inv[tri]
    graph = coo_matrix((np.ones(t.size,bool),(t.ravel(),t[:,[1,2,0]].ravel())),shape=(inv.max()+1,)*2)
    n,islands = connected_components(graph,directed=False)
    labels = islands[inv]
    sizes = np.bincount(labels,minlength=n)
    claimed = np.zeros(n,bool)
    base = Path(folder)/'static/Live/Content/Vehicles/Ground/GR036_ldbs1/Model/Thruster/Model'
    for key,pivot in sockets(shift):
        src = gltf.read(str(base/f'SM_GR036_ldbs1_Thruster_{key}.glb'))
        ref = src.positions[:,[2,1,0]]*[-1,1,1]+pivot
        near = np.flatnonzero(((pos>=ref.min(0)-.8)&(pos<=ref.max(0)+.8)).all(1))
        d,_ = cKDTree(np.c_[ref,src.uvs*24]).query(np.c_[pos[near],uv[near]*24])
        votes = np.bincount(labels[near[d<.65]],minlength=n)
        accepted = votes>.55*sizes
        if key.endswith('_Unit'):
            # The unit export repeats the three nozzle collars.
            accepted &= ~claimed
        if not accepted.any() or np.any(accepted & claimed):
            raise ValueError(f'{key}: missing or shared GR036 mesh')
        claimed |= accepted
        ids = np.flatnonzero(accepted[labels])
        b = md.bones[mdb.bone_named(md,'ls_'+key)]
        lo,hi = pos[ids].min(0)-pivot,pos[ids].max(0)-pivot
        b.centre,b.half = [*((hi+lo)/2),1.],[*((hi-lo)/2),1.]
        for i in ids:
            skins[i] = ((b.index,1.),)
    return skins


def tube(name,a,b,rings):
    a,b=np.array(a),np.array(b)
    axis=b-a
    u=np.cross(axis,[1.,0.,0.])
    u/=np.linalg.norm(u)
    v=np.cross(axis/np.linalg.norm(axis),u)
    mesh=om.Part(name,name,[],[])
    for j,(t,radius) in enumerate(rings):
        for i in range(12):
            normal=u*np.cos(i*np.pi/6)+v*np.sin(i*np.pi/6)
            mesh.verts.append(om.Vertex(tuple(a+t*axis+radius*normal),tuple(normal),(.5,t)))
            if j:
                p,q=(j-1)*12+i,(j-1)*12+(i+1)%12
                mesh.tris.extend([(p,q,q+12),(p,q+12,p+12)])
    return mesh


def transports(md,host,host_mesh,textures,shift):
    folder=cargo.model_dir()
    if not folder:
        raise ValueError('Airlift requires the prepared c130/transport.obj model')
    parts=cargo.seal_windows(om.obj_parts(om.read_obj(str(Path(folder)/'transport.obj')),om.Conversion(flip_v=True)))
    xyz=np.vstack([p.positions() for p in parts])
    origin=(xyz.min(0)+xyz.max(0))/2
    origin[1]=xyz[:,1].min()
    materials={}
    for name in sorted({p.material for p in parts}):
        files,slots=cargo._textures(folder,'transport',name)
        textures.update(files)
        md,materials[name]=om.add_material(md,host,cargo.BODY_HOST[2],'airlift_'+name,slots)
    for name,colours in [('sling',[(55,61,64)]*4),('flame',[(240,253,255),(133,218,255),(88,153,245),(226,136,54)])]:
        image=np.zeros((64,16,4),np.uint8)
        for i in range(3):
            image[:,:,i]=np.interp(np.arange(64),[0,16,40,63],[c[i] for c in colours])[:,None]
        image[:,:,3]=255
        fn='edf6vc_ls_'+name+'.dds'
        textures[fn]=texfile_accel.dxt1_dds(texfile.Image(16,64,bytearray(image.tobytes())))
        slots=dict(zip(cargo.BODY_SLOTS,[fn,'edf6vc_landship_00_nm.dds','edf6vc_landship_00_rm.dds']))
        md,materials[name]=om.add_material(md,host,cargo.BODY_HOST[2],'airlift_'+name,slots)
    batches={}
    def add(key,part):
        batches.setdefault((key,part.material),[]).append(part)
    for plane,z in enumerate((-146.,0.,146.)):
        for p in parts:
            key=f'prop_{plane}_{p.name[5:]}' if p.name.startswith('prop_') else 'flight'
            add(key,replace(p,verts=[replace(v,pos=tuple((np.array(v.pos)-origin)*4.3+[0,96,z])) for v in p.verts]))
        for side in (-1,1):
            for fore in (-1,1):
                add('sling',tube('sling',(side*17.,30.,z+fore*14.),(side*6.,100.,z+fore*20.),[(0,.52),(1,.52)]))
    for key,p in sockets(shift):
        if key[-2:] in ('01','02','03'):
            x,y,z=p
            x+=11 if x>0 else -11
            add('flame',tube('flame',(x,15.55,z),(x,-10,z),[(0,2.32),(.16,2.65),(.42,2),(.66,1.64),(.79,1.37),(1,.06)]))
    meshes=list(md.objects[0].meshes)
    for (key,mat),pieces in batches.items():
        bone=mdb.bone_named(md,'ls_'+key)
        meshes.extend(om.build_meshes(host_mesh,[(p,om.rigid(p,bone)) for p in pieces],materials[mat],extent=510.))
    return replace(md,objects=[replace(md.objects[0],meshes=[replace(m,mesh_index=i) for i,m in enumerate(meshes)])])
