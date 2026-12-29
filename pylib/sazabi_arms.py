"""Generated Sazabi weapons. Hand, shield, emitter and funnel joints are
the actual attachment points used by the vehicle and the hit test."""
from __future__ import annotations

import json
import math
import os
from dataclasses import replace

import obj_model as om

Vec = tuple[float, float, float]
BEAM = 'sz_beam'                       # the blade's palette colour (not in the source's MTL)
BEAM_KD = (1.0, 0.68, 0.09)
DARK, METAL, RED, TRIM, DEEP = '17___Default', '09___Default', '11___Default', '02___Default', '04___Default'
RIFLE_FILE = 'sazabi_rifle.obj'        # in the model folder: the rifle, hand-relative (tools/prep_sazabi_rifle.py)
RIFLE_INFO = 'sazabi_rifle.json'       # ...and its muzzle, hand-relative
RIFLE_GRIP = (-0.26, -0.74, -0.19)          # sz_rifle frame: the grip, in the fist
RIFLE_MUZZLE = (-0.26, 0.47, 7.16)
SHIELD_OUT = 1.92                       # m from the forearm's axis to the shield's back
AXE_HANDLE = 6.54
CANNON_AT = (0.0, 16.72, 4.10)           # the chest's front, under the cockpit hatch (the mega particle cannon)
BLADE_SPAN = 3.65                       # m the beam blade stands out from the handle (an axe's head, seen across the field)


def _add(a: Vec, b: Vec) -> Vec:
    return (a[0] + b[0], a[1] + b[1], a[2] + b[2])


def _sub(a: Vec, b: Vec) -> Vec:
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def _mul(a: Vec, k: float) -> Vec:
    return (a[0] * k, a[1] * k, a[2] * k)


def _norm(a: Vec) -> Vec:
    n = math.sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]) or 1.0
    return (a[0] / n, a[1] / n, a[2] / n)


def _cross(a: Vec, b: Vec) -> Vec:
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def _dot(a: Vec, b: Vec) -> float:
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


class Builder:
    """Flat-shaded faces into one om.Part per material (each face its own vertices: hard edges)."""

    def __init__(self, bone: str) -> None:
        self.bone = bone
        self.parts: dict[str, om.Part] = {}

    def face(self, material: str, pts: list[Vec]) -> None:
        """A convex polygon, counter-clockwise seen from its front (the game's winding, obj_model)."""
        p = self.parts.setdefault(material, om.Part(self.bone, material, [], []))
        n = _norm(_cross(_sub(pts[1], pts[0]), _sub(pts[2], pts[0])))
        base = len(p.verts)
        p.verts += [om.Vertex(q, n, (0.0, 0.0)) for q in pts]
        p.tris += [(base, base + k, base + k + 1) for k in range(1, len(pts) - 1)]

    def prism(self, material: str, outline: list[tuple[float, float]], origin: Vec, u: Vec, w: Vec, n: Vec,
              back: float, front: float, side: str | None = None) -> None:
        """`outline` (counter-clockwise in u, w seen from +n) extruded along n from `back` to `front`."""
        at = lambda a, b, c: _add(origin, _add(_mul(u, a), _add(_mul(w, b), _mul(n, c))))  # noqa: E731
        top = [at(a, b, front) for a, b in outline]
        bottom = [at(a, b, back) for a, b in reversed(outline)]
        self.face(material, top)
        self.face(material, bottom)
        k = len(outline)
        for i in range(k):
            a, b = outline[i], outline[(i + 1) % k]
            self.face(side or material, [at(a[0], a[1], back), at(b[0], b[1], back), at(b[0], b[1], front),
                                         at(a[0], a[1], front)])

    def box(self, material: str, centre: Vec, axes: tuple[Vec, Vec, Vec], half: Vec) -> None:
        u, w, n = axes
        self.prism(material, [(-half[0], -half[1]), (half[0], -half[1]), (half[0], half[1]), (-half[0], half[1])],
                   centre, u, w, n, -half[2], half[2])

    def tube(self, material: str, a: Vec, b: Vec, radius: float, segs: int = 12) -> None:
        d = _norm(_sub(b, a))
        u = _norm(_cross(d, (0.0, 1.0, 0.0) if abs(d[1]) < 0.9 else (1.0, 0.0, 0.0)))
        w = _cross(d, u)
        ring = [(radius * math.cos(2 * math.pi * k / segs), radius * math.sin(2 * math.pi * k / segs)) for k in range(segs)]
        self.prism(material, ring, a, u, w, d, 0.0, math.sqrt(_dot(_sub(b, a), _sub(b, a))))


def rifle_files(folder: str | None) -> tuple[str, str] | None:
    """(RIFLE_FILE, RIFLE_INFO) in the model folder, None when it has neither (the rifle of boxes); one without the
    other is an error (tools/prep_sazabi_rifle.py writes both)."""
    paths = [os.path.join(folder, f) for f in (RIFLE_FILE, RIFLE_INFO)] if folder else []
    have = [os.path.isfile(p) for p in paths]
    if not any(have):
        return None
    if not all(have):
        raise FileNotFoundError(f'{folder}: {RIFLE_FILE} and {RIFLE_INFO} go together (tools/prep_sazabi_rifle.py)')
    return paths[0], paths[1]


def muzzle(folder: str | None) -> Vec:
    """The rifle's muzzle in the bone's frame: its RIFLE_INFO's, else the generated scattergun aperture."""
    files = rifle_files(folder)
    if files is None:
        return RIFLE_MUZZLE
    with open(files[1], encoding='utf-8') as h:
        x, y, z = json.load(h)['muzzle']
    return (float(x), float(y), float(z))


def joints(at: dict[str, Vec], folder: str | None = None) -> dict[str, Vec]:
    """The arms' joints (model space) from the arm joints: the rifle's at the right wrist (its muzzle the model
    folder's rifle's), the shield's on the left forearm's middle, the tomahawk's grip and blade along the shield's
    inner face."""
    s = shield_frame(at)
    centre, u, _w, n = s
    grip = _add(centre, _mul(n, -0.94))
    return {'sz_rifle': at['sz_hand_r'], 'sz_muzzle': _add(at['sz_hand_r'], muzzle(folder)),
            'sz_shield': _add(centre, _mul(n, -SHIELD_OUT)),
            'sz_missile': _add(centre, _add(_mul(u, -4.11), _mul(n, 1.21))),
            'sz_axe': _add(grip, _mul(u, AXE_HANDLE / 2)), 'sz_axe_blade': _add(grip, _mul(u, -AXE_HANDLE / 2)),
            'sz_cannon': CANNON_AT}


def shield_frame(at: dict[str, Vec]) -> tuple[Vec, Vec, Vec, Vec]:
    """(centre, u along the forearm to the hand, w across, n out of the arm) of the shield's back plane."""
    elbow, wrist = at['sz_forearm_l'], at['sz_hand_l']
    u = _norm(_sub(wrist, elbow))
    n = _norm(_sub((1.0, 0.0, 0.0), _mul(u, _dot((1.0, 0.0, 0.0), u))))   # out of the left arm: +x off the forearm
    w = _cross(n, u)
    mid = _mul(_add(elbow, wrist), 0.5)
    return _add(mid, _mul(n, SHIELD_OUT)), u, w, n


def rifle(at: dict[str, Vec], folder: str | None = None) -> list[om.Part]:
    """Short beam scattergun. The optional import is for the legacy OBJ inspection tool only."""
    h = at['sz_hand_r']
    files = rifle_files(folder)
    if files is not None:
        return [replace(p, name='sz_rifle', verts=[replace(v, pos=_add(v.pos, h)) for v in p.verts])
                for p in om.obj_parts(om.read_obj(files[0]), om.Conversion(flip_v=False))]
    b = Builder('sz_rifle')
    x, y, z = (1.,0.,0.), (0.,1.,0.), (0.,0.,1.)
    def pos(dx,dy,dz):
        return _add(h, (dx-0.26,dy,dz))
    def shell(mat, start, end, width, high, level):
        cut = min(width,high)*0.43
        shape = [(-width,-high+cut),(-width+cut,-high),(width-cut,-high),(width,-high+cut),
                 (width,high-cut),(width-cut,high),(-width+cut,high),(-width,high-cut)]
        b.prism(mat,shape,pos(0,level,0),x,y,z,start,end)
    # The palm centre is kFist in sazabi_anim.h. Keep the knuckles and sight clear.
    b.tube(DARK,pos(0,-1.72,-0.19),pos(0,0.03,-0.19),0.27,10)
    b.box(METAL,pos(0,-1.56,-0.19),(x,y,z),(0.36,0.13,0.4))
    shell(DEEP,-2.30,-0.82,0.59,0.43,0.39)
    shell(DARK,-2.45,-2.18,0.62,0.52,0.39)
    shell(DARK,-1.08,3.48,0.73,0.65,0.47)
    shell(METAL,3.44,3.81,0.71,0.56,0.47)
    shell(DARK,3.75,6.13,0.54,0.51,0.47)
    shell(DEEP,5.92,6.76,0.72,0.64,0.47)
    shell(METAL,6.7,6.94,0.68,0.58,0.47)
    shell(DARK,6.91,7.13,0.61,0.52,0.47)
    for sign in (-1,1):
        b.box(RED,pos(sign*0.74,0.57,1.12),(x,y,z),(0.09,0.35,1.61))
        b.box(METAL,pos(sign*0.54,0.75,4.79),(x,y,z),(0.09,0.13,1.04))
        for k in range(4):
            b.box(DARK,pos(sign*0.84,0.56,1.43+k*0.31),(x,y,z),(0.03,0.22,0.078))
        b.box(TRIM,pos(sign*0.84,0.59,0.15),(x,y,z),(0.035,0.055,0.38))
    b.box(DARK,pos(0,-0.53,2.09),(x,y,z),(0.49,0.58,0.66))
    b.box(METAL,pos(0,-1.06,2.09),(x,y,z),(0.54,0.11,0.69))
    b.box(DEEP,pos(0,1.18,0.51),(x,y,z),(0.43,0.23,0.75))
    b.box('14___Default',pos(0,1.18,-0.26),(x,y,z),(0.24,0.08,0.026))
    b.tube('13___Default',pos(0,0.47,7.12),pos(0,0.47,7.16),0.31,16)
    return list(b.parts.values())


def shield(at: dict[str, Vec]) -> list[om.Part]:
    """Tapered 12.4 m shield. Recessed motors and launch tubes share the missile socket."""
    b = Builder('sz_shield')
    centre,u,w,n=shield_frame(at)
    def layer(mat,poly,start,end,side=None):
        b.prism(mat,poly,centre,u,w,n,start,end,side=side)
    def pos(a,d,h):
        return _add(centre,_add(_mul(u,a),_add(_mul(w,d),_mul(n,h))))
    outline=[(-5.6,-1.89),(-4.25,-2.84),(1.45,-2.63),(6.8,0),(1.45,2.63),(-4.25,2.84),(-5.6,1.89)]
    layer(DARK,outline,-0.18,0.22,METAL)
    layer(TRIM,[(a*0.99,d*0.985) for a,d in outline],0.20,0.34)
    layer(RED,[(a*0.967,d*0.943) for a,d in outline],0.31,0.69,DEEP)
    layer(DEEP,[(-2.86,-1),(1.2,-1),(5.9,0),(1.2,1),(-2.86,1)],0.68,0.88,DARK)
    layer(TRIM,[(-1.65,-0.18),(1.0,-0.16),(4.25,0),(1,0.16),(-1.65,0.18)],0.88,0.94)
    for side in (-1,1):
        a,b1=sorted([side*1.18,side*2.22])
        layer(RED,[(-2.55,a),(1.18,a),(1.0,b1),(-2.77,b1)],0.69,0.83,DEEP)
        for i in range(3):
            b.box(DARK,pos(-1.96+i*0.5,side*1.7,0.84),(u,w,n),(0.12,0.39,0.045))
        b.box(METAL,pos(0.4,side*1.9,-0.34),(u,w,n),(2.8,0.1,0.19))
    layer(DARK,[(-5.2,-1.6),(-4.37,-2.25),(-3.13,-2.25),(-3.13,2.25),(-4.37,2.25),(-5.2,1.6)],0.68,0.97)
    for d in (-1.32,0,1.32):
        for mat,r,base,top in ((METAL,0.55,0.97,1.14),(DARK,0.44,1.13,1.17),(DEEP,0.27,1.17,1.21)):
            b.tube(mat,pos(-4.11,d,base),pos(-4.11,d,top),r,12)
    return list(b.parts.values())


def axe(at: dict[str, Vec]) -> tuple[list[om.Part], list[om.Part]]:
    """A solid forked emitter and a swept, narrow heat edge. No glowing slab."""
    centre,u,w,n=shield_frame(at)
    grip=_add(centre,_mul(n,-0.94))
    top=_add(grip,_mul(u,-AXE_HANDLE/2))
    def pos(a,d=0.0):
        return _add(top,_add(_mul(u,a),_mul(w,d)))
    h=Builder('sz_axe')
    h.tube(DARK,pos(0),pos(AXE_HANDLE),0.205,12)
    for lo,hi,r,mat in ((0,2.3,0.32,RED),(2.3,2.53,0.34,METAL),(2.54,4.25,0.25,DEEP),
                         (4.25,4.44,0.31,TRIM),(6.1,6.54,0.29,METAL)):
        h.tube(mat,pos(lo),pos(hi),r,12)
    for i in range(6):
        h.tube(METAL,pos(4.68+i*0.22),pos(4.74+i*0.22),0.235,10)
    h.prism(DEEP,[(-1.35,-0.2),(2.4,-0.34),(3.1,0.73),(1.1,1.66),(-1.1,0.87)],top,u,w,n,-0.31,0.31,DARK)
    for sign in (-1,1):
        h.tube(TRIM,_add(pos(0.74,0.53),_mul(n,sign*0.32)),_add(pos(0.74,0.53),_mul(n,sign*0.4)),0.34,12)
    blade=Builder('sz_axe_blade')
    # a = along the haft, d = toward the edge. The tips taper to zero.
    spine=[(-2.15,1.8),(-1.15,1.04),(0,1.12),(1.1,1.33),(2.25,1.0),(3.1,1.18),(4.65,1.85)]
    inner=[(-2.15,1.8),(-1.15,2.0),(0,2.48),(1.1,2.61),(2.25,2.38),(3.1,2.16),(4.65,1.85)]
    outer=[(-2.15,1.8),(-1.15,2.83),(0,3.43),(1.1,BLADE_SPAN),(2.25,3.45),(3.1,3.06),(4.65,1.85)]
    for i in range(6):
        for builder,mat,lo,hi,thickness in ((h,DARK,spine,inner,0.21),(blade,BEAM,inner,outer,0.065)):
            face=list(dict.fromkeys([lo[i],lo[i+1],hi[i+1],hi[i]]))
            builder.prism(mat,face,top,u,w,n,-thickness,thickness,side=METAL if builder is h else None)
    return list(h.parts.values()),list(blade.parts.values())


def emitters(at: dict[str, Vec]) -> list[om.Part]:
    # The mobile weapons' origins are the actual apertures, so the outgoing
    # beam and the model remain coincident as the six individual bones turn.
    out=[]
    nose=_norm((0.048,0.763,0.645))
    for side in ('l','r'):
        for i in range(1,4):
            name=f'sz_funnel_{side}{i}'
            pod=Builder(name)
            for mat,lo,hi,r in ((DARK,-1.74,-1.45,0.39),(METAL,-1.45,-1.36,0.41),(RED,-1.36,-0.52,0.42),
                                (TRIM,-0.52,-0.43,0.40),(DARK,-0.43,-0.08,0.32),('13___Default',-0.08,0,0.17)):
                pod.tube(mat,_add(at[name],_mul(nose,lo)),_add(at[name],_mul(nose,hi)),r,12)
            out.extend(pod.parts.values())
    chest=Builder('sz_cannon')
    x,y,z=(1.,0.,0.),(0.,1.,0.),(0.,0.,1.)
    def point(dx,dz):
        return _add(CANNON_AT,(dx,0,dz))
    chest.box(DEEP,point(0,-0.67),(x,y,z),(1.42,0.58,0.53))
    chest.box(DARK,point(0,-0.27),(x,y,z),(1.29,0.44,0.19))
    for dx in (-0.91,-0.45,0,0.45,0.91):
        chest.tube(TRIM,point(dx,-0.09),point(dx,-0.025),0.216,10)
        chest.tube('15___Default',point(dx,-0.025),point(dx,0),0.139,10)
    return out+list(chest.parts.values())


def propellant(at: dict[str, Vec]) -> list[om.Part]:
    """Paired segmented drop tanks on short articulated mounts, clear of the calf jets."""
    pieces = []
    for side, sign in (('l',1),('r',-1)):
        name = 'sz_tube_' + side
        b = Builder(name)
        base = at[name]
        axis = _norm((sign*0.27,-0.82,-0.54))
        def along(x: float) -> Vec:
            return _add(base,_mul(axis,x))
        b.tube(DARK,base,along(8.7),0.63,16)
        for lo,hi,radius,mat in ((-0.4,0.8,0.88,METAL),(0.8,1.4,1.04,DEEP),
                                 (1.4,4.8,0.89,DARK),(4.8,5.1,0.95,METAL),
                                 (5.1,7.9,0.88,DARK),(7.9,8.35,0.91,RED),
                                 (8.35,8.66,0.80,METAL),(8.66,8.96,0.68,DARK)):
            b.tube(mat,along(lo),along(hi),radius,16)
        for x in (1.6,1.88,7.6):
            b.tube(TRIM,along(x),along(x+0.075),0.902,16)
        pieces.extend(b.parts.values())
    return pieces


def parts(at: dict[str, Vec], folder: str | None = None) -> list[om.Part]:
    grip, blade = axe(at)
    return rifle(at, folder) + shield(at) + grip + blade + propellant(at) + emitters(at)
