"""Plan EDF4.1-only diffuse compatibility files; never write the game directory.

The caller verifies its registry hashes first, passes only private EDF4.1 models,
then writes the returned files under its existing ledger owner. Shared EDF5/6
models must be omitted. Rebuild from original registry bytes when disabled.
"""
from __future__ import annotations

import os
import hashlib
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
import edf41materials  # noqa: E402
import ledger  # noqa: E402
import mapcache  # noqa: E402
import modfiles  # noqa: E402
from modfiles import sha256, sha256_file  # noqa: E402

ALLOWED_OWNERS = frozenset(('edf41', 'edf41outfit', 'edf41maps', 'testrange', 'testrange_sub'))
needed_names = edf41materials.needed_names

# transform_models' result remembered by what it is a function of (pylib/mapcache.py): the model's name and bytes (its
# sha256), its code (the recipe of pylib/edf41materials.py's import closure: pylib/buildcache.py RECIPE_ONLY, shipped
# in the frozen installer's asset_recipes.json) and the environment (the native CMPL helper among it). The value is
# only the result's sha256: a later install takes the bytes from the file in Mods when it holds exactly those bytes
# (the install before wrote them), else converts again. 2026-12-02: converting the same 432 models again was a tenth
# of an unchanged reinstall.
MEMO = 'edf41materials'


class Converted:
    """transform_models through the memo, for the models of one Mods folder (`root6`: the game's)."""

    def __init__(self, root6: str) -> None:
        self.led = ledger.Ledger(root6)
        self.memo = mapcache.Memo(MEMO)
        self.ctx = mapcache.context(MEMO, module='edf41materials')
        self.stored = False

    @staticmethod
    def _name(rel: str) -> str:
        return ledger.key(rel).replace('/', '!')

    def _known(self, rel: str, in_sha: str) -> str | None:
        """The sha256 of transform_models(rel, bytes of `in_sha`) when the memo has it, else None."""
        got = self.memo.lookup(self._name(rel), self.ctx, mapcache.Recorder(lambda n: None, lambda n: in_sha))
        return got if isinstance(got, str) else None

    def _remember(self, rel: str, in_sha: str, out_sha: str) -> None:
        self.memo.store(self._name(rel), self.ctx, {ledger.key(rel): in_sha}, out_sha, trimmed=False)
        self.stored = True

    def sha(self, rel: str, data: bytes) -> str:
        """sha256(transform_models(rel, data)), from the memo when it has it."""
        in_sha = sha256(data)
        out_sha = self._known(rel, in_sha)
        if out_sha is None:
            out_sha = sha256(edf41materials.transform_models(rel, data))
            self._remember(rel, in_sha, out_sha)
        return out_sha

    def bytes(self, rel: str, data: bytes) -> bytes:
        """transform_models(rel, data): `data` when the memo says it is unchanged, the Mods file's bytes when the
        memo's result is what that file holds (hashed here, not trusted), else converted (and remembered)."""
        in_sha = sha256(data)
        out_sha = self._known(rel, in_sha)
        if out_sha == in_sha:
            return data
        if out_sha is not None:
            there = modfiles.read(self.led.disk(rel))
            if there is not None and sha256(there) == out_sha:
                return there
        out = edf41materials.transform_models(rel, data)
        self._remember(rel, in_sha, sha256(out))
        return out

    def close(self) -> None:
        """Trims the shared store once after the entries this object added (mapcache.Memo.store's `trimmed`)."""
        if self.stored:
            mapcache.trim(mapcache.folder(), mapcache.CAP_BYTES)
            self.stored = False


def apply(files: dict[str, bytes], root6: str, enabled: bool = True) -> dict[str, bytes]:
    """Return transformed files plus only the shaders they use, or originals.

    Existing aliases must be unchanged files owned solely by this EDF4.1 suite
    or its registered test-range consumers (which can outlive the writer),
    with exactly the planned bytes. Untracked files and user edits are refused.
    The caller's existing install lock protects the later ledger transaction.
    """
    if not enabled:
        return dict(files)
    converted = Converted(root6)
    in_shas = {rel: sha256(data) for rel, data in files.items()}
    batch_key = sha256(repr(sorted(in_shas.items())).encode('utf-8'))
    batch_ctx = {**converted.ctx, 'batch': batch_key}
    batch_hit = converted.memo.lookup('batch_' + batch_key[:16], batch_ctx, mapcache.Recorder(lambda _: None))
    names: set[str] | None = None
    out: dict[str, bytes] | None = None
    if isinstance(batch_hit, dict) and set(batch_hit.get('outs', ())) == set(files):
        out_shas: dict[str, str] = batch_hit['outs']
        names = set(batch_hit.get('names', ()))
        resolved: dict[str, bytes] = {}
        ok = True
        for rel, data in files.items():
            want = out_shas[rel]
            if want == in_shas[rel]:
                resolved[rel] = data
            else:
                there = modfiles.read(converted.led.disk(rel))
                if there is not None and sha256(there) == want:
                    resolved[rel] = there
                else:
                    ok = False
                    break
        if ok:
            out = resolved
    if out is None:
        names = needed_names(files)
        try:
            out = {rel: converted.bytes(rel, data) for rel, data in files.items()}
        finally:
            converted.close()
        converted.memo.store('batch_' + batch_key[:16], batch_ctx, {}, {
            'names': sorted(names),
            'outs': {rel: sha256(data) for rel, data in out.items()},
        }, trimmed=False)
    if not names:
        # no aliased shader, but a gold coat (pylib/goldcoat.py) still converts: it needs no shader of ours
        return out
    shaders = edf41materials.build_shaders(root6, names)
    led = converted.led
    for rel, data in shaders.items():
        if any(ledger.key(other) == rel and payload != data for other, payload in files.items()):
            raise ValueError(f'{rel}: alias conflicts with an input file')
        if os.path.exists(led.disk(rel)):
            owners = set(led.owners(rel))
            if (not owners or not owners <= ALLOWED_OWNERS or led.changed(rel) or
                    ledger.disk_sha(led.mods, led.disk(rel)) != hashlib.sha256(data).hexdigest()):
                raise ValueError(f'{rel}: another mod owns the shader alias or it was edited')
    out.update(shaders)
    return out
