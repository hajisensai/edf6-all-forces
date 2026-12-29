"""Installed generated assets are the cache: no duplicate game-derived blobs.

Recipes hash the generator and its transitive local imports (also function-local imports).
Release builds ship these hashes, since a onefile executable has no Python source files.
CPK identity uses path, size, mtime and ctime rather than hashing many GB on every update.
External model inputs and installed outputs are content-hashed. Shared mutable weapon
tables and the optional stock-helicopter requests deliberately stay outside this cache.
"""
from __future__ import annotations

import json
import os
from pathlib import Path
import sys
from typing import Any

import ledger
import xm_units
from coderecipe import MODULE_FOLDERS, RECIPES, _PARSED, digests, source_modules
from modfiles import atomic_write, sha256, sha256_file

MANIFEST = '.edf6vc_builds.json'
GROUPS = ('jets', 'sub', 'katyusha', 'artillery', 'chute', 'drill', 'emc', 'ultimate', 'barrage', 'voxel_fracture', 'sidecar', 'sedan', 'vulcan', 'bmpt', 'quadvulcan', 'emp', 'tunguska', 'pzh2000', 'sturmtiger', 'ciws_phalanx', 'flak88', 'apocalypse', 'gdf005', 'laser', 'railgun', 'tos1', 'patriot', 'bigmap', 'sazabi', 'dreadnought', 'c130', 'helicarrier', 'real_jets', 'dolls', 'proteus', 'optics', 'aura_vehicles')
MODEL_INPUTS = {'artillery': 'twin_tank', 'drill': 'drill_tank', 'sazabi': 'sazabi', 'dreadnought': 'dreadnought', 'c130': 'c130', 'helicarrier': 'helicarrier', 'real_jets': 'real_jets', 'dolls': ('doll_nailong', 'doll_tomori'), 'jets': 'arsenal_bird', 'vulcan': 'wt_m163', 'bmpt': 'wt_bmpt', 'quadvulcan': 'wt_m163', 'tunguska': 'wt_tunguska',
                'pzh2000': 'wt_pzh2000', 'sturmtiger': 'wt_sturmtiger',
                'emp': 'dreadnought', 'ciws_phalanx': 'emp_phalanx', 'flak88': 'emp_flak88', 'apocalypse': 'wt_apocalypse', 'tos1': 'wt_tos1',
                'gdf005': 'emp_gdf005', 'laser': 'emp_laser', 'railgun': 'emp_railgun', 'patriot': 'emp_patriot'}
# The groups whose model folders the jets' build also reads (inputs).
JETS_READ = ('sazabi', 'dreadnought', 'c130', 'helicarrier', 'real_jets', *(u.key for u in xm_units.ported('jet')))
# The groups whose models carry first-person cockpits (pylib/cockpits.py): the cockpits' asset folder is an input.
COCKPIT_GROUPS = ('jets', 'sub', 'katyusha', 'artillery', 'drill', 'sidecar', 'sedan', 'vulcan', 'bmpt', 'quadvulcan', 'emp', 'tunguska', 'pzh2000', 'sturmtiger', 'ciws_phalanx', 'flak88', 'apocalypse', 'gdf005', 'laser', 'railgun', 'tos1', 'patriot', 'sazabi', 'optics', 'c130', 'helicarrier', 'real_jets', 'aura_vehicles')
# Every X-Morph unit is a group of its own (its ledger owner, its model folder; pylib/xm_units.py), all built by the one
# generator tools/make_xmorph.py (generator(), tool()); the V603 ones, the cars and the walkers carry cockpits (the
# aircraft none yet, the infantry none).
XMORPH = tuple(u.key for u in xm_units.ported())
GROUPS += XMORPH
COCKPIT_GROUPS += tuple(u.key for u in xm_units.ported() if u.family in (*xm_units.V603, *xm_units.V512, 'mech'))
MODEL_INPUTS.update({key: xm_units.folder(key) for key in XMORPH})
# The new classes' battle / menu SGOs (tools/make_zw_classes.py), the Air Raider support soldier's bodies
# (tools/make_air_raider_npc.py) and the Vehicler's vehicles on their War Thunder models (tools/make_zw_vehicles.py,
# pylib/wt_tracked.py FOLDERS): pure functions of Root.cpk, their code and (the vehicles') model folders, rebuilt on
# every install before (the vehicles' collision fitting and textures: 99 to 175 s of an unchanged reinstall, 2026-12-02).
ZW_GROUPS = ('zwclass', 'airraider', 'zwvehicle')
GROUPS += ('mushroom_district', 'tide_reef')
GROUPS += ('voxel_stock',)   # the stock cities as voxels (tools/make_voxel_stock.py): every map archive, and the plugin's own core
MODEL_INPUTS['mushroom_district'] = ('mushroom_district', 'mushroom_giant')
MODEL_INPUTS['tide_reef'] = 'tide_reef'
GROUPS += ZW_GROUPS
COCKPIT_GROUPS += ('zwvehicle',)
MODEL_INPUTS['zwvehicle'] = ('wt_hstvl', 'wt_m247', 'wt_mbt70')
# Steps with no build group whose code version the installer still needs (pylib/mapcache.py keys its memo by it): their
# recipe is in asset_recipes.json beside the groups'.
RECIPE_ONLY = ('map_underlay', 'destruct_data', 'rebuild_navigation', 'maptexpool', 'edf41materials', 'call_weapons', 'ported_weapons',
               'autoturret_texts', 'range_jet', 'worldbuildings', 'streamworld', 'install_streamworld')
# Their modules, when not tools/make_<name>.py (pylib/maptexpool.py's Memo, tools/edf41_materials.py's memo of
# pylib/edf41materials.py; the new classes' generators).
RECIPE_MODULES = {'rebuild_navigation': 'rebuild_navigation',
                  'maptexpool': 'maptexpool', 'edf41materials': 'edf41materials', 'zwclass': 'make_zw_classes',
                  'airraider': 'make_air_raider_npc', 'zwvehicle': 'make_zw_vehicles', 'call_weapons': 'call_weapons',
                  'ported_weapons': 'ported_weapons', 'autoturret_texts': 'describe', 'range_jet': 'gen',
                  'worldbuildings': 'worldbuildings_pack', 'streamworld': 'streamworld',
                  'install_streamworld': 'install_streamworld'}


def generator(group: str) -> str:
    """The module that builds `group`: tools/make_<group>.py, an X-Morph unit's tools/make_xmorph.py, RECIPE_MODULES'."""
    return 'make_xmorph' if group in XMORPH else RECIPE_MODULES.get(group, 'make_' + group)


def tool(group: str) -> Any:
    """`group`'s generator as the installer and the test range use it (OWNER, build, install, remove, vehicle_sgo,
    check): its module, an X-Morph unit's builder (make_xmorph.builder: one object per unit, the same every call)."""
    import importlib
    module = importlib.import_module(generator(group))
    return module.builder(group) if group in XMORPH else module


def _recipes(root: str, groups: tuple[str, ...]) -> dict[str, str]:
    """The generators' recipes; the stock cities' voxels are made by the plugin's own core too (voxel_digest)."""
    made = digests(root, {group: generator(group) for group in groups})
    return {group: made[group] + voxel_digest(root) if group == 'voxel_stock' else made[group] for group in made}


NATIVE = 'native'   # source_recipes' entry for the native helpers' sources (native/: pylib/edf6native.py's DLL)
# Files in native/ that are NOT part of edf6cmpl.dll (installer file-copying Rust DLL and Land Battleship plugin DLL).
_NON_CMPL_NATIVE = frozenset({'install_files.rs', 'install_assets.rs', 'install_tiles.rs', 'land_battleship.cpp'})


def native_digest(root: str) -> str:
    """sha256 of native/'s edf6cmpl sources: the frozen installer has no sources, so it is shipped in asset_recipes.json
    (pylib/prebuilt.py keys by it: a fix of a native helper alone changes no Python recipe)."""
    import hashlib
    h = hashlib.sha256()
    folder = Path(root, 'native')
    for path in sorted(folder.glob('*')) if folder.is_dir() else ():
        if (path.suffix.lower() in ('.cpp', '.h', '.hpp', '.inc')
                and path.name.lower() not in _NON_CMPL_NATIVE and path.is_file()):
            h.update(path.name.encode() + b'\0' + path.read_bytes() + b'\0')
    return h.hexdigest()


def voxel_digest(root: str) -> str:
    """Of VOXEL_SOURCES; a tree of Python alone has none of them, as native_digest's."""
    import hashlib
    h = hashlib.sha256()
    for path in (Path(root, name) for name in VOXEL_SOURCES):
        if path.is_file():
            h.update(path.name.encode() + b'\0' + path.read_bytes() + b'\0')
    return h.hexdigest()


# What the grids are made by. The forms are not in the file (pylib/voxel_stock.py). Each named whole: tools/test_domains.py reads them.
VOXEL_SOURCES = ('native/voxel_bake.cpp', 'native/voxel_bake.h', 'native/voxel_hold.cpp', 'src/voxel_carve.cpp', 'src/voxel_codec.cpp', 'src/voxel_core.h',
                 'src/voxel_core_detail.h', 'src/voxel_source.cpp', 'src/voxel_source.h', 'src/voxel_structure.cpp', 'src/voxel_types.h')


def source_recipes(root: str) -> dict[str, str]:
    """Fingerprint each generator's dependency closure, without importing or executing it (and NATIVE: native_digest)."""
    return {**_recipes(root, GROUPS + RECIPE_ONLY), NATIVE: native_digest(root)}


def source_recipe(root: str, group: str) -> str:
    """source_recipes(root)[group], reading only that generator's closure."""
    return _recipes(root, (group,))[group]


def recipes() -> dict[str, str]:
    if getattr(sys, 'frozen', False):
        path = Path(sys._MEIPASS) / 'plugin' / RECIPES
        with path.open(encoding='utf-8') as f:
            return json.load(f)
    return source_recipes(str(Path(__file__).resolve().parent.parent))


def native_recipe() -> str:
    """recipes()[NATIVE] alone (the frozen installer's shipped one; from source, native_digest of the checkout)."""
    if getattr(sys, 'frozen', False):
        return recipes()[NATIVE]
    return native_digest(str(Path(__file__).resolve().parent.parent))


def build_group(game: str, group: str, args: tuple = ()) -> Any:
    """`group`'s generated files (its generator's build(game, *args); the optics' build_models), as the installer builds
    them: in a process of its own when several groups are built at once (installer.build_assets, model_workers.run_jobs),
    which starts with nothing of the installer's state but the game it reads (rootcpk.use)."""
    import rootcpk
    rootcpk.use(game)
    return builder(group)(game, *args)


def builder(group: str) -> Any:
    """The function that builds `group`'s files from the game (and its extra arguments): tool(group).build, the optics'
    make_optics.build_models (its build makes the stock redirects too, built after every writer)."""
    if group == 'optics':
        import make_optics
        return make_optics.build_models
    return tool(group).build


def _file_sha(path: Path, memo: dict | None) -> str:
    """sha256_file, once per file per Cache (memo): the cockpit parts and a model folder several groups read (the
    Dreadnought's for its turrets, the M163's for two vehicles) were hashed again for every group (the cockpits' 62 MB
    once for each of the 44 cockpit groups on every update, 2026-11-10). Keyed by size and mtime: a file changed meanwhile is hashed again."""
    if memo is None:
        return sha256_file(str(path))
    st = path.stat()
    key = (os.path.normcase(str(path)), st.st_size, st.st_mtime_ns)
    if key not in memo:
        memo[key] = sha256_file(str(path))
    return memo[key]


def inputs(game: str, group: str, memo: dict | None = None) -> dict[str, Any]:
    """Cheap stock archive identity, plus content of the selected external model folder (`memo`: _file_sha's)."""
    archive = Path(game) / ('Chunk02.cpk' if group == 'bigmap' else 'Root.cpk')
    st = archive.stat()
    result: dict[str, Any] = {'archive': [str(archive.resolve()), st.st_size, st.st_mtime_ns, st.st_ctime_ns]}
    if group == 'sedan':
        city = Path(game) / 'Chunk02.cpk'
        stamp = city.stat()
        result['city_archive'] = [str(city.resolve()), stamp.st_size, stamp.st_mtime_ns, stamp.st_ctime_ns]
    if group in ('mushroom_district', 'tide_reef', 'voxel_stock'):
        import rootcpk
        result['map_archives'] = {}
        for name in rootcpk.MAP_ARCHIVES:
            path = Path(game, name)
            if path.is_file():
                stamp = path.stat()
                result['map_archives'][name] = [stamp.st_size, stamp.st_mtime_ns, stamp.st_ctime_ns]
    if group == 'optics':
        import vehicle_optics
        result['loose_models'] = {spec.stem: sha256_file(str(Path(game, 'Mods', spec.folder, spec.stem+spec.ext)))
                                  for spec in vehicle_optics.MODELS}
    if group in COCKPIT_GROUPS:
        import cockpits
        folder = cockpits.asset_root() if cockpits.assets_present() else None
        result['cockpits'] = None if folder is None else {
            str(p.relative_to(folder)).replace('\\', '/'): _file_sha(p, memo)
            for p in sorted(Path(folder).rglob('*')) if p.is_file()}
    if group == 'jets':
        # its SGOs are measured on the models of the aircraft other groups build (jet_models._make_model_of: the
        # Sazabi, the Dreadnought's, the C-130's, the Helicarrier, the X-Morph jets'): their folders are its inputs too
        for other in JETS_READ:
            result['reads:' + other] = _model_inputs(other, memo)
    if group in MODEL_INPUTS:
        import obj_model
        want = MODEL_INPUTS[group]
        for name in (want,) if isinstance(want, str) else want:   # a group of several folders (the dolls'): each its own
            folder = obj_model.model_dir(name)
            key = '' if isinstance(want, str) else ':' + name
            result['model' + key] = None if folder is None else {
                str(p.relative_to(folder)).replace('\\', '/'): _file_sha(p, memo)
                for p in sorted(Path(folder).rglob('*')) if p.is_file()}
            if folder is not None:
                result['external' + key] = model_external_inputs(folder)
    return result


def _model_inputs(group: str, memo: dict | None) -> dict[str, Any]:
    """`group`'s model folders (MODEL_INPUTS) by content, as inputs records its own."""
    import obj_model
    want = MODEL_INPUTS[group]
    out: dict[str, Any] = {}
    for name in (want,) if isinstance(want, str) else want:
        folder = obj_model.model_dir(name)
        out[name] = None if folder is None else {
            str(p.relative_to(folder)).replace('\\', '/'): _file_sha(p, memo)
            for p in sorted(Path(folder).rglob('*')) if p.is_file()}
    return out


def model_external_inputs(folder: str) -> dict[str, str | None]:
    """Follow OBJ material libraries and MTL absolute/CWD texture references like obj_model.

    Missing references are included: a texture appearing later can take precedence over
    the same-named fallback next to the OBJ. Geometry need not be parsed to discover these.
    """
    import obj_model
    root = Path(folder).resolve()
    root_prefix = os.path.normcase(str(root)).rstrip('\\/') + os.sep
    external: dict[str, str | None] = {}

    def record(path: str) -> None:
        # Pure string normalisation: these paths may belong to another machine (a drive that exists here but
        # cannot be read), so resolve() or any other filesystem access could raise OSError. Existence uses the
        # same criterion as obj_model; absent/unreadable is recorded as None.
        normal = os.path.abspath(path)
        if os.path.normcase(normal).startswith(root_prefix):
            return
        external[normal] = sha256_file(normal) if obj_model.path_present(normal) else None

    for obj in root.rglob('*.obj'):
        with obj.open(encoding='utf-8', errors='replace') as f:
            for line in f:
                parts = line.split()
                if not parts or parts[0] != 'mtllib':
                    continue
                library = obj.parent / ' '.join(parts[1:])
                record(str(library))
                if obj_model.path_present(str(library)) and os.path.isfile(library):
                    for material in obj_model.read_mtl(str(library)).values():
                        if material.diffuse_map:
                            record(material.diffuse_map)
    return external


class Cache:
    def __init__(self, game: str) -> None:
        self.game = game
        self.path = os.path.join(game, 'Mods', MANIFEST)
        self.recipes = recipes()
        self.entries: dict[str, Any] = {}
        self.signatures: dict[str, dict] = {}
        self.hashed: dict = {}   # inputs' _file_sha memo: each input file hashed once for all the groups
        self._led: ledger.Ledger | None = None
        try:
            with open(self.path, encoding='utf-8') as f:
                data = json.load(f)
            if isinstance(data, dict) and data.get('version') == 1 and isinstance(data.get('groups'), dict):
                self.entries = data['groups']
        except (OSError, ValueError):
            pass  # absent/corrupt cache is always a rebuild, never an install failure

    def _ledger(self) -> ledger.Ledger:
        """One Ledger instance reused across consecutive current() checks (avoids deep-copying 1.7 MB 70 times)."""
        if self._led is None:
            self._led = ledger.Ledger(self.game)
        else:
            self._led._refresh()
        return self._led

    def prefetch(self, groups: list[str] | tuple[str, ...]) -> None:
        """Hash model-folder inputs and recorded output files of `groups` in parallel ahead of current()."""
        from concurrent.futures import ThreadPoolExecutor
        import cockpits
        import obj_model
        to_hash: list[Path] = []
        seen: set[str] = set()

        def add_dir(folder: str | None) -> None:
            if not folder:
                return
            for p in Path(folder).rglob('*'):
                if p.is_file():
                    k = os.path.normcase(str(p))
                    if k not in seen:
                        seen.add(k)
                        to_hash.append(p)

        if any(g in COCKPIT_GROUPS for g in groups) and cockpits.assets_present():
            add_dir(cockpits.asset_root())
        wanted_models: set[str] = set()
        for g in groups:
            if g in MODEL_INPUTS:
                want = MODEL_INPUTS[g]
                wanted_models.update((want,) if isinstance(want, str) else want)
            if g == 'jets':
                for other in JETS_READ:
                    want = MODEL_INPUTS[other]
                    wanted_models.update((want,) if isinstance(want, str) else want)
        for name in wanted_models:
            add_dir(obj_model.model_dir(name))

        def hash_one(path: Path) -> tuple[tuple[str, int, int], str] | None:
            try:
                st = path.stat()
                key = (os.path.normcase(str(path)), st.st_size, st.st_mtime_ns)
                if key in self.hashed:
                    return None
                return key, sha256_file(str(path))
            except OSError:
                return None

        if to_hash:
            workers = min(8, os.cpu_count() or 4, len(to_hash))
            with ThreadPoolExecutor(workers) as ex:
                for got in ex.map(hash_one, to_hash):
                    if got is not None:
                        self.hashed[got[0]] = got[1]
        # Also hash installed outputs in parallel into ledger._DISK_SHA so current() does zero serial I/O.
        led = self._ledger()
        out_rels: list[str] = []
        for g in groups:
            entry = self.entries.get(g)
            outputs = entry.get('outputs') if isinstance(entry, dict) else None
            if isinstance(outputs, dict):
                out_rels.extend(r for r in outputs if isinstance(r, str))
        if out_rels:
            led.hash_ahead(out_rels, min(8, os.cpu_count() or 4))

    def recorded(self, group: str) -> bool:
        """Whether a build of `group` is on record here (current can only be true then; it also reads the game's
        archives, a reader with no build of its own needs not)."""
        return isinstance(self.entries.get(group), dict)

    def current(self, group: str, settings: dict[str, Any] | None = None,
                shas_override: dict[str, str] | None = None) -> bool:
        """Whether `group`'s installed outputs are the ones its recipe, inputs and `settings` (the ini's choices its
        generator builds by: the Dreadnought's hangar modules) make."""
        signature = {'recipe': self.recipes[group], 'inputs': inputs(self.game, group, self.hashed)}
        if settings is not None:
            signature['settings'] = settings
        self.signatures[group] = signature
        entry = self.entries.get(group)
        if not isinstance(entry, dict) or entry.get('signature') != signature:
            return False
        outputs = entry.get('outputs')
        if not isinstance(outputs, dict) or not outputs:
            return False
        led = self._ledger()
        # the optics own the stock SGOs they redirect too (make_optics.build_stock_redirects, not cached): their cached
        # outputs are the 'models' scope, MRAB and RAB (a gold vehicle's guns). Counting only the MRABs, an update rebuilt
        # all 52 optics models every time (2026-11-10).
        owned = {rel for rel in led.owned_by(group) if group != 'optics' or rel.endswith(('.MRAB', '.RAB'))}
        if set(outputs) != owned:
            return False
        for rel, digest in outputs.items():
            # Only ledger-owned relative paths are read, never arbitrary paths from the cache.
            if not isinstance(rel, str) or rel.startswith(('/', '\\')) or ':' in rel or '..' in rel.replace('\\', '/').split('/'):
                return False
            if shas_override and rel in shas_override:
                if shas_override[rel] != digest:
                    return False
                continue
            if led.files[rel].get('sha') != digest or ledger.disk_sha(led.mods, led.disk(rel)) != digest:
                return False
        return True

    def record(self, group: str, files: dict[str, bytes]) -> None:
        """Remember expected generated bytes, not whatever a subsequent writer leaves on disk."""
        self.entries[group] = {'signature': self.signatures[group],
                               'outputs': {ledger.key(p): sha256(b) for p, b in files.items()}}

    def amend(self, group: str, rel: str, data: bytes) -> bool:
        """A later step of the same install (tools/make_map_underlay.py) rewrote one of `group`'s recorded outputs
        under the group's name: `data` is what the install leaves there now. False when it is not a recorded output.
        Any other writer's change still makes the group stale (current compares the disk with these hashes)."""
        outputs = self.entries.get(group, {}).get('outputs') if isinstance(self.entries.get(group), dict) else None
        if not isinstance(outputs, dict) or ledger.key(rel) not in outputs:
            return False
        outputs[ledger.key(rel)] = sha256(data)
        return True

    def save(self) -> None:
        atomic_write(self.path, json.dumps({'version': 1, 'groups': self.entries}, sort_keys=True).encode())
