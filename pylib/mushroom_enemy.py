"""Build the district's enemy from the player's native, climbing GiantAnt."""
from __future__ import annotations

import struct

import dsgo
import mab_legacy
import rootcpk


def _attack_events(block: bytes) -> bytes:
    # The donor chooses and plays attack / capture through its normal AI. The
    # upper-body player releases spores. Disconnect only the corresponding MAB
    # gameplay keys from GiantAnt's registered handlers, retaining its locators,
    # sounds, hit/death reactions and the native timing of all other events.
    layout = mab_legacy.mab_layout(block)
    if layout.flag != mab_legacy.RELATIVE:
        raise ValueError('expected an EDF6 GiantAnt MAB')
    tracks, = struct.unpack_from('<I', block, 0x18)
    count, = struct.unpack_from('<H', block, 0x0e)
    changes = {}
    for i in range(count):
        track = tracks + i * mab_legacy.TRACK
        keys, _, name, size = struct.unpack_from('<4i', block, track)
        clip = mab_legacy._text_at(block, track + name)
        if clip != 'gisan' and not clip.startswith('capture'):
            continue
        for j in range(size):
            key = track + keys + j * mab_legacy.KEY
            offset, = struct.unpack_from('<i', block, key)
            event = mab_legacy._text_at(block, key + offset)
            if event == '発射' or event.startswith('捕食'):
                changes[key] = 'ms_pose_event'
    events = mab_legacy.mab_events(block)
    if not any(name == '発射' for name, _ in events['gisan']):
        raise ValueError('the native acid release event has changed')
    return mab_legacy.mab_set_strings(block, changes)


def build(root: str) -> dict[str, bytes]:
    import mushroom_hitbox

    game = rootcpk.Game(root)
    doc = dsgo.parse(game.read('OBJECT', 'GIANTANT01.SGO'))
    if doc.root.get('xgs_scene_object_class') != 'GiantAnt':
        raise ValueError('GIANTANT01.SGO no longer selects GiantAnt')
    doc.root.set('xgs_scene_object_class', 'AF_MushroomEnemy')
    animation = doc.root.get('animation_model')
    model = animation.items[0]
    model.items[:2] = ['app:/Object/EDF6VC_MUSHROOM.MRAB', 'mushroom.mdb']
    for lod in model.items[2].items:
        lod.items[0] = 'mushroom.mdb'
    animation.items[1] = 'app:/Object/EDF6VC_MUSHROOM.CAS'
    mab = animation.items[2]
    mab.data = _attack_events(mab.data)
    files = mushroom_hitbox.configure(doc.root, game)
    files['OBJECT/AF_MUSHROOM_ENEMY.SGO'] = dsgo.compact(doc)
    return files
