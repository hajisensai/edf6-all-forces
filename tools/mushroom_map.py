"""Build a separate Mushroom District map from the player's unmodified high-rise city."""
from __future__ import annotations

import argparse
from dataclasses import replace
import hashlib
import json
from pathlib import Path

import _paths  # noqa: F401
import bigmap
import city_overlay
import edf41_maps
import map_build
import map_import
import mdb
import obj_model

NAME = 'MI_MUSHROOM_DISTRICT'

# Authored colour converted to the stock city's albedo range, and the
# specular_color gain sent to snd_BRDF_Map_Common. The native tile and wall
# maps average approximately 55–92/255; the original painted limestone was 198.
# Each RGB triplet grades just that surface, retaining its texture variation.
SURFACES = {
    'Stipe': ((.48,.47,.48), .12),
    'Gills': ((.45,.45,.46), .09),
    'Rose veil': ((.67,.64,.65), .16),
    'Salmon gills': ((.63,.58,.57), .12),
    'Oyster': ((.64,.64,.63), .21),
    'Claret': ((.77,.72,.74), .25),
    'Vermilion': ((.78,.70,.69), .25),
    'Curtain glass': ((.76,.58,.53), .30),
    'Limestone': ((.50,.49,.49), .15),
    'Pewter': ((.69,.66,.65), .24),
    'Stone skirting': ((.79,.78,.77), .16),
    'Shadow': ((.81,.79,.78), .18),
}


def scenery_model(model, scene, files):
    native = mdb.mdb_read(map_build.model_mdb(model, scene, files))
    for material in native.materials:
        albedo = next(t for t in material.textures if t.kind == 'albedo')
        name = native.textures[albedo.texture].name
        gain = SURFACES[scene.textures[name].source_name][1]
        specular = next(p for p in material.params if p.name == 'specular_color')
        specular.value[:3] = [gain]*3
    return mdb.mdb_write(native)


def scenery_rab(scene):
    import numpy as np
    baked = {}
    for name, texture in scene.textures.items():
        tint = SURFACES[texture.source_name][0]
        rgba = texture.rgba.copy()
        rgba[:,:,:3] = np.rint(rgba[:,:,:3] * tint).astype(np.uint8)
        baked[name] = replace(texture, rgba=rgba)
    return map_import.rab(replace(scene, textures=baked), b'', model_writer=scenery_model)


def load_scene(source):
    layout = json.loads((source / 'map.json').read_text(encoding='utf-8'))
    spec = map_import.parse_spec({k: layout[k] for k in ('name', 'label', 'donor', 'weathers')})
    if spec.name != NAME or spec.donor != 'NW_KOUSOUBLD601':
        raise ValueError('Mushroom District coordinates belong to NW_KOUSOUBLD601')
    sc = map_import.scene_of(str(source / 'district.glb'), spec, stock_ground=True)
    if sc.ground_bodies or any(not len(m.collision) for m in sc.models.values()):
        raise ValueError('each mushroom and the tower must own a collision mesh')
    tower = layout['tower']
    slots = {f'{prefix}_{i:02d}': tuple(p) for prefix, field in
             (('GiantCanopy', 'canopies'), ('Colony', 'colonies')) for i, p in enumerate(layout[field])}
    tower_count = 0
    for pl in sc.placements:
        if pl.node == 'Tower' or pl.node.startswith('TowerGrowth_'):
            pl.pos = tuple(a + b for a, b in zip(pl.pos, tower))
            tower_count += pl.node == 'Tower'
        elif pl.node in slots:
            pl.pos = slots.pop(pl.node)
        else:
            raise ValueError(f'unexpected city overlay model {pl.node}')
    if slots or tower_count != 1:
        raise ValueError(f'incomplete Mushroom District scenery: tower count {tower_count}, unfilled {sorted(slots)}')
    # RMPA facing is a world point. The dormant enemies face the plaza approach while the player looks up the avenue.
    enemy_facing = layout['enemy_facing']
    for name, pos in layout['spawns'].items():
        target = tower if name == 'player' else enemy_facing
        sc.spawns[name] = (tuple(pos), (target[0], pos[1], target[2]))
    return sc


def build(game, model_root):
    """Build only under model_root. Stock weather and navigation are supplied by map_import.install_files."""
    source = obj_model.model_dir('mushroom_district')
    if source is None:
        raise FileNotFoundError('模型包缺少 mushroom_district')
    sc = load_scene(Path(source))
    return build_overlay(game, model_root, sc, scenery_rab)


def build_overlay(game, model_root, sc, make_rab, transform=None, terrain=()):
    """Append scenery, then derive both navigation sizes from the finished map."""
    name = sc.spec.name
    archives = edf41_maps.Archives(str(game))
    read = archives.read
    donor = sc.spec.donor
    if f'{name}.MAC' in archives.at:
        raise ValueError(f'{name} would replace a stock map')
    for w in sc.spec.weathers:
        for ext in ('MAE', 'RAB'):
            archives.fingerprint(f'{donor}_{w}.{ext}')
    for nav in map_import.NAVMESH:
        archives.fingerprint(f'{donor}.{nav}')
    out = Path(model_root) / map_import.MODEL_DIR
    out.mkdir(parents=True, exist_ok=True)
    files = {}

    def save(ext, data):
        file = f'{name}.{ext}'
        (out / file).write_bytes(data)
        files[file] = hashlib.sha256(data).hexdigest()

    tmpl = bigmap.Marc.parse(read(map_build.TEMPLATE_MAC)).get('map.mapb')
    mac_bytes = city_overlay.mac(read(f'{donor}.MAC'), sc, map_import._template_sgo(bigmap.MapB(tmpl)), terrain)
    if transform:
        mac_bytes = transform(mac_bytes)
    mad_bytes = city_overlay.mad(read(f'{donor}.MAD'), sc)
    save('MAC', mac_bytes)
    save('MAD', mad_bytes)
    save('RAB', city_overlay.rab(read(f'{donor}.RAB'), make_rab(sc)))
    import edf6native
    import import_navmesh
    import nvmd
    if edf6native.lib() is not None:
        for suffix, large in (('NAVMESH', False), ('NAVMESH_H', True)):
            tpl = read(f'{donor}.{suffix}.HKT')
            nav = import_navmesh.bake_map(mac_bytes, mad_bytes, large=large)
            hkt_blob = import_navmesh.hkt(tpl, nav)
            nvmd_blob = nvmd.sections(len(nav.sections))
            import_navmesh.verify(hkt_blob)
            nvmd.validate(nvmd_blob, expected_sections=len(nav.sections))
            save(f'{suffix}.HKT', hkt_blob)
            save(f'{suffix}.NVMD', nvmd_blob)
    points = f'{name}.MISSION.RMPA'
    (out / points).write_bytes(map_import.mission_rmpa(sc))
    entry = {'donor': donor, 'weathers': sc.spec.weathers, 'label': sc.spec.label,
             'layout': 'stock-city-overlay', 'overlay_models': sorted(sc.models),
             'files': files, 'player_spawn': 'player', 'spawns': {n: p for n, (p, _) in sc.spawns.items()},
             'mission_rmpa': points, 'render_collision': [m.name for m in sc.models.values() if m.from_render]}
    entries = map_import._index(str(out))
    entries[name] = entry
    (out / map_import.INDEX).write_text(json.dumps({'version': map_import.VERSION, 'maps': entries},
                                                   indent=1, ensure_ascii=False), encoding='utf-8')
    return entry


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--game', required=True)
    parser.add_argument('--out', required=True, help='model pack root')
    args = parser.parse_args()
    build(args.game, args.out)
