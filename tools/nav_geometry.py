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

import allforces_launch
import edf41_maps
import ledger
import make_map_underlay


class Maps:
    def __init__(self, game: str, *, mods: str | None = None) -> None:
        self.game = game
        self.maps = make_map_underlay.Maps(game)
        # During installation Mods is the mounted profile. An offline bake can explicitly
        # select a resting profile even if the player also has a separate vanilla Mods.
        resting = os.path.join(game, allforces_launch.AF_DIR)
        if mods is None and not os.path.isdir(os.path.join(game, 'Mods')) and os.path.isdir(resting):
            mods = resting
        if mods is not None:
            self.maps.mods = os.path.join(mods, 'MAP')
        self._names = frozenset(self.maps.names())

    @cached_property
    def e6(self) -> edf41_maps.Archives:
        """Stock archives only: a prior bake's output must never become its own template."""
        return edf41_maps.Archives(self.game)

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

    def _read(self, file: str) -> bytes:
        data = self.maps.read(file)
        if not data:
            raise ValueError(f'MAP/{file}: missing or empty map geometry')
        return data

    def read(self, name: str) -> tuple[bytes, bytes]:
        stem = self._stem(name)
        return self._read(f'{stem}.MAC'), self._read(f'{stem}.MAD')

    def _fingerprint(self, file: str) -> str | list[int]:
        path = os.path.join(self.maps.mods, file)
        if os.path.isfile(path):
            digest = ledger.disk_sha(os.path.dirname(self.maps.mods), path)
            if digest is None:
                raise ValueError(f'MAP/{file}: geometry disappeared during bake')
            return digest
        # A CPK member's uncompressed size and CRC, as for EDF4.1 conversion. No need
        # to unpack a stock map to discover a cache hit.
        return self.e6.fingerprint(file)

    def key(self, name: str) -> str:
        """Content identity. The caller versions the baker and its settings separately."""
        stem = self._stem(name)
        donor = self.donor(stem)
        inputs = {f'{stem}.{ext}': self._fingerprint(f'{stem}.{ext}') for ext in ('MAC', 'MAD')}
        for suffix in ('NAVMESH.HKT', 'NAVMESH_H.HKT'):
            file = f'{donor}.{suffix}'
            inputs[file] = self.e6.fingerprint(file)
        return hashlib.sha256(json.dumps(inputs, sort_keys=True).encode()).hexdigest()
