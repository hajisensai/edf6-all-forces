"""The mission's key holds end with the scene (src/map.cpp MapSceneOver, from src/mission.cpp ReleaseGroupHook).

2026-12-10: the map was open when the mission cleared; its hold (MapHoldsKeys) was only ever let go by the map's own
mission frames or the next MissionStart, so the HQ that came between had 整备 (armory.cpp ReadInput gives way to
MapHoldsKeys) and the stock HQ (room_ui.cpp) both deaf to every key. Every view MapHoldsKeys aggregates is reset where
group 2 is released. Source only, no game."""
from __future__ import annotations

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
import srcscan  # noqa: E402

checks = 0


def check(ok: object, why: str) -> None:
    global checks
    checks += 1
    if not ok:
        print('FAIL', why)
        sys.exit(1)


mapcpp = srcscan.read('src/map.cpp', ROOT)
holds = srcscan.function(mapcpp, 'MapHoldsKeys')
over = srcscan.function(mapcpp, 'MapSceneOver')
check(holds, 'map.cpp defines MapHoldsKeys')
check(over, 'map.cpp defines MapSceneOver')

# The map's own hold: ResetMapFor closes the map (Close lets holds and a drain go).
check(re.search(r'\bholds\.load\b', srcscan.code(holds)), "MapHoldsKeys reads the map's own hold")
check(srcscan.calls(over, 'ResetMapFor'), "MapSceneOver closes the map and lets its hold go")
close = srcscan.function(mapcpp, 'Close')
check(close and 'holds.store(false)' in srcscan.code(close), 'Close lets the hold go')
check(srcscan.calls(srcscan.function(mapcpp, 'ResetMapFor'), 'Close'), 'ResetMapFor closes the map')

# Every other holder MapHoldsKeys asks: its own module reset, at the scene's end.
others = sorted(set(re.findall(r'\b(\w+)HoldsKeys\s*\(', srcscan.code(holds))))
check(others, 'MapHoldsKeys aggregates the other views')
for name in others:
    check(srcscan.calls(over, f'Reset{name}'), f'MapSceneOver resets {name} (its {name}HoldsKeys hold)')

mission = srcscan.read('src/mission.cpp', ROOT)
hook = srcscan.function(mission, 'ReleaseGroupHook')
check(hook and srcscan.calls(hook, 'MapSceneOver'), 'mission.cpp ReleaseGroupHook ends the key holds')
check(srcscan.before(hook, 'kSceneGroup', 'MapSceneOver'), 'only for the scene group (2)')

print(f'map_scene_keys_guard: {checks} checks passed')
