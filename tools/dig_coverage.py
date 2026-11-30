"""Dig coverage of every map of the local game (read-only): which maps get which DESTRUCT pieces (make_destruct_data v4)
and whether the model blocks' meshes line up with the maps' collision.

  python tools/dig_coverage.py [game dir] [--maps A,B] [--no-align] [--jobs N]

Prints a markdown table by category (FMB tiles, 2020 city blocks, 2014 hkp, 2015 tagfile, no MAD), then the rejected
meshes by reason and the alignment self-check, and per map lines with --verbose. Writes nothing.

Alignment self-check (offline): a model block's collision body (the MAD's hknp body named after the model) is in the
model's own space, like the mesh vertices after their bone matrix `m`; for each block the collision's vertices
are looked up in the block's mesh surface (XZ point-in-triangle, the nearest mesh height) and the height difference is
taken. A wrong matrix shifts the whole surface (metres at the median), a right one sits at centimetres: median and p95 are
reported with the fraction within 2 cm and the fraction of samples the mesh covers at all.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ProcessPoolExecutor, as_completed
import collections
import os
import sys
import time

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import numpy as np  # noqa: E402

import make_destruct_data as dd  # noqa: E402

SAMPLES = 3000          # collision vertices sampled per block
CM_MEDIAN = 0.05        # median height difference above this (metres) = the matrix is wrong
MIN_COVER = 0.05        # the mesh covers less of the collision's footprint than this = not comparable


def havok_format(mad: bytes | None) -> str:
    import bigmap
    import hktag
    if mad is None:
        return 'no MAD'
    hkt = bigmap.Marc.parse(mad).get('collision.hkt')
    return hktag.havok_format(hkt)


def mesh_triangles(md, meshes) -> np.ndarray:  # noqa: ANN001
    """(n, 3, 3) model-space triangles of the written meshes (strips unrolled, degenerate ones dropped)."""
    out = []
    for mi in meshes:
        me = md.objects[mi.object].meshes[mi.mesh]
        e = next(x for x in me.elems if x.name.lower() == 'position' and x.channel == 0)
        dt, n = dd.POS_FORMATS[e.fmt]
        raw = np.frombuffer(me.vdata, np.uint8).reshape(me.nverts, me.vsize)
        p = raw[:, e.offset:e.offset + np.dtype(dt).itemsize * n].copy().view(dt).reshape(me.nverts, n)[:, :3]
        m = np.asarray(mi.m, np.float64).reshape(4, 3)
        p = p.astype(np.float64) @ m[:3] + m[3]
        ix = np.frombuffer(me.indices, '<u2').astype(np.int64)
        if mi.topology == dd.TOPO_STRIP:
            k = np.arange(len(ix) - 2)
            a, b, c = ix[k], ix[k + 1], ix[k + 2]
            ok = (a != b) & (b != c) & (a != c)
            odd = (k % 2) == 1
            t = np.stack([np.where(odd, b, a), np.where(odd, a, b), c], axis=1)[ok]
        else:
            t = ix[:len(ix) // 3 * 3].reshape(-1, 3)
        out.append(p[t])
    return np.concatenate(out) if out else np.zeros((0, 3, 3))


def height_at(tris: np.ndarray, xz: np.ndarray, y: np.ndarray) -> np.ndarray:
    """For each sample the height of the mesh surface under (x, z) closest to y; nan where no triangle covers it."""
    from scipy.spatial import cKDTree
    cen = tris.mean(axis=1)[:, [0, 2]]
    tree = cKDTree(cen)
    res = np.full(len(xz), np.nan)
    k = min(24, len(tris))
    _d, nb = tree.query(xz, k=k)
    nb = nb.reshape(len(xz), -1)
    for s in range(len(xz)):
        t = tris[nb[s]]
        ax, az = t[:, 0, 0], t[:, 0, 2]
        v0x, v0z = t[:, 1, 0] - ax, t[:, 1, 2] - az
        v1x, v1z = t[:, 2, 0] - ax, t[:, 2, 2] - az
        px, pz = xz[s, 0] - ax, xz[s, 1] - az
        den = v0x * v1z - v1x * v0z
        with np.errstate(all='ignore'):
            u = (px * v1z - v1x * pz) / den
            v = (v0x * pz - px * v0z) / den
        with np.errstate(all='ignore'):
            hit = (np.abs(den) > 1e-9) & (u >= -1e-4) & (v >= -1e-4) & (u + v <= 1 + 1e-4)
        if hit.any():
            yy = t[hit, 0, 1] + u[hit] * (t[hit, 1, 1] - t[hit, 0, 1]) + v[hit] * (t[hit, 2, 1] - t[hit, 0, 1])
            res[s] = yy[np.argmin(np.abs(yy - y[s]))]
    return res


def align(sh, stem: str, tris: np.ndarray, rng) -> tuple[float, float, float, float, int] | None:  # noqa: ANN001
    """(median |dy|, p95 |dy|, fraction within 2 cm, covered fraction, samples) of block `stem`'s collision against its mesh surface."""
    col = []
    for k, (nm, it, _a, _b) in enumerate(sh.bodies):
        if it and nm.split('.', 1)[0].lower() == stem:
            t = sh.body(k)[0]
            if len(t):
                col.append(t)
    if not col or not len(tris):
        return None
    ct = np.concatenate(col)
    c = np.unique(ct.reshape(-1, 3).astype(np.float32), axis=0).astype(np.float64)    # the collision's own vertices
    if len(c) > SAMPLES:
        c = c[rng.choice(len(c), SAMPLES, replace=False)]
    h = height_at(tris, c[:, [0, 2]], c[:, 1])
    ok = ~np.isnan(h)
    if not ok.any():
        return (float('nan'), float('nan'), 0.0, 0.0, len(c))
    dy = np.abs(c[ok, 1] - h[ok])
    return (float(np.median(dy)), float(np.percentile(dy, 95)), float((dy <= 0.02).mean()), float(ok.mean()), len(c))


_MAPS: dict = {}
_REAL_GAPS = dd.ground_gaps


def installed_maps(game: str):  # noqa: ANN201
    """make_map_underlay.Maps whose legacy (Havok 2014 / 2015) MADs read as the install converts them before the
    underlay (tools/edf41_maps.py, tools/edf5_dlc.py: pylib/hkp_legacy.convert_mad on the donor MAD): a game dir
    installed before that conversion is counted as the current installer would leave it."""
    import hkp_legacy
    import make_map_underlay

    class Installed(make_map_underlay.Maps):
        def read(self, name: str) -> bytes | None:
            data = super().read(name)
            if data is not None and name.upper().endswith('.MAD') and hkp_legacy.is_legacy(data):
                data = hkp_legacy.convert_mad(data, self.read_stock(hkp_legacy.DONOR_MAD))
            return data
    return Installed(game)


def underlaid(game: str, name: str, read):  # noqa: ANN001, ANN201
    """(reader whose <NAME>.MAD is the MAD after the underlay build = the installed state, and <NAME>.MAC / .RAB the
    ones its clone pass made, the build report or None). Built in memory (make_map_underlay.build_map); nothing is
    written. A map the build leaves alone (older Havok): as is."""
    import make_map_underlay
    maps = _MAPS.get(game)
    if maps is None:
        maps = _MAPS[game] = installed_maps(game)
    mad, out, rep = make_map_underlay.build_map(maps, name)
    if mad is None:
        return read, None
    built = {f'{name}.MAD'.upper(): out, **{f'{name}.{ext}'.upper(): data for ext, data in rep.files.items()}}
    return (lambda n: built[n.upper()] if n.upper() in built else read(n)), rep


def compound_counts(mad: bytes, model: str) -> list[int]:
    """Ascending distinct instance counts of the model's ground compounds (not the underlay's bodies)."""
    import bigmap
    import map_retile
    import map_underlay
    st = map_retile.body_stats(bigmap.Marc.parse(mad).get('collision.hkt'), {model})
    return sorted({s.instances for n, s in st.items() if map_underlay.TAG not in n and s.kind == 'compound'})


def scan(name: str, kind: int, read, info, do_align: bool, game: str = '') -> dict:  # noqa: ANN001
    """Everything the table needs of one map, on the MAD after the underlay build."""
    import bigmap
    import mdb
    import map_underlay
    src = havok_format(read(f'{name}.MAD'))     # the file as it ships (EDF4.1 2014 / EDF5 2015 ones are converted)
    read, urep = underlaid(game, name, read) if game else (read, None)
    mad = read(f'{name}.MAD')
    fmt = havok_format(mad)
    mac = read(f'{name}.MAC')
    fmb = bool(mac) and bool(map_underlay.MapLookup.from_mac(mac).terrain)
    # the ground gaps of an FMB map take minutes and change no count of the table: left out there
    dd.ground_gaps = (lambda _mad, _terrain: {}) if fmb else _REAL_GAPS
    data, rep = dd.build(name, read, kind, {}, info)
    d = dd.unpack(data)
    out = {'name': name, 'fmt': fmt, 'src': src, 'tiles': 0, 'blocks': 0, 'area': 0.0, 'meshes': 0, 'strips': 0, 'maxv': 0,
           'pos': collections.Counter(), 'left': collections.Counter(rep.mdx_left), 'why': collections.Counter(rep.mdx_why),
           'why_models': {k: sorted(v) for k, v in rep.mdx_why_models.items()},
           'notes': list(rep.notes), 'align': [], 'gap_blocks': 0, 'gap_bad': [], 'gaps': 0, 'gaps_near': 0}
    mdx = [p for p in d['pieces'] if p['kind'] == dd.PIECE_MDX]
    out['tiles'] = sum(1 for p in d['pieces'] if p['kind'] == dd.PIECE_FMB)
    out['blocks'] = len(mdx)
    out['meshes'] = len(d['meshes'])
    out['strips'] = sum(1 for m in d['meshes'] if m['topology'] == dd.TOPO_STRIP)
    out['maxv'] = max((m['verts'] for m in d['meshes']), default=0)
    if urep is not None:
        # the ground-touching cell area: CLEAR quads of the block (map_underlay) at that piece's spacing
        by = {p.model: p for p in urep.pieces}
        out['area'] = sum(by[p['name']].clear_quads * by[p['name']].spacing ** 2 for p in mdx if p['name'] in by)
    if not mdx:
        return out
    if not fmb:
        for p in mdx:
            want = compound_counts(mad, p['name'])
            have = sorted(len(g) for g in p['gaps'])
            out['gap_blocks'] += 1
            if have != want:
                out['gap_bad'].append((p['name'], want, have))
            for g in p['gaps']:
                out['gaps'] += len(g)
                out['gaps_near'] += sum(1 for x in g if x <= dd.GAP_MOST)
    rab = mdb.rab_read(read(f'{name}.RAB'))
    files = {f.name.lower(): f for f in rab.files}
    sh = rng = None
    if do_align and fmt == '2020' and mad is not None:
        sh = map_underlay.Shapes(bigmap.Marc.parse(mad).get('collision.hkt'))
        rng = np.random.default_rng(1)
    for p in mdx:
        md = mdb.mdb_read(files[p['name'] + '.mdb'].data)
        meshes, _left, _box = dd.mdx_meshes(md)
        for mi in meshes:
            me = md.objects[mi.object].meshes[mi.mesh]
            e = next(x for x in me.elems if x.name.lower() == 'position' and x.channel == 0)
            out['pos'][e.fmt] += 1
        if sh is not None:
            r = align(sh, p['name'], mesh_triangles(md, meshes), rng)
            if r is not None:
                out['align'].append((p['name'], *r))
    return out


def one(game: str, name: str, do_align: bool) -> dict:
    """One worker: map `name` of the game (the readers do not pickle, so each process lists the maps again)."""
    for n, kind, read, info in dd.maps_of(game)[0]:
        if n == name:
            # a map that cannot be read is a bug of the tools (or a broken install): it fails the run, not a row of 0
            return scan(n, kind, read, info, do_align, game)
    raise KeyError(name)


def table(rows: list[dict]) -> list[str]:
    cats = ['FMB', '2020 city block', '2014 hkp', '2015 tagfile', '2014 hkp -> 2020', '2015 tagfile -> 2020', 'no MAD']
    by: dict[str, list[dict]] = {c: [] for c in cats}
    for r in rows:
        legacy = {'2014': '2014 hkp', '2015': '2015 tagfile'}
        if r['fmt'] == 'no MAD':
            c = 'no MAD'
        elif r['fmt'] in legacy:
            c = legacy[r['fmt']]
        elif r.get('src') in legacy:
            c = legacy[r['src']] + ' -> 2020'
        elif r['tiles']:
            c = 'FMB'
        else:
            c = '2020 city block'
        by[c].append(r)
    reasons = ['draws nothing', 'placed several times', 'not retiled', 'no field', 'no collision body', 'older Havok']
    lines = ['| category | maps | FMB tiles | diggable model blocks | diggable area (m2) | ' + ' | '.join(reasons) +
             ' | meshes | strips | max vertices | position formats |',
             '|' + '---|' * (9 + len(reasons))]
    for c in cats:
        rs = by[c]
        pos = sum((r['pos'] for r in rs), collections.Counter())
        why = sum((r['why'] for r in rs), collections.Counter())
        lines.append('| {} | {} | {} | {} | {:.0f} | {} | {} | {} | {} | {} |'.format(
            c, len(rs), sum(r['tiles'] for r in rs), sum(r['blocks'] for r in rs), sum(r['area'] for r in rs),
            ' | '.join(str(why[k]) for k in reasons),
            sum(r['meshes'] for r in rs), sum(r['strips'] for r in rs), max((r['maxv'] for r in rs), default=0),
            ', '.join(f'fmt{k}: {v}' for k, v in sorted(pos.items())) or '-'))
    return lines


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('game', nargs='?')
    ap.add_argument('--maps')
    ap.add_argument('--no-align', action='store_true')
    ap.add_argument('--verbose', action='store_true')
    ap.add_argument('--jobs', type=int, default=4, help='maps in parallel (default 4)')
    a = ap.parse_args(argv)
    import gamedir
    game = a.game or gamedir.find()
    maps, _bad = dd.maps_of(game)
    want = {m.strip().upper() for m in a.maps.split(',')} if a.maps else None
    names = [n for n, _k, _r, _i in maps if not want or n.upper() in want]
    rows = []
    t0 = time.time()
    with ProcessPoolExecutor(max_workers=max(1, a.jobs)) as ex:
        futs = [ex.submit(one, game, n, not a.no_align) for n in names]
        for f in as_completed(futs):
            r = f.result()
            rows.append(r)
            if a.verbose:
                print(f"{r['name']}: {r['fmt']} tiles {r['tiles']} blocks {r['blocks']} area {r['area']:.0f} m2 "
                      f"meshes {r['meshes']} strips {r['strips']} not dug {dict(r['why'])}", flush=True)
                for why in ('draws nothing', 'placed several times', 'not retiled', 'no field', 'no collision body',
                            'older Havok'):
                    if r['why_models'].get(why):
                        print(f"  {r['name']} {why}: {' '.join(r['why_models'][why])}", flush=True)
    rows.sort(key=lambda r: r['name'])
    print('\n'.join(table(rows)))
    left = sum((r['left'] for r in rows), collections.Counter())
    print('\nrejected meshes of written blocks: ' + (', '.join(f'{k}: {v}' for k, v in sorted(left.items())) or 'none'))
    al = [(r['name'], *x) for r in rows for x in r['align']]
    if not a.no_align:
        # a wrong matrix moves the whole surface (metres at the median); the collision is authored apart from the
        # visible mesh, so its odd vertices differ by decimetres (p95) while most sit within 2 cm of the surface
        ok = [x for x in al if x[2] == x[2]]
        bad = [x for x in al if not (x[2] <= CM_MEDIAN and x[5] >= MIN_COVER)]
        print(f'\nalignment (collision vertices vs block mesh surface, model space): {len(al)} blocks')
        if ok:
            ms = sorted(x[2] for x in ok)
            ps = sorted(x[3] for x in ok)
            print(f'  median |dy|: median over blocks {ms[len(ms) // 2]:.4f} m, max {ms[-1]:.4f} m')
            print(f'  p95 |dy|: median over blocks {ps[len(ps) // 2]:.4f} m, max {ps[-1]:.4f} m')
            print(f'  vertices within 2 cm: mean {sum(x[4] for x in ok) / len(ok):.2f}, min {min(x[4] for x in ok):.2f}; '
                  f'covered by the mesh: min {min(x[5] for x in ok):.2f}')
        print(f'  blocks with median |dy| above {CM_MEDIAN} m or under {MIN_COVER} covered (matrix suspect): {len(bad)}')
        for m, st, med, p95, w2, cov, n in sorted(bad, key=lambda x: -(x[2] if x[2] == x[2] else 1e9))[:40]:
            print(f'    {m}/{st}: median {med:.4f} m, p95 {p95:.4f} m, within 2 cm {w2:.2f}, covered {cov:.2f} of {n}')
    gb = sum(r['gap_blocks'] for r in rows)
    bad = [(r['name'], *x) for r in rows for x in r['gap_bad']]
    gn, gt = sum(r['gaps_near'] for r in rows), sum(r['gaps'] for r in rows)
    print(f'\nground gaps (city maps, real ground_gaps on the underlaid MAD): {gb} blocks, list lengths against the '
          f'compound instance counts: {len(bad)} mismatches; gaps <= {dd.GAP_MOST} m: {gn} of {gt}'
          + (f' ({100 * gn / gt:.1f} %)' if gt else ''))
    for m, b, want, have in bad[:30]:
        print(f'    {m}/{b}: instance counts {want}, gap lists {have}')
    nm = [(r['name'], x) for r in rows for x in r['notes'] if 'mdb' in x]
    if nm:
        print(f'\nnotes: {len(nm)} (first 10)')
        for m, x in nm[:10]:
            print(f'  {m}: {x}')
    print(f'\n{len(rows)} maps in {time.time() - t0:.0f} s', file=sys.stderr)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
