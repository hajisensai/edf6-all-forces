"""Transfer equipment animation only. Preserve the EDF6 state graph and all existing tracks."""
import struct

import numpy as np
import cas_legacy as cas


def sample(values, frames, quaternion=False):
    """Retain endpoints when a shared clip changed length. Quaternions take the short arc."""
    if len(values) == 1:
        return values
    x = np.linspace(0, len(values) - 1, frames)
    i = x.astype(int)
    a, b = values[i], values[np.minimum(i + 1, len(values) - 1)]
    if quaternion:
        b = np.where((a*b).sum(axis=1, keepdims=True) < 0, -b, b)
    out = a + (b-a)*(x-i)[:, None]
    if quaternion:
        out /= np.linalg.norm(out, axis=1, keepdims=True)
    return out


def encode(values, quat):
    if not np.isfinite(values).all():
        raise ValueError('invalid equipment keys')
    count = len(values)
    if count == 1:
        return struct.pack('<8f4i', *values[0], *([0.] if not quat else []), 0, 0, 0, 0,
                           0, 2 if quat else 0, 1, 0), b''
    if quat:
        return struct.pack('<8f4i', *([0.]*8), 0, 3, count, 0), values.astype('<f4').tobytes()
    base = values.min(axis=0)
    step = (values.max(axis=0)-base)/65535
    q = np.rint((values-base)/np.where(step == 0, 1., step)).clip(0, 65535)
    return struct.pack('<8f4i', *base, 1, *step, 1, 0, 1, count, 0), q.astype('<u2').tobytes()


def graft(stock, legacy, source, target, added):
    from scipy.spatial.transform import Rotation
    layout = cas.cas_layout(stock)
    dst = layout.canm
    src = cas.cas_layout(legacy).canm
    if dst.version != cas.CANM_6 or src.version != cas.CANM_OLD:
        raise ValueError('expected EDF4.1 -> EDF6')
    clips = {c.name: c for c in src.clips}
    names = list(dst.names)
    old = {source.name_of(b.name): np.array(b.local).reshape(4, 4) for b in source.bones}
    new = {target.name_of(b.name): np.array(b.local).reshape(4, 4) for b in target.bones}
    # Child-local row transforms need the change of parent coordinates only for absolute tracks.
    aliases = {n.removeprefix('e41_'): n for n in added}
    corrections = {n: np.linalg.solve(old[src_name], new[n]) for src_name, n in aliases.items()}
    channels = []
    lookup = {}
    rows = []
    stats = {}
    for clip in dst.clips:
        tracks = list(clip.tracks)
        rows.append(tracks)
        donor = clips.get(clip.name)
        if not donor:
            continue
        for bone, *indices in donor.tracks:
            name = aliases.get(src.names[bone])
            if name not in corrections:
                continue
            if name not in names:
                names.append(name)
            index = names.index(name)
            if any(row[0] == index for row in tracks):
                raise ValueError(f'duplicate track {clip.name} {name}')
            row = [index]
            for role, ch in enumerate(indices):
                if ch < 0:
                    row.append(-1)
                    continue
                c = src.channels[ch]
                values = np.asarray(cas._decode_euler(c, legacy))
                correction = corrections[name]
                additive = '_add' in clip.name.lower() or clip.name in (
                    'flightUnit_open', 'flightUnit_close', 'emergency_open', 'emergency_close')
                if role == 1:
                    rot = Rotation.from_quat([cas.euler_to_quat(v) for v in values])
                    if not additive:
                        rot = Rotation.from_matrix(correction[:3, :3].T.copy()) * rot
                    values = rot.as_quat()
                elif role == 0 and not additive:
                    values = values @ correction[:3, :3] + correction[3, :3]
                encoded = encode(sample(values, max(1, clip.frames), role == 1), role == 1)
                if encoded not in lookup:
                    lookup[encoded] = len(dst.channels) + len(channels)
                    channels.append(encoded)
                row.append(lookup[encoded])
            tracks.append(tuple(row))
            stats[name] = stats.get(name, 0) + 1
    if not stats or len(dst.channels) + len(channels) > 32768:
        raise ValueError('missing equipment tracks or CANM channel overflow')
    # Move stock key blocks together and relocate their channel-relative offsets.
    start = dst.channels_at + len(dst.channels)*48
    out = bytearray(stock[:start])
    delta = 48*len(channels)
    for ch in dst.channels:
        if ch.keys_at is not None:
            struct.pack_into('<i', out, ch.at+32, ch.keys_at+delta-ch.at)
    out.extend(bytes(delta))
    out.extend(stock[start:dst.clips_at])
    for i, (header, data) in enumerate(channels):
        pos = start + 48*i
        out[pos:pos+48] = header
        if data:
            out.extend(bytes(-len(out) % (16 if header[36] == 3 else 2)))
            struct.pack_into('<i', out, pos+32, len(out)-pos)
            out.extend(data)
    out.extend(bytes(-len(out) % 4))
    table = len(out)
    out.extend(bytes(28*len(rows)))
    for i, tracks in enumerate(rows):
        at = table + i*28
        out[at:at+28] = stock[dst.clips[i].at:dst.clips[i].at+28]
        struct.pack_into('<Ii', out, at+20, len(tracks), len(out)-at)
        for row in tracks:
            out.extend(struct.pack('<Hhhh', *row))
    nt = len(out)
    out.extend(bytes(4*len(names)))
    shift = len(out)-layout.strings_at
    out.extend(stock[layout.strings_at:])
    for field in layout.string_fields:
        struct.pack_into('<i', out, field, struct.unpack_from('<i', stock, field)[0]+shift)
    for i, clip in enumerate(dst.clips):
        at = table+i*28
        struct.pack_into('<i', out, at+4, clip.name_at+shift-at)
    for i, name in enumerate(names):
        at = nt+4*i
        if i < len(dst.names):
            pos = dst.name_ats[i]+shift
        else:
            pos = len(out)
            out.extend(name.encode('utf-16le') + bytes(2))
        struct.pack_into('<i', out, at, pos-at)
    struct.pack_into('<II', out, dst.at+12, table-dst.at, len(dst.channels)+len(channels))
    struct.pack_into('<II', out, dst.at+24, len(names), nt-dst.at)
    result = bytes(out)
    check = cas.cas_layout(result).canm
    if check.names != names or [c.tracks for c in check.clips] != rows:
        raise ValueError('equipment CAS round trip failed')
    return result, stats
