"""The voxel buildings' acceptance (docs/plan-2026-12-22-voxel-buildings.md §11), one command, one launch, PASS / FAIL by itself:

  python tests/autopilot/voxel_run.py [--build DIR] [--peer LOG ...] [--dry]

As voxel_probe_run.py (queue, mount, muted, in the background, everything put back), but the real runtime (src/voxel_runtime.h) is
what is measured: a block ahead of the player and one ahead of a tank are first damaged on the roof, by a blast and by a round of the
game's own, and a house by the damage told straight to it: each way is a verdict of its own, and one that comes through opens for the
rest what another did not (so that they are the runtime's; rays at their walls on each tick of the takeover), then the person, the tank and rounds sent at the wall and at the hole
blown in it, 1000 rays held against VoxelRay, what falls watched every tick. Rounds, rockets, the person and the tank are sent at a falling block, at one just come down and at one that
has become a wall; rays of every layer at bodies of every layer; eight blocks let go face to face; the house behind a tunnel through
the first block looked at. Before the first damage, at the hole and at a fallen block, each from three distances, the scene's depth buffer is
read back and held against Havok's rays pixel by pixel; so are, whole and with a hole in each, a side, the roof and a corner of a block and
the walls and the pitched roof of a house turned by 30 degrees. Seen and not met is as much a FAIL as met and not seen. Then ten houses blown up in ten ticks before a fixed camera, without a frame rate cap; then the player flown
6 km out and put back, so that the origin moves and the damaged buildings are let go and taken up again; last a piece of a front is
brought down on the person, a piece that comes down with nobody near is looked for as rubble, and a blast beside a small house and one
far from every building are looked at for the marks they leave (photos acc-marks-*, somebody standing in the first). A frame of the ten
houses' that took long is put down to us unless the kernel's own word on both threads, asked every 4 ms (VXACC long), leaves too little
of it for us; the sha256 of the broken faces' pack made for this launch is printed (fracture.txt). The first verdict is `filter`: without the plugin's `VOXEL havok: world filter=1` the whole launch is
void. Next `self`: before anything is damaged the runtime asks each of its own steps by itself (src/voxel_selfcheck.h, VXSELF rows in
EDF6VehicleCrew.log), so that one launch names all that is wrong and not the first alone. No grass stands on the field: a blade before a
wall is drawn and never met. pylib/voxel_judge.py has the limits.

It needs of the runtime, beyond VoxelTotals and VoxelRay: one row in EDF6VehicleCrew.log each time a step is committed, a kept state is
taken up again, or the origin has moved, each saying which
  VOXEL ledger key=<building, hex> seq=<the last event's> hash=<HashOf of its grids, hex> why=commit|reload|origin
--peer: the EDF6VehicleCrew.log of another machine of the same room (repeat it for each): every shared state must have one hash.

What nothing here measures (voxel_judge.py NOT_HERE) is printed NODATA and counts neither way. Kept in build/voxel_run/.
Exit code: 0 when all that can be measured here passed and everything is put back, else 1.
"""
from __future__ import annotations

import _paths_autopilot  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import json
import os
import sys
from dataclasses import asdict

import bigworld_run as big  # noqa: E402
import gamedir  # noqa: E402
import live_place  # noqa: E402
import voxel_judge as judge  # noqa: E402
import voxel_probe_run as probe  # noqa: E402

# voxel_probe.cpp kAcceptField (its house: the one AccBeyond looks at), the rest of the ten houses AccTen blows up,
# the house that damage is told to straight (kWay), one turned, so that none of its walls lies along an axis (the acceptance's last), and the self-check's own block (kSelfField): what
# that fails to put back is in nobody else's way
FIELD = ((probe.BLOCK, 0, 25), (probe.BLOCK, 28, 31), *((probe.HOUSE, -90 + 20 * i, 90) for i in (5, 0, 1, 2, 3, 4, 6, 7, 8, 9)), (probe.HOUSE, 95, -30), (probe.HOUSE, 115, 90, 30.), (probe.BLOCK, -95, -30))
INI = (*(k for k in probe.INI if k != 'VoxelBuildings=0'), 'VoxelBuildings=1', 'FrameRateCap=-1')                 # a cap hides what a frame really took
STREAMED = 1 << 63                                    # src/voxel_types.h BuildingKey: a streamed prop's


def options(argv: list[str]) -> dict:
    rest, peers = [], []
    left = list(argv)
    while left:
        a = left.pop(0)
        if a == '--peer' and left:
            peers.append(left.pop(0))
        else:
            rest.append(a)
    if '--items' in rest:
        raise SystemExit('the acceptance is one whole')
    lost = [p for p in peers if not os.path.isfile(p)]
    if lost:
        raise SystemExit(f'no such log: {", ".join(lost)}')
    return {**probe.options(rest, __doc__), 'peers': peers}


def main(argv: list[str]) -> int:
    if any(a in ('-h', '--help') for a in argv):
        print(__doc__)
        return 0
    o = options(argv)
    keys = ','.join(f'{probe.prop_id(i) | STREAMED:x}' for i in (0, 1, len(FIELD) - 2, len(FIELD) - 1, len(FIELD) - 3))
    plan = probe.Plan(os.path.join(big.BUILD, 'voxel_run'), FIELD, False, f' mode=accept keys={keys}', probe.symbols(True), o['build'], INI, 1800)
    game = gamedir.find_or_dev()
    items = probe.ready(game, plan)
    if items is None:
        return 1
    if o['dry']:
        return 0
    if probe.running():
        return 1
    ended = probe.go(game, plan, items, 'voxel_run.py ' + ' '.join(argv))
    verdicts = judge.acceptance(ended.rows, plan.photos, probe.lines_of(plan.at('plugin.log')), [probe.lines_of(p) for p in o['peers']])
    with open(plan.at('verdict.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump([asdict(v) for v in verdicts], f, ensure_ascii=False, indent=1)
    print('\n'.join(v.line() for v in verdicts))
    code, last = judge.conclude(verdicts, bool(o['peers']), ended.broke, ended.left)
    print(last)
    return code


if __name__ == '__main__':
    sys.exit(live_place.run(lambda: main(sys.argv[1:]), __file__))
