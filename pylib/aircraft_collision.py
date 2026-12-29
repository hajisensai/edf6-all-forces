"""Aircraft contact shapes measured from the actual rendered mesh, including its wings.

The 506 has TWO collision shapes: its flight body (normally a box) and its animation
ragdoll (normally a helicopter). We generate a tagged ragdoll body compound; body506.cpp
also uses that exact compound for the flight body. NPC, parked and requested aircraft
share these files. No game directory is written by this module.

The compound is a height-field of small solid convex cells (pylib/hkshape.py: each a hull with its own mass
properties, the compound their combination; the body proxy's massDistribution is removed so that the game derives
it from them). Triangles are clipped to
each X/Z cell before measuring its Y range, so empty corners around swept wings stay
empty. Unlike a vertex-only sampler this includes long triangles spanning many cells.
This is a conservative collision approximation, not a triangle-perfect mesh: 24 by 32
cells (the 500 m Dreadnought: DN_GRID, 48 by 64), at most one cell of silhouette error and a 3 cm skin for
zero-thickness surfaces.
Landing gear is included in the grounded bind pose (its movement is cosmetic).
"""
from __future__ import annotations

import math
import struct
from functools import lru_cache

import hkfile
import hkshape
import jet_models
import model_pieces
from mdb import bind_world, ident, read_elem

MAGIC = 0x4544463641495231  # EDF6AIR1: native hknpShape::userData, src/body506.cpp
STOCK = 'RAGDOLL_V506_HELI.SHKT'
NX, NZ = 24, 32
SKIN = 0.03
FILES = {None: 'EDF6VC_AIRFRAME_BOMBER.SHKT',
         **{k: k.replace('.MRAB', '_AIRFRAME.SHKT') for k in jet_models.MODELS},
         **{k: f'EDF6VC_AIRFRAME_{k.upper()}.SHKT' for k in jet_models.STOCK_BOMBERS}}
# The Dreadnought's ships (pylib/dreadnought_model.py): made from the user's model folder, so tools/make_dreadnought.py
# writes these (assets_of), not tools/make_jets.py (assets: FILES).
DN_FILES = {k: k.replace('.MRAB', '_AIRFRAME.SHKT') for k in jet_models.DN_FILES}
# The model pack's C-130s (pylib/c130_model.py): tools/make_c130.py writes these the same way.
C130_FILES = {k: k.replace('.MRAB', '_AIRFRAME.SHKT') for k in jet_models.C130_FILES}
# ...and the support's air carrier (pylib/helicarrier_model.py): tools/make_helicarrier.py writes it the same way.
HELICARRIER_FILES = {jet_models.HELICARRIER_FILE: jet_models.HELICARRIER_FILE.replace('.MRAB', '_AIRFRAME.SHKT')}
# ...and the support calls' real aircraft (pylib/real_jet_model.py): tools/make_real_jets.py writes them the same way.
REALJET_FILES = {k: k.replace('.MRAB', '_AIRFRAME.SHKT') for k in jet_models.REALJET_FILES}
# ...and the Arsenal Bird and its M101 (pylib/salvo_model.py): tools/make_jets.py writes them next to the models, only
# when the model folder is there (not in its FILES, which it always writes).
SALVO_FILES = {f: f.replace('.MRAB', '_AIRFRAME.SHKT') for f in jet_models.SALVO_MODEL_NAMES}
# Every airframe made from the model pack (not tools/make_jets.py's FILES): its SGO's body is its ragdoll's mesh compound
# (vcobjects.AIRFRAME_MEMBER).
PACK_FILES = {**DN_FILES, **C130_FILES, **HELICARRIER_FILES, **REALJET_FILES, **SALVO_FILES}
# The 500 m dreadnought's own grid (tools/make_dreadnought.py, tools/prep_dreadnought.py: its markers stand on and clear
# these cells): a cell is its column's highest point, and at 24 x 32 (9.5 by 15.6 m) 39.5% of its hull's area had its
# collision more than 1.5 m over the drawn deck (3.1 m on average, 57 m at the worst, by a 96 x 128 grid of the
# installed model, 2026-10-25): soldiers stood on air by its turrets and superstructure (the user, 2026-10-25:
# 「无畏舰…模型和实际不符」). 48 x 64 (4.75 by 7.8 m, 2451 cells) nests in it: 16.2%, 1.06 m on average.
DN_GRID = (48, 64)
DN_SHIP = 'EDF6VC_DN_DREADNOUGHT.MRAB'


@lru_cache(maxsize=2)
def primer_proxy_offsets(game):
    """V506's eight original bodies relative to the main body's origin.

    A creature animates one body bone. Its proxies still use the V506
    joints. Read the actual bind positions from the same SHKT, including
    the unrounded hinge offsets. Do not rebuild or simplify its shapes.
    """
    physics = hkfile.Physics.read(game.read('OBJECT', STOCK))
    if len(physics.systems) != 1:
        raise ValueError('unexpected V506 ragdoll system count')
    system = physics.systems[0]
    bodies = system.bodies
    root = system.body('RagDollProxys.body')
    if len(bodies) != 8 or len(system.joints) != 7 or len({b.name for b in bodies}) != len(bodies):
        raise ValueError('unexpected V506 ragdoll topology')
    for b in bodies:
        if (b.shape is None or not all(map(math.isfinite, b.position))
                or not math.dist(b.orientation, (0., 0., 0., 1.)) < 1e-6):
            raise ValueError(f'unexpected V506 bind transform for {b.name}')
    for j in system.joints:
        a, b = j.pivot('A'), j.pivot('B')
        if a is None or b is None or not (0 <= j.body_a < 8 and 0 <= j.body_b < 8):
            raise ValueError('invalid V506 ragdoll pivot')
        left = [p + d for p, d in zip(bodies[j.body_a].position, a)]
        right = [p + d for p, d in zip(bodies[j.body_b].position, b)]
        if not math.dist(left, right) < 1e-5:
            raise ValueError('V506 joint is not at rest in the source pose')
    return {b.name: tuple(p - c for p, c in zip(b.position, root.position)) for b in bodies}


PRIMER_RIG = 'OBJECT/EDF6VC_PRIMER_RAGDOLL.SHKT'


def _primer_frame_shape(raw: bytes, binding: bytes) -> bytes:
    """Rebase the eight V506 body positions onto the creature's body bone.

    Only their common Y origin differs. Preserve shape, inertia, material,
    flags, local pivots, orientations and every other byte of the source.
    Never change the stock tagfile referenced by aircraft.
    """
    import sgo
    import ragdoll_fit

    source = hkfile.Physics.read(raw)
    if (len(source.systems) != 1 or source.systems[0].kind != 'hknpPhysicsSystemData'
            or len(source.systems[0].joints) != 7 or source.write() != raw):
        raise ValueError('unsupported Primer source rig')
    _, obj = sgo.read(binding)
    links = ragdoll_fit.links(obj, 'ragdoll_from_animation')
    poses = {link.dst: link.off.t for link in links}
    bodies = source.bodies()
    if (len(links) != 8 or len(poses) != 8 or len(bodies) != 8 or set(poses) != {b.name for b in bodies}
            or any(link.src != 'body' or link.off.q != (0., 0., 0., 1.) for link in links)):
        raise ValueError('expected eight upright Primer proxies on the same model bone')
    original = [b.position for b in bodies]
    dy = poses['RagDollProxys.body'][1] - source.body('RagDollProxys.body').position[1]
    if not math.isfinite(dy) or abs(dy + 1.6373787) > 1e-5:
        raise ValueError('unrecognized Primer body origin')
    for b in bodies:
        x, y, z = b.position
        target = poses[b.name]
        if not math.dist((x, y + dy, z), target) < 1e-6:
            raise ValueError(f'{b.name}: changed joint offsets')
        b.set_position((x, target[1], z))
    result = source.write()
    # Restoring only the eight Y values must reconstruct every source
    # byte. Prohibit reordering of tag blocks or rewriting constraints.
    check = hkfile.Physics.read(result)
    for b, old in zip(check.bodies(), original):
        x, y, z = b.position
        if y != poses[b.name][1]:
            raise ValueError('unexpected Primer frame precision')
        b.set_position((x, old[1], z))
    if len(result) != len(raw) or check.write() != raw:
        raise ValueError('a field other than the eight Primer Y origins changed')
    return result


def primer_prediction_distance(distance: float) -> float:
    if type(distance) not in (int, float) or distance not in (.5, 1.):
        raise ValueError('expected a Primer prediction distance of 0.5 or 1.0 m')
    return float(distance)


def primer_lookahead_shape(frame: bytes, *, distance: float = .5) -> bytes:
    """Opt-in contact prediction on the private, already rebased Primer rig.

    The two trial distances cover straight 30 or 60 m/s approaches in
    one 60 Hz step, before accounting for angular motion. EDF
    transfers the cinfo field into body+0x3C at 0xE4214C. Its candidate
    envelope and pre-contact pair cache consume that field. Full casts
    save and clear it (0xEC1F3B), then restore it (0xEC5294).
    """
    from hktag import Tag

    distance = primer_prediction_distance(distance)
    physics = hkfile.Physics.read(frame)
    if len(physics.systems) != 1 or physics.systems[0].kind != 'hknpPhysicsSystemData':
        raise ValueError('expected only the private Primer physics system')
    system = physics.systems[0]
    if (len(system.bodies) != 8 or len(system.joints) != 7 or system.bodies[0].name != 'RagDollProxys.body'
            or not math.dist(system.bodies[0].position, (0., 1e-6, 0.)) < 1e-7
            or [len(hkshape.instances(b.shape)) for b in system.bodies] != [43, 1, 3, 2, 2, 2, 2, 3]
            or any(b.motion_type != 2 or b.value['collisionLookAheadDistance'].f32() != 0. for b in system.bodies)):
        raise ValueError('expected the eight unmodified, rebased Primer bodies')
    # Locate the exact serialized field independently of the typed object
    # model. Reject any reserialization difference outside that one float.
    tag = Tag(frame)
    scene = tag.root_variant('hknpPhysicsSceneData')
    _, systems, _ = tag.item(tag.u32(scene + tag.offset('hknpPhysicsSceneData', 'systemDatas')))
    _, root, _ = tag.item(tag.u32(systems))
    _, first, count = tag.item(tag.u32(root + tag.offset('hknpPhysicsSystemData', 'bodyCinfos')))
    field = 'hknpPhysicsSystemData::bodyCinfoWithAttachment'
    offset = first + tag.offset(field, 'collisionLookAheadDistance')
    if count != 8 or frame[offset:offset + 4] != struct.pack('<f', 0.):
        raise ValueError('unexpected private Primer prediction field')
    system.bodies[0].value['collisionLookAheadDistance'].set_f32(distance)
    result = physics.write()
    if result != frame[:offset] + struct.pack('<f', distance) + frame[offset + 4:]:
        raise ValueError('a field other than the primary prediction distance changed')
    return result


def primer_frame_files(game, read) -> dict[str, bytes]:
    """Build a private rig and five references from local, pose-corrected assets."""
    import ragdoll_fit
    import sgo
    import vcobjects as vc

    source = game.read('OBJECT', STOCK)
    staged = {}
    for name in ('centipede', 'dragonfly', 'hawkmoth', 'emperor', 'butterfly'):
        key = f'edf6tr_{name}_mission'
        jet = vc.JETS[key]
        path = 'OBJECT/' + jet.file.removesuffix('.MRAB') + '.SGO'
        data = read(path)
        version, obj = sgo.read(data)
        model = obj['animation_model'][0]
        rag = obj['ragdoll']
        if (not jet.creature or obj['xgs_scene_object_class'] != 'Vehicle506_Helicopter'
                or vc._value(obj['mission_setup'][1][0]) != jet.mark
                or model[:2] != list(jet.model) or rag[0].upper() != 'APP:/OBJECT/' + STOCK):
            raise ValueError(f'{name}: unexpected Primer source')
        if PRIMER_RIG not in staged:
            staged[PRIMER_RIG] = _primer_frame_shape(source, rag[1])
        archive = jet_models.rab_read(read('OBJECT/' + jet.file))
        members = {item.name.lower(): item for item in archive.files}
        meshes = [model[1]]
        if len(model) == 3:
            meshes.extend(row[0] for row in model[2])
        for mesh in meshes:
            md = jet_models.mdb_read(members[mesh.lower()].data)
            before = ragdoll_fit.problems(md, source, rag[1])
            after = ragdoll_fit.problems(md, staged[PRIMER_RIG], rag[1])
            if len(before) != 16 or after:
                raise ValueError(f'{mesh}: unexpected initial or corrected bind pose ({len(before)}, {after[:1]})')
        rag[0] = 'app:/' + PRIMER_RIG.lower()
        staged[path] = sgo.write(version, obj)
    return staged


def grid_of(key) -> tuple[int, int]:
    """A model_key's collision grid: the dreadnought's DN_GRID, every other aircraft's NX x NZ."""
    return DN_GRID if key == DN_SHIP else (NX, NZ)


def file_of(key) -> str:
    """The airframe file of a model_key."""
    return FILES[key] if key in FILES else PACK_FILES[key]


def model_key(jet, model):
    """Supported rendered model, or False for aircraft built elsewhere (Primer/sub)."""
    if jet.file in jet_models.MODELS or jet.file in PACK_FILES:
        return jet.file
    if jet.box_model in jet_models.STOCK_BOMBERS:
        return jet.box_model
    if jet.model is not None:
        return False
    if model == ['app:/object/edf6vc_jet.mrab', 'bomber501.mdb']:
        return None
    if model is None:
        return False  # a caller using the legacy, ungrounded stock bomber
    file = model[1].removesuffix('.mdb')
    return file if file in jet_models.STOCK_BOMBERS else False


def triangles(md):
    """Triangle vertices in the same model-space bind frame as jet_models.model_box."""
    world = bind_world(md)
    for obj in md.objects:
        for mesh in obj.meshes:
            elem = next(e for e in mesh.elems if e.name.lower() == 'position')
            raw = read_elem(mesh, elem.name, elem.channel)
            matrix = ident() if mesh.flags[1] else world[obj.bone]
            points = [tuple(sum(p[k] * matrix[4*k+c] for k in range(3)) + matrix[12+c]
                            for c in range(3)) for p in raw]
            indices = struct.unpack('<' + 'H'*(len(mesh.indices)//2), mesh.indices)
            for i in range(0, len(indices), 3):
                yield tuple(points[k] for k in indices[i:i+3])


def _clip(poly, axis, edge, sign):
    out = []
    for a, b in zip(poly, poly[1:] + poly[:1]):
        da, db = sign*(a[axis]-edge), sign*(b[axis]-edge)
        if da >= -1e-9:
            out.append(a)
        if (da >= 0) != (db >= 0):
            t = da/(da-db)
            out.append(tuple(a[k]+t*(b[k]-a[k]) for k in range(3)))
    return out


def mesh_cells(tris, nx=NX, nz=NZ):
    """Model-space (min,max) boxes of occupied cells; the actual clipped geometry bounds."""
    tris = list(tris)
    lo, hi = jet_models.bbox([p for tri in tris for p in tri])
    dx, dz = (hi[0]-lo[0])/nx, (hi[2]-lo[2])/nz
    if not dx > 0 or not dz > 0:
        raise ValueError('aircraft has no X/Z extent')
    cells = {}
    for tri in tris:
        x0 = max(0, min(nx-1, int((min(p[0] for p in tri)-lo[0])/dx)))
        x1 = max(0, min(nx-1, int((max(p[0] for p in tri)-lo[0])/dx)))
        z0 = max(0, min(nz-1, int((min(p[2] for p in tri)-lo[2])/dz)))
        z1 = max(0, min(nz-1, int((max(p[2] for p in tri)-lo[2])/dz)))
        for x in range(x0, x1+1):
            for z in range(z0, z1+1):
                poly = list(tri)
                for axis, edge, sign in ((0, lo[0]+x*dx, 1), (0, lo[0]+(x+1)*dx, -1),
                                         (2, lo[2]+z*dz, 1), (2, lo[2]+(z+1)*dz, -1)):
                    poly = _clip(poly, axis, edge, sign)
                    if not poly:
                        break
                if not poly:
                    continue
                a, b = jet_models.bbox(poly)
                if (x, z) in cells:
                    olda, oldb = cells[x, z]
                    a, b = [min(a[k], olda[k]) for k in range(3)], [max(b[k], oldb[k]) for k in range(3)]
                cells[x, z] = a, b
    # A wing may be a plane, so give it a small thickness on both sides. Keep the
    # wheel contact (minimum Y) exactly on the model's existing grounded origin.
    return [(tuple(a[k] if b[k]-a[k] >= 2*SKIN else max(lo[k], (a[k]+b[k])/2-SKIN) for k in range(3)),
             tuple(b[k] if b[k]-a[k] >= 2*SKIN else (a[k]+b[k])/2+SKIN for k in range(3)))
            for _, (a, b) in sorted(cells.items())]


def _compound(tf, boxes, magic=0):
    """A new compound of axis-aligned solid boxes (pylib/hkshape.py: each a convex hull with its own mass properties,
    the compound their combination, its aabb / radius / simd tree from them)."""
    children = []
    for lo, hi in boxes:
        corners = [(x, y, z) for x in (lo[0], hi[0]) for y in (lo[1], hi[1]) for z in (lo[2], hi[2])]
        children.append(((0.0, 0.0, 0.0, 1.0), (0.0, 0.0, 0.0), hkshape.write_convex(tf, hkshape.convex_data(corners))))
    return hkshape.write_compound(tf, children, user_data=magic)


# 'cells' (the default): the 24 x 32 height field of solid boxes above. 'pieces': the model's own connected pieces,
# each cut until nearly convex and wrapped in a hull (pylib/model_pieces.py): tighter round the wings' sweep and the
# fuselage's curves, but untested in the game (docs/notes/model-pipeline-2026-10-20.md has the offline comparison).
MODE = 'cells'
PIECE_TOLERANCE = 0.05     # m: how deep a model vertex may stand inside its piece's hull
PIECE_LIMIT = 512          # compound children at most (the cells reach 466)


def _pieces(tf, tris, magic=0):
    """A compound of the model's convex pieces (MODE 'pieces')."""
    sets = model_pieces.fit(tris, tolerance=PIECE_TOLERANCE, max_vertices=32, max_pieces=PIECE_LIMIT,
                            min_size=0.05, thickness=2*SKIN)
    children = [((0.0, 0.0, 0.0, 1.0), (0.0, 0.0, 0.0), hkshape.write_convex(tf, hkshape.convex_data(s)))
                for s in sets]
    return hkshape.write_compound(tf, children, user_data=magic)


@lru_cache(maxsize=32)
def build(game, key, mode=None):
    """Return one complete .SHKT; all points relative to the unchanged full-model centre."""
    return airframe(game, jet_models._model_of(game, key), jet_models.model_box(game, key)[0], mode, grid_of(key))


def airframe(game, md, centre, mode=None, grid=(NX, NZ)):
    """One complete .SHKT of model `md`, its points relative to `centre` (the vehicle's position: its SGO's box centre),
    its cells `grid` (x, z). tools/make_dreadnought.py measures the dreadnought as fitted (its hangar modules) about its
    whole model's centre, on DN_GRID."""
    model_tris = list(triangles(md))
    boxes = [(tuple(lo[k]-centre[k] for k in range(3)), tuple(hi[k]-centre[k] for k in range(3)))
             for lo, hi in mesh_cells(model_tris, *grid)]
    tris = [tuple(tuple(p[k]-centre[k] for k in range(3)) for p in tri) for tri in model_tris]
    physics = hkfile.Physics.read(game.read('OBJECT', STOCK))
    body = _pieces(physics.tf, tris, MAGIC) if (mode or MODE) == 'pieces' else _compound(physics.tf, boxes, MAGIC)
    # Retain all stock proxy names and constraints for the 506's animation/death
    # code, but its helicopter blades must no longer collide outside the aircraft.
    # The stand-ins' tiny box is a convex, not a compound: the airframe is the ragdoll's one compound, which is how the
    # plugin finds it (src/body506.cpp AirframeShape; a compound stand-in, shared by seven parts, had been taken for it
    # and the Dreadnought flew as a 1 cm box, through the ground: range 2026-10-21).
    lo, hi = max(boxes, key=lambda b: math.prod(b[1][k]-b[0][k] for k in range(3)))
    point = [(lo[k]+hi[k])/2 for k in range(3)]
    tiny = hkshape.write_convex(physics.tf, hkshape.convex_data(
        [(point[0]+x, point[1]+y, point[2]+z) for x in (-0.005, 0.005) for y in (-0.005, 0.005) for z in (-0.005, 0.005)]))
    for b in physics.bodies():
        if b.name == 'RagDollProxys.body':
            b.set_shape(body)
            # Its points are the model's, about its centre (the vehicle's position): the stock body's own place over the
            # 506's origin (0, 1.637, 0) would lift the airframe that far over the model (the Dreadnought's deck 1.6 m
            # over the drawn one: a soldier put on it stood inside its cells and fell through, range 2026-10-21).
            b.set_position((0.0, 0.0, 0.0))
            # The helicopter's centre of mass and inertia do not belong to the airframe: without a massDistribution
            # the game derives them from the new shape's (SHKT Editor manual 2.7, confirmed in game there).
            b.value['massDistribution'].set_target(None)
        else:
            # The other proxies stand in for the 506's parts (its death animation and joints name them): their
            # massDistribution stays the 506 part's, the tiny box only keeps them out of every collision.
            b.set_shape(tiny)
    out = physics.write()
    import shkt_check
    kept = {p.where for p in shkt_check.stale_mass_distributions(out, game.read('OBJECT', STOCK))}
    want = {f'body {b.name!r}' for b in physics.bodies() if b.name != 'RagDollProxys.body'}
    if kept != want:
        raise ValueError(f'airframe mass distributions: kept {sorted(kept)}, expected the stand-ins {sorted(want)}')
    return out


def assets(game):
    return assets_of(game, FILES)


def assets_of(game, files: dict) -> dict:
    return {name: build(game, key) for key, name in files.items()}


# The carrier's nacelles (src/nacelle_reach.h, jet_flight.cpp Thrusters): the collision is the grounded bind pose, its
# bottom the model origin's plane, but the plugin tilts the four nacelles about their X (HingePose: local Y' = co Y + si Z,
# Z' = -si Y + co Z) from 0 to -NACELLE_BACK; the front pair then reaches 5.2 m under that plane. Their lowest model y
# every NACELLE_STEP degrees, so the plugin keeps them over the ground under it.
# The support's Helicarrier (jet_models.HELICARRIER_FILE) tilts its four lift fans under the same names: its own table
# (src/nacelle_reach.h kHcFront / kHcBack, picked by the carrier's mark: jet_flight.cpp Thrusters).
NACELLE_MODEL = 'EDF6VC_CARRIER.MRAB'
NACELLE_STEP, NACELLE_BACK = 5, 110
NACELLES = {'front': 'boosterF_l', 'back': 'boosterB_l'}
NACELLE_TABLES = {NACELLE_MODEL: ('kFront', 'kBack'), jet_models.HELICARRIER_FILE: ('kHcFront', 'kHcBack')}


def nacelle_lowest(game, key=NACELLE_MODEL):
    """{'front'|'back': [lowest model y at tilt 0, -5, ... -NACELLE_BACK degrees]} of the nacelle's skinned vertices."""
    md = jet_models._model_of(game, key)
    world = bind_world(md)
    out = {}
    for side, bone in NACELLES.items():
        i = next(k for k, b in enumerate(md.bones) if md.name_of(b.name) == bone)
        piv = world[i][12:15]
        rows = [world[i][4*r:4*r+3] for r in range(3)]
        pts = jet_models.bind_positions(md, {i})
        local = [[sum((p[c]-piv[c])*rows[r][c] for c in range(3)) for r in range(3)] for p in pts]
        lows = []
        for deg in range(0, -NACELLE_BACK-1, -NACELLE_STEP):
            a = math.radians(deg)
            co, si = math.cos(a), math.sin(a)
            y = [co*rows[1][k]+si*rows[2][k] for k in range(3)], [-si*rows[1][k]+co*rows[2][k] for k in range(3)]
            lows.append(min(piv[1]+d[0]*rows[0][1]+d[1]*y[0][1]+d[2]*y[1][1] for d in local))
        out[side] = lows
    return out
