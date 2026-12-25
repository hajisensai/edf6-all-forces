"""The real buildings (tools/worldmap_buildings.py: packs + its object table JSON) as a site's props table
(pylib/streamworld_props.py, docs/notes/streamworld-props.md §6), so the props runtime places them.

  templates  one per (model, durability): def `<stem>.mosb`, one part a storey slab (the JSON's `parts`: `<stem>_sK.mdb`
             = the slab's model + collision key `<stem>_sK.hkt`, and its debris pair `<stem>_sK_hk.mdb` / `.hkt`,
             pylib/building_hk.py: what the stock destruction breaks that slab into; no LOD: the far groups stand in
             far away), no `_gr` ground (the generator makes none), no offset (v3 0, a
             far model's part too: the geometry is where it belongs); a model of several slabs carries the
             SWPR `structure` (the storeys' boxes / masses and the contacts, swp.storey_structure) for the plugin's
             storey-by-storey collapse; the def type, SGO, record and the part's other fields are the DONOR's
             (the first building of DONOR_MAP; a model row marked `small`, the trees': its first small object, and the row's `trunks` as the template's); the hull the model's `size` box (origin at the footprint's
             centre on the ground: x +-w/2, z +-d/2, y 0..h);
  props      one per object: id its hex, x / z its position, yaw its yaw_deg in radians (the same right-handed R_y the
             props runtime's YawMatrix turns by), dy its dy: the object stands on the highest ground under its footprint,
             the runtime puts a prop dy over the streamed base ground under its position (docs/notes/streamworld-props.md §6);
  far groups the JSON's optional `far` list (docs/notes/streamworld-props.md §8): one group per entry, its `model` a far
             model of `models` (`<stem>.mdb`, optional `<stem>_lod.mdb`, no `hkt`: no collision), one far template per
             far model (the donor's part with the model alone: no hull, no `_gr`), the group at its `pos` (its dy) turned
             by its `yaw_deg`, its `members` the object ids it stands in for (each in one group at most, all in the
             group's 1024 m block).

  convert(table: dict, donors: Donors) -> (templates, props, fars)
  python tools/streamworld_props_buildings.py --json SITE.buildings.json --map MAP --out DIR [--game DIR]
      writes DIR/<MAP>.PROPS, checks every template's names against the packs' indexes beside the JSON, prints the
      capacity per block (props, templates, far groups)
"""
from __future__ import annotations

import argparse
import math
import os
import sys
from typing import NamedTuple

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import map_pack_index  # noqa: E402
import streamworld_props as swp  # noqa: E402

FORMAT = 'EDF6 building objects'
VERSION = 5                 # pylib/building_gen.py VERSION: 2 the models' _hk debris pair; 3 a part a storey slab + structure;
                            # 4 `dy`; 5 the debris bones at their bodies
DONOR_MAP = 'NW_KITAGUNICITY'
BUILDING_TYPE = 1           # map def types: layer 15; small objects (cars, poles, trees) layer 20
SMALL_TYPES = (2, 4, 5, 6)
WIDE_GROUP_M = 300.0     # a far group wider than this hands over to its singles late (printed by capacity)


class Donors(NamedTuple):
    building: swp.Template
    small: swp.Template


def donors_of(mac) -> Donors:  # noqa: ANN001 - bigmap.Marc or MAC bytes
    """The first `.mosb` records with no linked records whose def is a building's / a small object's, each with its first
    plain shell (kind 0) as its only part. The def type is the collision layer the game gives the parts (0x157BD3)."""
    import bigmap
    marc = mac if isinstance(mac, bigmap.Marc) else bigmap.Marc.parse(mac)
    mb = bigmap.MapB(marc.get('map.mapb'))

    def first(types: tuple[int, ...]) -> swp.Template:
        for r in range(mb.rec_n):
            k = mb.def_index(r)
            if mb.def_type(k) not in types or not mb.def_name(k).lower().endswith('.mosb') or bigmap.children(mb, r):
                continue
            t = swp.template_of(marc, r, 'donor')
            shell = next((p for p in t.parts if p.kind == 0), None)
            if shell is not None:
                return swp.Template(**{**t.__dict__, 'parts': (shell,)})
        raise ValueError(f'no .mosb record of type {types} with a shell in the donor map')

    return Donors(first((BUILDING_TYPE,)), first(SMALL_TYPES))


def donor(game: str) -> Donors:
    import bigmap
    import edf41_maps
    return donors_of(bigmap.Marc.parse(edf41_maps.Archives(game).read(f'{DONOR_MAP}.MAC')))


def _stems(stem: str, m: dict) -> tuple[tuple[float, float, float], ...]:
    """The trunks of a `small` row. Without them whoever is put near one could be put into it: its hull is a box round them all."""
    if not m.get('small'):
        return ()
    if not m.get('trunks'):
        raise ValueError(f'model {stem}: a small object without its trunks (nobody could be kept clear of it)')
    return tuple((float(x), float(z), float(r)) for x, z, r in m['trunks'])


def _yaw(deg: float) -> float:
    r = math.remainder(math.radians(deg), 2 * math.pi)       # [-pi, pi]
    return max(-math.pi, min(math.pi, r))


def _hull(size) -> tuple[tuple[float, float, float], ...]:  # noqa: ANN001
    w, h, d = (float(v) for v in size)
    if not (w > 0 and h > 0 and d > 0):
        raise ValueError(f'a model size {size}')
    return tuple((x, y, z) for y in (0.0, h) for x, z in ((-w / 2, -d / 2), (w / 2, -d / 2), (w / 2, d / 2), (-w / 2, d / 2)))


def _own(base: swp.Part, names: list[str]) -> swp.Part:
    """A part of our own model: the donor's fields, but not where the donor's part stood in its building or how it was turned there (v3 0, no rotation: our geometry, a
    slab's or a far model's, is already at its place in the object's frame; the game moves the drawn model and the body by it), nor its
    own collision layer (+0x38: the def type says it)."""
    return swp.Part(**{**base.__dict__, 'names': tuple(names), 'v3': (0.0, 0.0, 0.0), 'rot': None, 'mode': 0})


def _parts(stem: str, m: dict, base: swp.Part) -> tuple[swp.Part, ...]:
    """A model row's `parts` as template parts: names `<stem>_sK...`, no LOD, each _own's."""
    rows = m.get('parts')
    if not rows or m.get('lod'):
        raise ValueError(f'model {stem}: no parts, or a LOD (it would draw the whole building again)')
    out = []
    for k, r in enumerate(rows):
        ps = f'{stem}_s{k}'
        if (r['mdb'], r['hkt'], r['hk_mdb'], r['hk_hkt']) != (f'{ps}.mdb', f'{ps}.hkt', f'{ps}_hk.mdb', f'{ps}_hk.hkt'):
            raise ValueError(f'model {stem}: part {k} names {r} are not the slab\'s')
        names = [''] * 6
        names[swp.P_HKT], names[swp.P_MDB] = r['hkt'], r['mdb']
        names[swp.P_HK_MDB], names[swp.P_HK_HKT] = r['hk_mdb'], r['hk_hkt']
        out.append(_own(base, names))
    return tuple(out)


def _structure(stem: str, m: dict, parts: tuple[swp.Part, ...]) -> bytes:
    """The storey structure of a model of two or more slabs (none for one: nothing to collapse in turn)."""
    st = m.get('structure')
    if len(parts) == 1:
        if st is not None:
            raise ValueError(f'model {stem}: one part with a structure')
        return b''
    if st is None or len(st['storeys']) != len(parts) or len(st['contacts']) != len(parts) - 1:
        raise ValueError(f'model {stem}: {len(parts)} parts and a structure of {st and len(st["storeys"])} storeys')
    if any(p.kind & 0xFF for p in parts):
        raise ValueError(f'model {stem}: the donor part is not a type-0 shell (kind {parts[0].kind:#x})')
    storeys = [(tuple(s['lo']), tuple(s['hi']), tuple(s['centre']), float(s['mass'])) for s in st['storeys']]
    contacts = [(tuple(c['spot']), [tuple(q) for q in c['poly']], float(c['area'])) for c in st['contacts']]
    return swp.storey_structure(storeys, contacts, [p.kind for p in parts])


def convert(table: dict, donors: Donors) -> tuple[list[swp.Template], list[swp.Prop], list[swp.Far]]:
    if table.get('format') != FORMAT:
        raise ValueError(f'not a buildings table: format {table.get("format")!r}')
    if table.get('version') != VERSION:
        raise ValueError(f'buildings table version {table.get("version")!r}, not {VERSION}: generate it again')
    if table.get('block_m') != swp.BLOCK:
        raise ValueError(f'block_m {table.get("block_m")} is not the props table\'s {swp.BLOCK}')
    models = table['models']
    templates: list[swp.Template] = []
    index: dict[tuple[str, float], int] = {}
    props: list[swp.Prop] = []
    for blk in table['blocks']:
        for o in blk['objects']:
            stem, dur = o['model'], float(o['durability'])
            m = models[stem]
            donor_t = donors.small if m.get('small') else donors.building
            key = (stem, dur)
            if key not in index:
                parts = _parts(stem, m, donor_t.parts[0])
                name = stem if not any(k[0] == stem for k in index) else f'{stem}.d{len(index)}'
                index[key] = len(templates)
                templates.append(swp.Template(name=name, def_name=f'{stem}.mosb', def_type=donor_t.def_type, durability=dur,
                                              record=donor_t.record, entry_names=('', '', ''), entry_c=donor_t.entry_c,
                                              parts=parts, sgo=donor_t.sgo, hull=_hull(m['size']),
                                              structure=_structure(stem, m, parts), stems=_stems(stem, m)))
            x, _, z = (float(v) for v in o['pos'])
            props.append(swp.Prop(id=int(o['id'], 16), x=x, dy=float(o['dy']), z=z, yaw=_yaw(float(o['yaw_deg'])), template=index[key]))
    fars = _far_groups(table, donors.building.parts[0], donors.building, templates, props)
    return templates, props, fars


def _far_groups(table: dict, base: swp.Part, donor_t: swp.Template, templates: list[swp.Template],
                props: list[swp.Prop]) -> list[swp.Far]:
    """The `far` entries as far groups (templates appended, props' far set in place)."""
    models = table['models']
    building_stems = {t.def_name[:-5] for t in templates}
    at = {p.id: i for i, p in enumerate(props)}
    far_tpl: dict[str, int] = {}
    fars: list[swp.Far] = []
    for g in table.get('far', ()):
        stem = g['model']
        m = models[stem]
        if stem in building_stems:
            raise ValueError(f'far model {stem} is also a building\'s model')
        if (m['mdb'] != f'{stem}.mdb' or m.get('hkt') or m.get('hk_mdb') or m.get('hk_hkt')
                or m.get('lod', '') not in ('', f'{stem}_lod.mdb')):
            raise ValueError(f'far model {stem}: names {m["mdb"]}, {m.get("lod")}, hkt {m.get("hkt")!r} (no collision)')
        if stem not in far_tpl:
            names = [''] * 6
            names[swp.P_MDB], names[swp.P_LOD1] = m['mdb'], m.get('lod', '')
            part = _own(base, names)
            far_tpl[stem] = len(templates)
            templates.append(swp.Template(name=stem, def_name=f'{stem}.mosb', def_type=donor_t.def_type,
                                          durability=donor_t.durability, record=donor_t.record, entry_names=('', '', ''),
                                          entry_c=donor_t.entry_c, parts=(part,), sgo=donor_t.sgo))
        x, _, z = (float(v) for v in g['pos'])
        k = len(fars)
        fars.append(swp.Far(x=x, dy=float(g['dy']), z=z, yaw=_yaw(float(g['yaw_deg'])), template=far_tpl[stem]))
        for mid in g['members']:
            i = at.get(int(mid, 16))
            if i is None:
                raise ValueError(f'far group {g.get("id")}: member {mid} is no object')
            if props[i].far != -1:
                raise ValueError(f'far group {g.get("id")}: member {mid} is in another group')
            props[i] = swp.Prop(**{**props[i].__dict__, 'far': k})
    return fars


def capacity(templates: list[swp.Template], props: list[swp.Prop], fars: list[swp.Far] | tuple = ()) -> list[str]:
    blocks: dict[tuple[int, int], list[swp.Prop]] = {}
    for p in props:
        blocks.setdefault(swp.block_of(p.x, p.z), []).append(p)
    groups: dict[int, list[swp.Prop]] = {}
    for p in props:
        if p.far != -1:
            groups.setdefault(p.far, []).append(p)
    lines = [f'{len(templates)} templates (most {swp.MOST_TEMPLATES}), {len(props)} props (most {swp.MOST_PROPS}), '
             f'{len(blocks)} blocks, {len(fars)} far groups']
    for k, ps in sorted(blocks.items(), key=lambda kv: -len(kv[1])):
        alone = sum(1 for p in ps if p.far == -1)
        lines.append(f'  block {k}: {len(ps)} props, {len({p.template for p in ps})} templates, '
                     f'{len({p.far for p in ps if p.far != -1})} far groups, {alone} props with none (near only)')
    for i, ms in sorted(groups.items()):
        w = math.hypot(max(p.x for p in ms) - min(p.x for p in ms), max(p.z for p in ms) - min(p.z for p in ms))
        if w > WIDE_GROUP_M:
            lines.append(f'  far group {i}: {len(ms)} members over {w:.0f} m (past {WIDE_GROUP_M:.0f}: hands over late)')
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
    templates, props, fars = convert(table, donor(a.game or gamedir.find_or_dev()))
    bad = unanswered(templates, os.path.dirname(os.path.abspath(a.json)))
    for line in bad:
        print('PROBLEM ' + line)
    if bad:
        return 1
    data = swp.write(templates, props, fars)
    os.makedirs(a.out, exist_ok=True)
    path = os.path.join(a.out, f'{a.map}.PROPS')
    with open(path, 'wb') as f:
        f.write(data)
    for line in capacity(templates, props, fars):
        print(line)
    print(f'{path}  {len(data)} bytes')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
