"""Developer tool: what covers the ground of the mission places (docs/notes/streamworld-data.md section 10): the land cover, the
imagery's colours, water, roads and woods, packed for the game's streamed world.

  python -B tools/worldmap_surface.py fetch PLACE ... | all        ESA WorldCover (byte ranges of its COGs) and OpenStreetMap
                                                               roads, water and building outlines round each place
  python -B tools/worldmap_surface.py pack PLACE ... | all          every place in one file beside the hi-res pack (SURFACE_FILE)
  python -B tools/worldmap_surface.py woods PLACE ... | all         their woods (AF_PLACE_<ID>.WOODS, the tree packs), clear of the
                                                               buildings of tools/worldmap_buildings.py pack (which reads the
                                                               surface pack: pack, that tool's pack, then this), the index anew
  python -B tools/worldmap_surface.py preview PLACE ... --out DIR  PNGs of what the game would draw (pylib/worldsurface_preview.py)

Sources (no account, no key; licences in docs/notes/streamworld-data.md section 6):
  ESA WorldCover 10 m 2021 v200   https://esa-worldcover.s3.eu-central-1.amazonaws.com/ (CC BY 4.0)
  OpenStreetMap                   https://overpass-api.de/api/interpreter (ODbL 1.0)
Downloads and products live OUTSIDE the repository. Everything downloaded is untrusted data: read as a raster or as JSON,
nothing else. Requests carry a generic client name only.
"""
from __future__ import annotations

import argparse
import json
import math
import os
import sys
import time
import urllib.parse

import numpy as np

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import building_gen as bg  # noqa: E402
import building_plan  # noqa: E402
import geoproj  # noqa: E402
import hires_format as hf  # noqa: E402
import worldmap  # noqa: E402
import worldmap_buildings as wb  # noqa: E402
import streamworld  # noqa: E402
import worldhires_pack as wp  # noqa: E402
import worldmap_hires as wh  # noqa: E402
import worldsurface as ws  # noqa: E402
import worldsurface_trees as wt  # noqa: E402

DEFAULT_ROOT = r'D:\APP\edf6-models\worldmap\surface'
MODEL_DIR = r'D:\APP\edf6-models\worldmap_hires'      # the model pack's folder (tools/worldhires_pack.py)
COVER_URL = ('https://esa-worldcover.s3.eu-central-1.amazonaws.com/v200/2021/map/'
             'ESA_WorldCover_10m_2021_v200_{ns}{lat:02d}{ew}{lon:03d}_Map.tif')
ROAD_KINDS = ('motorway', 'trunk', 'primary', 'secondary', 'tertiary', 'unclassified', 'residential', 'living_street',
              'motorway_link', 'trunk_link', 'primary_link', 'secondary_link', 'tertiary_link', 'pedestrian', 'track')
ROADS_HALF = 6272.0           # m: the near blocks and a road's width over
OUTLINES_HALF = 2560.0        # m: the woods' square and a little over
OVERPASS_REST = 6.0           # s between two queries (one client, politely)
FAR_HALF = 24576


def queries(place: str) -> dict[str, str]:
    def bb(half: float) -> str:
        return ','.join(f'{v:.6f}' for v in wb.bbox(place, half))
    near, small = bb(ROADS_HALF), bb(OUTLINES_HALF)
    head = '[out:json][timeout:180];'
    return {
        'roads': f'{head}way["highway"~"^({"|".join(ROAD_KINDS)})$"]({near});out geom;',
        'water': (f'{head}(way["natural"="water"]({near});relation["natural"="water"]({near});'
                  f'way["waterway"~"^(river|canal|stream|riverbank)$"]({near});way["natural"="coastline"]({near}););out geom;'),
        'buildings': f'{head}(way["building"]({small});relation["building"]({small}););out geom;',
    }


def fetch_osm(root: str, place: str) -> None:
    d = os.path.join(root, 'osm', place)
    os.makedirs(d, exist_ok=True)
    for name, q in queries(place).items():
        path, note = os.path.join(d, name + '.json'), os.path.join(d, name + '.query.txt')
        if os.path.isfile(path) and os.path.isfile(note) and q in open(note, encoding='utf-8').read():
            continue
        t = time.time()
        raw = wb._get(wb.OVERPASS, ('data=' + urllib.parse.quote(q)).encode())
        doc = json.loads(raw)                     # JSON or nothing is kept
        if doc.get('remark'):                     # the server ran out of time or memory: half an answer
            raise RuntimeError(f'{place} {name}: {doc["remark"]}')
        with open(path + '.part', 'wb') as f:
            f.write(raw)
        os.replace(path + '.part', path)
        with open(note, 'w', encoding='utf-8', newline='\n') as f:
            f.write(f'{wb.OVERPASS}\n{q}\nfetched {time.strftime("%Y-%m-%d %H:%M:%S")} {len(raw)} bytes\n'
                    'data (c) OpenStreetMap contributors, ODbL 1.0\n')
        print(f'  {place} {name}: {len(doc["elements"])} elements, {len(raw) / 1e6:.1f} MB, {time.time() - t:.0f} s', flush=True)
        time.sleep(OVERPASS_REST)


def cover_tile(lat: float, lon: float) -> tuple[int, int]:
    return 3 * math.floor(lat / 3), 3 * math.floor(lon / 3)


def cover_url(lat: int, lon: int) -> str:
    return COVER_URL.format(ns='N' if lat >= 0 else 'S', lat=abs(lat), ew='E' if lon >= 0 else 'W', lon=abs(lon))


def fetch_cover(root: str, net: wh.Net, place: str) -> str:
    """cover/<place>.npz: the classes on the raster's own grid over the far square: a (rows, cols) u8, its first pixel
    centre (lat, lon) and step (degrees). A tile the server does not have is open sea: class 0."""
    path = os.path.join(root, 'cover', place + '.npz')
    if os.path.isfile(path):
        return path
    os.makedirs(os.path.dirname(path), exist_ok=True)
    s, w, n, e = wb.bbox(place, FAR_HALF + 256.0)
    step = 1.0 / 12000.0
    r0, r1 = math.floor((90.0 - n) / step), math.ceil((90.0 - s) / step) + 1
    c0, c1 = math.floor((w + 180.0) / step), math.ceil((e + 180.0) / step) + 1
    a = np.zeros((r1 - r0, c1 - c0), np.uint8)
    t = time.time()
    used = []
    for la in range(cover_tile(s, w)[0], cover_tile(n, e)[0] + 1, 3):
        for lo in range(cover_tile(s, w)[1], cover_tile(n, e)[1] + 1, 3):
            url = cover_url(la, lo)
            try:
                tile = wh.Remote(net, url)
            except wh.NotFound:
                used.append(f'{url} (no such tile: sea)')
                continue
            tf = tile.tiff
            if (tf.width, tf.height) != (36000, 36000) or abs(tf.scale[0] - step) > 1e-12 or tf.bits != 8:
                raise RuntimeError(f'{url}: not the 36000 x 36000 class raster')
            tr0, tc0 = round((90.0 - (la + 3)) / step), round((lo + 180.0) / step)
            y0, y1, x0, x1 = max(r0, tr0), min(r1, tr0 + 36000), max(c0, tc0), min(c1, tc0 + 36000)
            if y0 >= y1 or x0 >= x1:
                continue
            got = tile.read(x0 - tc0, y0 - tr0, x1 - tc0, y1 - tr0)
            a[y0 - r0:y1 - r0, x0 - c0:x1 - c0] = got.reshape(y1 - y0, x1 - x0)
            used.append(url)
    np.savez_compressed(path + '.part.npz', a=a, lat=90.0 - (r0 + 0.5) * step, lon=-180.0 + (c0 + 0.5) * step, step=step)
    os.replace(path + '.part.npz', path)
    with open(path[:-4] + '.source.txt', 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(used) + '\n(c) ESA WorldCover project 2021 / Contains modified Copernicus Sentinel data (2021) '
                                  'processed by ESA WorldCover consortium, CC BY 4.0\n')
    print(f'  {place} cover: {a.shape}, classes {sorted(set(np.unique(a).tolist()))}, {time.time() - t:.0f} s', flush=True)
    return path


# --------------------------------------------------------------------------------------------------------- the products
CREDIT = (
    '(c) ESA WorldCover project 2021 / Contains modified Copernicus Sentinel data (2021) processed by ESA WorldCover '
    'consortium (ESA WorldCover 10 m 2021 v200, https://doi.org/10.5281/zenodo.7254221), CC BY 4.0, altered: resampled and '
    'reclassed. (c) OpenStreetMap contributors, ODbL 1.0 (https://www.openstreetmap.org/copyright): roads, water. '
    'Colours: contains modified Copernicus Sentinel data (Sentinel-2 L2A, ESA / European Union).')


def site_imagery(pack: hf.Pack, place: str) -> ws.Imagery:
    """The whole site's imagery out of the hi-res pack."""
    import io

    from PIL import Image
    k = pack.places[place]['site']
    s = pack.sites[k]
    side = s['block_m'] // s['img_m']
    out = np.zeros((s['ny'] * side, s['nx'] * side, 3), np.uint8)
    for by in range(s['ny']):
        for bx in range(s['nx']):
            raw = pack.image(k, bx, by)
            if raw is None:
                raise ValueError(f'{place}: the site has no image ({bx}, {by})')
            out[by * side:(by + 1) * side, bx * side:(bx + 1) * side] = np.asarray(Image.open(io.BytesIO(raw)).convert('RGB'))
    return ws.Imagery(out, s['e_min'], s['n_min'] + s['ny'] * s['block_m'], s['img_m'])


def inputs(root: str, pack: hf.Pack, place: str) -> ws.Inputs:
    site, e0, n0 = hf.place_origin(pack, place)
    s = pack.sites[site]
    lat0, lon0 = s['lat0'], s['lon0']
    with np.load(os.path.join(root, 'cover', place + '.npz')) as z:
        cover = ws.Cover(z['a'], float(z['lat']), float(z['lon']), float(z['step']))

    def doc(name: str) -> dict:
        with open(os.path.join(root, 'osm', place, name + '.json'), encoding='utf-8') as f:
            return json.load(f)
    water, rivers = ws.read_water(doc('water'), lat0, lon0, e0, n0)
    return ws.Inputs(lat0, lon0, e0, n0, cover, site_imagery(pack, place), ws.read_roads(doc('roads'), lat0, lon0, e0, n0),
                     water, rivers, ws.read_outlines(doc('buildings'), lat0, lon0, e0, n0))


def fetched(root: str, place: str) -> bool:
    return os.path.isfile(os.path.join(root, 'cover', place + '.npz')) and all(
        os.path.isfile(os.path.join(root, 'osm', place, n + '.json')) for n in ('roads', 'water', 'buildings'))


def places_of(names: list[str]) -> list[str]:
    known = wh.place_table()
    out = sorted(known) if names == ['all'] else names
    for p in out:
        if p not in known:
            raise SystemExit(f'unknown place {p}')
    return out


def cmd_fetch(a: argparse.Namespace) -> int:
    net = wh.Net(a.root)
    failed = []
    for p in places_of(a.places):
        try:
            fetch_cover(a.root, net, p)
            fetch_osm(a.root, p)
        except (RuntimeError, ValueError, OSError) as e:   # the next place; said again at the end
            print(f'  {p}: FAILED {e}', flush=True)
            failed.append(p)
    print(f'fetched, {net.bytes_down / 1e6:.1f} MB of WorldCover; failed: {failed or "none"}')
    return 1 if failed else 0


def woods_of(inp: ws.Inputs, s: ws.Surface, pack: hf.Pack, place: str, plans: str) -> tuple[list[ws.Tree], ws.GroundGrid]:
    """The trees, off the mapped buildings and off the ones the place gets (`plans`: the folder of its BLDG)."""
    site, e0, n0 = hf.place_origin(pack, place)
    ground = ws.GroundGrid(hf.SiteGround(pack, site, e0, n0), ws.WOODS_HALF + 64.0)
    with open(os.path.join(plans, f'{streamworld.place_map(place)}{building_plan.KIND}'), 'rb') as f:
        plan = building_plan.load(f.read())
    return ws.woods(s, [*inp.buildings, *(building_plan.outline(q) for q in plan.placed)], ground), ground


def _put(folder: str, files: dict[str, bytes]) -> None:
    for n, data in files.items():
        with open(os.path.join(folder, n), 'wb') as f:
            f.write(data)


def _ready(a: argparse.Namespace) -> list[str]:
    places = places_of(a.places)
    late = [p for p in places if not fetched(a.root, p)]
    if late:
        raise SystemExit(f'not fetched: {" ".join(late)}')
    return places


def cmd_pack(a: argparse.Namespace) -> int:
    """The surface pack of the named places alone."""
    hires = hf.Pack(os.path.join(a.models, wp.PACK_FILE))
    held = {}
    try:
        for p in _ready(a):
            s = ws.build(inputs(a.root, hires, p))
            held[p] = (ws.Surface(s.e0, s.n0, *([None] * 6)), ws.blobs(s))
            print(f'  {p}', flush=True)
        _put(a.models, {wp.SURFACE_FILE: ws.pack(held, CREDIT)})
    finally:
        hires.close()
    wp.write_index(a.models)
    return 0


def cmd_woods(a: argparse.Namespace) -> int:
    """The named places' woods anew. Their files of an earlier run go first, and so do those of a place there is no terrain of,
    so the folder never holds two runs' of one place."""
    places = _ready(a)
    donor_mad = wb.donor(a.game)
    for n in os.listdir(a.models):
        if wp.is_woods(n) and (any(wp.is_woods_of(n, p) for p in places) or not any(
                wp.is_woods_of(n, p) and os.path.isfile(os.path.join(a.models, f'{streamworld.place_map(p)}.STREAM'))
                for p in worldmap.PLACES)):
            os.remove(os.path.join(a.models, n))
    hires, surface = wb._grounds(a.models)
    near = wt.trees_pack(donor_mad)
    _put(a.models, near.files)
    try:
        for p in places:
            t0 = time.monotonic()
            inp = inputs(a.root, hires, p)
            trees, ground = woods_of(inp, ws.build(inp), hires, p, a.plans)
            wet = wb.PlaceGround(hires, surface, p, ws.WOODS_HALF + 64.0).wet
            packs, table = wt.place_woods(p, trees, ground, donor_mad, wet)
            bad = bg.validate(bg.Result(p, {}, [near, *packs], table, [], {}))
            if bad:
                raise SystemExit(f'{p}: ' + '; '.join(bad[:5]))
            for k in packs:
                _put(a.models, k.files)
            _put(a.models, {f'{streamworld.place_map(p)}{building_plan.WOODS_KIND}': building_plan.dump_woods(table)})
            print(f'  {p}: {len(trees)} trees and clumps, {len(table["far"])} far groups, {len(packs)} far packs '
                  f'{sum(len(d) for k in packs for d in k.files.values()) / 1e6:.1f} MB, {time.monotonic() - t0:.0f} s', flush=True)
    finally:
        hires.close()
    wp.write_index(a.models)
    print(f'{a.models}: {len(places)} places')
    return 0


def cmd_preview(a: argparse.Namespace) -> int:
    import worldsurface_preview as wv
    hires = hf.Pack(os.path.join(a.models, wp.PACK_FILE))
    os.makedirs(a.out, exist_ok=True)
    try:
        for p in places_of(a.places):
            inp = inputs(a.root, hires, p)
            s = ws.build(inp)
            trees, ground = woods_of(inp, s, hires, p, a.plans)
            for path in wv.write(p, s, inp, trees, ground, a.models, a.check, a.out):
                print(path, flush=True)
    finally:
        hires.close()
    return 0


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--root', default=DEFAULT_ROOT)
    sub = ap.add_subparsers(dest='cmd', required=True)
    f = sub.add_parser('fetch')
    f.add_argument('places', nargs='+')
    f.set_defaults(run=cmd_fetch)
    k = sub.add_parser('pack')
    k.add_argument('places', nargs='+')
    k.add_argument('--models', default=MODEL_DIR)
    k.set_defaults(run=cmd_pack)
    w = sub.add_parser('woods')
    w.add_argument('places', nargs='+')
    w.add_argument('--models', default=MODEL_DIR)
    w.add_argument('--game')
    w.set_defaults(run=cmd_woods)
    v = sub.add_parser('preview')
    v.add_argument('places', nargs='+')
    v.add_argument('--models', default=MODEL_DIR)
    v.add_argument('--check', default=os.path.join(_paths.ROOT, 'build', 'streamworld_surface_check.exe'))
    v.add_argument('--out', required=True)
    v.set_defaults(run=cmd_preview)
    for q in (w, v):
        q.add_argument('--plans', default=wb.OUT_DIR, help='the folder of the places\' BLDG')
    a = ap.parse_args(argv)
    return a.run(a)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
