"""Vehicle shields (docs/plans/feature-vehicle-shield.md): which vehicles carry a shield, how much, and how it comes back.

A hit spends the shield first and the hull's durability only after it is gone (src/vehicle_shield.cpp patches the stock
damage sum, EDF.dll+0x54815F). The shield comes back after the vehicle has gone `delay_ms` without a hit, `regen` points a
second, up to `shield`. tools/gen_vehicle_shields.py writes src/vehicle_shields.inc from here.

A row names a vehicle by its X-Morph unit key (pylib/xm_units.py); its body SGOs (the called one EDF6VC_<F>.SGO and the
test range's EDF6TR_<F>_MISSION.SGO) are what the plugin matches a live vehicle by.

    SHIELDS            the rows
    sgo_names(row)     the body SGO file names a row's vehicle comes as
"""
from __future__ import annotations

from dataclasses import dataclass

import xm_units


@dataclass(frozen=True)
class Shield:
    unit: str        # pylib/xm_units.py key
    shield: float    # the full shield, in durability points
    delay_ms: int    # how long without a hit before it comes back
    regen: float     # points a second while it comes back
    # The dome over the friends round it (the Tortuga's: its entity's shield/medium_shield_generator_shield, an
    # is_shield object with max_health 2000, its mesh 32.3 m across; broken it stays broken). 0: no dome.
    dome_radius: float = 0.0   # metres
    dome_pool: float = 0.0     # the dome's own durability, shared by everyone inside


# The X-Morph units the original gives a shield (docs/notes/xmorph-names.md): the advanced tank's own shield, and the Tortuga's
# (its dome over nearby ground units is the dome_* columns, not this vehicle shield). Half the hull again, so a shielded
# tank shrugs off a few hits and then is an ordinary tank until it gets a breather. The Tortuga's dome: radius 32 m (the
# shield mesh's bounds in 00_win32_data.zip meshes/shield/medium_shield_generator_shield.mesh: x, y +-32.3, z 0..23.1),
# one pool of durability for everyone inside; the original's 2000 is X-Morph scale (its units have 100..250), EDF's hits
# are an order bigger, so the pool is 8000 (twice the Tortuga's hull). Broken it stays broken, as the original's lua
# (medium_shield_generator.lua OnShieldDestroyed: the generator smokes, the dome never returns).
SHIELDS: tuple[Shield, ...] = (
    Shield('xm_medium_tank_advanced', shield=2500.0, delay_ms=5000, regen=250.0),
    Shield('xm_medium_shield_generator', shield=3000.0, delay_ms=4000, regen=300.0, dome_radius=32.0, dome_pool=8000.0),
)


def sgo_names(row: Shield) -> list[str]:
    f = xm_units.folder(row.unit).upper()
    return [f'EDF6VC_{f}.SGO', f'EDF6TR_{f}_MISSION.SGO']


def check() -> None:
    seen: set[str] = set()
    for row in SHIELDS:
        assert row.unit in xm_units.UNITS, row.unit
        assert xm_units.UNITS[row.unit].status == 'ported', row.unit
        assert row.shield > 0 and row.regen >= 0 and row.delay_ms >= 0, row
        assert (row.dome_radius > 0) == (row.dome_pool > 0) and row.dome_radius <= 100.0, row
        for name in sgo_names(row):
            assert name not in seen, name
            seen.add(name)
