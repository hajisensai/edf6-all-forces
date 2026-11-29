"""The Dreadnought's three secondary-turret emplacements (pylib/emplacement_model.py: emp_mid, emp_short, emp_long) in
one generator, their models in one archive (#383 follow-up):

  Mods/OBJECT/EDF6VC_EMP.MRAB          the three models (edf6vc_emp_mid.mdb, edf6vc_emp_short.mdb, edf6vc_emp_long.mdb
                                       and their LODs), one copy of the Dreadnought hull's plating they all wear
                                       (pylib/texshare.py SHARED, OWN_MODELS)
  Mods/OBJECT/EDF6VC_EMP_<KIND>.SGO    each emplacement, drawing its own model from it; its collision, its optics
                                       animation and its two guns as tools/make_tracked_combat.py builds every V603 kind

Each kind is built and checked apart (make_tracked_combat.build: its archive as the tracked builder writes it, model
v603_flak.mdb), then the three archives are written as one and every SGO is redirected to it (texshare.apply). One
ledger owner and one build-cache group, OWNER: an install from before this tool (owners emp_mid / emp_short /
emp_long, one archive each) has those released (RETIRED_OWNERS), so their archives go.

Without the Dreadnought's model folder each kind's SGO is the stock V603_FLAK.SGO under its name, as before
(make_tracked_combat.model_missing); no archive is written then.

  python tools/make_emp.py [game dir]                  write / refresh
  python tools/make_emp.py [game dir] --out DIR        build and check only, the files written under DIR
  python tools/make_emp.py [game dir] --check          build and check in memory only
  python tools/make_emp.py [game dir] --remove         release them
"""
from __future__ import annotations

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), 'pylib'))

import ledger  # noqa: E402
import make_tracked_combat as tracked  # noqa: E402
import texshare  # noqa: E402
import vcobjects as vc  # noqa: E402

OWNER = 'emp'   # pylib/ledger.py, pylib/buildcache.py
KINDS = tracked.DREADNOUGHT_GUNS
SHARED_FILE = 'EDF6VC_EMP.MRAB'   # texshare.SHARED: what build writes for the three kinds' archives
RETIRED_OWNERS = KINDS            # each kind's own owner before this tool (tools/make_emp_<kind>.py)
assert texshare.SHARED[SHARED_FILE] == tuple(tracked.model_module(k).OUT_ARC for k in KINDS)


def build(root: str) -> dict[str, bytes]:
    """Every file this tool writes, {path under Mods: bytes}: each kind's (make_tracked_combat.build, checked), the
    three archives then merged into SHARED_FILE."""
    files: dict[str, bytes] = {}
    for kind in KINDS:
        own = tracked.build(root, kind)
        both = set(files) & set(own)
        if both:
            raise ValueError(f'{kind}: writes {sorted(both)}, another emplacement\'s too')
        files.update(own)
    if any(tracked.model_missing(kind) for kind in KINDS):
        return files   # the stock flak tank under each name (make_tracked_combat.build said so): no model to merge
    files = texshare.apply(files, SHARED_FILE)
    check(files)
    return files


def vehicle_sgo(game: vc.Game, kind: str) -> bytes:
    """`kind`'s SGO as this tool installs it before its LODs (testrange/gen.py ground_sgo): on SHARED_FILE."""
    return texshare.redirect(tracked.vehicle_sgo(game, kind), texshare.SHARED_IN)


def names() -> list[str]:
    """Every path under Mods build writes (with the model folder)."""
    out: list[str] = []
    for kind in KINDS:
        vehicle = vc.GROUND_VEHICLES[kind]
        out += [f'OBJECT/{vehicle.sgo}.SGO', f'OBJECT/{tracked.model_module(kind).OUT_ARC}', tracked.collision_path(kind),
                tracked.animation_path(kind), *(f'WEAPON/{p.rsplit("/", 1)[1].upper()}' for p in vehicle.weapons)]
    return texshare.names(out)


def check(files: dict[str, bytes]) -> None:
    """What build wrote: names() exactly, the merged archive's contract (texshare.problems: every SGO draws its own
    model from it, every texture its models name is in it, none twice)."""
    want = set(names())
    if set(files) != want:
        raise ValueError(f'emp: written {sorted(set(files) ^ want)} differs from names()')
    bad = texshare.problems(files)
    if bad:
        raise ValueError('emp: ' + '; '.join(bad))


def install(root: str, files: dict[str, bytes]) -> list[str]:
    """Writes `files` (build) as this tool's; what it wrote before and does not now is released, and so is every file
    the retired per-kind owners held (their own archives among them)."""
    led = ledger.Ledger(root)
    before = set(led.owned_by(OWNER))
    paths = [led.put(OWNER, rel, data) for rel, data in files.items()]
    led.release(OWNER, sorted(before - {ledger.key(rel) for rel in files}))
    for old in RETIRED_OWNERS:
        led.release(old)
    return paths


def remove(root: str) -> tuple[list[str], list[str]]:
    led = ledger.Ledger(root)
    deleted, kept = led.release(OWNER, sorted(set(led.owned_by(OWNER))), writer=True)
    for old in RETIRED_OWNERS:
        d, k = led.release(old, sorted(set(led.owned_by(old))), writer=True)
        deleted += d
        kept += k
    return deleted, kept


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
    if out:
        for rel, data in files.items():
            p = os.path.join(out, *rel.split('/'))
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, 'wb') as h:
                h.write(data)
            print('写入', p)
    elif '--check' in argv:
        print(f'emp: generated and checked {len(files)} files in memory')
    else:
        for path in install(root, files):
            print('写入', path)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
