"""The Arsenal Bird's drone bays and dock clear its airframe (src/jet_internal.h kArsenalCarrier; feedback
docs/feedback-2026-11-28-arsenal-bird.md 「无人机好像甚至放出的时候会顶到本地」): python tests/arsenal_bay_test.py, exit 1 on a
failure, 77 (skipped) with no game or no model pack (pylib/salvo_model.py: the Arsenal Bird and its M101 are made from it).

Its airframe is pylib/aircraft_collision.py's cells of its model, about the model's box centre (the vehicle's position,
from which src/jet_carrier.cpp BayAt measures `below`): every M101 let go at a bay (BayAt: the places in pairs, one each
side, pair n bayIn + n bayStep out along its span, `below` under it) has its whole box (its own model's cells' extents)
at least MARGIN under every cell of the carrier's across its chord over that bay, so none is born inside it; and the dock
(the point dockBelow under it, a drone docked within `dock` of it) lies all under its airframe's bottom too.
"""
from __future__ import annotations

import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, '..')
sys.path.insert(0, os.path.join(ROOT, 'pylib'))
import gamedir  # noqa: E402

MARGIN = 3.0   # m between an M101's top and the carrier's lowest cell over it: the carrier banks / pitches a little


def spec() -> dict[str, float]:
    with open(os.path.join(ROOT, 'src', 'jet_internal.h'), encoding='utf-8') as h:
        text = h.read()
    fields = re.search(r'struct CarrierSpec \{(.*?)\};', text, re.S).group(1)
    names = [n for decl in fields.split(';') if decl.strip()
             for n in re.sub(r'^\s*(int|float|bool)\s+', '', decl.strip()).split(',')]
    values = re.search(r'kArsenalCarrier\{([^}]*)\}', text).group(1).split(',')
    assert len(names) == len(values), (names, values)
    return {n.strip(): float(v.strip().rstrip('f')) if v.strip() not in ('true', 'false') else v.strip() == 'true'
            for n, v in zip(names, values)}


def main() -> int:
    s = spec()
    root = gamedir.find()
    import salvo_model
    if root is None or salvo_model.model_dir() is None:
        print('SKIP: no game or no Arsenal Bird model pack')
        return 77
    import aircraft_collision as ac
    import jet_models
    import vcobjects
    game = vcobjects.Game(root)

    def cells(key):   # noqa: ANN001, ANN202 - the model's collision cells, about its box centre
        centre = jet_models.model_box(game, key)[0]
        tris = list(ac.triangles(jet_models._model_of(game, key)))
        return [(tuple(lo[k] - centre[k] for k in range(3)), tuple(hi[k] - centre[k] for k in range(3)))
                for lo, hi in ac.mesh_cells(tris, *ac.grid_of(key))]

    carrier, drone = cells(jet_models.SALVO_FILE), cells(jet_models.M101_FILE)
    span = max(hi[0] for _, hi in drone)          # an M101's half span (it flies along the carrier's nose)
    top = max(hi[1] for _, hi in drone)           # its top over its centre
    bottom = min(lo[1] for lo, _ in carrier)      # the carrier's lowest point under its position
    failures = []
    places = int(s['places'])
    for i in range(places):
        out = (1.0 if i % 2 else -1.0) * (s['bayIn'] + (i // 2) * s['bayStep'])
        over = [lo[1] for lo, hi in carrier if lo[0] <= out + span and hi[0] >= out - span]
        lowest = min(over, default=float('inf'))
        clear = lowest - (top - s['below'])
        print(f'bay {i}: {out:+.0f} m out, the carrier\'s lowest cell over it {lowest:.2f} m, the M101\'s top '
              f'{top - s["below"]:.2f} m: {clear:.2f} m clear')
        if clear < MARGIN:
            failures.append(f'bay {i} ({out:+.0f} m out): {clear:.2f} m under the carrier, under {MARGIN} m')
    dock_top = -(s['dockBelow'] - s['dock']) + top
    print(f'dock: its highest {dock_top:.2f} m, the carrier\'s bottom {bottom:.2f} m')
    if bottom - dock_top < MARGIN:
        failures.append(f'dock reaches {dock_top:.2f} m, {bottom - dock_top:.2f} m under the carrier\'s bottom {bottom:.2f}')
    for f in failures:
        print('FAIL', f)
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
