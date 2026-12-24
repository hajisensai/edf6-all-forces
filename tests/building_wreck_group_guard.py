"""Source guard: everything of a building that comes down joins its one collision group (src/building_wreck_group_logic.h;
tests/building_wreck_group_test.cpp has the rule itself). One path left out is enough to throw storeys again: the pieces
of a path without the group meet the others' by the layer table.

    python tests/building_wreck_group_guard.py
"""
from __future__ import annotations

import re
import sys
from srcscan import body, code, read

failed: list[str] = []


def check(ok: object, what: str) -> None:
    print(('ok   ' if ok else 'FAIL ') + what)
    if not ok:
        failed.append(what)


structure, motion = code(read('src/building_structure_runtime.cpp')), code(read('src/building_motion_runtime.cpp'))
group = code(read('src/building_wreck_group.cpp'))
check(re.search(r'0x12C737.*?ModelGroup', group, re.S), "the CrashModel ctor's group call is ours")
check(re.search(r'0x131475.*?ModelPieceInfo', group, re.S), "each piece's filter info is ours")
check('kRegroupCalls[]={0x13763E,0x13AA4D,0x13AB00}' in group and 'Regrouped(' in body(group, 'std::uint32_t __fastcall ModelRegroup('),
      'the native linking or cutting loose a piece keeps it in the family')
check('queuedGroup=WreckGroupOf(record)' in body(structure, 'void __fastcall CrashRequest('), 'a request is marked with its building')
check('BuildingWreckQueue(dst,queuedGroup)' in body(structure, 'void* __fastcall CopyDebrisInit('), 'its queued copy carries the group')
spawn = body(structure, 'void* __fastcall SpawnDebris(')
check(0 <= spawn.find('BuildingWreckScope wreck(') < spawn.find('0x112010'), 'the CrashModel is built in that group')
check('InstallBuildingWreckGroups()' in structure, 'the hooks are installed with the collapse')
for name in ('bool DetachBuildingGroup(', 'bool ApplyBuildingPose('):
    check('JoinWreck(' in body(motion, name), f"{name[5:-1]}: the loose parts' bodies join (host / guest)")
check('BuildingWreckLeave(' in body(motion, 'void ResetBuildingMotion('), 'bodies put back stand in no group')
# The speeds the pieces start with are ours, in place of the native's (tests/building_collapse_motion_test.cpp).
check('SweepGroup(' in motion, 'falling groups of one building pass each other')
for name, value in (('DebrisSpin', 'activeMotion->Angular('), ('DebrisVelocity', 'activeMotion->Linear(')):
    check(value in body(structure, f'void __fastcall {name}('), f'{name}: ours in place of the stock start speed')
check('motion.Ours()' in spawn, 'a part at rest is ours too')
remove = body(structure, 'bool Remove(std::size_t id')
check('buildingblast::MotionOf(' in remove and 'moving || radius>0' in remove, "a loose part's own motion, a blasted one's push")
if failed:
    sys.exit(1)
