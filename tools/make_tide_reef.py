"""Assemble the offshore reef and its enemy from local EDF6 templates."""
from __future__ import annotations

import json
from pathlib import Path
from tempfile import TemporaryDirectory

import _paths  # noqa: F401
import bigmap
import edf41_maps
import ledger
import make_mushroom_district as inventory
import map_import
import mushroom_map
import obj_model
import rmpa_legacy
import tide_mission as mission
from i18n import tr
from modfiles import sha256

OWNER = 'tide_reef'
MANIFEST = '.edf6vc_tide_reef.json'
DONOR = 'IG_KAIGAN502'


def restrict_to_reef(raw):
    # Use the coast's real ocean, weather and distant scenery, but restrict the
    # playable area to the new shoal. Keep all other map routes and volumes.
    mac = bigmap.Marc.parse(raw)
    layout, _ = rmpa_legacy.decode6(mac.get('map.rmpa'))
    limit, = [s for section in layout['shapes']['list'] for group in section['items']
              for s in group['items'] if group['name']=='move_limit' and s['type']=='Rectangle']
    limit['data'][0]['v0'] = map_import._vec(mission.CENTER)
    limit['data'][0]['v1'] = map_import._vec((mission.HALF[0],map_import.MOVE_LIMIT_Y,mission.HALF[1]))
    mac.put('map.rmpa',rmpa_legacy.encode6(layout))
    return mac.build()


def scene(folder):
    spec = map_import.parse_spec({'name':mission.MAP,'label':mission.TITLE['SC'],'donor':DONOR,
                                  'weathers':[mission.WEATHER.upper()]})
    sc = map_import.scene_of(str(Path(folder)/'reef.glb'), spec, stock_ground=True)
    if not sc.models or any(not len(m.collision) for m in sc.models.values()):
        raise ValueError('reef scenery requires collision geometry')
    # The shoal is walked and swum over: terrain in the draw table and in the collision (city_overlay reads .ground).
    floor, = [p.model for p in sc.placements if p.node=='Reef']
    sc.models[floor].ground = True
    x,y,z = mission.CENTER
    for p in sc.placements:
        p.pos = tuple(a+b for a,b in zip(p.pos,mission.CENTER))
    for name,(sx,sz) in mission.SITES.items():
        target = mission.SITES['inlet' if name=='player' else 'player']
        height = y+(4. if name=='player' else 1.5)
        sc.spawns[name] = ((x+sx,height,z+sz),(x+target[0],height,z+target[1]))
    return sc


def build(root):
    import tide_eel
    folder = obj_model.model_dir(OWNER)
    if not folder:
        print(tr('缺少鸣潮礁模型包，跳过本关。','Thunder Reef model pack missing. Skipping its mission.'))
        return {}
    import edf6native
    if edf6native.lib() is None:
        raise RuntimeError("Thunder Reef requires the native navigation baker (edf6cmpl.dll)")
    sc = scene(folder)
    with TemporaryDirectory(prefix='edf6-reef-') as tmp:
        entry = mushroom_map.build_overlay(root,tmp,sc,lambda s:map_import.rab(s,b''),restrict_to_reef)
        out = Path(tmp)/map_import.MODEL_DIR
        files = map_import.install_files(mission.MAP,entry,str(out),edf41_maps.Archives(root).read)
        files[mission.POINTS] = (out/entry['mission_rmpa']).read_bytes()
    files.update(tide_eel.build(root))
    hashes = {ledger.key(rel):sha256(data) for rel,data in files.items()}
    files[MANIFEST] = json.dumps(hashes,sort_keys=True,separators=(',',':')).encode()
    return files


def installed_signature(root, *, keep_installed_terrain=False):
    return inventory.verify_inventory(root, OWNER, MANIFEST, f'MAP/{mission.MAP}.MAD' if keep_installed_terrain else None)


def install(root, files):
    return inventory.install_inventory(root, files, OWNER, MANIFEST)


def remove(root):
    led = ledger.Ledger(root)
    return led.release(OWNER,sorted(led.owned_by(OWNER)),writer=True)
