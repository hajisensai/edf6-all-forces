"""The vehicle weapons' queued list is the scene group's (src/vehicle_weapons.h VehicleWeaponsSceneOver): cleared where
group 2 is released (src/mission.cpp ReleaseGroupHook), not by MissionStart's kMissionState reset, which runs after the
mission script's own preloads (src/script_preload.cpp). The behaviour is tests/vehicle_weapons_scene_test.cpp's; this
checks the wiring. Source only, no game."""
from __future__ import annotations

import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'pylib'))
import srcscan  # noqa: E402

checks = 0


def check(ok: object, why: str) -> None:
    global checks
    checks += 1
    if not ok:
        print('FAIL', why)
        sys.exit(1)


header = srcscan.read('src/vehicle_weapons.h', ROOT)
over = srcscan.function(header, 'VehicleWeaponsSceneOver')
reset = srcscan.function(header, 'ResetVehicleWeapons')
check(over and 'queued.count=0' in srcscan.code(over), 'VehicleWeaponsSceneOver clears the queued list')
check(reset and 'queued' not in srcscan.code(reset), 'ResetVehicleWeapons (kMissionState) leaves the queued list alone')
check(srcscan.callers(header, 'VehicleWeaponsSceneOver') == set(), 'vehicle_weapons.h itself does not clear the list')

mission = srcscan.read('src/mission.cpp', ROOT)
hook = srcscan.function(mission, 'ReleaseGroupHook')
check(hook and srcscan.calls(hook, 'VehicleWeaponsSceneOver'), 'mission.cpp ReleaseGroupHook clears the queued list')
check(srcscan.before(hook, 'kSceneGroup', 'VehicleWeaponsSceneOver'), 'only for the scene group (2)')
check(srcscan.callers(mission, 'VehicleWeaponsSceneOver') == {'ReleaseGroupHook'}, 'mission.cpp clears it nowhere else')

print(f'vehicle_weapons_scene_guard: {checks} checks passed')
