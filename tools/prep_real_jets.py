"""Developer-only: the support calls' four jets in real aircraft (docs/feature-support-jet-models.md §9; the user,
2026-12-11: 「召唤的飞机换成现实的那种飞机，不要用无畏舰的那几个」) out of four Sketchfab models (SOURCES: bohmerang's
"... - Free" series, CC BY-NC-SA 4.0: SOURCE.txt) into the model folder the installer builds them from
(pylib/real_jet_model.py):

    <models>/real_jets/<model>.obj / .mtl     one aircraft in game space and metres (+Y up, +Z the nose, +X its left),
                                              standing on its lowest point, centred on x and z; one OBJ object (its
                                              hull), two materials: <model> (the airframe) and <model>_glass
    <models>/real_jets/<material>_df.png      its colour (the source's base colour texture; the glass a flat dark tint)
    <models>/real_jets/<material>_nm.png      its normal map in the game's (DirectX) green (the source's, flipped; the
                                              glass flat)
    <models>/real_jets/<material>_rml.png     R roughness, G metal, B 0 (the source's metallic-roughness map)
    <models>/real_jets/real_jets.json         every model's bones, materials, size, triangles and source
    <models>/real_jets/SOURCE.txt             where they came from

    python tools/prep_real_jets.py <downloads folder> [<models folder>]

The downloads folder holds one folder per model (SOURCES' folder), each with the model's Sketchfab download as
model.glb (the glTF binary the download API gives, read as data by pylib/gltf.py: nothing in it runs).

Flying, not parked: every source has its landing gear twice, down (its "landingOn" / "gearOn" node) and stowed with its
doors shut ("landingOff" / "gearOff"): the stowed one is kept, the gear down, its lights, the cockpit interior and the
HUD glass are left out (the canopy is drawn opaque: the game's hull material is; DROP). Canopy and light covers become
the glass material, a dark tint of the source's glass colour. The sources' frame: +x the nose, +y up, +z the right
wing, in decimetres (each source's span and length match the real aircraft's at 0.1: SIZE); game space (x, y, z) =
(-z, y, x) x 0.1 (a rotation: windings kept).
"""
from __future__ import annotations

import io
import json
import os
import re
import sys
from dataclasses import dataclass

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录

DEV_MODELS = r'D:\APP\edf6-models'
OUT_SUBDIR = 'real_jets'
MANIFEST = 'real_jets.json'
SCALE = 0.1           # m per source unit
SLACK = 0.3           # m: a model's span and length against the real aircraft's
GLASS_SHADE = 0.18    # the opaque glass: the source's glass colour x this, + GLASS_FLOOR
GLASS_FLOOR = 0.02
GLASS_ROUGH, GLASS_METAL = 40, 90
FLAT = 16             # px: a flat map's side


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
    keep: str         # regex on the mesh's node name: kept (else dropped)
    glass: str        # regex on the kept node names drawn as glass
    green: str = 'up'     # its normal map's green (texfile_accel.directx_normals): glTF's, but the A-10's is DirectX's


# Nodes: '<prefix>-airframe_0', '-canopy_1', '-cockpit_2', '-hud_3', '-instrGlass_4', '-landingOff_5', '-landingOn_6',
# '-landingOnLight_7', '-rails_7' (the pylons; the F/A-18F's span is its wing's, 13.05 m, without the tip launchers' 13.62), the F-14's '-gearOff' / '-gearOn' / '-refuelOff' (its probe stowed).
SOURCES = {
    'a10': Source('sketchfab_a10', 'f297968397534b59bd41fe989497ffcb', 'A-10 Thunderbolt II - Free',
                  'https://sketchfab.com/3d-models/a-10-thunderbolt-ii-free-f297968397534b59bd41fe989497ffcb',
                  'Fairchild Republic A-10 Thunderbolt II', 17.53, 16.26, 47944,
                  r'-(airframe|canopy|instrGlass|landingOff)_\d+$', r'-(canopy|instrGlass)_\d+$', 'down'),
    'f22': Source('sketchfab_f22', '508de5c48845456bb033fb267ebe1d1e', 'F-22 Raptor - Fighter Jet - Free',
                  'https://sketchfab.com/3d-models/f-22-raptor-fighter-jet-free-508de5c48845456bb033fb267ebe1d1e',
                  'Lockheed Martin F-22 Raptor', 13.56, 18.92, 41072,
                  r'-(airframe|canopy|instrGlass|landingOff)_\d+$', r'-(canopy|instrGlass)_\d+$'),
    'f14': Source('sketchfab_f14', '497f77c311b5411d9b567d8707a81c33', 'F-14 Tomcat - Fighter Jet - Free',
                  'https://sketchfab.com/3d-models/f-14-tomcat-fighter-jet-free-497f77c311b5411d9b567d8707a81c33',
                  'Grumman F-14 Tomcat (wings spread)', 19.55, 19.1, 43154,
                  r'-(airframe|canopyFr|instrGlass|gearOff|refuelOff)_\d+$', r'-(canopyFr|instrGlass)_\d+$'),
    'fa18f': Source('sketchfab_fa18f', '447caa975f534554a83f70f0877b73fb', 'Boeing F/A-18F Super Hornet - Free',
                  'https://sketchfab.com/3d-models/boeing-fa-18f-super-hornet-free-447caa975f534554a83f70f0877b73fb',
                    'Boeing F/A-18F Super Hornet', 13.05, 18.31, 49910,
                    r'-(airframe|canopy|instrGlass|landingOff|rails)_\d+$', r'-(canopy|instrGlass)_\d+$'),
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


def build(src: Source, glb: str) -> dict:
    """{'positions' (n, 3) game space, 'normals', 'uvs' (top-left origin), 'tris' (m, 3), 'glass' (m,) bool,
    'airframe' (the source's airframe material), 'glass_colour', 'extras', 'size'}."""
    import numpy as np
    import gltf
    s = gltf.read(glb)
    g, _bin = gltf._container(glb)
    _req(len(s.triangles) == src.triangles and s.uvs is not None and s.normals is not None,
         f'{glb}: {len(s.triangles)} triangles: not the {src.title} this was made for ({src.triangles})')
    names = mesh_nodes(g)
    _req(s.mesh is not None and len(names) == int(s.mesh.max()) + 1, f'{glb}: mesh nodes {names}')
    keep = np.array([bool(re.search(src.keep, names[k])) for k in s.mesh])
    glass = np.array([bool(re.search(src.glass, names[k])) for k in s.mesh])
    airframes = sorted({int(m) for m in s.material[keep & ~glass]})
    _req(len(airframes) == 1 and s.materials[airframes[0]].texture is not None,
         f'{glb}: the kept airframe in materials {airframes}, not one textured one')
    glass_mats = sorted({int(m) for m in s.material[glass]})
    _req(len(glass_mats) == 1, f'{glb}: the glass in materials {glass_mats}')
    T = s.triangles[keep]
    used = np.unique(T)
    remap = np.full(len(s.positions), -1, dtype=np.int64)
    remap[used] = np.arange(len(used))
    P = s.positions[used]
    # game (x, y, z) = (-z, y, x) x SCALE: the nose (+x) forward (+z), the right wing (+z) to the right (-x)
    P = np.stack([-P[:, 2], P[:, 1], P[:, 0]], 1) * SCALE
    N = s.normals[used]
    N = np.stack([-N[:, 2], N[:, 1], N[:, 0]], 1)
    lo, hi = P.min(0), P.max(0)
    P = P - np.array([(lo[0] + hi[0]) / 2.0, lo[1], (lo[2] + hi[2]) / 2.0])
    size = P.max(0) - P.min(0)
    _req(abs(size[0] - src.span) < SLACK and abs(size[2] - src.length) < SLACK,
         f'{src.real}: {size[0]:.2f} m across, {size[2]:.2f} m long, not {src.span} x {src.length}')
    base = s.materials[glass_mats[0]].base[:3]
    return {'positions': P, 'normals': N, 'uvs': s.uvs[used], 'tris': remap[T], 'glass': glass[keep],
            'airframe': s.materials[airframes[0]], 'glass_colour': tuple(GLASS_FLOOR + GLASS_SHADE * c for c in base),
            'extras': s.extras, 'size': [round(float(v), 3) for v in size]}


def write(folder: str, model: str, made: dict) -> dict:
    """<model>.obj / .mtl and its materials' maps; its manifest entry."""
    import numpy as np
    from PIL import Image
    import pbr_maps
    import texfile_accel
    glass = f'{model}_glass'
    lines = [f'# {model}: tools/prep_real_jets.py from the Sketchfab "{SOURCES[model].title}" '
             f'(uid {SOURCES[model].uid}, CC BY-NC-SA 4.0)', f'mtllib {model}.mtl']
    for p in made['positions']:
        lines.append(f'v {p[0]:.5f} {p[1]:.5f} {p[2]:.5f}')
    for uv in made['uvs']:
        lines.append(f'vt {uv[0]:.6f} {1.0 - uv[1]:.6f}')
    for n in made['normals']:
        lines.append(f'vn {n[0]:.5f} {n[1]:.5f} {n[2]:.5f}')
    lines.append(f'o {model}')
    for material, sel in ((model, ~made['glass']), (glass, made['glass'])):
        lines.append(f'usemtl {material}')
        for t in made['tris'][sel]:
            a, b, c = (int(k) + 1 for k in t)
            lines.append(f'f {a}/{a}/{a} {b}/{b}/{b} {c}/{c}/{c}')
    with open(os.path.join(folder, f'{model}.obj'), 'w', encoding='utf-8', newline='\n') as h:
        h.write('\n'.join(lines) + '\n')
    with open(os.path.join(folder, f'{model}.mtl'), 'w', encoding='utf-8', newline='\n') as h:
        h.write(f'newmtl {model}\nmap_Kd {model}_df.png\n\nnewmtl {glass}\nmap_Kd {glass}_df.png\n')
    mat = made['airframe']
    with Image.open(io.BytesIO(mat.texture)) as im:
        im.convert('RGB').save(os.path.join(folder, f'{model}_df.png'))
        side = im.size
    _req(mat.normal is not None and mat.metal_rough is not None, f'{model}: its airframe has no normal or metal-rough map')
    with Image.open(io.BytesIO(mat.normal)) as im:
        rgb = np.asarray(im.convert('RGB'))
    # glTF says OpenGL's green (up), as the F-22's, F-14's and F/A-18F's are (texfile_accel.green_down_score -0.46,
    # -0.17, -0.37); the A-10's is baked in DirectX's (+0.44): each source's own way (Source.green), held to the measure
    Image.fromarray(texfile_accel.directx_normals(rgb, SOURCES[model].green, f'{model} normal map'), 'RGB').save(
        os.path.join(folder, f'{model}_nm.png'))
    Image.fromarray(pbr_maps.roughness_metal(mat), 'RGB').save(os.path.join(folder, f'{model}_rml.png'))
    colour = tuple(int(round(255 * min(1.0, c) ** (1 / 2.2))) for c in made['glass_colour'])
    Image.new('RGB', (FLAT, FLAT), colour).save(os.path.join(folder, f'{glass}_df.png'))
    Image.new('RGB', (FLAT, FLAT), (128, 128, 255)).save(os.path.join(folder, f'{glass}_nm.png'))
    Image.new('RGB', (FLAT, FLAT), (GLASS_ROUGH, GLASS_METAL, 0)).save(os.path.join(folder, f'{glass}_rml.png'))
    src = SOURCES[model]
    return {'bones': {model: {'parent': None, 'pivot': [0.0, 0.0, 0.0]}}, 'materials': [model, glass],
            'size': made['size'], 'polygons': int(len(made['tris'])), 'texture': list(side), 'aircraft': src.real,
            'source': {'url': src.url, 'uid': src.uid, 'title': src.title,
                       'author': made['extras'].get('author', '?'), 'license': made['extras'].get('license', '?')}}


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
fighter (F-22), interceptor (F-14) and multirole (F/A-18F).

""" + '\n'.join(rows) + """
Downloaded 2026-12-11 through the Sketchfab download API (glTF binary).
Changes: the landing gear down, its lights, the cockpit interior and the HUD glass left out (the gear stowed, its doors
shut, as the sources have it too); canopy and light covers drawn as opaque dark glass; scaled from decimetres to
metres, turned nose-forward, stood on the lowest point and centred; normal maps flipped to DirectX green; converted to
the game's model format by the mod's installer, which adds its bones, exhaust points and collision.
Made by tools/prep_real_jets.py.
""")


def main(argv: list[str]) -> int:
    if not argv:
        print(__doc__)
        return 2
    out_root = argv[1] if len(argv) > 1 else DEV_MODELS
    folder = os.path.join(out_root, OUT_SUBDIR)
    os.makedirs(folder, exist_ok=True)
    manifest: dict = {'models': {}}
    for model, src in SOURCES.items():
        made = build(src, os.path.join(argv[0], src.folder, 'model.glb'))
        manifest['models'][model] = write(folder, model, made)
        print(model, json.dumps({k: v for k, v in manifest['models'][model].items() if k not in ('bones', 'source')}))
    with open(os.path.join(folder, MANIFEST), 'w', encoding='utf-8', newline='\n') as h:
        json.dump(manifest, h, indent=1)
    with open(os.path.join(folder, 'SOURCE.txt'), 'w', encoding='utf-8', newline='\n') as h:
        h.write(source_text(manifest))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
