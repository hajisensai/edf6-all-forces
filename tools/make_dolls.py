"""The doll drone's new dolls (src/doll_logic.h, src/jet_carrier.cpp kDolls): built at install from the model folders
`doll_nailong/` and `doll_tomori/` (tools/prep_gmod_doll.py made them out of Garry's Mod workshop addons: their
SOURCE.txt) and the player's own Root.cpk (only read), on the stock Ayame decoy (pylib/doll_model.py):

  Mods/OBJECT/EDF6VC_DOLL_<NAME>.MRAB / .SGO           each doll (look): nailong, tomori_kowalski / _private / _rico
                                                       / _skipper (src/doll_logic.h's SGO paths)
  Mods/Plugins/EDF6VehicleCrew_doll/<doll>_<i>.wav     its voice clips, copied as they are (src/doll_voice.cpp reads
                                                       <dll name>_doll\\<doll>_<i>.wav; CREW_DOLL_VOICES their count)

Without a doll's model folder none of that doll is written (the installer says so once): the doll drone then never
picks it (the model pack is part of the install, CLAUDE.md). Built in memory first, written atomically and recorded in
the ledger as this tool's; --remove releases them.

  python tools/make_dolls.py [game dir]                  write / refresh
  python tools/make_dolls.py [game dir] --out DIR        build and check only, the files written under DIR
  python tools/make_dolls.py [game dir] --remove         release them
"""
from __future__ import annotations

import os
import sys

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import doll_model as dm  # noqa: E402
from i18n import tr  # noqa: E402
import ledger  # noqa: E402
import vcobjects as vc  # noqa: E402

OWNER = 'dolls'   # pylib/ledger.py
# The plugin's voice folder under Mods: <dll name>_doll (tools/installer.py PLUGIN; a path, as pylib/worldmap.py's
# TILES_FILE, not the bare DLL name, which tools/test_domains.py takes for the plugin's whole build)
VOICE_DIR = 'Plugins/EDF6VehicleCrew_doll'


def build(root: str) -> dict[str, bytes]:
    """Every file this tool writes, {path under Mods: bytes}; a doll without its model folder: none of its files."""
    game = vc.Game(root)
    base = None
    files: dict[str, bytes] = {}
    for doll in dm.DOLLS:
        folder = dm.model_dir(doll)
        if folder is None:
            print(tr(f'未找到人偶模型（doll_{doll}，可用环境变量 EDF6VC_MODELS 指定模型目录）：人偶无人机不会投放这个人偶。'
                     '放好模型包后重新安装即可。',
                     f'The doll model was not found (doll_{doll}; the environment variable EDF6VC_MODELS can name the '
                     'model folder): the doll drone will not drop this doll. Put the model pack in place and install '
                     'again.'))
            continue
        base = base or dm.stock(game)
        made, _info = dm.build(game, base, doll)
        files.update(made)
        for wav in dm.voice_files(doll):
            with open(os.path.join(folder, wav), 'rb') as h:
                files[f'{VOICE_DIR}/{wav}'] = h.read()
    check(files)
    return files


def check(files: dict[str, bytes]) -> None:
    """Only names() files, each doll whole (its looks and its voices) or not at all, every voice a RIFF WAVE."""
    want = set(names())
    _req(set(files) <= want, sorted(set(files) - want))
    for doll in dm.DOLLS:
        own = set(doll_names(doll))
        _req(not own & set(files) or own <= set(files), f'{doll}: {sorted(own - set(files))} missing')
    for rel, data in files.items():
        if rel.endswith('.wav'):
            _req(data[:4] == b'RIFF' and data[8:12] == b'WAVE', f'{rel}: not a WAV')


def _req(ok: bool, msg: object) -> None:
    if not ok:
        raise dm.DollModelError(str(msg))


def doll_names(doll: str) -> list[str]:
    out = []
    for look in dm.DOLLS[doll]:
        n = dm.name(doll, look)
        out += [f'OBJECT/{dm.archive(n)}', f'OBJECT/{dm.sgo_file(n)}']
    return out + [f'{VOICE_DIR}/{wav}' for wav in dm.voice_files(doll)]


def names() -> list[str]:
    """Every path under Mods this tool writes (with every model folder)."""
    return [rel for doll in dm.DOLLS for rel in doll_names(doll)]


def install(root: str, files: dict[str, bytes]) -> list[str]:
    """Writes `files` (build) as this tool's; what it wrote before and does not now is released."""
    led = ledger.Ledger(root)
    before = set(led.owned_by(OWNER))
    paths = [led.put(OWNER, rel, data) for rel, data in files.items()]
    led.release(OWNER, sorted(before - {ledger.key(rel) for rel in files}))
    _drop_empty(root)
    return paths


def remove(root: str) -> tuple[list[str], list[str]]:
    led = ledger.Ledger(root)
    out = led.release(OWNER, sorted(set(led.owned_by(OWNER))), writer=True)
    _drop_empty(root)
    return out


def _drop_empty(root: str) -> None:
    """The voice folder once it holds nothing (kept while anything is in it)."""
    folder = os.path.join(root, 'Mods', *VOICE_DIR.split('/'))
    if os.path.isdir(folder) and not os.listdir(folder):
        os.rmdir(folder)


def write_out(files: dict[str, bytes], out: str) -> list[str]:
    """The files under `out` (a scratch folder, never the game's): for an offline build and check."""
    paths = []
    for rel, data in files.items():
        p = os.path.join(out, *rel.split('/'))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, 'wb') as h:
            h.write(data)
        paths.append(p)
    return paths


def main(argv: list[str]) -> int:
    out = argv[argv.index('--out') + 1] if '--out' in argv else None
    args = [a for i, a in enumerate(argv) if not a.startswith('--') and (i == 0 or argv[i - 1] != '--out')]
    root = args[0] if args else vc.DEFAULT_GAME
    if '--remove' in argv:
        deleted, kept = remove(root)
        for path in deleted:
            print('删除', path)
        for path in kept:
            print('保留（已被别人改过）', path)
        return 0
    files = build(root)
    for path in write_out(files, out) if out else install(root, files):
        print('写入', path)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
