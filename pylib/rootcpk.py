"""Read-only access to files inside the game's Root.cpk (cpk.py + crilayla.py), and the game directory the
tools default to.

DEFAULT_GAME is what gamedir.find() finds ($EDF6_DIR, next to the running program, the Steam libraries), else
the developer's path. Nothing here writes to the game directory.
"""
from __future__ import annotations

import os
from functools import lru_cache

import cpk
import crilayla
import gamedir

DEFAULT_GAME = gamedir.find_or_dev()


class Game:
    """Read-only view of the game's Root.cpk (or another of its archives: Chunk01.cpk / Chunk02.cpk hold more of the
    objects)."""

    def __init__(self, root: str, archive: str = 'Root.cpk') -> None:
        self.root = root
        self.cpk = cpk.Cpk(os.path.join(root, archive))
        # The index by its upper-cased (folder, name), the first entry of a spelling kept: a read was a scan of the
        # whole index (tens of thousands of entries) every time.
        self._keys: dict[tuple[str, str], tuple[str, str]] = {}
        for k in self.cpk.index:
            self._keys.setdefault((k[0].upper(), k[1].upper()), k)

    def _key(self, folder: str, name: str) -> tuple[str, str]:
        try:
            return self._keys[folder.upper(), name.upper()]
        except KeyError:
            raise KeyError(f'{folder}/{name}') from None

    def names(self, folder: str) -> list[str]:
        """The file names in `folder` (case-insensitive), sorted."""
        return sorted(n for d, n in self.cpk.index if d.upper() == folder.upper())

    def read(self, folder: str, name: str) -> bytes:
        """The file folder/name (case-insensitive), decompressed."""
        e = self.cpk.index[self._key(folder, name)]
        data = self.cpk.stored(e)
        return crilayla.decompress(data) if int(e['ExtractSize']) != int(e['FileSize']) else data


@lru_cache(maxsize=None)
def default() -> Game:
    """DEFAULT_GAME's Root.cpk, opened once per process."""
    return Game(DEFAULT_GAME)


def use(root: str) -> None:
    """Makes `root` DEFAULT_GAME for the rest of the process: the installer's game (found, or pasted by the player)
    for the tools that read through default() (autoturret/tools/build.py, describe.py)."""
    global DEFAULT_GAME
    DEFAULT_GAME = os.path.normpath(root)
    default.cache_clear()


MAP_ARCHIVES = ('Root.cpk', 'Chunk01.cpk', 'Chunk02.cpk', 'DX11.cpk')
MAP_OVERLAY_ARCHIVES = ('Root.cpk', 'Chunk01.cpk', 'Chunk02.cpk')
_PACK_INDEX_HEADER = b'EDF6 map pack index 1\n'


class MapArchives:
    """Read-only access to every MAP/ member across a game's CPK archives (without importing edf41_maps)."""

    def __init__(self, root: str, archives: tuple[str, ...] = MAP_ARCHIVES) -> None:
        self.at: dict[str, Game] = {}
        for name in archives:
            if os.path.isfile(os.path.join(root, name)):
                game = Game(root, name)
                for folder, file in game.cpk.index:
                    if folder.upper() == 'MAP':
                        self.at.setdefault(file.upper(), game)

    def read(self, name: str) -> bytes:
        return self.at[name.upper()].read('MAP', name.upper())

    def fingerprint(self, name: str) -> list[int]:
        entry = self.at[name.upper()].cpk.index[('MAP', name.upper())]
        return [entry['ExtractSize'], entry['CRC']]


class MapOverlay:
    """Mods/MAP overlaid on the stock MAP/ CPK archives (lightweight base shared by nav_geometry / streamworld)."""

    def __init__(self, root: str, archives: tuple[str, ...] = MAP_OVERLAY_ARCHIVES) -> None:
        self.root = root
        self.mods = os.path.join(root, 'Mods', 'MAP')
        self.stock: dict[str, tuple[cpk.Cpk, str]] = {}
        for archive in archives:
            c = cpk.Cpk(os.path.join(root, archive))
            for _d, name in c.names('MAP'):
                if name.upper() in self.stock:
                    raise ValueError(f'MAP/{name} is in {archive} and in {self.stock[name.upper()][0].path}')
                self.stock[name.upper()] = (c, name)

    def _entry(self, name: str) -> tuple[cpk.Cpk, dict] | None:
        got = self.stock.get(name.upper())
        return None if got is None else (got[0], got[0].index[('MAP', got[1])])

    def read_stock(self, name: str) -> bytes | None:
        got = self._entry(name)
        if got is None:
            return None
        c, e = got
        data = c.stored(e)
        return crilayla.decompress(data) if int(e['ExtractSize']) != int(e['FileSize']) else data

    def read(self, name: str, stock: bool = False) -> bytes | None:
        path = os.path.join(self.mods, name)
        if stock:
            return self.read_stock(name)
        if os.path.isfile(path):
            with open(path, 'rb') as f:
                return f.read()
        return self.read_stock(name)

    def names(self) -> list[str]:
        out = {n[:-4] for n in self.stock if n.endswith('.MAD')}
        if os.path.isdir(self.mods):
            packs: set[str] = set()
            entries = os.listdir(self.mods)
            for fn in entries:
                if fn.upper().endswith('.IDX'):
                    with open(os.path.join(self.mods, fn), 'rb') as f:
                        if f.read(len(_PACK_INDEX_HEADER)) == _PACK_INDEX_HEADER:
                            packs.add(fn.upper()[:-4])
            out |= {n.upper()[:-4] for n in entries if n.upper().endswith('.MAD')} - packs
        out.discard('AF_STREAM_RANGE')
        out.discard('AF_STEELTIDE')
        return sorted(out)
