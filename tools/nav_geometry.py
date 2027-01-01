"""Inputs of a navigation rebuild, after the installer has finished writing map geometry.

Read placements and collision independently through the same overlay as make_map_underlay:
an expanded stock map can replace both files, a terrain patch only the MAD. EDF5 maps shared
with EDF6 use their stock names. Converted, imported and newly made maps need no registry.
"""
from __future__ import annotations

import hashlib
import json
import os
from functools import cached_property
from pathlib import Path

import ledger
import mapcache
import modfiles
import rootcpk


class Maps:
    def __init__(self, game: str, *, mods: str | None = None) -> None:
        self.game = game
        self.maps = rootcpk.MapOverlay(game)
        # During installation Mods is the mounted profile. An offline bake can explicitly
        # select a resting profile even if the player also has a separate vanilla Mods.
        resting = os.path.join(game, modfiles.AF_DIR)
        if mods is None and not os.path.isdir(os.path.join(game, 'Mods')) and os.path.isdir(resting):
            mods = resting
        if mods is not None:
            self.maps.mods = os.path.join(mods, 'MAP')
        self._names = frozenset(self.maps.names())

    @cached_property
    def e6(self) -> rootcpk.MapArchives:
        """Stock archives only: a prior bake's output must never become its own template."""
        return rootcpk.MapArchives(self.game)

    def names(self) -> list[str]:
        return sorted(self._names)

    def _stem(self, name: str) -> str:
        stem = name.upper()
        if stem not in self._names:
            raise KeyError(f'unknown MAP/{name}.MAD')
        return stem

    def donor(self, name: str) -> str:
        """Only the Havok type table and AABB conventions, as in bake_navmesh.py."""
        self._stem(name)
        return 'IG_HEIGEN601'

    @cached_property
    def _book(self) -> ledger.Ledger:
        return ledger.Ledger(self.game, mods=os.path.dirname(self.maps.mods))

    def _sources(self, stem: str):
        from install_streamworld import navigation_sources
        mounted = navigation_sources(self._book, stem)
        for ext in ('MAC', 'MAD'):
            file = f'{stem}.{ext}'
            if ext in mounted:
                path, expected = mounted[ext]
            else:
                live = os.path.join(self.maps.mods, file)
                path = live if os.path.isfile(live) else None
                expected = None
            yield file, path, expected

    def read(self, name: str) -> tuple[bytes, bytes]:
        pair = []
        for file, path, expected in self._sources(self._stem(name)):
            data = Path(path).read_bytes() if path else self.maps.read_stock(file)
            if not data or (expected and modfiles.sha256(data) != expected):
                raise ValueError(f'MAP/{file}: missing or changed map geometry')
            pair.append(data)
        return pair[0], pair[1]

    def _fingerprint(self, file: str, path: str | None, expected: str | None) -> str | list[int]:
        if path:
            digest = ledger.disk_sha(self._book.mods, path)
            if not digest or (expected and digest != expected):
                raise ValueError(f'MAP/{file}: geometry changed during bake')
            return digest
        if expected:
            got = self.maps._entry(file)
            if got is None:
                raise ValueError(f'MAP/{file}: missing stock geometry')
            c, entry = got
            where = [c.base + int(entry['FileOffset']), int(entry['FileSize']), int(entry['ExtractSize'])]
            if mapcache.stock_sha(c.path, f'MAP/{file}', where, lambda: self.maps.read_stock(file)) != expected:
                raise ValueError(f'MAP/{file}: stock geometry changed since streaming installation')
        return self.e6.fingerprint(file)

    def key(self, name: str) -> str:
        """Content identity. The caller versions the baker and its settings separately."""
        stem = self._stem(name)
        donor = self.donor(stem)
        inputs = {file: self._fingerprint(file, path, expected) for file, path, expected in self._sources(stem)}
        for suffix in ('NAVMESH.HKT', 'NAVMESH_H.HKT'):
            file = f'{donor}.{suffix}'
            inputs[file] = self.e6.fingerprint(file)
        return hashlib.sha256(json.dumps(inputs, sort_keys=True).encode()).hexdigest()
