"""Run actual geometry operations in fresh processes with distinct OpenBLAS dispatch kernels."""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

import numpy as np


def samples() -> dict[str, str]:
    import cockpits
    import map_underlay as mu
    import mesh_simplify as ms
    import sidecar_model as sidecar
    import wt_tracked as tracked
    import xm_rig as rig

    results = {}

    def save(name, *arrays):
        h = hashlib.sha256()
        for value in arrays:
            x = np.asarray(value)
            # Vertex attributes ultimately go to MDB as 32-bit floats. Preserve signed zero and every bit.
            if x.dtype.kind == 'f':
                x = x.astype('<f4')
            h.update(str((x.shape, x.dtype.str)).encode('ascii'))
            h.update(x.tobytes())
        results[name] = h.hexdigest()

    rng = np.random.default_rng(1212)
    triangles = rng.uniform(-2., 2., (129, 3, 3))
    eye = (0.2, 0.0, -0.1)
    rot = mu._rotation((13.5, 44.25, 212.))
    view = np.eye(4)
    view[:3, :3] = rot
    rays = cockpits.clearance(triangles, eye, view.ravel().tolist())
    assert any(np.isfinite(v) for v in rays.values())
    save('cockpits', list(rays.values()), cockpits.exposed(triangles, rng.normal(size=(85, 3))))
    hit = sidecar._ray_hits(triangles, np.asarray(eye), rot[0])
    assert np.isfinite(hit).any()
    save('sidecar_model', hit)

    # Same-frame placement and a joint aligned with its own basis expose cancellation close to zero.
    box = np.asarray([[i, j, k] for i in (-2., 2.) for j in (-2., 2.) for k in (-2., 2.)])
    rots = np.stack([rot, mu._rotation((0., 65., -5.))])
    pos = np.zeros((2, 3))
    tri = np.concatenate([triangles, np.eye(3)[None, :, :]])
    placed = mu._placed_around(tri, box, rots, pos, rot, pos[0], [-10., -10.], [10., 10.], -1)
    assert placed
    save('map_underlay', *placed)
    scene = mu.Scene([(tri, True)], ['block'], {'block': (rots, pos)})
    gathered = scene.around([(rot, pos[0], -1)], np.array([-10., -10.]), np.array([10., 10.]))
    assert len(gathered) == sum(map(len, placed))
    save('map_underlay_scene', gathered)
    xy = np.indices((17, 17)).reshape(2, -1).T
    pts = np.column_stack((xy, rng.normal(0, .003, len(xy))))
    grid = np.arange(len(pts)).reshape(17, 17)
    start = grid[:-1, :-1].ravel()
    faces = (start[:, None] + np.array([0, 1, 17, 1, 18, 17])).reshape(-1, 3)
    reduced = ms.simplify(pts, faces, np.zeros(len(pts), dtype=int), 120, 1.)
    assert 0 < len(reduced) < len(faces)
    save('mesh_simplify', reduced, pts[reduced])
    normal = np.tile([0., 0., 1.], (len(pts), 1))
    tan, bitan = tracked.tangent_frames(pts, normal, xy.astype(float), faces)
    save('wt_tracked', tan, bitan)
    for i in range(12):
        a, b = rng.normal(size=(2, 3))
        turn = rig._turn(a, b)
        placement = rig.Placement(1., {'arm': (turn, np.zeros(3))}, {}, {'arm': ('end', a, b)})
        p = np.vstack((pts, turn))
        coordinates = placement.apply('arm', p)
        normals = placement.normals('arm', p)
        assert np.allclose(coordinates, p @ turn.T, rtol=1e-12, atol=1e-12)
        assert np.allclose(normals[-3:], np.eye(3), atol=1e-12)
        save('xm_rig_' + str(i), coordinates, normals, placement.far_weight('arm', coordinates))
    return results


def main():
    if '--sample' in sys.argv:
        print(json.dumps(samples(), sort_keys=True))
        return
    # Never force an instruction set this CPU cannot run.
    cpu = getattr(getattr(np, '_core', None), '_multiarray_umath', None)
    features = getattr(cpu, '__cpu_features__', {})
    if not features.get('AVX2') or not features.get('FMA3'):
        print('No AVX2/FMA3 pair for the dispatch comparison')
        raise SystemExit(77)
    kernels = ('Nehalem', 'Haswell', 'SkylakeX') if features.get('AVX512_SKX') else ('Nehalem', 'Haswell')
    outputs = []
    for core in kernels:
        env = dict(os.environ, OPENBLAS_CORETYPE=core, OPENBLAS_NUM_THREADS='1', OPENBLAS_VERBOSE='2')
        run = subprocess.run([sys.executable, str(Path(__file__).resolve()), '--sample'], capture_output=True, env=env)
        if run.returncode:
            raise RuntimeError(run.stderr.decode('utf-8', errors='replace'))
        if ('core: ' + core.lower()) not in run.stderr.decode('ascii', errors='ignore').lower():
            print(f'OpenBLAS kernel {core} not confirmed, skipping')
            raise SystemExit(77)
        outputs.append(json.loads(run.stdout))
    changed = [k for k in sorted(set().union(*outputs))
               if any(sample.get(k) != outputs[0].get(k) for sample in outputs[1:])]
    print(kernels, len(outputs[0]), 'geometry samples, changed:', changed)
    if changed:
        raise SystemExit(1)


if __name__ == '__main__':
    main()
