"""Underlay convex bodies under every map's FMB ground (map redesign task A3, pylib/map_underlay.py): what gets pushed
through the ground's one-sided, thickness-less triangles lands on a solid DEPTH metres deep instead of falling out of
the world.

Every map the game loads with Havok 2020 collision (TAG0 collision.hkt): the stock maps of Chunk02.cpk and the maps the
other installer steps put into Mods/MAP (the big map, X-Morph's, EDF4.1's SK maps rebuilt in EDF6's format). Each
map's MAD is read where the game reads it (Mods/MAP first, else Chunk02.cpk), and so are its MAC (the placements) and
its terrain pieces' FMBs. The step runs after every other writer of Mods/MAP, so it sees their files as installed.

  * A stock MAD (nobody's in Mods): the underlaid copy is written as OWNER's, only where bodies were added.
  * A MAD another step of ours wrote (exactly one owner in the ledger, unchanged since): written back under that
    owner, so it stays that step's file (its next install sees its own unchanged file, a removal takes it away);
    OWNER drops its claim on it if it had one.
  * A MAD the ledger does not know, of several owners, or edited since its writer wrote it (another mod's): left as it
    is, said so. So are MADs of older Havok formats (EDF5's 2015, EDF4.1's 2014 hkt: the plugin migrates those at load).
A MAD that already has the bodies is left as it is (map_underlay.build is idempotent).

The switch is MapUnderlay in the plugin's ini (tools/config_keys.py; 0 = off): off, `remove` runs instead.

  python tools/make_map_underlay.py [game dir]            write / refresh
  python tools/make_map_underlay.py [game dir] --remove   take the bodies away again
  python tools/make_map_underlay.py [game dir] --check    build every map in memory, verify and report (writes nothing)
"""
from __future__ import annotations

import os
import re
import sys
import time
from typing import Any, Callable

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'pylib'))
import bigmap  # noqa: E402
import cpk  # noqa: E402
import crilayla  # noqa: E402
import gamedir  # noqa: E402
from i18n import tr  # noqa: E402
import ledger  # noqa: E402
import map_underlay  # noqa: E402

OWNER = 'mapunderlay'   # pylib/ledger.py OWNERS
ARCHIVE = 'Chunk02.cpk'
INI_KEY = 'MapUnderlay'


class Maps:
    """The map folder as the game sees it: Mods/MAP over Chunk02.cpk's MAP (the archive's table read once)."""

    def __init__(self, root: str) -> None:
        self.root = root
        self.mods = os.path.join(root, 'Mods', 'MAP')
        self.cpk = cpk.Cpk(os.path.join(root, ARCHIVE))
        self.stock = {name.upper(): name for d, name in self.cpk.names('MAP')}

    def read_stock(self, name: str) -> bytes | None:
        real = self.stock.get(name.upper())
        if real is None:
            return None
        e = self.cpk.index[('MAP', real)]
        with open(self.cpk.path, 'rb') as h:
            h.seek(self.cpk.base + int(e['FileOffset']))
            data = h.read(int(e['FileSize']))
        return crilayla.decompress(data) if int(e['ExtractSize']) != int(e['FileSize']) else data

    def read(self, name: str) -> bytes | None:
        path = os.path.join(self.mods, name)
        if os.path.isfile(path):
            with open(path, 'rb') as f:
                return f.read()
        return self.read_stock(name)

    def names(self) -> list[str]:
        """Every map with a MAD (upper-case stems), stock and Mods."""
        out = {n[:-4] for n in self.stock if n.endswith('.MAD')}
        if os.path.isdir(self.mods):
            out |= {n.upper()[:-4] for n in os.listdir(self.mods) if n.upper().endswith('.MAD')}
        return sorted(out)


def havok2020(mad: bytes) -> bool:
    """The MAD's collision.hkt is a Havok 2020 tagfile (TAG0), the format map_underlay reads and writes."""
    hkt = bigmap.Marc.parse(mad).get('collision.hkt')
    return hkt[4:8] == b'TAG0'


def _basis(led: ledger.Ledger, rel: str) -> tuple[str | None, str]:
    """(whose name the result is written under, why not): OWNER for the stock file, the one other owner for a file of
    ours, None (with the reason) for a file not to be touched."""
    if not os.path.exists(led.disk(rel)):
        return OWNER, ''
    owners = led.owners(rel)
    if not owners:
        return None, tr('Mods 里是别的 MOD 的文件（安装记录里没有）', 'another mod\'s file in Mods (not in the install ledger)')
    if led.changed(rel):
        return None, tr('写入后被改过（别的 MOD？）', 'changed since it was written (another mod?)')
    others = [o for o in owners if o != OWNER]
    if not others:
        return OWNER, ''
    if len(others) > 1 or ledger.LEGACY in others:
        return None, tr(f"有多个写入者：{', '.join(others)}", f"more than one writer: {', '.join(others)}")
    return others[0], ''


def build_map(maps: Maps, name: str) -> tuple[bytes, bytes, map_underlay.Report] | tuple[None, str, None]:
    """(MAD as read, underlaid MAD, report), or (None, why not, None)."""
    mad = maps.read(f'{name}.MAD')
    mac = maps.read(f'{name}.MAC')
    if mad is None or mac is None:
        return None, tr('没有 MAC / MAD', 'no MAC / MAD'), None
    if not havok2020(mad):
        return None, tr('碰撞是旧版 Havok 格式（插件载入时转换）', 'its collision is an older Havok format (the plugin migrates it at load)'), None
    lookup = map_underlay.MapLookup.from_mac(mac, maps.read)
    out, rep = map_underlay.build(mad, lookup)
    return mad, out, rep


def _put(led: ledger.Ledger, cache: Any, owner: str, rel: str, data: bytes) -> str:
    """led.put, and a build-cache group's recorded output (the big map's MAD) amended to the bytes left: its next
    install sees its outputs current instead of generating them all again."""
    path = led.put(owner, rel, data)
    if cache is not None and cache.amend(owner, rel, data):
        cache.save()
    return path


def install(root: str, say: Callable[[str], None] = print, cache: Any = None) -> tuple[list[str], list[tuple[str, str]]]:
    """Every map underlaid (see the module doc); (paths written, [(map, why not)]). OWNER's files no map needs any more
    are released. `cache`: the installer's pylib/buildcache.Cache."""
    led = ledger.Ledger(root)
    maps = Maps(root)
    written: list[str] = []
    skipped: list[tuple[str, str]] = []
    wanted: set[str] = set()
    for name in maps.names():
        rel = f'MAP/{name}.MAD'
        owner, why = _basis(led, rel)
        if owner is None:
            skipped.append((name, why))
            continue
        started = time.perf_counter()
        mad, out, rep = build_map(maps, name)
        if mad is None:
            skipped.append((name, out))
            continue
        for line in [p for p in rep.pieces if p.note]:
            say(f'  {name} {line.model}: {line.note}')
        if rep.already:
            if owner == OWNER:
                wanted.add(ledger.key(rel))
            continue
        if out == mad:                      # no FMB ground
            continue
        say(tr(f'  {name}：碰撞体 {rep.bodies_before} → {rep.bodies_after}，托底凸体 {rep.hulls} 个'
               f'（约 {rep.memory // 1024} KiB，{time.perf_counter() - started:.1f} 秒）',
               f'  {name}: bodies {rep.bodies_before} -> {rep.bodies_after}, {rep.hulls} underlay hulls '
               f'(about {rep.memory // 1024} KiB, {time.perf_counter() - started:.1f} s)'))
        written.append(_put(led, cache, owner, rel, out))
        if owner == OWNER:
            wanted.add(ledger.key(rel))
    led.release(OWNER, sorted(set(led.owned_by(OWNER)) - wanted))
    return written, skipped


def remove(root: str, cache: Any = None) -> tuple[list[str], list[str]]:
    """OWNER's stock copies deleted; the MADs of our other steps written back without the bodies (still theirs).
    (deleted, kept): kept = OWNER's files someone changed since."""
    led = ledger.Ledger(root)
    mods = os.path.join(root, 'Mods', 'MAP')
    for fn in sorted(os.listdir(mods)) if os.path.isdir(mods) else ():
        if not fn.upper().endswith('.MAD'):
            continue
        rel = f'MAP/{fn}'
        owners = led.owners(rel)
        if len(owners) != 1 or owners[0] in (OWNER, ledger.LEGACY) or led.changed(rel):
            continue
        with open(led.disk(rel), 'rb') as f:
            mad = f.read()
        if havok2020(mad) and map_underlay.underlaid(mad):
            _put(led, cache, owners[0], rel, map_underlay.strip(mad))
    return led.release(OWNER, sorted(set(led.owned_by(OWNER))), writer=True)


def wanted(ini_text: str) -> bool:
    """INI_KEY in [VehicleCrew] (any case, the first one) of the ini's text: on unless it is 0 (absent: the shipped
    default, on)."""
    section = ''
    for line in ini_text.lstrip('﻿').splitlines():
        s = line.strip()
        if s.startswith('[') and s.endswith(']'):
            section = s[1:-1].strip()
            continue
        m = re.match(r'([A-Za-z0-9_]+)\s*=\s*([^;]*)', s)
        if m and section.lower() == 'vehiclecrew' and m.group(1).lower() == INI_KEY.lower():
            try:
                return int(m.group(2).strip(), 0) != 0
            except ValueError:
                return True
    return True


def run(root: str, on: bool, cache: Any = None) -> None:
    """The installer's step (after every other writer of Mods/MAP, after the build cache has recorded their outputs)."""
    if not on:
        deleted, kept = remove(root, cache)
        for path in deleted:
            print(tr('删除', 'Deleting'), path)
        for path in kept:
            print(tr('保留（之后被别的工具改过）', 'Kept (changed by another tool since)'), path)
        return
    print(tr('给各地图的地面加托底凸体（地面下 3 米厚的实心碰撞，防止物体穿过地面掉出地图；只读 Chunk02.cpk 与 Mods/MAP，'
             '已加过的跳过）……',
             'Adding underlay hulls under every map\'s ground (solid collision 3 m deep, so that nothing pushed through the '
             'ground falls out of the map; reading Chunk02.cpk and Mods/MAP only, maps already done skipped)...'), flush=True)
    written, skipped = install(root, cache=cache)
    for path in written:
        print(tr('写入', 'Writing'), path)
    for name, why in skipped:
        print(tr('  跳过', '  Skipped'), name, why)


def check(root: str) -> int:
    """Builds every map in memory, verifies the result, prints the report; writes nothing. 1 on a problem."""
    maps = Maps(root)
    bad = 0
    for name in maps.names():
        started = time.perf_counter()
        mad, out, rep = build_map(maps, name)
        if mad is None:
            print(f'{name}: {out}')
            continue
        problems, stats = map_underlay.verify(out)
        print(f'{name}: {time.perf_counter() - started:.1f} s, {stats}')
        for line in rep.lines():
            print('  ' + line)
        for p in problems[:20]:
            print('  PROBLEM', p)
        bad += bool(problems)
    return 1 if bad else 0


def main(argv: list[str]) -> int:
    args = [a for a in argv if not a.startswith('--')]
    root = args[0] if args else gamedir.find_or_dev()
    if '--check' in argv:
        return check(root)
    run(root, '--remove' not in argv)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
