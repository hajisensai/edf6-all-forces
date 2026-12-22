"""Developer tool: EDF4.1's offline story as EDF6 mission data (plan P6) -> edf41port/missions.json + edf41port/missions/.

  python -B tools/make_edf41_missions.py [--edf5 DIR] [--edf41 DIR] [--zh DIR] [--dlc]

Players need not own EDF5 (the scripts come from it) or EDF4.1 (the text and pictures): this runs once on a machine
that has both, and the output (about 2 MB) is committed. EDF4.1's own scripts are for its engine; EDF5 ships all 89 of
the story's missions recompiled for EDF5's (MISSION/EDF4.1/<id>/, the runtime EDF6 still runs EDF5's missions on:
MISSION/EDF5_OLD_SCRIPT), so those are the ones taken.

Per mission, in 4.1's story order (MISSION/MISSIONLIST.SGO):
  missions/<id>/MISSION.BVM, BEFORE.BVM   EDF5's, with the story objects EDF6 holds as other objects named where 4.1's
                                          are installed (pylib/edf41dlc.py: dragons as app:/Object/EDF41_<name>.SGO,
                                          soldiers under app:/Object/EDF41/) and 4.1's UI names as EDF6 registers them
                                          (pylib/bvm41.py UI_NAMES: the pre-mission scenes' closing fade)
  missions/<id>/MISSION.RMPA, BEFORE.RMPA  EDF5's, in EDF6's format (pylib/rmpa_legacy.py; the old one crashes EDF6's
                                          reader, EDF+0x6F3D25)
  missions.json: id, files, title / brief per EDF6 language from 4.1's MISSIONTEXT.SGO (rows [JA title, JA brief,
                 EN title, EN brief, ...]): JA, EN its own; SC the Simplified Chinese community patch's (--zh: its
                 mods folder, default <EDF4.1>/mods; pylib/edf41zh.py, rows checked against 4.1's), CN that in
                 Traditional (OpenCC; EN's without it); KR EN's (4.1 has no Korean). 'source' names the patch file.
                 The nine missions 4.1 lists only online ('online': true, pylib/edf41online.py) stand at their online
                 place with their names, map, weather, the converted files' SHA-256 and a short Chinese briefing of
                 ours only: the repository is public, so their scripts, texts and pictures are read from the player's
                 own 4.1 (or asset pack) when installing.
  thumbnails.rab: 4.1's picture of the mission (MISSIONIMAGE.RAB, 660x330 RGBA) at EDF6's 440x220 DXT1, as <id>.dds
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import bvm41  # noqa: E402
import edf41dlc  # noqa: E402
import edf41online  # noqa: E402
import edf41zh  # noqa: E402
import gamedir  # noqa: E402
import mdb  # noqa: E402
import rmpa_legacy  # noqa: E402
import sgo  # noqa: E402
from edf41online import thumbnail  # noqa: E402
from make_edf41_objects import archives  # noqa: E402

OUT = os.path.join(HERE, '..', 'edf41port')
LANGS = ('CN', 'EN', 'JA', 'KR', 'SC')
SCRIPTS = ('MISSION.BVM', 'MISSION.RMPA', 'BEFORE.BVM', 'BEFORE.RMPA')


def _read(games: dict, rel: str) -> bytes:
    return games[rel.upper()].read(*rel.rsplit('/', 1))


def texts_of(text: list, zh: tuple[str, str]) -> tuple[dict[str, str], dict[str, str]]:
    """(title, brief) per EDF6 language of a 4.1 MISSIONTEXT row and the patch's Chinese (title, brief) of it."""
    title = {lang: text[2].strip() for lang in LANGS}
    brief = {lang: text[3] for lang in LANGS}
    title['JA'], brief['JA'] = text[0], text[1]
    title['SC'], brief['SC'] = zh
    cn = (edf41zh.traditional(zh[0]), edf41zh.traditional(zh[1]))
    if cn[0] is not None and cn[1] is not None:
        title['CN'], brief['CN'] = cn
    return title, brief


# Our own short briefings of the online missions; 4.1's JA / EN ones are read at install (pylib/edf41online.py).
ONLINE_BRIEF = {
    'M410': '山顶上空发现敌方运输船，已投下护盾装置。赶在敌军站稳之前，把运输船打下来。',
    'M407': '山里有多处互相连通的巢穴入口，攻打一处，敌人就从另一处涌出。尽快把所有入口全部摧毁。',
    'M504': '数支小队在地下同一片区域失去联络，救援队也没有回来。那里有敌人布下的陷阱，小心推进。',
    'M512': '敌方运输船已抵达，由装备火炮的赫克托护卫。从防守最薄弱的公路一侧接近，突袭船团。',
    'M302': '清剿山中的巨大生物，巢穴入口不止一处。被击落的运输直升机在附近投下了四人操纵的步行要塞普罗透斯，找到它就能使用。',
    'M310': '山谷上空的运输船正在投放蛛网兵。船体似乎有新型装甲，此前几支部队都没能打穿。',
    'M204': '大群巨大生物正在逼近，其中有数只体长超过五十米的巨兽，可能还有女王。全力迎击。',
    'M208': '敌方飞船和大量巨大生物同时攻入住宅区。这是一次全面进攻，把它们打回去。',
    'M209': '部队损失惨重，残存各队被敌军分割包围。援军无望，坚持战斗到最后。',
}


def online_missions(edf41: str, zh: str, story: set[str]) -> tuple[list[str], dict[str, dict], str]:
    """(4.1's online order, {id: missions.json entry} of the missions only it lists, the Chinese texts' note)."""
    source = edf41online.Source(edf41)
    rows = edf41online.rows(source)
    if tuple(m for m in rows if m not in story) != edf41online.IDS:
        raise SystemExit(f'4.1 lists other online-only missions than {edf41online.IDS}')
    chinese, note = edf41zh.mission_texts(zh, list(rows.values()), file='ONLINEMISSIONTEXT.SGO')
    out = {}
    for (mid, text), zh_text in zip(rows.items(), chinese):
        if mid in story:
            continue
        files = edf41online.convert(source, mid)
        title, brief = texts_of(text, (zh_text[0], ONLINE_BRIEF[mid]))
        at, weather = edf41online.first_map(files['MISSION.BVM'])
        out[mid] = {'id': mid, 'online': True, 'map': at, 'weather': weather, 'files': list(edf41online.SCRIPTS),
                    'title': title, 'brief': {k: brief[k] for k in ('CN', 'SC')},
                    'sha': {n: hashlib.sha256(files[n]).hexdigest() for n in edf41online.SCRIPTS}}
    return list(rows), out, note


def source_zh(note: str) -> str:
    cn = 'CN its OpenCC s2tw (pylib/edf41zh.py)' if edf41zh.available() else 'CN English (no OpenCC)'
    return f'SC: {edf41zh.PATCH} {note}; {cn}; KR English.'


def build(edf5: str, edf41: str, zh: str) -> tuple[dict, dict[str, bytes], bytes]:
    """(missions.json, {rel under missions/: bytes}, thumbnails.rab); `zh` the Chinese patch's mods folder."""
    g5, g41 = archives(edf5), archives(edf41)
    rows = sgo.plain(sgo.read(_read(g41, 'MISSION/MISSIONLIST.SGO'))[1])['table']
    texts = sgo.plain(sgo.read(_read(g41, 'MISSION/MISSIONTEXT.SGO'))[1])['table']
    pictures = {f.name.upper(): f for f in mdb.rab_read(_read(g41, 'MISSION/MISSIONIMAGE.RAB')).files}
    if len(rows) != len(texts):
        raise SystemExit(f'4.1 lists {len(rows)} missions but has {len(texts)} texts')
    chinese, note = edf41zh.mission_texts(zh, texts)
    files: dict[str, bytes] = {}
    missions = []
    thumbs = []
    for (_path, mid), text, zh_text in zip(rows, texts, chinese):
        names = []
        for name in SCRIPTS:
            rel = f'MISSION/EDF4.1/{mid}/{name}'
            if rel.upper() not in g5:
                continue
            data = _read(g5, rel)
            if name.endswith('.RMPA'):
                data = rmpa_legacy.rmpa_from_legacy(data)
            else:   # the story objects EDF6 holds as other objects, at the path 4.1's are installed at (edf41dlc)
                data = bvm41.rewritten(data, bvm41.edf6_strings(edf41dlc.rewrite))
            files[f'{mid}/{name}'] = data
            names.append(name)
        if 'MISSION.BVM' not in names:
            raise SystemExit(f'EDF5 has no script of 4.1 mission {mid}')
        title, brief = texts_of(text, zh_text)
        missions.append({'id': mid, 'files': names, 'title': title, 'brief': brief,
                         'sha': {n: hashlib.sha256(files[f'{mid}/{n}']).hexdigest() for n in names}})
        thumbs.append(mdb.RabFile(f'{mid}.dds', 0, 0, mdb.cmpl_compress(thumbnail(pictures[f'{mid}.DDS'.upper()].data))))
    rab = mdb.rab_read(_read(g41, 'MISSION/MISSIONIMAGE.RAB'))
    rab.files = thumbs
    order, online, online_note = online_missions(edf41, zh, {m['id'] for m in missions})
    missions = sorted(missions + list(online.values()), key=lambda m: order.index(m['id']))   # the story's order kept
    if [m['id'] for m in missions if 'online' not in m] != [mid for _path, mid in rows]:
        raise SystemExit("4.1's online list has the story in another order")
    data = {'source': 'scripts: EDF5 MISSION/EDF4.1 (RMPA in EDF6 format); text, pictures: EDF4.1 MISSION/MISSION*. '
                      + source_zh(note) + f' Online missions: made at install (pylib/edf41online.py); names {online_note}.',
            'missions': missions}
    return data, files, mdb.rab_write(rab)


def build_dlc(dlc: 'edf41dlc.Dlc', zh: str) -> tuple[dict, dict[str, bytes], bytes]:
    """One 4.1 DLC mission pack as build() makes the story: (missions.json, {rel under missions/: bytes}, thumbnails).

    Its missions are the pack's MissionList (the folders it ships beside them that no list names are not played).
    EDF5 has no recompile of these, so the scripts are 4.1's own converted by pylib/bvm41.py, the pack's mounted paths
    (mp01:/Object/...) rewritten to where the object converter installs them (pylib/edf41dlc.py); RMPA as the story's.
    Text and pictures are the pack's own, laid out like the story's (rows [JA title, JA brief, EN title, EN brief, ...]),
    the Chinese the patch's <app id>/mission/MISSIONTEXT.SGO (`zh` its mods folder)."""
    rows = sgo.plain(sgo.read(dlc.read('MISSION/MISSIONLIST.SGO'))[1])['table']
    texts = sgo.plain(sgo.read(dlc.read('MISSION/MISSIONTEXT.SGO'))[1])['table']
    image = mdb.rab_read(dlc.read('MISSION/MISSIONIMAGE.RAB'))
    pictures = {f.name.upper(): f for f in image.files}
    if len(rows) != len(texts):
        raise SystemExit(f'{dlc.mount} lists {len(rows)} missions but has {len(texts)} texts')
    chinese, note = edf41zh.mission_texts(zh, texts, dlc.app_id)
    files: dict[str, bytes] = {}
    missions = []
    refused = []   # missions whose script calls a 4.1 native EDF6's script runtime has no entry for (bvm41)
    thumbs = []
    for (_path, mid), text, zh_text in zip(rows, texts, chinese):
        names = []
        mine: dict[str, bytes] = {}
        try:
            for name in SCRIPTS:
                inner = f'MISSION/{mid}/{name}'
                if inner.upper() not in dlc.files:
                    continue
                data = dlc.read(inner)
                if name.endswith('.RMPA'):
                    data = rmpa_legacy.rmpa_from_legacy(data)
                else:
                    data = bvm41.to_edf5(data, rewrite=bvm41.edf6_strings(edf41dlc.rewrite))
                mine[f'{mid}/{name}'] = data
                names.append(name)
        except bvm41.UnsupportedNative as e:   # not shipped; missions.json says why (the planner reports it)
            refused.append({'id': mid, 'why': str(e)})
            print(dlc.mount, mid, 'refused:', e)
            continue
        files.update(mine)
        if 'MISSION.BVM' not in names:
            raise SystemExit(f'{dlc.mount} has no script of its mission {mid}')
        title, brief = texts_of(text, zh_text)
        missions.append({'id': mid, 'files': names, 'title': title, 'brief': brief,
                         'sha': {n: hashlib.sha256(files[f'{mid}/{n}']).hexdigest() for n in names}})
        thumbs.append(mdb.RabFile(f'{mid}.dds', 0, 0, mdb.cmpl_compress(thumbnail(pictures[f'{mid}.DDS'.upper()].data))))
    image.files = thumbs
    data = {'source': f'EDF4.1 DLC {dlc.app_id} ({dlc.mount}:): scripts converted by pylib/bvm41.py (mounted paths as '
                      'pylib/edf41dlc.py installs them), RMPA in EDF6 format; text, pictures: the pack\'s MISSION/MISSION*. '
                      + source_zh(note),
            'missions': missions, 'refused': refused}
    return data, files, mdb.rab_write(image)


def write(out: str, data: dict, files: dict[str, bytes], rab: bytes) -> None:
    """A pack's data under `out` (edf41port, or edf41port/mp0N): missions/, missions_thumbnails.rab, missions.json."""
    for rel, blob in files.items():
        path = os.path.join(out, 'missions', *rel.split('/'))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, 'wb') as f:
            f.write(blob)
    with open(os.path.join(out, 'missions_thumbnails.rab'), 'wb') as f:
        f.write(rab)
    text = json.dumps(data, ensure_ascii=False, indent=1) + '\n'
    with open(os.path.join(out, 'missions.json'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)
    print(out, len(data['missions']), 'missions,', sum(len(b) for b in files.values()) >> 10, 'KB scripts,',
          len(rab) >> 10, 'KB thumbnails')


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser()
    edf6 = gamedir.find_or_dev()
    ap.add_argument('--edf5', default=gamedir.find_other(gamedir.EDF5, near=edf6))
    ap.add_argument('--edf41', default=gamedir.find_other(gamedir.EDF41, near=edf6))
    ap.add_argument('--dlc', action='store_true', help="the 4.1 DLC mission packs (edf41port/mp01, mp02) instead of "
                                                      'the story: needs a 4.1 with its DLC installed, not EDF5')
    ap.add_argument('--zh', help="the Simplified Chinese patch's mods folder (default: <EDF4.1>/mods, a patched 4.1)")
    args = ap.parse_args(argv[1:])
    if not args.edf41:
        ap.error('EDF4.1 not found: set EDF41_DIR or pass --edf41')
    if not args.dlc and not args.edf5:
        ap.error('EDF5 not found: set EDF5_DIR or pass --edf5')
    zh = args.zh or edf41zh.default_dir(args.edf41)
    if args.dlc:
        packs = edf41dlc.find(args.edf41)
        if not packs:
            raise SystemExit(f'no 4.1 DLC mission pack in {args.edf41}\\DLC')
        for mount, dlc in packs.items():
            write(os.path.join(OUT, mount), *build_dlc(dlc, zh))
        return 0
    write(OUT, *build(args.edf5, args.edf41, zh))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
