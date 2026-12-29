"""Source guard: everything of a building that goes whole joins one collision group (src/building_wreck_group_logic.h;
tests/building_wreck_group_test.cpp has the rule itself). One path left out is enough to throw its parts up: the pieces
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


structure = code(read('src/building_structure_runtime.cpp'))
group = code(read('src/building_wreck_group.cpp'))
check(re.search(r'0x12C737.*?ModelGroup', group, re.S), "the CrashModel ctor's group call is ours")
check(re.search(r'0x131475.*?ModelPieceInfo', group, re.S), "each piece's filter info is ours")
check('kRegroupCalls[]={0x13763E,0x13AA4D,0x13AB00}' in group and 'Regrouped(' in body(group, 'std::uint32_t __fastcall ModelRegroup('),
      'the native linking or cutting loose a piece keeps it in the family')
left = body(structure, 'void ReleaseLeft(')
check(0 <= left.find('goingGroup=NewBuildingWreck()') < left.find('image+kRelease') < left.find('goingGroup=outerGroup'),
      'what a building leaves is let go in one new group')
check('BuildingWreckQueue(dst,goingGroup)' in body(structure, 'void* __fastcall CopyDebrisInit('), 'its queued copy carries the group')
spawn = body(structure, 'void* __fastcall SpawnDebris(')
check(0 <= spawn.find('BuildingWreckScope wreck(') < spawn.find('0x112010'), 'the CrashModel is built in that group')
check('InstallBuildingWreckGroups()' in structure, 'the hooks are installed with it')
if failed:
    sys.exit(1)
