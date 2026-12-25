"""tools/map_import.py (docs/notes/map-import.md): a small glTF scene made here (a sloped ground with an embedded PNG, a box
building with its own collision, a turned one with a COL_ child, a NOCOL_ lamp, a free COL_ wall, a spawn and a
three-point route) read into a scene, its mission RMPA, mapb / mapo and colour array, install / remove; with EDF6's
archives (the developer's machine) the whole build end to end, read back and checked.
"""
from __future__ import annotations

import json
import math
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest import mock
import zlib

ROOT = Path(__file__).resolve().parents[1]

import numpy as np

import bigmap
import gamedir
import map_import


# ------------------------------------------------------------------------------------------------ a glTF writer

def png(rgba: np.ndarray) -> bytes:
    h, w = rgba.shape[:2]
    raw = b''.join(b'\0' + rgba[y].tobytes() for y in range(h))

    def chunk(kind: bytes, body: bytes) -> bytes:
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body) & 0xFFFFFFFF)
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))


def box(lo: tuple[float, float, float], hi: tuple[float, float, float]) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """A closed box, 24 vertices (flat normals), counter-clockwise seen from outside."""
    c = (np.array(lo) + np.array(hi)) / 2
    h = (np.array(hi) - np.array(lo)) / 2
    pos, nrm, tri = [], [], []
    for axis in range(3):
        for sign in (1.0, -1.0):
            n = np.zeros(3)
            n[axis] = sign
            u = np.zeros(3)
            u[(axis + 1) % 3] = 1.0
            v = np.cross(n, u)
            k = len(pos)
            for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                pos.append(c + n * h + a * u * h + b * v * h)
                nrm.append(n)
            tri += [[k, k + 1, k + 2], [k, k + 2, k + 3]]
    return np.array(pos), np.array(nrm), np.array(tri)


def slope(x: np.ndarray) -> np.ndarray:
    return 0.05 * x


def ground_grid() -> tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray]:
    """100 x 100 m, 10 m quads, y = 0.05 x."""
    xs = np.arange(11) * 10.0 - 50.0
    gx, gz = np.meshgrid(xs, xs)
    pos = np.c_[gx.ravel(), slope(gx.ravel()), gz.ravel()]
    uv = np.c_[gx.ravel() / 10.0, gz.ravel() / 10.0]
    tri = []
    for i in range(10):
        for j in range(10):
            a, b, c, d = i * 11 + j, (i + 1) * 11 + j, (i + 1) * 11 + j + 1, i * 11 + j + 1
            tri += [[a, b, c], [a, c, d]]
    return pos, np.tile([0.0, 1.0, 0.0], (len(pos), 1)), uv, np.array(tri)


class Glb:
    def __init__(self) -> None:
        self.bin = bytearray()
        self.g: dict = {'asset': {'version': '2.0'}, 'scene': 0, 'scenes': [{'nodes': []}], 'nodes': [], 'meshes': [],
                        'materials': [], 'accessors': [], 'bufferViews': [], 'buffers': [], 'images': [],
                        'textures': []}

    def view(self, data: bytes) -> int:
        self.bin += bytes(-len(self.bin) % 4)
        self.g['bufferViews'].append({'buffer': 0, 'byteOffset': len(self.bin), 'byteLength': len(data)})
        self.bin += data
        return len(self.g['bufferViews']) - 1

    def accessor(self, a: np.ndarray, kind: str) -> int:
        if kind == 'SCALAR':
            data, ct = a.astype('<u4').ravel(), 5125
        else:
            data, ct = a.astype('<f4'), 5126
        acc = {'bufferView': self.view(data.tobytes()), 'componentType': ct, 'count': len(data), 'type': kind}
        if kind == 'VEC3':
            acc['min'], acc['max'] = data.min(0).tolist(), data.max(0).tolist()
        self.g['accessors'].append(acc)
        return len(self.g['accessors']) - 1

    def material(self, name: str, color: tuple[float, ...] = (1.0, 1.0, 1.0, 1.0), image: bytes | None = None) -> int:
        m: dict = {'name': name, 'pbrMetallicRoughness': {'baseColorFactor': list(color)}}
        if image is not None:
            self.g['images'].append({'bufferView': self.view(image), 'mimeType': 'image/png'})
            self.g['textures'].append({'source': len(self.g['images']) - 1})
            m['pbrMetallicRoughness']['baseColorTexture'] = {'index': len(self.g['textures']) - 1}
        self.g['materials'].append(m)
        return len(self.g['materials']) - 1

    def mesh(self, pos: np.ndarray, nrm: np.ndarray, tri: np.ndarray, mat: int, uv: np.ndarray | None = None) -> int:
        attrs = {'POSITION': self.accessor(pos, 'VEC3'), 'NORMAL': self.accessor(nrm, 'VEC3')}
        if uv is not None:
            attrs['TEXCOORD_0'] = self.accessor(uv, 'VEC2')
        self.g['meshes'].append({'primitives': [{'attributes': attrs, 'indices': self.accessor(tri, 'SCALAR'),
                                                 'material': mat}]})
        return len(self.g['meshes']) - 1

    def node(self, name: str, mesh: int | None = None, parent: int | None = None, **trs: list[float]) -> int:
        n: dict = {'name': name, **trs}
        if mesh is not None:
            n['mesh'] = mesh
        self.g['nodes'].append(n)
        k = len(self.g['nodes']) - 1
        if parent is None:
            self.g['scenes'][0]['nodes'].append(k)
        else:
            self.g['nodes'][parent].setdefault('children', []).append(k)
        return k

    def write(self, path: str) -> None:
        self.bin += bytes(-len(self.bin) % 4)
        self.g['buffers'] = [{'byteLength': len(self.bin)}]
        js = json.dumps(self.g).encode('utf-8')
        js += b' ' * (-len(js) % 4)
        out = struct.pack('<4sII', b'glTF', 2, 12 + 8 + len(js) + 8 + len(self.bin))
        out += struct.pack('<I4s', len(js), b'JSON') + js + struct.pack('<I4s', len(self.bin), b'BIN\0') + bytes(self.bin)
        with open(path, 'wb') as f:
            f.write(out)


def yaw(deg: float) -> list[float]:
    r = math.radians(deg) / 2
    return [0.0, math.sin(r), 0.0, math.cos(r)]


def make_scene(path: str) -> None:
    gl = Glb()
    tex = np.zeros((32, 32, 4), np.uint8)
    tex[..., 0], tex[..., 1], tex[..., 3] = 40, 160, 255
    grass = gl.material('MAT_grass', image=png(tex))
    concrete = gl.material('MAT_concrete', (0.5, 0.5, 0.5, 1.0))
    plain = gl.material('lamp', (1.0, 0.9, 0.2, 1.0))
    gp, gn, guv, gt = ground_grid()
    gl.node('GROUND_terrain', gl.mesh(gp, gn, gt, grass, guv))
    p, n, t = box((-5, 0, -5), (5, 8, 5))
    gl.node('BuildingA', gl.mesh(p, n, t, concrete), translation=[20.0, 1.0, 20.0])
    b = gl.node('BuildingB.001', gl.mesh(p, n, t, concrete), translation=[-20.0, -1.0, 15.0], rotation=yaw(30))
    cp, cn, ct = box((-6, 0, -6), (6, 9, 6))
    gl.node('COL_buildingB', gl.mesh(cp, cn, ct, concrete), parent=b)
    lp, ln, lt = box((-0.3, 0, -0.3), (0.3, 4, 0.3))
    gl.node('NOCOL_lamp', gl.mesh(lp, ln, lt, plain), translation=[0.0, 0.0, -20.0])
    wp, wn, wt = box((-10, 0, -0.5), (10, 3, 0.5))
    gl.node('COL_wall', gl.mesh(wp, wn, wt, concrete), translation=[0.0, 0.0, 40.0])
    gl.node('SPAWN_player', translation=[0.0, 1.0, 0.0], rotation=yaw(90))
    gl.node('SPAWN_enemy', translation=[30.0, 2.0, -30.0])
    for k, x in ((2, 10.0), (1, 0.0), (3, 20.0)):
        gl.node(f'ROUTE_patrol_{k}', translation=[x, 0.5, -10.0])
    gl.write(path)


SPEC = {'name': 'MI_TESTFIELD', 'label': '测试场', 'donor': 'IG_HEIGEN601', 'weathers': ['FINE'],
        'materials': {'grass': {'hardness': 0, 'tile': 8}, 'concrete': {'hardness': 2}},
        'default_hardness': 1, 'player_spawn': 'player'}

TEMPLATE_SGO = {'Durability': 0, 'Disappear': 1000, 'Type': '地形パーツ', 'filename': 'ig_transparentfld01.mdx',
                'xgs_scene_object_class': 'MapObject_***'}


def quiet(_s: str) -> None:
    pass


class SceneCase(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.tmp = tempfile.TemporaryDirectory()
        cls.glb = os.path.join(cls.tmp.name, 'scene.glb')
        make_scene(cls.glb)
        cls.sc = map_import.scene_of(cls.glb, map_import.parse_spec(SPEC), quiet)

    @classmethod
    def tearDownClass(cls) -> None:
        cls.tmp.cleanup()


def make_city(path: str) -> None:
    """Four copies of one tower (turned 0 / 90 / 200 degrees and one moved, with a COL_ child each) and one different."""
    gl = Glb()
    grass = gl.material('MAT_grass', (0.2, 0.6, 0.2, 1.0))
    concrete = gl.material('MAT_concrete', (0.5, 0.5, 0.5, 1.0))
    gp, gn, guv, gt = ground_grid()
    gl.node('GROUND_terrain', gl.mesh(gp, gn, gt, grass, guv))
    p, n, t = box((-5, 0, -3), (5, 12, 3))
    mesh = gl.mesh(p, n, t, concrete)
    cp, cn, ct = box((-5.5, 0, -3.5), (5.5, 12, 3.5))
    col = gl.mesh(cp, cn, ct, concrete)
    for k, (x, deg) in enumerate(((-30.0, 0.0), (30.0, 90.0), (0.0, 200.0), (0.0, 0.0))):
        z = 25.0 if k == 3 else -25.0
        b = gl.node(f'Tower.{k:03d}', mesh, translation=[x, 0.0, z], rotation=yaw(deg))
        gl.node('COL_tower', col, parent=b)
    q, qn, qt = box((-2, 0, -2), (2, 5, 2))
    gl.node('Shed', gl.mesh(q, qn, qt, concrete), translation=[0.0, 0.0, 0.0])
    gl.node('SPAWN_player', translation=[0.0, 1.0, 10.0])
    gl.write(path)


class Instancing(unittest.TestCase):
    def test_copies_share_a_model(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            glb = os.path.join(tmp, 'city.glb')
            make_city(glb)
            sc = map_import.scene_of(glb, map_import.parse_spec({**SPEC, 'name': 'MI_CITY'}), quiet)
        self.assertEqual(len(sc.placements), 5)
        self.assertEqual(len(sc.models), 2)                      # the tower once, the shed once
        self.assertEqual([p.model for p in sc.placements], ['mi_city_m0000'] * 4 + ['mi_city_m0001'])
        self.assertEqual([round((p.yaw + 180) % 360 - 180) for p in sc.placements[:4]], [0, 90, -160, 0])
        tower = sc.models['mi_city_m0000']
        self.assertFalse(tower.from_render)                      # the COL_ child's box
        self.assertEqual(len(tower.collision), 12)
        # the turned copy stands where the node put it: model space turned by its yaw and moved to its position
        for pl, (x, deg) in zip(sc.placements[:3], ((-30.0, 0.0), (30.0, 90.0), (0.0, 200.0))):
            w = np.concatenate([p.pos for p in tower.parts]) @ map_import.yaw_matrix(pl.yaw).T + np.asarray(pl.pos)
            c = math.cos(math.radians(deg))
            s = math.sin(math.radians(deg))
            ex = np.array([[c * a + s * b_, 0, -s * a + c * b_] for a, b_ in
                           ((-5, -3), (5, -3), (5, 3), (-5, 3))])
            self.assertAlmostEqual(float(w[:, 0].min()), float((ex[:, 0] + x).min()), places=4)
            self.assertAlmostEqual(float(w[:, 2].max()), float(ex[:, 2].max() - 25.0), places=4)
        lo, hi = sc.bounds
        self.assertLessEqual(lo[0], -35.0)
        mb = bigmap.MapB(map_import.mapb(sc, TEMPLATE_SGO))
        mo = bigmap.MapO(map_import.mapo(sc))
        self.assertEqual((mb.def_n, mb.rec_n, mo.ent_n, mo.obj_n), (3, 6, 6, 6))
        self.assertEqual([mb.def_index(i) for i in range(mb.rec_n)], [0, 1, 1, 1, 1, 2])
        rots = [struct.unpack_from('<3f', mb.raw, mb.rec_off + i * bigmap.REC + 0x10) for i in range(mb.rec_n)]
        self.assertAlmostEqual(rots[2][1], 90.0, places=3)
        self.assertEqual(len({mb.guid(i) for i in range(mb.rec_n)}), mb.rec_n)
        d = json.loads(map_import.mapinfo(sc))
        self.assertEqual(d['models']['mi_city_m0000']['instances'], 4)

    def test_size_does_not_grow_with_instances(self) -> None:
        """The mapb / mapo grow by a record per copy, the models (the RAB's bulk) not at all."""
        with tempfile.TemporaryDirectory() as tmp:
            glb = os.path.join(tmp, 'city.glb')
            make_city(glb)
            sc = map_import.scene_of(glb, map_import.parse_spec({**SPEC, 'name': 'MI_CITY'}), quiet)
        one = map_import.Scene(sc.spec, dict(sc.models), sc.placements[:1], sc.textures, sc.ground)
        many = len(map_import.mapb(sc, TEMPLATE_SGO)) + len(map_import.mapo(sc))
        few = len(map_import.mapb(one, TEMPLATE_SGO)) + len(map_import.mapo(one))
        self.assertLess(many - few, 1000)


class Spec(unittest.TestCase):
    def test_refuses_bad_fields(self) -> None:
        for bad in ({**SPEC, 'name': 'lower'}, {**SPEC, 'weathers': []}, {**SPEC, 'extra': 1},
                    {**SPEC, 'materials': {'x': {'hardness': 9}}}, {**SPEC, 'ground_step': 0.0}):
            with self.assertRaises(map_import.ImportError_):
                map_import.parse_spec(bad)

    def test_defaults(self) -> None:
        s = map_import.parse_spec({'name': 'MI_A01', 'donor': 'IG_HEIGEN601', 'weathers': ['fine']})
        self.assertEqual((s.weathers, s.step, s.default_hardness, s.piece), (['FINE'], 2.0, 1, 'mi_a01_ground'))


class Classify(unittest.TestCase):
    def test_prefixes(self) -> None:
        c = map_import.classify
        self.assertEqual([c(n, {'Terrain'}) for n in ('GROUND_x', 'Terrain', 'Terrain.002', 'COL_a', 'NOCOL_a',
                                                       'SPAWN_p', 'ROUTE_r_1', 'house')],
                         ['ground', 'ground', 'ground', 'col', 'nocol', 'spawn', 'route', None])
        with self.assertRaises(map_import.ImportError_):
            c('MAT_stone', set())


class Ground(SceneCase):
    def test_large_flat_lattice_uses_a_smaller_nav_mesh(self) -> None:
        from dataclasses import replace
        import import_navmesh
        h = np.zeros((171, 211))
        scene = replace(self.sc, placements=[], ground_bodies=[],
                        ground=replace(self.sc.ground, heights=h, x0=0., z0=0., step=1.))
        mesh = import_navmesh.geometry(scene, False)
        self.assertLessEqual(2*len(mesh.faces)-1, 65535)
        self.assertGreaterEqual(mesh.vertices[:, 0].max(), 206.)
        self.assertGreaterEqual(mesh.vertices[:, 2].max(), 166.)
        self.assertTrue((mesh.vertices[:, 1] == 0.).all())

    def test_navigation_detours_around_model_collision(self) -> None:
        from scipy.sparse import coo_matrix
        from scipy.sparse.csgraph import breadth_first_order
        import import_navmesh
        mesh = import_navmesh.geometry(self.sc, False)
        p = mesh.vertices[mesh.faces].mean(axis=1)
        first, last = (np.argmin((p[:, 0]-x)**2+(p[:, 2]-20)**2) for x in (6, 35))
        interior = np.flatnonzero(mesh.opposite >= 0)
        graph = coo_matrix((np.ones(len(interior)), (interior//3, mesh.opposite[interior]//3)),
                           shape=(len(p), len(p)))
        reached, parents = breadth_first_order(graph, first, directed=False)
        self.assertIn(last, reached)
        path = [last]
        while path[-1] != first:
            path.append(parents[path[-1]])
        # BuildingA occupies x=15..25, z=15..25. The connected route goes past one side of it.
        route = p[path]
        crossing = route[(route[:, 0] > 15) & (route[:, 0] < 25), 2]
        self.assertGreater(len(crossing), 0)
        self.assertTrue(((crossing < 15) | (crossing > 25)).all())

    def test_large_agent_needs_more_headroom(self) -> None:
        from dataclasses import replace
        import import_navmesh
        scene = replace(self.sc, placements=[], ground_bodies=[('bridge', np.array(
            [[[-10,3.5,-10], [-10,3.5,10], [10,3.5,10]], [[-10,3.5,-10], [10,3.5,10], [10,3.5,-10]]]))])
        g = scene.ground
        row, col = int(-g.z0 / g.step), int(-g.x0 / g.step)
        self.assertTrue(import_navmesh.walkable(scene, False)[row, col])
        self.assertFalse(import_navmesh.walkable(scene, True)[row, col])

    def test_no_walk_faces_inside_closed_building(self) -> None:
        from dataclasses import replace
        import import_navmesh
        p, _, tri = box((-12, -4, -12), (12, 12, 12))
        scene = replace(self.sc, placements=[], ground_bodies=[('closed', p[tri])])
        g = scene.ground
        row, col = int(-g.z0 / g.step), int(-g.x0 / g.step)
        self.assertFalse(import_navmesh.walkable(scene, False)[row, col])
    def test_lattice(self) -> None:
        g = self.sc.ground
        rows, cols = g.heights.shape
        self.assertEqual(((rows - 1) % 20, (cols - 1) % 20), (0, 0))
        self.assertEqual((g.x0, g.z0, g.step), (-50.0, -50.0, 2.0))
        xs = g.x0 + np.arange(cols) * g.step
        inside = xs <= 50.0 + 1e-9
        np.testing.assert_allclose(g.heights[:51][:, inside], np.broadcast_to(slope(xs[inside]), (51, inside.sum())),
                                   atol=1e-6)
        self.assertGreater(g.filled, 0)            # 100 m padded to 120 m: the rim beyond is filled
        self.assertFalse(np.isnan(g.heights).any())
        self.assertLess(g.resample['max'], 1e-6)   # a plane: the lattice is exact
        self.assertEqual([(lay['material'], lay['hardness'], lay['tile']) for lay in g.layers],
                         [('MAT_grass', 0, 8.0)])
        self.assertTrue((g.layer == 0).all())

    def test_rasterize_highest(self) -> None:
        t = np.array([[[0, 0, 0], [4, 0, 0], [0, 0, 4]], [[0, 3, 0], [4, 3, 0], [0, 3, 4]]], float)
        h, owner = map_import.rasterize(t, 0.0, 0.0, 1.0, 5, 5)
        self.assertEqual((h[0, 0], owner[0, 0]), (3.0, 1))
        self.assertTrue(np.isnan(h[4, 4]))


class Objects(SceneCase):
    def test_models(self) -> None:
        ms = list(self.sc.models.values())
        self.assertEqual([m.node for m in ms], ['BuildingA', 'BuildingB.001', 'NOCOL_lamp'])
        a, b, lamp = ms
        self.assertEqual(self.sc.placements[0].pos, (20.0, 1.0, 20.0))
        self.assertTrue(a.from_render)
        self.assertEqual(len(a.collision), 12)
        np.testing.assert_allclose(np.concatenate([p.pos for p in a.parts]).min(0), [-5, 0, -5], atol=1e-6)
        self.assertFalse(b.from_render)            # its COL_ child replaced it
        self.assertEqual(len(b.collision), 12)
        self.assertGreater(np.abs(b.collision).max(), 6.0)   # the larger (turned) collision box, model space
        self.assertEqual((len(lamp.collision), lamp.from_render), (0, False))
        self.assertEqual([m.hardness for m in ms], [2, 2, 1])
        self.assertEqual([b for b, _t in self.sc.ground_bodies], ['mi_testfield_ground.col_wall'])

    def test_textures(self) -> None:
        tx = list(self.sc.textures.values())
        self.assertEqual([t.name for t in tx], ['mi_testfield_t0000', 'mi_testfield_t0001'])
        self.assertEqual(tx[0].rgba.shape, (16, 16, 4))
        gray = round(0.5 ** (1 / 2.2) * 255)
        self.assertEqual(tuple(tx[0].rgba[0, 0]), (gray, gray, gray, 255))
        self.assertEqual(self.sc.ground.layers[0]['rgba'].shape, (map_import.COLOR_SIZE, map_import.COLOR_SIZE, 4))
        self.assertEqual(tuple(self.sc.ground.layers[0]['rgba'][100, 100]), (40, 160, 0, 255))


class Points(SceneCase):
    def test_spawns_routes(self) -> None:
        sp = self.sc.spawns
        self.assertEqual(list(sp), ['player', 'enemy'])
        pos, face = sp['player']
        np.testing.assert_allclose(pos, (0, 1, 0), atol=1e-6)
        np.testing.assert_allclose(face, (10, 1, 0), atol=1e-6)        # +Z turned 90 degrees: +X
        self.assertEqual(self.sc.routes, {'patrol': [(0.0, 0.5, -10.0), (10.0, 0.5, -10.0), (20.0, 0.5, -10.0)]})

    def test_mission_rmpa(self) -> None:
        import rmpa_legacy
        data = map_import.mission_rmpa(self.sc)
        t, _ = rmpa_legacy.decode6(data)
        self.assertEqual(rmpa_legacy.encode6(t), data)
        sets = t['points']['list'][0]['items']
        self.assertEqual([s['name'] for s in sets], ['player', 'enemy'])
        self.assertEqual(struct.unpack('>f', sets[1]['items'][0]['pos'][0])[0], 30.0)
        sec = t['routes']['list'][0]
        self.assertEqual([(r['name'], r['idx']) for r in sec['routes']], [('patrol', [0, 1, 2])])
        self.assertEqual([w['links'] for w in sec['wps']], [[1], [2], []])
        ids = [p['id'] for s in sets for p in s['items']] + [w['id'] for w in sec['wps']]
        self.assertEqual(len(ids), len(set(ids)))


class Layout(SceneCase):
    def test_mapb_mapo(self) -> None:
        mb = bigmap.MapB(map_import.mapb(self.sc, TEMPLATE_SGO))
        mo = bigmap.MapO(map_import.mapo(self.sc))
        names = ['mi_testfield_ground.fmep', 'mi_testfield_m0000.mdx', 'mi_testfield_m0001.mdx',
                 'mi_testfield_m0002.mdx']
        self.assertEqual([mb.def_name(mb.def_index(i)) for i in range(mb.rec_n)], names)
        self.assertEqual([mb.def_type(k) for k in range(mb.def_n)], [3, 1, 1, 1])
        self.assertEqual(mb.pos(0), (0.0, 0.0, 0.0))
        self.assertEqual(mb.pos(1), (20.0, 1.0, 20.0))
        self.assertEqual(len({mb.guid(i) for i in range(mb.rec_n)}), mb.rec_n)
        self.assertEqual((mo.ent_n, mo.obj_n), (4, 4))
        e0 = struct.unpack_from('<3if3i', mo.raw, mo.ent_off)
        self.assertEqual(struct.unpack_from('<2i', mo.raw, mo.ent_off + e0[0]), (0, 8))   # the terrain's empty pair
        self.assertEqual(e0[1:3], (0, 0))
        for i in range(1, 4):
            e = mo.ent_off + i * bigmap.ENT
            _, rel, cnt = struct.unpack_from('<3i', mo.raw, e)
            self.assertEqual(cnt, 1)
            st = e + rel + struct.unpack_from('<i', mo.raw, e + rel)[0]
            name_rel = struct.unpack_from('<i', mo.raw, st + 0x20)[0]
            end = mo.raw.index(b'\0\0', st + name_rel)
            end += (end - st - name_rel) % 2
            self.assertEqual(mo.raw[st + name_rel:end].decode('utf-16le'), f'mi_testfield_m{i - 1:04d}.mdb')

    def test_color_array(self) -> None:
        import sk_map
        data = map_import.color_array([lay['rgba'] for lay in self.sc.ground.layers])
        w, h, mips, slices, _stride = sk_map._color_array_layout(data)
        self.assertEqual((w, h, mips, slices), (512, 512, 10, 2))

    def test_mapinfo(self) -> None:
        d = json.loads(map_import.mapinfo(self.sc))
        self.assertEqual(d['layers'], [{'slice': 0, 'material': 'MAT_grass', 'hardness': 0}])
        self.assertEqual(d['models']['mi_testfield_m0002'], {'node': 'NOCOL_lamp', 'hardness': 1, 'instances': 1})


class Refusals(unittest.TestCase):
    def test_no_ground(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            gl = Glb()
            p, n, t = box((0, 0, 0), (1, 1, 1))
            gl.node('house', gl.mesh(p, n, t, gl.material('m')))
            gl.write(os.path.join(tmp, 'a.glb'))
            with self.assertRaises(map_import.ImportError_):
                map_import.scene_of(os.path.join(tmp, 'a.glb'), map_import.parse_spec(SPEC), quiet)

    def test_unknown_material(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            gl = Glb()
            gp, gn, guv, gt = ground_grid()
            gl.node('GROUND_a', gl.mesh(gp, gn, gt, gl.material('MAT_lava'), guv))
            gl.write(os.path.join(tmp, 'a.glb'))
            with self.assertRaises(map_import.ImportError_):
                map_import.scene_of(os.path.join(tmp, 'a.glb'), map_import.parse_spec(SPEC), quiet)


class FakeArchives:
    def __init__(self, _root: str) -> None:
        pass

    def read(self, name: str) -> bytes:
        if name.startswith('IG_HEIGEN601'):
            return f'stock {name}'.encode()
        raise KeyError(name)


class Install(unittest.TestCase):
    def pack(self, game: str, files: dict[str, bytes]) -> str:
        import hashlib
        pack = os.path.join(game, 'pack')
        os.makedirs(pack)
        for fn, data in files.items():
            with open(os.path.join(pack, fn), 'wb') as f:
                f.write(data)
        entry = {'donor': 'IG_HEIGEN601', 'weathers': ['FINE'], 'label': 't',
                 'files': {fn: hashlib.sha256(d).hexdigest() for fn, d in files.items()}}
        with open(os.path.join(pack, map_import.INDEX), 'w', encoding='utf-8') as f:
            json.dump({'version': map_import.VERSION, 'maps': {'MI_T01': entry}}, f)
        return pack

    def test_install_and_remove(self) -> None:
        import ledger
        with tempfile.TemporaryDirectory() as game:
            pack = self.pack(game, {'MI_T01.MAC': b'mac', 'MI_T01.RAB': b'rab'})
            with mock.patch.object(map_import.obj_model, 'model_dir', return_value=pack), \
                    mock.patch('edf41_maps.Archives', FakeArchives):
                written, skipped = map_import.install(game, say=quiet)
            self.assertEqual(skipped, [])
            led = ledger.Ledger(game)
            rels = sorted(os.path.relpath(p, os.path.join(game, 'Mods')).replace(os.sep, '/') for p in written)
            self.assertEqual(rels, sorted(['MAP/MI_T01.MAC', 'MAP/MI_T01.RAB', 'MAP/MI_T01_FINE.MAE',
                                           'MAP/MI_T01_FINE.RAB'] + [f'MAP/MI_T01.{n}' for n in map_import.NAVMESH]))
            with open(led.disk('MAP/MI_T01_FINE.MAE'), 'rb') as f:
                self.assertEqual(f.read(), b'stock IG_HEIGEN601_FINE.MAE')
            deleted, kept = map_import.remove(game)
            self.assertEqual((len(deleted), kept), (len(written), []))
            self.assertFalse(os.path.exists(led.disk('MAP/MI_T01.MAC')))

    def test_pack_navigation_is_installed_as_one_set(self) -> None:
        with tempfile.TemporaryDirectory() as game:
            nav = {f'MI_T01.{s}': f'generated {s}'.encode() for s in map_import.NAVMESH}
            pack = self.pack(game, dict(nav, **{'MI_T01.MAC': b'mac'}))
            with mock.patch.object(map_import.obj_model, 'model_dir', return_value=pack), \
                    mock.patch('edf41_maps.Archives', FakeArchives):
                _, skipped = map_import.install(game, say=quiet)
            self.assertEqual(skipped, [])
            for fn, data in nav.items():
                self.assertEqual((Path(game)/'Mods'/'MAP'/fn).read_bytes(), data)

    def test_tampered_file_skipped(self) -> None:
        with tempfile.TemporaryDirectory() as game:
            pack = self.pack(game, {'MI_T01.MAC': b'mac'})
            with open(os.path.join(pack, 'MI_T01.MAC'), 'wb') as f:
                f.write(b'changed')
            with mock.patch.object(map_import.obj_model, 'model_dir', return_value=pack), \
                    mock.patch('edf41_maps.Archives', FakeArchives):
                written, skipped = map_import.install(game, say=quiet)
            self.assertEqual((written, [n for n, _ in skipped]), ([], ['MI_T01']))

    def test_foreign_file_kept(self) -> None:
        import ledger
        with tempfile.TemporaryDirectory() as game:
            pack = self.pack(game, {'MI_T01.MAC': b'mac'})
            ledger.Ledger(game).put('edf41maps', 'MAP/MI_T01.MAC', b'someone else')
            with mock.patch.object(map_import.obj_model, 'model_dir', return_value=pack), \
                    mock.patch('edf41_maps.Archives', FakeArchives):
                written, skipped = map_import.install(game, say=quiet)
            self.assertEqual((written, [n for n, _ in skipped]), ([], ['MI_T01']))


@unittest.skipUnless(gamedir.find() is not None, 'EDF6 not installed')
class EndToEnd(unittest.TestCase):
    """The whole build from EDF6's template / donors into a temporary pack, read back."""

    def test_build(self) -> None:
        import mdb
        import sgo
        import fmb
        with tempfile.TemporaryDirectory() as tmp:
            glb, spec = os.path.join(tmp, 'scene.glb'), os.path.join(tmp, 'map.json')
            make_scene(glb)
            with open(spec, 'w', encoding='utf-8') as f:
                json.dump(SPEC, f)
            index = map_import.build(glb, spec, tmp, say=quiet)
            entry = index['maps']['MI_TESTFIELD']
            folder = os.path.join(tmp, map_import.MODEL_DIR)
            self.assertEqual(set(entry['files']), {'MI_TESTFIELD.MAC', 'MI_TESTFIELD.MAD', 'MI_TESTFIELD.MAPINFO.JSON',
                                                   'MI_TESTFIELD.RAB', 'MI_TESTFIELD_GROUND.FMB'} |
                             {f'MI_TESTFIELD.{s}' for s in map_import.NAVMESH})
            self.assertEqual(entry['render_collision'], ['mi_testfield_m0000'])
            self.assertEqual(entry['player_spawn'], 'player')
            files = {}
            for fn in entry['files']:
                with open(os.path.join(folder, fn), 'rb') as f:
                    files[fn] = f.read()
            errors, _notes = map_import.check('MI_TESTFIELD', files, entry['render_collision'])
            self.assertEqual(errors, [])
            m = bigmap.Marc.parse(files['MI_TESTFIELD.MAC'])
            self.assertEqual([n for n, _ in m.files],
                             ['map.rmpa', 'elec_wire_default.erb', 'externals.sgo', 'map.mapb', 'map.mapo'])
            self.assertEqual(sgo.load(data=m.get('externals.sgo')), {'resource': ['mi_testfield_ground.fmb']})
            r = mdb.rab_read(files['MI_TESTFIELD.RAB'])
            self.assertTrue(mdb.folder_order_ok(r))
            names = [f.name for f in r.files]
            for want in ('mi_testfield_color.dds', 'mi_testfield_normal.dds', 'mi_testfield_m0000.mdb',
                         'mi_testfield_t0000.dds', 'mi_testfield_t0000.lod.dds'):
                self.assertIn(want, names)
            self.assertLess(names.index('mi_testfield_t0000.lod.dds'), names.index('mi_testfield_m0000.mdb'))
            self.assertEqual(len(fmb.parse(files['MI_TESTFIELD_GROUND.FMB']).leaves), 9)   # 120 m / 40 m leaves
            col = bigmap.Marc.parse(files['MI_TESTFIELD.MAD']).get('collision.hkt')
            import terrain_check
            bodies = set(terrain_check.Collision(col).bodies)
            self.assertEqual(bodies, {'mi_testfield_ground.mi_testfield_ground', 'mi_testfield_ground.col_wall',
                                      'mi_testfield_m0000.mi_testfield_m0000',
                                      'mi_testfield_m0001.mi_testfield_m0001'})
            with open(os.path.join(folder, entry['mission_rmpa']), 'rb') as f:
                self.assertEqual(f.read(4)[:4] != b'', True)
            trial = map_import.trial_mission('MI_TESTFIELD', entry, folder, gamedir.find())
            self.assertIn('CreatePlayer("player");'.encode('utf-8'), trial['MISSION.AC'])
            self.assertIn(b'PreloadMap("app:/Map/MI_TESTFIELD.mac", "fine", -1);', trial['MISSION.AC'])

    def test_stock_name_refused(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            glb, spec = os.path.join(tmp, 'scene.glb'), os.path.join(tmp, 'map.json')
            make_scene(glb)
            with open(spec, 'w', encoding='utf-8') as f:
                json.dump({**SPEC, 'name': 'IG_HEIGEN601'}, f)
            with self.assertRaises(map_import.ImportError_):
                map_import.build(glb, spec, tmp, say=quiet)


if __name__ == '__main__':
    unittest.main()
