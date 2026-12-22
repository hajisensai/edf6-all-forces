"""The test range on a real place's ground, as files for drive.py's --place (put back after the run): streamworld_run.py --place."""
from __future__ import annotations

import os

import building_plan
import gen
import hires_format as hf
import obj_model
import rmpa
import streamworld
import worldbuildings_pack
import worldhires_pack


def on_place(script: bytes, place: str) -> bytes:
    """The range mission's script with the place's map in both calls that name the map."""
    was, now = streamworld.RANGE_PATH.encode(), streamworld.place_path(place).encode()
    for call in (b'PreloadMap(', b'\tMap('):
        if script.count(call + b'"' + was + b'"') != 1:
            raise ValueError(f'the range script does not name {streamworld.RANGE_MAP} once in {call.decode().strip()}...)')
    return script.replace(b'"' + was + b'"', b'"' + now + b'"')


def seated(points: bytes, ground) -> bytes:  # noqa: ANN001 - ground(x, z) -> m above the scene's y 0
    """The range's points (seated on its level apron at y 0) raised by the ground under each; what each faces by as much."""
    return rmpa.moved(points, {p.name: ((p.pos[0], p.pos[1] + ground(p.pos[0], p.pos[2]), p.pos[2]),
                                        (p.face[0], p.face[1] + ground(p.pos[0], p.pos[2]), p.face[2])) for p in rmpa.points(points)})


def scenario(game: str, place: str, work: str) -> list[str]:
    """SRC=DEST for each file: the place's (ground_files), the range mission's script and points on it."""
    files, ground = ground_files(game, place, work)
    mission = gen.mission_dir(game, gen.RANGE_MISSION)
    out = []
    for name, change in (('MISSION.AC', lambda b: on_place(b, place)), ('MISSION.RMPA', lambda b: seated(b, ground))):
        with open(os.path.join(mission, name), 'rb') as f:
            data = change(f.read())
        with open(os.path.join(work, name), 'wb') as f:
            f.write(data)
        out.append(f'{os.path.join(work, name)}=MISSION/EDF6/{gen.RANGE_MISSION}/{name}')
    return files + out


def ground_files(game: str, place: str, work: str):  # noqa: ANN201 - (SRC=DEST list, ground(x, z) -> m above the scene's y 0)
    """SRC=DEST for each file of the place itself: its STREAM, the hi-res and the surface pack, the map packs its woods are in, its
    buildings' packs, PROPS, PACKS and navigation made here as the installer makes them (tools/worldbuildings_pack.py)."""
    folder = obj_model.model_dir(worldhires_pack.MODEL_DIR)
    stream = folder and os.path.join(folder, streamworld.place_map(place) + '.STREAM')
    if not stream or not os.path.isfile(stream):
        raise SystemExit(f'the model pack has no {worldhires_pack.MODEL_DIR}/{streamworld.place_map(place)}.STREAM '
                         '(tools/worldmap_hires.py pack)')
    packed = os.path.join(folder, worldhires_pack.PACK_FILE)
    own = [worldhires_pack.SURFACE_FILE, *sorted(n for n in os.listdir(folder) if worldhires_pack.is_pack_of(n, place.upper()))]
    plans = obj_model.model_dir(worldbuildings_pack.MODEL_DIR)
    plan = plans and os.path.join(plans, streamworld.place_map(place) + building_plan.KIND)
    woods = os.path.join(folder, streamworld.place_map(place) + building_plan.WOODS_KIND)
    if not plan or not os.path.isfile(plan) or not os.path.isfile(woods):
        raise SystemExit(f'the model pack has no buildings or woods of {place} (tools/worldmap_buildings.py pack, then '
                         'tools/worldmap_surface.py woods)')
    gone = [n for n in own if not os.path.isfile(os.path.join(folder, n))]
    if gone:
        raise SystemExit(f'the model pack has no {", ".join(gone)} (tools/worldmap_surface.py woods)')
    with open(stream, 'rb') as f:
        bound = streamworld.parse_place(f.read())
    pack = hf.Pack(packed)
    try:
        g = hf.SiteGround(pack, next(i for i, s in enumerate(pack.sites) if s['id'] == bound.site), bound.e0, bound.n0,
                          (list(bound.col), list(bound.row)))
    finally:
        pack.close()
    if g.hash != bound.data_hash:
        raise SystemExit(f'{stream} is of another {worldhires_pack.PACK_FILE}: pack again (tools/worldmap_hires.py pack)')
    os.makedirs(work, exist_ok=True)
    out = []
    for name, data in worldbuildings_pack.place_files(game, place, plan, woods, folder).items():
        with open(os.path.join(work, name), 'wb') as f:
            f.write(data)
        out.append(f'{os.path.join(work, name)}=MAP/{name}')
    return [f'{packed}={worldhires_pack.PACK_REL}', f'{stream}=MAP/{os.path.basename(stream)}',
            *(f'{os.path.join(folder, n)}={worldhires_pack._rel(n)}' for n in own), *out], lambda x, z: g.height(x, z) - bound.origin_y
