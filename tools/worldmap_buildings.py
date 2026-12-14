#!/usr/bin/env python3
"""真实建筑轮廓 -> 游戏能按需挂载的建筑模型包（安装期生成器；docs/streamworld-buildings.md）。

  python -I tools/worldmap_buildings.py fetch osm PLACE        [--root DIR] [--half M]
  python -I tools/worldmap_buildings.py fetch plateau PLACE    [--root DIR] [--half M] [--ward URL]
  python -I tools/worldmap_buildings.py build PLACE --source osm|plateau --out DIR [--root DIR] [--half M]
                                              [--game DIR] [--hires FILE] [--preview DIR]
  python -I tools/worldmap_buildings.py sample --out DIR [--game DIR] [--preview DIR]   (实机探针用的 3 座生成楼小包)

fetch：下载建筑轮廓原始数据到仓库外（默认 D:\\APP\\edf6-models\\worldmap\\buildings\\<源>\\<地点>\\）。OSM 走 Overpass
（建筑 way + relation，out geom），PLATEAU 走 3D Tiles（无贴图 b3dm）。请求里只有通用 User-Agent。
build：读原始数据 -> pylib/building_footprints.py 得轮廓 -> pylib/building_gen.py 生成模型、切包、写站点物件表，
打印统计并离线校验（每个物件要的资源都能在某个包的索引里解析到；mdb / hkt 读回核对）。需要玩家游戏目录的
IG_HEIGEN601.MAD（碰撞的 donor，只读 Root.cpk）。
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
import json  # noqa: E402
import math  # noqa: E402
import time  # noqa: E402
import urllib.parse  # noqa: E402
import urllib.request  # noqa: E402

import numpy as np  # noqa: E402

import building_footprints as bf  # noqa: E402
import building_gen as bg  # noqa: E402
import geoproj  # noqa: E402
import hires_format as hf  # noqa: E402
import worldmap  # noqa: E402

DEFAULT_ROOT = r'D:\APP\edf6-models\worldmap\buildings'
OVERPASS = 'https://overpass-api.de/api/interpreter'
PLATEAU = 'https://gic-plateau-op.s3.ap-northeast-1.amazonaws.com/main/data/3d-tiles/bldg/'
DEFAULT_WARD = {'sakae': '23100_nagoya/23106_naka-ku/notexture/'}
UA = 'worldmap-fetch/1 (python-urllib)'          # 通用客户端名，不带任何个人 / 项目信息
HALF_M = 1000.0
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
            err = e
            print(f'  {url[:80]}: {e}; retry in {5 * 2 ** k} s', flush=True)
            time.sleep(5 * 2 ** k)
    raise RuntimeError(f'{url}: giving up ({err})')


def bbox(place: str, half: float) -> tuple[float, float, float, float]:
    """(south, west, north, east) 度：地点周围 2*half 米见方（站点投影下的方框外接）。"""
    plan, ce, cn = site_of(place)
    es = [ce - half, ce + half, ce - half, ce + half]
    ns = [cn - half, cn - half, cn + half, cn + half]
    lat, lon = geoproj.site_to_geo(es, ns, plan.lat0, plan.lon0)
    return float(min(lat)), float(min(lon)), float(max(lat)), float(max(lon))


def fetch_osm(root: str, place: str, half: float) -> str:
    d = os.path.join(root, 'osm', place)
    os.makedirs(d, exist_ok=True)
    path = os.path.join(d, 'overpass.json')
    s, w, n, e = bbox(place, half)
    bb = f'{s:.6f},{w:.6f},{n:.6f},{e:.6f}'
    q = f'[out:json][timeout:180];(way["building"]({bb});relation["building"]({bb}););out geom;'
    raw = _get(OVERPASS, ('data=' + urllib.parse.quote(q)).encode())
    json.loads(raw)                                  # 只认 JSON：不是就不落盘
    with open(path + '.part', 'wb') as f:
        f.write(raw)
    os.replace(path + '.part', path)
    with open(os.path.join(d, 'query.txt'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(f'{OVERPASS}\n{q}\nfetched {time.strftime("%Y-%m-%d %H:%M:%S")} {len(raw)} bytes\n'
                'data (c) OpenStreetMap contributors, ODbL 1.0\n')
    print(f'{path}: {len(raw)} bytes')
    return path


def fetch_plateau(root: str, place: str, half: float, ward: str | None) -> str:
    import worldmap_bldg_sample as ws
    plan, ce, cn = site_of(place)
    lat, lon = geoproj.site_to_geo(ce, cn, plan.lat0, plan.lon0)
    base = PLATEAU + (ward or DEFAULT_WARD[place])
    d = os.path.join(root, 'plateau', place)
    os.makedirs(d, exist_ok=True)

    def get(rel: str) -> bytes:
        path = os.path.join(d, rel.replace('/', '_'))
        if os.path.exists(path):
            with open(path, 'rb') as f:
                return f.read()
        data = _get(base + rel)
        with open(path + '.part', 'wb') as f:
            f.write(data)
        os.replace(path + '.part', path)
        return data

    ts = json.loads(get('tileset.json').decode('utf-8'))
    leaves: list[str] = []

    def walk(nd: dict) -> None:
        for c in nd.get('children', []):
            walk(c)
        if 'content' in nd and ws.intersects(nd['boundingVolume']['region'], float(lat), float(lon), half):
            leaves.append(nd['content']['uri'])

    walk(ts['root'])
    total = 0
    for k, uri in enumerate(leaves):
        total += len(get(uri))
        if k % 10 == 0:
            print(f'  {k + 1}/{len(leaves)} tiles, {total / 1e6:.1f} MB', flush=True)
    with open(os.path.join(d, 'source.txt'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(f'{base}tileset.json\n{len(leaves)} tiles, {total} bytes, fetched {time.strftime("%Y-%m-%d %H:%M:%S")}\n'
                '出典：国土交通省 PLATEAU（3D 都市モデル）、政府標準利用規約 2.0（CC BY 4.0 互換）\n')
    print(f'{d}: {len(leaves)} tiles, {total} bytes')
    return d


# ------------------------------------------------------------------------------------------------ reading
def osm_footprints(root: str, place: str, plan: hf.SitePlan, stats: bf.Stats) -> list[bf.Footprint]:
    path = os.path.join(root, 'osm', place, 'overpass.json')
    with open(path, 'rb') as f:
        doc = json.loads(f.read().decode('utf-8'))
    return bf.from_overpass(doc, plan.lat0, plan.lon0, stats)


def plateau_footprints(root: str, place: str, plan: hf.SitePlan, stats: bf.Stats) -> list[bf.Footprint]:
    import worldmap_bldg_sample as ws
    d = os.path.join(root, 'plateau', place)
    out: list[bf.Footprint] = []
    seen: set[str] = set()
    for fn in sorted(os.listdir(d)):
        if not fn.endswith('.b3dm'):
            continue
        with open(os.path.join(d, fn), 'rb') as f:
            res, tile = ws.load_tile(f.read(), plan.lat0, plan.lon0)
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


class HiresGround:
    """Terrain heights in the site frame from the hi-res pack (tools/worldmap_hires.py): bilinear on its 32 m nodes."""

    def __init__(self, path: str, plan: hf.SitePlan):
        self.pack = hf.Pack(path)
        ids = [s['id'] for s in self.pack.sites]
        if plan.id not in ids:
            raise SystemExit(f'{path}: no site {plan.id}')
        self.site = ids.index(plan.id)
        self.s = self.pack.sites[self.site]
        self.cache: dict[tuple[int, int], np.ndarray | None] = {}

    def _node(self, gc: int, gr: int) -> float:
        bx, by = gc // hf.BLOCK_CELLS, gr // hf.BLOCK_CELLS
        if (bx, by) not in self.cache:
            ok = 0 <= bx < self.s['nx'] and 0 <= by < self.s['ny']
            q = self.pack.heights(self.site, bx, by) if ok else None
            self.cache[(bx, by)] = None if q is None else hf.dequantize_height(q)
        h = self.cache[(bx, by)]
        if h is None:
            raise ValueError('no hi-res heights there')
        return float(h[gr - by * hf.BLOCK_CELLS + 1, gc - bx * hf.BLOCK_CELLS + 1])

    def __call__(self, e, n):  # noqa: ANN001, ANN204
        out = []
        n_max = self.s['n_min'] + self.s['ny'] * hf.BLOCK_M
        for x, y in zip(np.atleast_1d(e), np.atleast_1d(n)):
            gx, gy = (float(x) - self.s['e_min']) / hf.CELL_M, (n_max - float(y)) / hf.CELL_M
            c, r = int(math.floor(gx)), int(math.floor(gy))
            fx, fy = gx - c, gy - r
            h00, h10 = self._node(c, r), self._node(c + 1, r)
            h01, h11 = self._node(c, r + 1), self._node(c + 1, r + 1)
            out.append((h00 * (1 - fx) + h10 * fx) * (1 - fy) + (h01 * (1 - fx) + h11 * fx) * fy)
        return np.array(out)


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
    plan, ce, cn = site_of(a.place)
    stats = bf.Stats()
    if a.source == 'osm':
        fps = osm_footprints(a.root, a.place, plan, stats)
    else:
        fps = plateau_footprints(a.root, a.place, plan, stats)
    fps = [f for f in fps if abs(f.outer[:, 0].mean() - ce) <= a.half and abs(f.outer[:, 1].mean() - cn) <= a.half]
    print(f'{a.place}: {len(fps)} footprints in the {2 * a.half:.0f} m box; {stats.line()}')
    ground = HiresGround(a.hires, plan) if a.hires else None
    frame = {'site': plan.id, 'lat0': plan.lat0, 'lon0': plan.lon0, 'projection': 'geoproj local TM'}
    region = 'jp' if a.source == 'plateau' else 'eu'
    gen = bg.Generator(plan.id, f'EDF6BLD_{a.place.upper()}', region, frame, ground, donor(a.game), log=print,
                       far=a.far, merge=a.merge)
    t = time.time()
    for fp in fps:
        gen.add(fp)
    res = gen.build()
    print(f'generated in {time.time() - t:.0f} s')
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
    f.add_argument('source', choices=('osm', 'plateau'))
    f.add_argument('place')
    f.add_argument('--root', default=DEFAULT_ROOT)
    f.add_argument('--half', type=float, default=HALF_M)
    f.add_argument('--ward')
    bp = sub.add_parser('build')
    bp.add_argument('place')
    bp.add_argument('--source', choices=('osm', 'plateau'), required=True)
    bp.add_argument('--out', required=True)
    bp.add_argument('--root', default=DEFAULT_ROOT)
    bp.add_argument('--half', type=float, default=HALF_M)
    bp.add_argument('--game')
    bp.add_argument('--hires', help='the hi-res pack (EDF6VehicleCrew.worldhires.bin) for the ground heights')
    bp.add_argument('--preview')
    bp.add_argument('--far', action='store_true', help='far groups and their merged low models (SWPR v3 far)')
    bp.add_argument('--merge', type=float, metavar='M', help='coarser models for more sharing: sides in M m, walls in storeys')
    sp = sub.add_parser('sample')
    sp.add_argument('--out', required=True)
    sp.add_argument('--game')
    sp.add_argument('--preview')
    sp.add_argument('--far', action='store_true')
    a = ap.parse_args(argv)
    if a.cmd == 'build':
        return cmd_build(a)
    if a.cmd == 'sample':
        return cmd_sample(a)
    if a.cmd == 'fetch':
        if a.source == 'osm':
            fetch_osm(a.root, a.place, a.half)
        else:
            fetch_plateau(a.root, a.place, a.half, a.ward)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
