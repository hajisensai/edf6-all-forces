"""Read-only post-step checks for the native Primer motion snapshots."""
from __future__ import annotations

from dataclasses import dataclass
import math
import struct


def vector(raw, n=3):
    v = tuple(map(float, raw.split(',')))
    if len(v) != n or not all(map(math.isfinite, v)):
        raise ValueError('invalid motion vector')
    return v


def dot(a, b):
    return sum(x*y for x, y in zip(a, b))


def cross(a, b):
    return (a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0])


def difference(a, b):
    return tuple(x-y for x, y in zip(a, b))


def rotate(q, local):
    # 0xDF6A50 rotates the local angular velocity into world space.
    w = q[3]
    d = dot(q[:3], local)
    return tuple(2 * (d*x + (w*w-.5)*y + w*z) for x, y, z in zip(q, local, cross(q, local)))


def inverse(raw):
    # hkHalf stores the high 16 bits of a float32, not an IEEE half.
    inv = tuple(struct.unpack('<f', struct.pack('<HH', 0, int(word, 16)))[0] for word in raw.split(','))
    if len(inv) != 4 or not all(math.isfinite(n) and n >= 0 for n in inv):
        raise ValueError('invalid inverse inertia or inverse mass')
    return inv


@dataclass(frozen=True)
class Motion:
    id: int
    root: int
    motion: int
    flags: int
    dt: float
    com: tuple
    q: tuple
    inv: tuple
    v: tuple
    w: tuple
    step_v: tuple
    step_w: tuple

    @classmethod
    def read(cls, row):
        dt, q = float(row['dt']), vector(row['q'], 4)
        if not 0 < dt <= 1. or abs(dot(q, q)-1.) > .005:
            raise ValueError('invalid step or motion quaternion')
        # The original unversioned PRIMERKIN copied +34, +38, +3C
        # verbatim. 0xEC4F80..9A stores Z, X, Y in those slots.
        step = vector(row['step_v'])
        if row.get('step_order') is None:
            step = step[1], step[2], step[0]
        elif row['step_order'] != 'xyz':
            raise ValueError('unsupported integrated velocity layout')
        return cls(int(row['id'], 16), int(row['root'], 16), int(row['motion']), int(row['flags'], 16),
                   dt, vector(row['com']), q, inverse(row['inverse']), vector(row['v']), vector(row['w']),
                   step, vector(row['step_w']))

    def point_velocity(self, point):
        offset = cross(rotate(self.q, self.w), difference(point, self.com))
        return tuple(a+b for a, b in zip(self.v, offset))


def point_measurements(row, body, peer):
    """Signed speeds on the recorded normal, at the post-step pose.

    The event is earlier than the two snapshots. This is not a native
    time-of-impact impulse and it must not be fed back into the game.
    """
    if body.id != int(row['body'], 16) or (peer and peer.id != int(row['peer'], 16)):
        raise ValueError('contact and motion IDs do not match')
    if peer is None and not int(row['flags'], 16) & 1:
        return None
    point, normal = vector(row['event10']), vector(row['event20'])
    if abs(dot(normal, normal)-1) > .005:
        raise ValueError('non-unit event normal')
    v = body.point_velocity(point)
    target = peer.point_velocity(point) if peer else (0., 0., 0.)
    return dict(point_speed_normal=dot(difference(v, target), normal),
                com_speed_normal=dot(difference(body.v, target), normal),
                step_com_speed_normal=dot(difference(body.step_v, target), normal),
                end_speed=math.hypot(*body.v), step_speed=math.hypot(*body.step_v),
                end_spin=math.hypot(*body.w), step_spin=math.hypot(*body.step_w),
                peer_point_speed=math.hypot(*target))


def totals(states):
    """Kinematic estimates from the eight independent dynamic bodies.

    With lengths in m, time in s and masses in kg the returned units
    are kg m/s, kg m²/s and joules. The half-word inverses are those
    used in the solver; the original authored SHKT values can differ.
    There is no thermal, joint potential or cached solver energy here.
    """
    if len(states) != 8 or len({s.id for s in states}) != 8 or len({s.motion for s in states}) != 8:
        raise ValueError('incomplete or shared motion set')
    if any(s.root != s.id or s.flags & 7 != 2 or min(s.inv) <= 0 or s.dt != states[0].dt for s in states):
        raise ValueError('different step, invalid inertia or non-dynamic part')
    mass = sum(1/s.inv[3] for s in states)
    center = tuple(sum(s.com[i]/s.inv[3] for s in states)/mass for i in range(3))
    p, angular = [0.]*3, [0.]*3
    linear_ke = angular_ke = 0.
    for s in states:
        linear = tuple(v/s.inv[3] for v in s.v)
        spin = tuple(w/inv for w, inv in zip(s.w, s.inv))
        orbital = cross(difference(s.com, center), linear)
        world = rotate(s.q, spin)
        for i in range(3):
            p[i] += linear[i]
            angular[i] += orbital[i] + world[i]
        linear_ke += dot(s.v, linear)*.5
        angular_ke += dot(s.w, spin)*.5
    center_energy = .5*dot(p, p)/mass
    return dict(mass=mass, center=center, momentum=p, angular_momentum_about_com=angular,
                center_energy=center_energy, relative_linear_energy=linear_ke-center_energy,
                linear_energy=linear_ke, spin_energy=angular_ke, kinetic_energy=linear_ke+angular_ke)
