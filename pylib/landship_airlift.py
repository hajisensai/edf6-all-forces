"""Six standard transports over the GR036 and the landing jets beneath it."""
from dataclasses import replace
from pathlib import Path
import numpy as np
import c130_model as cargo
import mdb
import obj_model as om
import texfile
import texfile_accel

CARRIERS = [(x, z) for z in (-146., 0., 146.) for x in (-38., 38.)]
LIFTS = tuple(f'lift_{i}' for i in range(6))


def sockets(layout):
    """Every moving thruster part and the pin it turns on, measured in the hull mesh (landship_layout)."""
    for nozzle in layout.nozzles:
        yield nozzle.key, nozzle.trunnion + layout.shift, nozzle.faces
    for bay in layout.bays:
        yield bay.key, bay.hinge + layout.shift, bay.cover


def validate(md, lifts=False, detail=True):
    """`detail`: false for a distance model, which has dropped the 0.7 m launch covers."""
    names = ['flight', 'sling', 'flame', *(f'{side}{row}_{part}' for side in 'LR' for row in '12' for part in ('01', '02', '03', 'Cover')),
             *(f'prop_{i}_{j}' for i in range(len(CARRIERS)) for j in range(1, 5))]
    expected = {mdb.bone_named(md, 'ls_' + name) for name in names}
    if lifts:
        expected.update(mdb.bone_named(md, 'ls_' + name) for name in LIFTS)
    used = set()
    for obj in md.objects:
        for mesh in obj.meshes:
            joint = next(e for e in mesh.elems if e.name.lower() == 'blendindices')
            if joint.fmt != 21:
                raise ValueError('Unexpected airlift skin index format')
            # Every visual in this rig uses one rigid joint per vertex.
            used.update(mesh.vdata[joint.offset:mesh.vsize*mesh.nverts:mesh.vsize])
    if not expected <= used:
        missing = [md.name_of(md.bones[i].name) for i in expected-used]
        raise ValueError(f'Missing weighted airlift parts: {missing}')
    check_reach(md, detail)


# How far (m) the vertices a bone carries may be from it. A part skinned to a wrong bone lands where that bone goes:
# the 247 launch covers once hung on the transports' propellers and flew round them as black slivers.
REACH = {'ls_prop_': 2.6, 'ls_row_': 8.6, 'ls_lift_': 12., 'ls_flight': 175.}


def check_reach(md, detail=True):
    from landship_motion import DECK_Z
    bind = mdb.bind_world(md)
    seen = {}
    for obj in md.objects:
        for mesh in obj.meshes:
            joint = next(e for e in mesh.elems if e.name.lower() == 'blendindices')
            bones = np.frombuffer(mesh.vdata, 'u1').reshape(-1, mesh.vsize)[:mesh.nverts, joint.offset]
            place = next(e for e in mesh.elems if e.name.lower() == 'position')
            points = np.array(mdb.read_elem(mesh, place.name, place.channel))[:, :3]
            for index in np.unique(bones):
                away = np.linalg.norm(points[bones == index] - bind[index][12:15], axis=1).max()
                seen[index] = max(seen.get(index, 0.), float(away))
    names = {md.name_of(md.bones[i].name): d for i, d in seen.items()}
    for name, away in names.items():
        limit = next((v for k, v in REACH.items() if name.startswith(k)), None)
        if limit is not None and away > limit:
            raise ValueError(f'{name}: carries a vertex {away:.1f} m away, at most {limit} m expected')
    missing = [row for row in range(len(DECK_Z)) if f'ls_row_{row}' not in names]
    if missing and detail:
        raise ValueError(f'Launch cover rows without geometry: {missing}')
    return names


def bind(md, parent, layout):
    origin = np.array(mdb.bind_world(md)[mdb.bone_named(md,parent)][12:15])
    pivots = {key: pivot for key, pivot, _ in sockets(layout)}
    pivots.update(flight=(0,96,0), sling=(0,96,0), flame=(0, exit_height(layout), 0))
    for plane, (across, along) in enumerate(CARRIERS):
        for j, hub in enumerate((9.82105, 4.92605, -4.92595, -9.82095), 1):
            pivots[f'prop_{plane}_{j}'] = (across + hub, 100.095, along + 5.64318)
    for i, name in enumerate(LIFTS):
        pivots[name] = (-16.45 if i%2 == 0 else 16.45, 31.8, (3.67, -2.49, -8.64)[i//2])
    for name,pivot in pivots.items():
        b = md.bones[mdb.insert_bone(md,'ls_'+name,parent)]
        b.local[12:15] = list(pivot-origin)
        b.inv_bind = mdb.inverse_affine(mdb.bind_world(md)[b.index])
        b.kind, b.bounded = 3, 1


def exit_height(layout):
    heights = [n.exit[1] + layout.shift[1] for n in layout.nozzles]
    if np.ptp(heights) > .05:
        raise ValueError('The twelve nozzles do not end at one height')
    return float(np.mean(heights))


def skin_thrusters(part, ids, skins, md, layout):
    """Hang the measured nozzles and bay covers on their own pins. Their housings stay on the hull."""
    pos = np.array(part.positions())
    vertex = layout.scene.triangles
    for key, pivot, faces in sockets(layout):
        own = np.unique(vertex[faces])
        at = np.minimum(np.searchsorted(ids, own), len(ids) - 1)
        if not np.array_equal(ids[at], own):
            raise ValueError(f'{key}: not on the fittings sheet')
        b = md.bones[mdb.bone_named(md, 'ls_' + key)]
        lo, hi = pos[at].min(0) - pivot, pos[at].max(0) - pivot
        b.centre, b.half = [*((hi + lo) / 2), 1.], [*((hi - lo) / 2), 1.]
        for i in at:
            skins[i] = ((b.index, 1.),)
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


def deck_drones(game, md, textures, meshes):
    """Park the same PD607 that the mission hands to EDF's aircraft AI."""
    import jet_models
    name = 'EDF6VC_DRONE.MRAB'
    recipe = jet_models.MODELS[name]
    archive = mdb.rab_read(jet_models.build(game, {name: recipe})[name])
    model = mdb.mdb_read(next(f.data for f in archive.files if f.name.lower() == recipe.model.lower()))
    source = model.objects[0].meshes[0]
    material = model.materials[source.material]
    slots = {s.kind: model.textures[s.texture].filename for s in material.textures}
    for filename in slots.values():
        textures[filename] = next(f.data for f in archive.files if f.name.lower() == filename.lower())
    md, index = om.add_material(md, model, model.name_of(material.name), 'ls_deck_drone', slots)
    positions = mdb.read_elem(source, 'POSITION')
    normals = mdb.read_elem(source, 'NORMAL')
    uv = mdb.read_elem(source, 'TEXCOORD')
    triangles = np.frombuffer(source.indices, '<u2').reshape(-1,3).tolist()
    bind = mdb.bind_world(md)
    pieces = []
    for lift in LIFTS:
        joint = mdb.bone_named(md, 'ls_' + lift)
        pivot = np.asarray(bind[joint][12:15])
        verts = [om.Vertex(tuple(pivot + p[:3]), n[:3], tex) for p,n,tex in zip(positions,normals,uv)]
        part = om.Part(lift, 'ls_deck_drone', verts, triangles)
        pieces.append((part, om.rigid(part, joint)))
    meshes.extend(om.build_meshes(source, pieces, index, extent=510.))
    return md


def transports(game,md,host,host_mesh,textures,layout):
    import wt_tracked
    from dreadnought_model import LIGHT_SLOTS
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
    layouts = {}
    # GR036 AfterBurnerShock002 uses warm ivory and #FFCA00. A luminous
    # interior and a separately blended turbulent fringe use EDF materials.
    for name,colours in [('sling',[(55,61,64)]*4),
                         ('flame',[(255,249,220),(255,222,135),(255,182,40),(246,98,8)]),
                         ('glow',[(255,238,177),(255,202,0),(255,160,45),(204,115,53)])]:
        image=np.zeros((64,16,4),np.uint8)
        for i in range(3):
            image[:,:,i]=np.interp(np.arange(64),[0,16,40,63],[c[i] for c in colours])[:,None]
        image[:,:,3]=255
        fn='edf6vc_ls_'+name+'.dds'
        spec = {'name': 'airlift_'+name}
        if name == 'flame':
            spec.update(template=wt_tracked.LIGHT, light=3.5)
        if name == 'glow':
            spec['alpha'] = {'mode':'blend'}
            image[:,:,3] = np.interp(np.arange(64),[0,8,32,63],[75,140,47,0])[:,None]
        encode = texfile_accel.dxt5_dds if name=='glow' else texfile_accel.dxt1_dds
        textures[fn]=encode(texfile.Image(16,64,bytearray(image.tobytes())))
        slots = LIGHT_SLOTS if name=='flame' else cargo.BODY_SLOTS
        maps=dict(zip(slots,[fn,'edf6vc_landship_00_nm.dds','edf6vc_landship_00_rm.dds']))
        md,materials[name],layouts[name]=wt_tracked.add_surface_material(game,md,host,cargo.BODY_HOST[2],spec,maps)
    batches={}
    def add(key,part):
        batches.setdefault((key,part.material),[]).append(part)
    for plane, (x,z) in enumerate(CARRIERS):
        for p in parts:
            key=f'prop_{plane}_{p.name[5:]}' if p.name.startswith('prop_') else 'flight'
            add(key,replace(p,verts=[replace(v,pos=tuple(np.array(v.pos)-origin+[x,96,z])) for v in p.verts]))
        side = np.sign(x)
        for fore in (-1,1):
            add('sling',tube('sling',(side*17.,30.,z+fore*14.),(x,97.5,z+fore*4.),[(0,.36),(1,.36)]))
    for nozzle in layout.nozzles:
        x, y, z = nozzle.exit + layout.shift
        length = 21. + 2.2*int(nozzle.key[-1])
        add('flame',tube('flame',(x,y,z),(x,y-length,z),
                         [(0,2.2),(.15,1.8),(.3,2.1),(.51,1.1),(.65,1.35),(.84,.6),(1,.04)]))
        add('flame',tube('glow',(x,y,z),(x,y-length*1.45,z),
                         [(0,2.46),(.18,3.6),(.42,3.1),(.66,3.9),(1,4.7)]))
    meshes=list(md.objects[0].meshes)
    md = deck_drones(game, md, textures, meshes)
    for (key,mat),pieces in batches.items():
        bone=mdb.bone_named(md,'ls_'+key)
        meshes.extend(om.build_meshes(layouts.get(mat,host_mesh),[(p,om.rigid(p,bone)) for p in pieces],materials[mat],extent=510.))
    return replace(md,objects=[replace(md.objects[0],meshes=[replace(m,mesh_index=i) for i,m in enumerate(meshes)])])
