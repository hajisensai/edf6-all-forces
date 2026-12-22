"""The district's giant mushroom as an object: EDF6's Berserker (EDF6_Berserker_Middle) with the mushroom's body.

The native class walks, climbs walls, aims, shoots, falls into its ragdoll and gets up, and replicates all of it to the
room, so the plugin has no part in this enemy. What the ant gives is its leg gait (mushroom_model), its ragdoll and its
health."""
from __future__ import annotations

import struct
from copy import deepcopy

import dsgo
import mab_legacy as mab
import rootcpk
import sgo

CLASS = 'EDF6_Berserker_Middle'
FILE = 'OBJECT/AF_MUSHROOM_ENEMY.SGO'
MARK = 'af_mushroom_district'       # tests/autopilot/mushroom_probe.cpp tells this Berserker from the stock ones by it
ATTACKS = ('attack_shoot_both', 'attack_shoot_lr', 'attack_shoot_rl')
EYE_HEIGHT = 23.                    # 目の基準位置: the AI's eye, over the actor's origin
MUZZLE = (0., 0., 2.1)              # in front of a cap plate
# The actor's bounding box: the ant-sized reach of the legs and of both cap sweeps, times GIANT.
BOUNDS = ((-9., -1., -8.), (9., 22., 8.))


# ---------------------------------------------------------------------------------------- expressions

def _expression_nodes(blob: dsgo.Blob) -> list[int]:
    """Where an SGO expression (blob kind 4) keeps its references to other DSGO nodes. u32 tokens: 1 + f64, 3 + node,
    4 + function, 6 / 8 operators alone, 0 the end."""
    at, out = 0, []
    while True:
        token, = struct.unpack_from('<I', blob.data, at)
        at += 4
        if token == 0:
            return out
        if token == 3:
            out.append(at)
        elif token not in (1, 4, 6, 7, 8):
            raise ValueError(f'unknown expression token {token} in {blob.data.hex()}')
        at += {1: 8, 3: 4, 4: 4}.get(token, 0)


def _numbered(raw: bytes) -> dict[int, tuple[str, dsgo.Value]]:
    """{node number in the file: (path, value)}. A stock SGO's table also holds nodes nothing contains, and the
    expressions count those, so the numbers are read from the file and not counted along the tree."""
    doc, out = dsgo.parse(raw), {}
    table, = struct.unpack_from('<I', raw, 4)

    def visit(value, number, path):
        out[number] = path, value
        if isinstance(value, dsgo.Node) and value.items:
            block = table + 16*number
            block += struct.unpack_from('<Q', raw, block)[0]
            children = struct.unpack_from(f'<{len(value.items)}I', raw, block + struct.unpack_from('<I', raw, block+8)[0])
            for i, child in enumerate(children):
                visit(value.items[i], child, f'{path}/{value.names.get(i, i)}')

    visit(doc.root, 0, '')
    return out


def _expression_targets(raw: bytes) -> dict[str, list[str]]:
    """{path of an expression: the paths of the nodes it reads}."""
    nodes = _numbered(raw)
    return {path: [nodes[struct.unpack_from('<I', value.data, at)[0]][0] for at in _expression_nodes(value)]
            for path, value in nodes.values() if isinstance(value, dsgo.Blob) and value.kind == 4}


def _renumber(doc: dsgo.Document, targets: dict[str, list[str]]) -> bytes:
    """`doc` as a file, its expressions reading the nodes `targets` names wherever the edits have moved them."""
    placed = {path: number for number, (path, _) in _numbered(dsgo.compact(doc)).items()}

    def visit(value, path):
        if isinstance(value, dsgo.Node):
            for i, child in enumerate(value.items):
                visit(child, f'{path}/{value.names.get(i, i)}')
        elif isinstance(value, dsgo.Blob) and value.kind == 4:
            data = bytearray(value.data)
            for at, target in zip(_expression_nodes(value), targets[path], strict=True):
                struct.pack_into('<I', data, at, placed[target])
            value.data = bytes(data)

    visit(doc.root, '')
    return dsgo.compact(doc)


# ---------------------------------------------------------------------------------------- the MAB block

def _bone(name: str) -> str:
    """The mushroom's bone for the Berserker's."""
    if name in ('globalSRT', 'e602_berserker_e_middle'):
        return 'globalSRT'
    if name == 'koshi':
        return 'kosi'
    if name.startswith(('foot', 'legB', 'nailFF')):
        return 'ms_sole_' + ('5' if name.endswith('l') else '4')
    if name.startswith(('face_gun', 'hand', 'fingA')):
        return 'ms_cap_' + name[-1]
    if name in ('eye', 'head', 'face_roll'):
        return 'ms_head'
    raise ValueError(f'no mushroom bone for the Berserker\'s {name}')


def _retarget_mab(block: bytes) -> bytes:
    """The Berserker's locators and animation events on the mushroom's bones, its punches as shots.

    A stock Berserker throws its fists with パーツ発射, one key a fist, taking them from PartsShootList. 発射, which its
    head cannon uses, fires the gun battery instead: once a key, so a pair of fists thrown together is one key."""
    layout, records = mab._records(block)
    if layout.flag != mab.RELATIVE:
        raise ValueError('expected an EDF6 Berserker MAB')
    vecs, strings = struct.unpack_from('<I', block, 0x1C)[0], layout.strings_at
    count, = struct.unpack_from('<H', block, 0x10)
    vec_end = vecs + 16*count
    head, names = bytearray(block[:strings]), {}
    added = bytearray()
    for (_, record), (_, locator) in zip(records, mab.mab_locators(block)):
        names[record+4] = bone = _bone(locator.node)
        position = (0., EYE_HEIGHT, 0.) if bone == 'globalSRT' else \
            MUZZLE if locator.node.startswith('face_gun') else (0., 0., 0.)
        for field, value in ((0xC, position), (0x14, (0., 0., 0.)))[:1 if locator.c is None else 2]:
            struct.pack_into('<i', head, record+field, vec_end+len(added)-record)
            added += struct.pack('<4f', *value, 1.)
    struct.pack_into('<H', head, 0x10, count+len(added)//16)
    out = head[:vec_end] + added

    # The events' arguments are small SGOs of their own between the vectors and the strings.
    arguments, plain = {}, None
    for _, _, to in layout.offsets:
        if vec_end <= to < strings and to not in arguments:
            version, values = sgo.read(block[to:])
            if 'node' in values:
                values['node'] = _bone(values['node'])
            arguments[to] = len(out)
            if not values:
                plain = len(out)
            out += sgo.write_depth_first(version, values)
            out += bytes(-len(out) % 16)
    shots = set()
    tracks, = struct.unpack_from('<I', block, 0x18)
    for track in range(tracks, tracks + mab.TRACK*struct.unpack_from('<H', block, 0x0E)[0], mab.TRACK):
        first, _, name, size = struct.unpack_from('<4i', block, track)
        if not mab._text_at(block, track+name).startswith('attack_shoot_'):
            continue
        ticks = set()
        for key in range(track+first, track+first+mab.KEY*size, mab.KEY):
            if mab._text_at(block, key+mab._i32(block, key)) == 'パーツ発射':
                tick, = struct.unpack_from('<f', block, key+4)
                names[key] = 'ms_pose_event' if tick in ticks else '発射'
                ticks.add(tick)
                shots.add(key+0xC)
    if plain is None or not shots:
        raise ValueError('the Berserker\'s punch events have changed')
    for field, base, to in layout.offsets:
        if field in shots:
            struct.pack_into('<i', out, field, plain-base)
        elif to in arguments:
            struct.pack_into('<i', out, field, arguments[to]-base)
        elif to >= strings:
            struct.pack_into('<i', out, field, len(out)+to-strings-base)
    struct.pack_into('<I', out, 0x20, len(out))
    return mab.mab_set_strings(bytes(out + block[strings:]), names)


# ---------------------------------------------------------------------------------------- the object

def _vec(*values) -> dsgo.Node:
    return dsgo.Node([float(x) for x in values])


def build(root: str) -> dict[str, bytes]:
    import mushroom_hitbox
    import mushroom_model
    import mushroom_spore

    giant = mushroom_model.GIANT
    game = rootcpk.Game(root)
    ant = dsgo.parse(game.read('OBJECT', 'GIANTANT01.SGO')).root
    donor = game.read('OBJECT', 'E602_BERSERKER_MIDDLE.SGO')
    doc, targets = dsgo.parse(donor), _expression_targets(donor)
    obj = doc.root
    if ant.get('xgs_scene_object_class') != 'GiantAnt' or obj.get('xgs_scene_object_class') != CLASS:
        raise ValueError('unexpected GiantAnt / Berserker donors')

    for key in ('game_object_durability', 'game_object_drop_item', 'game_object_encount'):
        obj.set(key, ant.get(key))
    obj.set('game_object_camera_setting', dsgo.Node([_vec(0., 2.*giant, 0.), _vec(0., 2.*giant, -20.*giant)]))
    obj.get('game_sound').items.extend(ant.get('game_sound').items)      # the spores' cues are in the ant's bank

    animation, body = obj.get('animation_model'), deepcopy(ant.get('animation_model'))
    model = body.items[0]
    model.items[:2] = ['app:/Object/' + mushroom_model.ARCHIVE, mushroom_model.MODEL]
    for lod in model.items[2].items:
        lod.items[0] = mushroom_model.MODEL
    bounds = body.items[3]                 # the ant's death: its debris members carry the mushroom's pieces
    bounds.items[0] = _vec(12., 12., 12.)
    for i, corner in enumerate(BOUNDS, 1):
        bounds.items[i] = _vec(*(x*giant for x in corner))
    animation.items[0], animation.items[1], animation.items[3] = model, 'app:/Object/EDF6VC_MUSHROOM.CAS', bounds
    animation.items[2].data = _retarget_mab(animation.items[2].data)
    animation.items[4].items = []          # the robot's material animations name its own materials

    ragdoll = ant.get('ragdoll')
    if ragdoll.items[0].rsplit('/', 1)[-1].lower() != mushroom_hitbox.DONOR.lower():
        raise ValueError('unexpected GiantAnt physics donor')
    shkt, ragdoll.items[1].data = mushroom_hitbox.ragdoll(game, ragdoll.items[1].data)
    ragdoll.items[0] = 'app:/Object/' + mushroom_hitbox.FILE
    obj.set('ragdoll', ragdoll)
    settings = obj.get('BerserkerSettings')
    for key, bodies in (('NoSeparationBodies', ('kao', 'hara')),
                        ('DownRagdollBodies', ('kosi', 'hara', 'siri', 'kao', 'maeasi1_l', 'maeasi1_r',
                                               'usiroasi1_l', 'usiroasi1_r'))):
        settings.get(key).items = ['RagDollProxys.' + name for name in bodies]
    settings.get('WakeupNode').items[0] = 'kosi'
    settings.get('AttackSetting').items[1].items = [dsgo.Node([name]) for name in ATTACKS]
    walking = obj.get('WalkingEnemyBase')
    walking.set('InterpolateNode', 'kosi')
    walking.get('CollisionSetting').set('Radius', 2.*giant)

    gun = obj.get('gun_battery_settings')
    for key, value in mushroom_spore.battery().items():
        gun.set(key, value)
    gun.set('effect_arc', 'app:/' + mushroom_spore.ARCHIVE)
    targets['/gun_battery_settings/bullet/damage'] = ['/game_object_level']
    obj.set(MARK, 1.)
    return {FILE: _renumber(doc, targets), 'OBJECT/' + mushroom_hitbox.FILE: shkt, **mushroom_spore.extra_files(game)}
