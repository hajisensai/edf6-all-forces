"""Air Raider weapons of the plugin: the rows tools/calls.py lists, added to the shared weapon table.
The supports (calls.Call.on_map: the flown calls, the barrages, the ultimate) were weapons until 2026-10-26 (clones of
the stock KM6 bomber call eWeapon051 or the satellite call eWeapon116 with a marker the plugin read); they are called from
the M map's support bar for pt now (src/support_dispatch.cpp), and their rows are placeholders: the template's stock row
under the id EDF6VC_RETIRED_* (_retired_table_row), as an uninstall leaves, at the index the row always had, with no SGO
of their own. The plugin un-owns them at every save load (src/calls.inc kMovedRows), so they leave the equip list; install
deletes the SGOs an earlier install wrote for them.
The vehicle requests (Call.brings 'vehicle') are clones of the stock eWeapon394 (N9 Eros, Weapon_Sub,
category 308): the stock request brings the player jet SGO (tools/make_jets.py EDF6VC_PJET_*.SGO, which
must be installed first) with the jet's mark and guns in the request's vehicle setup, empty, for the player
to fly (src/playerjet.cpp).
The thrown drones (Call.brings 'throw') are clones of the stock eWeapon217 (Patroller, Weapon_Sub, category 331,
the Robot Bomb list) with a marker in AmmoHitSizeAdjust (calls.throw_mark: about 1.0004, so the bomb hits as the
stock one): the plugin turns the bomb into its drone where it lands (src/airstrike.cpp kThrows); without the
plugin the weapon is a plain Patroller.
The boarding guns (Call.brings 'gun') and the gravity gun ('gravity') are stock hand weapons under their own names
(gun_sgo, gravity_sgo).

  python tools/call_weapons.py build OUTDIR [--game DIR]     write the SGOs + the stacked tables into OUTDIR
  python tools/call_weapons.py install [--game DIR]          into <game>/Mods (refuses while EDF6 runs)
  python tools/call_weapons.py uninstall [--delete-rows --unequipped] [--game DIR]
  python tools/call_weapons.py repair [--game DIR]           the shared files back to before the first install
  python tools/call_weapons.py check [--game DIR]

The weapon table and its texts (WEAPONTEXT.<LANG>.SGO, index-aligned with the table) are shared with
other mods (autoturret/tools/describe.py rewrites text rows in place), so the base is always the
installed Mods/WEAPON copy when there is one, else Root.cpk. Saves refer to weapons by row index, and the
plugin's GrantCalls sets the owned bit by row index too, so a row of ours never moves and its index is never
given to anything else:
  - install keeps every row of ours where it is (found by id; tools/calls.py slot_of) and replaces it in place;
    the calls a table lacks go at its end, in CALLS order (a support's as its placeholder, so every install has the
    same rows at the same indices). Every other row is checked unchanged before anything is written (verify).
  - uninstall turns our rows into placeholders (the template's stock row under the id EDF6VC_RETIRED_*, named
    as uninstalled): the index stays taken, a save with one equipped still has a working stock weapon, and no
    later mod's row moves or inherits our owned bits. --delete-rows really deletes the rows at the very end of
    the table (only those: deleting one in the middle would move every row after it), for saves where none of
    them is equipped (--unequipped: such a save crashes at the main menu once the row is gone, the menu looks
    the weapon up past the table end; see edf6-jaeger tools/install.py). A later install takes the
    placeholders' rows back.

Writes are one transaction: every file the run changes is first copied to Mods/.edf6vc_backup/txn/ and listed
in a journal (Mods/.edf6vc_calls.txn.json), then each is replaced atomically (temporary file + rename); any
failure rolls all of them back from the copies, and a run that died on the way (the journal still there) is
rolled back by the next one before it starts. install also keeps, once, a copy of each shared file as it was
before our first install (Mods/.edf6vc_backup/), which repair restores when the texts no longer line up with
the table; Mods/.edf6vc_calls.json records what we wrote (with its SHA-256, to tell what another tool changed
since) and where each of our rows is. The manifest is one of the transaction's files: what it records (the
first backups above all) is written with the files it describes, or rolled back with them.
"""
from __future__ import annotations

import argparse
import copy
import json
import os
import shutil
import struct
import sys
from collections.abc import Callable, Iterable
from dataclasses import dataclass
from functools import lru_cache

HERE = os.path.dirname(os.path.abspath(__file__))
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import gamedir  # noqa: E402
import calls  # noqa: E402
import custom_request_assets  # noqa: E402
import custom_request_names  # noqa: E402
import custom_requests  # noqa: E402
import dsgo  # noqa: E402
import ported_weapons as pw  # noqa: E402
import ledger  # noqa: E402
import mapcache  # noqa: E402
import modfiles  # noqa: E402
import vcobjects as vc  # noqa: E402
import xm_units  # noqa: E402
import zw_weapons as zw  # noqa: E402
from calls import CALLS, IDS, Call, call_name  # noqa: E402
from dsgo import Node  # noqa: E402

TEMPLATE = 'eWeapon051'          # Combat Bomber KM6 (a flown call's or a barrage's placeholder)
VEHICLE_TEMPLATE = 'eWeapon394'  # N9 Eros (a heli vehicle request)
THROW_TEMPLATE = 'eWeapon217'    # Patroller (a Robot Bomb: Weapon_Sub, BombBullet01)
ULTIMATE_TEMPLATE = 'eWeapon116'  # Spritefall Destroy (the ultimate's placeholder)

# A star curve [base, mode, star slot, most stars, share, power, integer flag] (EDF.dll 0xD7CE0, the weapon loader's and
# the menu's): with s = min(the weapon's stars in that slot, most stars), x = share * (s / 5) ** power, its value is
# base * (1 - share + x) for mode & 3 == 0 (growing with the stars), base * (1 + share - x) for 1 (falling), base else;
# never below 0, the base's sign kept. Its value at 5 stars is the base. (calls.Call.pt: what a support's call weapon
# asked at 0 stars.)
STAR_SHARE = 4
STAR_PIVOT = 5.0


def star_value(curve: list, stars: int) -> float:
    """What the game makes of star curve `curve` (a list, or a Node) at `stars` stars (see STAR_SHARE)."""
    c = [float(x) for x in (curve.items if isinstance(curve, Node) else curve)]
    base, sign = (c[0], 1.0) if c[0] >= 0.0 else (-c[0], -1.0)
    s = min(stars, int(round(abs(c[3]))))
    low, grown = c[STAR_SHARE] * base, c[STAR_SHARE] * base * (s / STAR_PIVOT) ** c[5]
    mode = int(round(abs(c[1]))) & 3
    value = base - low + grown if mode == 0 else low + base - grown if mode == 1 else 0.0
    return max(0.0, value) * sign


LANGS = ('JA', 'EN', 'CN', 'KR', 'SC')
TABLE = 'WEAPON/WEAPONTABLE.SGO'
TEXTS = [f'WEAPON/WEAPONTEXT.{lang}.SGO' for lang in LANGS]
SHARED = [TABLE] + TEXTS
BACKUP = '.edf6vc_backup'
MANIFEST = '.edf6vc_calls.json'
# The game keeps one weapon record per table row and loops over every row when it grants weapons or clamps their stars.
# Natively 0x800 of them (docs/re/loadout-re.md 8.1: the save block GS+0x6E68 ends at GS+0x14B50); the plugin relocates
# them to room for src/weapon_records_logic.h kSlots (docs/re/loadout-re.md 8.8; rows 0x800.. saved next to MAIN.GST).
# A row past that is written past the game status: refused. Keep equal to kSlots (selftest weapon_table_fits_the_save).
SAVE_WEAPONS = 0x2000
JOURNAL = '.edf6vc_calls.txn.json'
ACQUIRE = 0.0   # WEAPONTABLE column 5: 0 normal (the plugin makes EDF6VC_CALL_* owned at every save load)
PROCESS = modfiles.PROCESS
OWNER = 'calls'  # pylib/ledger.py: the vehicle requests need make_jets' player jet SGOs


class Misaligned(Exception):
    """The texts no longer have a row per table row: a run of an older version that died half way, or another
    tool. Nothing can be stacked on it; repair restores the state before our first install."""


def sgo_file(call: Call) -> str:
    """Mods/WEAPON file name, upper case like the other mod weapons there (EWEAPON389.SGO)."""
    return f'WEAPON/{call.id.upper()}.SGO'


def vehicle_file(call: Call) -> str:
    return f'OBJECT/{call.vehicle.upper()}.SGO'


def our_sgos() -> list[str]:
    """Every weapon file install writes: the live calls' SGOs (not the supports moved to the map) and the earlier games'
    SGOs and assets (tools/ported_weapons.py files), the new classes' weapons (tools/zw_weapons.py)."""
    return ([sgo_file(c) for c in CALLS if c.has_weapon] + [rel for p in pw.PORTS for rel in pw.files(p)]
            + [rel for w in zw.WEAPONS for rel in zw.files(w)]
            + [rel for cid, req in custom_requests.BY_ID.items() for rel in _custom_files(cid, req)])


def _custom_files(cid, request):
    return f'WEAPON/{cid}.SGO', f'OBJECT/EDF6VC_OWN_{request.token}.SGO'


def _custom_table_row(template: Node, cid: str, retired: bool = False) -> Node:
    row = copy.deepcopy(template)
    row.items[0] = custom_requests.retired_id(cid) if retired else cid
    if not retired:
        row.items[1] = f'app:/weapon/{cid.lower()}.sgo'
    row.items[3] = 0.0   # zero native drop weight; the extra row must never replace a stock weapon drop
    row.items[5] = 2.0   # 0xD81E0 admits only 0 or starred 1; 0xDC170 grants only 1; 0xDC550 manages 3 (DLC).
    return row


def _custom_text_row(template: Node, cid: str, lang: str, retired: bool = False) -> Node:
    row = copy.deepcopy(template)
    family = custom_requests.family_of(custom_requests.BY_ID[cid])
    row.items[0] = custom_request_names.display_name(lang, family)
    if retired:
        row.items[0] += calls.RETIRED_NOTE[calls._lang(lang)][0]
        row.items[1] = calls.retired_description(lang, str(template.items[0]))
    else:
        row.items[1] = {
            'EN': 'Delivers the custom loadout saved in Assembly using the {} request.',
            'SC': '以「{}」为基础，呼叫在装配界面保存的自定义载具。',
            'CN': '以「{}」為基礎，呼叫在裝配介面儲存的自訂載具。',
            'JA': '「{}」をベースに、装備編集で保存したカスタムビークルを要請する。',
            'KR': '{} 요청을 기반으로 편성 화면에 저장한 커스텀 탑승물을 요청합니다.',
        }[lang].format(template.items[0])
    return row


def moved_sgos() -> list[str]:
    """Old weapon SGOs of map supports and retired requests: install, uninstall
    and repair delete each one still ours (ours())."""
    return [sgo_file(c) for c in CALLS if not c.has_weapon]


def undeployed(call: Call) -> bool:
    """An X-Morph unit's request whose model folder this machine has not (pylib/xm_units.py: the catalog registers the
    unit everywhere, its folder deploys it; CLAUDE.md: no stand-in vehicle): tools/make_xmorph.py writes nothing for it,
    so its row is a placeholder as a support's on the map is (its index kept), and the SGO an earlier install wrote for
    it goes, until the folder is there and the installer runs again."""
    unit = call.ground or call.heli or vc.XM_JETS.get(call.jet.removesuffix('_request_mission'), '')
    if unit not in xm_units.UNITS:
        return False
    return not xm_units.deployed(unit)


def placeholder(call: Call) -> bool:
    """Its row is a placeholder (RETIRED_PREFIX, no SGO of ours): a map support, retired request or undeployed unit."""
    return not call.has_weapon or undeployed(call)


def parked_sgos() -> list[str]:
    """The SGOs an earlier install wrote for the units undeployed now (undeployed): install deletes each one still ours."""
    return [sgo_file(c) for c in CALLS if undeployed(c)]


def owned_assets(game_root: str, manifest: dict | None = None) -> dict[str, str]:
    """Ported models this writer's committed manifest proves are still its bytes (also before ledger registration).
    Stock-named files without that proof, or edited since, are never adopted as ours."""
    manifest = load_manifest(game_root) if manifest is None else manifest
    written = {ledger.key(rel): sha for rel, sha in manifest['written'].items()}
    return {rel: written[rel] for rel in {ledger.key(r) for p in pw.PORTS for r in p.assets}
            if rel in written and modfiles.sha256_file(_mods(game_root, rel)) == written[rel]}


def held_elsewhere(led: ledger.Ledger, game_root: str, manifest: dict, rel: str) -> bool:
    """Whether removal must leave this file to the ledger: another component still needs it (any original-file
    restoration is deferred with it), or the ledger keeps its pre-install original, which its last release puts back
    (deleting it here would lose that original)."""
    if not set(led.owners(rel)) - {OWNER, ledger.LEGACY}:
        return led.restores(rel)
    backup = _mods(game_root, BACKUP, rel)
    if rel in manifest['replaced'] and os.path.isfile(backup):
        with open(backup, 'rb') as f:
            led.defer_restore(rel, f.read())
    return True


# ---------------------------------------------------------------- reading the base


@lru_cache(maxsize=None)
def _game(game_root: str) -> vc.Game:
    return vc.Game(game_root)


def stock(game_root: str, rel: str) -> bytes:
    folder, name = rel.split('/')
    return _game(game_root).read(folder, name)


_REAL_STOCK = stock


def stock_digest(game_root: str, rel: str) -> str | None:
    """Fast CPK TOC + archive-stat fingerprint for a Root.cpk member (avoids reading & decompressing 2,000+ members on warm checks)."""
    try:
        g = _game(game_root)
        folder, name = rel.split('/')
        key = g._key(folder, name)
        e = g.cpk.index[key]
        st = os.stat(g.cpk.path)
    except (OSError, KeyError, ValueError):
        return None
    return f"cpk:{st.st_size}:{st.st_mtime_ns}:{e['FileOffset']}:{e['FileSize']}:{e['ExtractSize']}:{e['CRC']}"


def _mods(game_root: str, *rel: str) -> str:
    return os.path.join(game_root, 'Mods', *[p for r in rel for p in r.split('/')])


def base(game_root: str, rel: str) -> bytes:
    """The installed Mods copy when present, else Root.cpk."""
    path = _mods(game_root, rel)
    if os.path.isfile(path):
        with open(path, 'rb') as f:
            return f.read()
    return stock(game_root, rel)


def _rows(doc: dsgo.Document, rel: str) -> list:
    return doc.root.get('table' if rel == TABLE else 'text_table').items


def row_ids(table: bytes) -> list[str]:
    return [r.items[0] for r in dsgo.parse(table).root.get('table').items]


def template_of(call: Call) -> str:
    """The stock row a call's row and SGO are made from: the N9 Eros request (a player jet), a ground vehicle's own
    request (vcobjects.GROUND_VEHICLES: the Naegling's for the Katyusha), the Patroller (a thrown drone: its row, and so
    its place in the Robot Bomb list, category 331), a gun's own stock weapon; a support on the map's placeholder is the
    bomber call's row (the satellite call's for the ultimate), as its weapon was made from."""
    if call.gun:
        return call.gun
    if call.weapon:
        return call.weapon
    if call.ground:
        return vc.GROUND_VEHICLES[call.ground].request
    if call.brings == 'throw':
        return THROW_TEMPLATE
    if call.brings == 'ultimate':
        return ULTIMATE_TEMPLATE
    return VEHICLE_TEMPLATE if call.brings == 'vehicle' else TEMPLATE


def templates() -> tuple[str, ...]:
    """Every template a call uses, the bomber's and the Eros's first."""
    out = [TEMPLATE, VEHICLE_TEMPLATE]
    for c in CALLS:
        if template_of(c) not in out:
            out.append(template_of(c))
    return tuple(out)


def _template_index(ids: list[str], template: str = TEMPLATE) -> int:
    upper = [x.upper() for x in ids]
    return upper.index(template.upper())


def check_aligned(game_root: str, n: int) -> None:
    """Every text has a row per table row (`n`), else Misaligned (with what to do)."""
    _check_counts(game_root, n, {rel: len(_rows(dsgo.parse(base(game_root, rel)), rel)) for rel in TEXTS})


def _check_counts(game_root: str, n: int, counts: dict[str, int]) -> None:
    bad = [(rel, k) for rel, k in counts.items() if k != n]
    if not bad:
        return
    have = os.path.isfile(_manifest_path(game_root))
    fix = ('run `python tools/call_weapons.py repair` (or the installer, which offers it): it puts the weapon table '
           'and its texts back as they were before EDF6VehicleCrew first installed (Mods/.edf6vc_backup); then install '
           'again' if have else 'EDF6VehicleCrew never installed into these files, so it has no copy of them to restore: '
           'reinstall the mod that wrote them, or delete them from Mods/WEAPON to fall back to the stock ones')
    raise Misaligned(f'the weapon texts do not line up with the weapon table ({n} rows): '
                     + ', '.join(f'{rel} has {k}' for rel, k in bad) + f'. To fix it, {fix}.')


# ---------------------------------------------------------------- where the rows go


def slot_of(row_id: str) -> str | None:
    """The call or earlier game's weapon (tools/ported_weapons.py) a table row belongs to, its own row or its placeholder."""
    return calls.slot_of(row_id) or pw.slot_of(row_id) or zw.slot_of(row_id) or custom_requests.slot_of(row_id)


@dataclass
class Plan:
    at: dict[str, int]      # call / EDF5 weapon id -> its row index in the result
    appended: list[str]     # the ids added at the table's end, in that order


def plan_rows(ids: list[str]) -> Plan:
    """Where each call's row and each EDF5 weapon's goes in a table whose row ids are `ids`: a row of ours already
    there (or the placeholder an uninstall left) stays where it is, whatever order an older install put them in; the
    rest go at the end, the calls in CALLS order, then the EDF5 weapons in the registry's. Every EDF5 weapon gets its
    row whether this machine can build it or not (stack puts a placeholder then), so every install of a release has
    the same rows at the same indices, with or without EDF5. Raises when one has two rows."""
    at: dict[str, int] = {}
    for i, x in enumerate(ids):
        c = slot_of(x)
        if c is None:
            continue
        if c in at:
            raise ValueError(f'{c} has two rows in the weapon table: {at[c]} and {i}')
        at[c] = i
    appended = [c for c in IDS + pw.IDS + zw.IDS + custom_requests.IDS if c not in at]
    for k, c in enumerate(appended):
        at[c] = len(ids) + k
    return Plan(at, appended)


NATIVE_WEAPONS = 0x800   # the game's own records (docs/re/loadout-re.md 8.1), without the plugin's relocation
EDF_STAMP = gamedir.EDF_STAMP   # the EDF.dll the relocation is made for (src/plugin.cpp IdentifyImage: any other refuses it)
OTHER_RELOCATION = 'edf6_weaponlimit.dll'   # relocates the same records: the plugin then refuses its own (8.8)


edf_stamp = gamedir.edf_stamp   # EDF.dll's PE TimeDateStamp, None when it is not there or not a PE


def record_room(game_root: str) -> tuple[int, str | None]:
    """How many weapon records the game will keep, and why not more: SAVE_WEAPONS when the plugin's relocation can
    install (this EDF.dll, no other mod relocating them), else the game's own NATIVE_WEAPONS. Past them the game writes
    over the game status for every row beyond (2026-10-24 review of #246): the table must never be longer."""
    plugins = os.path.join(game_root, 'Mods', 'Plugins')
    if os.path.isdir(plugins) and any(n.lower() == OTHER_RELOCATION for n in os.listdir(plugins)):
        return NATIVE_WEAPONS, f'Mods/Plugins/{OTHER_RELOCATION} is installed (it and the plugin relocate the same records)'
    stamp = edf_stamp(game_root)
    if stamp != EDF_STAMP:
        return NATIVE_WEAPONS, ('EDF.dll is not the Steam build the plugin supports' if stamp is not None
                                else 'no EDF.dll in the game directory')
    return SAVE_WEAPONS, None


def check_room(rows: int, room: tuple[int, str | None] = (SAVE_WEAPONS, None)) -> None:
    """Refuses (SystemExit, before anything is built or written) a table longer than the game keeps weapon records for
    (`room`: record_room)."""
    most, why = room
    if rows > most:
        relocation = f"(with the plugin's relocation)" if why is None else f'(the plugin cannot relocate them: {why})'
        raise SystemExit(f'the weapon table would have {rows} rows, but the game keeps {most} weapon records '
                         f'{relocation}, one per row, and writes past them for every row beyond: '
                         f"{rows - most} too many. Remove another mod's weapon rows first; nothing was written.")


def tail_start(ids: list[str]) -> int:
    """Where the run of our rows (or placeholders) that ends the table starts: only those can be deleted
    without moving another row."""
    i = len(ids)
    while i > 0 and slot_of(ids[i - 1]) is not None:
        i -= 1
    return i


def _put(rows: list, at: int, row: Node) -> None:
    if at < len(rows):
        rows[at] = row
    elif at == len(rows):
        rows.append(row)
    else:
        raise AssertionError(f'row {at} past the end ({len(rows)})')


# ---------------------------------------------------------------- building


# The stock heli's weapons in the request's vehicle setup and resources -> the player jet's (vcobjects.JETS).
_VEHICLE_SWAP = {
    'app:/weapon/v_506heli_gatling01_l.sgo': vc._GUNS[0],
    'app:/weapon/v_506heli_gatling01_r.sgo': vc._GUNS[1],
}


# The plugin vehicles made from a user-supplied model folder (vcobjects JETS name -> its builder module): without the
# folder their tool writes the stock V506_HELI under the vehicle's name (tools/make_sazabi.py, tools/make_dreadnought.py),
# and their request is the stock Eros's (vehicle_sgo fallback). Literal keys: pylib/buildcache.py reads this table to
# find the builders model_missing imports.
MODEL_VEHICLES = {'edf6tr_sazabi_mission': 'sazabi_model', 'edf6tr_dreadnought_mission': 'dreadnought_model'}
assert set(MODEL_VEHICLES) == {vc.SAZABI_JET, vc.DREADNOUGHT_JET}, MODEL_VEHICLES
# The ground vehicles made from that folder too: the Dreadnought's secondary turrets as emplacements
# (pylib/emplacement_model.py, its kinds with no folder of their own). Without it tools/make_tracked_combat.py writes the
# stock V603_FLAK.SGO under the emplacement's name, and its request keeps its template's stock flak guns.
MODEL_GROUND = ('emp_mid', 'emp_short', 'emp_long')


def model_missing(call: Call) -> bool:
    """A model vehicle's request (MODEL_VEHICLES, MODEL_GROUND) whose model folder is not there."""
    if call.ground in MODEL_GROUND:
        import emplacement_model
        return emplacement_model.source_folder(call.ground) is None
    if call.jet not in MODEL_VEHICLES:
        return False
    import importlib
    return importlib.import_module(MODEL_VEHICLES[call.jet]).model_dir() is None


def model_vehicle(call: Call) -> bool:
    """A request that may have been built as its stock fallback (model_missing when it was built)."""
    return call.jet in MODEL_VEHICLES or call.ground in MODEL_GROUND


def vehicle_weapons(call: Call) -> tuple[str, ...]:
    """The weapons a vehicle request's setup carries: the player jet's (vcobjects.JETS), the ground vehicle's or the
    X-Morph helicopter's (pylib/xm_heli.py)."""
    if call.heli:
        import xm_heli
        return xm_heli.weapon_paths(xm_units.UNITS[call.heli])
    return vc.GROUND_VEHICLES[call.ground].weapons if call.ground else vc.JETS[call.jet].weapons


def vehicle_needs(call: Call, request: bytes | None = None) -> list[str]:
    """What a vehicle request's SGO names and so needs installed (by tools/make_jets.py, or the ground vehicle's own
    tool): the vehicle SGO and its weapons of ours (EDF6VC_*). A stock weapon it keeps (the sidecar bike's guns and
    fuel tank) is the game's own, in Root.cpk: nothing to install."""
    weapons = vehicle_weapons(call)
    if model_vehicle(call) and request is not None:
        # Follow the prepared/installed request, not today's model directory: the model may have been
        # added or removed since these bytes were built. The stock fallback has only stock weapons.
        setup = dsgo.parse(request).root.get('Ammo_CustomParameter').items[4].items[3]
        weapons = tuple(w.items[0] if isinstance(w, Node) and w.items else '' for w in setup.items[_weapons_at(call, setup)].items)
    ours = [w for w in weapons if isinstance(w, str) and w.split('/')[-1].upper().startswith('EDF6VC_')]
    return [vehicle_file(call)] + [f'WEAPON/{w.split("/")[-1].upper()}' for w in ours]


def _weapons_at(call: Call, setup) -> int:  # noqa: ANN001 - dsgo.Node
    """Where a vehicle request's setup holds its weapon list: the Eros's [3]; a ground vehicle's last entry, a walker's
    its own (vcobjects.GroundVehicle.weapons_at)."""
    if not call.ground:
        return 3
    at = vc.GROUND_VEHICLES[call.ground].weapons_at
    return len(setup.items) - 1 if at is None else at


def _walker_weapons(entries: list, paths: tuple[str, ...]) -> list:
    """A walker request's weapon list (vcobjects.GroundVehicle.weapons_at): per host holder the unit's weapon (the
    stock entry's per-weapon params on that holder, else the first stock weapon's), [0.0] where it has none."""
    if len(entries) != len(paths):
        raise ValueError(f'{len(entries)} holders in the request, {len(paths)} weapons')
    armed = [e for e in entries if isinstance(e, Node) and e.items and isinstance(e.items[0], str)]
    if not armed:
        raise ValueError('the request carries no weapon to take the params from')
    return [_with_path(e if any(e is a for a in armed) else armed[0], path) if path else Node([0.0])
            for e, path in zip(entries, paths)]


def _object_path(call: Call) -> str:
    return f'app:/object/{call.vehicle.lower()}.sgo'


def _with_path(entry, path: str):
    """A copy of a vehicle weapon list entry ([path, [params]]) for another weapon."""
    import copy
    e = copy.deepcopy(entry)
    e.items[0] = path
    return e


# The stock N9 Eros requests (the template and its five stronger versions): each multiplies its vehicle's durability and
# weapons' damage by its vehicle setup's [0] (1.3 at level 0.44 ... 25 at 3.42). A player jet request (no difficulty
# scaling: a request is not a script's CreateFriend) takes the multiplier its own level has on that curve.
EROS_REQUESTS = ('eWeapon394', 'eWeapon395', 'eWeapon396', 'eWeapon397', 'eWeapon398', 'eWeapon399')


def request_family(call: Call | None) -> tuple[str, ...]:
    """The stock requests whose levels and multipliers set a vehicle request's: the Eros's, or a ground vehicle's own."""
    return vc.GROUND_VEHICLES[call.ground].family if call is not None and call.ground else EROS_REQUESTS


def request_curve(game_root: str, family: tuple[str, ...] = EROS_REQUESTS) -> list[tuple[float, float, float]]:
    """(level, durability multiplier, damage multiplier) of each stock request of `family` (the Eros's), by level."""
    return _request_curves([family], lambda rel: stock(game_root, rel))[family]


def _request_curves(families: Iterable[tuple[str, ...]], read: Callable[[str], bytes]) -> dict:
    rows = {str(r.items[0]).upper(): r for r in _rows(dsgo.parse(read(TABLE)), TABLE)}
    curves = {}
    for family in sorted(set(families)):
        curve = []
        for w in family:
            level = float(rows[w.upper()].items[4])
            req = dsgo.parse(read(f'WEAPON/{w.upper()}.SGO')).root.get('Ammo_CustomParameter')
            mult = req.items[4].items[3].items[0]
            curve.append((level, float(mult.items[0]), float(mult.items[1])))
        curves[family] = sorted(curve)
    return curves


def request_tier(curve: list[tuple[float, float, float]], level: float) -> tuple[float, float]:
    """The multipliers a request of `level` has on the stock curve (linear between its points, held past its ends)."""
    if level <= curve[0][0]:
        return curve[0][1], curve[0][2]
    for (l0, d0, w0), (l1, d1, w1) in zip(curve, curve[1:]):
        if level <= l1:
            t = (level - l0) / (l1 - l0)
            return d0 + (d1 - d0) * t, w0 + (w1 - w0) * t
    return curve[-1][1], curve[-1][2]


def vehicle_sgo(template: bytes, call: Call, tier: tuple[float, float], *, fallback: bool = False) -> bytes:
    """The N9 Eros request bringing the player jet. Ammo_CustomParameter[4] = [transport, box, vehicle SGO,
    vehicle setup [multipliers, heli params (first: the speed gain k = the jet's mark), fuel, weapons],
    voice lines]; `resource` preloads the same paths."""
    doc = dsgo.parse(template)
    r = doc.root
    r.set('use_underground', 1.0 if call.underground else 0.0)   # calls.Call.underground: the drill tank's alone
    r.get('ReloadTime').items[0] = float(call.reload)
    req = r.get('Ammo_CustomParameter').items[4]
    stock_vehicle = req.items[2]
    req.items[2] = _object_path(call)
    if fallback:
        # make_sazabi / make_dreadnought write an unchanged V506_HELI under this stable alias (make_tracked_combat the
        # V603_FLAK, for an emplacement: MODEL_GROUND). Keep the template request's mark, holder count, weapons and
        # multipliers too; its setup overrides the object's on spawn.
        if not model_vehicle(call):
            raise ValueError('only a model vehicle (MODEL_VEHICLES, MODEL_GROUND) has a stock vehicle fallback')
        res = r.get('resource')
        res.items = [_object_path(call) if x.lower() == stock_vehicle.lower() else x for x in res.items]
        for lang in LANGS:
            key = f'name.{lang.lower()}'
            if key in r.names.values():
                r.set(key, call_name(call, lang))
        return dsgo.write(doc)
    setup = req.items[3]
    setup.items[0].items[0], setup.items[0].items[1] = tier   # request_tier: its level's on its family's curve
    if not call.ground and not call.heli:
        setup.items[1].items[0] = float(call.mark)   # the heli params' speed gain: the jet's mark (a heli keeps the Eros's)
    # The weapon list: the setup's last entry ([multipliers, heli params, fuel, weapons] in the Eros's request;
    # [multipliers, vehicle params, weapons] in a ground vehicle's, the Naegling's; [multipliers, bike params, fuel,
    # weapons] in the Freed bike's, the sidecar's).
    at = _weapons_at(call, setup)
    weapons = setup.items[at].items
    jet_weapons = vehicle_weapons(call)
    swap = {stock_vehicle.lower(): _object_path(call), **({} if call.heli else _VEHICLE_SWAP)}
    if call.ground:
        # The ground vehicle's weapons in its request's entries' places (the stock request's per-weapon parameters):
        # one entry a holder of its vehicle_weapon_setting, as the stock one.
        ground = vc.GROUND_VEHICLES[call.ground]
        if ground.weapons_at is not None:
            # A walker: the unit's weapons on the host's holders, the stock ones gone from the preloads too.
            native = {str(w.items[0]).lower() for w in weapons if w.items and isinstance(w.items[0], str)}
            setup.items[at].items = _walker_weapons(weapons, jet_weapons)
            res = r.get('resource')
            ours = [w for w in jet_weapons if w]
            res.items = [swap.get(x.lower(), x) for x in res.items if x.lower() not in native] + ours
            for lang in LANGS:
                key = f'name.{lang.lower()}'
                if key in r.names.values():
                    r.set(key, call_name(call, lang))
            return dsgo.write(doc)
        if ground.setup is not None:
            setup.items = [dsgo.Node([float(tier[0]), float(tier[1])]), dsgo.Node(list(ground.setup)), dsgo.Node([])]
            weapons = []
        native_weapons = weapons
        if ground.slots and len(ground.slots) > 2:
            # The BMPT and the quad Vulcan keep the V603's native paired cannon and add their stores (the BMPT's
            # four-tube missile, APDS belt and thermobaric missile; the quad's AP belt): an explicit 2 -> n holder
            # contract with make_tracked_combat.vehicle_sgo (GroundVehicle.slots); other ground requests stay strict.
            if len(weapons) != 2 or len(jet_weapons) != len(ground.slots):
                raise ValueError(f'{call.ground} request requires two native cannon mounts and its added stores')
            # Each added holder after its slot (GroundVehicle.slots): the APDS barrels the native gun mount of their
            # side (its BodyRecoil kick, as the HE belt's: one firing shake whichever belt fires), a missile no hull
            # impulse (still a BodyRecoil variant). The same rule as make_tracked_combat.vehicle_sgo's entity.
            def extra(side: str):
                entry = copy.deepcopy(weapons[1])
                if side == 'left':
                    entry.items[1] = copy.deepcopy(weapons[0].items[1])
                elif side != 'right':
                    entry.items[1] = Node([0.0, 0.0])
                return entry
            weapons = [*weapons, *(extra(side) for side in ground.slots[2:])]
        if len(weapons) != len(jet_weapons):
            raise ValueError(f'{template_of(call)}: {len(weapons)} weapons in its setup, {call.ground} has {len(jet_weapons)}')
        swap.update({str(w.items[0]).lower(): new for w, new in zip(native_weapons, jet_weapons)})
        setup.items[at].items = [_with_path(w, new) for w, new in zip(weapons, jet_weapons)]
    else:
        # The jet's own weapons (its guns and stores, vcobjects.JETS) with the Eros's fuel tank where the jet SGO has
        # it (vcobjects.with_fuel): as many entries, in the same order, as its vehicle_weapon_setting holders
        # (src/stores.cpp builds one weapon a holder from this list).
        entry = weapons[0]
        fuel = weapons[-1]
        if 'fuel' not in str(fuel.items[0]).lower():
            raise ValueError(f'{VEHICLE_TEMPLATE}: its weapon list does not end in the fuel tank')
        # An empty holder ('': the gunless X-Morph jets' guns, the transport helicopter's arms) a bare 0.0, as the stock
        # Heron request's missile slot (docs/re/stock-payload-re.md): the 506 builds no weapon on it.
        setup.items[at].items = vc.with_fuel([_with_path(entry, w) if w else 0.0 for w in jet_weapons], fuel)
    res = r.get('resource')
    items = [swap.get(x.lower(), x) for x in res.items]
    res.items = items + [w for w in jet_weapons if w and w not in {x.lower() for x in items}]
    for lang in LANGS:
        key = f'name.{lang.lower()}'
        if key in r.names.values():
            r.set(key, call_name(call, lang))
    return dsgo.write(doc)


def vehicle_durability(game_root: str, call: Call) -> float:
    """What the menu shows: the vehicle's durability times the request's HP multiplier (vehicle_sgo: request_tier)."""
    return _durability(call, request_curve(game_root, request_family(call)))


def _durability(call: Call, curve: list[tuple[float, float, float]]) -> float:
    hp = (xm_units.UNITS[call.heli].durability if call.heli else
          vc.GROUND_VEHICLES[call.ground].durability if call.ground else vc.JETS[call.jet].durability)
    return hp * request_tier(curve, call.level)[0]


def throw_sgo(template: bytes, call: Call) -> bytes:
    """The Patroller with the thrown drone's marker (calls.throw_mark), its magazine (AmmoCount[0]: the bombs, so the
    drones, a reload), its reload (frames) and names; all else the stock bomb's (thrown and landing as it does)."""
    doc = dsgo.parse(template)
    r = doc.root
    r.set('AmmoHitSizeAdjust', float(call.mark))
    r.get('AmmoCount').items[0] = float(call.count)
    r.get('ReloadTime').items[0] = float(call.reload)
    for lang in LANGS:
        key = f'name.{lang.lower()}'
        if key in r.names.values():
            r.set(key, call_name(call, lang))
    return dsgo.write(doc)


# The boarding gun (Call.brings 'gun'), a debugging tool (the user, 2026-10-07: "it should arrive at once, with no
# spread, reload at once or never run out"): each curve's base (the star curves keep their template's shape) and
# scalar set here. Its rounds go 750 m a frame (1500 m in 33 ms; the stock shape cast still decides what it hits,
# src/boarding.cpp) for GUN_LIFE frames; no spread, no recoil; 999 rounds a magazine, reloaded in a frame, 10 shots a
# second (the stock bolt waits 90 frames).
# Its reach (AmmoSpeed x AmmoAlive, the only limit on how far the gun shoots: a round lives AmmoAlive frames, and the
# weapon's range +0x224 is that product, docs/re/boarding-re.md §2; src/boarding.cpp has no distance gate) is unlimited in practice (the user, 2026-10-11:
# "登车狙击枪的射击距离应该是无限远"; it was 2 frames, 1500 m): 120 frames, 90 km in 2 s, past the farthest anything
# can stand or be drawn, the unlimited view distance at the largest BigWorld (src/view.h UnlimitedViewDistance:
# 2.83 x 20000 = 56.6 km) and the stock far pass (20 km); still a short life (under 600 frames, which
# src/highcam.cpp / src/sightzoom.cpp take for an indirect-fire round), so a miss is gone in 2 s, at most 20 in
# flight at 10 a second. No damage falloff: the four templates' AmmoDamageReduce is [1, 1].
GUN_LIFE = 120.0
GUN_CURVES = {'AmmoSpeed': 750.0, 'FireAccuracy': 0.0, 'AmmoCount': 999.0, 'ReloadTime': 1.0, 'FireInterval': 6.0}
GUN_SCALARS = {'AmmoAlive': GUN_LIFE, 'FireRecoil': 0.0, 'AmmoExplosion': 0.0,
               'AmmoGravityFactor': 0.0, 'AmmoIsPenetration': 0.0, 'AmmoOwnerMove': 0.0,
               'FireCount': 1.0, 'FireBurstCount': 1.0}
FPS = 60.0   # the menu shows m/frame as m/s, frames as seconds


# ...and carry its tag in AmmoColor's alpha: the float 1 + mark ulps (src/boarding.cpp kTagBits compares the bits). The
# colour is the one bullet parameter copied as it is (no star curve, no fire modifier) that only the drawing reads.
GUN_TAG = 'AmmoColor'


def gun_tag_bits(mark: float) -> int:
    return 0x3F800000 + int(mark)


def gun_tag(color: Node, mark: float) -> Node:
    """The template's AmmoColor [r, g, b, a] with a = the tag (gun_tag_bits as a float)."""
    tagged = copy.deepcopy(color)
    while len(tagged.items) < 4:
        tagged.items.append(1.0)
    tagged.items[3] = struct.unpack('<f', struct.pack('<I', gun_tag_bits(mark)))[0]
    return tagged


def gun_sgo(template: bytes, call: Call) -> bytes:
    """The boarding gun: the stock sniper rifle (laser sight, scope) under its own name, its rounds tagged with the
    call's mark (GUN_TAG, which src/boarding.cpp reads off the bullet), GUN_CURVES / GUN_SCALARS set."""
    doc = dsgo.parse(template)
    r = doc.root
    r.set(GUN_TAG, gun_tag(r.get(GUN_TAG), call.mark))
    # Each class retains its model/animation, weapon class and sight. Use a direct-hit solid
    # round: the Wing Diver lightning and Raider limpet have different collision/damage paths.
    r.set('AmmoClass', 'SolidBullet01')
    r.set('AmmoModel', 0.0)
    r.set('Ammo_CustomParameter', Node([]))
    if call.gun == 'eWeapon120':
        r.set('SecondaryFire_Type', 1.0)
        r.set('SecondaryFire_Parameter', 5.5)
    for key, base in GUN_CURVES.items():
        field = r.get(key)
        if isinstance(field, Node):
            field.items[0] = float(base)
        else:
            r.set(key, float(base))
    for key, value in GUN_SCALARS.items():
        r.set(key, float(value))
    for lang in LANGS:
        key = f'name.{lang.lower()}'
        if key in r.names.values():
            r.set(key, call_name(call, lang))
    return dsgo.write(doc)


# The gravity gun (Call.brings 'gravity', src/gravitygun.cpp): the Laser Guide Kit (Weapon_LaserMarker: its beam is drawn
# while the trigger is held, it fires no round, so its one shot never runs out) under its own name, its AmmoHitSizeAdjust the
# call's mark (the plugin's test, with the class's vtable; the class never reads the field). Its beam reaches AmmoSpeed x
# AmmoAlive (1) m: GRAVITY_RANGE, the reach of what it grabs (the plugin reads the product off the weapon). AmmoDamage, 0
# in the stock kit (it deals none), is the throw's damage scale the plugin reads (weapon +0x89C). The beam's colour and width.
GRAVITY_RANGE = 150.0
GRAVITY_COLOR = (0.55, 0.35, 1.0, 1.0)
GRAVITY_WIDTH = 1.5


def gravity_sgo(template: bytes, call: Call) -> bytes:
    doc = dsgo.parse(template)
    r = doc.root
    r.set('AmmoHitSizeAdjust', float(call.mark))
    r.get('AmmoSpeed').items[0] = GRAVITY_RANGE
    r.set('AmmoColor', Node([float(c) for c in GRAVITY_COLOR]))
    r.set('AmmoSize', GRAVITY_WIDTH)
    r.set('AmmoDamage', 1.0)
    for lang in LANGS:
        key = f'name.{lang.lower()}'
        if key in r.names.values():
            r.set(key, call_name(call, lang))
    return dsgo.write(doc)


def weapon_sgo(template: bytes, call: Call, curve: list[tuple[float, float, float]] | None = None,
               *, fallback: bool = False) -> bytes:
    """A live call's weapon SGO."""
    if not call.has_weapon:
        raise ValueError(f'{call.id} has a placeholder row: no weapon SGO')
    if call.brings == 'gun':
        return gun_sgo(template, call)
    if call.brings == 'gravity':
        return gravity_sgo(template, call)
    if call.brings == 'vehicle':
        return vehicle_sgo(template, call, request_tier(curve or [], call.level), fallback=fallback)
    if call.brings == 'throw':
        return throw_sgo(template, call)
    raise ValueError(f'{call.id} has unknown weapon kind {call.brings}')


def _table_row(template: Node, call: Call) -> Node:
    row = copy.deepcopy(template)
    stock_path = template.items[1]
    prefix = stock_path[:stock_path.rfind('/') + 1]           # app:/weapon/
    suffix = stock_path[stock_path.rfind('.'):]                 # .sgo
    row.items[0] = call.id
    row.items[1] = f'{prefix}{call.id}{suffix}'
    row.items[4] = float(call.level)
    row.items[5] = ACQUIRE
    return row


def gun_stats(template: bytes) -> list[tuple[float, list, float]]:
    """What the gun's menu lines become: (the template line's base, its curve's star parameters, the gun's base). A
    line shows a curve in its own unit (the base times 1, FPS or 1/FPS: rounds, ROF, damage, accuracy, reload seconds,
    shot speed m/s) or the range (AmmoSpeed's base times AmmoAlive), its star parameters the field's."""
    r = dsgo.parse(template).root
    out = []
    for key, base in GUN_CURVES.items():
        value = r.get(key)
        if not isinstance(value, Node):
            continue
        curve = [float(x) for x in value.items]
        for f in (1.0, FPS, 1.0 / FPS):
            out.append((curve[0] * f, curve[1:-1], float(base) * f))
    for key, base in GUN_SCALARS.items():
        value = r.get(key)
        if isinstance(value, Node):
            curve = [float(x) for x in value.items]
            out.append((curve[0], curve[1:-1], float(base)))
    speed = [float(x) for x in r.get('AmmoSpeed').items]
    out.append((speed[0] * float(r.get('AmmoAlive')), speed[1:-1], GUN_CURVES['AmmoSpeed'] * GUN_SCALARS['AmmoAlive']))
    return out


def _text_row(template: Node, call: Call, lang: str, durability: float | None = None,
              gun: list[tuple[float, list, float]] | None = None) -> Node:
    """A live call's menu row (a support on the map's is its placeholder's: _retired_text_row)."""
    if not call.has_weapon:
        raise ValueError(f'{call.id} has a placeholder row: no live menu entry')
    row = copy.deepcopy(template)
    row.items[0] = call_name(call, lang)
    row.items[1] = calls.call_description(call, lang)
    if call.brings == 'throw':
        _throw_stats(row, call)
        return row
    if call.brings == 'gravity':
        _gravity_stats(row)
        return row
    # A vehicle request's stats: [re-request, durability, fuel, fuel cost]; the durability is the jet's.
    stats = row.items[2].items
    if durability is not None and len(stats) > 1 and len(stats[1].items) == 2:
        stats[1].items[1] = f'{durability:.0f}'
    if call.brings == 'gun':
        # A gun's lines that show a field it sets (gun_stats), told by their values (the labels differ by language).
        # The last star parameter differs between a field and its line (the menu's own direction flag): not compared.
        changed = 0
        for st in row.items[2].items:
            if len(st.items) != 3 or not isinstance(st.items[2], Node):
                continue
            curve = [float(x) for x in st.items[2].items]
            for old, stars, new in gun or []:
                if curve[1:-1] == stars and abs(curve[0] - old) <= 1e-6 * max(1.0, abs(old)):
                    st.items[2].items[0] = new
                    changed += 1
                    break
        if changed < 5:
            raise ValueError(f'{call.id} {lang}: only {changed} of its template text lines matched its fields')
        return row
    # The stat list stays the request's, except the re-request line's curve, which the game shows as $0pt
    # from that list: it must be the weapon's own ReloadTime or the menu shows the template's.
    for stat in row.items[2].items:
        if len(stat.items) == 3 and str(stat.items[1]).startswith('$0pt') and isinstance(stat.items[2], Node):
            stat.items[2].items[0] = float(call.reload)
    return row


# The Patroller's stat list: [count, damage, search distance, reload, blast range]. A thrown drone's bomb never goes
# off as the Patroller's, so only its count and reload (seconds, the list's curve: ReloadTime frames / 60) stay.
_THROW_COUNT_STAT, _THROW_RELOAD_STAT = 0, 3


def _throw_stats(row: Node, call: Call) -> None:
    stats = row.items[2].items
    if len(stats) <= _THROW_RELOAD_STAT:
        return   # another tool rewrote the Patroller's text: left as it is
    keep = [stats[_THROW_COUNT_STAT], stats[_THROW_RELOAD_STAT]]
    for stat, value in zip(keep, (float(call.count), float(call.reload) / 60.0)):
        if len(stat.items) == 3 and isinstance(stat.items[2], Node) and stat.items[2].items:
            stat.items[2].items[0] = value
    row.items[2].items = keep


# The Laser Guide Kit's stat list: [projection range (its AmmoSpeed curve), lock-on speed, lock-on range, zoom]. The gravity
# gun's: its range (GRAVITY_RANGE) and the zoom; the lock-on lines are the kit's (the beam still paints, but that is not
# what this weapon is for).
_GRAVITY_RANGE_STAT, _GRAVITY_ZOOM_STAT = 0, 3


def _gravity_stats(row: Node) -> None:
    stats = row.items[2].items
    if len(stats) <= _GRAVITY_ZOOM_STAT:
        return   # another tool rewrote the kit's text: left as it is
    keep = [stats[_GRAVITY_RANGE_STAT], stats[_GRAVITY_ZOOM_STAT]]
    rng = keep[0]
    if len(rng.items) == 3 and isinstance(rng.items[2], Node) and rng.items[2].items:
        rng.items[2].items[0] = GRAVITY_RANGE
    row.items[2].items = keep


def _retired_table_row(template: Node, call: Call) -> Node:
    """The placeholder for an uninstalled call or a support moved to the map (calls.Call.on_map): the template's own
    stock row (its stock SGO, level, acquire)."""
    row = copy.deepcopy(template)
    row.items[0] = calls.retired_id(call.id)
    return row


def _retired_text_row(template: Node, call: Call, lang: str) -> Node:
    row = copy.deepcopy(template)
    row.items[0] = calls.retired_name(call, lang)
    row.items[1] = calls.retired_description(lang, str(template.items[0]))
    return row


@dataclass
class Shared:
    """The shared table and its texts as they are now (Mods, else stock), parsed."""
    table: dsgo.Document
    texts: dict[str, dsgo.Document]
    source: dict[str, bytes]

    @property
    def rows(self) -> list:
        return _rows(self.table, TABLE)

    @property
    def ids(self) -> list[str]:
        return [r.items[0] for r in self.rows]

    def text_rows(self, rel: str) -> list:
        return _rows(self.texts[rel], rel)


def load_shared(game_root: str) -> Shared:
    source = {rel: base(game_root, rel) for rel in SHARED}
    shared = Shared(dsgo.parse(source[TABLE]), {rel: dsgo.parse(source[rel]) for rel in TEXTS}, source)
    _check_counts(game_root, len(shared.rows), {rel: len(shared.text_rows(rel)) for rel in TEXTS})
    return shared


def stack(game_root: str) -> dict[str, bytes]:
    """Prepare the SGOs and shared tables without writing to Mods. Keep every existing row at its index and use
    placeholders for support calls on the map. Only generated data from verified inputs is reused."""
    fast = stock is _REAL_STOCK
    s_digest = (lambda rel: stock_digest(game_root, rel)) if fast else None
    ports, left_out = pw.build(game_root, lambda rel: stock(game_root, rel), stock_digest=s_digest)
    if left_out:
        reasons = sorted(set(left_out.values()))
        print(f'Ported weapons (EDF5, EDF4.1): {len(ports)} of {len(pw.PORTS)} built, {len(left_out)} wait as placeholders: '
              + '; '.join(reasons[:3]) + (' ...' if len(reasons) > 3 else ''))
    live = [c for c in CALLS if not placeholder(c)]   # a support on the map, an undeployed unit: a placeholder row
    fallback = {c.id for c in live if model_missing(c)}
    source = {rel: base(game_root, rel) for rel in SHARED}
    s: Shared | None = None
    plan: Plan | None = None
    kept: set[str] = set()
    if left_out:
        # Only parse WEAPONTABLE.SGO upfront when a port is missing and may keep an existing row.
        table_doc = dsgo.parse(source[TABLE])
        before = [r.items[0] for r in _rows(table_doc, TABLE)]
        plan = plan_rows(before)
        kept = {p.id for p in pw.PORTS if p.id not in ports and left_out[p.id].startswith(pw.Unavailable.__name__)
                and plan.at[p.id] < len(before) and before[plan.at[p.id]] == p.id
                and all(os.path.isfile(_mods(game_root, rel)) for rel in pw.files(p))}
    # Port assets are returned directly by their converter. This stage depends only on which ports were built/kept
    # and their row definitions. Hash the effective registry values (including the order of any named DSGO fields).
    definitions = [(p.id, p.template, p.category, p.level, p.stars, p.game, p.text) for p in pw.PORTS]
    room = record_room(game_root)
    ctx = mapcache.context('call_weapons', module='call_weapons', live=[c.id for c in live], fallback=sorted(fallback),
                           built=sorted(ports), kept=sorted(kept), room=room[0], fast_stock=fast,
                           ports=modfiles.sha256(json.dumps(definitions, ensure_ascii=False).encode()))

    def read(name: str) -> bytes:
        kind, rel = name.split('/', 1)
        return source[rel] if kind == 'BASE' else stock(game_root, rel)

    def digest(name: str) -> Any:
        kind, rel = name.split('/', 1)
        if kind == 'BASE':
            return modfiles.sha256(source[rel])
        if s_digest is not None:
            got = s_digest(rel)
            if got is not None:
                return got
        return mapcache.UNKNOWN

    inputs = mapcache.Recorder(read, digest)
    memo = mapcache.Memo('calls')
    result = memo.lookup('stack', ctx, inputs)
    if result is None:
        # This writer's own rows are idempotent. A foreign writer's different shared table (including AutoTurret)
        # must be stacked again so its rows survive. All other inputs must still match either way.
        result = memo.settled('stack', ctx, inputs)
    if result is None:
        s = Shared(dsgo.parse(source[TABLE]), {rel: dsgo.parse(source[rel]) for rel in TEXTS}, source)
        _check_counts(game_root, len(s.rows), {rel: len(s.text_rows(rel)) for rel in TEXTS})
        before = s.ids
        if plan is None:
            plan = plan_rows(before)
        check_room(len(before) + len(plan.appended), room)
        for rel in SHARED:
            inputs('BASE/' + rel)
        result = _stack_rows(s, plan, live, fallback, set(ports), kept,
                             lambda rel: inputs('STOCK/' + rel))
        reads = inputs.reads()
        if s_digest is not None:
            for k in list(reads):
                if k.startswith('STOCK/'):
                    got = s_digest(k[6:])
                    if got is not None:
                        reads[k] = got
        memo.store('stack', ctx, reads, result,
                   outs={'BASE/' + rel: modfiles.sha256(result[rel]) for rel in SHARED})
    for files in ports.values():
        result.update(files)
    return result


def _stack_rows(s: Shared, plan: Plan, live: list[Call], fallback: set[str],
                built: set[str], kept: set[str], read_stock: Callable[[str], bytes]) -> dict[str, bytes]:
    before = s.ids
    tpl = {t: _template_index(before, t) for t in templates()}
    template_sgo = {t: read_stock(f'WEAPON/{t.upper()}.SGO') for t in tpl}
    curves = _request_curves((request_family(c) for c in live if c.brings == 'vehicle'), read_stock)
    out = {sgo_file(c): weapon_sgo(template_sgo[template_of(c)], c, curves.get(request_family(c)),
                                   fallback=c.id in fallback) for c in live}
    out.update(zw.build(read_stock))
    live_ids = {c.id for c in live}
    order = sorted(CALLS, key=lambda c: plan.at[c.id])
    put_ports = [p for p in pw.PORTS if p.id not in kept]
    port_tpl = {p.id: _template_index(before, p.template) for p in put_ports}
    zw_tpl = {w.id: _template_index(before, w.template) for w in zw.WEAPONS}
    custom_tpl = {cid: _template_index(before, req.token) for cid, req in custom_requests.BY_ID.items()}
    for request in custom_requests.REQUESTS:
        out.update(custom_request_assets.build(request, read_stock))
    rows = s.rows
    row_template = {c.id: rows[tpl[template_of(c)]] for c in CALLS}
    port_rows = {p.id: pw.table_row(rows[port_tpl[p.id]], p) if p.id in built
                 else pw.pending_table_row(rows[port_tpl[p.id]], p) for p in put_ports}
    puts = sorted([(plan.at[c.id], _retired_table_row(row_template[c.id], c) if c.id not in live_ids
                    else _table_row(row_template[c.id], c)) for c in order]
                  + [(plan.at[p.id], port_rows[p.id]) for p in put_ports]
                  + [(plan.at[w.id], zw.table_row(rows[zw_tpl[w.id]], w)) for w in zw.WEAPONS]
                  + [(plan.at[cid], _custom_table_row(rows[idx], cid)) for cid, idx in custom_tpl.items()],
                  key=lambda x: x[0])
    for at, row in puts:
        _put(rows, at, row)
    out[TABLE] = dsgo.compact(s.table)
    durability = {c.id: _durability(c, curves[request_family(c)]) if c.brings == 'vehicle' else None for c in live}
    if fallback:
        import sgo
        for c in live:
            if c.id in fallback:
                # the stock object the fallback writes under the vehicle's name, times its template request's multiplier
                body = 'OBJECT/V603_FLAK.SGO' if c.ground else 'OBJECT/V506_HELI.SGO'
                hp = float(sgo.load(data=read_stock(body))['game_object_durability'])
                mult = dsgo.parse(template_sgo[template_of(c)]).root.get('Ammo_CustomParameter').items[4].items[3].items[0].items[0]
                durability[c.id] = hp * float(mult)
    stats = {c.id: gun_stats(template_sgo[template_of(c)]) for c in live if c.brings == 'gun'}
    for lang, rel in zip(LANGS, TEXTS):
        text = s.text_rows(rel)
        text_templates = {c.id: text[tpl[template_of(c)]] for c in CALLS}
        port_text = {p.id: pw.text_row(p, lang) if p.id in built
                     else pw.pending_text_row(text[port_tpl[p.id]], p, lang) for p in put_ports}
        puts = sorted([(plan.at[c.id], _retired_text_row(text_templates[c.id], c, lang) if c.id not in live_ids
                        else _text_row(text_templates[c.id], c, lang, durability[c.id], stats.get(c.id)))
                       for c in order] + [(plan.at[p.id], port_text[p.id]) for p in put_ports]
                      + [(plan.at[w.id], zw.text_row(text[zw_tpl[w.id]], w, lang)) for w in zw.WEAPONS]
                      + [(plan.at[cid], _custom_text_row(text[idx], cid, lang)) for cid, idx in custom_tpl.items()],
                      key=lambda x: x[0])
        for at, row in puts:
            _put(text, at, row)
        out[rel] = dsgo.compact(s.texts[rel])
    # What each row of ours must hold: a live call and a ported weapon built or kept their own id; a support on the map,
    # an undeployed unit and a ported weapon waiting for its game, its placeholder's.
    want = {c.id: calls.retired_id(c.id) if c.id not in live_ids else c.id for c in CALLS}
    want.update({p.id: p.id if p.id in built or p.id in kept else pw.retired_id(p.id) for p in pw.PORTS})
    want.update({w.id: w.id for w in zw.WEAPONS})
    want.update({cid: cid for cid in custom_tpl})
    _verify_rows(s.source, out, plan, want)
    return out


def verify(game_root: str, out: dict[str, bytes], plan: Plan, want: dict[str, str]) -> None:
    """Before anything is written: every row not ours unchanged at its index, each of ours where plan_rows put
    it and holding the row id stack meant it to (`want`: its own, or a placeholder's), the table grown by exactly the
    rows appended, the texts as long as the table."""
    _verify_rows(load_shared(game_root).source, out, plan, want)


def _verify_rows(source: dict[str, bytes], out: dict[str, bytes], plan: Plan, want: dict[str, str]) -> None:
    ids = row_ids(source[TABLE])
    after = row_ids(out[TABLE])
    if len(after) != len(ids) + len(plan.appended):
        raise ValueError(f'the table grew by {len(after) - len(ids)} rows, {len(plan.appended)} were appended')
    for cid, i in plan.at.items():
        if after[i] != want[cid]:
            raise ValueError(f'row {i} is {after[i]}, expected {want[cid]}')
    ours = set(plan.at.values())
    for rel in SHARED:
        old = [dsgo.to_py(r) for r in _rows(dsgo.parse(source[rel]), rel)]
        new = [dsgo.to_py(r) for r in _rows(dsgo.parse(out[rel]), rel)]
        if len(new) != len(after):
            raise ValueError(f'{rel}: {len(new)} rows, the table has {len(after)}')
        for i, row in enumerate(old):
            if i not in ours and new[i] != row:
                raise ValueError(f'{rel}: row {i} is not ours and changed')


def past_room(ids: list[str], most: int = NATIVE_WEAPONS) -> int:
    """Where retire cuts a table of `ids` so the game keeps a record for every row without the plugin (`most` of them):
    the rows past `most` deleted, all of them ours (they end the table); len(ids) when it is short enough. SystemExit
    when another mod's row is past `most`: deleting ours would move it, keeping it has the game write past its records."""
    if len(ids) <= most:
        return len(ids)
    if tail_start(ids) > most:
        raise SystemExit(f"the weapon table has {len(ids)} rows and another mod's rows are past row {most}: without the "
                         f"plugin the game keeps {most} weapon records and writes past them for every row beyond. Remove "
                         f"that mod's rows first (or keep the plugin installed); nothing was changed.")
    return most


def past_room_rows(game_root: str) -> list[str]:
    """The rows uninstall deletes whatever it is asked (past_room: those past the game's own records), in order."""
    ids = row_ids(base(game_root, TABLE))
    return ids[past_room(ids):]


def retire(game_root: str, delete_rows: bool) -> tuple[dict[str, bytes], list[str]]:
    """The shared table + texts with every row of ours a placeholder, or (delete_rows) deleted when it is in the
    run of ours that ends the table; the rows past the game's own NATIVE_WEAPONS records always deleted (past_room:
    without the plugin the game writes past its records for each). Returns (files, the ids whose rows are deleted)."""
    s = load_shared(game_root)
    ids = s.ids
    plan = plan_rows(ids)
    present = {c: i for c, i in plan.at.items() if i < len(ids)}
    cut = min(tail_start(ids) if delete_rows else len(ids), past_room(ids))
    deleted = sorted((c for c, i in present.items() if i >= cut), key=lambda c: present[c])
    by_id = {c.id: c for c in CALLS}
    tpl = {c: _template_index(ids, template_of(by_id[c]) if c in by_id else
                              custom_requests.BY_ID[c].token if c in custom_requests.BY_ID else
                              zw.BY_ID[c].template if c in zw.BY_ID else pw.BY_ID[c].template) for c in present}

    def retired_row(cid: str, template: Node, lang: str | None) -> Node:
        if cid in custom_requests.BY_ID:
            return _custom_table_row(template, cid, True) if lang is None else _custom_text_row(template, cid, lang, True)
        if cid in by_id:
            c = by_id[cid]
            return _retired_table_row(template, c) if lang is None else _retired_text_row(template, c, lang)
        if cid in zw.BY_ID:
            w = zw.BY_ID[cid]
            return zw.retired_table_row(template, w) if lang is None else zw.retired_text_row(template, w, lang)
        p = pw.BY_ID[cid]
        return pw.retired_table_row(template, p) if lang is None else pw.retired_text_row(template, p, lang)

    rows = s.rows
    for cid, i in present.items():
        if i < cut:
            rows[i] = retired_row(cid, rows[tpl[cid]], None)
    del rows[cut:]
    out = {TABLE: dsgo.compact(s.table)}
    for lang, rel in zip(LANGS, TEXTS):
        text = s.text_rows(rel)
        for cid, i in present.items():
            if i < cut:
                text[i] = retired_row(cid, text[tpl[cid]], lang)
        del text[cut:]
        out[rel] = dsgo.compact(s.texts[rel])
    after = row_ids(out[TABLE])
    if after[:cut] != [x if slot_of(x) is None else retired_id(slot_of(x)) for x in ids[:cut]]:
        raise AssertionError('retire moved a row')
    return out, deleted


def retired_id(row: str) -> str:
    """The placeholder id of a call's, a ported weapon's or a new class weapon's row."""
    if row in custom_requests.BY_ID:
        return custom_requests.retired_id(row)
    if row in zw.BY_ID:
        return zw.retired_id(row)
    return pw.retired_id(row) if row in pw.BY_ID else calls.retired_id(row)


# ---------------------------------------------------------------- game dir: transaction, manifest


def _manifest_path(game_root: str) -> str:
    return _mods(game_root, MANIFEST)


def load_manifest(game_root: str) -> dict:
    path = _manifest_path(game_root)
    manifest = {'created': [], 'replaced': [], 'written': {}, 'rows': {}}
    if os.path.isfile(path):
        with open(path, encoding='utf-8') as f:
            manifest.update(json.load(f))
    return manifest


def _manifest_bytes(manifest: dict) -> bytes:
    """The manifest as commit writes it: it is one of the transaction's files, so what it records (the first
    backups above all) lands with the files it describes, or is rolled back with them."""
    return json.dumps(manifest, indent=1).encode('utf-8')


def recover(game_root: str) -> bool:
    """Rolls back a run that died between its first and last write (its journal is still there): every file it
    listed back as it was before that run. True when there was one."""
    journal = _mods(game_root, JOURNAL)
    if not os.path.isfile(journal):
        return False
    with open(journal, encoding='utf-8') as f:
        existed: dict[str, bool] = json.load(f)
    for rel, had in existed.items():
        path = _mods(game_root, rel)
        if had:
            with open(_mods(game_root, BACKUP, 'txn', rel), 'rb') as f:
                modfiles.atomic_write(path, f.read())
        elif os.path.isfile(path):
            os.remove(path)
    os.remove(journal)
    shutil.rmtree(_mods(game_root, BACKUP, 'txn'), ignore_errors=True)
    return True


def commit(game_root: str, changes: dict[str, bytes | None]) -> None:
    """Writes every file in `changes` (None: delete it) or none: see the module doc. One Mods already holds as it is
    to be (the same bytes, compared; absent for None) is no change: neither backed up nor written again (a reinstall of
    nothing new copied and rewrote every weapon file of ours)."""
    changes = {rel: data for rel, data in changes.items()
               if modfiles.read(_mods(game_root, rel)) != data}
    if not changes:
        return
    txn = _mods(game_root, BACKUP, 'txn')
    shutil.rmtree(txn, ignore_errors=True)
    existed: dict[str, bool] = {}
    for rel in changes:
        path = _mods(game_root, rel)
        existed[rel] = os.path.isfile(path)
        if existed[rel]:
            os.makedirs(os.path.dirname(_mods(game_root, BACKUP, 'txn', rel)), exist_ok=True)
            shutil.copy2(path, _mods(game_root, BACKUP, 'txn', rel))
    modfiles.atomic_write(_mods(game_root, JOURNAL), json.dumps(existed, indent=1).encode('utf-8'))
    try:
        for rel, data in changes.items():
            path = _mods(game_root, rel)
            if data is not None:
                modfiles.atomic_write(path, data)
            elif os.path.isfile(path):
                os.remove(path)
    except BaseException:
        recover(game_root)
        raise
    os.remove(_mods(game_root, JOURNAL))
    shutil.rmtree(txn, ignore_errors=True)


def _first_backup(game_root: str, manifest: dict, rels: list[str]) -> None:
    """Keeps, once, each file as it was before our first write to it (repair restores these). Only `manifest`
    in memory records it: the caller commits the manifest with the files, so a run that is rolled back leaves no
    record (a stale copy here is overwritten by the next first backup).
    A weapon file another of our tools already wrote (the ledger's owner and bytes: the EDF4.1 objects' shared model,
    or our own after a repair the other tool outlived) is not a pre-install original: it counts as created, and its
    release is the ledger's (an original it keeps is put back there, once)."""
    led = ledger.Ledger(game_root)
    for rel in rels:
        if rel in manifest['created'] or rel in manifest['replaced']:
            continue
        path = _mods(game_root, rel)
        if os.path.isfile(path) and not (rel not in SHARED and led.ours(rel)):
            bak = _mods(game_root, BACKUP, rel)
            os.makedirs(os.path.dirname(bak), exist_ok=True)
            shutil.copy2(path, bak)
            manifest['replaced'].append(rel)
        else:
            manifest['created'].append(rel)


def ours(game_root: str, manifest: dict, rel: str) -> bool:
    """Whether the Mods file `rel` (one of our_sgos or moved_sgos) is ours to remove: what we last wrote into it (the manifest's
    sha), or, for a file of our own prefix an older manifest may not list, not changed by another tool since. A file
    under a stock name (an earlier game's model, ported_weapons assets) another mod may have put there: only by the
    sha."""
    if rel in manifest['written']:
        return modfiles.sha256_file(_mods(game_root, rel)) == manifest['written'][rel]
    return os.path.basename(rel).upper().startswith('EDF6VC_')


def changed_since(game_root: str, manifest: dict, rels: list[str]) -> list[str]:
    """The files among `rels` that are not what we last wrote into them (another tool changed them since)."""
    return [rel for rel in rels if rel in manifest['written']
            and modfiles.sha256_file(_mods(game_root, rel)) not in (None, manifest['written'][rel])]


def build(game_root: str, outdir: str) -> dict[str, bytes]:
    if os.path.normcase(os.path.abspath(outdir)).startswith(os.path.normcase(os.path.abspath(game_root))):
        raise SystemExit('build writes outside the game dir; use install for that')
    files = stack(game_root)
    for rel, data in files.items():
        modfiles.atomic_write(os.path.join(outdir, *rel.split('/')), data)
    return files


def install(game_root: str, files: dict[str, bytes] | None = None) -> dict[str, str]:
    """Writes `files` (stack, made now when None) in one transaction; returns {path under Mods: sha256}."""
    if modfiles.game_running():
        raise SystemExit(f'{PROCESS} is running: close the game first')
    if recover(game_root):
        print('rolled back the weapon table files of an earlier run that did not finish')
    files = stack(game_root) if files is None else files
    parked = parked_sgos()
    stale = sorted(set(files) & set(moved_sgos() + parked))
    if stale:
        raise ValueError(f'{", ".join(stale)}: a support on the map or an undeployed unit has no weapon SGO (placeholder)')
    needs = {rel for c in CALLS if c.vehicle and not placeholder(c) for rel in vehicle_needs(c, files[sgo_file(c)])}
    missing = [rel for rel in sorted(needs) if not os.path.isfile(_mods(game_root, rel))]
    if missing:
        raise SystemExit(f'{", ".join(missing)} not installed: run python tools/make_jets.py first')
    manifest = load_manifest(game_root)
    for rel in changed_since(game_root, manifest, list(files)):
        note = 'its other rows are kept' if rel in SHARED else 'overwritten'
        print(f'note: {rel} was changed by another tool since our last install ({note})')
    old_rows = dict(manifest['rows'])
    # The SGOs an earlier install wrote for the supports now on the map go in the same transaction (removed_sgos: only
    # those still ours; a pre-install original under that name is put back).
    gone = removed_sgos(game_root, manifest, moved_sgos() + parked)
    _first_backup(game_root, manifest, list(files))
    ids = row_ids(files[TABLE])
    written = {rel: modfiles.sha256(data) for rel, data in files.items()}
    # A port this run kept as an earlier install built it (stack: its game is gone now) keeps its files' record, or a
    # later uninstall could not tell them ours (ours()).
    written.update({rel: sha for rel, sha in manifest['written'].items()
                    if rel not in written and rel not in gone and rel in our_sgos() and ours(game_root, manifest, rel)})
    manifest['written'] = written
    manifest['rows'] = {slot_of(x): i for i, x in enumerate(ids) if slot_of(x)}   # placeholders too, as uninstall
    commit(game_root, {**gone, **files, MANIFEST: _manifest_bytes(manifest)})
    for rel, data in gone.items():
        why = 'its unit is not deployed' if rel in parked else 'this weapon request is retired'
        print(f'{"removed" if data is None else "restored"} {rel} ({why})')
    moved = {c: (old_rows[c], manifest['rows'].get(c)) for c in old_rows if old_rows[c] != manifest['rows'].get(c)}
    for c, (was, now) in moved.items():
        print(f'WARNING: {c} was row {was}, now {now}: another tool rewrote the weapon table without it; a save '
              f'that had it equipped or owned refers to row {was}')
    led = ledger.Ledger(game_root)
    before = set(led.owned_by(OWNER))
    assets = owned_assets(game_root, manifest)
    for rel, sha in assets.items():
        led.record(OWNER, rel, sha)
    for rel in sorted(needs):
        led.need(OWNER, rel)
    led.release(OWNER, sorted(before - {ledger.key(rel) for rel in needs} - assets.keys()))
    return dict(manifest['written'])


def removed_sgos(game_root: str, manifest: dict, rels: list[str]) -> dict[str, bytes | None]:
    """What removing our weapon files `rels` changes (commit's form): the original a first install backed up put back, or
    the file deleted when it is still ours (ours()); one another tool wrote or changed is kept, one another installed
    component still needs left to the ledger (held_elsewhere). Each released file leaves `manifest`'s created / replaced:
    no longer ours to restore or delete, so a later install decides its first backup afresh (_first_backup)."""
    changes: dict[str, bytes | None] = {}
    led = ledger.Ledger(game_root)
    for rel in rels:
        if held_elsewhere(led, game_root, manifest, rel):
            # Another installed component still needs this shared model, or the ledger puts its original back.
            _forget(manifest, rel)
            continue
        path = _mods(game_root, rel)
        bak = _mods(game_root, BACKUP, rel)
        if rel in manifest['replaced'] and os.path.isfile(bak):
            with open(bak, 'rb') as f:
                changes[rel] = f.read()
        elif os.path.isfile(path):
            if not ours(game_root, manifest, rel):
                print(f'kept {rel}: not what we wrote there (another tool wrote or changed it)')
                continue
            changes[rel] = None
        else:
            continue
        _forget(manifest, rel)
    return changes


def _forget(manifest: dict, rel: str) -> None:
    for done in ('created', 'replaced'):
        if rel in manifest[done]:
            manifest[done].remove(rel)


def uninstall(game_root: str, delete_rows: bool = False, unequipped: bool = False) -> None:
    """Our rows become placeholders (or, delete_rows, the ones ending the table are deleted), our SGOs go."""
    if modfiles.game_running():
        raise SystemExit(f'{PROCESS} is running: close the game first')
    if recover(game_root):
        print('rolled back the weapon table files of an earlier run that did not finish')
    manifest = load_manifest(game_root)
    shared, deleted = retire(game_root, delete_rows)
    if deleted and not unequipped:
        raise SystemExit(f'deleting the rows of {", ".join(deleted)}: unequip these weapons in every save first (a '
                         'save with one equipped crashes the game once its row is gone), then rerun with --unequipped')
    changes: dict[str, bytes | None] = {}
    for rel, data in shared.items():
        if rel in manifest['created'] and data == stock(game_root, rel):
            changes[rel] = None   # we made it and nobody else's rows are left in it
        elif data != base(game_root, rel):
            changes[rel] = data
    changes.update(removed_sgos(game_root, manifest, our_sgos() + moved_sgos()))
    _first_backup(game_root, manifest, list(shared))
    ids = row_ids(shared[TABLE])   # the table as this commit leaves it (deleted only when it is stock again)
    left = [x for x in ids if slot_of(x)]
    if left:   # placeholders stay ours: a later install takes their rows back, repair can still restore
        manifest['written'] = {rel: modfiles.sha256(d) for rel, d in changes.items() if d is not None}
        manifest['rows'] = {slot_of(x): ids.index(x) for x in left}
    commit(game_root, {**changes, MANIFEST: _manifest_bytes(manifest) if left else None})
    for rel, data in changes.items():
        print(f'{"removed" if data is None else "wrote"} {rel}')
    ledger.Ledger(game_root).release(OWNER)
    if left:
        print(f'{len(left)} rows are placeholders now (EDF6VC_RETIRED_*, stock weapons), keeping their row numbers')
        return
    shutil.rmtree(_mods(game_root, BACKUP), ignore_errors=True)


def repair(game_root: str) -> list[str]:
    """The shared table and texts back to before our first install (the copies install kept), our SGOs gone;
    returns what it changed. Another tool's later edits to those files are lost (install reports them)."""
    if modfiles.game_running():
        raise SystemExit(f'{PROCESS} is running: close the game first')
    recover(game_root)
    manifest = load_manifest(game_root)
    if not os.path.isfile(_manifest_path(game_root)):
        raise SystemExit('EDF6VehicleCrew never installed its call weapons here: nothing to restore')
    changes: dict[str, bytes | None] = {}
    led = ledger.Ledger(game_root)
    for rel in SHARED + our_sgos() + moved_sgos():
        if rel not in SHARED and held_elsewhere(led, game_root, manifest, rel):
            continue
        bak = _mods(game_root, BACKUP, rel)
        if rel in manifest['replaced'] and os.path.isfile(bak):
            with open(bak, 'rb') as f:
                changes[rel] = f.read()
        elif os.path.isfile(_mods(game_root, rel)) and (rel in manifest['created'] or (rel not in SHARED
                                                                                     and ours(game_root, manifest, rel))):
            changes[rel] = None
    commit(game_root, {**changes, MANIFEST: None})
    shutil.rmtree(_mods(game_root, BACKUP), ignore_errors=True)
    ledger.Ledger(game_root).release(OWNER)
    return sorted(changes)


def check(game_root: str) -> bool:
    """Prints the state of the installed tables; True when every call is in, at the row it was installed at,
    and everything lines up."""
    ok = True
    if os.path.isfile(_mods(game_root, JOURNAL)):
        print('an earlier run did not finish: the next install or uninstall rolls it back first')
        ok = False
    table = dsgo.parse(base(game_root, TABLE))
    ids = [r.items[0] for r in _rows(table, TABLE)]
    print(f'{TABLE}: {len(ids)} rows ({"Mods" if os.path.isfile(_mods(game_root, TABLE)) else "stock"})')
    for rel in TEXTS:
        n = len(_rows(dsgo.parse(base(game_root, rel)), rel))
        aligned = n == len(ids)
        ok &= aligned
        print(f'{rel}: {n} rows {"aligned" if aligned else "NOT ALIGNED with the table (python tools/call_weapons.py repair)"}')
    try:
        plan = plan_rows(ids)
    except ValueError as e:
        print(f'  {e}')
        return False
    rows = load_manifest(game_root)['rows']
    for c in CALLS:
        i = plan.at[c.id]
        state = 'missing' if i >= len(ids) else 'placeholder' if ids[i] != c.id else 'in'
        moved = f' (installed at {rows[c.id]})' if c.id in rows and rows[c.id] != i and state != 'missing' else ''
        if placeholder(c):
            # A support called from the map, an undeployed unit: its row a placeholder, its SGO an earlier install wrote
            # gone.
            where = 'retired' if c.retired else 'on the map' if c.on_map else 'not deployed: no model folder'
            note = f' ({where}, its row a placeholder)' if state == 'placeholder' else \
                f' ({where}: its row must be a placeholder; install again)' if state == 'in' else ''
            print(f'  {i if state != "missing" else "-":>5} {c.id}: {state}{note}{moved}')
            ok &= state == 'placeholder' and not moved
            if os.path.isfile(_mods(game_root, sgo_file(c))):
                print(f'        {sgo_file(c)} left by an earlier install (install again)')
                ok = False
            continue
        print(f'  {i if state != "missing" else "-":>5} {c.id}: {state}{moved}')
        ok &= state == 'in' and not moved
        if state == 'in' and not os.path.isfile(_mods(game_root, sgo_file(c))):
            print(f'        {sgo_file(c)} missing')
            ok = False
        request_path = _mods(game_root, sgo_file(c))
        request = None
        if state == 'in' and c.vehicle and os.path.isfile(request_path):
            with open(request_path, 'rb') as f:
                request = f.read()
        if state == 'in' and c.vehicle and any(not os.path.isfile(_mods(game_root, rel)) for rel in vehicle_needs(c, request)):
            print(f'        {vehicle_file(c)} missing (python tools/make_jets.py)')
            ok = False
    for cid, request in custom_requests.BY_ID.items():
        at = plan.at[cid]
        if at >= len(ids) or ids[at] != cid or rows.get(cid) != at:
            print(f'  {cid}: missing or at an unexpected row')
            ok = False
        for rel in _custom_files(cid, request):
            if not os.path.isfile(_mods(game_root, rel)):
                print(f'  {rel}: missing')
                ok = False
    return check_ports(game_root, ids, rows) & check_zw(game_root, ids, rows) and ok


def check_zw(game_root: str, ids: list[str], rows: dict[str, int]) -> bool:
    """The new classes' weapons (tools/zw_weapons.py): each in, at the row it was installed at, with its SGO."""
    ok = True
    at = {zw.slot_of(x): i for i, x in enumerate(ids) if zw.slot_of(x)}
    for w in zw.WEAPONS:
        i = at.get(w.id)
        state = 'missing' if i is None else 'placeholder' if ids[i] != w.id else 'in'
        moved = f' (installed at {rows[w.id]})' if i is not None and w.id in rows and rows[w.id] != i else ''
        lacking = [rel for rel in zw.files(w) if not os.path.isfile(_mods(game_root, rel))] if state == 'in' else []
        print(f'  {i if i is not None else "-":>5} {w.id}: {state}{moved}' + (f' ({", ".join(lacking)} missing)' if lacking else ''))
        ok &= state == 'in' and not moved and not lacking
    return ok


def check_ports(game_root: str, ids: list[str], rows: dict[str, int]) -> bool:
    """The EDF5 weapons' part of check: every one has its row (a placeholder while EDF5 is missing is fine, it is
    counted), at the row it was installed at, and a built one its SGO."""
    ok = True
    states = {'in': 0, 'placeholder': 0, 'missing': 0}
    at = {pw.slot_of(x): i for i, x in enumerate(ids) if pw.slot_of(x)}
    for p in pw.PORTS:
        i = at.get(p.id)
        state = 'missing' if i is None else 'placeholder' if ids[i] != p.id else 'in'
        states[state] += 1
        if state == 'missing':
            ok = False
            continue
        if p.id in rows and rows[p.id] != i:
            print(f'  {i:>5} {p.id}: {state} (installed at {rows[p.id]})')
            ok = False
        lacking = [rel for rel in pw.files(p) if not os.path.isfile(_mods(game_root, rel))] if state == 'in' else []
        if lacking:
            print(f'  {i:>5} {p.id}: {", ".join(lacking)} missing')
            ok = False
    print(f'  ported weapons (EDF5, EDF4.1): {states["in"]} in, {states["placeholder"]} placeholders (waiting for their '
          f'game, or uninstalled), '
          f'{states["missing"]} missing (of {len(pw.PORTS)})')
    return ok

def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('action', choices=('build', 'install', 'uninstall', 'repair', 'check'))
    ap.add_argument('outdir', nargs='?')
    ap.add_argument('--game', default=vc.DEFAULT_GAME)
    ap.add_argument('--delete-rows', action='store_true', help='delete the rows that end the table instead of '
                    'leaving placeholders')
    ap.add_argument('--unequipped', action='store_true', help='these weapons are unequipped in every save')
    a = ap.parse_args()
    try:
        if a.action == 'build':
            if not a.outdir:
                ap.error('build needs OUTDIR')
            for rel in build(a.game, a.outdir):
                print(f'wrote {rel}')
        elif a.action == 'install':
            for rel, sha in install(a.game).items():
                print(f'{sha}  {rel}')
        elif a.action == 'uninstall':
            uninstall(a.game, a.delete_rows, a.unequipped)
        elif a.action == 'repair':
            for rel in repair(a.game):
                print(f'restored {rel}')
        else:
            sys.exit(0 if check(a.game) else 1)
    except Misaligned as e:
        raise SystemExit(str(e)) from None


if __name__ == '__main__':
    main()
