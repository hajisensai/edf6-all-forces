"""The custom ground vehicle parts (pylib/ground_parts.py, docs/plans/feature-2026-12-01-ground-custom.md): the rules the plugin
shares (src/ground_loadout.h, src/support_loadout.h, tests/ground_loadout_test.cpp runs the same values through the C++
side), and, with the game, every request against Root.cpk's WEAPONTABLE and its own setup, and the vehicle file of every
stock request and of every hull under the top request built and checked against its hull.

  python tests/ground_parts_test.py
"""
from __future__ import annotations

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..'))
import gen_ground_parts  # noqa: E402
import ground_parts as gp  # noqa: E402

checks = 0


def check(ok: bool, why: str) -> None:
    global checks
    checks += 1
    if not ok:
        print(f'FAIL {why}')
        sys.exit(1)


def refused(text: str, family: str, says: str) -> bool:
    try:
        gp.parse(text.split(','), family)
    except gp.Invalid as e:
        return says in e.args[0]
    return False


# --- The generated table ---
with open(os.path.join(ROOT, 'src', 'ground_parts.inc'), encoding='utf-8', newline='') as f:
    check(f.read().replace('\r\n', '\n') == gen_ground_parts.render(),
          'src/ground_parts.inc is what tools/gen_ground_parts.py writes')

# --- The tables ---
for table in (gp.WEAPONS, gp.REQUESTS, gp.HULLS, gp.ENGINES):
    tokens = [x.token for x in table]
    check(len(set(tokens)) == len(tokens), f'unique tokens: {tokens[0]}..')
    check(all(t == t.upper() and t != gp.NONE and ',' not in t for t in tokens), 'tokens upper case, no separator')
    check(all(len(x.labels) == 4 and all(x.labels) for x in table), 'four labels each')
check(len(gp.REQUESTS) < 128 and len(gp.HULLS) < 32 and len(gp.ENGINES) < 32 and len(gp.WEAPONS) < 64,
      'every table fits its variant field (7 / 5 / 5 / 6 bits)')
check(all(x.family in gp.FAMILIES for x in (*gp.WEAPONS, *gp.HULLS, *gp.ENGINES)), 'every part of a family')
check(all(w.mount in gp.MOUNTS for w in gp.WEAPONS), 'every weapon of a mount')
check({gp.family_of(r) for r in gp.REQUESTS} == set(gp.FAMILIES), 'requests of both families')
check(all(h.engine in gp.ENGINE_BY and gp.ENGINE_BY[h.engine].family == h.family for h in gp.HULLS),
      'each hull\'s own engine is of its family')
check(all(len(h.slots) == len(h.accepts) == len(h.stock) == gp.SLOT_COUNT for h in gp.HULLS), 'four slots a hull')
check(all(bool(h.slots[s]) == bool(h.accepts[s]) for h in gp.HULLS for s in range(gp.SLOT_COUNT)),
      'a slot with rows takes mounts, one without takes none')
check(all(not any(h.slots) and not any(h.accepts) for h in gp.HULLS if h.plugin), 'a plugin hull\'s weapons are fixed')
check(all(h.stock[s] == gp.NONE or gp.fits(gp.WEAPON_BY[h.stock[s]], s, h)
          for h in gp.HULLS for s in range(gp.SLOT_COUNT) if not h.plugin), 'a hull\'s stock weapons fit it')
check(all(h.spec.mass_kg > 0 and h.spec.width_m > 0 and h.spec.height_m > 0 and h.spec.source for h in gp.HULLS),
      'every hull has a real mass, frontal area and source')
check(all(h.spec.top_kmh > 0 for h in gp.HULLS if h.family == 'vehicle'), 'every tracked hull a documented top speed')
check(all(e.power_kw > 0 and e.source for e in gp.ENGINES), 'every engine a rated power and source')
check(all(gp.cents(x.level) == round(x.level * 100) and abs(x.level * 100 - round(x.level * 100)) < 1e-4
          for x in (*gp.WEAPONS, *gp.HULLS, *gp.ENGINES, *gp.REQUESTS)), 'every level a whole number of hundredths')
pairs = [(r.vehicle, gp.f32(r.level)) for r in gp.REQUESTS]
check(len(set(pairs)) == len(pairs), 'no two requests share a vehicle and a level (the summon tells them apart so)')

# --- Every stock request: valid as it comes, its own weapons fit, round-trips ---
for r in gp.REQUESTS:
    g = gp.stock(r)
    gp.check(g, gp.family_of(r))
    h = gp.hull_of_request(r)
    check(all(t == gp.NONE or (h.slots[s] and gp.allowed(gp.WEAPON_BY[t], s, h, r)) for s, t in enumerate(r.slots)),
          f'{r.token}: its own weapons fit its hull and level')
    check(gp.of_variant(gp.variant(g), gp.family_of(r)) == g, f'{r.token}: variant round-trip')
    check(gp.parse(gp.format_ground(g).split(','), gp.family_of(r)) == g, f'{r.token}: text round-trip')
    check(gp.hull_allowed(h, r) and gp.engine_allowed(gp.ENGINE_BY[h.engine], r), f'{r.token}: its own hull and engine')
    other = next(f for f in gp.FAMILIES if f != gp.family_of(r))
    check(gp.of_variant(gp.variant(g), other) is None, f'{r.token}: not a loadout of the other family')

# --- The rules: the kinds kept apart, levels, slots ---
top = {f: max((r for r in gp.REQUESTS if gp.family_of(r) == f), key=lambda r: (r.level, r.token)) for f in gp.FAMILIES}
low = {f: min((r for r in gp.REQUESTS if gp.family_of(r) == f), key=lambda r: (r.level, r.token)) for f in gp.FAMILIES}
crawler_hull = next(h for h in gp.HULLS if h.family == 'crawler')
vehicle_hull = next(h for h in gp.HULLS if h.family == 'vehicle' and not h.plugin)
crawler_weapon = next(w for w in gp.WEAPONS if w.family == 'crawler')
vehicle_engine = next(e for e in gp.ENGINES if e.family == 'vehicle')
check(refused(f'{top["vehicle"].token},{crawler_hull.token},-,-,-,-,-', 'vehicle', '车体不是这一类'),
      'a crawler hull refused under a vehicle request')
check(refused(f'{top["crawler"].token},{vehicle_hull.token},-,-,-,-,-', 'crawler', '车体不是这一类'),
      'a vehicle hull refused under a crawler request')
check(refused(f'{top["vehicle"].token},-,{crawler_weapon.token},-,-,-,-', 'vehicle', '装不了'),
      'a crawler weapon refused on a vehicle')
check(refused(f'{top["crawler"].token},-,-,-,-,-,{vehicle_engine.token}', 'crawler', '引擎不是这一类'),
      'a vehicle engine refused in a crawler')
check(refused(f'{top["crawler"].token},-,-,-,-,-,-', 'vehicle', '请求不是这一类'), 'a crawler request refused under OWN_GROUND')
check(refused('NOPE,-,-,-,-,-,-', 'vehicle', '未知的载具请求'), 'an unknown request refused')
check(refused(f'{top["vehicle"].token},-,-,-,-,-', 'vehicle', '7 项'), 'six fields refused')
over = max((h for h in gp.HULLS if h.family == 'vehicle'), key=lambda h: h.level)
if gp.cents(over.level) > gp.cents(low['vehicle'].level):
    check(refused(f'{low["vehicle"].token},{over.token},-,-,-,-,-', 'vehicle', '等级高于'), 'a hull above the request refused')
g = gp.parse('MPACK_A_WEAPON072,TITAN,RAILGUN,MG,SUB_SMOOTHBORE,SIDE_MISSILE,MB873'.split(','), 'vehicle')
check(gp.variant(g) == 0x50000135539C7312 and gp.of_variant(gp.variant(g), 'vehicle') == g,
      'the worked example\'s variant (tests/ground_loadout_test.cpp decodes the same bits)')
check(gp.of_variant(gp.variant(g) | 1 << 41) is None, 'bits past kGroundVariantBits refused')
check(gp.of_variant(gp.variant(g) & ~gp.GROUND) is None, 'without the ground flag no ground loadout')
plugin = next(h for h in gp.HULLS if h.plugin)
check(all(not gp.fits(w, s, plugin) for w in gp.WEAPONS for s in range(gp.SLOT_COUNT)), 'a plugin hull takes no mounts')
# '-' as it comes: the request's own weapons on its own hull, the hull's stock weapons on another
r = top['vehicle']
check([gp.stock(r).weapon_in(s) for s in range(4)] == ['' if t == gp.NONE else t for t in r.slots],
      'own hull: the request\'s own weapons')
other = next(h for h in gp.HULLS if h.family == 'vehicle' and h is not gp.hull_of_request(r) and not h.plugin
             and gp.hull_allowed(h, r))
check([gp.Ground(r.token, other.token).weapon_in(s) for s in range(4)] == ['' if t == gp.NONE else t for t in other.stock],
      'another hull: its stock weapons')
check(gp.rows_of(gp.stock(r)) == [], '\'-\' slots keep their rows')

# --- With the game: the tables are Root.cpk's ---
try:
    import rootcpk
    game = rootcpk.default()
    game.read('WEAPON', 'WEAPONTABLE.SGO')
except Exception as e:   # no game (CI): the rules above stand
    print(f'ground_parts_test: no game ({e}); the tables not compared with Root.cpk')
    print(f'ground_parts_test: {checks} checks passed')
    sys.exit(0)

import sgo  # noqa: E402

table = {str(row[0]).upper(): row for row in sgo.load(data=game.read('WEAPON', 'WEAPONTABLE.SGO'))['table']}
for r in gp.REQUESTS:
    row = table.get(r.token)
    check(row is not None, f'{r.token} is a WEAPONTABLE row')
    check(str(row[1]).split('/')[-1].upper() == r.file, f'{r.token}: its file')
    check(gp.f32(row[4]) == gp.f32(r.level), f'{r.token}: its level {row[4]} == {r.level}')
    acp = sgo.load(data=game.read('WEAPON', r.file))['Ammo_CustomParameter']
    check(acp[4][2].split('/')[-1].upper() == r.vehicle, f'{r.token}: its container makes {r.vehicle}')
    setup, h = acp[4][3], gp.hull_of_request(r)
    for s, t in enumerate(r.slots):
        if t != gp.NONE:
            for side, at in h.slots[s]:
                check(str(setup[2][at][0]).lower() == gp.weapon_path(gp.WEAPON_BY[t], side).lower(),
                      f'{r.token} slot {s + 1} row {at}: {setup[2][at][0]} is {t}')
for h in gp.HULLS:
    if not h.plugin:
        for f in (h.file, *h.aliases):
            check(game.read('OBJECT', f)[:4] in (b'SGO\0', b'DSGO'), f'OBJECT/{f} in Root.cpk')
for w in gp.WEAPONS:
    for side in (('',) if w.single else ('l', 'r')):
        name = gp.weapon_path(w, side).split('/')[-1].upper()
        check(game.read('WEAPON', name)[:4] in (b'SGO\0', b'DSGO'), f'{w.token}: WEAPON/{name} in Root.cpk')

# Every stock request's vehicle file, and every hull (with each slot's top weapon) under its family's top request.
mods = os.path.join(game.root, 'Mods')   # a plugin hull's file is where its installer put it
read = gp.reader(game, mods if os.path.isdir(mods) else None)
built = 0
for r in gp.REQUESTS:
    g = gp.stock(r)
    gp.check_sgo(gp.ground_sgo(read, g), read('OBJECT', gp.hull_of_request(r).file), g)
    built += 1
for h in gp.HULLS:
    if h.plugin and read('OBJECT', h.file) is None:
        print(f'ground_parts_test: {h.file} not installed; its vehicle not built')
        continue
    r = top[h.family]
    weapons = tuple(max((w for w in gp.WEAPONS if gp.allowed(w, s, h, r)), key=lambda w: (w.level, w.token), default=None)
                    for s in range(gp.SLOT_COUNT))
    g = gp.Ground(r.token, h.token, tuple(w.token if w else '' for w in weapons))
    gp.check(g, h.family)
    gp.check_sgo(gp.ground_sgo(read, g), read('OBJECT', h.file), g)
    built += 1
check(built >= len(gp.REQUESTS) + len([h for h in gp.HULLS if not h.plugin]), f'{built} vehicle files built')
print(f'ground_parts_test: {checks} checks passed, {built} vehicle files built')
