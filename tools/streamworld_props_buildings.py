"""The real buildings (tools/worldmap_buildings.py: packs + its object table JSON) as a site's props table
(pylib/streamworld_props.py, docs/streamworld-props.md §6), so the props runtime places them.

  templates  one per (model, durability): def `<stem>.mosb`, one part naming `<stem>.mdb` (model + collision key
             `<stem>.hkt`) and `<stem>_lod.mdb`, no `_hk` pieces and no `_gr` ground (the generator makes none: a
             destroyed building leaves nothing); the def type, SGO, record and the part's other fields are the DONOR's
             (the first `.mosb` record of DONOR_MAP with one part and no links: the stream objects' rule,
             src/streamworld_objects.cpp ReadStockModel); the hull the model's `size` box (origin at the footprint's
             centre on the ground: x +-w/2, z +-d/2, y 0..h);
  props      one per object: id its hex, x / z its position, yaw its yaw_deg in radians (the same right-handed R_y the
             props runtime's YawMatrix turns by), dy 0: the object's y is the highest ground under its footprint on the
             site's own terrain, the runtime puts a prop on the streamed base ground under its position, which is that
             terrain (docs/streamworld-props.md §6).

  convert(table: dict, donor: swp.Template) -> (templates, props)
  python tools/streamworld_props_buildings.py --json SITE.buildings.json --map MAP --out DIR [--game DIR]
      writes DIR/<MAP>.PROPS, checks every template's names against the packs' indexes beside the JSON, prints the
      capacity per block (props, templates, attach frames at StreamWorldPropsPerFrame)
"""
from __future__ import annotations

import argparse
import math
import os
import sys

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import map_pack_index  # noqa: E402
import streamworld_props as swp  # noqa: E402

FORMAT = 'EDF6 building objects'
DONOR_MAP = 'NW_KITAGUNICITY'
PER_FRAME = 4            # config StreamWorldPropsPerFrame's default


def donor_of(mac) -> swp.Template:  # noqa: ANN001 - bigmap.Marc or MAC bytes
    """The first `.mosb` record with one part and no linked records."""
    import bigmap
    marc = mac if isinstance(mac, bigmap.Marc) else bigmap.Marc.parse(mac)
    mb = bigmap.MapB(marc.get('map.mapb'))
    for r in range(mb.rec_n):
        if not mb.def_name(mb.def_index(r)).lower().endswith('.mosb') or bigmap.children(mb, r):
            continue
        t = swp.template_of(marc, r, 'donor')
        if len(t.parts) == 1:
            return t
    raise ValueError('no single-part .mosb record in the donor map')


def donor(game: str) -> swp.Template:
    import bigmap
    import edf41_maps
    return donor_of(bigmap.Marc.parse(edf41_maps.Archives(game).read(f'{DONOR_MAP}.MAC')))


def _yaw(deg: float) -> float:
    r = math.remainder(math.radians(deg), 2 * math.pi)       # [-pi, pi]
    return max(-math.pi, min(math.pi, r))


def _hull(size) -> tuple[tuple[float, float, float], ...]:  # noqa: ANN001
    w, h, d = (float(v) for v in size)
    if not (w > 0 and h > 0 and d > 0):
        raise ValueError(f'a model size {size}')
    return tuple((x, y, z) for y in (0.0, h) for x, z in ((-w / 2, -d / 2), (w / 2, -d / 2), (w / 2, d / 2), (-w / 2, d / 2)))


def convert(table: dict, donor_t: swp.Template) -> tuple[list[swp.Template], list[swp.Prop]]:
    if table.get('format') != FORMAT:
        raise ValueError(f'not a buildings table: format {table.get("format")!r}')
    if table.get('block_m') != swp.BLOCK:
        raise ValueError(f'block_m {table.get("block_m")} is not the props table\'s {swp.BLOCK}')
    base = donor_t.parts[0]
    models = table['models']
    templates: list[swp.Template] = []
    index: dict[tuple[str, float], int] = {}
    props: list[swp.Prop] = []
    for blk in table['blocks']:
        for o in blk['objects']:
            stem, dur = o['model'], float(o['durability'])
            m = models[stem]
            if m['mdb'] != f'{stem}.mdb' or m['lod'] != f'{stem}_lod.mdb' or m['hkt'] != f'{stem}.hkt':
                raise ValueError(f'model {stem}: names {m["mdb"]}, {m["lod"]}, {m["hkt"]} are not the stem\'s')
            key = (stem, dur)
            if key not in index:
                names = [''] * 6
                names[swp.P_HKT], names[swp.P_MDB], names[swp.P_LOD1] = m['hkt'], m['mdb'], m['lod']
                part = swp.Part(**{**base.__dict__, 'names': tuple(names)})
                name = stem if not any(k[0] == stem for k in index) else f'{stem}.d{len(index)}'
                index[key] = len(templates)
                templates.append(swp.Template(name=name, def_name=f'{stem}.mosb', def_type=donor_t.def_type, durability=dur,
                                              record=donor_t.record, entry_names=('', '', ''), entry_c=donor_t.entry_c,
                                              parts=(part,), sgo=donor_t.sgo, hull=_hull(m['size'])))
            x, _, z = (float(v) for v in o['pos'])
            props.append(swp.Prop(id=int(o['id'], 16), x=x, dy=0.0, z=z, yaw=_yaw(float(o['yaw_deg'])), template=index[key]))
    return templates, props


def capacity(templates: list[swp.Template], props: list[swp.Prop], per_frame: int = PER_FRAME) -> list[str]:
    blocks: dict[tuple[int, int], list[swp.Prop]] = {}
    for p in props:
        blocks.setdefault(swp.block_of(p.x, p.z), []).append(p)
    lines = [f'{len(templates)} templates (most {swp.MOST_TEMPLATES}), {len(props)} props (most {swp.MOST_PROPS}), '
             f'{len(blocks)} blocks']
    for k, ps in sorted(blocks.items(), key=lambda kv: -len(kv[1])):
        lines.append(f'  block {k}: {len(ps)} props, {len({p.template for p in ps})} templates, '
                     f'{math.ceil(len(ps) / per_frame)} attach frames at {per_frame}/frame')
    return lines


def unanswered(templates: list[swp.Template], pack_dir: str) -> list[str]:
    """Names a template asks for that no pack index in `pack_dir` answers (folded), or that two answer."""
    have: dict[tuple[str, str], list[str]] = {}
    for fn in sorted(os.listdir(pack_dir)):
        if fn.upper().endswith('.IDX'):
            with open(os.path.join(pack_dir, fn), 'rb') as f:
                for kind, n in map_pack_index.read(f.read()):
                    have.setdefault((kind, map_pack_index.fold(n)), []).append(fn[:-4])
    bad = []
    for t in templates:
        r = swp.resources(t)
        for kind in ('mb', 'hkt'):
            for n in r[kind]:
                got = have.get((kind, map_pack_index.fold(n)), [])
                if len(got) != 1:
                    bad.append(f'template {t.name}: {kind} {n} answered by {got or "no pack"}')
    return bad


def main(argv: list[str]) -> int:
    import json

    import gamedir
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--json', required=True)
    ap.add_argument('--map', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--game')
    a = ap.parse_args(argv)
    with open(a.json, encoding='utf-8') as f:
        table = json.load(f)
    templates, props = convert(table, donor(a.game or gamedir.find_or_dev()))
    bad = unanswered(templates, os.path.dirname(os.path.abspath(a.json)))
    for line in bad:
        print('PROBLEM ' + line)
    if bad:
        return 1
    data = swp.write(templates, props)
    os.makedirs(a.out, exist_ok=True)
    path = os.path.join(a.out, f'{a.map}.PROPS')
    with open(path, 'wb') as f:
        f.write(data)
    for line in capacity(templates, props):
        print(line)
    print(f'{path}  {len(data)} bytes')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
