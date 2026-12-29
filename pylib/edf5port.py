"""Earlier games' weapon data in EDF6's form: an EDF5 (weapon) or EDF4.1 (weapon41) weapon SGO (SGO v0x102, typed
values) -> an EDF6 DSGO weapon, and an EDF5 WEAPONTEXT row -> an EDF6 one. Read only; tools/make_edf5_weapons.py and
tools/make_edf41_weapons.py pick the weapons, tools/ported_weapons.py installs them.

What changes between the two games' copies of the same weapon (measured on every weapon both ship under the same SGO
name and the same parameters, docs/plans/edf5-weapons-plan.md):
  - every star curve, a 6-element list [base, ...], gains a 7th element: 1.0 when EDF5 stored the base as a float,
    0.0 when it stored an int (765 of 765 SGO curves, 847 of 847 text curves). DSGO keeps every number as a double,
    so EDF6 records there whether the value was whole. Only the fields in CURVES are curves: other 6-element lists
    (ShellCase's parameters, a few Ammo_CustomParameter entries) stay 6 long in EDF6.
  - the MAB block in animation_model[2] is laid out with offsets relative to their records (header 0x08 = 0x83, every
    one of EDF6's 2487 blocks) instead of EDF5's absolute ones (0x03): pylib/mab_legacy.py.
  - an empty SecondaryFire_Parameter becomes [0.0] (none of EDF6's 1833 weapon files has an empty one, 929 of EDF5's
    do).
  - EDF6 adds name.sc (simplified Chinese) next to EDF5's name.ja / en / cn / kr.
Weapon_Sub (the class EDF6 uses for everything in a support or vehicle slot; EDF5 used Weapon_BasicShoot there): the
class name and custom_parameter from a list to EDF6's named form, which comes from an EDF6 weapon of the same category
(to_sub).
Checked against the developers' own conversions (the EDF5 weapons EDF6 ships but never lists, tools/ported_weapons.py
'edf6'): converting EDF5's copy gives EDF6's field for field (the Light Truck's Weapon_Sub all 70), but for the fields
they rebalanced.
"""
from __future__ import annotations

import collections
import copy
import struct

import dsgo
import mab_legacy
import sgo
from dsgo import Blob, Node

# Star curves, by top-level key; the int is the index of the curve inside the field when the field holds it as its
# first element (EnergyChargeRequire = [curve, ...]).
CURVES: dict[str, int | None] = {
    'AmmoCount': None, 'AmmoDamage': None, 'AmmoExplosion': None, 'AmmoSpeed': None, 'FireAccuracy': None,
    'FireBurstInterval': None, 'FireCount': None, 'FireInterval': None, 'LockonRange': None, 'LockonTime': None,
    'ReloadTime': None, 'EnergyChargeRequire': 0, 'ExtPrams': 0,
}
SUB = 'Weapon_Sub'


class Unsupported(ValueError):
    """Something in the EDF5 file this conversion does not know how to carry over: the weapon is not built (its row
    waits as a placeholder, tools/ported_weapons.py)."""


def _number(v: object) -> bool:
    return isinstance(v, (int, sgo.Float)) and not isinstance(v, bool) or isinstance(v, float)


def is_curve(v: object) -> bool:
    return isinstance(v, list) and len(v) == 6 and all(_number(x) for x in v)


def flag(base: object) -> float:
    """The 7th element EDF6 gives a curve: whether EDF5 stored its base as a float."""
    return 1.0 if isinstance(base, (sgo.Float, float)) else 0.0


def _plain(v: object) -> object:
    """A typed scalar as plain JSON; a float its 4 stored bytes widened exactly (as to_value does, and as EDF6 stores
    them: 0.05 is 0.05000000074505806 there), not sgo.plain's rounding."""
    if isinstance(v, sgo.Float):
        return float(v.value)
    return sgo.plain(v) if not isinstance(v, (list, dict)) else v


def to_value(v: object) -> dsgo.Value:
    """A typed SGO value as a DSGO one: numbers become doubles (the float's 4 bytes widened exactly), lists Nodes, raw
    blocks Blobs (a MAB converted; any other block is Unsupported)."""
    if isinstance(v, bool):
        raise Unsupported('bool in an SGO')
    if isinstance(v, int):
        return float(v)
    if isinstance(v, sgo.Float):
        return float(v.value)
    if isinstance(v, float):
        return v
    if isinstance(v, str):
        return v
    if isinstance(v, bytes):
        if v[:4] == b'MAB\0':
            try:
                return Blob(mab_legacy.mab_from_edf5(v), 2)
            except (ValueError, struct.error) as e:   # a layout mab_legacy refuses: this weapon stays out
                raise Unsupported(f'MAB block: {e}') from e
        raise Unsupported(f'raw block {v[:4]!r} (only MAB blocks are converted)')
    if isinstance(v, list):
        return Node([to_value(x) for x in v])
    raise Unsupported(f'{type(v).__name__} in an SGO')


def curve(v: list) -> Node:
    """A 6-element EDF5 curve as EDF6's 7-element one."""
    out = to_value(v)
    assert isinstance(out, Node)
    out.items.append(flag(v[0]))
    return out


def weapon(members: dict[str, object], names: dict[str, str]) -> dsgo.Document:
    """An EDF5 weapon SGO's members (sgo.read(...)[1]) as an EDF6 DSGO document; `names` maps 'ja' / 'en' / 'cn' / 'kr'
    / 'sc' to the weapon's name (name.<lang> is rewritten from it, name.sc added)."""
    root = Node([])
    for key, value in members.items():
        if key in CURVES:
            root.set(key, _curve_field(value, CURVES[key]))
        elif key == 'SecondaryFire_Parameter' and value == []:
            root.set(key, Node([0.0]))
        else:
            root.set(key, to_value(value))
    for lang, name in names.items():
        root.set(f'name.{lang}', name)
    return dsgo.Document(root, [])


# What every EDF6 weapon has and an EDF4.1 weapon lacks: the value most EDF6 weapons have (1350 of 1564
# AmmoDamageReduce [1, 1]: no fall-off with range, which 4.1 has none of; 1486 of 1564 ExtPrams [1]).
EDF41_ADDED: dict[str, list[float]] = {'AmmoDamageReduce': [1.0, 1.0], 'ExtPrams': [1.0]}
# EDF4.1's fields EDF6 has no use for: 'name' (one list [ja, en, ja]; EDF6 has name.<lang>) and 'Range' (AmmoSpeed x
# AmmoAlive in every 4.1 weapon, which is how EDF5 and EDF6 get a weapon's range).
EDF41_DROPPED = ('name', 'Range')
# ReloadType: EDF4.1 has two (every 4.1 weapon SGO: 0 or 1), EDF6 four, and 4.1's 1 is not EDF6's 1. EDF6 reads it
# at EDF+0x693E8D (weapon +0x208): 0 / 3 reload the magazine by hand, 1 (cmp eax, edi=1 at 0x693EA4) counts
# +0xE68 down every frame (its texts: 「[自動]$0秒」, hand grenades, drones, the Whale's 105 mm), 2 takes the score
# gained since the last frame off it (0x693EAC..0x693F18; its texts: 「$0pt」, every vehicle request, bomber,
# Tempest). 4.1's 1 is the credit reload: all 150 of its Air Raider calls, each one's text 「リロード 900pt」 etc.
# Copied as it is, a 4.1 vehicle request recharged by itself on a timer (2026-10-19 user: 「会自动装填」).
RELOAD_TYPE41: dict[int, int] = {0: 0, 1: 2}


def reload_type41(value: object) -> int:
    """EDF6's ReloadType for EDF4.1's `value` (RELOAD_TYPE41); Unsupported for one 4.1 never wrote."""
    number = value.value if isinstance(value, sgo.Float) else value
    if isinstance(number, bool) or not isinstance(number, (int, float)) or number not in RELOAD_TYPE41:
        raise Unsupported(f'EDF4.1 ReloadType {value!r} has no EDF6 meaning')
    return RELOAD_TYPE41[int(number)]


def weapon41(members: dict[str, object], names: dict[str, str]) -> dsgo.Document:
    """An EDF4.1 weapon SGO's members as an EDF6 DSGO document: weapon()'s conversion (4.1 has no star curves, its
    numbers stay plain), without EDF41_DROPPED and with EDF41_ADDED. EnergyChargeRequire, one number in 4.1, is
    [curve, value] in every EDF6 weapon: [v, v] (the developers' own conversions of 4.1 weapons EDF6 ships turn -1
    into [-1, -1]; a Wing Diver weapon's 4.1 number is EDF5's curve base and value, Rapier 25 / [[25, ...], 25]; a
    plain number where a curve goes is a curve that does not grow, as EDF6's own plain AmmoCount etc.)."""
    members = dict(members)
    if 'ReloadType' in members:
        members['ReloadType'] = reload_type41(members['ReloadType'])
    energy = members.get('EnergyChargeRequire')
    if isinstance(energy, (int, float, sgo.Float)) and not isinstance(energy, bool):
        members['EnergyChargeRequire'] = [energy, energy]
    doc = weapon({k: v for k, v in members.items() if k not in EDF41_DROPPED}, names)
    for key, value in EDF41_ADDED.items():
        if key not in doc.root.names.values():
            doc.root.set(key, Node(list(value)))
    return doc


# How a weapon is held, a property of its model and of the soldier's animations, not of its numbers: the hand it is
# in, the soldier's animations for holding, aiming, switching to, reloading and recoiling (custom_parameter[0]).
HOLD = ('ModelConstraint', 'BaseAnimation', 'AimAnimation', 'ChangeAnimation', 'ReloadAnimation', 'custom_parameter')
HOLD_NAMES = ('BaseAnimation', 'AimAnimation', 'ChangeAnimation', 'ReloadAnimation', 'custom_parameter')


def _first_text(v: object) -> str | None:
    if isinstance(v, str):
        return v
    if isinstance(v, Node) and v.items and isinstance(v.items[0], str):
        return v.items[0]
    return None


def _key(v: object) -> object:
    if isinstance(v, Node):
        return tuple(_key(x) for x in v.items)
    if isinstance(v, Blob):
        return v.data
    return v


def _hold_field(r: Node, f: str, theirs: dsgo.Value) -> None:
    """Takes `theirs` for HOLD field `f` of the weapon `r`; of custom_parameter only its animation, element 0 of the
    list form (a Weapon_BasicShoot's [recoil animation, ...]: the rest, and a Weapon_Sub's named form, the call it makes,
    are the weapon's own)."""
    if f != 'custom_parameter':
        r.set(f, copy.deepcopy(theirs))
        return
    ours = r.get(f)
    if _first_text(ours) is not None and _first_text(theirs) is not None and not ours.names and not theirs.names:
        ours.items[0] = theirs.items[0]


def plays(f: str, name: str, states: set[str] | frozenset[str]) -> bool:
    """Does a soldier whose CAS has the animation states `states` (every player's: main, weapon, ...) play the HOLD
    name `name` of field `f`? The game builds the state names from it: BaseAnimation 'bag' is the main player's
    'bag_stand' / 'bag_walk_f' / ..., ChangeAnimation 'bag_change1' the weapon player's 'bag_change1_up' / '_down'; the
    aim, reload and recoil names (custom_parameter[0]) are states themselves (EDF6ENGINEER.CAS: 'bag_reload1',
    'bag_whole_recoil1'). '' plays nothing (EDF6's thrown sentry guns have no change / reload animation). Holds for every
    holding name of every EDF6 weapon of the Ranger, Wing Diver and Air Raider on their soldier's CAS, bar a few names
    in no player's states that the original already uses (the Weapon_Accessory 'none' cases, the Fencer's recoil
    names attach_recoil_shoulder and waist_recoil_H / M): `known` carries those, not this rule (2026-11-21).
    `states` is the union of the layers: which layer a recoil name must be in is the caller's to check
    (custom_parameter[2] 0 the weapon layer, else main)."""
    if name == '':
        return True
    if f == 'BaseAnimation':
        return f'{name}_stand' in states
    if f == 'ChangeAnimation':
        return f'{name}_up' in states or f'{name}_down' in states
    return name in states


def recoil_in_layer(cp: dsgo.Value, main: set[str] | frozenset[str], weapon: set[str] | frozenset[str]) -> bool | None:
    """A Weapon_BasicShoot's list-form custom_parameter [recoil animation, _, whole body, _]: is the recoil in the layer
    it asks for ('main' when element 2 is not 0, else 'weapon')? None when `cp` is not that form (named, short, '')."""
    if not isinstance(cp, Node) or cp.names or len(cp.items) < 3 or not isinstance(cp.items[0], str) or not cp.items[0]             or not isinstance(cp.items[2], (int, float)):
        return None
    return cp.items[0] in (main if cp.items[2] != 0 else weapon)


def hold_as(doc: dsgo.Document, peers: list[Node], template: Node, known: dict[str, set[str]],
            states: set[str] | frozenset[str] = frozenset()) -> None:
    """Hold the weapon `doc` as EDF6 holds its own (user 2026-10-10: a 4.1 weapon's hands look wrong in EDF6).
    EDF6 re-made the models it shares with 4.1 / EDF5 and their soldiers' animations: the developers' own weapons on a
    model name the hand, the holding animations and the MAB block (its muzzles, grips and IK, re-placed: 149 of the
    4.1 ports differ from a developer block on their model in the locator positions alone, by 1.5 on the median) the
    re-made model goes with; 4.1's name animations no EDF6 weapon uses (assault2, bag_*, throw_recoil2 / 3) and
    put 16 weapons in the right hand EDF6 holds them in the left.
      `peers` EDF6's weapons on this weapon's model; those of its class give the HOLD fields (the set most of them
              have), any whose locators include all of this weapon's give the MAB block (the most common such).
      without a peer of its class, a HOLD name no EDF6 weapon uses (`known`: per HOLD_NAMES field, the names EDF6's
              weapons use) and its soldier does not play (`states`, the animation states of the CAS of the soldier
              whose category the weapon is in; plays) takes `template`'s (the EDF6 weapon the port's row is built on, of
              its category). No EDF6 weapon uses the Air Raider's 'bag' set, but EDF6ENGINEER.CAS still has all of it
              (bag_stand, bag_walk_*, bag_change1_up / _down, bag_reload1, bag_whole_recoil1): EDF5's sentry guns are
              held and set down with it. Taking the template's there held a ZE-GUN as a rifle ('assault') and played
              the upper-body 'assault_recoil1' where the weapon asks for a whole-body recoil (custom_parameter[2] 2),
              which the main player has no state for (feedback #31, docs/feedback/feedback-2026-11-21-edf5-sentry.md).
    Nothing that is the weapon's own numbers (damage, rate, ammo, range ...) changes."""
    r = doc.root
    cls = r.get('xgs_scene_object_class')
    alike = [p for p in peers if p.get('xgs_scene_object_class') == cls]
    if alike:
        sets = collections.Counter(tuple(_key(p.get(f)) if f in p.names.values() else None for f in HOLD) for p in alike)
        best = sets.most_common(1)[0][0]
        donor = next(p for p in alike if tuple(_key(p.get(f)) if f in p.names.values() else None for f in HOLD) == best)
        for f in HOLD:
            if f in donor.names.values():
                _hold_field(r, f, donor.get(f))
    else:
        for f in HOLD_NAMES:
            if f not in r.names.values() or f not in template.names.values():
                continue
            name = _first_text(r.get(f))
            if name not in known.get(f, set()) and not (name is not None and plays(f, name, states)):
                _hold_field(r, f, template.get(f))
    if 'animation_model' not in r.names.values():
        return
    am = r.get('animation_model')
    block = am.items[2] if isinstance(am, Node) and len(am.items) > 2 else None
    if not isinstance(block, Blob):
        return
    try:
        ours = {loc for loc, _node in mab_legacy.mab_locator_nodes(block.data)}
    except (ValueError, struct.error):
        return   # fit_locators refuses it
    blocks = collections.Counter()
    for p in peers:
        theirs = p.get('animation_model').items[2]
        try:
            if ours <= {loc for loc, _node in mab_legacy.mab_locator_nodes(theirs.data)}:
                blocks[theirs.data] += 1
        except (ValueError, struct.error, AttributeError):
            continue
    if blocks:
        am.items[2] = Blob(blocks.most_common(1)[0][0], block.kind)


def fit_locators(doc: dsgo.Document, bones: list[tuple[str, int]], prefer: dict[str, str] | None = None) -> None:
    """Hang every locator of the weapon's MAB block (animation_model[2]: the muzzles of list 0, the grips and the rest
    of the other lists) on a bone its EDF6 model has; `bones` is that model's (name, parent) list.
    EDF.dll skips a muzzle whose node the model lacks and then takes every shot's muzzle as (shots % muzzles found):
    none found, the first shot divides by zero (0x69AA20, Weapon_BasicShoot's family; the crash 2026-10-10 on firing a
    4.1 Wing Diver weapon). EDF6 re-exported many models EDF4.1 / EDF5 share with it, the root bone 'mdl' renamed
    after the model (p_lazer_LAZR01: 4.1 ['mdl', 'p_lazer_LAZR01'], EDF6 ['p_lazer_LAZR01', 'polymesh']); the
    developers' own ports of those weapons hang every locator that was on it on the new root and change nothing else
    in the block (tools/selftest.py ported_weapon_locators_fit). So does this: a missing node becomes the node EDF6's
    own weapons on that model give a locator of that name (`prefer`: {record name: node}; the Hercules sniper's
    s_sniper_hercules01, a sibling of body in 4.1, is 'body' in all five of EDF6's), else the model's one root.
    Every locator of every EDF6 weapon names a bone of its model, and each model has one root (2026-10-10, every
    weapon file of Root.cpk). Unsupported when the block is not a MAB mab_legacy reads, has no muzzle, or a node is
    missing and neither a preferred bone nor a single root takes it."""
    if 'animation_model' not in doc.root.names.values():
        return
    am = doc.root.get('animation_model')
    block = am.items[2] if isinstance(am, Node) and len(am.items) > 2 else None
    if not isinstance(block, Blob) or block.data[:4] != b'MAB\0':
        raise Unsupported('animation_model has no MAB block')
    b = block.data
    try:
        mab_legacy.mab_layout(b)   # every offset and string checked before one is followed
    except (ValueError, struct.error) as e:
        raise Unsupported(f'MAB block: {e}') from e
    nlists = struct.unpack_from('<H', b, 0x0C)[0]
    head, records_end = struct.unpack_from('<II', b, 0x14)
    if not nlists or not struct.unpack_from('<H', b, head + 2)[0]:
        raise Unsupported('the MAB block has no muzzle')
    names = {name for name, _parent in bones}
    records = range(head + 8 * nlists, records_end, mab_legacy.RECORD)
    text = {r: (mab_legacy._text_at(b, r + struct.unpack_from('<i', b, r)[0]),
                mab_legacy._text_at(b, r + struct.unpack_from('<i', b, r + 4)[0])) for r in records}
    missing = [r for r, (_name, node) in text.items() if node not in names]
    if not missing:
        return
    roots = [name for name, parent in bones if parent == -1]
    moved: dict[int, str] = {}
    for r in missing:
        want = (prefer or {}).get(text[r][0])
        if want in names:
            moved[r + 4] = want
        elif len(roots) == 1:
            moved[r + 4] = roots[0]
        else:
            raise Unsupported(f'locator {text[r][0]!r} on {text[r][1]!r}, not in the model, which has no '
                              f'preferred bone for it and {len(roots)} root bones')
    try:
        am.items[2] = Blob(mab_legacy.mab_set_strings(b, moved), block.kind)
    except (ValueError, struct.error) as e:   # a layout mab_legacy refuses: this weapon stays out
        raise Unsupported(f'MAB block: {e}') from e


def _curve_field(value: object, at: int | None) -> dsgo.Value:
    """A CURVES field: its curve 7 long (the field itself, or its element `at`); a scalar or another shape as it is
    (EDF6 holds many of these fields as plain numbers too)."""
    if at is None:
        return curve(value) if is_curve(value) else to_value(value)   # type: ignore[arg-type]
    node = to_value(value)
    if isinstance(node, Node) and isinstance(value, list) and len(value) > at and is_curve(value[at]):
        node.items[at] = curve(value[at])
    return node


def to_sub(doc: dsgo.Document, template: Node) -> None:
    """Weapon_BasicShoot -> Weapon_Sub in place, the way EDF6 converted EDF5's vehicle calls and support units: the
    class and custom_parameter in EDF6's named form, the template's (an EDF6 Weapon_Sub
    of the same category) with EDF5's own animation (custom_parameter[0], unless the template plays the category's
    'vehicle_call') and animation speed (custom_parameter[3])."""
    r = doc.root
    if r.get('xgs_scene_object_class') != 'Weapon_BasicShoot':
        raise Unsupported(f"{r.get('xgs_scene_object_class')} -> {SUB}")
    old = r.get('custom_parameter')
    custom = copy.deepcopy(template.get('custom_parameter'))
    if not (isinstance(old, Node) and len(old.items) == 4 and isinstance(custom, Node) and custom.names):
        raise Unsupported('custom_parameter is not the [animation, ?, ?, speed] list EDF6 converted')
    if custom.get('animation') != 'vehicle_call':
        custom.set('animation', old.items[0])
    custom.set('animation_speed', float(old.items[3]))
    r.set('xgs_scene_object_class', SUB)
    r.set('custom_parameter', custom)


def text_value(v: object) -> object:
    """A WEAPONTEXT row's value (sgo.read typed) as plain JSON, its curves 7 long (the same rule as the SGO's)."""
    if is_curve(v):
        return [_plain(x) for x in v] + [flag(v[0])]   # type: ignore[index]
    if isinstance(v, list):
        return [text_value(x) for x in v]
    return _plain(v)


def json_node(v: object) -> dsgo.Value:
    """Plain JSON (text_value's) as a DSGO value."""
    if isinstance(v, list):
        return Node([json_node(x) for x in v])
    if isinstance(v, bool):
        raise Unsupported('bool')
    if isinstance(v, (int, float)):
        return float(v)
    if isinstance(v, str):
        return v
    raise Unsupported(f'{type(v).__name__} in a text row')


def app_paths(v: dsgo.Value) -> list[str]:
    """Every 'app:/...' resource path a converted weapon names."""
    if isinstance(v, str):
        return [v] if v.lower().startswith('app:/') else []
    if isinstance(v, Node):
        return [p for c in v.items for p in app_paths(c)]
    return []
