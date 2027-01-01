"""EDF6VehicleCrew installer / uninstaller: the program the release zip ships (built into an .exe by
tools/build_release.py), so players do not need Python.

What install does, with EDF6.exe closed:
  1. finds the game directory (pylib/gamedir.py: next to the exe, then the Steam libraries) or asks for it;
  2. makes everything first, in memory, from the player's own Root.cpk (only read): the call weapons stacked
     onto the shared weapon table (call_weapons.stack, which also checks the table and its texts line up and
     offers repair when they do not), the jets, helicopters and drones (make_jets.build) and the submarine
     carrier (make_sub.build), the ejection's parachute canopy (make_chute.build), the big map
     (make_bigmap.build: the test range's plain stitched 3 x 3, seamless).
     They cannot be shipped prebuilt: they are derived from the game's files, and the
     weapon table is shared with other mods. Nothing is written unless all of it could be made;
  3. writes them: the generated objects (each file atomically, recorded in the ownership ledger,
     pylib/ledger.py), then the weapon table, its texts and the call SGOs in one transaction (all or none,
     call_weapons.commit), then EDF6AutoTurret's vehicle data (autoturret/tools/build.py: the Kepler flak, the
     Bohr, the NPC Titan's side guns, their text rows; its own manifest Mods/.edf6at_data.json and backups), and
     last the plugins (PLUGINS: EDF6VehicleCrew and EDF6AutoTurret): each DLL, and its .ini (a new one when there
     is none; else the player's own, with only the settings this version adds appended: merge_ini); then the big
     map (it sets BigWorld in EDF6VehicleCrew.ini) and the test range's target-only mission (testrange/gen.py target_range,
     the one mission of its own mission pack, offline and online: tools/make_edf5_campaign.py RANGE), so everyone in an
     online room has the same map and the same objects (the user, 2026-10-05: one pack to play with others). The test range's forced loadout is never written: everyone picks their own class.

With StockVehicleStores=1 (or the older StockHeliStores=1) in the player's ini (on by default) install also gives the
stock vehicles' requests the stores they should carry (tools/make_stock_stores.py: the tanks, the missile launcher, the
flak, the bikes, the helicopters; EDF6AutoTurret's flak requests get theirs through its own manifest); with it 0 it takes
back what an earlier install gave them.

Uninstall removes the plugins and, when asked, the call weapons (their rows become placeholders that keep the
row numbers saves use), EDF6AutoTurret's vehicle data and the generated objects no other tool still needs.

Double-clicked (no mode, no --console, a console to read from: wants_window) the installer opens its own window
(tools/installer_ui.py: pywebview on WebView2, every menu item below as a button, its output streamed into the page,
and the feedback page); without the WebView2 runtime it says so and goes on with this console menu. --console always
gets the menu; a mode argument, --check-package, --check-workers and loadout-generate behave as before. The window
runs each item as `installer --ui-child --lang L MODE` (child_streams: unbuffered UTF-8, no closing prompt).
Menu 3 downloads the newest build from the test site, menu 4 sends feedback with the logs (tools/testhub.py: a
tester's account picks a test case; without one it goes anonymously, counted by a salted hash of the machine id; the
site itself is testhub/), menu 5 checks what is installed (check: reads only, the game may be running).
Menu 7 edits the map support's out-of-mission configuration in the player's EDF6VehicleCrew.ini (tools/support_config.py):
which support units can be called, their real crews' stock weapons, how many aircraft a call brings; its `l` edits the
out-of-game loadouts (tools/support_loadout.py: each seated call's soldiers and their colours, each support tank's and jet's
pylons) and, with the game closed, writes the files those need (and the ones an online host's presets needed here: the
plugin's pending list). Install writes them too.
`loadout-generate <game>` is the in-game loadout menu's (src/loadout_store.cpp): it runs the copy install leaves beside the
plugin (GENERATOR) hidden, and that makes only the variant files not there yet, as new names, the game running or not
(loadout_generate).
"""
from __future__ import annotations

import contextlib
import errno
import functools
import os
import re
import sys
import traceback
import time
from typing import Any, Iterator, Mapping

HERE = os.path.dirname(os.path.abspath(__file__))
# Kept on purpose: this file is the frozen installer's entry and also runs from a plain checkout / the tools zip without
# PYTHONPATH (tests/test_model_workers.py runs it that way), so it names its own module folders; SOURCE_PATH is what a
# Python child of it (build_release.py below) gets as PYTHONPATH.
SOURCE_PATH = [os.path.normpath(os.path.join(HERE, p)) for p in ('.', '../pylib', '../testrange', '../autoturret/tools')]
for _p in reversed(SOURCE_PATH):
    sys.path.insert(0, _p)

import allforces_launch  # noqa: E402
import edf41src  # noqa: E402
import gamedir  # noqa: E402
import modfiles  # noqa: E402
import modelpack  # noqa: E402
import wt_sound  # noqa: E402
import model_workers  # noqa: E402
from i18n import take_lang_arg, tr  # noqa: E402

PLUGIN = 'EDF6VehicleCrew'
PROCESS = modfiles.PROCESS
SECTION = 'VehicleCrew'
# Every plugin the pack ships, (file name without .dll / .ini, the ini's section): CMake builds each into
# build/Mods/Plugins (CMakeLists.txt, autoturret/CMakeLists.txt), tools/build_release.py bundles each one's DLL and
# ini into the exe, install writes them, uninstall removes them, check compares them (selftest pack_ships_every_plugin).
PLUGINS = ((PLUGIN, SECTION), ('EDF6AutoTurret', 'AutoTurret'))
PLUGIN_FILES = ('.dll', '.ini')            # shipped
# The plugin reads its War Thunder gun sounds from Mods/Plugins/<dll name>_wt/<clip>_<i>.wav (src/wt_clips.h).
WT_DIR = PLUGIN + '_wt'
# What a plugin writes beside itself: its log, the log rotated away (src/plugin.cpp RotateLog), the Primers' trace
# (src/primer.cpp TraceFile, ini PrimerTrace), its dumps of a hang (src/mission_watch.cpp) and of the object lists.
PLUGIN_RUNTIME = ('.log', '.log.1', '.log.2', '.primer.csv', '.variants_pending.txt', '.hang.dmp', '.objmt.dmp')
# What the player chose in the game (src/outfit41.cpp, src/armory_presets.cpp): theirs, an uninstall leaves it.
KEPT_CHOICES = tuple(f'Plugins/{PLUGIN}.{name}.ini' for name in ('outfit41', 'presets'))
# The in-game loadout menu's generator (the installer copied: install_generator), its status file and its lock
# (loadout_generate); uninstall removes them (remove_generator).
# The generator itself is tools/loadout_generator.py (frozen on its own, small: build_release.py GENERATOR_EXE).
from loadout_generator import (GENERATE_LOCK, GENERATE_STATUS, GENERATOR, generate_line, generate_lock, wait_generate_lock,  # noqa: E402,F401
                               generate_main, generate_menu_preview, generate_summary, generate_variants, loadout_generate,
                               write_generate_status)
GENERATOR_FILES = (GENERATOR, GENERATE_STATUS, GENERATE_LOCK)
import vanilla_launch  # noqa: E402   原版启动.cmd beside EDF6.exe, run by the generator above
ADDED_HEADER = '; ---- 新版本新增的设置（安装器补入，默认值）----'
# Settings whose shipped default became on (the user, 2026-10-07: "还有什么默认是关的，都打开，都装mod了，肯定要打开啊"):
# key -> (the old default, the new one). An existing ini still holding the old default gets the new one, once: the
# marker line it gets keeps a later install from turning back on what the player has turned off since. The others at 0
# are values, choices or debug logs, not features off (BigWorld is make_bigmap's to set with the big map).
NEW_DEFAULTS: dict[str, dict[str, tuple[str, str]]] = {
    SECTION: {'HeliLandMs': ('0', '5000'), 'RescueAutoBoard': ('0', '1'), 'SeatSwitchOnline': ('0', '1'),
              'StockVehicleStores': ('0', '1')},
}
DEFAULTS_MARK = '; edf6vc-defaults-2026-10-07：安装器已把仍是旧默认值 0 的 HeliLandMs、RescueAutoBoard、SeatSwitchOnline、' \
                'StockVehicleStores 改成开启（想关就改回，之后安装不会再改）'
# Later steps, each with its own mark (an ini that took the 10-07 step still takes these, once). Edf41MotherParts shipped 15
# (no 301 panels) from 2026-10-14 in the nightlies; the panels' release ships 31, and merge_ini keeps the player's old 15.
NEW_DEFAULTS_1017: dict[str, dict[str, tuple[str, str]]] = {
    SECTION: {'Edf41MotherParts': ('15', '31')},
}
DEFAULTS_MARK_1017 = '; edf6vc-defaults-2026-10-17：安装器已把仍是旧出厂值 15 的 Edf41MotherParts 改成 31' \
                     '（4.1 母舰的板甲也建出来；想改就改，之后安装不会再改）'
# The high view (the user, 2026-10-23: "俯瞰视角太小了"): its eye from 45 m over / 35 m behind to 90 / 55 (src/config.h
# highCamHeight / highCamBack); merge_ini keeps an old ini's 45 / 35, so it never saw the farther view.
NEW_DEFAULTS_1024: dict[str, dict[str, tuple[str, str]]] = {
    SECTION: {'HighCamHeight': ('45', '90'), 'HighCamBack': ('35', '55')},
}
DEFAULTS_MARK_1024 = '; edf6vc-defaults-2026-10-24：安装器已把仍是旧出厂值的高视角 HighCamHeight 45 / HighCamBack 35 ' \
                     '改成 90 / 55（想改就改，之后安装不会再改）'
# Fire key 4 on a pad (2026-11-08, docs/feedback/feedback-2026-11-08-grape-keys.md): the Grape's coax moved off the Car's throttle
# (LT) onto fire key 4, whose pad button shipped 0 (none); RB now (src/config.h vehicleFire4Button). merge_ini keeps an old
# ini's 0, which would leave the Grape's coax with no pad button at all.
NEW_DEFAULTS_1108: dict[str, dict[str, tuple[str, str]]] = {
    SECTION: {'VehicleFire4Button': ('0', '512')},
}
DEFAULTS_MARK_1108 = ('; edf6vc-defaults-2026-11-08：安装器已把仍是旧出厂值 0 的 VehicleFire4Button 改成 512（手柄 RB：'
                      '格雷普的同轴机枪；想改就改，之后安装不会再改）')
# Two flips at 2026-11-10, one step (one mark):
# - Free look off the middle button (docs/feedback/feedback-2026-11-10-freeview-key.md): on the stock drive page the middle button
#   is the row that sounds the Grape's horn, so free look (FreeLookKey) went to C and the high view (HighCamKey) from C to
#   L. The game's key store (COMMON.CFG) takes the same move once (common/edf/keybind.h kCrewSteps); this is the ini's.
# - The picture-in-picture scope (testhub #32, docs/feedback/feedback-2026-11-10-pip-scope.md): InfantryScope went from a switch
#   (1 the whole-screen eyepiece) to a mode whose default is 2 (the lens only, src/scope_pip.h); merge_ini keeps an old
#   ini's 1, which would never show the picture in the picture the maintainer asked for.
NEW_DEFAULTS_1110: dict[str, dict[str, tuple[str, str]]] = {
    SECTION: {'HighCamKey': ('0x43', '0x4C'), 'FreeLookKey': ('0x04', '0x43'), 'InfantryScope': ('1', '2')},
}
DEFAULTS_MARK_1110 = ('; edf6vc-defaults-2026-11-10：安装器已把仍是旧出厂值的观察键 FreeLookKey 0x04（鼠标中键，在格雷普上就是喇叭）'
                      '改成 0x43（C），高视角 HighCamKey 0x43（C）改成 0x4C（L），InfantryScope 1 改成 2（步兵开镜画中画：'
                      '镜外不放大、只放大镜片里；想要整屏放大就改回 1）（想改就改，之后安装不会再改）')
# The DXGI queue (docs/plans/plan-2026-11-24-optimization.md, B line): MaxFrameLatency shipped 1 (PR #369) and went back to 0
# (not set: the game's 3) after a heavy-scene A/B where 2 of 3 launches at 1 ran slow; merge_ini keeps an old ini's 1.
NEW_DEFAULTS_1124: dict[str, dict[str, tuple[str, str]]] = {
    SECTION: {'MaxFrameLatency': ('1', '0')},
}
DEFAULTS_MARK_1124 = ('; edf6vc-defaults-2026-11-24：安装器已把仍是旧出厂值 1 的 MaxFrameLatency 改成 0（不设显卡排队帧数，'
                      '保持系统默认；重场景实测设 1 时有降速）（想改就改，之后安装不会再改）')
NEW_DEFAULTS_1126: dict[str, dict[str, tuple[str, str]]] = {
    SECTION: {'HeliHoverKey': ('0x24', '0x48')},
}
DEFAULTS_MARK_1126 = '; edf6vc-defaults-2026-11-26：悬停键仍为旧出厂值 Home 时改为 H，之后安装保留玩家选择'
# Frames above 60 on by default (the maintainer, 2026-11-27: 「默认开启170帧数上限」): FrameRateCap shipped 0 (the game's
# 59.94 Hz); merge_ini keeps an old ini's 0, which would never get the higher frame rate.
NEW_DEFAULTS_1127: dict[str, dict[str, tuple[str, str]]] = {
    SECTION: {'FrameRateCap': ('0', '170')},
}
DEFAULTS_MARK_1127 = ('; edf6vc-defaults-2026-11-27：安装器已把仍是旧出厂值 0 的 FrameRateCap 改成 170（最多 170 帧；'
                      '想要原版 60 帧就改回 0，之后安装不会再改）')
NEW_DEFAULTS_1206: dict[str, dict[str, tuple[str, str]]] = {
    SECTION: {'MechJumpKey': ('0x20', '0x04')},
}
DEFAULTS_MARK_1206 = '; edf6vc-defaults-2026-12-06：步行机甲跳跃键仍为旧出厂值 0x20（空格）时恢复为 0x04（鼠标中键，与原版一致），之后安装保留玩家选择'
NEW_DEFAULTS_1217: dict[str, dict[str, tuple[str, str]]] = {
    SECTION: {'PlayerJetHailKey': ('0x48', '0')},
}
DEFAULTS_MARK_1217 = '; edf6vc-defaults-2026-12-17：呼叫飞机降落键仍为旧出厂值 0x48（H）时改为 0（默认关闭），之后安装保留玩家选择'
# Every step in order: (its mark, its flips). A step whose mark the ini has is done.
DEFAULTS_STEPS: tuple[tuple[str, dict[str, dict[str, tuple[str, str]]]], ...] = (
    (DEFAULTS_MARK, NEW_DEFAULTS),
    (DEFAULTS_MARK_1017, NEW_DEFAULTS_1017),
    (DEFAULTS_MARK_1024, NEW_DEFAULTS_1024),
    (DEFAULTS_MARK_1108, NEW_DEFAULTS_1108),
    (DEFAULTS_MARK_1110, NEW_DEFAULTS_1110),
    (DEFAULTS_MARK_1124, NEW_DEFAULTS_1124),
    (DEFAULTS_MARK_1126, NEW_DEFAULTS_1126),
    (DEFAULTS_MARK_1127, NEW_DEFAULTS_1127),
    (DEFAULTS_MARK_1206, NEW_DEFAULTS_1206),
    (DEFAULTS_MARK_1217, NEW_DEFAULTS_1217),
)


def bundle_dir() -> str:
    """Where the shipped plugin files are: inside the onefile exe, else the build output (build.cmd)."""
    if getattr(sys, 'frozen', False):
        return os.path.join(sys._MEIPASS, 'plugin')  # type: ignore[attr-defined]
    return os.path.normpath(os.path.join(HERE, '..', 'build', 'Mods', 'Plugins'))


def plugin_files() -> dict[str, tuple[bytes, bytes]]:
    """Each plugin's DLL and default ini (PLUGINS order), as shipped (or as build.cmd built them)."""
    src = bundle_dir()
    paths = [os.path.join(src, name + ext) for name, _ in PLUGINS for ext in PLUGIN_FILES]
    missing = [p for p in paths if not os.path.isfile(p)]
    if missing:
        raise SystemExit(tr('找不到 {join_missing}：先运行 build.cmd 构建插件',
                            '{join_missing} not found: run build.cmd first to build the '
                            'plugins').format(join_missing=', '.join(missing)))
    out: dict[str, tuple[bytes, bytes]] = {}
    for name, _ in PLUGINS:
        dll, ini = (modfiles.read(os.path.join(src, name + ext)) for ext in PLUGIN_FILES)
        out[name] = (dll, ini)
    return out


def shipped_dlls() -> dict[str, bytes]:
    """Each plugin's DLL by its file name, as shipped: the installer window's launch runs only an install of these."""
    return {name + '.dll': dll for name, (dll, _) in plugin_files().items()}


def wt_sound_files() -> dict[str, bytes]:
    """The War Thunder gun sounds (tools/wt_sound.py, assets/sound/wt) as shipped: build/Mods/Plugins/WT_DIR/<name>_<i>.wav,
    every one of them (a missing one is a broken package)."""
    src = os.path.join(bundle_dir(), WT_DIR)
    names = wt_sound.out_names()
    if getattr(sys, 'frozen', False):
        import install_assets
        return {n: install_assets.read('sounds/' + n) for n in names}
    missing = [n for n in names if not os.path.isfile(os.path.join(src, n))]
    if missing:
        raise SystemExit(tr('找不到 {WT_DIR} 里的 {join_missing}：先运行 build.cmd 构建插件',
                            '{join_missing} not found in {WT_DIR}: run build.cmd first').format(WT_DIR=WT_DIR, join_missing=', '.join(missing)))
    return {n: modfiles.read(os.path.join(src, n)) for n in names}


def ask(prompt: str) -> str:
    try:
        return input(prompt).strip()
    except EOFError:
        return ''


def pick_game() -> str | None:
    found = gamedir.find()
    if found:
        print(tr('游戏目录：{found}',
                 'Game folder: {found}').format(found=found))
        return found
    print(tr('没有自动找到游戏目录（需要同时有 EDF6.exe 和 Root.cpk）。',
             'The game folder was not found automatically (it is the one with both EDF6.exe and Root.cpk).'))
    while True:
        path = ask(tr('请把游戏目录粘贴到这里后回车（直接回车退出）：',
                      'Paste the game folder here and press Enter (just Enter to quit): ')).strip('"')
        if not path:
            return None
        if gamedir.is_game(path):
            return os.path.normpath(path)
        print(tr('这个目录里没有 EDF6.exe 和 Root.cpk，请重新输入。', 'That folder has no EDF6.exe and Root.cpk; try again.'))


def check_loader(game: str) -> None:
    if not (os.path.isfile(os.path.join(game, 'winmm.dll')) or os.path.isfile(os.path.join(game, 'ModLoader.ini'))):
        print(tr('！ 没有发现 EDFModLoader（游戏目录里的 winmm.dll / ModLoader.ini）。'
                 '本插件靠它加载，请先装好 EDFModLoader，否则装了也不会生效。',
                 '! EDFModLoader was not found (winmm.dll / ModLoader.ini in the game folder). The plugins are loaded by it: '
                 'install EDFModLoader first, or this install will have no effect.'))


# ---------------------------------------------------------------- the ini

_KEY = re.compile(r'^\s*([A-Za-z0-9_]+)\s*=')
_SECTION = re.compile(r'^\s*\[([^\]]+)\]')


def _keys(lines: list[str], section_name: str = SECTION) -> dict[str, int]:
    """Key (lower case) -> its line, within [section_name]; section names are case-insensitive as in Win32."""
    out: dict[str, int] = {}
    section = ''
    for i, line in enumerate(lines):
        m = _SECTION.match(line)
        if m:
            section = m.group(1).strip()
            continue
        m = _KEY.match(line)
        if m and section.lower() == section_name.lower():
            out.setdefault(m.group(1).lower(), i)
    return out


def merge_ini(user: str, shipped: str, section: str = SECTION) -> tuple[str, list[str], list[str]]:
    """The player's ini with every setting of the shipped one it lacks appended to [section] (each with
    the comment lines above it in the shipped file), and nothing of theirs changed. Returns (text, keys added,
    keys of theirs the shipped ini no longer has: the plugin ignores them)."""
    nl = '\r\n' if '\r\n' in user else '\n'
    have = _keys(user.splitlines(), section)
    ship_lines = shipped.splitlines()
    ship = _keys(ship_lines, section)
    added: list[str] = []
    block: list[str] = []
    for key, i in ship.items():
        if key in have:
            continue
        j = i
        while j > 0 and ship_lines[j - 1].lstrip().startswith(';') and not ship_lines[j - 1].lstrip().startswith('; ----'):
            j -= 1
        block += ship_lines[j:i + 1]
        added.append(_KEY.match(ship_lines[i]).group(1))
    gone = [k for k in (_KEY.match(user.splitlines()[i]).group(1) for i in have.values()) if k.lower() not in ship]
    if not added:
        return user, added, gone
    lines = user.splitlines()
    heads = [(i, m.group(1).strip()) for i, m in ((i, _SECTION.match(x)) for i, x in enumerate(lines)) if m]
    start = next((i for i, name in heads if name.lower() == section.lower()), None)
    if start is None:
        lines.append(f'[{section}]')
        start = len(lines) - 1
    end = next((i for i, _ in heads if i > start), len(lines))   # the section runs to the next one
    while end > start + 1 and not lines[end - 1].strip():
        end -= 1
    insert = ['', ADDED_HEADER, *block]
    merged = lines[:end] + insert + lines[end:]
    return nl.join(merged) + nl, added, gone


def apply_new_defaults(text: str, section: str = SECTION) -> tuple[str, list[str]]:
    """`text` (an ini) through every DEFAULTS_STEPS step not taken yet: each key of [section] that still holds its old
    default gets the new one, and the step's mark goes after the section's head; a step whose mark is there already is
    skipped. Returns (text, keys changed)."""
    changed: list[str] = []
    for mark, defaults in DEFAULTS_STEPS:
        text, flipped = _apply_defaults_step(text, section, mark, defaults)
        changed += flipped
    return text, changed


def _apply_defaults_step(text: str, section: str, mark: str,
                         defaults: dict[str, dict[str, tuple[str, str]]]) -> tuple[str, list[str]]:
    flips = defaults.get(section, {})
    if not flips or mark.split('：', 1)[0] in text:
        return text, []
    nl = '\r\n' if '\r\n' in text else '\n'
    lines = text.splitlines()
    have = _keys(lines, section)
    changed: list[str] = []
    for key, (old, new) in flips.items():
        i = have.get(key.lower())
        if i is None:
            continue
        name, _, rest = lines[i].partition('=')
        value, sep, comment = rest.partition(';')
        if value.strip() != old:
            continue
        lines[i] = f'{name}={new}' + (f' {sep}{comment}' if sep else '')
        changed.append(key)
    head = next((i for i, x in enumerate(lines) if (m := _SECTION.match(x)) and m.group(1).strip().lower() == section.lower()), None)
    if head is None:
        return text, []
    lines.insert(head + 1, mark)
    return nl.join(lines) + nl, changed


def planned_ini(user: str, shipped: str, section: str = SECTION) -> tuple[str, list[str], list[str], list[str]]:
    """The player's ini as install_plugin writes it: merge_ini, then apply_new_defaults. (text, added, gone, moved to a new default)."""
    text, added, gone = merge_ini(user, shipped, section)
    text, flipped = apply_new_defaults(text, section)
    return text, added, gone, flipped


def player_ini_text(game: str, shipped_ini: bytes) -> str:
    """The ini the plugin will read after this install: the player's own as install_plugin leaves it (planned_ini),
    else the shipped one."""
    path = os.path.join(game, 'Mods', 'Plugins', PLUGIN + '.ini')
    shipped = (shipped_ini[3:] if shipped_ini.startswith(b'\xef\xbb\xbf') else shipped_ini).decode('utf-8', errors='replace')
    if not os.path.isfile(path):
        return shipped
    with open(path, 'rb') as f:
        raw = f.read()
    raw = raw[3:] if raw.startswith(b'\xef\xbb\xbf') else raw
    return planned_ini(raw.decode('utf-8', errors='replace'), shipped)[0]


def material_compat_wanted(ini_text: str) -> bool:
    """Install-time EDF4.1 material conversion; absent/invalid keeps the shipped default on.

    Read the same effective (first) key and case-insensitive section used by the INI merger. An explicit zero in the
    player's planned INI restores EDF6's unmodified same-name shaders on the next installation.
    """
    lines = ini_text.lstrip('\ufeff').splitlines()
    at = _keys(lines).get('edf41materialcompatibility')
    if at is None:
        return True
    value = lines[at].partition('=')[2].partition(';')[0].strip()
    try:
        return int(value, 0) != 0
    except ValueError:
        return True


def install_plugin(game: str, dll: bytes, shipped_ini: bytes, name: str = PLUGIN, section: str = SECTION) -> None:
    dst = os.path.join(game, 'Mods', 'Plugins')
    modfiles.atomic_write(os.path.join(dst, name + '.dll'), dll)
    print(tr('写入', 'Writing'), os.path.join(dst, name + '.dll'))
    ini = os.path.join(dst, name + '.ini')
    if not os.path.isfile(ini):
        # A fresh install has already adopted this release's defaults. Record that
        # now, before the player changes one, so a later update keeps their choice.
        bom = shipped_ini.startswith(b'\xef\xbb\xbf')
        text, _ = apply_new_defaults(shipped_ini.decode('utf-8-sig'), section)
        modfiles.atomic_write(ini, (b'\xef\xbb\xbf' if bom else b'') + text.encode('utf-8'))
        print(tr('写入', 'Writing'), ini)
        return
    with open(ini, 'rb') as f:
        raw = f.read()
    bom = raw.startswith(b'\xef\xbb\xbf')
    user = raw[3:].decode('utf-8') if bom else raw.decode('utf-8', errors='surrogateescape')
    text, added, gone, flipped = planned_ini(user, shipped_ini.decode('utf-8'), section)
    if text != user:   # the migration marker itself must persist even when every default was already current
        modfiles.atomic_write(ini, (b'\xef\xbb\xbf' if bom else b'') + text.encode('utf-8', errors='surrogateescape'))
    if added:
        print(tr('保留你的 {ini}，补入新版本新增的设置：{join_added}',
                 'Kept your {ini}, adding the settings this version adds: '
                 '{join_added}').format(ini=ini, join_added=', '.join(added)))
    elif not flipped:
        print(tr('保留你的 {ini}（没有需要补的新设置）',
                 'Kept your {ini} (no new settings to add)').format(ini=ini))
    if flipped:
        print(tr('  这些设置的出厂默认值已更新，你的 ini 里还是旧默认值，已改成新默认值：{join_flipped}（想改就改回，'
                 '之后安装不会再改）',
                 '  These settings have new defaults and yours still had the '
                 'old ones, so they now have the new ones: {join_flipped} '
                 '(change them back if you like; later installs will not touch '
                 'them again)').format(join_flipped=', '.join(flipped)))
    if gone:
        print(tr('  其中 {join_gone} 新版本已不再使用，可以手动删掉',
                 '  {join_gone}: no longer used by this version, you may delete '
                 'them').format(join_gone=', '.join(gone)))


def install_wt_sounds(game: str, files: dict[str, bytes]) -> None:
    """The plugin's WT_DIR: only this pack's own WAVs (the folder's other files are not ours)."""
    dst = os.path.join(game, 'Mods', 'Plugins', WT_DIR)
    import install_files
    paths = [os.path.join(dst, name) for name in files]
    if not install_files.deploy(paths, list(files.values()), None):
        for path, data in zip(paths, files.values()):
            if modfiles.read(path) != data:
                modfiles.atomic_write(path, data)
    print(tr('写入', 'Writing'), dst, tr('（{len_files} 个文件）',
                                       '({len_files} files)').format(len_files=len(files)))


def remove_wt_sounds(game: str) -> None:
    dst = os.path.join(game, 'Mods', 'Plugins', WT_DIR)
    for name in wt_sound.out_names():
        path = os.path.join(dst, name)
        if os.path.isfile(path):
            os.remove(path)
    try:
        os.rmdir(dst)   # only when nothing else is in it
    except OSError:
        pass
    print(tr('删除', 'Deleting'), dst)


COOP_RELEASE_BASE = 'https://github.com/hajisensai/edf-coop-stable/releases/latest/download'
COOP_ALLOWED_HOSTS = ('github.com', 'release-assets.githubusercontent.com', 'objects.githubusercontent.com')
COOP_DLL = 'EDF6Coop.dll'


def _coop_fetch(url: str, timeout: int, max_bytes: int) -> bytes:
    from http.client import HTTPException  # noqa: F401
    import urllib.request
    from urllib.parse import urlsplit
    req = urllib.request.Request(url, headers={'User-Agent': 'edf6-installer', 'Accept-Encoding': 'identity'})
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        final = urlsplit(resp.geturl())
        if final.scheme != 'https' or final.hostname not in COOP_ALLOWED_HOSTS:
            raise ValueError(f'Unexpected EDF6Coop download host: {final.hostname}')
        data = resp.read(max_bytes + 1)
        if len(data) > max_bytes:
            raise ValueError('EDF6Coop download exceeds size limit')
        return data


def sync_edf6_coop(game: str) -> bool:
    """Download and verify the latest EDF6Coop.dll into Mods/Plugins/ so online play stays in sync.
    Returns True when EDF6Coop.dll is verified up to date, False if skipped or network failed."""
    if os.environ.get('EDF6_SKIP_COOP_SYNC') == '1':
        return False
    import hashlib
    from http.client import HTTPException
    dst = os.path.join(game, 'Mods', 'Plugins', COOP_DLL)
    print(tr('正在检查并同步最新版 EDF6Coop……', 'Checking and syncing latest EDF6Coop...'), flush=True)
    try:
        sha_text = _coop_fetch(f'{COOP_RELEASE_BASE}/{COOP_DLL}.sha256', timeout=8, max_bytes=4096).decode('utf-8', 'replace')
        match = re.search(r'\b([0-9a-fA-F]{64})\b', sha_text)
        if not match:
            raise ValueError('Invalid EDF6Coop.dll.sha256')
        expected = match.group(1).lower()
        if os.path.isfile(dst):
            with open(dst, 'rb') as f:
                if hashlib.file_digest(f, 'sha256').hexdigest() == expected:
                    print(tr('EDF6Coop 已是最新版，无需重新下载。', 'EDF6Coop is already up to date.'), flush=True)
                    return True
        print(tr('正在下载最新版 EDF6Coop.dll……', 'Downloading latest EDF6Coop.dll...'), flush=True)
        raw = _coop_fetch(f'{COOP_RELEASE_BASE}/{COOP_DLL}', timeout=45, max_bytes=32 << 20)
        if not raw.startswith(b'MZ'):
            raise ValueError('Downloaded EDF6Coop.dll is not a valid PE executable')
        if hashlib.sha256(raw).hexdigest() != expected:
            raise ValueError('EDF6Coop.dll SHA-256 mismatch')
        modfiles.atomic_write(dst, raw)
        print(tr('已同步更新 EDF6Coop：{dst}',
                 'Updated EDF6Coop: {dst}').format(dst=dst), flush=True)
        return True
    except (OSError, HTTPException, ValueError) as exc:
        print(tr('！ 无法自动同步 EDF6Coop（{exc}）；如需联机请手动更新 EDF Coop。',
                 '! Could not auto-sync EDF6Coop ({exc}); for online play '
                 'please update EDF Coop manually.').format(exc=exc), flush=True)
        return False


def remove_plugin(game: str) -> None:
    """Every plugin of the pack (PLUGINS), its ini and the logs it wrote beside itself."""
    for name, _ in PLUGINS:
        for ext in PLUGIN_FILES + PLUGIN_RUNTIME:
            path = os.path.join(game, 'Mods', 'Plugins', name + ext)
            if os.path.isfile(path):
                os.remove(path)
                print(tr('删除', 'Deleting'), path)


# ---------------------------------------------------------------- install / uninstall


def misaligned(game: str, error: Exception) -> bool:
    """Explains call_weapons.Misaligned (the weapon texts no longer line up with the table). True when
    call_weapons.repair can fix it (a first install kept the files as they were), after warning what a repair
    loses."""
    import call_weapons
    print('\n' + tr('！ ', '! ') + str(error))
    if not os.path.isfile(os.path.join(game, 'Mods', call_weapons.MANIFEST)):
        return False
    later = call_weapons.changed_since(game, call_weapons.load_manifest(game), call_weapons.SHARED)
    if later:
        print(tr('  注意：这些文件在本插件上次安装之后被别的工具改过，恢复会丢掉那些改动（之后重新运行那个 MOD 的安装即可补回）'
                 '：{files}',
                 '  Note: these files were changed by another tool after this '
                 "plugin's last install; restoring them loses those changes "
                 "(run that mod's install again afterwards to get them back): "
                 '{files}').format(files=tr('、', ', ').join(later)))
    return True


def repair_weapons(game: str) -> None:
    import call_weapons
    for rel in call_weapons.repair(game):
        print(tr('恢复', 'Restoring'), rel)


def stack_weapons(game: str) -> dict[str, bytes] | None:
    """The call weapons stacked onto the weapon table; when its texts no longer line up, offers to put the
    files back as they were before the first install (call_weapons.repair) and stacks again. None: cancelled."""
    import call_weapons
    try:
        return call_weapons.stack(game)
    except call_weapons.Misaligned as e:
        if not misaligned(game, e):
            return None
        if ask(tr('输入 y 把武器表和武器说明恢复到第一次安装本插件之前的样子，然后继续安装；其它 = 取消：',
                  'Enter y to restore the weapon table and its texts to how they were before this plugin was first installed, '
                  'then go on installing; anything else = cancel: ')).lower() != 'y':
            return None
        repair_weapons(game)
        return call_weapons.stack(game)


def retire_weapons(game: str) -> bool:
    """Turns the call weapons into placeholders (call_weapons.uninstall). When the weapon texts no longer line
    up with the table, offers what install offers (repair: the files back to before the first install, which
    takes the call weapons out too), or to leave the table alone and remove only the plugin and the generated
    objects. False: cancelled, nothing changed."""
    import call_weapons
    try:
        # Rows past the game's own 0x800 weapon records go (call_weapons.past_room): without the plugin the game would
        # write past its records for each. A save with one of them equipped crashes once its row is gone.
        past = call_weapons.past_room_rows(game)
        if past:
            more = ' ……' if len(past) > 6 else ''
            print(tr('武器表有 {p0} 行，没有插件时游戏只能记录 {p1} 把武器：卸载要删掉最后 {len_past} 行（{join_past_6}{more}）'
                     '，否则游戏会写坏内存。',
                     'The weapon table has {p0} rows, but without the plugin the '
                     'game keeps only {p1} weapons: uninstalling deletes the last '
                     '{len_past} rows ({join_past_6}{more}), or the game would '
                     'corrupt its memory.').format(p0=call_weapons.NATIVE_WEAPONS + len(past), p1=call_weapons.NATIVE_WEAPONS, len_past=len(past), join_past_6=', '.join(past[:6]), more=more))
            if ask(tr('请先在每个存档里卸下这些武器（装备着的存档在删行后会闪退）。已卸下输入 y 继续；其它 = 取消：',
                      'First unequip these weapons in every save (a save with one equipped crashes once its row is gone). '
                      'Done: enter y to go on; anything else = cancel: ')).lower() != 'y':
                return False
        call_weapons.uninstall(game, unequipped=bool(past))
        return True
    except call_weapons.Misaligned as e:
        repairable = misaligned(game, e)
    print(tr('  也可以跳过武器表：武器表和武器说明一个字节都不动，只删插件和生成的模型（呼叫武器的行留着，照原版 KM6 呼叫；'
             '玩家喷气机请求要用的模型仍被这些行登记着，会保留）。',
             '  You can also skip the weapon table: the table and its texts stay byte for byte, only the plugins and the '
             'generated models go (the call weapons\' rows stay and call like the stock KM6; the models the player jet '
             'requests need stay registered by those rows and are kept).'))
    prompt = (tr('输入 y 把武器表和武器说明恢复到第一次安装本插件之前的样子（呼叫武器随之去掉），然后继续卸载；',
                 'Enter y to restore the weapon table and its texts to how they were before this plugin was first installed '
                 '(the call weapons go with it), then go on uninstalling; ')
              if repairable else '') + tr('输入 s 跳过武器表继续卸载；其它 = 取消：',
                                          'enter s to skip the weapon table and go on uninstalling; anything else = cancel: ')
    choice = ask(prompt).lower()
    if choice == 'y' and repairable:
        repair_weapons(game)
        return True
    if choice == 's':
        rows = len(call_weapons.row_ids(call_weapons.base(game, call_weapons.TABLE)))
        if rows > call_weapons.NATIVE_WEAPONS:   # the table left as it is, without the plugin: the game writes past
            print(tr('不能跳过：武器表有 {rows} 行，没有插件时游戏只能记录 {p0} 把武器，会写坏内存。',
                     'Cannot skip: the weapon table has {rows} rows, and without '
                     'the plugin the game keeps only {p0} weapons; it would corrupt '
                     'its memory.').format(rows=rows, p0=call_weapons.NATIVE_WEAPONS))
            return False
    return choice == 's'


def build_autoturret(game: str) -> tuple[dict[str, bytes], bool] | None:
    """EDF6AutoTurret's vehicle data made in memory (autoturret/tools/build.py build_files, from Root.cpk), and
    whether install_autoturret may back up and overwrite the Mods files it replaces that are not its own (another
    mod's, or its own changed since: build.py --force, here asked). None: cancelled, nothing written."""
    import build as at_build
    import make_optics
    files = {rel: make_optics.redirect(data)[0] if rel.upper().startswith('OBJECT/') and rel.upper().endswith('.SGO') else data
             for rel, data in at_build.build_files().items()}
    problems = at_build.foreign(os.path.join(game, 'Mods'), files)
    if not problems:
        return files, False
    print(tr('\n！ EDF6AutoTurret 的车辆数据要替换下面这些不是它写的文件（别的 MOD 的，或它写之后被改过）：',
             '\n! EDF6AutoTurret\'s vehicle data replaces these files it did not write (another mod\'s, or changed since it wrote them):'))
    for p in problems:
        print('  ', p)
    if ask(tr('输入 y 先备份这些文件再替换（卸载时按备份恢复）；其它 = 取消：',
              'Enter y to back these files up and replace them (uninstall restores the backups); anything else = cancel: ')).lower() != 'y':
        return None
    return files, True


def install_autoturret(game: str, files: dict[str, bytes], force: bool) -> None:
    """Writes EDF6AutoTurret's vehicle data and their WEAPONTEXT rows (after the call weapons: the rows go into the
    tables as call_weapons left them), recorded in its own manifest with backups (autoturret/tools/build.py)."""
    import build as at_build
    print(tr('写入 EDF6AutoTurret 的车辆数据（防空车、玻尔斯、关卡防空车、NPC 泰坦副炮和它们的武器说明行；'
             '记录在 Mods/.edf6at_data.json）……',
             'Writing EDF6AutoTurret\'s vehicle data (the flak, the Bohr, the missions\' flak, the NPC Titan\'s side guns and '
             'their weapon text rows; recorded in Mods/.edf6at_data.json)...'))
    import make_optics
    import ledger
    import menu_preview
    import rootcpk
    led, source = ledger.Ledger(game), None
    final = {}
    for rel, data in files.items():
        if rel.upper().startswith('OBJECT/') and rel.upper().endswith('.SGO'):
            data, needs = make_optics.redirect(data)
            if needs:
                if source is None:
                    source = rootcpk.Game(game)
                data, _ = make_optics.range_vehicle(led, source, data, make_optics.OWNER)
            if rel.upper() == menu_preview.TANK_BASE:
                # The support tank's base is a unified model file (docs/re/unified-model-re.md) made by its writer, so
                # AutoTurret's manifest records the bytes on disk (no other hash is ever layered over its SGOs).
                if source is None:
                    source = rootcpk.Game(game)
                data = menu_preview.unify_vehicle(source, rel, data, game)
        final[rel] = data
    at_build.install(os.path.join(game, 'Mods'), text=True, force=force, files=final, proteus=True)


def remove_autoturret(game: str) -> None:
    """Puts back what install_autoturret (or autoturret/tools/build.py install) replaced, by its manifest; a file
    or row changed since by someone else stays. Without the manifest there is nothing recorded to put back."""
    import build as at_build
    mods = os.path.join(game, 'Mods')
    if not at_build.installed(mods):
        return
    print(tr('恢复 EDF6AutoTurret 改过的车辆数据（按 Mods/.edf6at_data.json；之后被别的 MOD 改过的文件和行保持原样）……',
             'Restoring the vehicle data EDF6AutoTurret changed (by Mods/.edf6at_data.json; files and rows another mod '
             'changed since stay as they are)...'))
    at_build.uninstall(mods, force=False)


def build_asset(cache: Any, module: Any, label: str, builder: Any = None, settings: dict | None = None, *,
                pre_shas: dict[str, str] | None = None) -> Any:
    """Only regenerate an asset group when its recipe, inputs, `settings` (the ini's choices it is built by) or
    installed outputs changed. `module`: the group's generator (a make_<group> module, or buildcache.tool's)."""
    started = time.perf_counter()
    if cache.current(module.OWNER, settings, shas_override=pre_shas):
        print(tr('{label}：校验通过，复用已有资源（{p0:.1f} 秒）',
                 '{label}: verified, reusing the installed files ({p0:.1f} '
                 's)').format(label=label, p0=time.perf_counter() - started), flush=True)
        return None
    print(tr('{label}：生成中（首次安装或输入/输出发生变化）……',
             '{label}: generating (first install, or its inputs / outputs '
             'changed)...').format(label=label), flush=True)
    built = (builder or module.build)(cache.game)
    print(tr('{label}：生成完成（{p0:.1f} 秒）',
             '{label}: generated ({p0:.1f} s)').format(label=label, p0=time.perf_counter() - started), flush=True)
    return built


Asset = tuple[str, str, tuple, 'dict | None']   # (group, label, its builder's extra arguments, settings: build_asset's)


def build_assets(cache: Any, assets: list[Asset], *, pre_shas: dict[str, str] | None = None) -> dict[str, Any]:
    """Every group of `assets` (build_asset each): its files, None when the installed ones are current. The groups to
    build are built side by side, model_workers.group_workers() at a time, each in a process of its own
    (buildcache.build_group): they only read the game and the models (nothing is written before all are built), and one
    after the other they left all but two of the cores idle (a first install's generating: 29 minutes; 4 at a time on
    16 cores, under 6, 2026-11-10, docs/feedback/feedback-2026-11-10-installer-en.md). One at a time (a small machine), here, in order, as before."""
    import buildcache
    cache.prefetch([group for group, _, _, _ in assets])
    out: dict[str, Any] = {}
    todo: list[Asset] = []
    for group, label, args, settings in assets:
        assert group in buildcache.GROUPS, group
        started = time.perf_counter()
        if cache.current(group, settings, shas_override=pre_shas):
            print(tr('{label}：校验通过，复用已有资源（{p0:.1f} 秒）',
                     '{label}: verified, reusing the installed files ({p0:.1f} '
                     's)').format(label=label, p0=time.perf_counter() - started), flush=True)
            out[group] = None
        else:
            todo.append((group, label, args, settings))
    todo = download_assets(cache, todo, out)
    workers = model_workers.group_workers()
    if workers <= 1 or len(todo) <= 1:
        for group, label, args, _ in todo:
            started = time.perf_counter()
            print(tr('{label}：生成中（首次安装或输入/输出发生变化）……',
                     '{label}: generating (first install, or its inputs / outputs '
                     'changed)...').format(label=label), flush=True)
            out[group] = buildcache.builder(group)(cache.game, *args)
            print(tr('{label}：生成完成（{p0:.1f} 秒）',
                     '{label}: generated ({p0:.1f} s)').format(label=label, p0=time.perf_counter() - started), flush=True)
        return out
    started = time.perf_counter()
    print(tr('生成 {len_todo} 组资源（首次安装或输入/输出发生变化），{p0} 组同时进行：',
             'Generating {len_todo} asset groups (first install, or their '
             'inputs / outputs changed), {p0} at a time:').format(len_todo=len(todo), p0=min(workers, len(todo))), flush=True)
    for _, label, _, _ in todo:
        print('  ' + label, flush=True)
    results = model_workers.run_jobs([(buildcache.build_group, (cache.game, group, args), label)
                                      for group, label, args, _ in todo], workers)
    out.update({group: files for (group, *_), files in zip(todo, results)})
    print(tr('{len_todo} 组资源生成完成（{p0:.1f} 秒）',
             '{len_todo} asset groups generated ({p0:.1f} s)').format(len_todo=len(todo), p0=time.perf_counter() - started), flush=True)
    return out


def prebuilt_keys(cache: Any, assets: list[Asset]) -> dict[str, str]:
    """Each group's key in the test site's store (pylib/prebuilt.py), from the signature cache.current recorded."""
    import prebuilt
    import buildcache
    environment = prebuilt.environment(cache.recipes[buildcache.NATIVE])
    identity = prebuilt.game_identity(cache.game)
    return {group: prebuilt.key(cache.game, group, cache.recipes[group], cache.signatures[group]['inputs'], settings,
                                environment, identity)
            for group, _, _, settings in assets}


def download_assets(cache: Any, todo: list[Asset], out: dict[str, Any]) -> list[Asset]:
    """The groups of `todo` the test site holds, downloaded into `out` (pylib/prebuilt.py: the very files an installer
    of this build generated from the same inputs); the rest returned, to generate."""
    import prebuilt
    if not todo or not prebuilt.enabled():
        return todo
    from concurrent.futures import ThreadPoolExecutor
    started = time.perf_counter()
    keys = prebuilt_keys(cache, todo)
    print(tr('从测试站下载 {len_todo} 组预生成资源（同一版本生成器对同样输入的结果；没有的再在本机生成）……',
             'Downloading {len_todo} pre-generated asset groups from the '
             'test site (the same generator and inputs as here; the ones '
             'not there are generated here)...').format(len_todo=len(todo)), flush=True)
    # groups 3 at a time, their files 8 at a time (two pools: a group's task waits on its files')
    with ThreadPoolExecutor(max_workers=8) as files, ThreadPoolExecutor(max_workers=3) as groups:
        missed: dict[str, tuple[str, str]] = {}
        got = list(groups.map(lambda asset: prebuilt.fetch(asset[0], keys[asset[0]], files, missed=missed), todo))
    left = []
    size = 0
    for asset, files in zip(todo, got):
        if files is None:
            left.append(asset)
            continue
        out[asset[0]] = prebuilt.from_files(asset[0], files)
        size += sum(len(data) for data in files.values())
    print(tr('下载了 {len_todo_len_left} 组（{size_1000000_0:.0f} MB，{p0:.1f} '
             '秒），{len_left} 组在本机生成',
             'Downloaded {len_todo_len_left} groups ({size_1000000_0:.0f} '
             'MB, {p0:.1f} s), {len_left} to generate here').format(len_todo_len_left=len(todo) - len(left), size_1000000_0=size / 1000000.0, p0=time.perf_counter() - started, len_left=len(left)), flush=True)
    say_missed(missed)
    return left


def say_missed(missed: dict[str, tuple[str, str]]) -> None:
    """Why groups were not downloaded (prebuilt.fetch's `missed`), a line per kind of failure: an install that generates
    everything for half an hour says in its log whether the network, the store or the bytes were at fault."""
    import prebuilt
    of = {kind: sorted(group for group, (k, _) in missed.items() if k == kind)
          for kind in (prebuilt.ABSENT, prebuilt.OFFLINE, prebuilt.DAMAGED)}
    if names := of[prebuilt.ABSENT]:
        print(tr('  测试站没有与本机输入对应的预生成资源（这一版还没填充，或模型、设置与发布包不同）：{count} 组（{names}）',
                 '  Not on the test site for these inputs (this build is not seeded yet, or the models or settings are not '
                 'the release\'s): {count} groups ({names})').format(count=len(names), names=', '.join(names)), flush=True)
    if names := of[prebuilt.OFFLINE]:
        print(tr('  测试站没有正常应答（{reason}）：{count} 组（{names}）', '  The test site did not answer ({reason}): {count} groups ({names})')
              .format(reason=missed[names[0]][1], count=len(names), names=', '.join(names)), flush=True)
    for name in of[prebuilt.DAMAGED]:
        print(tr('  下载到的内容校验不通过，没有使用：{name}（{reason}）', '  Downloaded but failed its check, not used: {name} ({reason})')
              .format(name=name, reason=missed[name][1]), flush=True)


def seed(game: str) -> int:
    """Fill the test site's store (pylib/prebuilt.py) for this installer build: every asset group of the shipped ini's
    settings the site does not hold yet, generated (nothing written to the game) and uploaded. Run by the released
    installer itself (its recipes and environment are the players'), with a developer account (testhub.hub_for_dev)."""
    import buildcache
    import prebuilt
    import rootcpk
    if modfiles.game_running():   # the call weapons' stack refuses then (call_weapons): every group built for nothing
        print(tr('{PROCESS} 正在运行，seed 不做（完整安装要求游戏关着）；下次再试。',
                 '{PROCESS} is running: no seed now (its install needs the '
                 'game closed); try again later.').format(PROCESS=PROCESS), flush=True)
        return 1
    rootcpk.use(game)
    plugins = plugin_files()
    assets = asset_groups(plugins[PLUGIN][1].decode('utf-8-sig'))
    cache = buildcache.Cache(game)
    for group, _, _, settings in assets:
        cache.current(group, settings)   # its signature: the inputs prebuilt_keys reads
    keys = prebuilt_keys(cache, assets)
    missing = []
    try:
        for asset in assets:
            if prebuilt.present(keys[asset[0]]):
                print(tr('已有', 'Present'), asset[0], keys[asset[0]][:12], flush=True)
            else:
                missing.append(asset)
    except prebuilt.Offline as e:
        print(tr('测试站没有响应（{e}），seed 不做；下次再试。',
                 'The test site did not answer ({e}): no seed now.').format(e=e),
              flush=True)
        return 1
    print(tr('{len_missing} 组要生成并上传',
             '{len_missing} groups to generate and upload').format(len_missing=len(missing)), flush=True)
    workers = model_workers.group_workers()

    def send(batch: list, results: list) -> int:
        return sum(prebuilt.upload(group, keys[group], prebuilt.to_files(group, built)) is False
                   for (group, *_), built in zip(batch, results))

    # A batch goes up while the next one builds (a developer's upload is the slower of the two: tens of MB at a few
    # hundred KB/s), one batch held at most: the next is sent once the one before it is.
    from concurrent.futures import ThreadPoolExecutor
    failed = 0
    with ThreadPoolExecutor(1) as uploader:
        pending = None
        for start in range(0, len(missing), max(1, workers)):
            batch = missing[start:start + max(1, workers)]
            results = model_workers.run_jobs([(buildcache.build_group, (game, group, args), label)
                                              for group, label, args, _ in batch], workers)
            if pending is not None:
                failed += pending.result()
            pending = uploader.submit(send, batch, results)
        if pending is not None:
            failed += pending.result()
    return seed_maps(game) or (1 if failed else 0)


SEED_SCRATCH = 'EDF6 prebuilt seed (scratch)'   # beside the game folder: its hard links are on the same volume


def link_tree(game: str, copy: str) -> int:
    """Every file of the game folder but Mods hard-linked into `copy` (its folders made level by level): what an
    install reads there is the archives, EDF.dll, EDF6.exe and loose files too (SOUND/PC: make_edf41_objects's,
    make_edf5_dlc's, pylib/acb.py's cue lists). An install writes Mods, and beside EDF6.exe only by replacing
    (modfiles.atomic_write: os.replace), never into a linked file. The files linked."""
    count = 0
    for folder, dirs, files in os.walk(game):
        rel = os.path.relpath(folder, game)
        if rel == '.':
            dirs[:] = [d for d in dirs if d.upper() != 'MODS']
        os.makedirs(os.path.join(copy, rel), exist_ok=True)
        for name in files:
            os.link(os.path.join(folder, name), os.path.join(copy, rel, name))
            count += 1
    return count


def seed_maps(game: str) -> int:
    """The maps' results of the store (pylib/prebuilt.py: the underlay and DESTRUCT of every map) for this installer
    build. Their inputs are Mods/MAP as an install leaves it before that step (the EDF5, EDF4.1 and X-Morph maps, the
    big map, ...), so they are made by a whole install, of the shipped ini, into a scratch copy of the game: every
    file of the game folder but Mods hard-linked (link_tree: no copy of tens of GB), an empty Mods, a map memo of its own (mapcache.ENV: every map not on the site is
    built, none taken from this machine's memo) and prebuilt.ENV_SEED: each map result the install builds is uploaded
    (make_map_underlay._job, make_destruct_data.job); the asset groups it downloads (uploaded just before). The
    scratch folder is removed after, the game folder itself is only read."""
    import shutil
    import mapcache
    import prebuilt
    scratch = os.path.join(os.path.dirname(os.path.abspath(game)), SEED_SCRATCH)
    if os.path.lexists(scratch):
        shutil.rmtree(scratch)   # an earlier seed's that did not finish
    copy = os.path.join(scratch, 'game')
    saved = dict(os.environ)
    try:
        linked = link_tree(game, copy)
        os.makedirs(os.path.join(copy, 'Mods'))
        print(tr('硬链接了 {linked} 个游戏文件',
                 '{linked} game files hard-linked').format(linked=linked), flush=True)
        for other in (gamedir.EDF41, gamedir.EDF5):   # the other games the real folder's install finds next to it
            found = gamedir.find_other(other, near=game)
            if found:
                os.environ.setdefault(other[2], found)
        os.environ[mapcache.ENV] = os.path.join(scratch, 'install-cache')
        os.environ[prebuilt.ENV_SEED] = '1'
        failed_list = os.path.join(scratch, 'not-uploaded.txt')
        os.environ[prebuilt.ENV_SEED_FAILED] = failed_list
        print(tr('在临时副本 {copy} 里完整安装一次，上传测试站没有的地图托底与地形破坏数据……',
                 'A whole install into the scratch copy {copy}, uploading '
                 'the map underlays and destruction data the test site lacks...').format(copy=copy), flush=True)
        install(copy)
        try:
            with open(failed_list, encoding='utf-8') as f:
                failed = f.read().split('\n')[:-1]
        except FileNotFoundError:
            failed = []
        if failed:
            print(tr('！ {len_failed} 份地图结果没传上测试站（再跑一次 seed 补上）：',
                     '! {len_failed} map results not uploaded (run the seed again '
                     'for them):').format(len_failed=len(failed)), ', '.join(failed), flush=True)
    finally:
        os.environ.clear()
        os.environ.update(saved)
        try:   # never in place of the install's own error
            shutil.rmtree(scratch)
        except OSError as e:
            print(tr('！ 没能删除临时副本 {scratch}（{e}），下次 seed 开头会再删',
                     '! Could not remove {scratch} ({e}); the next seed removes '
                     'it first').format(scratch=scratch, e=e), flush=True)
    return 1 if failed else 0


def asset_groups(planned: str) -> list[Asset]:
    """Every generated asset group of an install whose ini is `planned` (build_assets), in order."""
    import make_dreadnought
    import make_emp
    import make_tracked_combat
    import make_xmorph
    import xm_units
    # its hangar modules: the ini's (DreadnoughtHangarLeftFore .. RightAft), built into its model and collision
    hangars = make_dreadnought.dm.hangars_wanted(planned)
    # Every generated asset group (build_assets), each by its generator (tools/make_<group>.py; an X-Morph unit's,
    # make_xmorph's builder: buildcache.tool): the vehicles and emplacements on the V603 (make_tracked_combat.LABELS) and
    # the X-Morph aircraft (the helicopters: the stock V506 in their own models, pylib/xm_heli.py; the jets: the plugin's
    # aircraft in their own models, pylib/xm_jet.py), the X-Morph cars on the V512 (make_xmorph.CARS: pylib/car_model.py)
    # and its walkers and infantry (make_xmorph's own: pylib/xm_walker.py, xm_infantry.py).
    # The Dreadnought's three emplacements are one group (tools/make_emp.py: one archive for the three).
    return [
        ('optics', tr('载具实体瞄具模型', 'Vehicle sight models'), (), None),
        ('jets', tr('战机、直升机、无人机', 'Jets, helicopters, drones'), (), None),
        ('sub', tr('潜水母舰', 'Submarine carrier'), (), None),
        ('katyusha', tr('喀秋莎火箭炮车', 'Katyusha rocket truck'), (), None),
        ('artillery', tr('自行榴弹炮', 'Self-propelled howitzer'), (), None),
        ('chute', tr('降落伞', 'Parachute'), (), None),
        ('drill', tr('钻头战车', 'Drill tank'), (), None),
        ('emc', tr('EMC 蓄力光束', 'EMC charged beam'), (), None),
        ('ultimate', tr('终极支援「天罚」特效', 'Ultimate support "Judgement" effects'), (), None),
        ('barrage', tr('远程炮击弹药', 'Long-range barrage shells'), (), None),
        ('voxel_fracture', tr('体素楼断面材质', 'Voxel buildings\' cut faces'), (), None),
        *((kind, label, (), None) for kind, label in make_tracked_combat.LABELS.items() if kind not in make_emp.KINDS),
        ('emp', tr('无畏舰副炮炮台（中型、短管、长管；三者共用一个模型包）',
                   'Dreadnought secondary-turret emplacements (mid, short, long; one model archive for the three)'), (), None),
        *((u.key, xm_units.label(u), (), None) for u in (*xm_units.ported('heli'), *xm_units.ported('jet'))),
        *((kind, label, (), None) for kind, label in make_xmorph.CARS.items()),
        *((kind, make_xmorph.LABELS[kind], (), None) for kind in make_xmorph.LABELS if kind in make_xmorph.OWN),
        ('sidecar', tr('边三轮摩托', 'Sidecar motorcycle'), (), None),
        ('sedan', tr('民用轿车', 'Civilian sedan'), (), None),
        ('aura_vehicles', tr('光环载具（指挥车、维修车、弹药车）', 'Aura trucks (command, repair, ammo)'), (), None),
        ('sazabi', tr('沙扎比（模型生成约 1.5 分钟）', 'Sazabi (about 1.5 minutes to generate)'), (), None),
        ('dreadnought', tr('无畏舰与舰载机（机库模块：{p0}；模型生成约 3 分钟）',
                           'Dreadnought and its aircraft (hangar modules: {p0}; about '
                           '3 minutes to generate)').format(p0=make_dreadnought.fitting_text(hangars)),
         (hangars,), {'hangars': make_dreadnought.dm.hangars_text(hangars)}),
        ('c130', tr('炮舰机与伞兵运输机（模型包的 C-130；模型与座舱生成约 4 分钟）',
                    'Gunship and paratrooper transport (the model pack\'s C-130; about 4 minutes for the model and cockpit)'), (), None),
        ('helicarrier', tr('空中航母与无人机母舰（模型包的 Helicarrier；模型与座舱生成约 1 分钟）',
                           'Air carrier and drone carriers (the model pack\'s Helicarrier; about 1 minute for the model and cockpit)'), (), None),
        ('real_jets', tr('支援战机（模型包的 A-10 / 歼-20 / 米格-31 / 歼-16；模型生成约 1 分钟）',
                         'Support jets (the model pack\'s A-10 / J-20 / MiG-31 / J-16; about 1 minute for the models)'), (), None),
        ('dolls', tr('人偶无人机的新人偶（模型包的奶龙与企鹅）', 'The doll drone\'s new dolls (the model pack\'s Nailong and penguins)'), (), None),
        ('proteus', tr('普罗透斯护盾（原版空袭兵电磁碉堡墙；同时撤销旧版生成的模型）',
                       'Proteus shield (the stock Air Raider\'s EM bunker wall; also undoes the model older versions made)'), (), None),
        ('bigmap', tr('大地图（3 x 3 无缝平原，只读 Chunk02.cpk）', 'Big map (a seamless 3 x 3 plain; reading Chunk02.cpk only)'), (), None),
        # the new classes, the Air Raider support soldier and the Vehicler's vehicles: built here with the others (only
        # Root.cpk and the vehicles' model folders read), written after the call weapons (their rows name them)
        ('zwclass', tr('新兵种（载具手、刻印剑士）的战斗与菜单 SGO、配色', "The new classes' (Vehicler, Rune Blade) battle and menu SGOs, colour sets"), (), None),
        ('airraider', tr('空降兵支援兵本体', "The Air Raider support soldier's bodies"), (), None),
        ('zwvehicle', tr('载具手的载具（HSTV-L、M247、MBT-70）', "The Vehicler's vehicles (HSTV-L, M247, MBT-70)"), (), None),
    ]


def find_edf41(game: str) -> str | None:
    """Where EDF4.1 is read from, looked up once per install (its maps, sounds and the EDF4.1 story pack need it): the
    player's EDF4.1, a supplied asset pack, or a previously downloaded pack. Never downloads during Check."""
    local = edf41src.find(near=game)
    if not getattr(sys, 'frozen', False):
        return local
    import installer_edf41
    return installer_edf41.supplied(local) or installer_edf41.cached()


def build_packs(game: str, campaign: bool, root41: str | None = None,
                skip41: Mapping[str, str] | None = None, underlaid: Any = None, *, repair_fleet=False) -> tuple | None:
    """The mission packs to write (make_edf5_campaign.build; `underlaid`: its), or None: the test range's always, the
    EDF5 campaign's when wanted. A refusal of the campaign alone (a mission's resource missing, ...) still registers the range when no
    campaign is installed to keep; the opt-out (`campaign` False) is the packs rebuilt without it."""
    import make_edf5_campaign
    if campaign:
        print(tr('生成任务包：测试场，以及可选实验 EDF5 战役（本篇、DLC1、DLC2 三个独立任务包；原始 BVM 脚本尚未逐关验证；资源装不全的任务不会安装，并说明原因）……',
                 'Generating the mission packs: the test range, and the experimental EDF5 campaign (the main game, DLC1 and '
                 'DLC2 as three packs; the original BVM scripts are not verified mission by mission; a mission whose '
                 'resources are incomplete is left out, saying why)...'))
    else:
        print(tr('生成测试场任务包（EDF5 战役已停用）……', 'Generating the test range\'s mission pack (the EDF5 campaign is turned off)...'))
    # Only publishers carrying the checked payload can recover a missing file.
    repair = {'repair_fleet': True} if repair_fleet else {}
    try:
        return make_edf5_campaign.build(game, campaign=campaign, root41=root41, skip41=skip41 or {},
                                        underlaid=underlaid, **repair)
    except make_edf5_campaign.Refused as e:
        print(tr('！ 不安装任务包：', '! Mission packs not installed:'), e)
    if not campaign or make_edf5_campaign.enabled(game):
        return None
    try:
        built = make_edf5_campaign.build(game, campaign=False, **repair)
    except make_edf5_campaign.Refused as e:
        print(tr('！ 测试场任务包也装不上：', '! The test range\'s pack cannot be installed either:'), e)
        return None
    print(tr('  只装测试场任务包，不装 EDF5 战役。', '  Installing only the test range\'s pack, without the EDF5 campaign.'))
    return built


class StageClock:
    """The install's time by stage: one line as each stage ends (`lap`), all of them at the end, longest first
    (`summary`). 2026-12-02: a reinstall of nothing new took 842 s and its log told where only a third of it went."""

    def __init__(self, total: int = 30) -> None:
        self.start = self.last = time.perf_counter()
        self.total = max(1, total)
        self.laps: list[tuple[str, float]] = []

    def lap(self, name: str) -> None:
        """One stage ended; `name` is its tr()'d name."""
        now = time.perf_counter()
        seconds, self.last = now - self.last, now
        self.laps.append((name, seconds))
        done = len(self.laps)
        # `[time n/m]` is a fixed marker: the installer window's progress bar reads it (installer_page/app.js parseStageProgress)
        print(f'  [time {done}/{self.total}] ' + tr('{name}：{seconds:.1f} 秒', '{name}: {seconds:.1f} s').format(
            name=name, seconds=seconds), flush=True)

    def summary(self) -> None:
        total = time.perf_counter() - self.start
        print(tr('\n各阶段耗时（共 {total:.0f} 秒）：',
                 '\nTime by stage ({total:.0f} s in all):').format(total=total))
        for name, seconds in sorted(self.laps, key=lambda lap: -lap[1]):
            print(tr('  {seconds:7.1f} 秒  {name}',
                     '  {seconds:7.1f} s  {name}').format(seconds=seconds, name=name))


def install(game: str, campaign_requested: bool = False) -> None:
    clock = StageClock()
    if why := modelpack.problem(bundle_app_dir()):   # the split share package's models: every install path (menu 1 and 6)
        raise SystemExit(why)
    import derivedcache
    import ledger
    import mapcache
    # The few builds an unchanged reinstall made again (the test range's ground SGOs: pylib/derivedcache.py
    # INSTALL_NAMESPACES) kept beside the map memo; the worker processes inherit it. The tests' own store wins.
    os.environ.setdefault(derivedcache.INSTALL_ENV, str(mapcache.folder() / 'derived'))
    ledger.clear_refused()   # the files of unknown origin the writers below leave: reported at the end (finish_ledger)
    import buildcache
    import call_weapons
    import gen
    import make_artillery
    import make_bigmap
    import make_drill
    import make_edf5_campaign
    import make_emc
    import make_ultimate
    import make_voxel_fracture
    import make_voxel_stock
    import make_barrage
    import make_tracked_combat
    import make_emp
    import xm_units
    import make_xmorph
    import make_chute
    import make_jets
    import edf41_objects
    import edf41_outfits
    import make_zw_classes
    import make_zw_vehicles
    import make_air_raider_npc
    import fortress_aa
    import edf41_maps
    import make_xm_maps
    import map_import
    import make_mushroom_district
    import make_tide_reef
    import worldbuildings_pack
    import worldhires_pack
    import worldmap_pack
    import edf41_menu_bg
    import ui_skin
    import edf41_sounds
    import edf5_dlc
    import make_katyusha
    import make_sazabi
    import make_dreadnought
    import make_c130
    import make_helicarrier
    import make_real_jets
    import make_dolls
    import make_proteus
    import make_optics
    import make_stock_holds
    import make_stock_stores
    import make_sidecar
    import make_sedan
    import make_aura_vehicles
    import make_sub
    import rootcpk
    rootcpk.use(game)
    check_loader(game)
    plugins = plugin_files()
    wt_sounds = wt_sound_files()
    import install_landship
    include_fleet = install_landship.supplied()
    if include_fleet:
        install_landship.preflight(game)
    planned = player_ini_text(game, plugins[PLUGIN][1])
    stock_stores = make_stock_stores.wanted(planned)
    material_compat = material_compat_wanted(planned)
    if call_weapons.recover(game):
        print(tr('上次运行没有完成：已把武器表相关文件恢复到那次运行之前。',
                 'The last run did not finish: the weapon table\'s files are back as they were before it.'))
    clock.lap(tr('准备', 'Preparing'))
    print(tr('检查武器表并生成呼叫武器（只读 Root.cpk 与现有武器表）……',
             'Checking the weapon table and generating the call weapons (reading Root.cpk and the current table only)...'))
    weapons = stack_weapons(game)
    if weapons is None:
        print(tr('已取消，没有写入任何文件。', 'Cancelled; nothing was written.'))
        return
    clock.lap(tr('检查武器表、生成呼叫武器', 'Weapon table, call weapons'))
    print(tr('生成 EDF6AutoTurret 的车辆数据（只读 Root.cpk）……', 'Generating EDF6AutoTurret\'s vehicle data (reading Root.cpk only)...'))
    turret = build_autoturret(game)
    if turret is None:
        print(tr('已取消，没有写入任何文件。', 'Cancelled; nothing was written.'))
        return
    clock.lap(tr('生成 AutoTurret 车辆数据', 'AutoTurret vehicle data'))
    want_campaign = campaign_requested or make_edf5_campaign.wanted(game)
    if want_campaign and getattr(sys, 'frozen', False):
        # Resolve before planning missions or installing any partial campaign without 4.1.
        import installer_edf41
        try:
            root41 = installer_edf41.supplied(edf41src.find(near=game)) or installer_edf41.download(bundle_dir())
        except Exception as e:
            raise SystemExit(tr('EDF4.1 素材未就绪，无法安装战役。请重新安装以续传，或把完整 edf41 文件夹放在安装器旁。{e}',
                                'EDF4.1 assets unavailable. Run Install again to resume or '
                                'place a complete edf41 folder beside the installer. {e}').format(e=e)) from e
    else:
        root41 = find_edf41(game)
    clock.lap(tr('核验 EDF4.1 战役素材', 'Checking EDF4.1 campaign assets'))
    # Keep streamworld maps whose upstream writers, underlay, destruct, navigation and
    # streaming overlay are all provably unchanged; undo every other map so generators
    # see its exact native geometry, owners and inventories.
    import install_streamworld
    cache = buildcache.Cache(game)
    sw_keep = install_streamworld.prepare_incremental(
        game, planned=planned, cache=cache, root41=root41,
        material_compat=material_compat, include_fleet=include_fleet,
    )
    tracked_kinds = [*(k for k in make_tracked_combat.LABELS if k not in make_emp.KINDS),
                     *(u.key for u in (*xm_units.ported('heli'), *xm_units.ported('jet')))]
    xmorph_kinds = [kind for kind in make_xmorph.LABELS if kind in make_xmorph.OWN]
    assets = asset_groups(planned)
    built = build_assets(cache, assets, pre_shas=sw_keep.pre_shas)
    clock.lap(tr('资产组（模型、挂载、载具）', 'Asset groups (models, stores, vehicles)'))
    optics, jets, sub, katyusha, artillery, chute, drill, emc, ult, barrage, fracture = (
        built[g] for g in ('optics', 'jets', 'sub', 'katyusha', 'artillery', 'chute', 'drill', 'emc', 'ultimate', 'barrage', 'voxel_fracture'))
    tracked = {kind: built[kind] for kind in tracked_kinds}
    cars = {kind: built[kind] for kind in make_xmorph.CARS}
    xmorph = {kind: built[kind] for kind in xmorph_kinds}
    sidecar, sedan, sazabi, dreadnought, c130, helicarrier, real_jets, proteus, bigmap = (
        built[g] for g in ('sidecar', 'sedan', 'sazabi', 'dreadnought', 'c130', 'helicarrier', 'real_jets', 'proteus', 'bigmap'))
    aura = built['aura_vehicles']
    dolls = built['dolls']
    emp = built['emp']
    stock = None
    if stock_stores:
        print(tr('给原版载具的请求加上应有的挂载（坦克、导弹车、防空车、摩托、直升机；ini StockVehicleStores=1；读取 Root.cpk，不修改它）……',
                 'Giving the stock vehicles\' requests their stores (tanks, missile launcher, flak, bikes, helicopters; ini '
                 'StockVehicleStores=1; reads Root.cpk without changing it)...'))
        # EDF6AutoTurret's flak / Bohr requests are its own: built on from its bytes and written back through its manifest
        files, skipped, handed = make_stock_stores.build(game, overlay={rel: data for rel, data in turret[0].items()
                                                                       if rel.upper().startswith('WEAPON/')})
        turret = ({**turret[0], **handed}, turret[1])
        stock = files, skipped
    clock.lap(tr('原版载具挂载', 'Stock vehicle stores'))
    print(tr('突击兵的霰弹枪改成像突击步枪那样握持（原版霰弹枪与移植霰弹枪；只读 Root.cpk，不修改它）……',
             'Making the Ranger hold shotguns like assault rifles (stock and ported shotguns; reads Root.cpk without changing it)...'))
    holds = make_stock_holds.build(game)
    clock.lap(tr('霰弹枪握持', 'Shotgun holds'))
    # What EDF4.1's objects and maps will leave out, as far as it can be told now; settled after they are written.
    skip41 = make_edf5_campaign.unavailable41(game, root41)
    # a map the underlay reworks (after every writer of Mods/MAP) and Mods holds as the underlay's result of the bytes
    # its writer would write is in place: neither written again (edf5_dlc.install, make_xm_maps.install) nor its
    # sources read to plan it (make_map_underlay.underlaid_files: written, then put back, every install before)
    import make_map_underlay
    if make_map_underlay.wanted(planned):
        if sw_keep.base_shas:
            def underlaid(root_dir: str, led: Any, shas: dict[str, str]) -> set[str]:
                by_map: dict[str, dict[str, str]] = {}
                for rel in shas:
                    folder, _, file = rel.replace('\\', '/').partition('/')
                    if folder.upper() == 'MAP' and '/' not in file and '.' in file:
                        stem, ext = file.rsplit('.', 1)
                        by_map.setdefault(stem.upper(), {})[ext.upper()] = rel
                out: set[str] = set()
                rest: dict[str, str] = {}
                for name, mfiles in by_map.items():
                    known = sw_keep.base_shas.get(name)
                    if known is not None and all(known.get(ext) == shas[rel] for ext, rel in mfiles.items()):
                        out.update(mfiles.values())
                    else:
                        for rel in mfiles.values():
                            rest[rel] = shas[rel]
                if rest:
                    out |= make_map_underlay.underlaid_files(root_dir, led, rest)
                return out
        else:
            underlaid = make_map_underlay.underlaid_files
    else:
        underlaid = None
    district = build_asset(cache, make_mushroom_district, tr('巨菇城区', 'Mushroom District'), pre_shas=sw_keep.pre_shas)
    if district is not None:
        for path in make_mushroom_district.install(game, district):
            print(tr('写入', 'Writing'), path)
        cache.record(make_mushroom_district.OWNER, district)
    reef = build_asset(cache, make_tide_reef, tr('鸣潮礁', 'Thunder Reef'), pre_shas=sw_keep.pre_shas)
    if reef is not None:
        for path in make_tide_reef.install(game, reef):
            print(tr('写入', 'Writing'), path)
        cache.record(make_tide_reef.OWNER, reef)
    # before the mission packs: their list offers the places that are in Mods (make_edf5_campaign.place_rows)
    print(tr('安装真实地点的地形（模型包的 worldmap_hires；只复制，不计算）……',
             'Installing the real places\' terrain (the model pack\'s worldmap_hires; copied as it is)...'))
    written_wh, skipped_wh = worldhires_pack.install(game)
    for path in written_wh:
        print(tr('写入', 'Writing'), path)
    for name, why in skipped_wh:
        print(tr('  跳过', '  Skipped'), name, why)
    clock.lap(tr('真实地点的地形', 'Real places\' terrain'))
    print(tr('按地点生成真实地点的建筑和树林（模型包的 worldmap_buildings；首次约几分钟，未变的地点跳过）……',
             'Making the real places\' buildings and woods (the model pack\'s worldmap_buildings; some minutes the first time, unchanged '
             'places skipped)...'))
    written_wb, skipped_wb = worldbuildings_pack.install(game)
    for path in written_wb:
        print(tr('写入', 'Writing'), path)
    for name, why in skipped_wb:
        print(tr('  跳过', '  Skipped'), name, why)
    clock.lap(tr('真实地点的建筑和树林', 'Real places\' buildings and woods'))
    cities = build_asset(cache, make_voxel_stock, tr('原版城市的体素楼（首次约几分钟）', 'The stock cities\' buildings as voxels (some minutes the first time)'))
    if cities is not None:
        for path in make_voxel_stock.install(game, cities):
            print(tr('写入', 'Writing'), path)
        cache.record(make_voxel_stock.OWNER, cities)
    clock.lap(tr('原版城市的体素楼', 'Stock cities as voxels'))
    campaign = build_packs(game, want_campaign, root41, skip41, underlaid, repair_fleet=include_fleet)
    if include_fleet and campaign is None:
        raise make_edf5_campaign.Refused('Land Battleship Support and Steel Tide require a writable test range')
    clock.lap(tr('生成任务包', 'Mission packs'))
    room = build_room_layouts(game)
    clock.lap(tr('房间界面布局', 'Room layouts'))
    print(tr('\n全部生成完毕，开始写入。', '\nEverything generated; writing.'))
    if campaign is None and not make_edf5_campaign.wanted(game) and make_edf5_campaign.enabled(game):
        # An opt-out (finished by the packs rebuilt without the campaign) that cannot be: refused before writing.
        raise make_edf5_campaign.Refused(tr('无法完成 EDF5 战役停用：任务列表已被其他工具修改，已保留依赖文件。',
                                            'Cannot finish turning the EDF5 campaign off: its mission list was changed by '
                                            'another tool; the files it depends on are kept.'))
    for path in (make_optics.install_models(game, optics) if optics is not None else []):
        print(tr('写入', 'Writing'), path)
    for path in (make_jets.install(game, jets) if jets is not None else []) + \
            (make_sub.install(game, sub) if sub is not None else []) + \
            (make_katyusha.install(game, katyusha) if katyusha is not None else []) + \
            (make_artillery.install(game, artillery) if artillery is not None else []) + \
            (make_chute.install(game, chute) if chute is not None else []) + \
            (make_drill.install(game, drill) if drill is not None else []) + \
            (make_emc.install(game, emc) if emc is not None else []) + \
            (make_ultimate.install(game, ult) if ult is not None else []) + \
            (make_barrage.install(game, barrage) if barrage is not None else []) + \
            (make_voxel_fracture.install(game, fracture) if fracture is not None else []) + \
            [path for kind, files in tracked.items() if files is not None
             for path in make_tracked_combat.install(game, files, kind)] + \
            (make_emp.install(game, emp) if emp is not None else []) + \
            [path for kind, files in cars.items() if files is not None
             for path in make_xmorph.install(game, files, kind)] + \
            [path for kind, files in xmorph.items() if files is not None
             for path in buildcache.tool(kind).install(game, files)] + \
            (make_sidecar.install(game, sidecar) if sidecar is not None else []) + \
            (make_sedan.install(game, sedan) if sedan is not None else []) + \
            (make_aura_vehicles.install(game, aura) if aura is not None else []) + \
            (make_sazabi.install(game, sazabi) if sazabi is not None else []) + \
            (make_dreadnought.install(game, dreadnought) if dreadnought is not None else []) + \
            (make_c130.install(game, c130) if c130 is not None else []) + \
            (make_helicarrier.install(game, helicarrier) if helicarrier is not None else []) + \
            (make_real_jets.install(game, real_jets) if real_jets is not None else []) + \
            (make_dolls.install(game, dolls) if dolls is not None else []) + \
            (make_proteus.install(game, proteus) if proteus is not None else []):
        print(tr('写入', 'Writing'), path)
    if stock is not None:   # after make_jets: the stores' weapon files are its
        files, skipped = stock
        for path in make_stock_stores.install(game, files):
            print(tr('写入', 'Writing'), path)
        for rel in skipped:
            print(tr('跳过（别的 mod 已经放了自己的请求文件，保持原样）', 'Skipped (another mod placed its own request file, left as it is)'), rel)
    else:
        for path in make_stock_stores.remove(game)[0]:
            print(tr('删除（StockVehicleStores=0：原版载具的请求恢复原样）',
                     'Deleting (StockVehicleStores=0: the stock vehicles\' requests back as they were)'), path)
    for path in make_stock_holds.install(game, holds[0]):
        print(tr('写入', 'Writing'), path)
    for rel in holds[1]:
        print(tr('跳过（别的 mod 已经放了自己的武器文件，保持原样）', 'Skipped (another mod placed its own weapon file, left as it is)'), rel)
    clock.lap(tr('写入模型与挂载', 'Writing models and stores'))
    print(tr('写入呼叫武器（武器表只动本插件的行，其它行不动；全部写完或全部不写）……',
             'Writing the call weapons (only this plugin\'s rows of the weapon table change; all written or none)...'))
    call_weapons.install(game, weapons)
    clock.lap(tr('写入呼叫武器', 'Writing the call weapons'))
    # The new player classes' battle / menu SGOs and colour sets (plan-2026-11-28-new-classes: the SoldierInit the
    # plugin adds names them; their weapon rows came with the call weapons, their texts go on last: install_zw_texts)
    print(tr('写入新兵种（载具手、刻印剑士）的战斗与菜单 SGO、配色（模型暂用突击兵的占位）……',
             'Writing the new classes\' (Vehicler, Rune Blade) battle and menu SGOs and colour sets (the Ranger\'s models '
             'stand in for now)...'))
    zwclass, airraider, zwvehicle = (built[g] for g in buildcache.ZW_GROUPS)   # None: the installed files are current
    for path in make_zw_classes.install(game, zwclass) if zwclass is not None else ():
        print(tr('写入', 'Writing'), path)
    # The Air Raider support soldier's bodies (src/support_call.h airRaider): the stock player Air Raider made an AI
    # soldier the way the stock N601 templates are made from the player Ranger, with the Limpet Detector
    print(tr('写入空降兵支援兵本体（原版空降兵 + AI 模板键，武器为感应式粘弹枪）……',
             "Writing the Air Raider support soldier's bodies (the stock Air Raider with the AI template's keys, the Limpet "
             'Detector)...'))
    for path in make_air_raider_npc.install(game, airraider) if airraider is not None else ():
        print(tr('写入', 'Writing'), path)
    # The Vehicler's vehicles and their guns (pylib/zw_vehicles.py: the vehicle rows above name them, the plugin spawns
    # them by src/zw_vehicles.inc); stock hulls' models stand in for now
    print(tr('写入载具手的载具（HSTV-L、M247、MBT-70；模型暂用原版车体占位）……',
             "Writing the Vehicler's vehicles (HSTV-L, M247, MBT-70; stock hulls' models stand in for now)..."))
    for path in make_zw_vehicles.install(game, zwvehicle) if zwvehicle is not None else ():
        print(tr('写入', 'Writing'), path)
    clock.lap(tr('新兵种、空降兵支援兵、载具手载具', 'New classes, Air Raider NPC, Vehicler vehicles'))
    # After the weapons: a model both ship (EDF5's Blacker No.4.1, the 4.1 AI tank's look) is shared only once the
    # weapons' install has recorded it in the ledger; built before, a first upgrade from a version whose weapons
    # recorded it in their own manifest only would leave the 4.1 tank out (2026-10-12, real install).
    objects41, skipped41 = edf41_objects.build(game, material_compat=material_compat)
    count41 = len(edf41_objects.registry()["objects"])
    print(tr('写入 EDF4.1 的敌人与 NPC（EDF6 没有、4.1 任务要用的 {count41} 种，预先转换好，不需要装 '
             '4.1；用 4.1 原来的文件名）……',
             "Writing EDF4.1's enemies and NPCs (the {count41} kinds the "
             '4.1 missions use that EDF6 lacks; converted ahead of time,'
             ' EDF4.1 not needed; under their 4.1 file names)...').format(count41=count41))
    for obj, why in skipped41:
        print(tr('  跳过', '  Skipped'), obj, why)
    fortress_aa.install(game, objects41)
    edf41_objects.install(game, objects41)
    clock.lap(tr('EDF4.1 敌人与 NPC', 'EDF4.1 enemies and NPCs'))
    outfits41, skipped_outfits = edf41_outfits.build(game, material_compat=material_compat)
    print(tr('写入 EDF4.1 外观（突击兵、空袭兵、飞翼潜行兵、剑兵各一套，作为新增外观；预先转换好，不需要装 4.1；不替换任何原版文件，'
             '在战前外观菜单里选「{item}」才使用；EDF4.1 任务包里外观为「配合任务」或外观更改未解锁时默认使用）……',
             'Writing the EDF4.1 outfits (one each for the Ranger, Air '
             'Raider, Wing Diver and Fencer, as extra outfits; converted '
             'ahead of time, EDF4.1 not needed; no stock file replaced: '
             'used when "{item}" is picked in the pre-mission outfit menu, and by '
             'default in the EDF4.1 packs when the outfit is "match the '
             'mission" or outfit changes are not unlocked)...').format(item=edf41_outfits.ITEM_ZH))
    for cls, why in skipped_outfits:
        print(tr('  跳过', '  Skipped'), cls, why)
    for path in edf41_outfits.install(game, outfits41):
        print(tr('写入', 'Writing'), path)
    clock.lap(tr('EDF4.1 外观', 'EDF4.1 outfits'))
    # EDF5 Mission Pack 1's two maps and DLC fortress (pre-generated, the members EDF6 ships read from it): what the
    # campaign plan offered DM015 / DM018 / DM019 / DM020 on (make_edf5_campaign.plan asks edf5_dlc.offered)
    files5, skipped5 = edf5_dlc.build(game, underlaid)
    print(tr('写入 EDF5 任务包１缺的两张地图和要塞（预先生成，不需要装 EDF5；EDF6 已有的部分从 EDF6 读取）……',
             'Writing the two maps and the fortress EDF5 Mission Pack 1 lacks (generated ahead of time, EDF5 not needed; '
             'what EDF6 has is read from EDF6)...'))
    for group, why in skipped5:
        print(tr('  跳过', '  Skipped'), group, why)
    for path in edf5_dlc.install(game, files5, underlaid):   # `underlaid`: as decided before build_packs
        print(tr('写入', 'Writing'), path)
    clock.lap(tr('EDF5 任务包１地图与要塞', 'EDF5 Mission Pack 1 maps'))
    print((tr('转换 EDF4.1 的任务地图（4.1 本篇任务包要用；从{p0}转换，16 张地图按空闲内存分几个进程同时转换，'
              '共约 0.5–2 分钟，已转换且未变的跳过）……',
              "Converting EDF4.1's mission maps (the 4.1 story pack needs "
              'them; from {p0}; the 16 maps in a few processes at once '
              'by free memory, about 0.5-2 minutes; converted and unchanged '
              'ones skipped)...').format(p0=edf41src.describe(root41)))
          if root41 else tr('{p0}：跳过 4.1 地图（4.1 本篇任务包需要它）。',
                            '{p0}: skipping the 4.1 maps (the 4.1 story pack needs them).').format(p0=edf41src.describe(root41)))
    # The final pass bakes both agent sizes once, from the post-underlay geometry.
    written41, skipped_maps = edf41_maps.install(game, root41, material_compat=material_compat, defer_navigation=True)
    for name, why in skipped_maps:
        print(tr('  跳过', '  Skipped'), name, why)
    clock.lap(tr('EDF4.1 任务地图', 'EDF4.1 maps'))
    print(tr('安装 X-Morph: Defense 的 5 张地图（模型包的 xm_maps，借用 EDF6 地图的天气与寻路网格）……',
             'Installing the 5 X-Morph: Defense maps (the model pack\'s xm_maps, with EDF6 maps\' weather and path grids)...'))
    written_xm, skipped_xm = make_xm_maps.install(game, underlaid=underlaid)
    for path in written_xm:
        print(tr('写入', 'Writing'), path)
    for name, why in skipped_xm:
        print(tr('  跳过', '  Skipped'), name, why)
    clock.lap(tr('X-Morph 地图', 'X-Morph maps'))
    print(tr('安装自制导入地图、天气和导航网格……',
             'Installing imported maps, weather and navigation meshes...'))
    written_im, skipped_im = map_import.install(game)
    for path in written_im:
        print(tr('写入', 'Writing'), path)
    for name, why in skipped_im:
        print(tr('  跳过', '  Skipped'), name, why)
    clock.lap(tr('自制导入地图', 'Imported maps'))
    print(tr('安装世界地图的卫星底图（模型包的 worldmap_tex，NASA Blue Marble 全球瓦片；只复制，不转换）……',
             'Installing the world map\'s satellite base map (the model pack\'s worldmap_tex, NASA Blue Marble tiles of the whole Earth; copied as it is)...'))
    written_wm, skipped_wm = worldmap_pack.install(game)
    for path in written_wm:
        print(tr('写入', 'Writing'), path)
    for name, why in skipped_wm:
        print(tr('  跳过', '  Skipped'), name, why)
    clock.lap(tr('世界地图底图', 'World map base map'))
    # The pack's rows may name only what is on disk now: objects and maps left out (a shared file's owner only known
    # after the weapons' install, a map whose conversion failed) take their missions out of the pack, rebuilt here.
    left_out41 = {**dict(skipped41), **dict(skipped_maps)}
    if campaign is not None and root41 and left_out41.keys() != skip41.keys():
        print(tr('  4.1 的地图或敌人没有装全，重新生成 4.1 本篇任务包（不含用到它们的任务）……',
                 '  Not every 4.1 map or enemy was installed: regenerating the 4.1 story pack without the missions that use them...'))
        campaign = build_packs(game, want_campaign, root41, left_out41, underlaid, repair_fleet=include_fleet)
        if include_fleet and campaign is None:
            raise make_edf5_campaign.Refused('Could not register the updated test range')
    clock.lap(tr('重建 4.1 任务包', 'Rebuilding the 4.1 pack'))
    print((tr('转换 EDF4.1 的武器音效、语音和字幕（4.1 的武器与任务无线电要用；从{p0}转换，语音约 1.6 GB，'
              '已转换且未变的跳过）……',
              "Converting EDF4.1's weapon sounds, voices and subtitles "
              '(the 4.1 weapons and mission radio need them; from {p0};'
              ' about 1.6 GB of voices; converted and unchanged ones skipped)...').format(p0=edf41src.describe(root41)))
          if root41 else tr('{p0}：跳过 4.1 的音效和语音。',
                            '{p0}: skipping the 4.1 sounds and voices.').format(p0=edf41src.describe(root41)))
    if getattr(sys, 'frozen', False):
        import installer_edf41
        written_sound, skipped_sound = edf41_sounds.install(game, root41, subtitles=installer_edf41.subtitles)
    else:
        written_sound, skipped_sound = edf41_sounds.install(game, root41)
    for path in written_sound:
        print(tr('写入', 'Writing'), path)
    for group, why in skipped_sound:
        print(tr('  跳过', '  Skipped'), group, why)
    clock.lap(tr('EDF4.1 音效与语音', 'EDF4.1 sounds and voices'))
    print((tr('转换 EDF4.1 的本部（出击界面）背景（只在 4.1 的三个任务包显示；从{p0}转换）……',
              "Converting EDF4.1's HQ (sortie screen) background (shown "
              'in the three 4.1 packs only; from {p0})...').format(p0=edf41src.describe(root41)))
          if root41 else tr('{p0}：跳过 4.1 的本部背景。',
                            '{p0}: skipping the 4.1 HQ background.').format(p0=edf41src.describe(root41)))
    written_bg, skipped_bg = edf41_menu_bg.install(game, root41)
    for path in written_bg:
        print(tr('写入', 'Writing'), path)
    for why in skipped_bg:
        print(tr('  跳过 4.1 本部背景', '  Skipped the 4.1 HQ background'), why)
    clock.lap(tr('EDF4.1 本部背景', 'EDF4.1 HQ background'))
    print(tr('原版界面贴图（插件的整备 / 选关界面用原版窗口、按钮、光标）……',
             'The stock UI textures (the plugin\'s armory / mission select screens use the stock windows, buttons, cursor)...'))
    written_skin, skipped_skin = ui_skin.install(game)
    for path in written_skin:
        print(tr('写入', 'Writing'), path)
    for why in skipped_skin:
        print(tr('  跳过原版界面贴图', '  Skipped the stock UI textures'), why)
    clock.lap(tr('原版界面贴图', 'Stock UI textures'))
    install_autoturret(game, *turret)
    # Mutable stock SGOs are read after every primary writer, outside the expensive model cache.
    # AutoTurret's SGOs were redirected before its own manifest write; never layer another hash over them.
    stock_optics = {rel: data for rel, data in make_optics.build_stock_redirects(game).items()
                    if rel.upper() not in {p.upper() for p in turret[0]}}
    for path in make_optics.install_stock_redirects(game, stock_optics):
        print(tr('写入', 'Writing'), path)
    for name, section in PLUGINS:
        install_plugin(game, *plugins[name], name, section)
    install_wt_sounds(game, wt_sounds)
    # After the plugin's ini (the presets are the player's) and after every writer of V505_TANK_MISSION (AutoTurret's
    # recoil, the optics' model redirect above): the AP tank is that file with another gun.
    write_loadout_files(game)
    write_menu_preview(game)
    generator = install_generator(game, fresh_source_generator() or generator_source())
    if generator:
        print(tr('写入', 'Writing'), generator, tr('（游戏内战前配置菜单保存后在后台用它生成新文件）',
                                                 '(the in-game loadout menu runs it in the background to make new files)'))
    if os.path.isfile(os.path.join(game, 'Mods', 'Plugins', GENERATOR)):   # the launcher runs the generator
        write_launcher(game)
    if room is not None:   # the in-game menu's screen: HUiRoom's and HUiHQMain's layouts (never LYT_MAINFRAME: EDF6Coop's)
        write_room_layouts(game, room)
    if campaign is not None:   # after the plugin's ini: it sets EDF5CampaignContent and TestRangeContent there
        for path in make_edf5_campaign.install(game, campaign):
            print(tr('写入', 'Writing'), path)
        print(make_edf5_campaign.summary(campaign))
        for group, path, why in campaign[2]['skipped']:
            print(tr('  跳过', '  Skipped'), group, path, why)
    if bigmap is not None:
        for path in make_bigmap.install(game, built=bigmap):
            print(tr('写入', 'Writing'), path)
    else:
        make_bigmap.set_big_world(game, make_bigmap.world_half(1))
    # Record the same groups build_assets processed, including downloaded groups. A second hand-written
    # list used to miss real_jets, rebuilding every support aircraft even when the files were up to date.
    # The big map has a (MAC, pieces) result, converted to its on-disk paths below.
    for group, files in built.items():
        if group != 'bigmap' and files is not None:
            cache.record(group, files)
    if bigmap is not None:
        mac, pieces = bigmap
        cache.record('bigmap', {f'MAP/{make_bigmap.MAP_FILE}': mac,
                                **{f'MAP/{name}': data for name, data in pieces.items()}})
    cache.save()  # assets succeeded: a later mission failure must not force expensive regeneration
    clock.lap(tr('写入 AutoTurret、插件、ini、任务包、大地图', 'Writing AutoTurret, plugins, ini, packs, big map'))
    print(tr('写入测试场关卡（「EDF6VehicleCrew 测试场」任务包：测试场一关只有靶子、没有敌人，之后是几关对战预制关；联机时大家要有同样的关卡和物体）……',
             'Writing the test range missions (the "EDF6VehicleCrew test range" pack: the range itself with targets and no '
             'enemies, then a few preset versus missions; everyone in an online room needs the same missions and objects)...'))
    if make_edf5_campaign.range_installed(game):
        for line in gen.install(game, gen.target_range(gen.Plan())):
            print('  ', line)
        if include_fleet:
            if install_streamworld.STEEL in sw_keep.maps:
                print(tr('陆地战舰支援和钢铁洪流：已是最新，跳过。',
                         'Land Battleship Support and Steel Tide: up to date, skipped.'), flush=True)
            else:
                print(tr('正在安装陆地战舰支援和钢铁洪流……',
                         'Installing Land Battleship Support and Steel Tide...'), flush=True)
                install_landship.install(game)
            clock.lap(tr('陆地战舰支援和钢铁洪流', 'Land Battleship Support and Steel Tide'))
    else:   # build_packs refused it (said why above): the mode table and the range as they were
        if include_fleet:
            raise make_edf5_campaign.Refused('Land Battleship Support and Steel Tide require the test range')
        print(tr('！ 测试场任务包这次没有注册（原因见上），测试场保持原样；补齐上面缺的资源后再运行安装器。',
                 '! The test range\'s pack was not registered this time (see why above) and the range stays as it was; '
                 'run the installer again once the missing resources above are there.'))
    clock.lap(tr('测试场关卡', 'Test range missions'))
    install_zw_texts(game)   # after every writer of the text tables above (the packs, the range's registration)
    # The underlay and the terrain destruction data (tools/make_map_underlay.py, tools/make_destruct_data.py): after
    # every writer of Mods/MAP above (EDF5 / 4.1 / X-Morph maps, the big map, its cache record), one pool, before the
    # texture pool.
    clock.lap(tr('新兵种文本', 'New class texts'))
    sweep_ledger(game)   # before the underlay: an earlier product of ours left over is not taken for a map to keep
    print(tr('正在生成地图托底与地形破坏数据（首次或地图变动时耗时较长，请稍候）……',
             'Building map underlays and destruction data (may take a while on first run)...'), flush=True)
    make_map_underlay.run(game, make_map_underlay.wanted(planned), cache, destruct=True, skip=sw_keep.maps)
    clock.lap(tr('地图托底与地形破坏数据', 'Map underlay and destruction data'))
    # Geometry is final only after every writer, including underlay, has committed its MAC/MAD.
    import rebuild_navigation
    print(tr('正在根据最终地图碰撞数据重建全部地图的导航网格，首次安装可能耗时较长……',
             'Rebuilding navigation meshes for all maps from their final collision geometry. '
             'The first install may take a while...'), flush=True)
    rebuild_navigation.install(game, cache, skip=sw_keep.maps)
    clock.lap(tr('全地图导航网格', 'Navigation meshes for all maps'))
    # Parked blocks must never enter a mission's original navmesh or its
    # destruction data. Shared textures are kept out of the top-level pool.
    install_streamworld.run(game)
    clock.lap(tr('流式地图', 'Streamed maps'))
    # The map texture pool (pylib/maptexpool.py, MapTexturePool): last, over every map archive the writers above left.
    print(tr('正在生成地图贴图池（最后一步，请稍候）……',
             'Building map texture pool (final step, please wait)...'), flush=True)
    import maptexpool
    for line in maptexpool.install(game, maptexpool.wanted(planned)):
        print(line, flush=True)
    clock.lap(tr('地图贴图池', 'Map texture pool'))
    coop_synced = sync_edf6_coop(game)
    clock.lap(tr('同步 EDF6Coop', 'Sync EDF6Coop'))
    finish_ledger(game)
    clock.summary()
    print(tr('\n安装完成。启动游戏即可。', '\nInstall complete. Start the game.'))
    if coop_synced:
        print(tr('配套 EDF Coop 已同步为最新版，可直接联机（全军出击房间仅对兼容的 MOD 玩家开放）。',
                 'Matching EDF Coop is synced to the latest version and ready for online play.'))
    else:
        print(tr('联机请同时更新配套 EDF Coop：全军出击房间仅对兼容的 MOD 玩家开放。',
                 'For online play also update the matching EDF Coop: All Forces rooms are open only to players with compatible mods.'))
    print(tr('本次模型、挂载、实体瞄具和测试场资源已校验并安装；更新时请运行安装器，不要只替换 DLL。',
             'The models, stores, sights and test range were verified and installed; to update, run the installer, do not '
             'replace only the DLLs.'))


def sweep_ledger(game: str) -> None:
    """The earlier products of ours no entry holds any more deleted (pylib/ledger.py sweep), and said."""
    import ledger
    swept = ledger.Ledger(game).sweep()
    if swept:
        print(tr('清理了 {len_swept} 个本项目早先写下、已不再需要的文件：',
                 'Removed {len_swept} earlier files of ours nothing needs '
                 'any more:').format(len_swept=len(swept)))
        for path in swept:
            print('  ', path)


def finish_ledger(game: str) -> None:
    """After every writer: what is left over swept (sweep_ledger), and the files a writer left because no writer of
    ours ever wrote their bytes (ledger.refused) end the install with their list, never silently."""
    import ledger
    sweep_ledger(game)
    refused = ledger.refused()
    if refused:
        lines = '\n'.join(f'  Mods/{k} ({", ".join(writers)})' for k, writers in refused)
        raise SystemExit(tr('Mods 里有 {len_refused} 个来源不明的文件（本项目的工具从没写过这些字节），用到它们的内容没有安装；'
                            '移走它们（或卸载放进它们的 MOD）后重新运行安装：\n{lines}',
                            '{len_refused} files of unknown origin in Mods (bytes no '
                            'tool of ours ever wrote there); what needs them was not '
                            'installed. Move them away (or uninstall the mod that put '
                            'them there) and run the install again:\n{lines}').format(len_refused=len(refused), lines=lines))


def build_room_layouts(game: str) -> dict[str, bytes] | None:
    """The room's and the HQ's stock layouts with the 整备 button's marker and definition (tools/room_layout.py), from
    Root.cpk (only read). None (said why) when they cannot be made, whatever the reason (a malformed layout raises
    TypeError in the SGO reader, a compression the CPK reader does not do NotImplementedError...): the plugin then finds
    no marker and leaves both screens as they are, and the install goes on."""
    try:
        import room_layout
        return room_layout.build(game)
    except Exception as e:   # never stops the install: said, as write_menu_preview
        print(tr('！ 房间 / HQ 画面的「整备」按钮布局没有生成（这两个画面里没有整备按钮，其它不受影响）：',
                 '! The room / HQ screen layout for the Armory button was not generated (those screens will have no '
                 'Armory button; nothing else is affected): ') + f'{type(e).__name__}: {e}')
        return None


def write_room_layouts(game: str, room: dict[str, bytes]) -> bool:
    """build_room_layouts' files written (room_layout.install: ours replaced, another mod's left, the old dialog menu's
    retired files released). False (said why) when the write fails: those screens have no 整备 button, the install goes
    on (each layout is written atomically: a failure leaves the old file or none)."""
    try:
        import room_layout
        written, skipped, deleted, kept = room_layout.install(game, room)
    except Exception as e:   # never stops the install: said, as write_menu_preview
        print(tr('！ 房间 / HQ 画面的「整备」按钮布局没有写入（这两个画面里没有整备按钮，其它不受影响）：',
                 '! The room / HQ screen layout for the Armory button was not written (those screens will have no '
                 'Armory button; nothing else is affected): ') + f'{type(e).__name__}: {e}')
        return False
    for path in written:
        print(tr('写入', 'Writing'), path, tr('（房间 / HQ 画面的整备按钮）', '(the room / HQ screen\'s Armory button)'))
    for path in skipped:
        print(tr('跳过（别的 mod 的布局，保持原样；这个画面里没有整备按钮）',
                 'Skipped (another mod\'s layout, left as it is; this screen will have no Armory button)'), path)
    for path in deleted:
        print(tr('删除（旧版战前配置菜单的文件，已不再使用）', 'Removing (the old loadout menu\'s file, no longer used)'), path)
    for path in kept:
        print(tr('保留（旧版战前配置菜单的文件，已被别人改过）',
                 'Kept (the old loadout menu\'s file, changed by someone else since)'), path)
    return True


def uninstall_stock_stores(game: str) -> None:
    """The stock vehicles' stores taken back (make_stock_stores) while EDF6AutoTurret's data stays: its flak requests,
    which bring this tool's vehicle with the stores, rewritten first as it builds them alone (through its manifest), so
    no request is left bringing a vehicle that is gone."""
    import make_stock_stores
    import build as at_build
    if os.path.isfile(os.path.join(game, 'Mods', at_build.MANIFEST)):
        try:
            install_autoturret(game, at_build.build_files(), False)
        except SystemExit as e:   # a file of its changed by someone else since: it refuses, and the vehicle stays
            print(tr('！ 没能重写 EDF6AutoTurret 的防空车请求：', '! Could not rewrite EDF6AutoTurret\'s flak requests:'), e)
    deleted, kept = make_stock_stores.remove(game)
    for path in deleted:
        print(tr('删除（原版载具的挂载要插件才能用，随插件一起删）',
                 'Deleting (the stock vehicles\' stores need the plugin, they go with it)'), path)
    for path in kept:
        print(tr('保留（之后被别的工具改过，或别的工具的请求还在用它）',
                 'Kept (changed by another tool since, or another tool\'s request still uses it)'), path)


def remove_empty(mods: str, folders: set[str]) -> None:
    """The `folders` (under `mods`, '/' between) our files were in, and those above them, where nothing is left. One that cannot be
    taken away (another program has it open) stays, said: our files are gone either way."""
    for folder in sorted({'/'.join(f.split('/')[:n]) for f in folders if f for n in range(1, f.count('/') + 2)}, reverse=True):
        path = os.path.join(mods, *folder.split('/'))
        try:
            if os.path.isdir(path) and not os.listdir(path):
                os.rmdir(path)
        except OSError as e:
            print(tr('空文件夹没删掉（可能有别的程序正开着它），不影响卸载，可以手动删',
                     'An empty folder could not be removed (another program may have it open); the uninstall is unaffected, delete it by hand if you like'),
                  path, f'[{e.strerror or e}]')


def uninstall(game: str) -> None:
    import gen
    import make_artillery
    import make_bigmap
    import make_drill
    import make_emc
    import make_ultimate
    import make_voxel_fracture
    import make_voxel_stock
    import make_barrage
    import make_tracked_combat
    import make_emp
    import xm_units
    import make_xmorph
    import make_chute
    import make_jets
    import edf41_objects
    import edf41_outfits
    import make_zw_classes
    import make_zw_vehicles
    import make_air_raider_npc
    import fortress_aa
    import edf41_maps
    import make_xm_maps
    import map_import
    import make_mushroom_district
    import make_tide_reef
    import make_destruct_data
    import worldbuildings_pack
    import worldhires_pack
    import worldmap_pack
    import edf41_menu_bg
    import ui_skin
    import edf41_sounds
    import edf5_dlc
    import make_katyusha
    import make_sazabi
    import make_dreadnought
    import make_c130
    import make_helicarrier
    import make_real_jets
    import make_dolls
    import make_proteus
    import make_optics
    import make_stock_holds
    import make_stock_stores
    import make_sidecar
    import make_sedan
    import make_aura_vehicles
    import make_sub
    import buildcache
    import rootcpk
    rootcpk.use(game)
    print(tr('卸载会删掉插件（EDF6VehicleCrew、EDF6AutoTurret）。呼叫武器可以一起删：武器表里它们的行会变成「已卸载」的占位行，',
             'Uninstalling deletes the plugins (EDF6VehicleCrew, EDF6AutoTurret). The call weapons can go too: their rows in '
             'the weapon table become "uninstalled" placeholders'))
    print(tr('效果和原版 KM6 轰炸机呼叫（玩家喷气机请求则是原版 N9 Eros）相同，行号保住，存档装备着也不会崩溃。',
             'that work like the stock KM6 bomber call (the player jet requests like the stock N9 Eros), keeping the row '
             'numbers, so a save with one equipped does not crash.'))
    choice = ask(tr('输入 1 = 插件和呼叫武器、生成的模型、AutoTurret 的车辆数据一起删；'
                    '输入 2 = 只删插件（武器、生成的模型和车辆数据留着，照原版 KM6 呼叫、炮照原版开火；'
                    '原版载具的额外挂载要插件才能用，照样删掉）；其它 = 取消：',
                    'Enter 1 = delete the plugins with the call weapons, the generated models and AutoTurret\'s vehicle data; '
                    '2 = delete only the plugins (the weapons, generated models and vehicle data stay, calling like the stock '
                    'KM6 and the guns firing as stock; the stock vehicles\' extra stores need the plugin and go anyway); '
                    'anything else = cancel: '))
    if choice not in ('1', '2'):
        print(tr('已取消。', 'Cancelled.'))
        return
    import make_edf5_campaign
    if make_edf5_campaign.removal_blocked(game):
        print(tr('已取消卸载：EDF5 战役的模式表（CONFIG.SGO）或旧版任务列表被其他工具改过，不能安全撤回；保留任务文件和插件以免读档崩溃。',
                 'Uninstall cancelled: the EDF5 campaign\'s mode table (CONFIG.SGO) or an older mission list was changed by '
                 'another tool and cannot be safely undone; the mission files and plugins are kept so saves still load.'))
        return
    if choice == '2':
        import call_weapons
        rows = len(call_weapons.row_ids(call_weapons.base(game, call_weapons.TABLE)))
        if rows > call_weapons.NATIVE_WEAPONS:
            print(tr('已取消：武器表有 {rows} 行，超过游戏自身能记录的 {p0} 把武器，只有插件在时才安全；只删插件会让游戏写坏内存。'
                     '请选 1（删掉超出的行）。',
                     'Cancelled: the weapon table has {rows} rows, more than the '
                     '{p0} weapons the game itself keeps, safe only with the plugin;'
                     ' deleting only the plugins would make the game corrupt its '
                     'memory. Choose 1 (deletes the extra rows).').format(rows=rows, p0=call_weapons.NATIVE_WEAPONS))
            return
    if choice == '1' and not retire_weapons(game):
        print(tr('已取消，没有删除任何文件。', 'Cancelled; nothing was deleted.'))
        return
    import ledger
    folders = {k.rpartition('/')[0] for k in ledger.Ledger(game).files}
    # Undo the streaming extension before its source maps and navigation.
    import install_streamworld
    install_streamworld.remove(game)
    import rebuild_navigation
    rebuild_navigation.uninstall(game)
    if choice == '1':   # the call weapons point at the generated SGOs: those go only with the rows
        # First detach stock paths, preserving other writers' fields; consumers keep shared optic models.
        make_optics.remove(game)
        remove_autoturret(game)
        import menu_preview
        import support_loadout
        for remove in (support_loadout.remove, menu_preview.remove, make_stock_stores.remove, make_stock_holds.remove, make_proteus.remove, make_sazabi.remove, make_dreadnought.remove, make_c130.remove, make_helicarrier.remove, make_real_jets.remove, make_dolls.remove, make_sedan.remove, make_aura_vehicles.remove, make_sidecar.remove, make_emp.remove, *(functools.partial(make_tracked_combat.remove, kind=kind) for kind in make_tracked_combat.KINDS), *(functools.partial(make_tracked_combat.remove, kind=u.key) for u in (*xm_units.ported('heli'), *xm_units.ported('jet'))), *(functools.partial(make_xmorph.remove, kind=kind) for kind in make_xmorph.CARS), *(buildcache.tool(kind).remove for kind in make_xmorph.OWN), make_emc.remove, make_ultimate.remove, make_barrage.remove, make_voxel_fracture.remove, make_voxel_stock.remove, make_drill.remove, make_chute.remove, make_artillery.remove, make_katyusha.remove, edf41_objects.remove, edf41_outfits.remove, make_zw_classes.remove, make_zw_vehicles.remove, make_air_raider_npc.remove, fortress_aa.remove, edf41_maps.remove, make_xm_maps.remove, make_mushroom_district.remove, make_tide_reef.remove, map_import.remove, make_destruct_data.remove, worldmap_pack.remove, worldbuildings_pack.remove, worldhires_pack.remove, edf41_sounds.remove, edf41_menu_bg.remove, ui_skin.remove, edf5_dlc.remove,
                       make_sub.remove, make_jets.remove):
            deleted, kept = remove(game)
            for path in deleted:
                print(tr('删除', 'Deleting'), path)
            for path in kept:
                print(tr('保留（之后被别的工具改过）', 'Kept (changed by another tool since)'), path)
    if choice == '2':   # the stock vehicles' stores need the plugin to fire: they go with it (with 1 they went above)
        uninstall_stock_stores(game)
        # the new classes are the plugin's: their names off the text tables (with 1 make_zw_classes.remove did it),
        # before the packs' tables beneath them are put back
        remove_zw_texts(game)
    if gen.uninstall(game, unregister=False):   # its pack goes with the others just below
        print(tr('删除测试场关卡', 'Deleting the test range missions'))
    if choice == '1':   # after the range: its shield stays, with its journal, while the range holds it
        deleted, kept = make_proteus.remove(game)
        for path in deleted:
            print(tr('删除', 'Deleting'), path)
        for path in kept:
            print(tr('保留（之后被别的工具改过）', 'Kept (changed by another tool since)'), path)
    # with 2 too: without the plugin the packs would stay listed as content the player does not own
    import make_edf5_campaign
    if make_edf5_campaign.installed(game):
        print(tr('任务包（测试场、EDF5 战役）：模式表、文本表还原成安装前的样子，删除各任务包的任务列表'
                 '（存档 DEFP_TR00.MST、DEFP_E5*.MST 留着，重新安装后照旧显示）。',
                 'Mission packs (test range, EDF5 campaign): the mode and text tables back as they were before the install, '
                 'each pack\'s mission list deleted (the saves DEFP_TR00.MST, DEFP_E5*.MST stay and show again after a reinstall).'))
        done, kept = make_edf5_campaign.remove(game)
        for path in done:
            print(tr('还原', 'Restoring'), path)
        for path in kept:
            print(tr('保留（之后被别的工具改过）', 'Kept (changed by another tool since)'), path)
    import make_map_underlay   # its stock map copies (the other maps' bodies go with their writers' files)
    for path in make_map_underlay.remove(game)[0]:
        print(tr('删除', 'Deleting'), path)
    for path in make_bigmap.remove(game)[0]:
        print(tr('删除', 'Deleting'), path)
    import maptexpool   # with 1 and 2: the pooled archives need the plugin's lookup; back to their originals
    for path in maptexpool.remove(game):
        print(tr('还原/删除', 'Restoring / deleting'), path)
    import install_landship
    deleted, kept = install_landship.remove(game)
    for path in deleted:
        print(tr('删除', 'Deleting'), path)
    for path in kept:
        print(tr('保留（之后被别的工具改过）', 'Kept (changed by another tool since)'), path)
    if choice == '1':
        for path in make_optics.remove(game)[0]:
            print(tr('还原/删除瞄具资源', 'Restoring / deleting sight files'), path)
    cache = os.path.join(game, 'Mods', buildcache.MANIFEST)
    if choice == '1' and os.path.isfile(cache):   # what it describes is gone; with 2 the models stay and it holds
        os.remove(cache)
        print(tr('删除', 'Deleting'), cache)
    remove_generator(game, lock=False)   # the lock: held by this flow, removed after it (write_game)
    remove_launcher(game)   # it runs the generator just removed
    import room_layout   # with 1 and 2: the 整备 button's layouts are the plugin's alone
    deleted, kept = room_layout.remove(game)
    for path in deleted:
        print(tr('删除', 'Deleting'), path)
    for path in kept:
        print(tr('保留（之后被别的工具改过）', 'Kept (changed by another tool since)'), path)
    remove_plugin(game)
    remove_wt_sounds(game)
    remove_empty(os.path.join(game, 'Mods'), folders)
    print(tr('\n卸载完成。', '\nUninstall complete.'))


def _text(path: str) -> str | None:
    raw = modfiles.read(path)
    if raw is None:
        return None
    return (raw[3:] if raw.startswith(b'\xef\xbb\xbf') else raw).decode('utf-8', errors='replace')


def check_range(game: str) -> bool:
    """The range's mission (outside the asset ledger) and its pack in the mode table: one without the other cannot be
    played. A range still over a story mission it used to replace (gen.LEGACY_SLOTS) blocks the story there."""
    import gen
    import make_edf5_campaign
    missing = [name if mission == gen.RANGE_MISSION else f'{mission}/{name}'
               for mission in (gen.RANGE_MISSION, *gen.PVP_MISSIONS)
               for name in ('MISSION.AC', 'MISSION.RMPA', 'MISSION.JSON', gen.MARKER)
               if not modfiles.read(os.path.join(gen.mission_dir(game, mission), name))]
    if not make_edf5_campaign.range_installed(game):
        missing.append(tr('任务包（模式表里没有测试场）', 'the mission pack (no test range in the mode table)'))
    import install_landship
    if install_landship.supplied() and not install_landship.check(game):
        missing.append(tr('陆地战舰支援和钢铁洪流', 'Land Battleship Support and Steel Tide'))
    legacy = [m for m in gen.LEGACY_SLOTS if gen.ours(game, m)]
    print(tr('\n测试场关卡：', '\nTest range missions: ')
          + (tr('缺失或为空：{join_missing}',
                'missing or empty: {join_missing}').format(join_missing=', '.join(missing)) if missing
             else tr('文件齐全，任务包已注册', 'all files there, the pack registered'))
          + (tr('；旧版测试场还占着剧情关 {join_legacy}（重新安装会还原）',
                '; an old test range still occupies the story missions {join_legacy} '
                '(a reinstall restores them)').format(join_legacy=', '.join(legacy))
             if legacy else ''))
    return not missing and not legacy


def check(game: str) -> bool:
    """Menu 5: what is installed against this pack, reading only (the game may be running): each plugin's DLL
    (this pack's or another build) and ini (settings this version adds still missing), EDF6AutoTurret's vehicle data
    (autoturret/tools/build.py check), the call weapons (call_weapons.check) and the generated files (the ledger:
    present and as written). True when everything is this pack's, complete."""
    import build as at_build
    import call_weapons
    import ledger
    import rootcpk
    rootcpk.use(game)
    ok = True
    shipped = plugin_files()
    stale_wt = [n for n, data in wt_sound_files().items()
                if modfiles.read(os.path.join(game, 'Mods', 'Plugins', WT_DIR, n)) != data]
    ok &= not stale_wt
    print(f'{WT_DIR}: ' + (tr('{len_stale_wt} 个文件缺失或与本安装包不同（选 1 更新）',
                              '{len_stale_wt} files missing or different from this package '
                              '(1 updates them)').format(len_stale_wt=len(stale_wt))
                           if stale_wt else tr('与本安装包相同', 'the same as this package')))
    for name, section in PLUGINS:
        have = modfiles.read(os.path.join(game, 'Mods', 'Plugins', name + '.dll'))
        same = have == shipped[name][0]
        ok &= same
        print(f'{name}.dll: ' + (tr('与本安装包相同', 'the same as this package\'s') if same else tr('缺失', 'missing')
                                 if have is None else
                                 tr('与本安装包不同（旧版本或别的构建：退出游戏后运行安装器选 1 更新）',
                                    'differs from this package\'s (an older version or another build: close the game and '
                                    'run the installer, 1, to update)')))
        text = _text(os.path.join(game, 'Mods', 'Plugins', name + '.ini'))
        lacking = merge_ini(text, shipped[name][1].decode('utf-8'), section)[1] if text is not None else []
        ok &= text is not None and not lacking
        print(f'{name}.ini: ' + (tr('缺失', 'missing') if text is None else
                                 tr('缺少新版本的设置 {join_lacking}（选 1 会补上）',
                                    "lacks this version's settings {join_lacking} (1 adds them)").format(join_lacking=', '.join(lacking))
                                 if lacking else tr('完整', 'complete')))
    print(tr('\nEDF6AutoTurret 车辆数据（Mods/.edf6at_data.json）：', '\nEDF6AutoTurret vehicle data (Mods/.edf6at_data.json):'))
    ok &= at_build.check(os.path.join(game, 'Mods'))
    print(tr('\n呼叫武器：', '\nCall weapons:'))
    ok &= call_weapons.check(game)
    led = ledger.Ledger(game)
    gone = [k for k in sorted(led.files) if not os.path.isfile(led.disk(k))]
    changed = [k for k in sorted(led.files) if led.changed(k)]
    ok &= bool(led.files) and not gone and not changed
    print(tr('\n生成的文件（Mods/{ledger_MANIFEST}）：{len_led_files} 个，缺失 {len_gone}，'
             '被改过 {len_changed}',
             '\nGenerated files (Mods/{ledger_MANIFEST}): {len_led_files},'
             ' {len_gone} missing, {len_changed} changed').format(ledger_MANIFEST=ledger.MANIFEST, len_led_files=len(led.files), len_gone=len(gone), len_changed=len(changed)))
    for k in gone:
        print(tr('  缺失', '  Missing'), k)
    for k in changed:
        print(tr('  被改过', '  Changed'), k)
    import rebuild_navigation
    nav_faults = rebuild_navigation.check(game)
    ok &= not nav_faults
    print(tr('全地图导航网格检查发现 {len_nav_faults} 个问题。',
             'Navigation mesh check found {len_nav_faults} problems.').format(len_nav_faults=len(nav_faults)))
    for fault in nav_faults:
        print('  ', fault)
    ok &= check_range(game)
    import edf5_dlc   # what of EDF5 Mission Pack 1's content is in (its files are in the ledger count above)
    print()
    for line in edf5_dlc.status(game):
        print(line)
    import make_edf5_campaign
    print()
    ok &= make_edf5_campaign.check(game)
    ok &= check_edf41_source(game)
    if os.path.isfile(os.path.join(game, 'Mods', 'Plugins', vanilla_launch.STATE)):   # the game may be running vanilla now
        print(tr('\n原版启动：{vanilla_launch_INI} 现在是原版设置（不加载 MOD）；游戏退出后会自动恢复，没恢复的话下次原版启动或运行安装器选 '
                 '1 时恢复。',
                 '\nVanilla launch: {vanilla_launch_INI} is set to vanilla '
                 'now (no mods loaded); it is put back when the game exits,'
                 ' or else at the next vanilla launch or installer run (1).').format(vanilla_launch_INI=vanilla_launch.INI))
    vanilla_slots = [s for s in vanilla_launch.slots() if vanilla_launch._mode(s) != 'mod']
    if vanilla_slots:
        print(tr('\n原版启动：{len_vanilla_slots} 个存档槽现在是原版存档（MOD 存档以 .edf6mod 在同一槽里）'
                 '；游戏退出后下次原版启动或运行安装器选 1 时换回。',
                 '\nVanilla launch: {len_vanilla_slots} save slots hold vanilla '
                 'saves now (the mod saves are beside them as .edf6mod); switched '
                 'back at the next vanilla launch or installer run (1) after '
                 'the game exits.').format(len_vanilla_slots=len(vanilla_slots)))
    print(tr('\n检查结果：', '\nResult: ') + (tr('全部是本安装包的，完整。', 'everything is this package\'s, complete.') if ok else
                                              tr('有缺失或不一致（见上），退出游戏后运行安装器选 1 即可修复。',
                                                 'something is missing or differs (see above); close the game and run '
                                                 'the installer, 1, to repair it.')))
    return ok


def check_edf41_source(game: str) -> bool:
    """Where an install would read EDF4.1 from (find_edf41) and, for an asset pack, whether it is whole by the manifest
    (the frozen installer also validates content hashes and coverage when selecting the source)."""
    root41 = find_edf41(game)
    print()
    print(tr('EDF4.1 来源：', 'EDF4.1 source: ') + edf41src.describe(root41))
    if not root41 and getattr(sys, 'frozen', False):
        import make_edf5_campaign
        if make_edf5_campaign.wanted(game):
            print(tr('  缺少完整的 EDF4.1 素材，运行安装 / 更新可自动补齐。',
                     '  Complete EDF4.1 assets missing. Run Install / Update to fetch them.'))
            return False
    if not edf41src.is_pack(root41):
        return True
    faults = edf41src.check(root41)
    print(tr('  素材包：{len_faults} 个问题',
             '  Asset pack: {len_faults} problems').format(len_faults=len(faults)) if faults else
          tr('  素材包：清单里的文件齐全，大小一致', '  Asset pack: every file of its list there, sizes right'))
    for why in faults[:20]:
        print('   ', why)
    if len(faults) > 20:
        print(tr('    ……另有 {len_faults_20} 个',
                 '    ... and {len_faults_20} more').format(len_faults_20=len(faults) - 20))
    return not faults


def build_name() -> str:
    """This installer's build: build_release.py bundles build_info.json (the zip's name without .zip)."""
    import json
    try:
        with open(os.path.join(bundle_dir(), 'build_info.json'), encoding='utf-8') as f:
            return json.load(f).get('name', '')
    except (OSError, ValueError):
        return ''


def bundle_app_dir() -> str:
    """The folder of the installer exe (the repository root when run from source): where models/ and models-required.json are."""
    return os.path.dirname(os.path.abspath(sys.executable)) if getattr(sys, 'frozen', False) else \
        os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def download_latest() -> int:
    """Menu 3: the newest build from the test site, unpacked next to this exe; offers to start its installer."""
    import testhub
    hub = testhub.hub_for_player(ask)
    here = os.path.dirname(os.path.abspath(sys.executable if getattr(sys, 'frozen', False) else __file__))
    exe = testhub.download_latest(hub, here, build_name())
    if exe and ask(tr('输入 y 现在打开新版安装器；其它 = 不打开：', 'Enter y to open the new installer now; anything else = do not: ')).lower() == 'y':
        os.startfile(exe)  # type: ignore[attr-defined]
        print(tr('新版安装器已在另一个窗口打开，这个窗口可以关掉了。', 'The new installer is open in another window; you can close this one.'))
    return 0


def send_logs() -> int:
    """Menu 4: the logs and a note back to the developer (the game may be running: the logs are opened shared)."""
    import testhub
    game = pick_game()
    if not game:
        return 1
    if testhub.saved_hub() is None and ask(tr(
            '没有测试站账号也能反馈：直接回车 = 匿名发送日志和说明；输入 a = 用测试员账号登录（可选测试用例）：',
            'No test site account needed: just Enter = send the logs and a note anonymously; a = log in with a tester '
            'account (to pick a test case): ')).lower() != 'a':
        testhub.feedback_console(game, ask, build_name())
        return 0
    testhub.send_logs(testhub.hub_for_player(ask), game, ask, build_name())
    return 0


def install_zw_texts(game: str) -> None:
    """The new classes' names (make_zw_classes.install_texts): their own layer on top of the text tables, so run after
    every other writer of those (the mission packs: installed, not installed, refused or turned off)."""
    import make_zw_classes
    written, notes = make_zw_classes.install_texts(game)
    for path in written:
        print(tr('写入', 'Writing'), path)
    for note in notes:
        print(tr('！ 新兵种名字：', '! The new classes\' names: '), note)


def remove_zw_texts(game: str) -> None:
    """The new classes' names off the text tables (make_zw_classes.remove_texts): each table back to what was beneath."""
    import make_zw_classes
    done, kept = make_zw_classes.remove_texts(game)
    for path in done:
        print(tr('还原', 'Restoring'), path)
    for path in kept:
        print(tr('保留（之后被别的工具改过）', 'Kept (changed by another tool since)'), path)


def manage_campaign(game: str) -> int:
    """Menu 6: explicit experimental campaign opt-in or removal, without uninstalling the plugins."""
    import make_edf5_campaign
    print(tr('EDF5 战役默认开启：普通安装 / 更新会加上 EDF5 本篇、DLC1、DLC2 三个独立任务包（离线模式的「任务包」里选）；手动停用后保留停用选择。',
             'The EDF5 campaign is on by default: an install / update adds the EDF5 main game, DLC1 and DLC2 as three mission '
             'packs (picked under "mission packs" offline); once turned off by hand it stays off.'))
    print(tr('原始 BVM 脚本尚未逐关验证，不能保证所有任务可以正常游玩；资源装不全的任务不会安装（安装时说明原因）。',
             'The original BVM scripts are not verified mission by mission, so not every mission is sure to play; a mission '
             'whose resources are incomplete is not installed (the install says why).'))
    print(tr('当前状态：', 'Now: ') + (tr('已启用', 'on') if make_edf5_campaign.enabled(game) else tr('未启用', 'off')))
    choice = ask(tr('输入 1 启用 / 更新实验战役（同时更新插件），2 停用战役（保留插件），其它 = 取消：',
                    'Enter 1 to turn on / update the experimental campaign (the plugins are updated too), 2 to turn it off '
                    '(the plugins stay), anything else = cancel: '))
    if choice == '1':
        install(game, campaign_requested=True)
        return 0 if make_edf5_campaign.enabled(game) and make_edf5_campaign.check(game) else 1
    if choice == '2':   # the test range's pack stays: the packs are rebuilt without the campaign's
        try:
            for path in make_edf5_campaign.disable(game):
                print(tr('写入或还原', 'Writing or restoring'), path)
        except make_edf5_campaign.Refused as e:
            print(tr('未能停用：', 'Could not turn it off:'), e)
        install_zw_texts(game)   # the tables were rebuilt or put back beneath the classes' names
        if make_edf5_campaign.enabled(game):
            print(tr('未能停用：模式表或旧版任务列表被其他工具改过，已保留它依赖的任务文件和插件。',
                     'Could not turn it off: the mode table or an older mission list was changed by another tool; the '
                     'mission files and plugins it depends on are kept.'))
            return 1
        print(tr('EDF5 战役已停用，后续普通更新不会重新启用（测试场任务包保留）。',
                 'The EDF5 campaign is off; later updates will not turn it back on (the test range\'s pack stays).'))
    return 0


def write_loadout_files(game: str) -> bool:
    """The out-of-game loadouts' generated files (tools/support_loadout.py) for the installed ini and for the names the
    plugin listed as missing in an online room (Mods/Plugins/EDF6VehicleCrew.variants_pending.txt): coloured soldiers,
    loaded tanks and jets, the pylon weapons they carry. False (said why) when any cannot be made: the plugin then sends
    those soldiers / vehicles stock and logs it; the others are made all the same (support_loadout.build's errors: one
    pending name for a jet this machine has not installed must not stop every other file), everything else unaffected."""
    import support_loadout
    path = os.path.join(game, 'Mods', 'Plugins', PLUGIN + '.ini')
    errors: dict[str, str] = {}
    try:
        with open(path, 'rb') as f:
            raw = f.read()
        text = (raw[3:] if raw.startswith(b'\xef\xbb\xbf') else raw).decode('utf-8', errors='replace')
        files = support_loadout.build(game, text, pending=support_loadout.read_pending(game), errors=errors)
    except (OSError, ValueError, KeyError, AssertionError) as e:
        print(tr('！ 支援预设的文件没有生成（带颜色的士兵、配了挂载的载具将按原版出动，插件日志会说明）：{e}',
                 "! The support presets' files were not generated (coloured "
                 'soldiers and loaded vehicles go out stock; the plugin log '
                 'says so): {e}').format(e=e))
        return False
    print(tr('生成支援预设用的文件（带颜色的士兵模板、配了挂载的坦克 / 战机；只读 Root.cpk）……',
             'Generating the support presets\' files (coloured soldier templates, tanks / jets with stores; reading Root.cpk only)...'))
    for name, why in errors.items():
        print(tr('！ {name} 没有生成（留在待生成清单里，插件按原版出动）：{why}',
                 '! {name} not generated (left on the pending list; the plugin '
                 'sends it out stock): {why}').format(name=name, why=why))
    for written in support_loadout.install(game, files, keep=['OBJECT/' + name for name in errors]):
        print(tr('写入', 'Writing'), written)
    cleanup_variants(game)   # before the pending list is cleared: what it names is still wanted this time
    for name in support_loadout.clear_pending(game, files):
        print(tr('已生成联机时开房者预设需要、本机缺少的文件', 'Generated a file an online host\'s presets needed and this machine lacked:'), name)
    return not errors


def _ini_text(game: str) -> str | None:
    return _text(os.path.join(game, 'Mods', 'Plugins', PLUGIN + '.ini'))


def cleanup_variants(game: str) -> int:
    """The generated soldier / vehicle files (this tool's, by the ledger) that neither the ini nor the pending list names
    any more deleted (support_loadout.remove_stale): a room's pre-sync only ever adds them. Only with the game closed and
    under the generator's lock (the caller's: install, menu 8). Returns how many were deleted."""
    import support_loadout
    text = _ini_text(game)
    if text is None or modfiles.game_running():
        return 0
    deleted, kept = support_loadout.remove_stale(game, text, support_loadout.read_pending(game))
    for path in deleted:
        print(tr('删除（不再被 ini / 待生成清单引用的生成文件）', 'Deleting (a generated file neither the ini nor the pending list names)'), path)
    for path in kept:
        print(tr('保留（之后被别的工具改过）', 'Kept (changed by another tool since)'), path)
    return len(deleted)


def offer_variant_cleanup(game: str) -> int:
    """Menu 8: the stale generated files (cleanup_variants) counted and removed when the player says so; never while the
    game runs. Returns how many were deleted."""
    import support_loadout
    text = _ini_text(game)
    if text is None or modfiles.game_running():
        return 0
    stale = support_loadout.stale(game, text, support_loadout.read_pending(game))
    if not stale:
        return 0
    if ask(tr('有 {len_stale} 个生成的士兵 / 载具文件已不被 ini 或待生成清单引用（房间预同步等留下的）。输入 '
              'y 删除；其它 = 保留：',
              '{len_stale} generated soldier / vehicle files are named '
              'by neither the ini nor the pending list any more (left by '
              "a room's pre-sync and the like). Enter y to delete them;"
              ' anything else = keep: ').format(len_stale=len(stale))).lower() != 'y':
        return 0
    return cleanup_variants(game)


def write_menu_preview(game: str) -> bool:
    """The room / HQ 3D preview's menu SGOs (tools/menu_preview.py), rewritten only when changed. False (said why) when
    they cannot be made: the preview then shows Rangers in the player's body; nothing else is affected."""
    import menu_preview
    import rootcpk
    try:
        files = menu_preview.build(rootcpk.Game(game), game)
    except Exception as e:   # never stops the install: said, and the plugin logs the missing file
        print(tr('！ 房间 3D 预览用的突击兵菜单模型没有生成（预览将显示玩家的突击兵）：',
                 '! The Ranger menu model of the room\'s 3D preview was not generated (the preview shows the player\'s Ranger): ')
              + f'{type(e).__name__}: {e}')
        return False
    for written in menu_preview.install(game, files):
        print(tr('写入', 'Writing'), written)
    not_unified = menu_preview.base_problems(rootcpk.Game(game), game)
    if not_unified:   # a writer above did not unify its base: that vehicle's preview would show nothing
        print(tr('！ 支援载具的基础文件不是统一模型文件（预览不显示该载具）：',
                 "! A support vehicle's base file is no unified model file (its preview shows nothing): ")
              + '; '.join(not_unified))
        return False
    return True


def manage_support(game: str, loadout_only: bool = False) -> int:
    """Menu 7: the map support's out-of-mission configuration (tools/support_config.py, the plugin's src/support_config.h)
    in the player's EDF6VehicleCrew.ini: callable units, their crews' weapons, aircraft counts. Menu 8 goes straight to
    menu 7's `l`, the pre-battle loadouts (tools/support_loadout.py: squads, each soldier's class and colour, each tank's
    and jet's pylons), the same edit saved the same way. The plugin rereads the ini on save, so the game may even be
    running."""
    import support_config
    import support_loadout
    path = os.path.join(game, 'Mods', 'Plugins', PLUGIN + '.ini')
    if not os.path.isfile(path):
        print(tr('还没有安装插件（找不到 EDF6VehicleCrew.ini），请先选 1 安装。',
                 'The plugin is not installed yet (no EDF6VehicleCrew.ini); install it first (1).'))
        return 1
    with open(path, 'rb') as f:
        raw = f.read()
    bom = raw.startswith(b'\xef\xbb\xbf')
    text = (raw[3:] if bom else raw).decode('utf-8', errors='replace')
    edited = (support_loadout.edit if loadout_only else support_config.edit)(text, ask)
    if edited == text:
        print(tr('没有改动。', 'No changes.'))
        if loadout_only and not modfiles.game_running():
            with wait_generate_lock(game) as held:
                if held:
                    offer_variant_cleanup(game)
        return 0
    # The ini, the generated files and the ledger: one writer at a time with the background generator (it reads the ini
    # and writes Mods and the ledger; it may be running, started by the game).
    with wait_generate_lock(game) as held:
        if not held:
            return 1
        modfiles.atomic_write(path, (b'\xef\xbb\xbf' if bom else b'') + edited.encode('utf-8'))
        print(tr('已保存 {path}：下一次在地图呼叫支援时生效。',
                 'Saved {path}: takes effect at the next support call on the '
                 'map.').format(path=path))
        # The presets' colours and the AP tank need generated files, read at a mission's start: written only with the game
        # closed (the installer never writes game files under a running game).
        if modfiles.game_running():
            print(tr('游戏正在运行：带颜色的士兵模板 / 配了挂载的载具文件没有生成。退出游戏后再进菜单 7 保存一次（或选 1 安装）即可；'
                     '在那之前这些士兵 / 坦克按原版出动（兵种、编组照常生效）。',
                     'The game is running: the coloured soldier templates / loaded vehicle files were not generated. Close '
                     'the game and save once more in menu 7 (or install, 1); until then those soldiers / tanks go out stock '
                     '(classes and squads work as set).'))
        else:
            write_loadout_files(game)   # ...and the files no longer named go (cleanup_variants)
    return 0


# ---------------------------------------------------------------- the in-game menu's generator (loadout-generate)


def generator_source() -> str | None:
    """The exe install_generator copies: the slim generator tools/build_release.py bundles beside the plugin files
    (tools/loadout_generator.py frozen alone, a few MB), else the frozen installer itself (an exe built without it: it
    takes `loadout-generate` too), else none (run from source with no slim exe in build/Mods/Plugins)."""
    slim = os.path.join(bundle_dir(), GENERATOR)
    if os.path.isfile(slim):
        return slim
    return sys.executable if getattr(sys, 'frozen', False) else None


def fresh_source_generator() -> str | None:
    """Run from source: the slim generator beside the plugin files (bundle_dir), frozen again (tools/build_release.py
    build_generator) when it is missing or older than any tools/ or pylib/ module, so an install never keeps an old
    generator that the newer plugin then runs before every sortie (2026-11-27: an 11-22 exe without support_config made
    every sortie say 'ModuleNotFoundError'). Frozen installer: None (it ships its own). None too when it cannot be built
    (said; the install goes on with generator_source)."""
    if getattr(sys, 'frozen', False):
        return None
    slim = os.path.join(bundle_dir(), GENERATOR)
    root = os.path.normpath(os.path.join(HERE, '..'))
    newest = max(os.path.getmtime(os.path.join(root, d, n)) for d in ('tools', 'pylib')
                 for n in os.listdir(os.path.join(root, d)) if n.endswith('.py'))
    if os.path.isfile(slim) and os.path.getmtime(slim) >= newest:
        return slim
    import subprocess
    print(tr('正在打包战前配置生成器（源码比它新）…', 'Freezing the loadout generator (the sources are newer)...'))
    try:   # its own process: build_release is a developer tool, not in the frozen installer (selftest release_imports)
        os.makedirs(bundle_dir(), exist_ok=True)
        subprocess.run([sys.executable, os.path.join(HERE, 'build_release.py'), '--generator-to', slim], check=True,
                       env={**os.environ, 'PYTHONPATH': os.pathsep.join(SOURCE_PATH)})
    except (OSError, subprocess.CalledProcessError) as e:
        print(tr('！ 生成器打包失败（{e}）',
                 '! Could not freeze the generator ({e})').format(e=e))
        return None
    return slim


def install_generator(game: str, exe: str | None) -> str | None:
    """`exe` (generator_source) copied beside the plugin as GENERATOR: the in-game loadout menu and the room pre-sync
    (src/loadout_store.cpp, src/room_sync.cpp) run it hidden as `loadout-generate <game>`. None: nothing copied, the menu
    says the generator is missing. Rewritten only when it differs. Returns the path written."""
    if not exe or not os.path.isfile(exe):
        return None
    dst = os.path.join(game, 'Mods', 'Plugins', GENERATOR)
    data = modfiles.read(exe)
    if os.path.normcase(os.path.abspath(exe)) == os.path.normcase(os.path.abspath(dst)) or modfiles.sha256_file(dst) == modfiles.sha256(data):
        return None
    try:
        modfiles.atomic_write(dst, data)
    except OSError as e:   # the old copy still running (started by the game just closed): kept, said, the rest installed
        print(tr('！ 没能更新 {dst}（{e}）：它可能还在运行，稍后重新安装即可',
                 '! Could not update {dst} ({e}): it may still be running;'
                 ' install again later').format(dst=dst, e=e))
        return None
    return dst


def write_launcher(game: str) -> None:
    """原版启动.cmd beside EDF6.exe (tools/vanilla_launch.py): double-clicked, the game starts once without any mod."""
    path = os.path.join(game, vanilla_launch.LAUNCHER)
    data = vanilla_launch.launcher_text(GENERATOR)
    if modfiles.read(path) != data:
        modfiles.atomic_write(path, data)
        print(tr('写入', 'Writing'), path, tr('（双击以原版启动游戏：这一次不加载任何 MOD，游戏退出后自动恢复）',
                                            '(double-click to start the game vanilla: no mods this once, back to normal when it exits)'))


def remove_launcher(game: str) -> None:
    path = os.path.join(game, vanilla_launch.LAUNCHER)
    if os.path.isfile(path):
        os.remove(path)
        print(tr('删除', 'Deleting'), path)


def remove_generator(game: str, lock: bool = True) -> None:
    """install_generator's copy, its status file and (`lock`) its lock. One still in use (a generator the game just closed
    started, still finishing) is kept and said: uninstall goes on. Uninstall holds the lock while it runs: it removes the
    lock file only after letting go of it (write_game)."""
    for name in GENERATOR_FILES if lock else [n for n in GENERATOR_FILES if n != GENERATE_LOCK]:
        path = os.path.join(game, 'Mods', 'Plugins', name)
        if not os.path.isfile(path):
            continue
        try:
            os.remove(path)
            print(tr('删除', 'Deleting'), path)
        except OSError as e:
            print(tr('！ 没能删除 {path}（{e}）：生成器可能还在运行，结束后手动删除即可',
                     '! Could not delete {path} ({e}): the generator may still '
                     'be running; delete it by hand once it ends').format(path=path, e=e))


def main(argv: list[str]) -> int:
    argv = take_lang_arg(argv)
    print(tr('== {PLUGIN} 安装程序 {build_name} ==\n',
             '== {PLUGIN} installer {build_name} ==\n').format(PLUGIN=PLUGIN, build_name=build_name()))
    mode = argv[0] if argv else ''
    if mode not in ('install', 'uninstall', 'update', 'logs', 'check', 'campaign', 'support', 'loadout', 'seed'):
        pick = ask(tr('输入 1 安装 / 更新，2 卸载，3 下载最新测试版，4 反馈问题（日志自动附上），5 检查安装状态，6 管理 EDF5 实验战役，'
                      '7 配置地图支援（可呼叫单位 / 兵员武器 / 架数），8 战前配置（小队编组 / 每人兵种与颜色 / 坦克与战机挂载），'
                      '回车退出：',
                      'Enter 1 install / update, 2 uninstall, 3 download the newest test build, 4 report a problem (the logs go '
                      'along), 5 check the install, 6 manage the experimental EDF5 campaign, 7 configure map support '
                      '(callable units / crew weapons / aircraft counts), 8 pre-battle loadouts (squads / each soldier\'s class '
                      'and colour / tank and jet stores), Enter to quit: '))
        mode = {'1': 'install', '2': 'uninstall', '3': 'update', '4': 'logs', '5': 'check', '6': 'campaign', '7': 'support',
                '8': 'loadout'}.get(pick, '')
        if not mode:
            return 0
    if mode == 'seed':   # reads the game only, writes the test site's store (pylib/prebuilt.py)
        game = pick_game()
        return 1 if not game else seed(game)
    if mode == 'check':   # reads only: the game may be running
        game = pick_game()
        if not game:
            return 1
        if os.environ.get('EDF6_ISOLATED_PROFILE') == '1':
            if not allforces_launch.is_mounted(game) and not modfiles.game_running():
                if not allforces_launch.is_installed(game):
                    print(tr('尚未安装全军出击（Mods-AllForces 未找到）。', 'All Forces is not installed yet (Mods-AllForces not found).'))
                    return 1
                with allforces_launch.mounted(game):
                    return 0 if check(game) else 1
        return 0 if check(game) else 1
    if mode in ('support', 'loadout'):   # edits one ini the plugin rereads on save: the game may be running
        game = pick_game()
        return 1 if not game else manage_support(game, loadout_only=mode == 'loadout')
    if mode in ('update', 'logs'):
        import testhub
        try:
            return download_latest() if mode == 'update' else send_logs()
        except testhub.HubError as e:
            print(tr('\n没有完成：{e}',
                     '\nNot done: {e}').format(e=e))
            return 1
    if modfiles.game_running():
        print(tr('{PROCESS} 正在运行。请先退出游戏再运行本程序（本程序不会替你关游戏）。',
                 '{PROCESS} is running. Close the game first, then run this '
                 'program (it will not close the game for you).').format(PROCESS=PROCESS))
        return 1
    game = pick_game()
    if not game:
        return 1
    if getattr(sys, 'frozen', False):   # the player's installer: their machine, nobody to queue behind
        return write_game(mode, game)
    import gamelease   # run from source (a developer's session): wait for the game like every other test step
    with gamelease.lease(game, f'installer.py {mode}'):
        if modfiles.game_running():
            print(tr('{PROCESS} 正在运行（排队期间别的会话启动了它）。',
                     '{PROCESS} is running (another session started it while queued).').format(PROCESS=PROCESS))
            return 1
        return write_game(mode, game)


def write_game(mode: str, game: str) -> int:
    """The flows that write Mods (and its ledger): under the generator's lock (pylib/ledger.py), waiting a while for a
    background generator the game started (it outlives the game), else refused with nothing written. First the
    ModLoader.ini a vanilla launch left off and the mod's saves it set aside are put back (the game is not running),
    holding 原版启动's lock: refused while one runs (it would be switching the same ini and saves)."""
    with vanilla_launch.exclusive() as free:
        if not free:
            print(tr('原版启动正在运行：先退出游戏、关掉原版启动的窗口，再运行安装器。',
                     'A vanilla launch is running: close the game and the vanilla launch\'s window, then run the installer.'))
            return 1
        for said in vanilla_launch.restore_all(game):
            print(said)
    isolated = os.environ.get('EDF6_ISOLATED_PROFILE') == '1'
    if isolated:
        ctx = allforces_launch.mounted(game)
    else:
        ctx = contextlib.nullcontext()
    with ctx:
        with wait_generate_lock(game) as held:
            if not held:
                return 1
            if mode == 'campaign':
                return manage_campaign(game)
            (install if mode == 'install' else uninstall)(game)
        if mode == 'uninstall':   # its lock file, now nobody holds it
            lock = os.path.join(game, 'Mods', 'Plugins', GENERATE_LOCK)
            with contextlib.suppress(OSError):
                if os.path.isfile(lock) and not os.path.isfile(os.path.join(game, 'Mods', 'Plugins', PLUGIN + '.dll')):
                    os.remove(lock)
                    print(tr('删除', 'Deleting'), lock)
    return 0


def offer_error_report(text: str) -> None:
    """After an installer error: the error and the logs to the test site, if the player wants."""
    if not getattr(sys, 'frozen', False) or ask(tr('输入 y 把这个错误和日志发给开发者；其它 = 不发：',
                                                   'Enter y to send this error and the logs to the developer; anything else = do not: ')).lower() != 'y':
        return
    try:
        import testhub
        hub = testhub.hub_for_player(ask)
        files = [('installer-error.txt', text.encode('utf-8'))]
        game = gamedir.find()
        if game:
            files.append(('logs.zip', testhub.collect(game, build_name())[0]))
        rid = testhub.post_report(hub, None, 'new', tr('安装器出错（自动回传）', 'Installer error (sent automatically)'), build_name(), files)
        print(tr('已发送（#{rid}）。',
                 'Sent (#{rid}).').format(rid=rid))
    except Exception as e:   # a courtesy: its failure must not hide the error above
        print(tr('发送失败：{e}',
                 'Sending failed: {e}').format(e=e))


def check_package() -> int:
    """Load the installation's cockpit chain without selecting or writing a game.

    The release builder runs this from the frozen executable in an empty folder,
    so modules accidentally available only in a developer checkout cannot help.
    """
    import importlib
    if getattr(sys, 'frozen', False):
        import install_assets
        import install_landship
        if install_landship.supplied():
            install_landship.payload()
        elif os.environ.get('EDF6VC_VEHICLES'):
            raise RuntimeError('Missing Land Battleship resource in the frozen installer')
        for prefix in ('edf41port/objects/', 'edf41port/outfits/', 'edf5port/dlc/', 'sounds/'):
            sample = next(n for n in install_assets.archive().namelist() if n.startswith(prefix))
            install_assets.read(sample)
        import install_tiles
        import install_files
        if install_tiles.kernel() is None or install_files.kernel() is None:
            raise RuntimeError('Missing edf_tiles.dll')
    import make_optics
    cockpit_fits = make_optics.optics.cockpit_fits
    cockpit_kits = make_optics.optics.cockpit_kits
    for family in ('ground', 'air', 'mech', 'plugin'):
        fits = importlib.import_module('cockpit_fits_' + family)
        kits = importlib.import_module('cockpit_kits_' + family)
        assert all(cockpit_fits.FITS[key] == value for key, value in fits.FITS.items())
        assert all(cockpit_fits.DIGESTS[key] == value for key, value in fits.DIGESTS.items())
        assert all(cockpit_kits.KITS[key] is value for key, value in kits.KITS.items())
    assert make_optics.optics.MODELS
    import make_sedan
    import ledger
    import cockpit_instruments
    import cockpit_retrofit
    import cockpit_shell
    assert 'heli_gunship' in cockpit_shell.REPLACEMENTS and cockpit_shell.PREFIX == 'vc_shell_'
    assert len(cockpit_instruments.LABELS['AMMO']) == 4
    assert cockpit_instruments.GLYPHS['弹']
    assert len(cockpit_retrofit.HELI)==3 and len(cockpit_retrofit.GROUND)==4
    assert all(ch in cockpit_instruments.GLYPHS for key in ('VERT','PITCH','POWER')
               for text in cockpit_instruments.LABELS[key] for ch in text)
    assert make_sedan.FIT == cockpit_fits.FITS['EDF6VC_SEDAN']
    assert make_sedan.OWNER in ledger.OWNERS
    import fortress_aa
    assert fortress_aa.OWNER in ledger.OWNERS
    import make_aura_vehicles
    assert make_aura_vehicles.OWNER in ledger.OWNERS
    assert all(cockpit_fits.FITS[t.stem] for t in make_aura_vehicles.TRUCKS)
    # The fighters' tub cut to its gaps (cockpit_tub.gap_liner) runs shapely's GEOS: run it, not just import it.
    import numpy as np
    import cockpit_shapes
    import cockpit_tub
    liner = cockpit_tub.tub(np.array([-.5, -1., -.4]), np.array([.5, .4, 1.5]), -30.)
    cut = cockpit_tub.gap_liner(liner, [cockpit_shapes.panel('control', 'test', (0., -.7, .45), .3, .3, (0., .8, -.6))])
    assert cut.tris and len(cut.tris) != len(liner.tris)
    import buildcache
    import make_tracked_combat
    import frozen_collision_probe
    frozen_collision_probe.check()
    import make_emp
    for kind in make_tracked_combat.KINDS:
        group = make_emp.OWNER if kind in make_emp.KINDS else kind   # the Dreadnought's three: one group
        builder = buildcache.tool(group)
        model = make_tracked_combat.model_module(kind)
        assert builder.OWNER == group and group in ledger.OWNERS and group in buildcache.GROUPS
        assert callable(builder.build) and callable(builder.install) and callable(builder.remove)
        assert callable(model.build) and callable(model.check) and model.OUT_ARC.startswith('EDF6VC_')
    import make_xmorph
    for kind in make_xmorph.KINDS:   # the X-Morph units (tracked, cars, helicopters, jets, walkers, infantry) too
        builder = buildcache.tool(kind)
        assert builder.OWNER == kind and kind in ledger.OWNERS and kind in buildcache.GROUPS
        assert callable(builder.build) and callable(builder.install) and callable(builder.remove)
    for name in ('car_model', 'xm_walker', 'xm_infantry', 'xm_rig'):
        importlib.import_module(name)
    materials = importlib.import_module('edf41_materials')
    importlib.import_module('edf41materials')
    assert callable(materials.apply)
    importlib.import_module('PIL.DdsImagePlugin')   # the city sedan's BC7 glass decoder
    import texfile
    import texfile_accel
    importlib.import_module('PIL.Image')
    sample = texfile.Image(1, 1, bytearray((33, 44, 55, 255)))
    assert texfile_accel.dxt1_dds(sample) == texfile.dxt1_dds(sample)
    sample = texfile.Image(5, 3, bytearray(range(60)))   # the colour maps' BC7: native/bc7.cpp bundled, as bc7.py
    assert texfile_accel.bc7_dds(sample) == texfile.bc7_dds(sample)
    import mdb
    assert mdb.native_cmpl(), 'edf6cmpl.dll not bundled: models would use the pure Python CMPL encoder'
    probe = bytes(range(256)) * 40 + b'EDF6' * 300
    assert mdb.cmpl_compress(probe) == mdb.cmpl_compress_py(probe)
    import installer_edf41
    if hasattr(sys, '_MEIPASS'):   # the PyInstaller bundle, absent when checking from the checkout
        installer_edf41.source(bundle_dir())   # offline check of the bundled public archive identity
        # Check the modules needed only by the final map pass in a real
        # one-file installation, without requiring any local game assets.
        import install_streamworld
        import streamworld_profiles
        import streamworld_manifest
        import streamworld_extend
        import streamworld_atlas
        import streamworld_fringe_props
        assert install_streamworld.OWNER in ledger.OWNERS
        assert all(callable(fn) for fn in (install_streamworld.install, install_streamworld.remove,
                                           streamworld_extend.extend, streamworld_atlas.build,
                                           streamworld_fringe_props.build))
        cave = streamworld_profiles.Profile(kind=5, x1=10., z1=10.)
        packet = streamworld_manifest.pack('IG_CAVE501', cave)
        assert streamworld_manifest.inspect('IG_CAVE501', packet)['kind'] == 5
        # Exercise the actual Recast entry points in the frozen DLL without reading any game files.
        import rebuild_navigation
        import import_navmesh
        import nvmd
        importlib.import_module('nav_geometry')
        assert all(callable(fn) for fn in (rebuild_navigation.install, rebuild_navigation.uninstall, rebuild_navigation.check))
        made = buildcache.recipes()
        assert made['rebuild_navigation'] and made['voxel_stock']
        floor = np.array([[0, 0, 0], [0, 0, 32], [32, 0, 32], [32, 0, 0]], dtype=np.float32)
        faces = np.array([[0, 1, 2], [0, 2, 3]], dtype=np.int32)
        for large in (False, True):
            mesh = import_navmesh.bake_triangles(floor, faces, large=large)
            assert mesh.total_faces > 0
            nvmd.validate(nvmd.sections(len(mesh.sections)), expected_sections=len(mesh.sections))
    import make_voxel_stock   # the stock cities' voxels: the plugin's own core in edf6cmpl.dll, bake and read back
    assert make_voxel_stock.OWNER in ledger.OWNERS and make_voxel_stock.OWNER in buildcache.GROUPS
    make_voxel_stock.vs.check_package()
    import installer_ui   # the installer window: its page and pywebview's WebView2 engine with pythonnet
    window = installer_ui.check_package()
    print(f'EDF6VC_PACKAGE_OK cockpit families=4 tracked_collision=1 {window}')
    return 0


def lost_bundle() -> str | None:
    """The onefile exe's unpacked folder (sys._MEIPASS, under %TEMP%) when it is gone: build_info.json, which
    build_release.py always bundles, no longer there. Something outside the installer emptied it while the installer
    ran (a temp-folder cleaner, an antivirus, or the window process that unpacked it ended while its task went on):
    the DLLs already loaded stay (Windows keeps them locked), every data file read after that is missing. None when
    not frozen or the folder is whole."""
    if not getattr(sys, 'frozen', False):
        return None
    if os.path.isfile(os.path.join(bundle_dir(), 'build_info.json')):
        return None
    return sys._MEIPASS  # type: ignore[attr-defined]


def failed() -> int:
    """run()'s ending of an unexpected error (inside an except block): the trace and the report offer, but for the
    unpacked folder deleted under the running installer (lost_bundle), which no code change fixes: that is said
    plainly instead, with what to do, and not reported."""
    lost = lost_bundle()
    if lost is not None:
        print(tr('\n未完成：安装器运行时把自带的文件解包在临时文件夹 {path}，这个文件夹在安装途中被删掉了'
                 '（{error}）。常见原因：Windows 存储感知 / 磁盘清理、清理软件或杀毒软件清理了临时文件夹，'
                 '或打开安装器的那个窗口进程被结束。这不是安装包损坏：先关掉这类清理（或把 {path} 所在的 Temp 文件夹'
                 '加入例外），再重新运行安装器。武器表与已写入的文件要么保持原样要么完整，不会损坏。',
                 '\nNot finished: the installer unpacks its own files into the temporary folder {path}, and that folder '
                 'was deleted while the install ran ({error}). Common causes: Windows Storage Sense / Disk Cleanup, a '
                 'cleaner or an antivirus emptying the temporary folder, or the window process that opened the '
                 'installer being ended. The download is not damaged: turn such cleaning off (or exclude the Temp '
                 'folder of {path}), then run the installer again. The weapon table and files are either intact or '
                 'unchanged.').format(path=lost, error=sys.exc_info()[1]))
        return 1
    traceback.print_exc()
    print(tr('\n出错了，上面是错误信息。武器表和武器说明要么全部写入、要么已恢复原样；'
             '生成的模型每个文件要么是新的要么是旧的。问题解决后重新运行安装即可。',
             '\nSomething went wrong; the error is above. The weapon table and its texts are either all written or back '
             'as they were; each generated model file is either the new one or the old one. Once the problem is solved, '
             'run the install again.'))
    offer_error_report(traceback.format_exc())
    return 1


def run() -> int:
    if sys.argv[1:] == ['--check-package']:
        return check_package()
    if sys.argv[1:] == ['--check-workers']:
        from model_workers import check_entry
        check_entry()
        return 0
    if sys.argv[1:2] == ['loadout-generate']:   # the plugin's hidden background run: no banner, no prompt, no window wait
        try:
            return generate_main(sys.argv[2:])
        except Exception:
            traceback.print_exc()
            print(generate_line('failed'))
            return 1
    args = sys.argv[1:]
    child = args[:1] == ['--ui-child']   # a menu item the installer window runs (installer_ui.Task)
    if child:
        args = args[1:]
        child_streams()
    console = '--console' in args
    args = [a for a in args if a != '--console']
    if not child and not console and wants_window(args):
        import installer_ui
        shown = installer_ui.run_window(args, build_name(), shipped_dlls)
        if shown is not None:   # the window was closed: the process ends with it
            return shown
    try:
        code = main(args)
    except SystemExit as e:  # the tools report refusals this way
        if e.code not in (None, 0):
            print(tr('\n未完成：{e_code}',
                     '\nNot finished: {e_code}').format(e_code=e.code))
        code = 0 if e.code in (None, 0) else 1
    except allforces_launch.ProfileBusy as e:
        print(e)
        code = 1
    except OSError as e:
        if e.errno == errno.ENOSPC or getattr(e, 'winerror', None) == 112:
            print(tr('\n未完成：目标磁盘空间不足，无法继续写入文件。请清理游戏所在磁盘的可用空间后重新运行安装器'
                     '（武器表与已写入的文件要么保持原样要么完整，不会损坏）。',
                     '\nNot finished: not enough free disk space on the target drive. Free up space on the game drive '
                     'and run the installer again (the weapon table and files are either intact or unchanged).'))
            code = 1
        else:
            code = failed()
    except Exception:
        code = failed()
    if getattr(sys, 'frozen', False) and not child:
        ask(tr('\n按回车关闭窗口……', '\nPress Enter to close this window...'))
    return code


def wants_window(args: list[str]) -> bool:
    """The installer window (tools/installer_ui.py) instead of the console menu: started with no mode (only --lang)
    and with a console to read from, i.e. double-clicked or run bare from a prompt. A mode, --console, or a piped
    stdin (tests, scripts) keeps the console as it always was."""
    return not take_lang_arg(list(args)) and sys.stdin is not None and sys.stdin.isatty()


def child_streams() -> None:
    """--ui-child: stdout / stderr unbuffered UTF-8 (the window shows each line, and a progress line's carriage
    return, as it is written) and stdin read as UTF-8 (the window's answers)."""
    import io
    sys.stdout = io.TextIOWrapper(io.FileIO(1, 'w', closefd=False), encoding='utf-8', errors='replace', write_through=True)
    sys.stderr = io.TextIOWrapper(io.FileIO(2, 'w', closefd=False), encoding='utf-8', errors='replace', write_through=True)
    sys.stdin = io.TextIOWrapper(io.FileIO(0, 'r', closefd=False), encoding='utf-8', errors='replace')


if __name__ == '__main__':
    import multiprocessing
    from model_workers import utf8_pipes
    utf8_pipes()   # before freeze_support: the frozen model workers start here too
    multiprocessing.freeze_support()
    sys.exit(run())
