"""Fast regression cases for incremental installs; never writes to the real game."""
from __future__ import annotations

from contextlib import ExitStack, redirect_stdout
import importlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parent.parent
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import buildcache
import crilayla
import installer
import ledger
import map_pack_index

KINDS = ('MAC', 'RAB', 'MAD', 'IDX')   # a map pack's files


def stand_in_fortress(stack: ExitStack) -> dict[str, bytes]:
    """Replace just the archive and data conversion. Keep installation, ownership and removal real."""
    from types import SimpleNamespace
    import fortress_aa
    files = {path: path.encode('ascii') for path in fortress_aa.STOCK}
    archive = SimpleNamespace(read=lambda folder, name: files[folder + '/' + name])
    stack.enter_context(patch.object(fortress_aa, 'rootcpk', SimpleNamespace(Game=lambda root: archive)))
    stack.enter_context(patch.object(fortress_aa, 'tune', lambda data, spec: data))
    return files


def mods_only_maps(stack: ExitStack) -> None:
    """The stand-in game's archives hold no stock maps: every reader of the map folder sees Mods/MAP alone."""
    import make_map_underlay
    import rootcpk
    for module, name in ((make_map_underlay, 'Maps'), (rootcpk, 'MapOverlay')):
        class ModsOnly(getattr(module, name)):
            def __init__(self, root: str) -> None:
                self.root = root
                self.mods = os.path.join(root, 'Mods', 'MAP')
                self.stock: dict[str, str] = {}
        stack.enter_context(patch.object(module, name, ModsOnly))


def cri_stream(tokens: list[int | tuple[int, int]]) -> tuple[bytes, bytes]:
    """Tiny CRILAYLA fixture encoder with literals, overlapping runs and extended lengths."""
    import struct
    bits = ''
    decoded = bytearray()
    for token in tokens:
        if isinstance(token, int):
            bits += '0' + format(token, '08b')
            decoded.append(token)
            continue
        distance, length = token
        bits += '1' + format(distance - 3, '013b')
        remaining = length - 3
        for width in (2, 3, 5, 8):
            part = min(remaining, (1 << width) - 1)
            bits += format(part, f'0{width}b')
            remaining -= part
            if part != (1 << width) - 1:
                break
        else:
            while remaining >= 255:
                bits += '1' * 8
                remaining -= 255
            bits += format(remaining, '08b')
        for _ in range(length):
            decoded.append(decoded[-distance])
    bits += '0' * (-len(bits) % 8)
    stream = bytes(int(bits[i:i + 8], 2) for i in range(0, len(bits), 8))[::-1]
    prefix = bytes(range(256))
    return b'CRILAYLA' + struct.pack('<II', len(decoded), len(stream)) + stream + prefix, prefix + decoded[::-1]


class RealPlaces:
    """A small model pack of real places over the two installs that read it (tools/worldhires_pack.py, tools/worldbuildings_pack.py):
    their checks, ledger, memo and releases run for real, what reads Root.cpk or makes meshes stands in."""

    def __init__(self, folder: Path, stack: ExitStack) -> None:
        import placenav
        import streamworld
        import worldbuildings_pack as wb
        import worldhires_pack as wp
        self.wb, self.wp, self.made = wb, wp, []
        self.base = {f'MAP/{streamworld.RANGE_MAP}.MAC': b'base map'}
        self.nav = placenav.SUFFIXES
        index = map_pack_index.write([])
        self.folders = {wp.MODEL_DIR: folder / wp.MODEL_DIR, wb.MODEL_DIR: folder / wb.MODEL_DIR}
        for d in self.folders.values():
            d.mkdir(parents=True)

        def make(place: str, plan: bytes, *_rest: bytes) -> dict[str, bytes]:
            self.made.append(place)
            return {f'AF_PLACE_{place}.PROPS': plan, **{f'EDF6BLD_{place}_P00_P00.{k}': index if k == 'IDX' else plan for k in KINDS}}
        for module, name, value in (
                (wp.obj_model, 'model_dir', lambda n: str(self.folders[n]) if n in self.folders else None),
                (wp.streamworld, 'range_assets', lambda _root: self.base), (wb, 'make', make),
                (wb, 'navigation', lambda place, *_rest: {f'AF_PLACE_{place}.{k}': k.encode() for k in placenav.SUFFIXES}),
                (wb, '_donors', lambda _root: (b'mad', b'mac', {'NAVMESH': b'n', 'NAVMESH_H': b'h'})),
                (wb.model_workers, 'workers_for', lambda *_a: 1)):   # made in this process: the stand-ins are this one's
            stack.enter_context(patch.object(module, name, value))

    def hold(self, *places: str) -> None:
        """The model pack holds these places and no other."""
        ground, plans = self.folders[self.wp.MODEL_DIR], self.folders[self.wb.MODEL_DIR]
        for d in (ground, plans):
            for p in d.iterdir():
                p.unlink()
        for name in (self.wp.PACK_FILE, self.wp.SURFACE_FILE, *(f'EDF6WOOD_TREES.{k}' for k in KINDS),
                     *(f'AF_PLACE_{p}.{k}' for p in places for k in ('STREAM', 'WOODS'))):
            (ground / name).write_bytes(map_pack_index.write([]) if name.endswith('.IDX') else name.encode())
        for p in places:
            (plans / f'AF_PLACE_{p}.BLDG').write_bytes(p.encode())
        self.wp.write_index(str(ground))
        self.wb.write_index(str(plans))

    @staticmethod
    def of(path: Path) -> bool:
        return path.name.upper().startswith(('AF_PLACE_', 'AF_STREAM_', 'EDF6BLD_', 'EDF6WOOD_', 'EDF6VEHICLECREW.WORLDBUILDINGS'))

    def files(self, *places: str) -> set[str]:
        """What Mods/MAP holds of these places."""
        return {n.upper() for n in (*(rel.split('/')[1] for rel in self.base), self.wb.MEMO_FILE,
                                    *(f'EDF6WOOD_TREES.{k}' for k in KINDS),
                                    *(f'AF_PLACE_{p}.{k}' for p in places for k in ('STREAM', 'PROPS', 'PACKS', *self.nav)),
                                    *(f'EDF6BLD_{p}_P00_P00.{k}' for p in places for k in KINDS))}


class IncrementalTests(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.game = Path(self.temp.name)
        (self.game / 'Root.cpk').write_bytes(b'root')
        (self.game / 'Chunk02.cpk').write_bytes(b'map')
        self.recipe = {g: 'recipe-1' for g in buildcache.GROUPS}
        self.mock = patch.object(buildcache, 'recipes', lambda: self.recipe.copy())
        self.mock.start()
        self.addCleanup(self.mock.stop)

    def seed(self, group: str = 'chute') -> None:
        cache = buildcache.Cache(str(self.game))
        self.assertFalse(cache.current(group))
        files = {f'OBJECT/{group}.SGO': group.encode()}
        led = ledger.Ledger(str(self.game))
        for rel, blob in files.items():
            led.put(group, rel, blob)
        cache.record(group, files)
        cache.save()

    def test_ported_weapon_cache_tracks_used_sources_and_registry(self) -> None:
        from dataclasses import replace
        from types import SimpleNamespace
        import legacy_assets
        import mapcache
        import ported_weapons as pw

        port = replace(pw.PORTS[0], source='edf6', sgo='CALL.SGO', assets={'OBJECT/M.MRAB': 'OBJECT/M.RAB'})
        stock = {'WEAPON/CALL.SGO': b'first'}
        bundled = {}
        old_files = {'OBJECT/M.RAB': b'donor'}
        index = [('WEAPON', 'A.SGO'), ('WEAPON', 'B.SGO')]
        with (patch.dict(os.environ, {mapcache.ENV: str(self.game / 'memo')}),
              patch.object(pw.rootcpk, 'Game', return_value=SimpleNamespace(cpk=SimpleNamespace(index=index))),
              patch.object(pw, 'PORTS', (port,)), patch.object(pw, 'game_root', return_value=None) as find_game,
              patch.object(pw, '_old_file', side_effect=lambda root, rel: old_files[rel]),
              patch.object(legacy_assets, 'convert', side_effect=lambda rel, data: b'converted:' + data),
              patch.object(pw, '_bundled_file', side_effect=lambda name: bundled.get(name)),
              patch.object(pw, 'build_sgo', wraps=pw.build_sgo) as generate):
            out, why = pw.build(str(self.game), stock.__getitem__)
            self.assertFalse(out)
            self.assertIn(port.id, why)
            self.assertEqual(pw.build(str(self.game), stock.__getitem__), (out, why))
            self.assertEqual(generate.call_count, 1)
            bundled['OBJECT/M.MRAB'] = b'model'
            out, why = pw.build(str(self.game), stock.__getitem__)
            self.assertFalse(why)
            self.assertEqual(out[port.id], {pw.sgo_file(port): b'first', 'OBJECT/M.MRAB': b'model'})
            stock['WEAPON/CALL.SGO'] = b'other'
            self.assertEqual(pw.build(str(self.game), stock.__getitem__)[0][port.id][pw.sgo_file(port)], b'other')
            bundled['OBJECT/M.MRAB'] = b'edited'
            self.assertEqual(pw.build(str(self.game), stock.__getitem__)[0][port.id]['OBJECT/M.MRAB'], b'edited')
            with patch.object(pw, 'PORTS', (replace(port, id='DIFFERENT'),)):
                self.assertIn('DIFFERENT', pw.build(str(self.game), stock.__getitem__)[0])
            self.assertEqual(generate.call_count, 5)
            bundled.clear()
            find_game.side_effect = lambda game, root: 'old' if game.key == port.game else None
            self.assertEqual(pw.build(str(self.game), stock.__getitem__)[0][port.id]['OBJECT/M.MRAB'], b'converted:donor')
            old_files.clear()
            self.assertIn(port.id, pw.build(str(self.game), stock.__getitem__)[1])
            index.reverse()
            self.assertIn(port.id, pw.build(str(self.game), stock.__getitem__)[1])
            self.assertEqual(generate.call_count, 8)

    def check_default_migration_lifecycle(self, existing: bool) -> None:
        shipped = (ROOT / 'EDF6VehicleCrew.ini').read_bytes()
        path = self.game / 'Mods/Plugins/EDF6VehicleCrew.ini'
        if existing:
            path.parent.mkdir(parents=True)
            path.write_bytes(shipped)
        with redirect_stdout(io.StringIO()):
            installer.install_plugin(str(self.game), b'plugin', shipped)
        installed = path.read_text(encoding='utf-8-sig')
        self.assertIn(installer.DEFAULTS_MARK, installed)
        for key in installer.NEW_DEFAULTS[installer.SECTION]:
            with self.subTest(existing=existing, key=key):
                lines = installed.splitlines()
                line = installer._keys(lines)[key.lower()]
                lines[line] = f'{key}=0'
                disabled = '\n'.join(lines) + '\n'
                path.write_bytes(disabled.encode('utf-8'))
                with redirect_stdout(io.StringIO()):
                    installer.install_plugin(str(self.game), b'updated plugin', shipped)
                self.assertEqual(path.read_bytes(), disabled.encode('utf-8'))

    def test_fresh_install_keeps_later_disabled_features(self) -> None:
        self.check_default_migration_lifecycle(existing=False)

    def test_current_defaults_keep_later_disabled_features(self) -> None:
        self.check_default_migration_lifecycle(existing=True)

    def test_current_and_changed_outputs(self) -> None:
        self.seed()
        self.assertTrue(buildcache.Cache(str(self.game)).current('chute'))
        path = self.game / 'Mods/OBJECT/CHUTE.SGO'
        path.write_bytes(b'other')  # same length as original
        self.assertFalse(buildcache.Cache(str(self.game)).current('chute'))
        path.unlink()
        self.assertFalse(buildcache.Cache(str(self.game)).current('chute'))

    def test_recipe_and_archive_invalidation_are_grouped(self) -> None:
        self.seed('chute')
        self.seed('bigmap')
        self.recipe['chute'] = 'recipe-2'
        self.assertFalse(buildcache.Cache(str(self.game)).current('chute'))
        self.assertTrue(buildcache.Cache(str(self.game)).current('bigmap'))
        (self.game / 'Chunk02.cpk').write_bytes(b'changed archive')
        self.assertFalse(buildcache.Cache(str(self.game)).current('bigmap'))

    def test_missing_ownership_and_corrupt_manifest(self) -> None:
        self.seed()
        ledger.Ledger(str(self.game))._clear()
        self.assertFalse(buildcache.Cache(str(self.game)).current('chute'))
        path = self.game / 'Mods' / buildcache.MANIFEST
        for raw in ('{', '[]', '{"version":1,"groups":{"chute":null}}'):
            path.write_text(raw)
            self.assertFalse(buildcache.Cache(str(self.game)).current('chute'))

    def test_external_model_added_modified_removed(self) -> None:
        import obj_model
        with patch.object(obj_model, 'model_roots', lambda: [str(self.game / 'models')]):
            self.seed('drill')
            self.assertTrue(buildcache.Cache(str(self.game)).current('drill'))
            folder = self.game / 'models/drill_tank'
            folder.mkdir(parents=True)
            model = folder / 'drill_tank.obj'
            model.write_bytes(b'first')
            self.assertFalse(buildcache.Cache(str(self.game)).current('drill'))
            cache = buildcache.Cache(str(self.game))
            cache.current('drill')
            cache.record('drill', {'OBJECT/DRILL.SGO': b'drill'})
            cache.save()
            self.assertTrue(buildcache.Cache(str(self.game)).current('drill'))
            model.write_bytes(b'other')
            self.assertFalse(buildcache.Cache(str(self.game)).current('drill'))
            model.unlink()
            self.assertFalse(buildcache.Cache(str(self.game)).current('drill'))

    def test_unreadable_foreign_texture_path_is_absent_not_fatal(self) -> None:
        """An MTL map_Kd naming another machine's drive that exists here but cannot be read (WinError 1117) must
        not abort the install: it is recorded as absent and obj_model falls back to the same-named texture."""
        import obj_model
        foreign = Path(tempfile.mkdtemp())
        self.addCleanup(lambda: __import__('shutil').rmtree(foreign, ignore_errors=True))
        bad = os.path.abspath(str(foreign / 'Vehicle504_tankdf02.dds'))

        def broken(real):
            def wrapper(path, *args, **kwargs):
                if os.path.abspath(os.fspath(path)) == bad:
                    raise OSError(1117, 'The request could not be performed because of an I/O device error', bad)
                return real(path, *args, **kwargs)
            return wrapper

        folder = self.game / 'models/drill_tank'
        folder.mkdir(parents=True)
        (folder / 'drill_tank.obj').write_text('mtllib drill_tank.mtl\n')
        (folder / 'drill_tank.mtl').write_text(f'newmtl body\nmap_Kd {bad}\n')
        (folder / 'vehicle504_tankdf02.dds').write_bytes(b'dds')
        real_resolve = Path.resolve

        def resolve(self_path, *args, **kwargs):
            if os.path.abspath(str(self_path)) == bad:
                raise OSError(1117, 'I/O device error', bad)
            return real_resolve(self_path, *args, **kwargs)

        with patch.object(os, 'stat', broken(os.stat)), patch.object(Path, 'resolve', resolve),                 patch.object(os.path, 'realpath', broken(os.path.realpath)):
            external = buildcache.model_external_inputs(str(folder))
            self.assertIn(bad, external)
            self.assertIsNone(external[bad])
            obj = obj_model.read_obj(str(folder / 'drill_tank.obj'))
            self.assertEqual(os.path.normcase(obj_model.texture_path(obj, 'body')),
                             os.path.normcase(str(folder / 'vehicle504_tankdf02.dds')))

    # This test counts local builds with fake archive/recipe data, including when invoked outside selftest.
    @patch.dict(os.environ, {'EDF6_PREBUILT': '0'})
    def test_second_install_never_builds_or_rewrites_cached_assets(self) -> None:
        import call_weapons
        import gen
        import make_bigmap
        import make_stock_stores
        with ExitStack() as stack, redirect_stdout(io.StringIO()):
            bundle = self.game / 'bundle'
            bundle.mkdir()
            (bundle / installer.GENERATOR).write_bytes(b'MZ fixture generator')
            plugins = {name: (b'dll', f'[{section}]\nBigWorld=0\n'.encode()) for name, section in installer.PLUGINS}
            dll, ini = plugins[installer.PLUGIN]
            plugins[installer.PLUGIN] = dll, ini + b'SupportVehicle_TANK_CREWED=HE,AP:25\n'
            for name, replacement in {'bundle_dir': lambda: str(bundle),
                                      'fresh_source_generator': lambda: None,  # exercise the packaged copy
                                      'check_loader': lambda g: None,
                                      'find_edf41': lambda g: None,   # a stand-in game: no EDF4.1 next to it
                                      'material_compat_wanted': lambda g: False,  # no native shader archive in this fixture
                                      'plugin_files': lambda: plugins,
                                      'wt_sound_files': lambda: {},
                                      'stack_weapons': lambda g: {},
                                      'build_autoturret': lambda g: ({}, False),
                                      'install_autoturret': lambda g, files, force: None}.items():
                stack.enter_context(patch.object(installer, name, replacement))
            stack.enter_context(patch.object(call_weapons, 'recover', lambda g: False))
            stack.enter_context(patch.object(installer.modfiles, 'game_running', return_value=False))
            # the stand-in builders below are this process's: the groups built here, one after the other (build_assets)
            stack.enter_context(patch.object(installer.model_workers, 'group_workers', lambda: 1))
            import rootcpk   # the installer points it at its game: not this stand-in, for the tests after this one
            stack.enter_context(patch.object(rootcpk, 'use', lambda root: None))
            stand_in_fortress(stack)
            shared = stack.enter_context(patch.object(call_weapons, 'install'))
            mission = stack.enter_context(patch.object(gen, 'install', return_value=[]))
            import support_loadout   # no Root.cpk here: its files stand in; its install (skip unchanged) runs for real
            loadout = stack.enter_context(patch.object(support_loadout, 'build',
                                                       return_value={'OBJECT/EDF6VC_LO_TANK_4000000000000C81.SGO': b'loaded tank'}))
            stack.enter_context(patch.object(make_stock_stores, 'remove', lambda g: ([], [])))
            import make_stock_holds   # no Root.cpk here: its file stands in; its install (skip unchanged) runs for real
            stack.enter_context(patch.object(make_stock_holds, 'build', return_value=({'WEAPON/FAKE_SHOTGUN.SGO': b'held'}, [])))
            import make_edf5_campaign   # no Root.cpk here to append to: its files stand in, its install runs for real
            stack.enter_context(patch.object(make_edf5_campaign, 'build', lambda g, campaign=True, test_range=True, root41=None, skip41=(), underlaid=None: (
                {rel: b'stub' for rel in make_edf5_campaign.FILES}, make_edf5_campaign.Contents(3, 6),
                {'rows': [], 'skipped': []})))
            stack.enter_context(patch.object(make_edf5_campaign.modfiles, 'refuse_while_running', lambda *a, **k: None))
            import make_zw_classes   # no Root.cpk here: its files stand in; its install (skip unchanged) runs for real
            stack.enter_context(patch.object(make_zw_classes, 'build', return_value={rel: b'zw class' for rel in make_zw_classes.ASSETS}))
            import make_zw_vehicles   # the same for the Vehicler's vehicles
            stack.enter_context(patch.object(make_zw_vehicles, 'build', return_value={'OBJECT/EDF6VC_ZW_HSTVL.SGO': b'zw vehicle'}))
            import make_air_raider_npc   # the same for the Air Raider support soldier's bodies
            stack.enter_context(patch.object(make_air_raider_npc, 'build', return_value={rel: b'air raider' for rel in make_air_raider_npc.ASSETS}))
            # the map steps: Chunk02.cpk here is a stand-in, no stock maps to read; their ledger install and the pool run for real
            import make_destruct_data
            mods_only_maps(stack)
            stack.enter_context(patch.object(make_destruct_data, 'plan', return_value=([], [])))
            places = RealPlaces(self.game / 'models', stack)   # of the model folders these two alone, whatever this machine has
            places.hold('PRAGUE', 'SAKAE')
            builders = {}
            for group in buildcache.GROUPS:
                module = buildcache.tool(group)   # make_<group>, an X-Morph unit's builder
                files = {f'OBJECT/{group}.MRAB' if group == 'optics' else f'OBJECT/{group}.SGO': group.encode()}
                if group == 'optics':
                    # a gold vehicle's gun models are the optics' too (make_optics: 'models' are its MRAB and RAB): an
                    # update rebuilt them all every time when only its MRABs counted (2026-11-10)
                    files['WEAPON/EDF6VC_GOLD_OPTICS_GUN.RAB'] = b'gold gun'
                    stack.enter_context(patch.object(module, 'build_stock_redirects', return_value={}))
                    stack.enter_context(patch.object(module, 'install_stock_redirects', return_value=[]))
                value = (b'mac', {'part': b'map'}) if group == 'bigmap' else files
                builders[group] = stack.enter_context(patch.object(module, 'build_models' if group == 'optics' else 'build', return_value=value))
                if group != 'bigmap':
                    def write(game: str, data: dict[str, bytes], owner: str = group) -> list[str]:
                        led = ledger.Ledger(game)
                        return [led.put(owner, p, b) for p, b in data.items()]
                    stack.enter_context(patch.object(module, 'install_models' if group == 'optics' else 'install', write))
            installer.install(str(self.game))
            paths = list((self.game / 'Mods/OBJECT').glob('*')) + list((self.game / 'Mods/MAP').glob('*'))
            tank = self.game / 'Mods/OBJECT/EDF6VC_LO_TANK_4000000000000C81.SGO'
            self.assertIn(tank, paths)   # cleanup must retain the generated loadout named by the installed ini
            paths.append(self.game / 'Mods/WEAPON/FAKE_SHOTGUN.SGO')
            paths.append(self.game / 'Mods/Plugins' / installer.GENERATOR)
            self.assertEqual(paths[-1].read_bytes(), b'MZ fixture generator')
            self.assertEqual({p.name.upper() for p in paths if RealPlaces.of(p)}, places.files('PRAGUE', 'SAKAE'))
            self.assertEqual(places.made, ['PRAGUE', 'SAKAE'])
            timestamps = {p: p.stat().st_mtime_ns for p in paths}
            installer.install(str(self.game))
            self.assertEqual(places.made, ['PRAGUE', 'SAKAE'])   # neither made again
            self.assertEqual({g: b.call_count for g, b in builders.items() if b.call_count != 1}, {},
                             'a repeated install must reuse every asset group')
            installed = buildcache.Cache(str(self.game))
            for group in ('real_jets', 'barrage', 'aura_vehicles', 'dolls'):
                self.assertTrue(installed.current(group), group)
            self.assertEqual(timestamps, {p: p.stat().st_mtime_ns for p in paths})
            self.assertEqual(loadout.call_count, 2)   # rebuilt from the ini each time, written only the first
            self.assertEqual(shared.call_count, 2)  # mutable shared weapon table always checked/installed
            (self.game / 'Mods/OBJECT/CHUTE.SGO').unlink()
            # and a model pack with a new place, without an old one: the new one made alone, the old one's files gone
            places.hold('HAKONE', 'PRAGUE')
            installer.install(str(self.game))
            now = {p.name.upper(): p for p in (self.game / 'Mods/MAP').glob('*') if RealPlaces.of(p)}
            self.assertEqual((now.keys(), places.made), (places.files('HAKONE', 'PRAGUE'), ['PRAGUE', 'SAKAE', 'HAKONE']))
            rewritten = {n for n, p in now.items() if p in timestamps and p.stat().st_mtime_ns != timestamps[p]}
            self.assertEqual(rewritten, {importlib.import_module('worldbuildings_pack').MEMO_FILE.upper()})
            self.assertEqual(builders['chute'].call_count, 2)
            self.assertTrue(all(b.call_count == 1 for g, b in builders.items() if g != 'chute'))
            manifest = self.game / 'Mods' / buildcache.MANIFEST
            before_failure = manifest.read_bytes()
            self.recipe['chute'] = 'changed recipe'
            mission.side_effect = RuntimeError('interrupted mission install')
            with self.assertRaisesRegex(RuntimeError, 'interrupted'):
                installer.install(str(self.game))
            self.assertNotEqual(manifest.read_bytes(), before_failure)
            self.assertTrue(buildcache.Cache(str(self.game)).current('chute'))
            calls = builders['chute'].call_count
            with self.assertRaisesRegex(RuntimeError, 'interrupted'):
                installer.install(str(self.game))
            self.assertEqual(builders['chute'].call_count, calls)
            before_asset_failure = manifest.read_bytes()
            self.recipe['chute'] = 'another changed recipe'
            with patch.object(importlib.import_module('make_chute'), 'install', side_effect=OSError('asset write failed')):
                with self.assertRaisesRegex(OSError, 'asset write failed'):
                    installer.install(str(self.game))
            self.assertEqual(manifest.read_bytes(), before_asset_failure)
            self.assertFalse(buildcache.Cache(str(self.game)).current('chute'))

    def test_object_packs_are_left_as_written(self) -> None:
        """A pack of objects beside the maps (its .IDX: pylib/map_pack_index.py) is not one: its MAC has no map.mapb, so the
        underlay, the destruction data and the navigation stopped the install at the first; the texture pool took textures
        out of its RAB, whose CRC is in the place's .PACKS, and the plugin then put up no building."""
        from types import SimpleNamespace
        import edf41_maps
        import make_destruct_data
        import make_map_underlay
        import maptexpool
        import nav_geometry
        import mdb
        texture = [mdb.RabFile('same.dds', 0, 0, mdb.cmpl_compress(b'DDS ' + bytes(4096)))]
        maps = {f'{n}.{k}' for n in ('A_MAP', 'B_MAP') for k in ('MAC', 'MAD', 'RAB')}
        packs = {f'{n}.{k}' for n in ('EDF6BLD_X_m1_0', 'EDF6WOOD_TREES') for k in KINDS}
        rab = mdb.rab_write(mdb.Rab(0x200, ['TEXTURE'], texture))
        led = ledger.Ledger(str(self.game))
        for name in maps | packs:
            led.put('worldbuildings' if name in packs else 'worldhires', f'MAP/{name}',
                    rab if name.endswith('.RAB') else map_pack_index.write([]) if name.endswith('.IDX') else name.encode())
        folder = self.game / 'Mods/MAP'
        self.assertEqual(map_pack_index.packs(str(folder)), {'EDF6BLD_X_M1_0', 'EDF6WOOD_TREES'})
        with ExitStack() as stack, \
                patch.object(edf41_maps, 'Archives', lambda _root: SimpleNamespace(at={}, pack=None, why=None)):
            mods_only_maps(stack)
            self.assertEqual(make_map_underlay.Maps(str(self.game)).names(), ['A_MAP', 'B_MAP'])
            self.assertEqual(nav_geometry.Maps(str(self.game)).names(), ['A_MAP', 'B_MAP'])
            self.assertEqual(make_destruct_data.plan(str(self.game)), (['A_MAP', 'B_MAP'], []))
        before = {n: (folder / n).read_bytes() for n in packs}
        maptexpool.run(str(self.game), log=lambda _line: None)
        self.assertNotEqual((folder / 'A_MAP.RAB').read_bytes(), rab)           # the maps' pooled
        self.assertEqual({n: (folder / n).read_bytes() for n in packs}, before)

    def test_the_mission_list_offers_the_places_that_are_installed(self) -> None:
        """A place file another mod holds keeps the place out of Mods; its row stayed playable, asked of the model pack."""
        import make_edf5_campaign as campaign
        from types import SimpleNamespace
        with ExitStack() as stack:
            places = RealPlaces(self.game / 'models', stack)
            places.hold('PRAGUE', 'SAKAE')
            stack.enter_context(patch.object(campaign.bigworld_mission.streamworld, 'parse_place', lambda data: SimpleNamespace(
                data_hash=int(campaign.bigworld_mission.plans()[data.decode()[9:-7].lower()]['data'], 16))))
            root = str(self.game)

            def offered() -> tuple[list[str], str]:
                rows = campaign.place_rows(root)
                self.assertEqual(len(rows), len(campaign.bigworld_mission.plans()))   # a row is never dropped: rooms go by its number
                here = sorted(r['place'] for r in rows if campaign.available(r))
                self.assertEqual(set(campaign.place_files(rows)), {n for p in here for n in campaign.bigworld_mission.files(
                    p, campaign.bigworld_mission.plans()[p])})
                return here, campaign.places_note(rows) or ''

            def install() -> list[tuple[str, str]]:
                return places.wp.install(root)[1] + places.wb.install(root)[1]
            self.assertEqual(offered()[0], [])                                       # in the model pack, not in the game
            install()
            here, note = offered()
            self.assertEqual(here, ['prague', 'sakae'])
            self.assertEqual(note.count('\n'), 0)
            maps = self.game / 'Mods/MAP'
            for taken, left in (('AF_PLACE_SAKAE.PROPS', ['prague']), ('EDF6BLD_PRAGUE_P00_P00.RAB', ['sakae']),
                                ('AF_PLACE_SAKAE.STREAM', []), ('EDF6WOOD_TREES.MAC', [])):
                with self.subTest(taken):
                    (maps / taken).write_bytes(b"another mod's")
                    self.assertEqual(offered()[0], left)                             # as it is on disk, before any install
                    why = install()
                    self.assertEqual(offered()[0], left)
                    self.assertEqual(len(why), 1 if left else 2, why)                # one line, not one a place
                    self.assertIn(taken, why[0][1])
                    self.assertEqual((maps / taken).read_bytes(), b"another mod's")
                    (maps / taken).unlink()                                          # that mod is gone
                    install()
                    self.assertEqual(offered()[0], ['prague', 'sakae'])
        text = (Path(__file__).parent / 'installer.py').read_text(encoding='utf-8')
        self.assertLess(text.index('worldbuildings_pack.install(game)'), text.index('campaign = build_packs('))

    def test_crilayla_literals_and_overlapping_runs(self) -> None:
        for length in (3, 4, 5, 6, 12, 13, 43, 44, 299, 300, 555, 1024):
            for distance in (3, 5, 17):
                packed, expected = cri_stream(list(range(distance)) + [(distance, length), 211, (3, 33)])
                self.assertEqual(crilayla.decompress(packed), expected)

    def test_recipe_tracks_transitive_and_dynamic_imports(self) -> None:
        root = self.game / 'source'
        (root / 'tools').mkdir(parents=True)
        (root / 'pylib').mkdir()
        (root / 'testrange').mkdir()
        (root / 'tools/make_one.py').write_text('import shared\n')
        (root / 'tools/make_two.py').write_text('VALUE = 2\n')
        (root / 'pylib/shared.py').write_text("import importlib\nGENERATED = {'shape': 'geometry'}\ndef build(name):\n    return importlib.import_module(GENERATED[name])\n")
        geometry = root / 'pylib/geometry.py'
        geometry.write_text('VALUE = 1\n')
        with patch.object(buildcache, 'GROUPS', ('one', 'two')), patch.object(buildcache, 'RECIPE_ONLY', ()):
            before = buildcache.source_recipes(str(root))
            geometry.write_text('VALUE = 2\n')
            after = buildcache.source_recipes(str(root))
        self.assertNotEqual(before['one'], after['one'])
        self.assertEqual(before['two'], after['two'])

    def test_frozen_uses_bundled_recipes_without_source(self) -> None:
        self.mock.stop()
        plugin = self.game / 'plugin'
        plugin.mkdir()
        (plugin / buildcache.RECIPES).write_text(json.dumps(self.recipe))
        with patch.object(sys, 'frozen', True, create=True), patch.object(sys, '_MEIPASS', str(self.game), create=True):
            self.assertEqual(buildcache.recipes(), self.recipe)

    def test_vehicle_source_change_does_not_invalidate_map(self) -> None:
        before = buildcache.source_recipes(str(ROOT))
        original = Path.read_bytes

        def changed(path: Path) -> bytes:
            return original(path) + (b'\n# changed model\n' if path.name == 'centipede_model.py' else b'')

        with patch.object(Path, 'read_bytes', changed), patch.dict(buildcache._PARSED, clear=True):   # the per-process memo reads files once
            after = buildcache.source_recipes(str(ROOT))
        self.assertNotEqual(before['jets'], after['jets'])
        self.assertEqual(before['bigmap'], after['bigmap'])

    def test_external_material_and_texture_changes(self) -> None:
        import obj_model
        root = self.game / 'models'
        model = root / 'twin_tank'
        model.mkdir(parents=True)
        library = self.game / 'external.mtl'
        texture = self.game / 'external.dds'
        (model / 'twin_tank.obj').write_text('mtllib ../../external.mtl\n')
        library.write_text(f'newmtl skin\nmap_Kd {texture}\n')
        with patch.object(obj_model, 'model_roots', lambda: [str(root)]):
            a = buildcache.inputs(str(self.game), 'artillery')
            texture.write_bytes(b'texture')
            b = buildcache.inputs(str(self.game), 'artillery')
            self.assertNotEqual(a, b)
            texture.write_bytes(b'changed')
            self.assertNotEqual(b, buildcache.inputs(str(self.game), 'artillery'))
            library.write_text('newmtl other\n')
            self.assertNotEqual(b, buildcache.inputs(str(self.game), 'artillery'))


def run_checks() -> None:
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(IncrementalTests)
    result = unittest.TextTestRunner(stream=io.StringIO()).run(suite)
    if not result.wasSuccessful():
        raise AssertionError('\n'.join(text for _, text in result.errors + result.failures))


if __name__ == '__main__':
    unittest.main()
