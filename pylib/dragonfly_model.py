"""Primer dragonfly with a textured chitin shell, compound eyes and independently beating wings.

    python pylib/dragonfly_model.py [OUT.MRAB]        build it (default build/EDF6VC_DRAGONFLY.MRAB)

Axes as every model here: +x right, +y up, +z the nose. The skeleton (all bound level, so the plugin's hinges are
plain axes, src/primer_pose.h): mdl (root, the V506 locators' parent) -> globalSRT -> body (the bone the V506 body
drives) -> head, wing_fl / wing_fr / wing_bl / wing_br (hinged about z at their roots: flap), abd1 -> abd2 -> abd3
-> abd4 (hinged about x: the abdomen curls), and the skinned object's own bone `dragonfly` under mdl.
"""
from __future__ import annotations

import math
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
import insect_skin as skin
from procmesh import Part, ellipsoid, grid, tube  # noqa: E402

COPPER, METAL, GLOW, BLACK, GOLD = skin.BELLY, skin.CLAW, skin.EYE, skin.RIM, skin.SHELL
BONES = [
    ('mdl', -1, (0.0, 0.0, 0.0)),
    ('dragonfly', 0, (0.0, 0.0, 0.0)),     # the skinned object's bone
    ('globalSRT', 0, (0.0, 0.0, 0.0)),
    ('body', 2, (0.0, 0.0, 0.0)),
    ('head', 3, (0.0, 0.2, 3.9)),
    ('wing_fl', 3, (-0.55, 0.85, 2.7)),
    ('wing_fr', 3, (0.55, 0.85, 2.7)),
    ('wing_bl', 3, (-0.55, 0.8, 1.55)),
    ('wing_br', 3, (0.55, 0.8, 1.55)),
    ('abd1', 3, (0.0, 0.1, 0.6)),
    ('abd2', 9, (0.0, 0.1, -1.4)),
    ('abd3', 10, (0.0, 0.1, -3.4)),
    ('abd4', 11, (0.0, 0.1, -5.2)),
    ('grip_l', 3, (-.5, -.5, 2.9)),
    ('grip_r', 3, (.5, -.5, 2.9)),
]
BONE = {n: i for i, (n, _, _) in enumerate(BONES)}
SIZE = 1.98   # 29 m wingspan


def wing(membrane: Part, spar: Part, root, side: float, length: float, chord: float, sweep: float, bone: str) -> None:
    """Cambered wing with a nodus, radial veins and a weighted leading edge."""
    sk = [(BONE[bone], 1.0)]
    hind = bone.startswith('wing_b')

    def at(u, v, offset=0.):
        # A broad hind fan clears the forewing at the wrist. Both taper to a rounded tip.
        width = chord * math.sqrt(1 - u**4) * (.22 + .78 * math.sin(math.pi*u**(.62 if hind else 1.))**.66)
        lead = root[2] + (.06 if hind else .36)*math.sin(math.pi*u) - sweep*u*u
        camber = .13*math.sin(math.pi*v)*width + .15*u*u
        return (root[0]+side*length*u, root[1]+camber+offset, lead-width*v)

    for face in (-1, 1):
        rows = []
        for i in range(32):
            u = i/32
            row = [membrane.add(at(u, j/8, face*.018*(1-u)), sk, (u, j/8)) for j in range(9)]
            rows.append(row if side == face else row[::-1])
        grid(membrane, rows, False)
        tip = membrane.add(at(1., .5), sk, (1., .5))
        for a,b in zip(rows[-1], rows[-1][1:]):
            membrane.tris.append((a, tip, b))

    def vein(points, radius):
        tube(spar, [at(u, v, .018) for u,v in points], [radius*(1-.53*u) for u,v in points],
             [sk]*len(points), segs=5)

    for v, radius in [(0., .074), (.36, .036), (1., .03)]:
        vein([(i/32,v) for i in range(33)], radius)
    for i in range(4, 29, 3):
        vein([((i+2*v)/32, v) for v in (.36,.5,.75,1.)], .022)
    vein([(i/32,.085) for i in range(24,29)], .107)


def abdomen_skin(z: float):
    """A ring at z along the abdomen: blended between the segment bones round each joint (smooth bending)."""
    joints = [(BONE['abd1'], 0.6), (BONE['abd2'], -1.4), (BONE['abd3'], -3.4), (BONE['abd4'], -5.2)]
    blend = 0.45
    for i in range(len(joints) - 1):
        b0, _ = joints[i]
        b1, z1 = joints[i + 1]
        if z > z1 + blend:
            return [(b0, 1.0)]
        if z > z1 - blend:
            t = (z1 + blend - z) / (2 * blend)
            return [(b0, 1.0 - t), (b1, t)]
    return [(joints[-1][0], 1.0)]


def parts() -> list[Part]:
    gold, copper, glow, black, metal = Part(GOLD), Part(COPPER), Part(GLOW), Part(BLACK), Part(METAL)
    body, head = [(BONE['body'], 1.0)], [(BONE['head'], 1.0)]
    ellipsoid(gold, (0.0, 0.2, 2.15), (1.05, 1.0, 1.55), body)                       # thorax
    ellipsoid(gold, (0.0, 0.15, 4.05), (0.75, 0.7, 0.65), head, rings=10, segs=14)   # head
    for side in (-1, 1):                                                              # compound eyes
        ellipsoid(glow, (side * 0.62, 0.3, 4.3), (0.62, 0.66, 0.6), head, rings=10, segs=14)
    for side in (-1,1):
        tube(metal, [(side*.41,-.24,4.35),(side*.47,-.48,4.77),(side*.12,-.4,5.0)],
             [.24,.17,.02], [head]*3, segs=9)
        tube(black, [(side*.29,.63,4.22),(side*.37,.85,4.58),(side*.45,.92,4.92)],
             [.055,.036,.006], [head]*3, segs=5)
    zs = list(np.linspace(0.8, -6.9, 22))                                             # abdomen, segmented
    radii = [0.62 * (1 - 0.55 * (k / 21)) * (1.0 if k % 3 else 1.12) for k in range(22)]
    tube(copper, [(0.0, 0.1 + 0.02 * k, z) for k, z in enumerate(zs)], radii, [abdomen_skin(z) for z in zs], segs=12, squash=0.9)
    tube(gold, [(0.0, 0.55, -6.6), (0.0, 0.2, -7.6)], [0.18, 0.02], [abdomen_skin(-6.6)] * 2, segs=6)   # tip
    # Tapered collars share the abdomen weights, including across bend zones.
    for k in range(3, 22, 3):
        rings = [k-.56, k-.36, k, k+.12]
        line = [(0., .1+.02*t, .8-7.7*t/21) for t in rings]
        tube(black, line, [radii[k]*r for r in (.94,1.025,1.045,.92)],
             [abdomen_skin(z) for _,_,z in line], segs=16, squash=.91, cap=False)
    for side in (-1, 1):
        # Armoured eye sockets and swept thoracic sutures.
        ellipsoid(black, (side*.61,.31,4.09), (.65,.69,.59), head)
        tube(gold, [(side*.14,.75,4.48),(side*.54,.96,4.28),(side*1.04,.75,4.)],
             [.095,.125,.045], [head]*3, segs=8)
        for z in (1.67,2.38):
            tube(black, [(side*.05,1.13,z+.23),(side*.59,1.,z),(side*.99,.47,z-.22),
                         (side*.94,-.14,z-.35)], [.11,.155,.135,.06], [body]*4, segs=8)
        tube(gold, [(side*.15,.52,-6.57),(side*.41,.53,-7.12),(side*.23,.33,-7.67)],
             [.14,.105,.012], [abdomen_skin(-6.6)]*3, segs=8)
    fore, hind = Part(skin.FORE), Part(skin.HIND)
    for side, name in ((-1, 'wing_fl'), (1, 'wing_fr')):                              # fore wings: longer
        wing(fore, black, BONES[BONE[name]][2], side, 6.8, 1.15, 0.7, name)
    for side, name in ((-1, 'wing_bl'), (1, 'wing_br')):                              # hind wings: broader
        wing(hind, black, BONES[BONE[name]][2], side, 6.2, 1.45, 0.4, name)
    for side in (-1, 1):                                                              # legs, folded under
        claw = [(BONE['grip_l' if side<0 else 'grip_r'],1.)]
        tube(black,[(side*.5,-.5,2.9),(side*1.44,-.93,3.35),(side*1.57,-2.0,3.58),
                    (side*.88,-2.68,4.04),(side*.38,-2.61,4.31)],
             [.19,.18,.13,.075,.01],[claw]*5,segs=9)
        for z in (2.2, 1.5):
            tube(black, [(side * 0.5, -0.5, z), (side * 1.3, -0.6, z + 0.2), (side * 1.1, -1.4, z - 0.3)],
                 [0.11, 0.09, 0.05], [body] * 3, segs=6)
    return [gold, copper, glow, black, metal, fore, hind]


def build(game) -> bytes:  # noqa: ANN001 - rootcpk.Game
    return skin.build(game, 'dragonfly', BONES, parts(), SIZE)


def main(argv: list[str]) -> int:
    import rootcpk
    out = argv[0] if argv else os.path.join(HERE, '..', 'build', 'EDF6VC_DRAGONFLY.MRAB')
    arc = build(rootcpk.default())
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    with open(out, 'wb') as h:
        h.write(arc)
    print(f'wrote {out}: {len(arc)} bytes')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
