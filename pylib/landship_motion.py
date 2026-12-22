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


DECK_X = ((-2.880, -2.147, -1.397, -.662, .638, 1.371, 2.121, 2.856),
          (-7.600, -6.865, -6.115, -5.382, -4.082, -3.347, -2.597, -1.864),
          (1.874, 2.606, 3.357, 4.092, 5.392, 6.124, 6.874, 7.610))
BOW_Z = (168.025, 169.040, 170.170, 171.185, 172.452, 173.468, 174.595, 175.611,
         176.773, 177.789, 178.912, 179.927, 181.239, 182.254, 183.382, 184.398)
STERN_Z = (-154.342, -153.326, -152.203, -151.188, -149.876, -148.861, -147.733, -146.718)
DECK_Z = BOW_Z + STERN_Z * 2
DECK_Y = (29.431, 29.428, 29.424, 29.422, 29.414, 29.411, 29.406, 29.404,
          29.396, 29.394, 29.387, 29.385, 29.382, 29.380, 29.369, 29.367) + (
          29.112, 29.109, 29.103, 29.101, 29.098, 29.095, 29.085, 29.082) * 2
# The three service panels replace three square covers each.
OMITTED = {13: {1, 2, 3}, 21: {4, 5, 6}, 29: {1, 2, 3}}
DECK_PORTS = [(row, x, DECK_Y[row], z) for row, z in enumerate(DECK_Z)
              for j, x in enumerate(DECK_X[0 if row < 16 else 1 + (row-16)//8]) if j not in OMITTED.get(row, ())]


def lid_shells(points, triangles):
    """Weld only UV3 seams. Hinges, hinges' feet and service covers stay on the deck."""
    from scipy.sparse import coo_matrix
    from scipy.sparse.csgraph import connected_components
    _, idx = np.unique(np.rint(points[triangles.ravel()] * 10000).astype('i'), axis=0, return_inverse=True)
    idx = idx.reshape(-1, 3)
    _, labels = connected_components(coo_matrix((np.ones(idx.size), (idx.ravel(), idx[:, (1, 2, 0)].ravel()))),
                                     directed=False)
    owner = labels[idx[:, 0]]
    sizes = np.bincount(owner)
    found = {}
    for i in np.flatnonzero(sizes == 198):
        ids = np.unique(triangles[owner == i])
        corners = points[ids]
        if not np.allclose(np.ptp(corners, axis=0), (.716, .076, .716), atol=.003):
            continue
        centre = (corners.min(0) + corners.max(0)) * .5
        port, = [k for k, (_, x, y, z) in enumerate(DECK_PORTS) if abs(centre[0]-x)<.003
                 and abs(centre[2]-z)<.003 and abs(centre[1]-y)<.004]
        if port in found:
            raise ValueError('Two deck covers at a single port')
        found[port] = ids
    if len(found) != len(DECK_PORTS) or len(found) != 247:
        raise ValueError(f'UV3 deck covers: {len(found)} of 247')
    return found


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

    def bind(self, md, body, layout):
        self.model = md
        self.body = body
        self.layout = layout
        self.origin = np.array(mdb.bind_world(md)[mdb.bone_named(md, body)][12:15])
        self.pivots = {name: point + self.shift for name, (point, _) in self.hatches.items()}
        for i, name in enumerate(self.suspension.names):
            if name.startswith('BN_SubCat_') and 'Suspension' not in name:
                self.pivots[name] = self.suspension.keys[0, i, [2, 1, 0]] / 100. + self.shift
        self.pivots.update({name: np.array((0., 0., z)) for name, z in MAIN_TRACKS.items()})

        def joint(name, pivot):
            bone = md.bones[mdb.insert_bone(md, name, body)]
            bone.local[12:15] = list(pivot - self.origin)
            bone.inv_bind = mdb.inverse_affine(mdb.bind_world(md)[bone.index])
            bone.kind, bone.bounded = 3, 1
            return bone
        for name, pivot in self.pivots.items():
            joint(name, pivot)
        import landship_airlift
        landship_airlift.bind(md, body, layout)
        # Each of the 247 separate square covers follows its actual hinge
        # line. Shared row animation needs 32 bones, independent of firing.
        for row, z in enumerate(DECK_Z):
            pivot = np.asarray((0., DECK_Y[row], z + (.358 if row % 2 == 0 else -.358))) + self.shift
            bone = joint(f'ls_row_{row}', pivot)
            bone.centre, bone.half = [0., 0., 0., 1.], [8.2, .8, .8, 1.]
        if len(md.bones) > 256:
            raise ValueError('Ship exceeds native skin palette')
        # Every insertion renumbers the bones behind it, so no index is read before the last one.
        self.indices = {name: mdb.bone_named(md, name) for name in self.pivots}
        self.rows = [mdb.bone_named(md, f'ls_row_{row}') for row in range(len(DECK_Z))]
        self.boxes = {}

    def _bound(self, name, local):
        """Grow the bone's culling box by the vertices it carries. Several materials share a track."""
        lo, hi = self.boxes.get(name, (np.full(3, np.inf), np.full(3, -np.inf)))
        lo, hi = self.boxes[name] = np.minimum(lo, local.min(0)), np.maximum(hi, local.max(0))
        bone = self.model.bones[self.indices[name]]
        bone.centre, bone.half = [*((lo + hi) / 2), 1.], [*((hi - lo) / 2), 1.]

    def skin(self, part, uv, default, ids, belt=False):
        """`ids`: the GLB vertex behind each vertex of the part."""
        if uv == '3':
            lids = lid_shells(np.asarray(part.positions())-self.shift, np.asarray(part.tris))
            for port, own in lids.items():
                for idx in own:
                    default[idx] = ((self.rows[DECK_PORTS[port][0]], 1.),)
            return default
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
                if belt and not mask.any():
                    continue  # the other side's belts are their own material
            selected = np.unique(triangles[mask])
            if not len(selected) or np.any(assigned[selected] != -1):
                raise ValueError(f'{name}: empty or overlapping movable section')
            assigned[selected] = self.indices[name]
            self._bound(name, points[selected] - pivot)
        if (uv == '4' or belt) and np.any(assigned < 0):
            raise ValueError('Unbound track geometry')
        skins = [((int(idx), 1.0),) if idx >= 0 else rest for idx, rest in zip(assigned, default)]
        if uv == '2':
            import landship_airlift
            return landship_airlift.skin_thrusters(part, ids, skins, self.model, self.layout)
        return skins

    def bake(self, data):
        motion = steer(data)
        for clip in cas_legacy.cas_layout(data).canm.clips:
            walk = clip.name.startswith(('walk_', 'turn_'))
            if not walk and clip.name not in ('move_start', 'move_end', 'destroy', 'stand'):
                continue
            tracks = motion.setdefault(clip.name, {})
            phase = np.linspace(0., 1., clip.frames)
            # Only the launch sequencer owns doors. No locomotion clip
            # opens a bay, including turning, braking and standing.
            for name in self.hatches:
                tracks[name] = [(0., 0., 0., 1.)] * clip.frames
            if clip.name == 'stand':
                continue
            seconds = clip.duration / 60.
            if walk:
                source = self.travel['Gongza_rush1_lp' if clip.name == 'walk_f' else 'Gongza_rush2_lp']
                samples = _repeat(phase, seconds, source)
            elif clip.name == 'destroy':
                source = self.travel['Destroy']
                samples = phase
            else:
                source = self.travel['Gongza_start']
                samples = phase if clip.name == 'move_start' else 1. - phase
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


def steer(data):
    """Root motion a tracked vehicle can make.

    The stock fortress walks: its turning clips move along a straight line 15 degrees off the bow while the hull is
    still turning towards it, and its side steps move square to the hull. Under tracks both are a slide. The hull
    keeps the clip's own heading and speed and always moves along its own axis. A side step becomes the same turn."""
    pose = cas_pose.CasPose(data)
    clips = {clip.name: clip for clip in pose.clips}

    def root(clip):
        track = next(t for t in clip.tracks if t.name == 'globalSRT')
        frames = cas_pose.clip_info(pose, clip)[2]
        turn = np.array([cas_pose.rotation(pose, track.rotation, f) for f in range(frames)])
        return turn, np.array([pose.translation(track.translation, f)[:3] for f in range(frames)])
    result = {}
    for side in 'lr':
        turn, moved = root(clips[f'walk_f_turn_{side}'])
        ahead = Rotation.from_quat(turn).apply((0., 0., 1.))
        heading = np.unwrap(np.arctan2(ahead[:, 0], ahead[:, 2]))
        pace = np.linalg.norm(np.diff(moved, axis=0), axis=1)
        middle = (heading[1:] + heading[:-1]) / 2
        path = np.zeros_like(moved)
        path[1:, 0], path[1:, 2] = np.cumsum(pace * np.sin(middle)), np.cumsum(pace * np.cos(middle))
        if abs(heading[-1]) < .2 or np.sign(heading[-1]) != np.sign(moved[-1, 0]):
            raise ValueError('The stock turn no longer steers towards its own heading')
        for name in (f'walk_f_turn_{side}', f'walk_{side}'):
            frames = cas_pose.clip_info(pose, clips[name])[2]
            at = np.linspace(0, len(turn) - 1, frames)
            result[name] = {
                'globalSRT': _rows(Slerp(np.arange(len(turn)), Rotation.from_quat(turn))(at).as_quat()),
                'globalSRT_translation': _rows(np.column_stack([np.interp(at, np.arange(len(path)), c) for c in path.T]))}
    return result


def slip(data, name):
    """Largest angle (degrees) between the hull's axis and its actual motion over a clip."""
    pose = cas_pose.CasPose(data)
    clip = next(c for c in pose.clips if c.name == name)
    track = next(t for t in clip.tracks if t.name == 'globalSRT')
    frames = cas_pose.clip_info(pose, clip)[2]
    turn = Rotation.from_quat([cas_pose.rotation(pose, track.rotation, f) for f in range(frames)])
    step = np.diff([pose.translation(track.translation, f)[:3] for f in range(frames)], axis=0)
    pace = np.linalg.norm(step, axis=1)
    ahead = Slerp(np.arange(frames), turn)(np.arange(frames - 1) + .5).apply((0., 0., 1.))
    moving = pace > 1e-4
    if not moving.any():
        return 0.
    along = np.abs((step * ahead).sum(1)[moving] / pace[moving])
    return float(np.degrees(np.arccos(np.clip(along, -1., 1.))).max())


def validate(data, md):
    """Verify packed keyframes and the two hinge directions against the named skin bones."""
    pose = cas_pose.CasPose(data)
    clips = {clip.name: clip for clip in pose.clips}
    names = {md.name_of(b.name) for b in md.bones if b.kind == 3 and md.name_of(b.name).startswith('BN_')}
    for name in MAIN_TRACKS:
        bone = md.bones[mdb.bone_named(md, name)]
        if bone.kind != 3 or bone.half[2] < 20.:
            raise ValueError(f'{name}: missing track bounds')
    for name in ('walk_f', 'walk_b', 'walk_l', 'walk_r', 'walk_f_turn_l', 'walk_f_turn_r'):
        if name in {c.name for c in pose.clips} and slip(data, name) > .5:
            raise ValueError(f'{name}: the hull slides {slip(data, name):.1f} degrees off its tracks')
    lids = {name for name in names if 'hatch' in name.lower()}
    if len(lids) != 28 or len(names - lids) != 8:
        raise ValueError('Incomplete moving deck or suspension')
    for clip in ('move_start', 'move_end', 'walk_f', 'destroy'):
        tracks = {track.name: track for track in clips[clip].tracks}
        if not names <= tracks.keys() or len(tracks) != len(clips[clip].tracks):
            raise ValueError(f'{clip}: missing or duplicate ship animation track')
        for name in lids:
            index = tracks[name].rotation
            if index < 0 or any(abs(cas_pose.rotation(pose, index, t)[2]) > .001
                                for t in (0, 10, 99999)):
                raise ValueError(f'{clip}: locomotion controls {name}')
        if clip == 'walk_f':
            for name in names - lids:
                channel = tracks[name].translation
                heights = [pose.translation(channel, frame)[1] for frame in range(cas_pose.clip_info(pose, clips[clip])[2])]
                if not .14 < max(heights) - min(heights) < .16:
                    raise ValueError(f'{name}: suspension stroke mismatch')
