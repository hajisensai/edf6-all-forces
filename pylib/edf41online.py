"""The nine missions EDF4.1 lists only online (MISSION/ONLINEMISSIONLIST.SGO, 98 rows; the offline story has 89), made at
install from the player's own EDF4.1 or EDF4.1 asset pack (pylib/edf41src.py).

The repository is public, so none of their files are committed: edf41port/missions.json holds, at 4.1's online place,
each one's id, names, map, our own short Chinese briefing and the SHA-256 of the converted files ('online': true; written
by tools/make_edf41_missions.py). The install reads 4.1's own files and converts them:

  MISSION/<id>/MISSION.BVM    pylib/bvm41.py to_edf5 (as the DLC packs' scripts): byte for byte what EDF5's recompile of
                              the same mission gives through the story's path, for all nine
  MISSION/<id>/MISSION.RMPA   pylib/rmpa_legacy.py
  MISSION/<id>/IMAGE.DDS      the mission's picture
  MISSION/ONLINEMISSIONLIST.SGO, ONLINEMISSIONTEXT.SGO   the row of each id and its JA / EN briefing

The converted script and points must hash to what missions.json records: a room compares that hash (make_edf5_campaign
pack_digest), so a 4.1 with other files must not play another mission under the same row. A mission that cannot be made
is a placeholder row, as one whose map or objects are missing.
"""
from __future__ import annotations

import hashlib
import io
import struct
from typing import NamedTuple

import bvm41
import edf41dlc
import edf41src
import mdb
import rmpa_legacy
import rootcpk
import sgo

IDS = ('M410', 'M407', 'M504', 'M512', 'M302', 'M310', 'M204', 'M208', 'M209')   # in 4.1's online order
SCRIPTS = ('MISSION.BVM', 'MISSION.RMPA')      # none of the nine has a pre-mission scene (BEFORE)
LIST, TEXT = 'MISSION/ONLINEMISSIONLIST.SGO', 'MISSION/ONLINEMISSIONTEXT.SGO'
IMAGE = 'IMAGE.DDS'
THUMB_SIZE = (440, 220)
SOURCES = (LIST, TEXT, *(f'MISSION/{mid}/{name}' for mid in IDS for name in (*SCRIPTS, IMAGE)))   # an asset pack's paths


_THUMB_MEMO: dict[str, bytes] = {}


def thumbnail(dds: bytes) -> bytes:
    """4.1's mission picture as EDF6's: 440x220 DXT1, one level (MISSIONLIST.OFFLINE.IMAGE.RAB's). The encoder is ours:
    Pillow writes DXT1 only from 11.2 on and an older one ignores the request (uncompressed RGBA, 8 times the size)."""
    key = hashlib.sha256(dds).hexdigest()
    hit = _THUMB_MEMO.get(key)
    if hit is not None:
        return hit
    import mapcache
    memo = mapcache.Memo('edf41_thumbs')
    ctx = {'v': 1, 'size': list(THUMB_SIZE), 'sha': key}
    cached = memo.lookup(key[:16], ctx, mapcache.Recorder(lambda _: None))
    if isinstance(cached, bytes):
        _THUMB_MEMO[key] = cached
        return cached
    import numpy as np
    import texfile
    import texfile_accel
    from PIL import Image
    w, h = THUMB_SIZE
    pixels = np.asarray(Image.open(io.BytesIO(dds)).convert('RGBA').resize(THUMB_SIZE, Image.Resampling.LANCZOS))
    level = texfile_accel._level(pixels)
    out = texfile._header(w, h, 1, b'DXT1', 0, (0, 0, 0, 0), len(level)) + level
    memo.store(key[:16], ctx, {}, out, trimmed=False)
    _THUMB_MEMO[key] = out
    return out


class Mission(NamedTuple):
    files: dict[str, bytes]      # SCRIPTS name -> EDF6's bytes
    brief: dict[str, str]        # the languages 4.1 has itself: JA, EN and (as every 4.1 mission here) KR = EN
    thumb: mdb.RabFile           # 4.1's picture as EDF6's mission lists hold them


class Source:
    """4.1's MISSION files: from an EDF4.1 install (Root.cpk) or an asset pack."""

    def __init__(self, root41: str) -> None:
        self.pack = edf41src.pack(root41) if edf41src.is_pack(root41) else None
        self.game = None if self.pack is not None else rootcpk.Game(root41)

    def read(self, rel: str) -> bytes:
        if self.pack is not None:
            return self.pack.read(rel)
        return self.game.read(*rel.rsplit('/', 1))

    def fingerprint(self, rel: str) -> list[int]:
        """The archive's record of the file ([unpacked size, CRC]), what an asset pack's manifest keeps as its source."""
        if self.pack is not None:
            return self.pack.source(rel)
        entry = self.game.cpk.index[self.game._key(*rel.rsplit('/', 1))]
        return [int(entry['ExtractSize']), int(entry['CRC'])]


def rows(source: Source) -> dict[str, list[str]]:
    """4.1's online text row ([JA title, JA brief, EN title, EN brief, ...]) of every mission id it lists online."""
    listed = sgo.plain(sgo.read(source.read(LIST))[1])['table']
    texts = sgo.plain(sgo.read(source.read(TEXT))[1])['table']
    if len(listed) != len(texts):
        raise ValueError(f'4.1 lists {len(listed)} online missions but has {len(texts)} texts')
    return {row[1]: text for row, text in zip(listed, texts)}


def convert(source: Source, mid: str) -> dict[str, bytes]:
    """The mission's script and points as EDF6 reads them."""
    return {'MISSION.BVM': bvm41.to_edf5(source.read(f'MISSION/{mid}/MISSION.BVM'),
                                         rewrite=bvm41.edf6_strings(edf41dlc.rewrite)),
            'MISSION.RMPA': rmpa_legacy.rmpa_from_legacy(source.read(f'MISSION/{mid}/MISSION.RMPA'))}


def first_map(script: bytes) -> tuple[str, str]:
    """(map name, weather) the mission's script loads: the string after the map's path."""
    prog = bvm41.parse(script)
    strings = [x.v for f in prog.funcs for x in f.code if x.op == bvm41.OP_PUSHS]
    for i, s in enumerate(strings[:-1]):
        if s.lower().startswith('app:/map/') and s.lower().endswith('.mac'):
            return s[9:-4], strings[i + 1]
    raise ValueError('the script loads no map')


def load(root41: str, missions: list[dict]) -> tuple[dict[str, Mission], dict[str, str]]:
    """({id: its files}, {id: why it cannot be made}) for the 'online' entries of missions.json."""
    wanted = [m for m in missions if m.get('online')]
    if not wanted:
        return {}, {}
    try:
        source = Source(root41)
        texts = rows(source)
    except (OSError, KeyError, ValueError, struct.error) as e:
        why = f'EDF4.1 的联机任务列表读不了：{e}'
        return {}, {m['id']: why for m in wanted}
    out: dict[str, Mission] = {}
    bad: dict[str, str] = {}
    for m in wanted:
        mid = m['id']
        try:
            files = convert(source, mid)
            changed = [n for n in SCRIPTS if hashlib.sha256(files[n]).hexdigest() != m['sha'][n]]
            if changed:
                raise ValueError(f'{", ".join(changed)} 和本版记录的不同（4.1 的这个文件被改过）')
            text = texts[mid]
            thumb = mdb.RabFile(f'{mid}.dds', 0, 0, mdb.cmpl_compress(thumbnail(source.read(f'MISSION/{mid}/{IMAGE}'))))
            out[mid] = Mission(files, {'JA': text[1], 'EN': text[3], 'KR': text[3]}, thumb)
        except (OSError, KeyError, ValueError, IndexError, struct.error) as e:
            bad[mid] = f'EDF4.1 的任务 {mid} 读不了：{e}'
    return out, bad
