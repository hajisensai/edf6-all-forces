"""Developer-only: the support calls' four jets in real aircraft (docs/feature-support-jet-models.md §9; the user,
2026-12-11: 「召唤的飞机换成现实的那种飞机，不要用无畏舰的那几个」, then 「来个歼-20、歼-16之类的？苏联的或者说俄罗斯的也来一个」)
out of four Sketchfab models (SOURCES; their licences: SOURCE.txt) into the model folder the installer builds them from
(pylib/real_jet_model.py):

    <models>/real_jets/<model>.obj / .mtl     one aircraft in game space and metres (+Y up, +Z the nose, +X its left),
                                              standing on its lowest point, centred on x and z; one OBJ object (its
                                              hull), one material per source material kept (<model>_m<k>) and its glass
                                              (<model>_glass)
    <models>/real_jets/<material>_df.png      its colour (the source's base colour texture, or its flat colour; the
                                              glass a flat dark tint of the source's)
    <models>/real_jets/<material>_nm.png      its normal map in the game's (DirectX) green (the source's, flipped where
                                              it is OpenGL's: Source.green; flat without one)
    <models>/real_jets/<material>_rml.png     R roughness, G metal, B 0 (the source's metallic-roughness map or factors)
    <models>/real_jets/real_jets.json         every model's bones, materials, size, triangles and source
    <models>/real_jets/SOURCE.txt             where they came from

    python tools/prep_real_jets.py <downloads folder> [<models folder>]

The downloads folder holds one folder per model (SOURCES' folder), each with the model's Sketchfab download as
model_gltf.zip, the download API's gltf flavour (scene.gltf, its buffers and images: the textures at their full
resolution; the glb flavour caps them at 1024 x 1024, which made the models look blurred). It is read as data only:
glb_from_zip repacks the zip's members, by the names scene.gltf gives, into one glTF binary that pylib/gltf.py reads;
nothing is extracted and nothing in it runs. Textures are held to MAX_SIDE on their longer side.

Flying, not parked: the landing gear is left out. The A-10 (bohmerang's series) has it twice, down ("landingOn") and
stowed with its doors shut ("landingOff"): the stowed one is kept, by node (Source.keep). mgg8's J-20 and MiG-31 have it
down only, in the same meshes as the rest: every connected piece wholly inside a gear box (Source.gear, source space:
wheels, legs, open doors) is left out, the wells stay open under the belly. andertan's J-16 has none. HUD glass and
navigation lights are left out (Source.keep / drop), and the A-10's cockpit interior (its own nodes); the others' is in
the same meshes as the hull and stays (seen from the seat, the first-person cockpit replaces it: cockpit_shell).
Canopies are drawn opaque (the game's hull material is), a dark tint of the source's glass colour, one-sided facing out:
from the seat they are back faces, not drawn. Where a source closes its canopy into a solid (the J-20's lens, the
MiG-31's painted canopy frame and windscreen, the J-16's glass tube) its floor is left out (canopy_floor, Source.canopy):
seen from nowhere outside (under the opaque canopy, over the cockpit), it stood where the pilot's cockpit is and cut the
room the first-person cockpit is laid out in (cockpits.clearance) off at the canopy's sill. A skirt hangs from each
canopy's side rims into the fuselage (skirt): the slit the sources leave between canopy and fuselage shut.
Every source's materials are glTF doubleSided (drawn from both sides); the game culls back faces. Where a source models a
thin part as one sheet (the J-16's fins, its strakes' sides, the MiG-31's fins' inner faces) the game would draw it
from one side only (a fin seen from its back: a stick, its edge): every triangle seen from its back from anywhere
outside (pylib/outside_views.py seen_sides, 26 views round the model) is given a back face (back_faces: its corners
again, normals turned round, the winding reversed), as doubleSided draws it; nothing seen from outside shows a back
face then (held: BACK_SEEN_MOST). Each source's own frame and units are turned into game space
by a rotation and a uniform scale (Source.nose, Source.scale: windings kept); each is held to the real aircraft's span
and length (Source.span, Source.length).
"""
from __future__ import annotations

import io
import json
import os
import re
import struct
import sys
import tempfile
from dataclasses import dataclass, field

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import outside_views  # noqa: E402

GLTF_ZIP = 'model_gltf.zip'
MAX_SIDE = 2048       # px: a texture's longer side at most (the sources' 4096 maps halved: 1.2 cm a texel on the A-10)

DEV_MODELS = r'D:\APP\edf6-models'
OUT_SUBDIR = 'real_jets'
MANIFEST = 'real_jets.json'
SLACK = 0.3           # m: a model's span and length against the real aircraft's
GLASS_SHADE = 0.18    # the opaque glass: the source's glass colour x this, + GLASS_FLOOR
GLASS_FLOOR = 0.02
GLASS_ROUGH, GLASS_METAL = 40, 90
FLAT = 16             # px: a flat map's side
PALETTE_BELOW = 16    # px: a map this thin is a palette strip (_png)
PALETTE = 4

Box = tuple[tuple[float, float, float], tuple[float, float, float]]


@dataclass(frozen=True)
class Source:
    folder: str       # under the downloads folder
    uid: str
    title: str
    url: str          # its Sketchfab page
    real: str         # the aircraft
    span: float       # m: the real aircraft's span and length (Wikipedia's specifications), what the model must match
    length: float
    triangles: int    # the source's, all of it
    nose: str         # the source axis its nose points along ('x': +x, game = (-z, y, x); 'z': +z, game = (x, y, z))
    scale: float      # m per source unit
    green: str = 'up'                       # its normal maps' green (texfile_accel.directx_normals)
    keep: str = ''                          # regex on a mesh's node name: kept (else dropped); '' every node
    glass: frozenset[int] = frozenset()     # source materials drawn as the opaque glass
    drop: frozenset[int] = frozenset()      # source materials left out (lights, a HUD's glow)
    gear: tuple[Box, ...] = field(default=())   # source-space boxes: a piece wholly inside one is left out
    mirror_gear: bool = True                # each gear box stands for its twin at -x too
    canopy: Box = ((0.0, 0.0, 0.0), (0.0, 0.0, 0.0))   # game-space box round its canopy (canopy_floor, skirt)


SOURCES = {
    # bohmerang's series: nodes '<prefix>-airframe_0', '-canopy_1', '-cockpit_2', '-hud_3', '-instrGlass_4',
    # '-landingOff_5', '-landingOn_6', '-landingOnLight_7'; decimetres, +x the nose.
    'a10': Source('sketchfab_a10', 'f297968397534b59bd41fe989497ffcb', 'A-10 Thunderbolt II - Free',
                  'https://sketchfab.com/3d-models/a-10-thunderbolt-ii-free-f297968397534b59bd41fe989497ffcb',
                  'Fairchild Republic A-10 Thunderbolt II', 17.53, 16.26, 47944, 'x', 0.1, green='down',
                  keep=r'-(airframe|canopy|instrGlass|landingOff)_\d+$', glass=frozenset({1}), drop=frozenset({2, 3}),
                  canopy=((-0.6, 1.8, 3.3), (0.6, 3.0, 6.7))),        # the bubble: open under, no floor
    # mgg8's: metres, +z the nose, the gear down. Materials: 0-2 the paint (top / side / bottom), 3 / 5 the details,
    # 4 the canopy, 6-8 the engines' paint, 9 / 10 the navigation lights.
    'j20': Source('sketchfab_j20_mgg8', '28275101534249d98fecfdfdce221921', 'Chengdu J-20 — 62103',
                  'https://sketchfab.com/3d-models/chengdu-j-20-62103-28275101534249d98fecfdfdce221921',
                  'Chengdu J-20', 13.0, 21.2, 88769, 'z', 1.0,
                  glass=frozenset({4}), drop=frozenset({9, 10}),
                  gear=(((-0.35, 0.0, 3.7), (0.45, 1.6, 6.3)),       # the nose gear, its doors
                        ((1.0, 0.0, -3.3), (2.0, 1.95, -1.1))),      # a main gear, its doors
                  canopy=((-0.55, 1.8, 4.7), (0.55, 2.7, 7.75))),    # a lens closed under (its floor y 1.84-2.34)
    # Materials: 0 / 4 the details, 1-3 the paint, 5 / 6 the navigation lights, 7 the canopy.
    'mig31': Source('sketchfab_mig31_mgg8', '8a12484bc1e745ffb59f7326b7e70c1d', 'Mikoyan-Gurevich MiG-31BM — RF-92379',
                    'https://sketchfab.com/3d-models/mikoyan-gurevich-mig-31bm-rf-92379-8a12484bc1e745ffb59f7326b7e70c1d',
                    'Mikoyan MiG-31BM', 13.46, 22.69, 113029, 'z', 1.0,
                    glass=frozenset({7}), drop=frozenset({5, 6}),
                    gear=(((-0.35, 0.0, 2.7), (0.35, 1.65, 4.15)),        # the nose gear, its doors
                          ((1.45, 0.0, -4.45), (2.2, 1.75, -2.2)),        # a main gear (two wheels in tandem)
                          ((1.0, 0.5, -1.1), (1.65, 1.55, 0.25))),        # its doors
                    # the canopy frame's solid (painted) closed at the sill (y 2.22-2.49) and the windscreen's underside
                    canopy=((-0.55, 2.15, 1.8), (0.55, 3.05, 6.1))),
    # andertan's: +x the nose, 29.86 units long (the J-16's 21.9 m), no gear. Materials: 0 the paint, 1 / 4 black,
    # 2 the tails' markings, 3 the canopy, 5 the HUD's glow.
    'j16': Source('sketchfab_j16_andertan', '2b950f910677457fbb52b6096f81e70b', 'Shenyang J16 "Hidden Dragon"',
                  'https://sketchfab.com/3d-models/shenyang-j16-hidden-dragon-2b950f910677457fbb52b6096f81e70b',
                  'Shenyang J-16', 14.7, 21.9, 14392, 'x', 21.9 / 29.86,
                  glass=frozenset({3}), drop=frozenset({5}),
                  canopy=((-0.45, 1.2, 4.2), (0.45, 2.95, 7.7))),     # a glass tube: its lower half the floor
}


class PrepError(Exception):
    pass


def _req(ok: bool, msg: str) -> None:
    if not ok:
        raise PrepError(msg)


def mesh_nodes(g: dict) -> list[str]:
    """The name of each mesh node's parent-or-self node in pylib/gltf.py read's walk order (its Scene.mesh numbers)."""
    out: list[str] = []

    def walk(i: int, parent: str) -> None:
        n = g['nodes'][i]
        name = n.get('name', str(i))
        if 'mesh' in n:
            out.append(name if not re.fullmatch(r'Object_\d+', name) else parent)
        for c in n.get('children', []):
            walk(c, name)
    for r in g['scenes'][g.get('scene', 0)]['nodes']:
        walk(r, '')
    return out


def read_first_uvs(glb: str):  # noqa: ANN201 - gltf.Scene
    """pylib/gltf.py read of `glb` with every map on the second UVs left out (mgg8's normal and metal-rough maps lie on
    them; pylib/gltf.py reads TEXCOORD_0 only): the material then has its factors, its normals flat."""
    import gltf
    g, binary = gltf._container(glb)
    dropped = 0
    for m in g.get('materials', []):
        pbr = m.get('pbrMetallicRoughness', {})
        for holder, key in ((m, 'normalTexture'), (m, 'occlusionTexture'), (pbr, 'metallicRoughnessTexture')):
            if holder.get(key, {}).get('texCoord', 0) != 0:
                del holder[key]
                dropped += 1
    if not dropped:
        return gltf.read(glb)
    _req(binary is not None, f'{glb}: not a .glb')
    js = json.dumps(g).encode('utf-8')
    js += b' ' * (-len(js) % 4)
    bn = binary + b'\0' * (-len(binary) % 4)
    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, 'model.glb')
        with open(path, 'wb') as h:
            h.write(struct.pack('<III', 0x46546C67, 2, 28 + len(js) + len(bn)) + struct.pack('<II', len(js), 0x4E4F534A)
                    + js + struct.pack('<II', len(bn), 0x004E4942) + bn)
        return gltf.read(path)


def build(src: Source, glb: str) -> dict:
    """{'positions' (n, 3) game space, 'normals', 'uvs', 'tris' (m, 3), 'material' (m,) source material per triangle,
    'materials' (the source's), 'size', 'gear' (triangles left out as gear)}."""
    import numpy as np
    import gltf
    import prep_glb_model
    s = read_first_uvs(glb)
    g, _bin = gltf._container(glb)
    _req(len(s.triangles) == src.triangles and s.uvs is not None and s.normals is not None,
         f'{glb}: {len(s.triangles)} triangles: not the {src.title} this was made for ({src.triangles})')
    keep = ~np.isin(s.material, list(src.drop))
    if src.keep:
        names = mesh_nodes(g)
        _req(s.mesh is not None and len(names) == int(s.mesh.max()) + 1, f'{glb}: mesh nodes {names}')
        keep &= np.array([bool(re.search(src.keep, names[k])) for k in s.mesh])
    gear = 0
    if src.gear:
        boxes = [(np.array(a), np.array(b)) for a, b in src.gear]
        if src.mirror_gear:
            boxes += [(np.array([-b[0], a[1], a[2]]), np.array([-a[0], b[1], b[2]])) for a, b in boxes]
        sel = np.flatnonzero(keep)
        piece = prep_glb_model.pieces(s.triangles[sel], s.positions)
        for k in range(int(piece.max()) + 1):
            tri = sel[piece == k]
            Q = s.positions[np.unique(s.triangles[tri])]
            lo, hi = Q.min(0), Q.max(0)
            if any((a <= lo).all() and (hi <= b).all() for a, b in boxes):
                keep[tri] = False
                gear += len(tri)
        _req(gear > 0, f'{src.real}: no piece inside its gear boxes')
    T = s.triangles[keep]
    used = np.unique(T)
    remap = np.full(len(s.positions), -1, dtype=np.int64)
    remap[used] = np.arange(len(used))
    P, N = s.positions[used], s.normals[used]
    if src.nose == 'x':   # game (x, y, z) = (-z, y, x): the nose (+x) forward (+z), a rotation
        P = np.stack([-P[:, 2], P[:, 1], P[:, 0]], 1)
        N = np.stack([-N[:, 2], N[:, 1], N[:, 0]], 1)
    else:
        _req(src.nose == 'z', f'{src.real}: nose {src.nose!r}')
    P = P * src.scale
    lo, hi = P.min(0), P.max(0)
    P = P - np.array([(lo[0] + hi[0]) / 2.0, lo[1], (lo[2] + hi[2]) / 2.0])
    size = P.max(0) - P.min(0)
    _req(abs(size[0] - src.span) < SLACK and abs(size[2] - src.length) < SLACK,
         f'{src.real}: {size[0]:.2f} m across, {size[2]:.2f} m long, not {src.span} x {src.length}')
    T, M = remap[T], s.material[keep]
    glass = np.isin(M, list(src.glass))
    floor = canopy_floor(P, T, glass, src.canopy)
    P, N, UV, T, M = skirt(P, N, s.uvs[used], T, M, floor, glass, src.canopy)
    P, N, UV, T, M, backed = back_faces(P, N, UV, T, M)
    worst = max(r[2] for r in outside_views.back_fraction(P, T))
    _req(worst <= BACK_SEEN_MOST, f'{src.real}: {100 * worst:.2f} % of a view outside still shows back faces')
    return {'positions': P, 'normals': N, 'uvs': UV, 'tris': T, 'material': M,
            'materials': s.materials, 'size': [round(float(v), 3) for v in size], 'gear': gear,
            'canopy_floor': int(floor.sum()), 'back_faces': backed}


SEEN_BACK = 2          # pixels (outside_views.PIXEL, every view): a triangle seen from its back this much gets its back face
BACK_SEEN_MOST = 0.001  # of a view's covered pixels, the most still showing a back face (two sheets nearly coinciding)


def back_faces(P, N, UV, T, M):  # noqa: ANN001, ANN201 - numpy in and out
    """Every triangle seen from its back from outside (outside_views.seen_sides: SEEN_BACK pixels) again, turned round:
    its corners copied with their normals negated and its winding reversed (a doubleSided material's back face as
    glTF draws it); the count of them besides."""
    import numpy as np
    _front, back = outside_views.seen_sides(P, T)
    two = np.flatnonzero(back >= SEEN_BACK)
    if not len(two):
        return P, N, UV, T, M, 0
    used = np.unique(T[two])
    remap = np.full(len(P), -1, dtype=np.int64)
    remap[used] = np.arange(len(used)) + len(P)
    T2 = remap[T[two]][:, ::-1]
    return (np.concatenate([P, P[used]]), np.concatenate([N, -N[used]]), np.concatenate([UV, UV[used]]),
            np.concatenate([T, T2]), np.concatenate([M, M[two]]), int(len(two)))


FLOOR_NORMAL = -0.5   # canopy_floor: a face turned more downward than this (its normal's y)


def canopy_floor(P, T, glass, box: Box):  # noqa: ANN001, ANN201 - numpy in, a bool per triangle out
    """The floor closing a canopy into a solid (Source.canopy: the box round it): the triangles in `box` facing down
    (their winding's normal, the side drawn, FLOOR_NORMAL) with the canopy's glass (`glass`, a bool per triangle of T)
    straight above their centre. Down-facing, they are drawn only to an eye under them (none: the canopy is opaque, the
    cockpit under it); to the seat's eye above them they are back faces, yet a wall: cockpits.clearance measures the
    cockpit's room to them."""
    import numpy as np
    floor = np.zeros(len(T), dtype=bool)
    t = P[T]
    n = np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])
    n = n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
    centre = t.mean(1)
    cand = np.flatnonzero((n[:, 1] < FLOOR_NORMAL) & (centre >= box[0]).all(1) & (centre <= box[1]).all(1))
    centre = centre[cand]

    def hit(points, tris, up: bool):  # noqa: ANN001, ANN202 - a vertical ray from each point meets one of `tris`
        out = np.zeros(len(points), dtype=bool)
        a, b, c = tris[:, 0], tris[:, 1], tris[:, 2]
        d = (b[:, 2] - c[:, 2]) * (a[:, 0] - c[:, 0]) + (c[:, 0] - b[:, 0]) * (a[:, 2] - c[:, 2])
        ok = np.abs(d) > 1e-12
        a, b, c, d = a[ok], b[ok], c[ok], d[ok]
        for k in range(0, len(points), 64):
            q = points[k:k + 64, None, :]
            l1 = ((b[:, 2] - c[:, 2]) * (q[..., 0] - c[:, 0]) + (c[:, 0] - b[:, 0]) * (q[..., 2] - c[:, 2])) / d
            l2 = ((c[:, 2] - a[:, 2]) * (q[..., 0] - c[:, 0]) + (a[:, 0] - c[:, 0]) * (q[..., 2] - c[:, 2])) / d
            l3 = 1.0 - l1 - l2
            y = l1 * a[:, 1] + l2 * b[:, 1] + l3 * c[:, 1]
            inside = (l1 >= 0) & (l2 >= 0) & (l3 >= 0)
            side = y > q[..., 1] + 1e-3 if up else y < q[..., 1] - 1e-3
            out[k:k + 64] = (inside & side).any(1)
        return out

    if len(cand):
        floor[cand] = hit(centre, t[glass], True)
    return floor


SKIRT = 0.3        # m: how far skirt() hangs a canopy's open rim down into the fuselage
SKIRT_OUT = 0.6    # skirt(): a side rim is this much of the canopy box's half-width or more from its middle


def skirt(P, N, UV, T, M, floor, glass, box: Box):  # noqa: ANN001, ANN201 - numpy in and out
    """(positions, normals, uvs, triangles, materials) without the `floor` triangles, a skirt hung from the canopy's
    side rims: each open edge in `box` (one kept triangle on it, corners welded at 1 mm) that the floor left (a canopy
    closed into a solid) or, a canopy open under (no floor: the A-10's), the glass's own (`glass`, a bool per
    triangle; a closed canopy's windows' own edges lie in its frame), out at its sides (SKIRT_OUT of the box's
    half-width from its middle: not a latch's or a rail's on the canopy's floor), running along the aircraft (its z at least twice its x and y)
    with its triangle rising from it, drawn down SKIRT as a wall of its triangle's material facing away from the
    middle (x). The sources' canopies stand a little over their fuselage's opening (the J-20's 4 cm at its sills, the
    A-10's 3 cm): a ray from the cockpit under the sill leaves sideways through that slit (cockpits.exposed: the
    first-person cockpit "seen from outside"), and the slit is a hairline of daylight under the canopy. The skirt
    shuts it and stands inside the fuselage: drawn to nobody outside, a back face to the seat."""
    import numpy as np
    key = np.unique(np.round(P / 1e-3).astype(np.int64), axis=0, return_inverse=True)[1].reshape(-1)

    def edges(tris):  # noqa: ANN001, ANN202 - {welded edge: [(triangle, corner a, corner b, the third corner)]}
        out: dict = {}
        for k, t in enumerate(tris):
            for a, b, c in ((t[0], t[1], t[2]), (t[1], t[2], t[0]), (t[2], t[0], t[1])):
                out.setdefault(frozenset((int(key[a]), int(key[b]))), []).append((k, int(a), int(b), int(c)))
        return out
    kept = np.flatnonzero(~floor)
    floor_edges = edges(T[floor])
    lo, hi = np.array(box[0]), np.array(box[1])
    middle = (lo[0] + hi[0]) / 2.0
    P, N, UV = list(P), list(N), list(UV)
    tris, mats = list(T[kept]), list(M[kept])
    for e, uses in edges(T[kept]).items():
        if len(e) < 2 or len(uses) != 1:
            continue
        k, a, b, c = uses[0]
        if e not in floor_edges and (floor.any() or not glass[kept[k]]):
            continue
        pa, pb = np.array(P[a]), np.array(P[b])
        mid, d = (pa + pb) / 2.0, np.abs(pb - pa)
        if not ((lo <= mid).all() and (mid <= hi).all() and d[2] >= 2.0 * max(d[0], d[1]) and P[c][1] > mid[1]
                and abs(mid[0] - middle) >= SKIRT_OUT * (hi[0] - lo[0]) / 2.0):
            continue
        down = np.array([0.0, -SKIRT, 0.0])
        n = np.cross(pb - pa, down)
        if n[0] * (mid[0] - middle) < 0:   # wind it facing away from the middle
            a, b, pa, pb = b, a, pb, pa
            n = -n
        n = n / max(np.linalg.norm(n), 1e-12)
        base = len(P)
        P += [pa, pb, pb + down, pa + down]
        N += [n, n, n, n]
        UV += [UV[a], UV[b], UV[b], UV[a]]
        # winding as the hull's: a face's drawn side is the cross of its first two edges (the sources' convention)
        tris += [(base, base + 1, base + 2), (base, base + 2, base + 3)]
        mats += [M[kept[k]]] * 2
    return np.array(P), np.array(N), np.array(UV), np.array(tris, dtype=np.int64), np.array(mats)


def glb_from_zip(path: str) -> bytes:
    """The gltf flavour's zip at `path` as one glTF binary: scene.gltf's buffers and image files (members named by its
    URIs, relative, no '..') packed into the binary chunk, each image a buffer view."""
    import zipfile
    from urllib.parse import unquote
    with zipfile.ZipFile(path) as z:
        names = {n.replace('\\', '/'): n for n in z.namelist()}
        gl = [n for n in names if n.lower().endswith('.gltf')]
        _req(len(gl) == 1, f'{path}: glTF files {gl}')
        base = gl[0].rsplit('/', 1)[0] + '/' if '/' in gl[0] else ''
        g = json.loads(z.read(names[gl[0]]))

        def member(uri: str) -> bytes:
            rel = unquote(uri)
            _req(not uri.startswith('data:') and '..' not in rel and not rel.startswith('/') and base + rel in names,
                 f'{path}: URI {uri!r}')
            return z.read(names[base + rel])
        blob = bytearray()

        def put(data: bytes) -> int:
            blob.extend(b'\0' * (-len(blob) % 8))
            blob.extend(data)
            return len(blob) - len(data)
        offsets = [put(member(b['uri'])) for b in g['buffers']]
        for v in g.get('bufferViews', []):
            v['byteOffset'] = v.get('byteOffset', 0) + offsets[v['buffer']]
            v['buffer'] = 0
        for im in g.get('images', []):
            if 'uri' in im:
                uri = im.pop('uri')
                data = member(uri)
                g['bufferViews'].append({'buffer': 0, 'byteOffset': put(data), 'byteLength': len(data)})
                im['bufferView'] = len(g['bufferViews']) - 1
                im.setdefault('mimeType', 'image/png' if uri.lower().endswith('.png') else 'image/jpeg')
    blob.extend(b'\0' * (-len(blob) % 4))
    g['buffers'] = [{'byteLength': len(blob)}]
    js = json.dumps(g, separators=(',', ':')).encode('utf-8')
    js += b' ' * (-len(js) % 4)
    return (struct.pack('<III', 0x46546C67, 2, 28 + len(js) + len(blob)) + struct.pack('<II', len(js), 0x4E4F534A) + js
            + struct.pack('<II', len(blob), 0x004E4942) + bytes(blob))


def _fit(rgb):  # noqa: ANN001, ANN202 - numpy array in and out
    """`rgb` scaled down (Lanczos) to MAX_SIDE on its longer side, if longer."""
    import numpy as np
    from PIL import Image
    h, w = rgb.shape[:2]
    if max(h, w) <= MAX_SIDE:
        return rgb
    k = MAX_SIDE / max(h, w)
    im = Image.fromarray(rgb, 'RGB').resize((max(1, round(w * k)), max(1, round(h * k))), Image.LANCZOS)
    return np.asarray(im)


def _png(rgb, path: str) -> None:  # noqa: ANN001 - numpy array
    """`rgb` as a PNG; a palette strip (mgg8's 128 x 4 / 256 x 4 colour tables, one colour per texel) blown up PALETTE
    times, nearest, so that each of the game's 4 x 4 compression blocks holds one colour (pylib/real_jet_model.py
    compresses the colour as BC7, the roughness / metal as DXT1: a block's colours would bleed into each other)."""
    import numpy as np
    from PIL import Image
    if min(rgb.shape[:2]) < PALETTE_BELOW:
        rgb = np.repeat(np.repeat(rgb, PALETTE, 0), PALETTE, 1)
    else:
        rgb = _fit(rgb)
    Image.fromarray(rgb, 'RGB').save(path)


def write_material(folder: str, name: str, mat, glass: bool, green: str) -> list[int]:  # noqa: ANN001 - gltf.Material
    """<name>_df / _nm / _rml.png of one source material; its colour map's size."""
    import numpy as np
    from PIL import Image
    import pbr_maps
    import texfile_accel
    base = [min(1.0, max(0.0, c)) for c in mat.base[:3]]
    if glass:
        tint = tuple(int(round(255 * (GLASS_FLOOR + GLASS_SHADE * c) ** (1 / 2.2))) for c in base)
        Image.new('RGB', (FLAT, FLAT), tint).save(os.path.join(folder, f'{name}_df.png'))
        Image.new('RGB', (FLAT, FLAT), (128, 128, 255)).save(os.path.join(folder, f'{name}_nm.png'))
        Image.new('RGB', (FLAT, FLAT), (GLASS_ROUGH, GLASS_METAL, 0)).save(os.path.join(folder, f'{name}_rml.png'))
        return [FLAT, FLAT]
    if mat.texture is not None:
        with Image.open(io.BytesIO(mat.texture)) as im:
            rgb = np.asarray(im.convert('RGB'), dtype=np.float64)
        if any(c < 1.0 for c in base):   # the base colour factor multiplies the texture (linear: on its sRGB, ^2.2)
            rgb = 255.0 * ((rgb / 255.0) ** 2.2 * np.array(base)) ** (1 / 2.2)
        df = np.clip(np.round(rgb), 0, 255).astype(np.uint8)
    else:
        df = np.full((FLAT, FLAT, 3), [int(round(255 * c ** (1 / 2.2))) for c in base], dtype=np.uint8)
    _png(df, os.path.join(folder, f'{name}_df.png'))
    if mat.normal is not None:
        with Image.open(io.BytesIO(mat.normal)) as im:
            nrm = np.asarray(im.convert('RGB'))
        _png(texfile_accel.directx_normals(nrm, green, f'{name} normal map'), os.path.join(folder, f'{name}_nm.png'))
    else:
        Image.new('RGB', (FLAT, FLAT), (128, 128, 255)).save(os.path.join(folder, f'{name}_nm.png'))
    _png(pbr_maps.roughness_metal(mat), os.path.join(folder, f'{name}_rml.png'))
    h, w = df.shape[:2]
    k = min(1.0, MAX_SIDE / max(h, w)) if min(h, w) >= PALETTE_BELOW else 1.0
    return [max(1, round(w * k)), max(1, round(h * k))]


def write(folder: str, model: str, made: dict) -> dict:
    """<model>.obj / .mtl and its materials' maps; its manifest entry."""
    src = SOURCES[model]
    mats = sorted({int(k) for k in made['material']})
    names = {k: f'{model}_glass' if k in src.glass else f'{model}_m{k}' for k in mats}
    _req(len(set(names.values())) == len(mats) or len(src.glass) > 1, f'{model}: material names {names}')
    lines = [f'# {model}: tools/prep_real_jets.py from the Sketchfab "{src.title}" (uid {src.uid})', f'mtllib {model}.mtl']
    lines += [f'v {p[0]:.5f} {p[1]:.5f} {p[2]:.5f}' for p in made['positions']]
    lines += [f'vt {uv[0]:.6f} {1.0 - uv[1]:.6f}' for uv in made['uvs']]
    lines += [f'vn {n[0]:.5f} {n[1]:.5f} {n[2]:.5f}' for n in made['normals']]
    lines.append(f'o {model}')
    out_names: list[str] = []
    for name in dict.fromkeys(names.values()):
        lines.append(f'usemtl {name}')
        sel = [k for k in mats if names[k] == name]
        for t in made['tris'][[int(m) in sel for m in made['material']]]:
            a, b, c = (int(k) + 1 for k in t)
            lines.append(f'f {a}/{a}/{a} {b}/{b}/{b} {c}/{c}/{c}')
        out_names.append(name)
    with open(os.path.join(folder, f'{model}.obj'), 'w', encoding='utf-8', newline='\n') as h:
        h.write('\n'.join(lines) + '\n')
    with open(os.path.join(folder, f'{model}.mtl'), 'w', encoding='utf-8', newline='\n') as h:
        h.write(''.join(f'newmtl {n}\nmap_Kd {n}_df.png\n\n' for n in out_names))
    sizes = {}
    for k in mats:
        if names[k] not in sizes:
            sizes[names[k]] = write_material(folder, names[k], made['materials'][k], k in src.glass, src.green)
    meta = read_meta(model)
    return {'bones': {model: {'parent': None, 'pivot': [0.0, 0.0, 0.0]}}, 'materials': out_names,
            'size': made['size'], 'polygons': int(len(made['tris'])), 'gear_left_out': made['gear'],
            'canopy_floor_left_out': made['canopy_floor'], 'back_faces_added': made['back_faces'], 'textures': sizes,
            'aircraft': src.real,
            'source': {'url': src.url, 'uid': src.uid, 'title': src.title, 'author': meta['author'],
                       'license': meta['license']}}


_META: dict[str, dict] = {}


def read_meta(model: str) -> dict:
    return _META[model]


def load_meta(downloads: str, model: str) -> None:
    """The download's sketchfab_meta.json (the API's record, data): its author and licence."""
    with open(os.path.join(downloads, SOURCES[model].folder, 'sketchfab_meta.json'), encoding='utf-8') as h:
        m = json.load(h)
    _req(m.get('uid') == SOURCES[model].uid, f'{model}: its download is uid {m.get("uid")}, not {SOURCES[model].uid}')
    lic = m.get('license')
    _META[model] = {'author': f"{m['user']['displayName']} ({m['user']['profileUrl']})",
                    'license': lic.get('label', '?') if isinstance(lic, dict) else str(lic)}


def source_text(manifest: dict) -> str:
    rows = []
    for model, e in manifest['models'].items():
        s = e['source']
        rows.append(f"""{model}.obj: {e['aircraft']} ({e['size'][0]:.2f} x {e['size'][1]:.2f} x {e['size'][2]:.2f} m, span x height x
  length; {e['polygons']} triangles)
  Source: "{s['title']}" on Sketchfab, {s['url']}
  uid {s['uid']}; author {s['author']}
  Licence: {s['license']}
""")
    return ("""Real aircraft models used by EDF6VehicleCrew (free, non-commercial mod): the support calls' strike jet (A-10),
fighter (J-20), interceptor (MiG-31) and multirole (J-16).

""" + '\n'.join(rows) + """
Downloaded 2026-12-11 through the Sketchfab download API (the glTF flavour, full-resolution textures, 2026-12-12).
Changes: the landing gear down, the HUD glass and the navigation lights left out (the A-10's gear stowed, as its
source has it too, and its cockpit interior left out); canopies drawn as opaque dark glass, the floor of a canopy closed
into a solid left out; maps on the second UV set dropped; scaled to
metres, turned nose-forward, stood on the lowest point and centred; normal maps flipped to DirectX green where needed;
textures at most 2048 px a side; triangles seen from their back from outside given a back face (the sources draw
both sides); converted to the game's model format by the mod's installer, which adds its bones, exhaust points and collision.
Made by tools/prep_real_jets.py.
""")


def main(argv: list[str]) -> int:
    if not argv:
        print(__doc__)
        return 2
    out_root = argv[1] if len(argv) > 1 else DEV_MODELS
    folder = os.path.join(out_root, OUT_SUBDIR)
    os.makedirs(folder, exist_ok=True)
    stale = [f for f in os.listdir(folder) if f.endswith(('.obj', '.mtl', '.png'))]
    for f in stale:   # a model folder this tool made before (other models, other materials): made afresh
        os.remove(os.path.join(folder, f))
    manifest: dict = {'models': {}}
    for model, src in SOURCES.items():
        load_meta(argv[0], model)
        with tempfile.TemporaryDirectory() as tmp:
            glb = os.path.join(tmp, 'model.glb')
            with open(glb, 'wb') as h:
                h.write(glb_from_zip(os.path.join(argv[0], src.folder, GLTF_ZIP)))
            made = build(src, glb)
        manifest['models'][model] = write(folder, model, made)
        print(model, json.dumps({k: v for k, v in manifest['models'][model].items() if k not in ('bones', 'source')}))
    with open(os.path.join(folder, MANIFEST), 'w', encoding='utf-8', newline='\n') as h:
        json.dump(manifest, h, indent=1, ensure_ascii=False)
    with open(os.path.join(folder, 'SOURCE.txt'), 'w', encoding='utf-8', newline='\n') as h:
        h.write(source_text(manifest))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
