"""EDF4.1's vehicle requests and bomber calls as EDF6 weapons (plan P5).

    vehicle_call(members, template, vehicle) -> dsgo.Document   a 4.1 vehicle request (4.1 categories 36-39)
    bomber_call(members, template) -> dsgo.Document              a 4.1 bomber call (category 31, mode 2)
    VEHICLES: 4.1 vehicle SGO (lower case) -> the EDF6 vehicle it becomes; WEAPONS: 4.1 vehicle weapon -> EDF6's

A 4.1 vehicle request is a Weapon_Throw whose Ammo_CustomParameter is laid out as EDF6's own vehicle calls (Weapon_Sub)
lay theirs out: [0.05, 180, 120, 1, [transport, container, vehicle, settings], voices] (EDF6 eWeapon418); 4.1 drops
with Transporter401 (a class EDF6 no longer has), EDF6 and EDF5 with v508_transport / v509_transportbox. So the call
is the EDF6 template's (an EDF6 call of the same vehicle and category: its class, custom_parameter, transport and
voices; the 4.1 vehicle-named voices are not in EDF6's banks) with 4.1's own: its vehicle (VEHICLES), its settings
(the vehicle's armour and weapons, the weapons renamed by WEAPONS, a weapon EDF6 split into left / right twice) when
laid out for the actual object (406 retains its six original holders; 302 adds EDF6's fuel fields;
408 keeps its armour and original single gun, with the Car chassis' own drive block edf41bike.CAR_DRIVE),
and its use (AmmoCount, ReloadTime, ReloadType as EDF6 means it: edf5port.reload_type41, EnergyChargeRequire).
A 4.1 bomber call (Weapon_Throw smoke candle, mode 2) holds the bomber run in ACP[4] as EDF6's Weapon_RadioContact calls
hold theirs in ACP[2] ([Bomber401.sgo, count, interval, height, speed, ...], docs/re/mission-airstrike-re.md): the
template's call with 4.1's run and use.
Research: jobs/4bf89026/tmp/vehicles41/REPORT.md (2026-10-10).
"""
from __future__ import annotations

import copy

import dsgo
import edf5port
import sgo
from dsgo import Node

# 4.1 vehicle (lower case, as the calls name it) -> the installed vehicle. Originals use their own ported path.
VEHICLES: dict[str, str] = {
    'vehicle301_tank.sgo': 'vehicle301_tank.sgo',
    'vehicle301_tank_bulletgirls.sgo': 'vehicle301_tank_bulletgirls.sgo', 'vehicle301_tank_dczero.sgo': 'vehicle301_tank_dczero.sgo',
    'vehicle301_tank_dc55.sgo': 'vehicle301_tank_dc55.sgo', 'vehicle301_tank_edf2pv2.sgo': 'vehicle301_tank_edf2pv2.sgo',
    'vehicle301_tank_natsuiro.sgo': 'vehicle301_tank_natsuiro.sgo',
    'vehicle406_begaruta.sgo': 'vehicle406_begaruta.sgo', 'vehicle406_begaruta_red.sgo': 'vehicle406_begaruta_red.sgo',
    'vehicle406_begaruta_gold.sgo': 'vehicle406_begaruta_gold.sgo', 'vehicle406_begaruta_green.sgo': 'vehicle406_begaruta_green.sgo',
    'vehicle302_heli.sgo': 'vehicle302_heli.sgo',
    'vehicle408_motorbike.sgo': 'vehicle408_motorbike.sgo',
    # 4.1's Balam itself (2026-10-12, test site #12: 「巴拉姆模型依然是巴尔加」): EDF6's v515_retrobalam is the Barga
    # (its "Retro Balam"), another, smaller robot; the 4.1 Balam is ported whole, under its own name, by
    # tools/make_edf41_objects.py (edf41port/objects: the SGO, its model, CAS and SHKT; the same class, and the same
    # v_501_baram_Cannon01 turrets EDF6's Barga calls carry). The call is made from a Barga call (make_edf41_weapons.py
    # CallTemplates.FAMILY).
    'vehicle501_fortressrobo.sgo': 'vehicle501_fortressrobo.sgo',
    'vehicle403_tank.sgo': 'vehicle403_tank.sgo', 'vehicle402_rocket.sgo': 'vehicle402_rocket.sgo',
    'vehicle404_bigtank.sgo': 'vehicle404_bigtank.sgo', 'vehicle502_groundrobogold.sgo': 'vehicle502_groundrobogold.sgo',
}
# 4.1 vehicle weapon -> EDF6's (two: EDF6 split it into a left and a right one); [] none: the template's settings.
WEAPONS: dict[str, list[str]] = {
    'v_301tank_ai_cannon01.sgo': ['v_505_tank_ai_cannon01'],
    'v_301tank_cannon01.sgo': ['v_505tank_cannon01'], 'v_301tank_cannon02.sgo': ['v_505tank_cannon02'],
    'v_301tank_cannon02l.sgo': ['v_505tank_cannon02L'], 'v_301tank_cannon03.sgo': ['v_505tank_cannon03'],
    'v_301tank_cannon03l.sgo': ['v_505tank_cannon03L'], 'v_301tank_cannon04.sgo': ['v_505tank_cannon04'],
    'v_301tank_cannon04l.sgo': ['v_505tank_cannon04L'], 'v_301tank_drean_cannon.sgo': [],
    'v_406begaruta_cannon01.sgo': ['v_504begaruta_cannon01_l', 'v_504begaruta_cannon01_r'],
    'v_406begaruta_cannon02solid.sgo': ['v_504begaruta_cannon02Solid_l', 'v_504begaruta_cannon02Solid_r'],
    'v_406begaruta_flamethrower01.sgo': ['v_504begaruta_flamethrower01'],
    'v_406begaruta_gatling01.sgo': ['v_504begaruta_gatling01_l', 'v_504begaruta_gatling01_r'],
    'v_406begaruta_gatling02.sgo': ['v_504begaruta_gatling02_l', 'v_504begaruta_gatling02_r'],
    'v_406begaruta_longcannon015_r.sgo': ['v_504begaruta_longCannon015_r'],
    'v_406begaruta_longcannon01_l.sgo': ['v_504begaruta_longCannon01_l'],
    'v_406begaruta_longcannon01_r.sgo': ['v_504begaruta_longCannon01_r'],
    'v_406begaruta_longcannon02_l.sgo': ['v_504begaruta_longCannon02_l'],
    'v_406begaruta_longcannon02_r.sgo': ['v_504begaruta_longCannon02_r'],
    'v_406begaruta_longspreadcannon01_l.sgo': ['v_504begaruta_longSpreadCannon01_l'],
    'v_406begaruta_longspreadcannon01_r.sgo': ['v_504begaruta_longSpreadCannon01_r'],
    'v_406begaruta_missile01_l.sgo': ['v_504begaruta_missile01_l'],
    'v_406begaruta_missile01_r.sgo': ['v_504begaruta_missile01_r'],
    'v_406begaruta_rocket01.sgo': ['v_504begaruta_rocket01_l', 'v_504begaruta_rocket01_r'],
    'v_302heli_lasercannon01.sgo': ['edf41_v_302heli_lasercannon01_l', 'edf41_v_302heli_lasercannon01_r'],
    'v_302heli_gatling01.sgo': ['edf41_v_302heli_gatling01_l', 'edf41_v_302heli_gatling01_r'],
    'v_302heli_missile01.sgo': ['edf41_v_302heli_missile01'], 'v_302heli_napalm01.sgo': ['edf41_v_302heli_napalm01'],
    'v_408motorbike_gun.sgo': ['edf41_v_408motorbike_gun'],
}
USE = ('AmmoCount', 'ReloadTime', 'ReloadType', 'EnergyChargeRequire')


def leaf(path: str) -> str:
    return path.replace('\\', '/').rsplit('/', 1)[-1].lower()


def shape(v: object) -> object:
    """A value's layout: lists by length and element layout, a string / number as its kind."""
    if isinstance(v, Node):
        v = v.items
    if isinstance(v, list):
        return ('list', tuple(shape(x) for x in v))
    return 'str' if isinstance(v, str) else 'num'


def _is_row(v: object) -> bool:
    return isinstance(v, list) and bool(v) and isinstance(v[0], str) and leaf(v[0]).startswith('v_')


def _weapons(settings: object) -> object | None:
    """4.1's settings (plain values) with every list of vehicle-weapon rows ([weapon, ...]) renamed to EDF6's weapons
    (a weapon EDF6 split into left / right: a row each); None when one has no EDF6 counterpart."""
    if isinstance(settings, list) and settings and all(_is_row(x) for x in settings):
        rows = []
        for row in settings:
            names = WEAPONS.get(leaf(row[0]))
            if not names:
                return None
            rows += [[f'app:/weapon/{n}.sgo', *copy.deepcopy(row[1:])] for n in names]
        return rows
    if isinstance(settings, list):
        out = []
        for x in settings:
            y = _weapons(x)
            if y is None and x is not None and _contains_row(x):
                return None
            out.append(y if y is not None else copy.deepcopy(x))
        return out
    return settings


def _contains_row(v: object) -> bool:
    return _is_row(v) or (isinstance(v, list) and any(_contains_row(x) for x in v))


def _use(r: Node, members: dict) -> None:
    for k in USE:
        if k in members:
            v = members[k]
            if k == 'EnergyChargeRequire' and not isinstance(v, list):
                v = [v, v]   # edf5port.weapon41: one number in 4.1, [curve, value] in every EDF6 weapon
            if k == 'ReloadType':
                v = edf5port.reload_type41(v)   # 4.1's credit reload (1) is EDF6's 2; EDF6's 1 is a timer
            r.set(k, edf5port.to_value(v))


def vehicle_call(members: dict, template: Node, vehicle: str) -> dsgo.Document:
    """`members`: the 4.1 request's SGO members (sgo.read); `template`: the EDF6 call (DSGO root); `vehicle`: the
    EDF6 vehicle SGO (VEHICLES). edf5port.Unsupported when the 4.1 call is not a vehicle request laid out so."""
    acp = members.get('Ammo_CustomParameter')
    if not (isinstance(acp, list) and len(acp) > 4 and isinstance(acp[4], list) and len(acp[4]) > 3):
        raise edf5port.Unsupported('not a vehicle request')
    r = copy.deepcopy(template)
    tacp = r.get('Ammo_CustomParameter')
    drop = tacp.items[4]
    drop.items[2] = f'app:/Object/{vehicle}'
    settings = sgo.plain(acp[4][3]) if isinstance(acp[4][3], list) else None
    if leaf(vehicle).startswith('vehicle406_begaruta'):
        # The real 406 uses EDF6's retained VehicleBegaruta class and its six
        # original weapon holders. Expanding to the 504's eight loses the model
        # contract; retaining the template on a shape mismatch loses the loadout.
        if not isinstance(settings, list) or len(settings) != 6 or not isinstance(settings[4], list) or len(settings[4]) != 6:
            raise edf5port.Unsupported('not the six-holder 406 setup')
        drop.items[3] = edf5port.to_value(settings)
    else:
        mine = _weapons(settings) if settings is not None else None
        if leaf(vehicle) == 'vehicle408_motorbike.sgo':
            # This is the true three-wheel, two-seat CarBase adapter, not the
            # two-gun/fuel 503. Its one holder belongs to the separate gunner.
            if (not isinstance(mine, list) or len(mine) != 3 or not isinstance(mine[2], list)
                    or len(mine[2]) != 1):
                raise edf5port.Unsupported('not the single-gun 408 setup')
            import edf41bike
            # [1] is 4.1 VehicleBike's own four-number block, the SDL1 model's grip / top speed / torque; the object is a
            # Vehicle_Car, whose setup reads seven (edf41bike.CAR_DRIVE): the request carries this model's Car block
            # (edf41bike.car_drive). 4.1's armour [0] and gun [2] stay the call's: each model drops the one 408 object
            # with its own setup, as in 4.1.
            try:
                mine[1] = edf41bike.car_drive(mine[1])
            except ValueError as e:
                raise edf5port.Unsupported(str(e)) from e
            mine[2] = edf41bike.native_gun_rows(mine[2])
            drop.items[3] = edf5port.to_value(mine)
        elif leaf(vehicle) == 'vehicle302_heli.sgo':
            # EDF6 added a fuel block and a final fuel weapon. Keep those two
            # fields while carrying all 4.1 flight settings and rebased muzzles.
            full = drop.items[3]
            if (not isinstance(mine, list) or len(mine) != 3 or not isinstance(mine[2], list)
                    or not isinstance(full, Node) or len(full.items) != 4
                    or not isinstance(full.items[3], Node) or len(full.items[3].items) != 4):
                raise edf5port.Unsupported('not the 302 setup plus EDF6 fuel fields')
            full.items[0] = edf5port.to_value(mine[0])
            full.items[1] = edf5port.to_value(mine[1])
            guns = edf5port.to_value(mine[2])
            guns.items.append(copy.deepcopy(full.items[3].items[-1]))
            full.items[3] = guns
        elif mine is not None:
            converted = edf5port.to_value(mine)
            if shape(converted) == shape(drop.items[3]):
                drop.items[3] = converted
    _use(r, members)
    return dsgo.Document(r, [])


def bomber_call(members: dict, template: Node) -> dsgo.Document:
    """`members`: a 4.1 bomber call's SGO members; `template`: an EDF6 Weapon_RadioContact bomber call."""
    acp = members.get('Ammo_CustomParameter')
    if not (isinstance(acp, list) and len(acp) > 4 and isinstance(acp[4], list)):
        raise edf5port.Unsupported('not a bomber call')
    r = copy.deepcopy(template)
    tacp = r.get('Ammo_CustomParameter')
    run = edf5port.to_value(sgo.plain(acp[4]))
    if shape(run) != shape(tacp.items[2]):
        raise edf5port.Unsupported("the bomber run is not laid out as EDF6's")
    tacp.items[2] = run
    _use(r, members)
    return dsgo.Document(r, [])
