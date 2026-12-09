"""Standalone 3D Havok NavMesh baker for arbitrary EDF6 maps (.MAC + .MAD) or .OBJ meshes.

Generates tiled multi-section Havok hkaiNavMesh (.NAVMESH.HKT / .NAVMESH_H.HKT) and paired .NVMD
files supporting multi-story interiors, stairs, walkable bridges, and scaled/large maps.

Usage:
    python tools/bake_navmesh.py --map IG_HEIGEN601 --out-dir tmp/nav
    python tools/bake_navmesh.py --mac path/to/MAP.MAC --mad path/to/MAP.MAD --name MY_MAP --out-dir tmp/nav
    python tools/bake_navmesh.py --obj path/to/level.obj --scale 2.0 --name MY_MAP --out-dir tmp/nav
"""
from __future__ import annotations

import argparse
import os
import sys

import numpy as np

import _paths  # noqa: F401
import edf41_maps
import gamedir
import import_navmesh
import nvmd


def _load_obj(path: str) -> tuple[np.ndarray, np.ndarray]:
    verts: list[list[float]] = []
    tris: list[list[int]] = []
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith('#'):
                continue
            parts = line.split()
            if parts[0] == 'v' and len(parts) >= 4:
                verts.append([float(parts[1]), float(parts[2]), float(parts[3])])
            elif parts[0] == 'f' and len(parts) >= 4:
                idxs = []
                for tok in parts[1:]:
                    vi = int(tok.split('/')[0])
                    idxs.append(vi - 1 if vi > 0 else len(verts) + vi)
                for j in range(1, len(idxs) - 1):
                    tris.append([idxs[0], idxs[j], idxs[j + 1]])
    if not verts or not tris:
        raise ValueError(f'OBJ has no triangles: {path}')
    return np.asarray(verts, dtype=np.float32), np.asarray(tris, dtype=np.int32)


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description='Bake multi-section 3D Havok NavMesh (.HKT + .NVMD)')
    ap.add_argument('--map', help='Stock map name (reads <MAP>.MAC/.MAD from EDF6 archives)')
    ap.add_argument('--mac', help='Path to .MAC file')
    ap.add_argument('--mad', help='Path to .MAD file')
    ap.add_argument('--obj', help='Path to arbitrary 3D Wavefront .OBJ mesh')
    ap.add_argument('--name', help='Output map name prefix (defaults to --map or input stem)')
    ap.add_argument('--donor', default='IG_HEIGEN601', help='Donor stock map for Havok type table template')
    ap.add_argument('--game-dir', help='EDF6 game directory (auto-detected if omitted)')
    ap.add_argument('--out-dir', required=True, help='Directory to write .HKT and .NVMD files')
    ap.add_argument('--scale', type=float, default=1.0, help='Uniform geometry scale factor before baking')
    ap.add_argument('--tile-size', type=float, default=128.0, help='World tile size in meters (default 128)')
    ap.add_argument('--cell-size', type=float, default=None, help='Voxel XZ cell size in meters')
    ap.add_argument('--max-climb', type=float, default=None, help='Override agent max climb height in meters')
    ap.add_argument('--max-slope', type=float, default=45.0, help='Max walkable slope in degrees')
    ap.add_argument('--export-obj', help='Optional path to export small-agent baked NavMesh as .OBJ')
    ap.add_argument('--only', choices=('small', 'large'), help='Bake only NAVMESH (small) or NAVMESH_H (large)')
    args = ap.parse_args(argv)

    root = args.game_dir or gamedir.find_or_dev()
    arc = edf41_maps.Archives(root)

    if args.obj:
        verts, tris = _load_obj(args.obj)
        name = (args.name or os.path.splitext(os.path.basename(args.obj))[0]).upper()
    elif args.mac and args.mad:
        with open(args.mac, 'rb') as f:
            mac_bytes = f.read()
        with open(args.mad, 'rb') as f:
            mad_bytes = f.read()
        verts, tris = import_navmesh.map_triangles(mac_bytes, mad_bytes)
        name = (args.name or os.path.splitext(os.path.basename(args.mac))[0]).upper()
    elif args.map:
        mname = args.map.upper()
        verts, tris = import_navmesh.map_triangles(arc.read(f'{mname}.MAC'), arc.read(f'{mname}.MAD'))
        name = (args.name or mname).upper()
    else:
        ap.error('Specify --map, --mac + --mad, or --obj')
        return 2

    if args.scale != 1.0:
        verts = verts * np.float32(args.scale)

    os.makedirs(args.out_dir, exist_ok=True)
    variants = []
    if args.only != 'large':
        variants.append(('NAVMESH', False))
    if args.only != 'small':
        variants.append(('NAVMESH_H', True))

    for suffix, large in variants:
        cfg = import_navmesh.BakeConfig(
            large=large,
            cell_size=args.cell_size,
            agent_max_climb=args.max_climb,
            agent_max_slope=args.max_slope,
            tile_size_m=args.tile_size,
        )
        nav = import_navmesh.bake_triangles(verts, tris, large=large, config=cfg)
        tpl = arc.read(f'{args.donor.upper()}.{suffix}.HKT')
        hkt_blob = import_navmesh.hkt(tpl, nav)
        nvmd_blob = nvmd.sections(len(nav.sections))
        n_faces = import_navmesh.verify(hkt_blob)
        n_sec = nvmd.validate(nvmd_blob, expected_sections=len(nav.sections))

        hkt_path = os.path.join(args.out_dir, f'{name}.{suffix}.HKT')
        nvmd_path = os.path.join(args.out_dir, f'{name}.{suffix}.NVMD')
        with open(hkt_path, 'wb') as f:
            f.write(hkt_blob)
        with open(nvmd_path, 'wb') as f:
            f.write(nvmd_blob)
        print(f'{name}.{suffix}: {n_sec} sections, {n_faces} faces, '
              f'{sum(len(v) for v in nav.mesh_connections.values())} cross-tile edges -> {hkt_path}')
        if not large and args.export_obj:
            import_navmesh.export_obj(nav, args.export_obj)
            print(f'Exported debug OBJ -> {args.export_obj}')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
