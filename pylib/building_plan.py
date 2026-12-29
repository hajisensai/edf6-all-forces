"""One real place's buildings as shipped data, and the packs the installer makes of them (docs/notes/streamworld-buildings.md "安装").

The developer's tools/worldmap_buildings.py pack turns outlines and ground heights into a plan: which model stands where, how
deep its skirt goes, which far group it is in. The player's installer (tools/worldbuildings_pack.py) makes the models,
collision, debris and the props table out of it. Everything a machine could round its own way is a number in the plan
(pylib/detmath.py has the rest), so every machine of a room makes the same bytes.

    AF_PLACE_<ID>.BLDG      zlib of JSON {format, version, place, source, half_m, why, credit, shapes, placed, far}
      shapes   [[rings, unit, walls m, roof, roof m, style, tint, skirt m, roof texture], ...]    building_gen.Shape
      placed   [[source id, shape, east m, north m, yaw deg, ground m, dy m], ...]                building_gen.Placed
      far      [[[placed index, ...], x, y, z, dy], ...]                                         building_far.groups
      why      an empty place's reason ('' where there are buildings)
    AF_PLACE_<ID>.WOODS     zlib of the woods' object table (pylib/worldsurface_trees.py place_woods), in the terrain's folder
"""
from __future__ import annotations

import json
import os
import shutil
import zlib
from dataclasses import dataclass, field
from types import SimpleNamespace

import numpy as np

import building_gen as bg
import detmath

FORMAT = 'EDF6 place buildings'
VERSION = 1
KIND, WOODS_KIND = '.BLDG', '.WOODS'
CREDITS = {
    'osm': '© OpenStreetMap contributors (https://www.openstreetmap.org/copyright). This file is a database derived from '
           'OpenStreetMap, available under the Open Database License (ODbL) 1.0: https://opendatacommons.org/licenses/odbl/1-0/',
    'plateau': '出典：国土交通省 PLATEAUウェブサイト（https://www.mlit.go.jp/plateau/）「3D都市モデル」（公共データ利用規約 第1.0版）を加工して作成',
    '': '',
}


@dataclass
class Plan:
    place: str
    source: str                   # 'osm' | 'plateau' | '' (no buildings)
    half: float                   # m: the box round the place's origin the outlines were taken from
    why: str
    placed: list[bg.Placed] = field(default_factory=list)
    groups: list[SimpleNamespace] = field(default_factory=list)


def _packed(doc: dict) -> bytes:
    return zlib.compress(json.dumps(doc, ensure_ascii=False, separators=(',', ':')).encode('utf-8'), 9)


def _doc(data: bytes) -> dict:
    return json.loads(zlib.decompress(data).decode('utf-8'))


def dump(p: Plan) -> bytes:
    shapes: dict[bg.Shape, int] = {}
    rows = []
    for q in p.placed:
        k = shapes.setdefault(q.shape, len(shapes))
        rows.append([q.source, k, float(q.centre[0]), float(q.centre[1]), q.yaw, q.ground, q.dy])
    at = {id(q): i for i, q in enumerate(p.placed)}
    return _packed({'format': FORMAT, 'version': VERSION, 'place': p.place, 'source': p.source, 'half_m': p.half, 'why': p.why,
                    'credit': CREDITS[p.source],
                    'shapes': [[s.rings, s.unit, s.height, s.roof, s.roof_height, s.style, s.tint, s.skirt, s.roof_tex] for s in shapes],
                    'placed': rows, 'far': [[[at[id(m)] for m in g.members], *g.pos, g.dy] for g in p.groups]})


def load(data: bytes) -> Plan:
    d = _doc(data)
    if d.get('format') != FORMAT or d.get('version') != VERSION:
        raise ValueError(f'not a place\'s buildings: {d.get("format")!r} v{d.get("version")!r}')
    shapes = [bg.Shape(bg.uncrossed(tuple(tuple(tuple(v) for v in r) for r in s[0])), *s[1:]) for s in d['shapes']]
    placed = []
    for source, k, e, n, yaw, ground, dy in d['placed']:
        s = shapes[k]
        placed.append(bg.Placed(source, s, np.array([e, n], np.float64), 0.0, ground, s.area(), s.height + s.roof_height, yaw, dy))
    groups = [SimpleNamespace(block=bg.block_of(placed[ms[0]]), members=[placed[i] for i in ms], pos=(x, y, z), dy=dy)
              for ms, x, y, z, dy in d['far']]
    return Plan(d['place'], d['source'], d['half_m'], d['why'], placed, groups)


def outline(q: bg.Placed) -> np.ndarray:
    """A placed building's outer ring in the world's (x = -east, z = north): its model's (a, -b) turned by its yaw, as the game does."""
    c, s = detmath.turn(q.yaw)
    r = q.shape.outer()
    return np.stack([-q.centre[0] + c * r[:, 0] - s * r[:, 1], q.centre[1] - s * r[:, 0] - c * r[:, 1]], 1)


def outlines(p: Plan) -> dict[tuple[float, float], np.ndarray]:
    """Each building's outer ring (outline) by where its model stands, to the centimetre; none for two on one spot."""
    out: dict[tuple[float, float], np.ndarray | None] = {}
    for q in p.placed:
        key = (round(-float(q.centre[0]), 2), round(float(q.centre[1]), 2))
        out[key] = None if key in out else outline(q)
    return {k: v for k, v in out.items() if v is not None}


def write_sources(folder: str) -> None:
    """The developer's side: SOURCE.txt, the data's sources and licences, beside what is made of them."""
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    shutil.copyfile(os.path.join(root, 'data', 'worldmap-sources.txt'), os.path.join(folder, 'SOURCE.txt'))


def dump_woods(table: dict) -> bytes:
    return _packed(table)


def load_woods(data: bytes) -> dict:
    return _doc(data)


def build(p: Plan, donor_mad: bytes) -> bg.Result:
    """The place's packs and object table (none of either for a place without buildings)."""
    gen = bg.Generator(p.place, f'EDF6BLD_{p.place.upper()}', 'jp', {'place': p.place}, None, donor_mad, log=lambda *_: None, far=True)
    gen.placed, gen.groups = p.placed, p.groups
    return gen.build()
