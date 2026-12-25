#!/usr/bin/env python3
"""真实建模数据小样：取一个地点周围 2 km x 2 km 的建筑数据，数楼、估三角形、导出俯视预览。

  python tools/worldmap_bldg_sample.py plateau sakae  [--ward URL] [--out DIR]
  python tools/worldmap_bldg_sample.py osm     prague [--out DIR]

只做调研用的小样，不是安装链的一部分（见 docs/notes/streamworld-data.md 「真实建模数据源」）。

* plateau：PLATEAU 3D Tiles（b3dm）。读 tileset.json，下载与 2 km 方框相交的瓦片，解 b3dm / glb，
  数楼栋（批次 id）、三角形、是否有高度属性和贴图，按楼高上色俯视图叠在 worldmap_hires 的影像小样上。
* osm：Overpass API 取建筑轮廓 / 道路 / 水 / 林地，数 height / building:levels 标注，估挤出后的三角形数。

下载物一律当不可信数据：只当 JSON / 二进制按格式解析，放在 raw/ 下独立目录。
"""
from __future__ import annotations

import argparse
import json
import math
import os
import struct
import sys
import urllib.request

import numpy as np

import _paths  # noqa: F401
import geoproj  # noqa: E402
import hires_format as hf  # noqa: E402
import worldmap  # noqa: E402
import worldmap_hires as wh  # noqa: E402

HALF_M = 1000.0                      # 2 km 方框的半边
PX_M = 2.0                           # 预览 2 m / 像素
PLATEAU = 'https://gic-plateau-op.s3.ap-northeast-1.amazonaws.com/main/data/3d-tiles/bldg/'
DEFAULT_WARD = {'sakae': '23100_nagoya/23106_naka-ku/notexture/'}
OVERPASS = 'https://overpass-api.de/api/interpreter'
A_WGS, F_WGS = 6378137.0, 1 / 298.257223563


# ---------------------------------------------------------------- 公共
def ramp(h: np.ndarray) -> np.ndarray:
    """楼高（米）-> RGB：蓝(<=6) 青 黄 红(>=80)。"""
    t = np.clip((np.asarray(h, np.float64) - 3) / 77.0, 0, 1)
    stops = np.array([[40, 70, 200], [40, 190, 200], [250, 230, 60], [230, 40, 40]], np.float64)
    x = t * 3
    i = np.minimum(x.astype(int), 2)
    f = (x - i)[..., None]
    return (stops[i] * (1 - f) + stops[i + 1] * f).astype(np.uint8)


def site_imagery(root: str, plan: hf.SitePlan, ce: float, cn: float) -> np.ndarray:
    """方框 [ce±1000, cn±1000] 的影像，PX_M 分辨率（来自 worldmap_hires 已生成的 10 m JPEG 块）。"""
    from PIL import Image
    n = int(2 * HALF_M / PX_M)
    es = ce - HALF_M + (np.arange(n) + 0.5) * PX_M
    ns = cn + HALF_M - (np.arange(n) + 0.5) * PX_M
    px = (es - plan.e_min) / 10.0 - 0.5
    py = (plan.n_max - ns) / 10.0 - 0.5
    need = {(int(x) // 512, int(y) // 512) for x in (px.min(), px.max()) for y in (py.min(), py.max())}
    d = wh.site_dir(root, plan)
    bx0, bx1 = min(b[0] for b in need), max(b[0] for b in need)
    by0, by1 = min(b[1] for b in need), max(b[1] for b in need)
    big = np.zeros(((by1 - by0 + 1) * 512, (bx1 - bx0 + 1) * 512, 3), np.uint8)
    for by in range(by0, by1 + 1):
        for bx in range(bx0, bx1 + 1):
            im = np.asarray(Image.open(os.path.join(d, 'img', f'{bx}_{by}.jpg')).convert('RGB'))
            big[(by - by0) * 512:(by - by0 + 1) * 512, (bx - bx0) * 512:(bx - bx0 + 1) * 512] = im
    sx, sy = px - bx0 * 512, py - by0 * 512
    x0 = np.clip(np.floor(sx).astype(int), 0, big.shape[1] - 2)
    y0 = np.clip(np.floor(sy).astype(int), 0, big.shape[0] - 2)
    fx = np.clip(sx - x0, 0, 1)[None, :, None]
    fy = np.clip(sy - y0, 0, 1)[:, None, None]
    b = big.astype(np.float32)
    top = b[y0][:, x0] * (1 - fx) + b[y0][:, x0 + 1] * fx
    bot = b[y0 + 1][:, x0] * (1 - fx) + b[y0 + 1][:, x0 + 1] * fx
    return (top * (1 - fy) + bot * fy).astype(np.uint8)


def place_site(root: str, place: str):
    plans = hf.plan_sites(wh.place_table())
    plan = wh.find_site(plans, place)
    lat, lon = wh.place_table()[place]
    ce, cn = geoproj.geo_to_site(lat, lon, plan.lat0, plan.lon0)
    return plan, lat, lon, float(ce), float(cn)


def save_overlay(base: np.ndarray, layer: np.ndarray, mask: np.ndarray, path: str) -> None:
    from PIL import Image
    out = base.astype(np.float32)
    a = 0.8
    out[mask] = out[mask] * (1 - a) + layer[mask].astype(np.float32) * a
    os.makedirs(os.path.dirname(path), exist_ok=True)
    Image.fromarray(out.astype(np.uint8)).save(path)


def raster_polys(polys: list[tuple[np.ndarray, float]], ce: float, cn: float):
    """polys: [(Nx2 (east,north site 米), 楼高)]，按楼高从低到高画，返回 (rgb 层, 掩码)。"""
    from PIL import Image, ImageDraw
    n = int(2 * HALF_M / PX_M)
    col = Image.new('RGB', (n, n), (0, 0, 0))
    msk = Image.new('L', (n, n), 0)
    dc, dm = ImageDraw.Draw(col), ImageDraw.Draw(msk)
    for pts, h in sorted(polys, key=lambda p: p[1]):
        xy = [((e - (ce - HALF_M)) / PX_M, ((cn + HALF_M) - nn) / PX_M) for e, nn in pts]
        if len(xy) < 3:
            continue
        c = tuple(int(v) for v in ramp(np.array(h)))
        dc.polygon(xy, fill=c)
        dm.polygon(xy, fill=255)
    return np.asarray(col), np.asarray(msk) > 0


# ---------------------------------------------------------------- PLATEAU
def ecef_to_geo(x, y, z):
    e2 = F_WGS * (2 - F_WGS)
    p = np.hypot(x, y)
    lat = np.arctan2(z, p * (1 - e2))
    for _ in range(6):
        nn = A_WGS / np.sqrt(1 - e2 * np.sin(lat) ** 2)
        h = p / np.cos(lat) - nn
        lat = np.arctan2(z, p * (1 - e2 * nn / (nn + h)))
    nn = A_WGS / np.sqrt(1 - e2 * np.sin(lat) ** 2)
    h = p / np.cos(lat) - nn
    return np.degrees(lat), np.degrees(np.arctan2(y, x)), h


def parse_b3dm(data: bytes) -> dict:
    """b3dm -> {'rtc': (x,y,z), 'batch': {name: list}, 'glb': bytes, 'nbatch': int}"""
    if data[:4] != b'b3dm':
        raise ValueError('not a b3dm')
    _, total, ftj, ftb, btj, btb = struct.unpack_from('<6I', data, 4)
    p = 28
    ft = json.loads(data[p:p + ftj].decode('utf8')) if ftj else {}
    p += ftj + ftb
    bt = json.loads(data[p:p + btj].decode('utf8')) if btj else {}
    bt_bin = data[p + btj:p + btj + btb]
    p += btj + btb
    for k, v in list(bt.items()):                     # 二进制批表属性 {byteOffset, componentType, type} -> 数组
        if isinstance(v, dict) and 'byteOffset' in v:
            dt = {'DOUBLE': '<f8', 'FLOAT': '<f4', 'INT': '<i4', 'UNSIGNED_INT': '<u4', 'SHORT': '<i2',
                  'UNSIGNED_SHORT': '<u2', 'BYTE': 'i1', 'UNSIGNED_BYTE': 'u1'}[v['componentType']]
            bt[k] = np.frombuffer(bt_bin, dt, ft.get('BATCH_LENGTH', 0), v['byteOffset']).tolist()
    return {'rtc': ft.get('RTC_CENTER'), 'nbatch': ft.get('BATCH_LENGTH', 0), 'batch': bt, 'glb': data[p:total]}


_CT = {5120: 'i1', 5121: 'u1', 5122: 'i2', 5123: 'u2', 5125: 'u4', 5126: 'f4'}
_NC = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4}


def parse_glb(glb: bytes):
    """glb -> (json, bin)"""
    if glb[:4] != b'glTF':
        raise ValueError('not a glb')
    p, js, bn = 12, None, b''
    while p + 8 <= len(glb):
        ln, ty = struct.unpack_from('<II', glb, p)
        body = glb[p + 8:p + 8 + ln]
        if ty == 0x4E4F534A:
            js = json.loads(body.decode('utf8'))
        elif ty == 0x004E4942:
            bn = body
        p += 8 + ln
    return js, bn


def accessor(js: dict, bn: bytes, idx: int) -> np.ndarray:
    a = js['accessors'][idx]
    bv = js['bufferViews'][a['bufferView']]
    dt = np.dtype('<' + _CT[a['componentType']])
    nc = _NC[a['type']]
    stride = bv.get('byteStride') or dt.itemsize * nc
    off = bv.get('byteOffset', 0) + a.get('byteOffset', 0)
    cnt = a['count']
    if stride == dt.itemsize * nc:
        arr = np.frombuffer(bn, dt, cnt * nc, off).reshape(cnt, nc)
    else:
        arr = np.stack([np.frombuffer(bn, dt, nc, off + i * stride) for i in range(cnt)])
    return arr.astype(np.float64) if dt.kind == 'f' else arr.astype(np.int64)


def node_mats(js: dict):
    """遍历场景节点，给出 (mesh index, 4x4 矩阵)。"""
    out = []

    def mat(n):
        if 'matrix' in n:
            return np.array(n['matrix'], np.float64).reshape(4, 4).T
        m = np.eye(4)
        if 'translation' in n:
            m[:3, 3] = n['translation']
        return m

    def walk(i, parent):
        n = js['nodes'][i]
        m = parent @ mat(n)
        if 'mesh' in n:
            out.append((n['mesh'], m))
        for c in n.get('children', []):
            walk(c, m)

    for s in js['scenes'][js.get('scene', 0)]['nodes']:
        walk(s, np.eye(4))
    return out


def load_tile(data: bytes, lat0: float, lon0: float):
    """b3dm -> 每个批次(楼)的 (顶点 site 米 Nx3 (e,n,up), 三角形索引 Mx3 局部)。返回 [(batch, v, tri)], 批表。"""
    t = parse_b3dm(data)
    js, bn = parse_glb(t['glb'])
    res: dict[int, list] = {}
    for mesh_i, m in node_mats(js):
        for prim in js['meshes'][mesh_i]['primitives']:
            at = prim['attributes']
            pos = accessor(js, bn, at['POSITION'])
            bid = accessor(js, bn, at['_BATCHID'])[:, 0] if '_BATCHID' in at else np.zeros(len(pos), np.int64)
            idx = accessor(js, bn, prim['indices'])[:, 0] if 'indices' in prim else np.arange(len(pos))
            if prim.get('mode', 4) != 4:
                continue
            p4 = np.c_[pos, np.ones(len(pos))] @ m.T
            q = p4[:, :3]
            rtc = np.array(t['rtc'] or js.get('extensions', {}).get('CESIUM_RTC', {}).get('center', [0, 0, 0]), np.float64)
            # glTF Y 向上 -> 3D Tiles Z 向上：(x, y, z) -> (x, -z, y)；用地心距离自检挑出对的那种
            cand = [rtc + np.c_[q[:, 0], -q[:, 2], q[:, 1]], rtc + q]
            geo = [ecef_to_geo(c[:, 0], c[:, 1], c[:, 2]) for c in cand]
            la, lo, hh = min(geo, key=lambda g: float(np.ptp(g[2])))     # 楼高范围小的那种才是对的朝向
            e, n = geoproj.geo_to_site(la, lo, lat0, lon0)
            v = np.c_[e, n, hh]
            tri = idx.reshape(-1, 3)
            tb = bid[tri[:, 0]]
            for b in np.unique(tb):
                res.setdefault(int(b), []).append((v, tri[tb == b]))
    return res, t


def intersects(region, lat, lon, half_m) -> bool:
    w, s, e, n = (math.degrees(region[0]), math.degrees(region[1]), math.degrees(region[2]), math.degrees(region[3]))
    dlat = half_m / 110574.0
    dlon = half_m / (111320.0 * math.cos(math.radians(lat)))
    return not (e < lon - dlon or w > lon + dlon or n < lat - dlat or s > lat + dlat)


def plateau(root: str, place: str, out: str, ward: str | None) -> None:
    net = wh.Net(root)
    plan, lat, lon, ce, cn = place_site(root, place)
    base_url = PLATEAU + (ward or DEFAULT_WARD[place])
    d = os.path.join(root, 'raw', 'plateau', place)
    os.makedirs(d, exist_ok=True)

    def get(rel: str) -> bytes:
        path = os.path.join(d, rel.replace('/', '_'))
        if os.path.exists(path):
            return open(path, 'rb').read()
        req = urllib.request.Request(base_url + rel, headers={'User-Agent': wh.UA})
        data = net._open(req)
        net._record(base_url + rel, 0, len(data), data)
        with open(path, 'wb') as f:
            f.write(data)
        return data

    ts = json.loads(get('tileset.json').decode('utf8'))
    leaves = []

    def walk(nd):
        for c in nd.get('children', []):
            walk(c)
        if 'content' in nd and intersects(nd['boundingVolume']['region'], lat, lon, HALF_M):
            leaves.append(nd['content']['uri'])

    walk(ts['root'])
    print(f'{len(leaves)} tiles intersect the 2 km box')
    b0 = net.bytes_down
    polys, nb, ntri, ntri_all, heights, with_h, with_fl = [], 0, 0, 0, [], 0, 0
    seen = set()
    for uri in leaves:
        data = get(uri)
        res, t = load_tile(data, plan.lat0, plan.lon0)
        names = t['batch'].get('計測高さ')
        for b, parts in res.items():
            vs = np.vstack([p[0][np.unique(p[1])] for p in parts])
            c = vs[:, :2].mean(axis=0)
            if abs(c[0] - ce) > HALF_M or abs(c[1] - cn) > HALF_M:
                continue
            key = (round(float(c[0]), 1), round(float(c[1]), 1), round(float(vs[:, 2].max()), 1))
            if key in seen:
                continue
            seen.add(key)
            nb += 1
            tcount = sum(len(p[1]) for p in parts)
            ntri += tcount
            h = float(vs[:, 2].max() - vs[:, 2].min())
            if names and b < len(names) and names[b] is not None and names[b] > 0:
                h = float(names[b])
                with_h += 1
            fl = t['batch'].get('地上階数')
            with_fl += bool(fl and b < len(fl) and fl[b] is not None)
            heights.append(h)
            for v, tri in parts:
                tv = v[tri]
                nz = np.abs(np.cross(tv[:, 1] - tv[:, 0], tv[:, 2] - tv[:, 0])[:, 2])
                top = tv[nz > 1e-3]
                for k in range(0, len(top), 1):
                    polys.append((top[k, :, :2], h))
        ntri_all += sum(len(p[1]) for parts in res.values() for p in parts)
    heights = np.array(heights)
    area = (2 * HALF_M / 1000) ** 2
    print(f'buildings in box: {nb}  ({nb / area:.0f} /km2)  triangles: {ntri} ({ntri / area:.0f} /km2, '
          f'{ntri / max(nb, 1):.1f} per building)  with measured height: {with_h}  with floors: {with_fl}')
    print(f'height m: median {np.median(heights):.1f}  p90 {np.percentile(heights, 90):.1f}  max {heights.max():.1f}')
    print(f'downloaded {net.bytes_down - b0} bytes for {len(leaves)} tiles (+tileset); tileset keys: {list(ts.get("properties", {}))[:6]}')
    layer, mask = raster_polys(polys, ce, cn)
    base = site_imagery(root, plan, ce, cn)
    save_overlay(base, layer, mask, os.path.join(out, f'bldg_plateau_{place}.png'))
    print('wrote', os.path.join(out, f'bldg_plateau_{place}.png'))


# ---------------------------------------------------------------- OSM
def overpass(net, lat: float, lon: float) -> dict:
    dlat = HALF_M / 110574.0
    dlon = HALF_M / (111320.0 * math.cos(math.radians(lat)))
    bb = f'{lat - dlat},{lon - dlon},{lat + dlat},{lon + dlon}'
    q = (f'[out:json][timeout:60];(way["building"]({bb});way["highway"]({bb});way["natural"="water"]({bb});'
         f'way["waterway"]({bb});way["landuse"~"forest|grass|meadow"]({bb});way["natural"="wood"]({bb}););out geom;')
    req = urllib.request.Request(OVERPASS, ('data=' + urllib.parse.quote(q)).encode(),
                                 {'User-Agent': wh.UA, 'Content-Type': 'application/x-www-form-urlencoded'})
    return json.loads(net._open(req))


def tag_height(tags: dict) -> tuple[float, str]:
    def num(s):
        try:
            return float(str(s).split()[0].replace(',', '.').rstrip('m'))
        except ValueError:
            return None
    if 'height' in tags and num(tags['height']) is not None:
        return num(tags['height']), 'height'
    if 'building:levels' in tags and num(tags['building:levels']) is not None:
        return num(tags['building:levels']) * 3.0 + 1.0, 'levels'
    return 7.0, 'default'


def osm(root: str, place: str, out: str) -> None:
    import urllib.parse  # noqa: F401
    net = wh.Net(root)
    plan, lat, lon, ce, cn = place_site(root, place)
    d = os.path.join(root, 'raw', 'osm', place)
    os.makedirs(d, exist_ok=True)
    path = os.path.join(d, 'overpass.json')
    if not os.path.exists(path):
        data = overpass(net, lat, lon)
        raw = json.dumps(data).encode('utf8')
        net._record(OVERPASS, 0, len(raw), raw)
        open(path, 'wb').write(raw)
    data = json.load(open(path, encoding='utf8'))
    polys, nb, ntri, src = [], 0, 0, {'height': 0, 'levels': 0, 'default': 0}
    roads = water = wood = 0
    road_m = 0.0
    for el in data['elements']:
        tags = el.get('tags', {})
        g = el.get('geometry')
        if not g:
            continue
        la = np.array([p['lat'] for p in g])
        lo = np.array([p['lon'] for p in g])
        e, n = geoproj.geo_to_site(la, lo, plan.lat0, plan.lon0)
        pts = np.c_[e, n]
        if 'building' in tags:
            h, s = tag_height(tags)
            src[s] += 1
            nb += 1
            k = len(pts) - 1 if len(pts) > 1 and (pts[0] == pts[-1]).all() else len(pts)
            ntri += 2 * k + max(k - 2, 0)          # 墙 2 个三角 / 边 + 屋顶扇形
            polys.append((pts, h))
        elif 'highway' in tags:
            roads += 1
            road_m += float(np.hypot(np.diff(e), np.diff(n)).sum())
        elif tags.get('natural') == 'water' or 'waterway' in tags:
            water += 1
        else:
            wood += 1
    area = (2 * HALF_M / 1000) ** 2
    print(f'OSM {place}: buildings {nb} ({nb / area:.0f}/km2), triangles ~{ntri} ({ntri / area:.0f}/km2, {ntri / max(nb, 1):.1f}/building)')
    print(f'  height source: {src}; roads {roads} ways {road_m / 1000:.1f} km; water ways {water}; wood/grass ways {wood}')
    print(f'  overpass json: {os.path.getsize(path)} bytes')
    layer, mask = raster_polys(polys, ce, cn)
    base = site_imagery(root, plan, ce, cn)
    save_overlay(base, layer, mask, os.path.join(out, f'bldg_osm_{place}.png'))
    print('wrote', os.path.join(out, f'bldg_osm_{place}.png'))


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('src', choices=('plateau', 'osm'))
    ap.add_argument('place')
    ap.add_argument('--dir', default=wh.DEFAULT_DIR)
    ap.add_argument('--ward')
    ap.add_argument('--out', default=os.path.join(os.environ.get('TEMP', '.'), 'hires-preview'))
    a = ap.parse_args(argv)
    if a.place not in worldmap.PLACES:
        raise SystemExit(f'unknown place {a.place}')
    if a.src == 'plateau':
        plateau(a.dir, a.place, a.out, a.ward)
    else:
        osm(a.dir, a.place, a.out)
    return 0


if __name__ == '__main__':
    import urllib.parse  # noqa: F401
    raise SystemExit(main(sys.argv[1:]))
