"""The world map's base map from the model pack into Mods (docs/plans/plan-2026-11-10-worldmap.md §2).

The model pack's folder pylib/worldmap.py TEXTURE_DIR (built by the developer: tools/worldmap_basemap.py tiles) holds
the JPEG tile pyramid in one file (worldmap.TILES_FILE's name) and TEXTURE_INDEX ({'version', 'files': {name:
{'sha256', 'size'}}}). The installer copies it to Mods/<worldmap.TILES_FILE> as this tool's (ledger owner OWNER);
nothing is encoded at install time. A file already installed with the same bytes is not written again.

Nothing is substituted when the folder is missing, of another worldmap.TEXTURE_VERSION, or holds other bytes: the base map is
not installed (one line says why) and whatever this tool installed before is released (the DXT1 textures of
TEXTURE_VERSION 1 included), so the plugin finds no base map and does not show the map. A file of the same name in Mods that is not ours (another mod's) is never
written over.

    python -B tools/worldmap_pack.py install GAME | remove GAME

    install(root, say) -> (written, skipped: [(what, why)])
    remove(root) -> (deleted, kept)
"""
from __future__ import annotations

import json
import os
import sys
from typing import Callable

HERE = os.path.dirname(os.path.abspath(__file__))
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import ledger  # noqa: E402
import obj_model  # noqa: E402
import worldmap  # noqa: E402
from i18n import tr  # noqa: E402
from modfiles import sha256, sha256_file  # noqa: E402

OWNER = 'worldmap'        # pylib/ledger.py OWNERS


def label() -> str:
    """What the installer's lines call the base map (pylib/i18n.py: in the installer's language)."""
    return tr('世界地图底图', 'World map base map')


def files() -> dict[str, str]:
    """{file name in the model pack folder: path under Mods}."""
    return {worldmap.TILES_FILE.rsplit('/', 1)[1]: worldmap.TILES_FILE}


def _index(folder: str | None) -> tuple[dict, str | None]:
    """(the index's files, None) or ({}, why not)."""
    where = f'{worldmap.TEXTURE_DIR}/{worldmap.TEXTURE_INDEX}'
    if folder is None or not os.path.isfile(os.path.join(folder, worldmap.TEXTURE_INDEX)):
        return {}, tr('模型包里没有 {where}',
                      'the model pack has no {where}').format(where=where)
    try:
        with open(os.path.join(folder, worldmap.TEXTURE_INDEX), encoding='utf-8') as f:
            index = json.load(f)
    except (OSError, ValueError) as e:
        return {}, tr('{where} 读不了：{type_e___name}: {e}',
                      '{where} cannot be read: {type_e___name}: {e}').format(where=where, type_e___name=type(e).__name__, e=e)
    if not isinstance(index, dict) or index.get('version') != worldmap.TEXTURE_VERSION or not isinstance(index.get('files'), dict):
        return {}, tr('{where} 的版本不是 {p0}（模型包与安装器不配套）',
                      '{where} is not version {p0} (the model pack does not match '
                      'the installer)').format(where=where, p0=worldmap.TEXTURE_VERSION)
    missing = sorted(set(files()) - set(index['files']))
    if missing:
        return {}, tr('{where} 缺少 {join_missing}',
                      '{where} lacks {join_missing}').format(where=where, join_missing=', '.join(missing))
    return index['files'], None


def install(root: str, say: Callable[[str], None] = print) -> tuple[list[str], list[tuple[str, str]]]:
    """Every file of files() written as OWNER's, or none: (paths written, [(what, why not)]). Whatever OWNER installed
    before and is not installed now is released."""
    led = ledger.Ledger(root)
    folder = obj_model.model_dir(worldmap.TEXTURE_DIR)
    entries, why = _index(folder)
    skipped: list[tuple[str, str]] = []
    verified: dict[str, tuple[str, str]] = {}   # rel -> (source path, expected sha)
    if why is None:
        for name, rel in files().items():
            if led.blocked(OWNER, rel):
                why = tr('Mods 里的 {rel} 是别的 MOD 的，或装后被改过（不覆盖）',
                         "{rel} in Mods is another mod's, or was changed after it "
                         'was installed (not written over)').format(rel=rel)
                break
            entry = entries[name]
            path = os.path.join(folder, name)
            if not os.path.isfile(path) or os.path.getsize(path) != entry.get('size'):
                why = tr('模型包里的 {p0}/{name} 缺失或大小不对',
                         '{p0}/{name} in the model pack is missing or of the wrong '
                         'size').format(p0=worldmap.TEXTURE_DIR, name=name)
                break
            if sha256_file(path) != entry.get('sha256'):
                why = tr('模型包里的 {p0}/{name} 内容不对',
                         '{p0}/{name} in the model pack holds other bytes').format(p0=worldmap.TEXTURE_DIR, name=name)
                break
            verified[rel] = (path, entry['sha256'])
    written: list[str] = []
    if why is not None:
        skipped.append((label(), why))
        verified = {}
    mine = set(led.owned_by(OWNER))
    for rel, (path, expected_sha) in verified.items():
        if ledger.key(rel) in mine and ledger.disk_sha(led.mods, led.disk(rel)) == expected_sha:
            continue
        with open(path, 'rb') as f:
            blob = f.read()
        led.put(OWNER, rel, blob, written=written)
    led.release(OWNER, sorted(mine - {ledger.key(rel) for rel in verified}))
    if verified:
        say(tr('  {label}（NASA Blue Marble，全球 {p0} 块 JPEG 瓦片）',
               '  {label} (NASA Blue Marble, {p0} JPEG tiles of the whole '
               'Earth)').format(label=label(), p0=worldmap.tile_count()))
    return written, skipped


def remove(root: str) -> tuple[list[str], list[str]]:
    led = ledger.Ledger(root)
    return led.release(OWNER, sorted(set(led.owned_by(OWNER))), writer=True)


def main(argv: list[str]) -> int:
    if len(argv) != 3 or argv[1] not in ('install', 'remove'):
        print(__doc__)
        return 2
    if argv[1] == 'install':
        written, skipped = install(argv[2])
        for path in written:
            print(tr('写入', 'Writing'), path)
        for what, why in skipped:
            print(tr('跳过', 'Skipped'), what, why)
        return 0
    deleted, kept = remove(argv[2])
    for path in deleted:
        print(tr('删除', 'Deleted'), path)
    for path in kept:
        print(tr('保留（之后被别的工具改过）', 'Kept (changed by another tool since)'), path)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
