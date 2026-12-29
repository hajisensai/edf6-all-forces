#!/usr/bin/env python3
"""真实建筑轮廓 -> 各地点的建筑数据（开发者工具；docs/notes/streamworld-buildings.md）。

  python -I tools/worldmap_buildings.py fetch PLACE...|all       [--root DIR] [--half M]
  python -I tools/worldmap_buildings.py pack PLACE...|all        [--root DIR] [--osm DIR] [--models DIR] [--out DIR]
  python -I tools/worldmap_buildings.py build PLACE --out DIR    [--source osm|plateau] [--half M] [--game DIR] [--preview DIR] ...
  python -I tools/worldmap_buildings.py sample --out DIR [--game DIR] [--preview DIR]   (实机探针用的 3 座生成楼小包)

fetch：下载 PLATEAU 的 3D Tiles（无贴图 b3dm）到仓库外（默认 D:\\APP\\edf6-models\\worldmap\\buildings\\plateau\\<地点>\\）。
OSM 的建筑轮廓由 tools/worldmap_surface.py fetch 下载（<osm>/<地点>/buildings.json）。请求里只有通用 User-Agent。
pack：轮廓 + 地面滤波后的高度（worldmap_hires 的高度包）+ 水深（同处的地表包）-> 每个地点一份 AF_PLACE_<ID>.BLDG
（pylib/building_plan.py：楼的形状、位置、裙边、远景分组），写进模型包目录 worldmap_buildings 并重写索引。地点取
PLATEAU 还是 OSM 看哪个在方框里更全（plan_of）；一座楼都没有的地点也写一份，带原因。模型不在这里生成：玩家的安装器
按地点生成（tools/worldbuildings_pack.py）。要先跑 tools/worldmap_hires.py pack 和 tools/worldmap_surface.py pack，
之后跑 tools/worldmap_surface.py woods（树要避开这些楼）。
build：一个地点直接生成成品模型包到 --out（看样子、量体积），打印统计并离线校验（每个物件要的资源都能在某个包的
索引里解析到；mdb / hkt 读回核对）。需要玩家游戏目录的 IG_HEIGEN601.MAD（碰撞的 donor，只读 Root.cpk）。
sample：不需要下载数据，用内置的 3 个轮廓（L 形、矩形坡顶、带内院）生成一个小包 EDF6BLDPK_SAMPLE，给
tests/autopilot/streamworld_objects_run.py --pack-dir 用。

下载物一律是不可信数据：只按 JSON / b3dm 格式解析，放在各自的新目录；读它们时用 python -I 运行本脚本。
"""
from __future__ import annotations

import os
import sys

# python -I 不把脚本目录放进 sys.path：补上本仓库 tools/（只此一项，下载目录与当前目录都不进 sys.path）
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import _paths  # noqa: E402,F401  直接运行时补上 PYTHONPATH 的目录

import argparse  # noqa: E402
import copy  # noqa: E402
from concurrent.futures import ThreadPoolExecutor  # noqa: E402
import json  # noqa: E402
import math  # noqa: E402
import re  # noqa: E402
import time  # noqa: E402
import urllib.error  # noqa: E402
import urllib.parse  # noqa: E402
import urllib.request  # noqa: E402
from types import SimpleNamespace  # noqa: E402

import numpy as np  # noqa: E402

import building_footprints as bf  # noqa: E402
import building_gen as bg  # noqa: E402
import building_plan  # noqa: E402
import geoproj  # noqa: E402
import hires_format as hf  # noqa: E402
import streamworld  # noqa: E402
import worldbuildings_pack  # noqa: E402
import worldhires_pack  # noqa: E402
import worldmap  # noqa: E402
import worldsurface as ws  # noqa: E402

DEFAULT_ROOT = r'D:\APP\edf6-models\worldmap\buildings'
OSM_ROOT = r'D:\APP\edf6-models\worldmap\surface\osm'       # tools/worldmap_surface.py fetch
GROUND_DIR = r'D:\APP\edf6-models\worldmap_hires'           # the hi-res and the surface pack
OUT_DIR = r'D:\APP\edf6-models\worldmap_buildings'          # the model pack's folder (tools/worldbuildings_pack.py)
PLATEAU_BUCKET = 'https://gic-plateau-op.s3.ap-northeast-1.amazonaws.com/'
PLATEAU_PREFIX = 'main/data/3d-tiles/bldg/'
PLATEAU = PLATEAU_BUCKET + PLATEAU_PREFIX
UA = 'worldmap-fetch/1 (python-urllib)'          # 通用客户端名，不带任何个人 / 项目信息
HALF_M = 1000.0           # m: a place's buildings stand within this of its origin, at most
FETCHES = 6               # downloads at a time
HALF_STEP, HALF_MIN = 50.0, 200.0
MOST = 2000               # buildings of a place, at most: where the box holds more it is narrowed (the packs' size, 32 mounts)
ABROAD = ('ergchebbi', 'prague')      # places outside Japan: European roofs and walls (building_gen region 'eu')
SAMPLE_PACK = 'EDF6BLDPK_SAMPLE'


def site_of(place: str) -> tuple[hf.SitePlan, float, float]:
    """(站点规划, 地点的站点平面东, 北)：与 tools/worldmap_hires.py 同一投影与站点划分。"""
    places = {pid: (p.lat, p.lon) for pid, p in worldmap.PLACES.items()}
    if place not in places:
        raise SystemExit(f'unknown place {place}')
    for plan in hf.plan_sites(places):
        if any(m.place == place for m in plan.members):
            e, n = geoproj.geo_to_site(*places[place], plan.lat0, plan.lon0)
            return plan, float(e), float(n)
    raise SystemExit(f'{place}: no site')


def _get(url: str, data: bytes | None = None, attempts: int = 4) -> bytes:
    headers = {'User-Agent': UA}
    if data is not None:
        headers['Content-Type'] = 'application/x-www-form-urlencoded'
    err: Exception | None = None
    for k in range(attempts):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, data, headers), timeout=180) as r:
                return r.read()
        except Exception as e:  # noqa: BLE001 - 网络错误重试，最后一次照抛
            if isinstance(e, urllib.error.HTTPError) and e.code in (403, 404):   # 没有这个对象：再问也一样
                raise
            err = e
            print(f'  {url[:80]}: {e}; retry in {5 * 2 ** k} s', flush=True)
            time.sleep(5 * 2 ** k)
    raise RuntimeError(f'{url}: giving up ({err})')


def _prefixes(prefix: str) -> list[str]:
    """PLATEAU 公开桶里 prefix 下的子目录名（S3 ListObjectsV2；只取匹配安全字符的名字）。"""
    page = _get(f'{PLATEAU_BUCKET}?list-type=2&delimiter=/&prefix={urllib.parse.quote(prefix, safe="")}').decode('utf-8')
    if '<IsTruncated>false</IsTruncated>' not in page:
        raise RuntimeError(f'{prefix}: more than one page of folders')
    return [m for m in re.findall(r'<CommonPrefixes><Prefix>' + re.escape(prefix) + r'([0-9A-Za-z_-]+)/</Prefix>', page)]


def plateau_sets() -> list[str]:
    """公开桶里每一套无贴图建筑瓦片（市，或政令市的区）相对 PLATEAU 的目录。"""
    out = []
    for city in _prefixes(PLATEAU_PREFIX):
        subs = _prefixes(f'{PLATEAU_PREFIX}{city}/')
        if 'notexture' in subs:
            out.append(f'{city}/notexture/')
        out += [f'{city}/{w}/notexture/' for w in subs if re.match(r'\d{5}_', w)]
    return out


def _touches(volume: dict, lat: float, lon: float, half: float) -> bool:
    """瓦片的包围体（region：经纬度；box：地心直角坐标的中心加三个半轴）碰不碰地点方框。"""
    import worldmap_bldg_sample
    if 'region' in volume:
        return worldmap_bldg_sample.intersects(volume['region'], lat, lon, half)
    b = np.array(volume['box'], np.float64).reshape(4, 3)
    la, lo, a, e2 = math.radians(lat), math.radians(lon), 6378137.0, 0.00669438002290
    n = a / math.sqrt(1 - e2 * math.sin(la) ** 2)
    d = np.array([n * math.cos(la) * math.cos(lo), n * math.cos(la) * math.sin(lo), n * (1 - e2) * math.sin(la)]) - b[0]
    near = half * math.sqrt(2) + 500.0                       # 方框的角，加上高程（瓦片的高度不在这里算）
    return all(abs(float((d * ax).sum())) <= size * (size + near) for ax in b[1:]
               for size in [float(np.sqrt((ax * ax).sum()))])


def fetch_plateau(root: str, places: list[str], half: float) -> dict[str, list[str]]:
    """各地点方框碰到的瓦片，每套一个子目录；返回 {地点: 取到的套}（空：PLATEAU 公开桶没有这里）。"""
    index = os.path.join(root, 'plateau', '_tilesets')
    os.makedirs(index, exist_ok=True)

    def cached(path: str, url: str) -> bytes:
        if os.path.exists(path):
            with open(path, 'rb') as f:
                return f.read()
        data = _get(url)
        with open(path + '.part', 'wb') as f:
            f.write(data)
        os.replace(path + '.part', path)
        return data

    sets_file = os.path.join(index, 'sets.json')
    listed = json.loads(cached(sets_file, '') if os.path.exists(sets_file)
                        else json.dumps(plateau_sets()))
    with open(sets_file, 'w', encoding='utf-8', newline='\n') as f:
        json.dump(listed, f, indent=1)
    got: dict[str, list[str]] = {p: [] for p in places}
    at = {}
    for p in places:
        plan, ce, cn = site_of(p)
        lat, lon = geoproj.site_to_geo(ce, cn, plan.lat0, plan.lon0)
        at[p] = float(lat), float(lon)
    def name_of(rel: str) -> str:
        return rel.replace('/notexture/', '').replace('/', '_')

    def tileset(rel: str) -> dict | None:
        try:
            return json.loads(cached(os.path.join(index, name_of(rel) + '.json'), PLATEAU + rel + 'tileset.json').decode('utf-8'))
        except urllib.error.HTTPError as e:
            if e.code not in (403, 404):
                raise
            return None
    with ThreadPoolExecutor(FETCHES) as pool:
        tilesets = list(pool.map(tileset, listed))
    for rel, ts in zip(listed, tilesets):
        name = name_of(rel)
        if ts is None:
            print(f'  {rel}: no tileset')
            continue
        for p in places:
            leaves: list[str] = []

            def walk(nd: dict) -> None:
                if not _touches(nd['boundingVolume'], *at[p], half):
                    return
                for c in nd.get('children', []):
                    walk(c)
                uri = nd.get('content', {}).get('uri') or nd.get('content', {}).get('url')
                if uri:
                    if not re.fullmatch(r'[0-9A-Za-z_./-]+\.b3dm', uri) or '..' in uri:
                        raise ValueError(f'{rel}: tile name {uri!r}')
                    leaves.append(uri)

            walk(ts['root'])
            if not leaves:
                continue
            d = os.path.join(root, 'plateau', p, name)
            os.makedirs(d, exist_ok=True)
            with ThreadPoolExecutor(FETCHES) as pool:
                total = sum(pool.map(lambda u: len(cached(os.path.join(d, u.replace('/', '_')), PLATEAU + rel + u)), leaves))   # noqa: B023
            with open(os.path.join(d, 'source.txt'), 'w', encoding='utf-8', newline='\n') as f:
                f.write(f'{PLATEAU}{rel}tileset.json\n{len(leaves)} tiles, {total} bytes, fetched {time.strftime("%Y-%m-%d %H:%M:%S")}\n'
                        '出典：国土交通省 PLATEAUウェブサイト（https://www.mlit.go.jp/plateau/）、公共データ利用規約（第1.0版、CC BY 4.0 互換）\n')
            print(f'  {p}: {rel} {len(leaves)} tiles, {total / 1e6:.1f} MB', flush=True)
            got[p].append(name)
    return got


# ------------------------------------------------------------------------------------------------ reading
def osm_footprints(osm: str, place: str, plan: hf.SitePlan, stats: bf.Stats) -> list[bf.Footprint]:
    with open(os.path.join(osm, place, 'buildings.json'), 'rb') as f:
        doc = json.loads(f.read().decode('utf-8'))
    return bf.from_overpass(doc, plan.lat0, plan.lon0, stats)


def plateau_footprints(root: str, place: str, plan: hf.SitePlan, stats: bf.Stats) -> list[bf.Footprint]:
    import worldmap_bldg_sample
    d = os.path.join(root, 'plateau', place)
    out: list[bf.Footprint] = []
    seen: set[str] = set()
    tiles = [os.path.join(city, fn) for city in sorted(os.listdir(d)) if os.path.isdir(os.path.join(d, city))
             for fn in sorted(os.listdir(os.path.join(d, city))) if fn.endswith('.b3dm')] if os.path.isdir(d) else []
    for fn in tiles:
        with open(os.path.join(d, fn), 'rb') as f:
            res, tile = worldmap_bldg_sample.load_tile(f.read(), plan.lat0, plan.lon0)
        batch = tile['batch']
        hs, fl, ids = batch.get('計測高さ'), batch.get('地上階数'), batch.get('_gml_id')
        for b, parts in res.items():
            key = f'plateau:{ids[b]}' if ids and b < len(ids) and isinstance(ids[b], str) else f'plateau:{fn}:{b}'
            if key in seen:           # a building in two tiles
                continue
            seen.add(key)
            vs, ts, off = [], [], 0
            for v, tri in parts:      # the primitive's vertices this building uses only
                used, local = np.unique(tri, return_inverse=True)
                vs.append(v[used])
                ts.append(local.reshape(-1, 3) + off)
                off += len(used)
            h = hs[b] if hs and b < len(hs) and isinstance(hs[b], (int, float)) else None
            lv = fl[b] if fl and b < len(fl) and isinstance(fl[b], int) and 0 < fl[b] < 200 else None
            fp = bf.from_mesh(key, np.vstack(vs), np.vstack(ts), h, lv, stats)
            if fp is not None:
                if lv is not None and lv >= 4:
                    fp.kind = 'apartments'
                out.append(fp)
    return out


class PlaceGround:
    """The ground the game shows around a place (hires_format.SiteGround), at metres (east, north) of its origin; `bed`: the
    same less the water's depth, what the runtime stands objects on (src/streamworld_surface.h)."""

    def __init__(self, hires: hf.Pack, surface: ws.Pack, place: str, half: float):
        site, self.e0, self.n0 = hf.place_origin(hires, place)
        self.dry = ws.GroundGrid(hf.SiteGround(hires, site, self.e0, self.n0), half)
        n = ws.NEAR_BLOCKS * (ws.NODES - 1)
        depth = np.zeros((n + 1, n + 1), np.uint8)
        for bz in range(ws.NEAR_BLOCKS):
            for bx in range(ws.NEAR_BLOCKS):
                y, x = bz * (ws.NODES - 1), bx * (ws.NODES - 1)
                depth[y:y + ws.NODES, x:x + ws.NODES] = surface.block(place, bx + ws.NEAR_FIRST, bz + ws.NEAR_FIRST).depth
        k = np.arange(-self.dry.n, self.dry.n + 1)
        self.wet = copy.copy(self.dry)
        self.wet.g = self.dry.g - ws.depth_at(SimpleNamespace(depth=depth), k[None, :], k[:, None]) / 65536.0

    def __call__(self, e, n):  # noqa: ANN001, ANN204
        return self.dry.heights(-np.asarray(e, np.float64), np.asarray(n, np.float64))

    def bed(self, e, n):  # noqa: ANN001, ANN201
        return self.wet.heights(-np.asarray(e, np.float64), np.asarray(n, np.float64))


# ------------------------------------------------------------------------------------------------ a place's plan
def _within(fps: list[bf.Footprint], ce: float, cn: float, half: float) -> list[bf.Footprint]:
    return [f for f in fps if abs(f.outer[:, 0].mean() - ce) <= half and abs(f.outer[:, 1].mean() - cn) <= half]


def region_of(place: str) -> str:
    return 'eu' if place in ABROAD else 'jp'


def plan_of(root: str, osm: str, place: str, ground: PlaceGround, source: str | None = None, half: float | None = None,
            most: int = MOST, say=print) -> tuple[building_plan.Plan, list[bf.Footprint], bg.Generator]:  # noqa: ANN001
    """The place's buildings placed on its ground: (the plan, the footprints used, the generator that placed them)."""
    site, ce, cn = site_of(place)
    e0, n0 = hf.grid_origin(ce, cn)
    if (e0, n0) != (ground.e0, ground.n0):
        raise SystemExit(f'{place} has its origin at {(ground.e0, ground.n0)}, not {(e0, n0)}: a pack of another place table')
    found = {}
    if source in (None, 'osm'):
        found['osm'] = _within(osm_footprints(osm, place, site, bf.Stats()), e0, n0, half or HALF_M)
    if source in (None, 'plateau'):
        found['plateau'] = _within(plateau_footprints(root, place, site, bf.Stats()), e0, n0, half or HALF_M)
    # PLATEAU's heights are measured, OSM's mostly guessed: PLATEAU, but where its city's edge runs through the box
    pick = source or ('plateau' if 2 * len(found['plateau']) >= len(found['osm']) and found['plateau'] else 'osm')
    fps, r = found[pick], half or HALF_M
    while half is None and len(fps) > most and r > HALF_MIN:
        r -= HALF_STEP
        fps = _within(fps, e0, n0, r)
    say(f'{place}: ' + ', '.join(f'{k} {len(v)}' for k, v in found.items()) + f' in +-{half or HALF_M:.0f} m; {pick}, '
        f'{len(fps)} in +-{r:.0f} m')
    for f in fps:                                    # 地点坐标：流式地面的世界原点（docs/notes/streamworld-data.md §3）
        f.outer = f.outer - (e0, n0)
        f.holes = [h - (e0, n0) for h in f.holes]
    gen = bg.Generator(place, f'EDF6BLD_{place.upper()}', region_of(place), {'place': place}, ground, far=True, log=say)
    for f in fps:
        gen.add(f)
    why = '' if gen.placed else f'no building outline within {r:.0f} m in OpenStreetMap' + (' or PLATEAU' if source is None else '')
    groups = bg.building_far.groups(gen.placed, bg.block_of, ground.bed)
    return building_plan.Plan(place, pick if gen.placed else '', r, why, gen.placed, groups), fps, gen


def _grounds(models: str) -> tuple[hf.Pack, ws.Pack]:
    with open(os.path.join(models, worldhires_pack.SURFACE_FILE), 'rb') as f:
        return hf.Pack(os.path.join(models, worldhires_pack.PACK_FILE)), ws.Pack(f.read())


def _places(names: list[str]) -> list[str]:
    out = sorted(worldmap.PLACES) if names == ['all'] else names
    for p in out:
        if p not in worldmap.PLACES:
            raise SystemExit(f'unknown place {p}')
    return out


def cmd_pack(a: argparse.Namespace) -> int:
    """The named places' plans anew, the index over all the folder holds."""
    hires, surface = _grounds(a.models)
    os.makedirs(a.out, exist_ok=True)
    try:
        for p in _places(a.places):
            t = time.time()
            plan, _, gen = plan_of(a.root, a.osm, p, PlaceGround(hires, surface, p, HALF_M + 512.0), say=lambda *_: None)
            data = building_plan.dump(plan)
            path = os.path.join(a.out, f'{streamworld.place_map(p)}{building_plan.KIND}')
            with open(path, 'wb') as f:
                f.write(data)
            print(f'  {p}: {len(plan.placed)} buildings ({plan.source or plan.why}), +-{plan.half:.0f} m, {len({q.shape for q in plan.placed})} '
                  f'shapes, {gen.rejected} rejected, {len(plan.groups)} far groups, {len(data) / 1e3:.0f} KB, {time.time() - t:.0f} s',
                  flush=True)
    finally:
        hires.close()
    worldbuildings_pack.write_index(a.out)
    return 0


# ------------------------------------------------------------------------------------------------ commands
def donor(game: str | None) -> bytes:
    import edf41_maps
    import gamedir
    g = game or gamedir.find_or_dev()
    return edf41_maps.Archives(g).read(bg.DONOR_MAD)


def write_result(res: bg.Result, out: str) -> None:
    os.makedirs(out, exist_ok=True)
    for p in res.packs:
        for fn, data in p.files.items():
            with open(os.path.join(out, fn), 'wb') as f:
                f.write(data)
    with open(os.path.join(out, f'{res.site}.buildings.json'), 'wb') as f:
        f.write(res.table_json())


def report(res: bg.Result, out: str) -> int:
    st = res.stats
    print(f'buildings {st["buildings"]} (rejected {st["rejected"]}), distinct shapes {st["shapes"]}, models in packs '
          f'{st["models"]}, packs {st["packs"]}, {st["bytes"] / 1e6:.1f} MB on disk (largest pack {st["pack_mb_max"]:.1f} MB), '
          f'resident {st["resident_bytes"] / 1e6:.1f} MB all packs / {st["resident_mb_max_pack"]:.1f} MB largest, '
          f'{st["triangles"]} triangles')
    if 'err_dist_p50' in st:
        print(f'outline error (Hausdorff) p50 {st["err_dist_p50"]:.2f} / p95 {st["err_dist_p95"]:.2f} / max '
              f'{st["err_dist_max"]:.2f} m, area p95 {100 * st["err_area_p95"]:.1f} %, wall height p95 '
              f'{st["err_height_p95"]:.2f} / max {st["err_height_max"]:.2f} m')
    if 'far_groups' in st:
        print(f'far: {st["far_groups"]} groups, {st["far_models"]} low models, {st["far_bytes"] / 1e6:.1f} MB, '
              f'members at most {st["far_members_max"]}, diagonal at most {st["far_diag_max"]} m '
              f'({st["far_over_diag"]} over {bg.building_far.FAR_DIAG_MAX:.0f} m)')
    problems = bg.validate(res)
    for p in problems[:40]:
        print('  PROBLEM', p)
    print(f'validate: {len(problems)} problems; written to {out}')
    return 1 if problems else 0


def cmd_build(a: argparse.Namespace) -> int:
    hires, surface = _grounds(a.models)
    try:
        plan, fps, gen = plan_of(a.root, a.osm, a.place, PlaceGround(hires, surface, a.place, (a.half or HALF_M) + 512.0), a.source, a.half)
    finally:
        hires.close()
    if not plan.placed:
        print(f'{a.place}: {plan.why}')
        return 0
    t = time.time()
    res = building_plan.build(building_plan.load(building_plan.dump(plan)), donor(a.game))
    errs = np.array(gen.errors)
    print(f'generated in {time.time() - t:.0f} s; outline error (Hausdorff) p50 {np.percentile(errs[:, 0], 50):.2f} / p95 '
          f'{np.percentile(errs[:, 0], 95):.2f} / max {errs[:, 0].max():.2f} m, wall height p95 {np.percentile(errs[:, 2], 95):.2f} m')
    write_result(res, a.out)
    if a.preview:
        import building_preview
        for path in building_preview.write(res, fps, a.preview, a.place):
            print('preview', path)
    return report(res, a.out)


def cmd_sample(a: argparse.Namespace) -> int:
    frame = {'site': 'sample', 'lat0': 0.0, 'lon0': 0.0, 'projection': 'none (built-in footprints)'}
    gen = bg.Generator('sample', SAMPLE_PACK, 'eu', frame, None, donor(a.game), single_pack=True, far=a.far)
    fps = bg.sample_footprints()
    for fp in fps:
        gen.add(fp)
    res = gen.build()
    write_result(res, a.out)
    for stem, m in res.table['models'].items():
        if 'style' not in m:
            print(f'  far model {stem}')
            continue
        print(f'  model {stem}: {m["style"]}, {m["roof"]} roof, {m["size"]} m')
    if a.preview:
        import building_preview
        for path in building_preview.write(res, fps, a.preview, 'sample'):
            print('preview', path)
    return report(res, a.out)


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    f = sub.add_parser('fetch')
    f.add_argument('places', nargs='+')
    f.add_argument('--half', type=float, default=HALF_M)
    pk = sub.add_parser('pack')
    pk.add_argument('places', nargs='+')
    pk.add_argument('--out', default=OUT_DIR)
    bp = sub.add_parser('build')
    bp.add_argument('place')
    bp.add_argument('--source', choices=('osm', 'plateau'))
    bp.add_argument('--out', required=True)
    bp.add_argument('--half', type=float)
    bp.add_argument('--game')
    bp.add_argument('--preview')
    for q in (f, pk, bp):
        q.add_argument('--root', default=DEFAULT_ROOT)
    for q in (pk, bp):
        q.add_argument('--osm', default=OSM_ROOT)
        q.add_argument('--models', default=GROUND_DIR, help='the folder of the hi-res and the surface pack')
    sp = sub.add_parser('sample')
    sp.add_argument('--out', required=True)
    sp.add_argument('--game')
    sp.add_argument('--preview')
    sp.add_argument('--far', action='store_true')
    a = ap.parse_args(argv)
    if a.cmd == 'fetch':
        got = fetch_plateau(a.root, _places(a.places), a.half)
        print('no PLATEAU tiles: ' + ' '.join(p for p, sets in got.items() if not sets))
        return 0
    return {'build': cmd_build, 'pack': cmd_pack, 'sample': cmd_sample}[a.cmd](a)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
