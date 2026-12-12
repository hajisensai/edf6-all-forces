"""Retarget the supplied GR036 ActorX clips onto the EDF6 fortress's existing state machine."""
from dataclasses import dataclass
from pathlib import Path
import struct

import numpy as np
from scipy.spatial.transform import Rotation, Slerp

import cas_legacy
import cas_pose
import mdb
import mushroom_animation

# Model-space centres of the four connected left/right track assemblies.
# The centre of each pivot is on the bottom tread run, below the axles.
MAIN_TRACKS = {'ls_axle_1': -159.616, 'ls_axle_2': -85.016, 'ls_axle_3': 28.624, 'ls_axle_4': 101.214}


@dataclass
class Clip:
    names: list[str]
    keys: np.ndarray
    rate: float

    def sample(self, name, phase):
        data = self.keys[:, self.names.index(name)]
        timeline = np.linspace(0., 1., len(data))
        location = np.column_stack([np.interp(phase, timeline, column) for column in data[:, :3].T])
        rotation = Slerp(timeline, Rotation.from_quat(data[:, 3:7]))(phase)
        return location / 100., rotation


def read_psa(path: Path) -> Clip:
    raw = path.read_bytes()
    chunks = {}
    pos = 0
    while pos < len(raw):
        tag, _, size, count = struct.unpack_from('<20siii', raw, pos)
        pos += 32
        end = pos + size * count
        if size < 0 or count < 0 or end > len(raw):
            raise ValueError(f'{path}: truncated ActorX chunk')
        chunks[tag.rstrip(b'\0')] = (size, count, raw[pos:end])
        pos = end
    width, bones, names = chunks[b'BONENAMES']
    stride, frames, info = chunks[b'ANIMINFO']
    key_width, count, data = chunks[b'ANIMKEYS']
    if (width, stride, frames, key_width) != (120, 168, 1, 32):
        raise ValueError(f'{path}: unexpected ActorX layout')
    n, _, _, _, _, _, rate, _, first, length = struct.unpack_from('<4i3f3i', info, 128)
    if n != bones or first or count != length * n or length < 2 or not 0 < rate < 240:
        raise ValueError(f'{path}: invalid ActorX animation bounds')
    names = [names[i:i + 64].split(b'\0')[0].decode('ascii') for i in range(0, len(names), width)]
    keys = np.frombuffer(data, '<f4').reshape(length, bones, 8)
    if len(set(names)) != bones or names[0] != 'BN_Body' or not np.isfinite(keys).all():
        raise ValueError(f'{path}: invalid skeleton or pose channels')
    return Clip(names, keys, rate)


def _rows(values):
    return [tuple(map(float, v)) for v in values]


def _repeat(phase, seconds, source):
    cycles = max(1, round(seconds * source.rate / len(source.keys)))
    return phase * cycles % 1.


class Rig:
    def __init__(self, folder, shift):
        self.folder = folder
        root = Path(folder) / 'anims/Live/Content'
        vehicle = root / 'Vehicles/Ground/GR036_ldbs1/Animation'
        boss = root / 'Animation/A_Boss/GR036_ldbs1'
        self.shift = shift
        self.suspension = read_psa(vehicle / 'A_GR036_ldb1.psa')
        self.travel = {key: read_psa(boss / f'A_GR0036_ldbs1_{key}.psa') for key in
                       ('Gongza_start', 'Gongza_rush1_lp', 'Gongza_rush2_lp', 'Destroy')}
        self.hatches = {}
        for group, count in (('uav', 12), ('swdct', 16)):
            clips = {state: read_psa(vehicle / f'A_GR036_ldbs_{group}_hatch_{state}.psa')
                     for state in ('OPEN', 'Close', 'Idle')}
            if any(clip.names != clips['OPEN'].names or len(clip.names) != count + 1 for clip in clips.values()):
                raise ValueError(f'{group}: hatch skeleton changed between takes')
            for i, name in enumerate(clips['OPEN'].names[1:], 1):
                # The local X axis follows the ship. Local Y is height and Z is beam.
                hinge = clips['OPEN'].keys[0, i, [2, 1, 0]] / 100.
                self.hatches[name] = (hinge, clips)

    def bind(self, md, body):
        self.model = md
        self.body = body
        self.origin = np.array(mdb.bind_world(md)[mdb.bone_named(md, body)][12:15])
        self.pivots = {name: point + self.shift for name, (point, _) in self.hatches.items()}
        for i, name in enumerate(self.suspension.names):
            if name.startswith('BN_SubCat_') and 'Suspension' not in name:
                self.pivots[name] = self.suspension.keys[0, i, [2, 1, 0]] / 100. + self.shift
        self.pivots.update({name: np.array((0., 0., z)) for name, z in MAIN_TRACKS.items()})
        for name, pivot in self.pivots.items():
            bone = md.bones[mdb.insert_bone(md, name, body)]
            bone.local[12:15] = list(pivot - self.origin)
            bone.inv_bind = mdb.inverse_affine(mdb.bind_world(md)[bone.index])
            bone.kind, bone.bounded = 3, 1
        import landship_airlift
        landship_airlift.bind(md, body, self.shift)
        self.indices = {name: mdb.bone_named(md, name) for name in self.pivots}

    def skin(self, part, uv, default):
        if uv not in ('2', '4', '5'):
            return default
        points = np.asarray(part.positions())
        triangles = np.asarray(part.tris)
        corners = points[triangles] - self.shift
        centres = corners.mean(axis=1)
        assigned = np.full(len(points), -1)
        for name, pivot in self.pivots.items():
            hatch = name in self.hatches
            if hatch != (uv == '2') or (name in MAIN_TRACKS) != (uv == '4'):
                continue
            x, _, z = pivot - self.shift
            if hatch:
                # The fixed cell walls and the moving lid share the same UV sheet.
                mask = ((np.abs(centres[:, 2] - z) < 1.49) & (np.abs(centres[:, 0] - x) < 6.6)
                        & (corners[:, :, 1].min(1) >= 34.6) & (corners[:, :, 1].max(1) <= 35.2))
            elif name in MAIN_TRACKS:
                mask = np.abs(centres[:, 2] - z) < 27.
            else:
                mask = (np.sign(centres[:, 0]) == np.sign(x)) & (np.abs(centres[:, 2] - z) < 13.78)
            selected = np.unique(triangles[mask])
            if not len(selected) or np.any(assigned[selected] != -1):
                raise ValueError(f'{name}: empty or overlapping movable section')
            index = self.indices[name]
            assigned[selected] = index
            local = points[selected] - pivot
            b = self.model.bones[index]
            b.centre = [*((local.min(0) + local.max(0)) / 2), 1.]
            b.half = [*(np.ptp(local, axis=0) / 2), 1.]
        if uv == '4' and np.any(assigned < 0):
            raise ValueError('Unbound main track geometry')
        skins = [((int(idx), 1.0),) if idx >= 0 else rest for idx, rest in zip(assigned, default)]
        if uv == '2':
            import landship_airlift
            return landship_airlift.skin_thrusters(part, skins, self.model, self.folder, self.shift)
        return skins

    def _lids(self, tracks, phase, state):
        for name, (pivot, clips) in self.hatches.items():
            if state == 'cycle':
                # An open-to-open loop: close, hold, then play the actual opening take.
                close = np.clip((phase - .20) / .28, 0, 1)
                opening = np.clip((phase - .62) / .32, 0, 1)
                q = clips['Close'].sample(name, close)[1].as_quat()
                holding = phase < .20
                q[holding] = clips['Idle'].sample(name, phase[holding] / .20)[1].as_quat()
                later = phase >= .55
                q[later] = clips['OPEN'].sample(name, opening[later])[1].as_quat()
            else:
                q = clips[state].sample(name, phase)[1].as_quat()
            # Both banks have a different rest orientation. Recover the opening
            # angle about the long hinge, relative to each leaf's closed pose.
            rest = Rotation.from_quat(clips['OPEN'].keys[0, clips['OPEN'].names.index(name), 3:7])
            angle = (Rotation.from_quat(q) * rest.inv()).magnitude() * np.sign(pivot[0])
            tracks[name] = _rows(Rotation.from_euler('z', angle[:, None]).as_quat())

    def bake(self, data):
        motion = {}
        for clip in cas_legacy.cas_layout(data).canm.clips:
            walk = clip.name.startswith(('walk_', 'turn_'))
            if not walk and clip.name not in ('move_start', 'move_end', 'destroy', 'stand'):
                continue
            tracks = motion[clip.name] = {}
            phase = np.linspace(0., 1., clip.frames)
            if clip.name == 'stand':
                # The supplied Idle clip holds the lid fully open. Stand between
                # movement cycles at the closed endpoint, ready to open again.
                self._lids(tracks, np.zeros_like(phase), 'OPEN')
                continue
            seconds = clip.duration / 60.
            if walk:
                source = self.travel['Gongza_rush1_lp' if clip.name == 'walk_f' else 'Gongza_rush2_lp']
                samples = _repeat(phase, seconds, source)
                self._lids(tracks, phase, 'cycle')
            elif clip.name == 'destroy':
                source = self.travel['Destroy']
                samples = phase
                self._lids(tracks, np.minimum(phase * 3., 1.), 'Close')
            else:
                source = self.travel['Gongza_start']
                samples = phase if clip.name == 'move_start' else 1. - phase
                self._lids(tracks, phase, 'OPEN' if clip.name == 'move_start' else 'Close')
            location, rotation = source.sample('BN_Body', samples)
            # Boss sequences use a world-space, Z-up root. Rotate about the
            # source origin while keeping the EDF skeleton's high body pivot.
            origin = self.origin - self.shift
            xyzw = rotation.as_quat()[:, [1, 2, 0, 3]]
            if clip.name != 'destroy':
                # Terrain sets the rigid hull's slope. Bound the secondary motion
                # at the tread ends instead of replaying a full airborne bank.
                angles = Rotation.from_quat(xyzw).as_rotvec()
                excursion = 177. * np.abs(angles[:, 0]) + 35. * np.abs(angles[:, 2]) + np.abs(location[:, 2])
                gain = .16 / max(.16, float(excursion.max()))
                angles[:, [0, 2]] *= gain
                location[:, 2] *= gain
                xyzw = Rotation.from_rotvec(angles).as_quat()
            placed = Rotation.from_quat(xyzw).apply(origin) + self.shift + location[:, [1, 2, 0]]
            tracks[self.body] = _rows(xyzw)
            tracks[self.body + '_translation'] = _rows(placed)
            for name in sorted(self.pivots.keys() - self.hatches.keys() - MAIN_TRACKS.keys()):
                suspension = name.replace('SubCat_', 'SubCat_Suspension_')
                src = source if clip.name == 'destroy' else self.suspension
                curve = phase if clip.name == 'destroy' else _repeat(phase, seconds, src)
                pos, _ = src.sample(suspension, curve)
                delta = (pos - src.keys[0, src.names.index(suspension), :3] / 100.)[:, [2, 1, 0]]
                if clip.name != 'destroy':
                    # The source alternates 1.5 m lifts on level ground.
                    delta[:, 1] *= .1
                tracks[name + '_translation'] = _rows(self.pivots[name] - self.origin + delta)
        return mushroom_animation.bake_channels(data, motion)


def validate(data, md):
    """Verify packed keyframes and the two hinge directions against the named skin bones."""
    pose = cas_pose.CasPose(data)
    clips = {clip.name: clip for clip in pose.clips}
    names = {md.name_of(b.name) for b in md.bones if b.kind == 3 and md.name_of(b.name).startswith('BN_')}
    for name in MAIN_TRACKS:
        bone = md.bones[mdb.bone_named(md, name)]
        if bone.kind != 3 or bone.half[2] < 20.:
            raise ValueError(f'{name}: missing track bounds')
    lids = {name for name in names if 'hatch' in name.lower()}
    if len(lids) != 28 or len(names - lids) != 8:
        raise ValueError('Incomplete moving deck or suspension')
    for clip in ('move_start', 'move_end', 'walk_f', 'destroy'):
        tracks = {track.name: track for track in clips[clip].tracks}
        if not names <= tracks.keys() or len(tracks) != len(clips[clip].tracks):
            raise ValueError(f'{clip}: missing or duplicate ship animation track')
        for name in lids:
            index = tracks[name].rotation
            side = 1 if '_R_' in name else -1
            if index < 0:
                raise ValueError(f'{clip}: no motion for {name}')
            if clip in ('move_start', 'move_end'):
                opened, closed = (99999, 0) if clip == 'move_start' else (0, 99999)
                tip = np.asarray((side, 0, 0)) @ cas_pose.quat_rows(cas_pose.rotation(pose, index, opened))
                if tip[1] < .98 or abs(cas_pose.rotation(pose, index, closed)[2]) > .02:
                    raise ValueError(f'{clip}: wrong hinge direction for {name}')
        if clip == 'walk_f':
            for name in names - lids:
                channel = tracks[name].translation
                heights = [pose.translation(channel, frame)[1] for frame in range(cas_pose.clip_info(pose, clips[clip])[2])]
                if not .14 < max(heights) - min(heights) < .16:
                    raise ValueError(f'{name}: suspension stroke mismatch')
