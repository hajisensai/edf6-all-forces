"""Authored mushroom eye/cap channels, layered onto EDF6's own six-foot contact clips."""
from __future__ import annotations

import math
import struct

import cas_legacy as cas


def _smooth(x: float) -> float:
    t = min(1.0, max(0.0, x))
    return t*t*(3-2*t)


def _quat(x, y, z):
    # Rotation written as EDF6 CANM 0x300 quaternion keys with a common hemisphere.
    return cas.euler_to_quat(tuple(map(math.radians, (x, y, z))))


def _sample(clip, progress, successive):
    """The ant's feet retain their source channels. Move only the new upper-body bones."""
    name = clip.name.lower()
    if name in ('ms_sleep', 'ms_wake', 'ms_awake'):
        # The GLB's 1.6 s Dormant to alert clip unfolds its bent eye stalks
        # between 0.63 and 1.21 seconds. Attack recovery goes directly to awake.
        opening = _smooth((1.6 * progress - .63) / .58) if name == 'ms_wake' else float(name == 'ms_awake')
        return {'ms_eye_' + side: _quat(113. * opening, 0., 0.) for side in ('l', 'r')}
    attack = name in ('ms_slam','ms_throw')
    successive = name == 'ms_throw' if attack else successive
    walk = name.startswith(('walk', 'turn', 'run'))
    if not (attack or walk or name in ('stand','ground_out','gisan')):
        return {}
    gait = math.sin(progress * math.tau) if walk else 0.0
    head = (3.5*gait, 0.0, 4.0*gait)
    values = {}
    for side, sign in [('l',-1),('r',1)]:
        local_phase = progress * math.tau + (0 if sign == -1 else 1.05)
        # Ankle timing comes from the native support foot; a slight delayed cap roll keeps
        # the trim from snapping fully shut or flapping in unison on each step.
        opening = (6.0 + 5.5*math.sin(local_phase)) if walk else 0.0
        arm = (0.0, sign*opening*.32, sign*opening)
        cap = (-opening*.28, 0.0, sign*opening*.52)
        if attack:
            if successive:
                phase = progress - (16/74 if sign == 1 else 0)
                load = _smooth(phase/.24)
                sweep = _smooth((phase-.28)/(.42-.28))
                recover = 1-_smooth((phase-.43)/.32)
                arm = ((-48*load + 89*sweep)*recover, sign*(32*load-69*sweep)*recover,
                       sign*(48*load-25*sweep)*recover)
                cap = ((20*load-38*sweep)*recover,sign*37*sweep*recover,sign*20*load*recover)
                head = (5.0*math.sin(progress*math.tau),32.0*math.sin(progress*math.tau),
                        22.0*math.sin(progress*math.tau))
            else:
                spread = _smooth(progress/.28)
                clap = _smooth((progress-.40)/.10)
                recover = 1-_smooth((progress-.56)/.38)
                arm = ((-24*spread+54*clap)*recover,sign*(47*spread-97*clap)*recover,
                       sign*32*spread*recover)
                cap = (18*spread*recover,sign*(31*spread-71*clap)*recover,sign*24*spread*recover)
                head = ((-21*spread+38*clap)*recover,0.,0.)
        if attack:
            values['ms_eye_'+side] = _quat(113.,0.,0.)
        values['ms_arm_'+side] = _quat(*arm)
        values['ms_cap_'+side] = _quat(*cap)
        # Native CANM translations are absolute in the parent frame. The bind
        # separation is 1.8 times (.42, -.03, 0) from arm hinge to cap plate.
        rest = (sign * .756, -.054, 0.)
        if attack and successive:
            shift = (sign * 1.18 * load * recover, (2.25 * load - 4.30 * sweep) * recover,
                     (2.8 * sweep - .8 * load) * recover)
        elif attack:
            shift = (sign * (2.75 * spread - 3.32 * clap) * recover,
                     (.88 * spread - 1.25 * clap) * recover, (-.78 * spread + 3.45 * clap) * recover)
        else:
            shift = (sign * opening * .028, opening * .007, 0.)
        values['ms_cap_'+side+'_translation'] = tuple(a+b for a,b in zip(rest, shift))
    values['ms_head'] = _quat(*head)
    return values


def _pose_player(stock: bytes) -> bytes:
    """A five-state sibling of main. Its single-clip state contract is cloned from
    verified native no-event command-0 PLAY entries. Use the normal CAS graft to
    renumber tcontrols, copy their states, and append their trackless clips.
    The baking pass then fills just those slots with upper-body tracks."""
    from dataclasses import replace
    import cas_graft

    refs = {'add_angry': 'sleep', 'add_faceup': 'wake', 'body_swing': 'awake',
            'face_wash': 'slam', 'lookout': 'throw'}
    source = bytearray(stock)
    layout = cas.cas_layout(stock)
    group, states = next((a, ms) for a, ms in layout.tree.anmgroups
                         if cas_graft._name(stock, a) == 'random_reaction')
    selected = [m for m in states if cas_graft._name(stock,m.at) in refs]
    if len(selected) != len(refs):
        raise ValueError('native ant lacks the single-clip pose-player templates')

    # All CAS strings are pooled after the CANM. Relative struct and clip name offsets
    # have different bases (the clip name is +4, but counts from the clip itself).
    def rename(field, base, value):
        struct.pack_into('<i',source,field,len(source)-base)
        source.extend(value.encode('utf-16-le') + bytes(2))

    rename(group,group,'ms_pose')
    for m in selected:
        state = refs[cas_graft._name(stock,m.at)]
        rename(m.at,m.at,state)
        control, = struct.unpack_from('<I',stock,m.at+32)
        control_at, words = layout.tree.tcontrols[control]
        if len(words) != 1:
            raise ValueError('a mushroom pose must resolve to exactly one native clip')
        rename(control_at,control_at,'ms_t_'+state)
        index, = struct.unpack_from('<I',stock,words[0])
        clip = layout.canm.clips[index]
        rename(clip.at+4,clip.at,'ms_'+state)
        attacking = state in ('slam','throw')
        # A native animation frame value is in ticks, sampled every two ticks.
        duration = 74 if attacking else 96 if state == 'wake' else 30
        struct.pack_into('<I',source,clip.at,int(state in ('sleep', 'awake')))
        struct.pack_into('<ffI',source,clip.at+8,duration,2.,duration//2+1)

    # Re-emit only the selected states so no incidental reaction or unused player
    # state becomes callable on ms_pose. The native graft will copy just their controls.
    layout = cas.cas_layout(bytes(source))
    layout.tree = replace(layout.tree, anmgroups=[(group,selected)])
    emit = cas._Emit(bytes(source),layout,cas.COMMON_SIZE[cas.CAS_6])
    area = emit.run()
    struct.pack_into('<I',area,0x1c,1)
    for new,old in emit.sources.items():
        if emit.kinds[new]=='anmgroup' and old==group:
            struct.pack_into('<I',area,new+4,len(selected))
    shift=len(area)-layout.canm_at
    for field_at,old in emit.strings:
        struct.pack_into('<i',area,field_at,old+shift-field_at)
    donor=bytes(area)+bytes(source[layout.canm_at:])
    return cas_graft.graft(stock,donor,['ms_pose'])


def build(data: bytes, motion_tracks=None) -> bytes:
    return bake_channels(_pose_player(data), motion_tracks, sample=_sample)


def bake_channels(data: bytes, motion_tracks, *, sample=None) -> bytes:
    """Keep all stock state commands and channel indices. Append quaternion channels for new bones.

    A CAS has two offset domains: the outer player's references to the final string pool,
    and the embedded CANM's clip/name/track-relative references. Relocate both on expansion.
    """
    layout = cas.cas_layout(data)
    if layout.version != cas.CAS_6:
        raise ValueError('expected a native EDF6 CAS')
    cm = layout.canm
    prefix = bytearray(data[:cm.at])
    names = list(cm.names)
    channels = []
    channel_ids = {}
    rows = []
    for clip in cm.clips:
        tracks = list(clip.tracks)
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
                channel_ids[values] = len(cm.channels) + len(channels)
                channels.append(values)
            entry = added.setdefault(name, [names.index(name), -1, -1, -1])
            entry[1 if is_translation else 2] = channel_ids[values]
        for i, track in enumerate(tracks):
            entry = added.pop(names[track[0]], None)
            if entry is not None:
                tracks[i] = tuple(old if new == -1 else new for old, new in zip(track, entry))
        tracks.extend(tuple(entry) for entry in added.values())
        rows.append(tracks)

    channel_count = len(cm.channels)+len(channels)
    if channel_count >= 32768:
        raise ValueError('animation exceeds signed CANM channel index')
    stock_key_start = cm.channels_at+48*len(cm.channels)
    # New descriptors push the original key payload forward. Its keys otherwise stay byte-identical.
    key_shift = 48*len(channels)
    descriptors = bytearray()
    for ch in cm.channels:
        entry=bytearray(ch.raw)
        if ch.keys_at is not None:
            struct.pack_into('<i',entry,32,ch.keys_at-ch.at+key_shift)
        descriptors += entry
    key_base = 32+48*channel_count
    payload = bytearray(data[stock_key_start:cm.clips_at])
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
        if i < len(cm.names):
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
