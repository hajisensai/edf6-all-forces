"""SGO contract of the two dedicated player aircraft.

The factory is independent of the source used for the model and parts. The
mission and call-in setups keep the same marks, including on range variants,
the Steel Tide private copies and a player's rebuilt weapon loadouts.
"""
from __future__ import annotations

import sgo

FACTORY = 'EDF6VC_FixedWing'
LEGACY = 'Vehicle506_Helicopter'
CLASS_KEY = 'xgs_scene_object_class'
MARKS = {'edf6tr_pjet_fighter_mission': 7201.0, 'edf6tr_pjet_strike_mission': 7202.0}
LOADOUTS = {'PFIGHTER': MARKS['edf6tr_pjet_fighter_mission'], 'PSTRIKE': MARKS['edf6tr_pjet_strike_mission']}


def assign(members: dict, mark: float) -> None:
    """Accept the matching legacy recipe or a rebuilt copy. Change only its factory."""
    if mark not in MARKS.values() or members.get(CLASS_KEY) not in (LEGACY, FACTORY):
        raise ValueError(f'unsupported player aircraft {mark} / {members.get(CLASS_KEY)}')
    for key in ('mission_setup', 'vehicle_setup'):
        try:
            actual = sgo.plain(members[key][1][0])
        except (KeyError, IndexError, TypeError) as exc:
            raise ValueError(f'{mark} lacks {key}[1][0]') from exc
        if actual != mark:
            raise ValueError(f'{key}[1][0] is {actual}, expected {mark}')
    members[CLASS_KEY] = FACTORY
