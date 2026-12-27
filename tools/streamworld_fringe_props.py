"""One shared library of destructible suburban props for extended maps.

No map is stamped with the sample placements used to cook the meshes.  The
runtime fills sparse buckets from the common landscape and this template-only
SWPR.  A model has a separate visual-only distant counterpart and a near
preload with real collision, broken pieces and, on larger houses, storeys.
"""
from __future__ import annotations

import dataclasses
from pathlib import Path

import _paths  # noqa: F401
import numpy as np

import building_gen as bg
import building_hk
import edf41_maps
import hkcms_build
import map_pack_index
import streamworld_props as swp
import streamworld_props_buildings as buildings
import worldsurface_trees as trees

PROPS = 'AF_FRINGE.PROPS'
HOUSES = 'AF_FRINGE_HOUSES'
TREES = 'AF_FRINGE_TREES'
DISTANT = 'AF_FRINGE_DISTANT'
# Lot use, half spans, wall height, roof, rise, facade, tint, roofing.
# In metres.  Even the largest roof stays inside a 14-metre corner radius.
PLANS = (
    ('house', 5, 4, 6.5, 'gabled', 2.0, 'house', 0, 'roof_red'),
    ('house', 7, 5, 6.5, 'hipped', 2.5, 'house', 2, 'roof_grey'),
    ('house', 8, 6, 9.5, 'flat', 0.0, 'apartment', 1, 'roof_flat'),
    ('house', 6, 5, 6.5, 'gabled', 1.5, 'house', 1, 'roof_grey'),
    ('shop', 9, 7, 4.0, 'flat', 0.0, 'industrial', 2, 'roof_flat'),
    ('shop', 7, 6, 13.0, 'flat', 0.0, 'office', 0, 'roof_flat'),
    ('shop', 10, 8, 10.0, 'flat', 0.0, 'office', 1, 'roof_flat'),
    ('farm', 9, 5, 4.0, 'gabled', 2.0, 'industrial', 1, 'roof_red'),
    ('farm', 6, 5, 4.0, 'hipped', 1.5, 'house', 0, 'roof_grey'),
)


def _catalog(mad: bytes) -> tuple[dict[str, bytes], dict, list[str]]:
    gen = bg.Generator('fringe', HOUSES, 'jp', {}, donor_mad=mad, single_pack=True, log=lambda _: None)
    names = []
    for i, (use, a, b, wall, roof, rise, style, tint, tex) in enumerate(PLANS):
        name = f'{use}_{i:02d}'
        shape = bg.Shape((((-a, -b), (a, -b), (a, b), (-a, b)),), 1., wall, roof, rise, style, tint, 3., tex)
        gen.placed.append(bg.Placed(name, shape, np.array([-32. * i, 32.]), 0., 0., shape.area(), wall + rise, 0.))
    result = gen.build()
    files = {name: blob for p in result.packs for name, blob in p.files.items()}
    table = result.table
    objects = table['blocks'][0]['objects']
    shapes = {p.source: p.shape for p in gen.placed}
    distant = []
    for index, o in enumerate(objects):
        names.append(o['source'])
        distant.append((f'aff_view_{index:02d}', bg.model_parts(shapes[o['source']], lod=True)))

    # Independent stems: a real-place tree pack can be installed at the
    # same time. Mesh, trunk radius and flying debris share the same kind.
    near, bodies, fragments = [], [], []
    for k, (_, radius, _, _) in enumerate(trees.SIZES):
        stem = f'aff_tree_{k:02d}'
        ps = building_hk.part_stem(stem, 0)
        near.append((ps, list(trees.tree_parts(k, True))))
        bodies.append(hkcms_build.Body(f'{ps}.{ps}', bg.collision_triangles([trees.trunk(k)])))
        fragments.append(trees._debris(k, 0, stem=stem))
        distant.append((f'aff_view_{len(names):02d}', list(trees.tree_parts(k, False))))
        table['models'][stem] = dict(pack=TREES, lod='', structure=None, size=trees.size_of(k, 0), small=True,
                                     trunks=[[0., 0., radius]],
                                     parts=[dict(mdb=f'{ps}.mdb', hkt=f'{ps}.hkt', hk_mdb=f'{ps}_hk.mdb', hk_hkt=f'{ps}_hk.hkt')])
        names.append(f'tree_{k:02d}')
        objects.append(dict(model=stem, id=f'{len(names):016x}', durability=trees.durability(k),
                            pos=[32. * len(names), 0., 32.], yaw_deg=0., dy=0.))
    files.update(bg.pack_files(TREES, near, bodies, fragments, mad, trees.texture_dds)[0])

    def texture(tex: str) -> bytes:
        return trees.texture_dds(tex) if tex in trees.COLOURS else bg.texture_dds(tex)

    files.update(bg.pack_files(DISTANT, distant, [], [], mad, texture)[0])
    table['far'] = []
    for o, (stem, _) in zip(objects, distant):
        table['models'][stem] = dict(pack=DISTANT, mdb=f'{stem}.mdb')
        table['far'].append(dict(model=stem, pos=o['pos'], yaw_deg=0., dy=0., members=[o['id']]))
    return files, table, names


def build_from(mad: bytes, mac: bytes) -> dict[str, bytes]:
    """Inputs are the unmodified IG_HEIGEN601.MAD and NW_KITAGUNICITY.MAC."""
    files, table, names = _catalog(mad)
    templates, props, fars = buildings.convert(table, buildings.donors_of(mac))
    if len(props) != len(names) or len(fars) != len(names) or len(templates) != 2 * len(names):
        raise ValueError('Fringe model coverage differs from the shared template list')
    ordered = []
    for name, p in zip(names, props):
        near = templates[p.template]
        far = templates[fars[p.far].template]
        ordered.extend((dataclasses.replace(near, name=name), dataclasses.replace(far, name=f'far_{name}')))
    answers = set()
    for name, data in files.items():
        if not name.endswith('.IDX'):
            continue
        for kind, n in map_pack_index.read(data):
            key = (kind, map_pack_index.fold(n))
            if key in answers:
                raise ValueError(f'Fringe model is in two packs: {key}')
            answers.add(key)
    for template in ordered:
        for kind, resources in swp.resources(template).items():
            for n in resources:
                if (kind, map_pack_index.fold(n)) not in answers:
                    raise ValueError(f'Fringe resource is missing: {kind} {n}')
    files[PROPS] = swp.write(ordered, [])
    return files


def build(game_root: str | Path) -> dict[str, bytes]:
    """Flat MAP file names, without side effects or reads from existing profiles."""
    stock = edf41_maps.Archives(str(game_root))
    return build_from(stock.read(bg.DONOR_MAD), stock.read(f'{buildings.DONOR_MAP}.MAC'))
