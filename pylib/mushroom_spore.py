"""The giant mushroom's spores: the gun battery the Berserker fires, and their effect archive."""
from __future__ import annotations

import math
import struct

import dsgo
import mdb


ARCHIVE = 'OBJECT/EDF6VC_MUSHROOM_SPORE.EFARC'
FLIGHT, HIT, CHARGE, RELEASE = ('fire_ball_bullet.esb', 'fire_ball_bullet_explosion.esb', 'fire_ball_charge.esb',
                                'rocket_punch.esb')
CHARGE_TICKS = 16.
SPEED, LIFE = 1.05, 210.                # m a tick, ticks
GRAVITY = .014                          # m a tick a tick
RESTITUTION = .5                        # of the speed kept by a bounce off the ground or a wall
SIZE, CONTACT = 1., 4.                  # the drawn spore, and its contact sphere in sizes
BLAST_RADIUS = 3.
DAMAGE = (14., 17.)                     # at game_object_level 0 and 1


def _node(**values) -> dsgo.Node:
    return dsgo.Node(list(values.values()), dict(enumerate(values)))


def _color(*rgba) -> dsgo.Node:
    return dsgo.Node([float(x) for x in rgba])


def battery() -> dict[str, dsgo.Node]:
    """gun_battery_settings' charge, fire and bullet. The damage expression is the unclamped
    lerp of make_edf41_objects.level_affine; mushroom_enemy._renumber fills in the node of game_object_level."""
    damage = dsgo.Blob(struct.pack('<IdIdIIIII', 1, DAMAGE[0], 1, DAMAGE[1], 3, 0, 4, 0x80000006, 0), 4)
    # Reflection type 1 is the scenery one. EDF.dll 0x239e34 reads this extension and 0x23ff20 scales the reflected
    # velocity. There is no bounce count: the life ends the hops.
    flight = _node(esb=FLIGHT, scale=.98, color=_color(.72, .65, .4, .84),
                   ext=_node(reflection=_node(type=1., restitution=RESTITUTION), always_area_damage=1.))
    hit = _node(esb=HIT, once_effect=1., scale=1., color=_color(.62, .84, .055, .65))
    effect = _node(efarc='app:/' + ARCHIVE, bullet=flight, hit=hit, no_building_damage=1., is_explosion_blow=0.)
    return {
        'charge': _node(time=CHARGE_TICKS, effect=_node(esb=CHARGE, scale=3., color=_color(.82, .75, .4))),
        # One spore for every 発射 key (mushroom_enemy).
        'fire': _node(count=1., interval=1., scattered=1., accuracy=.05,
                      se=_node(key='e665中型蟻酸発射', is_one_shot=1.),
                      effect=_node(esb=RELEASE, scale=3., color=_color(1., 1., 1.), is_every_time=1.)),
        'bullet': _node(factory='EfsBullet', color=_color(1., 1., 1., 1.), size=SIZE, speed=SPEED, alive_time=LIFE,
                        damage=damage, explosion_radius=BLAST_RADIUS, hit_size_adjust=CONTACT,
                        gravity_factor=GRAVITY * 3600 / 14.7, is_ignore_friend=1., is_penetration=0.,
                        hit_se='e665中型蟻酸着弾', custom_parameter=effect),
    }


def _sprite(side: int, frames: int) -> bytes:
    """Four vertically stacked flame frames for FrameBall01.ssb, one for the secondary glow."""
    import numpy as np
    import texfile
    import texfile_accel

    # Every member builds this on its own machine and the room compares hashes: math's functions, not numpy's, whose
    # kernels differ in the last bits from CPU to CPU.
    def each(function, *arrays):
        return np.fromiter(map(function, *(a.ravel().tolist() for a in arrays)), float).reshape(side, side)

    y, x = np.mgrid[:side, :side]
    x, y = ((v + .5) * (2. / side) - 1. for v in (x, y))
    angle = each(math.atan2, y, x)
    radius = np.sqrt(x*x + y*y)
    pixels = np.empty((frames, side, side, 4), dtype=np.uint8)
    for index, frame in enumerate(pixels):
        phase = index * (math.tau / frames)
        # The native emitter stacks several additive sprites, even for a
        # single shot. Keep their centres unlit and the loose trail faint.
        edge = .53 + .014 * each(math.sin, 7 * angle + phase) + .008 * each(math.sin, 13 * angle - phase)
        rim = np.clip((radius - .265) / .045, 0., 1.)
        glow = np.clip((1. - radius) / (1. - edge), 0., 1.)
        glow = glow * glow
        frame[..., 0] = 222 * rim
        frame[..., 1] = (128 + 57 * glow) * rim
        frame[..., 2] = 9 * rim
        frame[..., 3] = (204 if frames > 1 else 12) * glow
    image = texfile.Image(side, side * frames, bytearray(pixels.tobytes()))
    return texfile_accel.dxt5_dds(image)


def extra_files(game) -> dict[str, bytes]:
    """E604's paired flight and impact emitters on private sprites, with the Berserker's puff for the release."""
    archive = mdb.rab_read(game.read('OBJECT', 'E604_RADON.EFARC'))
    files = {entry.name.lower(): entry for entry in archive.files}
    if b'FRAMEBALL01.SSB' not in files[FLIGHT].data or b'FRAMEBALL_PTN01.DDS' not in files['frameball01.ssb'].data:
        raise ValueError('unexpected E604 fireball effect dependencies')
    files['frameball_ptn01.dds'].stored = mdb.cmpl_compress(_sprite(256, 4))
    files['frame_02.dds'].stored = mdb.cmpl_compress(_sprite(512, 1))
    archive.files = [entry for entry in archive.files
                     if not entry.name.lower().endswith('.esb') or entry.name.lower() in (FLIGHT, HIT, CHARGE)]
    berserker = mdb.rab_read(game.read('OBJECT', 'E602_BERSERKER.EFARC'))
    if berserker.folders != archive.folders or 'smoke.dds' in files:
        raise ValueError('unexpected E602 / E604 effect archives')
    for name in ('smoke.dds', RELEASE):
        mdb.insert_member(archive, next(f for f in berserker.files if f.name.lower() == name))
    return {ARCHIVE: mdb.rab_write(archive)}
