"""The mushroom's motion, baked over the native Berserker's clips."""
from __future__ import annotations

import math
import struct

import cas_graft
import cas_legacy as cas
import cas_pose
import ragdoll_fit as rf


def _smooth(x: float) -> float:
    t = min(1.0, max(0.0, x))
    return t*t*(3-2*t)


def _quat(x, y, z):
    # Rotation written as EDF6 CANM 0x300 quaternion keys with a common hemisphere.
    return cas.euler_to_quat(tuple(map(math.radians, (x, y, z))))


def _axis_power(q, t):
    """The rotation `q` by the part `t` of its angle, the short way round."""
    if q[3] < 0.:
        q = tuple(-x for x in q)
    size = math.sqrt(q[0]*q[0] + q[1]*q[1] + q[2]*q[2])
    if size < 1e-12:
        return 0., 0., 0., 1.
    half = math.atan2(size, q[3])*t
    return (*(x/size*math.sin(half) for x in q[:3]), math.cos(half))


def _lerp3(a, b, t):
    return tuple(x + (y - x)*t for x, y in zip(a, b))


# The half-open caps the mushroom stands and walks with (degrees of the arm hinge). It sleeps closed.
OPENING = 22.
# The bind separation of an arm hinge and its cap plate: 1.8 times (.42, -.03, 0).
HINGE = (.756, -.054, 0.)


def _rest(sign, opening):
    """The arm and cap of one side (sign -1 left, 1 right) held `opening` degrees open: outwards, off the stem."""
    return {
        'ms_arm_': _quat(0., sign*opening*.14, sign*opening*.14),
        'ms_cap_': _quat(-opening*.08, 0., -sign*opening*.24),
    }, (sign*(HINGE[0] + opening*.058), HINGE[1] - opening*.012, 0.)


def _throw(tick, index, sign, twin):
    """One side of the attack at `tick` of its own time line: both caps clap at 36 (twin), or the left cap is flung
    at 56 and the right at 72. Returns ({bone prefix: rotation}, cap translation, jaw degrees, how far it has left
    the rest pose). The strokes start from their own reference pose; _attack turns that into _rest."""
    release = 36. if twin else (56., 72.)[index]
    t = tick - release
    ref_arm = (0., sign*OPENING*.32, sign*OPENING)
    ref_cap = (-OPENING*.28, 0., sign*OPENING*.52)
    ref_shift = (sign*OPENING*.028, OPENING*.007, 0.)
    if twin:
        spread, clap = _smooth((t+36.)/21.), _smooth((t+10.)/8.)
        blend = max(spread, clap)*(1.-_smooth((t-6.)/28.))
        arm = (-24*spread+54*clap, sign*(47*spread-97*clap), sign*32*spread)
        cap = (18*spread, sign*(31*spread-71*clap), sign*24*spread)
        shift = (sign*(2.75*spread-3.32*clap), .88*spread-1.25*clap, -.78*spread+3.45*clap)
        left = _smooth(tick/21.)*(1.-_smooth((tick-42.)/28.))
    else:
        load, sweep = _smooth((t+32.)/18.), _smooth((t+13.)/11.)
        blend = max(load, sweep)*(1.-_smooth((t-4.)/26.))
        arm = (-48*load+89*sweep, sign*(32*load-69*sweep), sign*(48*load-25*sweep))
        cap = (20*load-38*sweep, sign*37*sweep, sign*20*load)
        shift = (sign*1.18*load, 2.25*load-4.30*sweep, 2.8*sweep-.8*load)
        left = _smooth((t+32.)/18.)*(1.-_smooth((t-4.)/26.))
    turns = {'ms_arm_': (_quat(*_lerp3(ref_arm, arm, blend)), _quat(*ref_arm)),
             'ms_cap_': (_quat(*_lerp3(ref_cap, cap, blend)), _quat(*ref_cap))}
    rest, rest_shift = _rest(sign, OPENING)
    rotations = {bone: rf.qmul(_axis_power(rf.qmul(rest[bone], rf.conj(ref)), 1.-left), q)
                 for bone, (q, ref) in turns.items()}
    moved = _lerp3(ref_shift, shift, blend)
    base = (sign*HINGE[0], *HINGE[1:])
    place = tuple(b + m + (r - b - s)*(1.-left) for b, m, r, s in zip(base, moved, rest_shift, ref_shift))
    jaw = 36.*_smooth((t+18.)/15.)*(1.-_smooth((t-4.)/14.))
    return rotations, place, jaw


# The Berserker's attack clips: the ticks its 発射 keys release the left and the right cap's spores at.
ATTACKS = {'attack_shoot_both_start': (70., 70.), 'attack_shoot_lr_start': (65., 104.),
           'attack_shoot_rl_start': (104., 65.), 'attack_headCannon': (60., 60.)}
ATTACK_TICKS = 136.


def _attack(name, tick):
    """The upper body of an attack clip, each cap's stroke stretched so that it lets go on the native release key."""
    twin = ATTACKS[name][0] == ATTACKS[name][1]
    duration = 74. if twin else 136.
    values = {}
    for index, (side, sign) in enumerate((('l', -1), ('r', 1))):
        stamp = ATTACKS[name][index]
        release = 36. if twin else (56., 72.)[index]
        time = release*tick/stamp if tick <= stamp else \
            release + (duration-release)*(tick-stamp)/(ATTACK_TICKS-stamp)
        rotations, place, jaw = _throw(time, index, sign, twin)
        for bone, rotation in rotations.items():
            values[bone+side] = rotation
        values['ms_cap_'+side+'_translation'] = place
        values['ms_jaw_'+side] = _quat(jaw*.38, sign*jaw, 0.)
        if side == 'l':
            if twin:
                spread, clap = _smooth(time/21.), _smooth((time-26.)/8.)
                head = ((-21*spread+38*clap)*(1.-_smooth((time-42.)/28.)), 0., 0.)
            else:
                twist = math.sin((time-26.)*math.tau/76.) if 26. < time < 102. else 0.
                head = (5.*twist, 32.*twist, 22.*twist)
            values['ms_head'] = _quat(*head)
    return values


class Gait:
    """The mushroom's body and legs over the ant's own clips: the stock tracks with the planted soles and the folded
    legs of mushroom_model on top, read at any point of a clip."""

    def __init__(self, template: bytes, motion: dict, bones):
        self.pose = cas_pose.CasPose(template)
        self.clips = {clip.name: clip for clip in self.pose.clips}
        self.motion, self.bones = motion, set(bones)

    def _key(self, clip, frame):
        out = {}
        for track in clip.tracks:
            if track.scale >= 0:
                raise ValueError(f'{clip.name}: unexpected scale track {track.name}')
            if track.name not in self.bones:
                continue
            if track.rotation >= 0:
                out[track.name] = cas_pose.rotation(self.pose, track.rotation, frame)
            if track.translation >= 0:
                out[track.name+'_translation'] = self.pose.translation(track.translation, frame)
        for name, keys in self.motion.get(clip.name, {}).items():
            out[name] = keys[min(frame, len(keys)-1)]
        return out

    def ticks(self, name):
        return cas_pose.clip_info(self.pose, self.clips[name])[0]

    def at(self, name, f):
        """The local transforms at the part `f` of the clip `name`."""
        clip = self.clips[name]
        if name == 'ground_out':
            # The native emergence leans the long stem over. Unfold from the planted stand instead: one key per two
            # ticks (mushroom_model._fold_tracks), held once open.
            position = f*self.ticks(name)/2.
            stand, folds = self._key(self.clips['stand'], 0), self.motion['ground_out']
            def key(i):
                return stand | {n: keys[min(i, len(keys)-1)] for n, keys in folds.items()}
        else:
            position = f*(cas_pose.clip_info(self.pose, clip)[2]-1)
            def key(i):
                return self._key(clip, i)
        i = int(position)
        return {name: _between(a, b, position-i) for (name, a), b in zip(key(i).items(), key(i+1).values())}


def _between(a, b, t):
    if len(a) == 3:
        return _lerp3(a, b, t)
    if sum(x*y for x, y in zip(a, b)) < 0.:
        b = tuple(-x for x in b)
    q = tuple(x + (y-x)*t for x, y in zip(a, b))
    size = math.sqrt(sum(x*x for x in q))
    return tuple(x/size for x in q)


# Additive clips of the Berserker add to whatever plays: a small nod of the head is all of the mushroom's.
NODS = {'damageA': -6., 'damageB': 7., 'damageC': -9.}
# The ant clip under each Berserker clip that is not a plain stand, walk, turn or stagger (_source).
SOURCES = {'wall_walkA_f': 'walk_F', 'wall_walk_b': 'walk_B', 'turn_l': 'turn_L', 'turn_r': 'turn_R', 'death': 'death',
           'ground_out': 'ground_out', 'up_ut': 'ground_out', 'up_ao': 'ground_out', 'fall_start': 'fall',
           'fall_loop': 'fall', 'fall_end': 'fall_end', 'blow_damage_loop': 'blow_damage_f'}
# On a wall the Berserker's frame stays upright, its origin at the surface: the stem hangs beside the wall and the
# legs turn a quarter turn onto it.
WALL_HEIGHT, WALL_REACH = 6.7, 2.07


def _source(name):
    if name in SOURCES:
        return SOURCES[name]
    if name.startswith('walk'):
        return 'walk_' + name[-1].upper()
    if name.startswith('damage_large'):
        return 'damage4_large'
    return 'walk_F' if name.startswith('elude') else 'stand'


def _on_wall(values):
    turned = [[row[0], row[2], -row[1]] for row in cas_pose.quat_rows(values['kosi'])]
    height = values['kosi_translation'][1]
    values['kosi'] = values['ms_head'] = (0., 0., 0., 1.)
    values['kosi_translation'] = (0., WALL_HEIGHT, WALL_REACH-height)
    for family in ('maeasi', 'nakaasi', 'usiroasi'):
        for side in 'lr':
            values[f'ms_fold_{family}1_{side}'] = rf._bone_q(turned)


def berserker_key(gait: Gait, clip, f: float) -> dict:
    """Every bone's local transform at the part `f` of the Berserker's `clip`."""
    name = clip.name
    if name in NODS or name.endswith('_add') or name == 'pose_stand_comp':
        return {'ms_head': _quat(NODS.get(name, 2.)*math.sin(math.tau*f), 0., 0.)}
    source = _source(name)
    values = gait.at(source, f)
    # The eyes curl open in the first 1.2 s of the emergence and shut as it dies; the caps follow.
    tick = f*gait.ticks(source)
    alert = _smooth((tick/60.-.63)/.58) if source == 'ground_out' else 1.-_smooth(tick/40.) if source == 'death' else 1.
    spread = _smooth((tick-38.)/35.) if source == 'ground_out' else \
        1.-_smooth(f*clip.duration/40.) if source == 'death' else 1.
    walking = source.startswith(('walk', 'turn'))
    sway = math.sin(math.tau*f) if walking else 0.
    values['ms_head'] = _quat(3.5*sway, 0., 4.*sway)
    for index, (side, sign) in enumerate((('l', -1), ('r', 1))):
        jaw = 2.4 + 2.2*math.sin(math.tau*f + index*1.05) if walking else 0.
        values['ms_eye_'+side] = _quat(113.*alert, 0., 0.)
        values['ms_jaw_'+side] = _quat(jaw*.38, sign*jaw, 0.)
        rotations, place = _rest(sign, (OPENING - sign*3.2*sway)*spread)
        for bone, rotation in rotations.items():
            values[bone+side] = rotation
        values['ms_cap_'+side+'_translation'] = place
    if name in ATTACKS:
        values.update(_attack(name, f*clip.duration))
    if name.startswith('wall_'):
        _on_wall(values)
    return values


def _single_clip_attacks(donor: bytes) -> bytes:
    """The Berserker's shots end with their first clip. Its second one loops while the thrown fists fly back, which
    the mushroom has none of. The climb plays the wall's own forward walk."""
    data = bytearray(donor)
    layout = cas.cas_layout(donor)
    controls = {cas_graft._name(donor, at): (at, words) for at, words in layout.tree.tcontrols}
    for name in ('t_attack_shoot_both', 't_attack_shoot_lr', 't_attack_shoot_rl'):
        at, words = controls[name]
        if len(words) != 2:
            raise ValueError(f'{name}: expected its start and loop clips')
        del words[1:]
        struct.pack_into('<I', data, at+4, 1)
    climb = next(i for i, (at, _) in enumerate(layout.tree.tcontrols) if cas_graft._name(donor, at) == 't_climb_upA')
    for group, states in layout.tree.anmgroups:
        for state in states:
            if cas_graft._name(donor, group) == 'main' and cas_graft._name(donor, state.at) == 'climb_up':
                play, = (p for p in cas_graft._data_of(state) if struct.unpack_from('<I', donor, p)[0] == 0)
                struct.pack_into('<I', data, play+16, climb)
    emit = cas._Emit(bytes(data), layout, cas.COMMON_SIZE[cas.CAS_6])
    area = emit.run()
    for at, to in emit.strings:
        struct.pack_into('<i', area, at, to+len(area)-layout.canm.at-at)
    return bytes(area+data[layout.canm.at:])


def berserker(donor: bytes, gait: Gait, scale: float) -> bytes:
    """The Berserker's CAS (its states, timing and variables) playing the mushroom, `scale` times its size."""
    def sample(clip, progress, _successive):
        return {name: tuple(x*scale for x in value) if name.endswith('_translation') else value
                for name, value in berserker_key(gait, clip, progress).items()}
    return bake_channels(_single_clip_attacks(donor), None, sample=sample, stock=False)


def bake_channels(data: bytes, motion_tracks, *, sample=None, stock: bool = True) -> bytes:
    """Keep all stock state commands and channel indices. Append quaternion channels for new bones.
    With stock=False only the baked tracks remain: the donor's skeleton is not the model's.

    A CAS has two offset domains: the outer player's references to the final string pool,
    and the embedded CANM's clip/name/track-relative references. Relocate both on expansion.
    """
    layout = cas.cas_layout(data)
    if layout.version != cas.CAS_6:
        raise ValueError('expected a native EDF6 CAS')
    cm = layout.canm
    prefix = bytearray(data[:cm.at])
    names = list(cm.names) if stock else []
    kept = cm.channels if stock else []
    channels = []
    channel_ids = {}
    rows = []
    for clip in cm.clips:
        tracks = list(clip.tracks) if stock else []
        keys = [sample(clip, i/max(1,clip.frames-1), False) if sample else {} for i in range(clip.frames)]
        for name, values in (motion_tracks or {}).get(clip.name, {}).items():
            if len(values) != len(keys):
                raise ValueError(f'{clip.name}: {name} frame count differs')
            for frame, value in zip(keys, values):
                frame[name] = value
        added = {}
        for key in keys[0]:
            is_translation = key.endswith('_translation')
            name = key.removesuffix('_translation')
            if name not in names:
                names.append(name)
            values = tuple(frame[key] for frame in keys)
            if values.count(values[0]) == len(values):
                values = values[:1]
            if values not in channel_ids:
                channel_ids[values] = len(kept) + len(channels)
                channels.append(values)
            entry = added.setdefault(name, [names.index(name), -1, -1, -1])
            entry[1 if is_translation else 2] = channel_ids[values]
        for i, track in enumerate(tracks):
            entry = added.pop(names[track[0]], None)
            if entry is not None:
                tracks[i] = tuple(old if new == -1 else new for old, new in zip(track, entry))
        tracks.extend(tuple(entry) for entry in added.values())
        rows.append(tracks)

    channel_count = len(kept)+len(channels)
    if channel_count >= 32768:
        raise ValueError('animation exceeds signed CANM channel index')
    stock_key_start = cm.channels_at+48*len(cm.channels)
    # New descriptors push the original key payload forward. Its keys otherwise stay byte-identical.
    key_shift = 48*len(channels)
    descriptors = bytearray()
    for ch in kept:
        entry=bytearray(ch.raw)
        if ch.keys_at is not None:
            struct.pack_into('<i',entry,32,ch.keys_at-ch.at+key_shift)
        descriptors += entry
    key_base = 32+48*channel_count
    payload = bytearray(data[stock_key_start:cm.clips_at] if stock else b'')
    for values in channels:
        is_vector = len(values[0]) == 3
        if len(values) == 1:
            base = (*values[0], 1.) if is_vector else values[0]
            descriptors += struct.pack('<8f4i', *base, 0, 0, 0, 0, 0, 0 if is_vector else 2, 1, 0)
            continue
        payload += bytes(-(key_base + len(payload)) % 16)
        relative = key_base + len(payload) - (32 + len(descriptors))
        if is_vector:
            base = [min(v[j] for v in values) for j in range(3)]
            unit = [(max(v[j] for v in values) - base[j]) / 65535 for j in range(3)]
            descriptors += struct.pack('<8f4i', *base, 1., *unit, 1., relative, 1, len(values), 0)
            for vector in values:
                payload += struct.pack('<3H', *(round((v-b)/u) if u else 0 for v,b,u in zip(vector,base,unit)))
        else:
            descriptors += struct.pack('<8f4i', 0, 0, 0, 0, 0, 0, 0, 0, relative, 3, len(values), 0)
            for q in values:
                payload += struct.pack('<4f', *q)
    payload += bytes(-len(payload) % 4)
    clips_at = key_base+len(payload)
    tracks_at = clips_at+28*len(cm.clips)
    names_at = tracks_at+8*sum(map(len,rows))
    strings_at = names_at+4*len(names)
    blob = bytearray(struct.pack('<4sI6I',b'CANM',cas.CANM_6,len(cm.clips),clips_at,channel_count,32,len(names),names_at))
    blob += descriptors+payload
    pos = tracks_at
    for i,(clip,tracks) in enumerate(zip(cm.clips,rows)):
        at = clips_at+28*i
        name_at = strings_at+(clip.name_at-layout.strings_at)
        blob += struct.pack('<IiffIIi',clip.loop,name_at-at,clip.duration,clip.step,clip.frames,len(tracks),pos-at)
        pos += len(tracks)*8
    for tracks in rows:
        for track in tracks:
            blob += struct.pack('<Hhhh',*track)
    strings = bytearray(data[layout.strings_at:])
    for i,name in enumerate(names):
        if stock and i < len(cm.names):
            offset = cm.name_ats[i]-layout.strings_at
        else:
            offset=len(strings)
            strings+=name.encode('utf-16-le')+b'\0\0'
        blob+=struct.pack('<i',strings_at+offset-(names_at+i*4))
    shift = cm.at+strings_at-layout.strings_at
    for field in layout.string_fields:
        old,=struct.unpack_from('<i',prefix,field)
        struct.pack_into('<i',prefix,field,old+shift)
    result=bytes(prefix+blob+strings)
    checked=cas.cas_layout(result).canm
    if len(checked.clips)!=len(cm.clips) or checked.names!=names:
        raise ValueError('CAS failed native layout round trip')
    return result
