"""The Rune Blade's weapon rows (tools/zw_weapons.py, docs/newclass-re/runeblade-weapons-plan.md): every weapon of plan §2.2 /
§2.3 in its slot, the marks equal to src/runeblade_weapons_logic.h's and apart from every other registry's, the rows whose
run time is not in yet unowned, and, when Root.cpk is at hand, their SGOs and text rows built from the stock templates.
Plain asserts: python tests/runeblade_weapons_test.py"""
from pathlib import Path
import re
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'pylib'))
sys.path.insert(0, str(ROOT / 'tools'))
import call_weapons as cw  # noqa: E402
import gamedir  # noqa: E402
import zw_weapons as zw  # noqa: E402

checks = 0


def check(ok: bool, why: str) -> None:
    global checks
    checks += 1
    assert ok, why


# plan §2.2 / §2.3: five melee (500), three ranged (501), one support (502), beyond the none rows
RUNE = {'ZW_RuneSaber01': 500, 'ZW_RuneLance01': 500, 'ZW_RuneRing01': 500, 'ZW_RuneHammer01': 500, 'ZW_RuneIai01': 500,
        'ZW_RuneCarbine01': 501, 'ZW_RuneRevolver01': 501, 'ZW_RuneStars01': 501, 'ZW_EtherBeacon01': 502}
for rid, cat in RUNE.items():
    check(rid in zw.BY_ID and zw.BY_ID[rid].category == cat, f'{rid}: in category {cat}')
    w = zw.BY_ID[rid]
    check(set(w.text) == set(zw.LANGS) and all(n.strip() and d.strip() for n, d in w.text.values()), f'{rid}: 5 languages')
    check(not any('试作' in n or '試作' in n or 'Prototype' in n or '시제' in n for n, _ in w.text.values()),
          f'{rid}: no prototype name')
# R1 is the class default (src/soldier_classes*): owned; M1-M4 and R3 follow it (their run time is in: a new save owns
# them, an older one is given them by src/runeblade_melee.cpp GrantRuneBladeArms); M5 is the story's last mission's
# (acquire 0, GrantRuneBladeArms); the rows whose run time is not in yet: unowned
check(zw.BY_ID['ZW_RuneCarbine01'].acquire == 1.0 and zw.BY_ID['ZW_RuneRevolver01'].acquire == 1.0, 'R1 / R2 owned')
# R4's run time is in (src/runeblade_beacon.cpp: the barrage kind ether)
check(zw.BY_ID['ZW_EtherBeacon01'].acquire == 1.0, 'R4 Ether Barrage Beacon owned')
for rid in ('ZW_RuneSaber01', 'ZW_RuneLance01', 'ZW_RuneRing01', 'ZW_RuneHammer01', 'ZW_RuneStars01'):
    check(zw.BY_ID[rid].acquire == 1.0, f'{rid}: owned with R1')
for rid in ('ZW_RuneIai01',):
    check(zw.BY_ID[rid].acquire == zw.LOCKED == 0.0, f'{rid}: not owned by a new save')
melee = (ROOT / 'src' / 'runeblade_melee.cpp').read_text(encoding='utf-8')
grant = melee[melee.index('const wchar_t* const kFollowCarbine[]'):melee.index('namespace {', melee.index('int GrantRuneBladeArms('))]
for rid in ('ZW_RuneSaber01', 'ZW_RuneLance01', 'ZW_RuneRing01', 'ZW_RuneHammer01', 'ZW_RuneStars01', 'ZW_RuneIai01'):
    check(f'L"{rid}"' in grant, f'{rid}: granted to an older save / by progress')
check('kStoryMissions-1' in grant and 'ZW_RuneIai01' in grant, "M5: the story's last mission")
inc = (ROOT / 'src' / 'weapon_series.inc').read_text(encoding='utf-8')
for rid, w in ((r, zw.BY_ID[r]) for r in RUNE):
    m = re.search(r'\{L"%s",\d+,\d+,5,%d,\d+,\d+,\d+,(\d+),' % (rid, w.category), inc)
    check(m is not None, f'{rid}: in weapon_series.inc, class 5')
    check(bool(int(m.group(1)) & 2) == (w.acquire == 1.0), f'{rid}: the initial flag follows acquire')

# marks: the Python and C++ sides agree, unique, in the free range
logic = (ROOT / 'src' / 'runeblade_weapons_logic.h').read_text(encoding='utf-8')
base = int(re.search(r'kMarkBase=0x([0-9A-Fa-f]+)u', logic).group(1), 16)
check(base == zw.RUNE_MARK_BASE, 'mark base agrees')
enum = {k: int(v) for k, v in re.findall(r'^\s+(\w+)=(\d+),', logic, re.M) if k != 'none'}
check(enum == zw.RUNE_MARKS, f'marks agree: {enum} vs {zw.RUNE_MARKS}')
check(int(re.search(r'kMarks=(\d+);', logic).group(1)) == max(zw.RUNE_MARKS.values()) + 1, 'kMarks one past the last')
check(len(set(zw.RUNE_MARKS.values())) == len(zw.RUNE_MARKS), 'marks unique')
tuned_marks = [w.tune.mark for w in zw.WEAPONS if w.kind == 'tuned' and w.tune.mark]
check(len(tuned_marks) == len(set(tuned_marks)) and zw.RUNE_MARKS['carbine'] not in tuned_marks, 'one weapon a mark')
for n in zw.RUNE_MARKS.values():
    bits = struct.unpack('<I', struct.pack('<f', zw.rune_mark(n)))[0]
    check(bits & 0xFFFFF000 not in (0x3F800000, 0x3F801000) and bits not in (0x3F8F4A36, 0x3F8F4A37),
          'apart from the drones / barrages / Andryusha')
    check(1.0 < zw.rune_mark(n) < 1.001, 'hit radius as good as 1.0')

# the hand bone (zw.hold_on_body): the Fencer templates' suffixed 'arms' is no bone of the Ranger body, whose one weapon
# set has no suffix (0x68AF70); a weapon without that bone has weapon +0xE88 null and 0x68FD28 reads 0xB0 at the mission
# start (docs/feedback-1129-newclass-crash.md)
import dsgo  # noqa: E402


def _held(bone: str) -> dsgo.Node:
    root = dsgo.Node([])
    root.set('ModelConstraint', dsgo.Node([bone]))
    return root


for given, want in (('arms', 'arms_r'), ('arms_r', 'arms_r'), ('arms_l', 'arms_l')):
    root = _held(given)
    zw.hold_on_body(root)
    check(root.get('ModelConstraint').items == [want], f'{given} -> {want}')
for bad in ('armsFlip', 'backWeapon', 'te_r'):
    try:
        zw.hold_on_body(_held(bad))
        refused = False
    except ValueError:
        refused = True
    check(refused, f'{bad}: refused (no rule for it on the Ranger body)')
nothing = dsgo.Node([])
zw.hold_on_body(nothing)
check(nothing.items == [], 'a row without ModelConstraint (Weapon_Accessory) untouched')

# the backpack (F): a support-1 slot's weapon is fired by the backpack input only, which casts it to Weapon_Sub
# (0x5A1D70 / 0x59E6FD, docs/npc-backpack-re.md 2.1); a Weapon_Throw there never fires. The support flags here are
# the C++ class table's (src/soldier_classes_logic.h kClasses), and every tuned row of those categories takes its class
# from a stock Weapon_Sub (Tune.sub_from)
classes = (ROOT / 'src' / 'soldier_classes_logic.h').read_text(encoding='utf-8')
support = {int(c) for c, f in re.findall(r'\{L"ZW_Slot\w+",L"\w+",(\d+),\d+,(\d)\}', classes) if f == '1'}
check(support == set(zw.SUPPORT_CATEGORIES), f'support-1 categories {support} vs {set(zw.SUPPORT_CATEGORIES)}')
for w in zw.WEAPONS:
    if w.kind == 'tuned':
        check(bool(w.tune.sub_from) == (w.category in zw.SUPPORT_CATEGORIES),
              f'{w.id}: a backpack row is a Weapon_Sub (sub_from), a hand row is not')
check(zw.BY_ID['ZW_EtherBeacon01'].tune.sub_from == 'aWeapon338', "R4: the Ranger's own SmokeCandle request")
try:
    zw.build_sgo(zw.BY_ID['ZW_EtherBeacon01'], b'DSGO')
    refused = False
except ValueError:
    refused = True
check(refused, 'R4 without its Weapon_Sub SGO: refused')

# with the game: SGOs and text rows from the stock templates (CI has no game)
game_root = gamedir.find()
if game_root is None:
    print('runeblade_weapons: no game here, Root.cpk part skipped')
else:
    import make_zw_classes as zc  # noqa: E402
    import mdb  # noqa: E402
    # the bodies the new classes are built on: the player's (make_zw_classes.battle_sgo: the Ranger's battle SGO, its
    # model kept) and the support NPC's (make_zw_classes.NPC_TEMPLATE, which loads the Rune Blade's npc_second melee row).
    # Both have one weapon set without suffix: every weapon of class 4 / 5 hangs on one of their bones, the Fencer
    # templates' too
    def body_bones(rel: str) -> tuple[str, set[str]]:
        body = dsgo.parse(cw.stock(game_root, rel)).root
        check(dsgo.to_py(body.get('soldier_weapon_slot'))[0][3] == 0.0, f'{rel}: its weapon set has no suffix')
        arc, mdb_name = dsgo.to_py(body.get('animation_model'))[0][:2]
        rab = mdb.rab_read(cw.stock(game_root, 'OBJECT/' + arc.rsplit('/', 1)[1].upper()))
        md = mdb.mdb_read(next(f for f in rab.files if f.name.lower() == mdb_name.lower()).data)
        return mdb_name, {md.name_of(b.name) for b in md.bones}

    for rel in ('OBJECT/P505_RANGER.SGO', f'OBJECT/{zc.NPC_TEMPLATE}.SGO'):
        mdb_name, bones = body_bones(rel)
        check(set(zw.BODY_HANDS) <= bones, f'BODY_HANDS {zw.BODY_HANDS} on {mdb_name}')
        for w in zw.WEAPONS:
            sgo = dsgo.parse(zw.build_one(w, lambda rel: cw.stock(game_root, rel))).root
            try:
                hand = sgo.get('ModelConstraint').items[0]
            except KeyError:
                continue
            check(hand in bones, f'{w.id}: hangs on {hand!r}, no bone of {mdb_name} (weapon +0xE88 null, 0x68FD28)')
    table = dsgo.parse(cw.stock(game_root, 'WEAPON/WEAPONTABLE.SGO'))
    rows = cw._rows(table, 'WEAPON/WEAPONTABLE.SGO')
    ids = [r.items[0] for r in rows]
    texts = {lang: cw._rows(dsgo.parse(cw.stock(game_root, f'WEAPON/WEAPONTEXT.{lang}.SGO')), lang) for lang in zw.LANGS}
    for rid in RUNE:
        w = zw.BY_ID[rid]
        sgo = dsgo.parse(zw.build_one(w, lambda rel: cw.stock(game_root, rel))).root
        check(sgo.get('name.en') == w.text['EN'][0], f'{rid}: its name')
        want_class = 'Weapon_Sub' if w.category in zw.SUPPORT_CATEGORIES else None
        if want_class:
            check(sgo.get('xgs_scene_object_class') == want_class, f'{rid}: a backpack weapon is a Weapon_Sub')
            check(dsgo.to_py(sgo.get('custom_parameter')).get('animation') == 'vehicle_call',
                  f"{rid}: the Ranger's request motion (in the class's CAS, the Ranger's)")
            check(dsgo.to_py(sgo.get('Ammo_CustomParameter'))[3] == 0.0, f'{rid}: the howitzer barrage, not a delivery')
        if w.kind == 'tuned':
            for k, v in w.tune.params.items():
                got = dsgo.to_py(sgo.get(k))
                check(got == (list(v) if isinstance(v, (list, tuple)) else v), f'{rid}: {k} {got} != {v}')
            if w.tune.mark:
                check(sgo.get('AmmoHitSizeAdjust') == zw.rune_mark(w.tune.mark), f'{rid}: marked')
            if w.tune.color:
                check(dsgo.to_py(sgo.get('AmmoColor')) == list(w.tune.color), f'{rid}: colour')
        else:
            check(sgo.get('AmmoHitSizeAdjust') == zw.rune_mark(zw.RUNE_MARKS['carbine']), 'R1: marked')
        i = ids.index(w.template)
        trow = zw.table_row(rows[i], w)
        check(trow.items[0] == rid and trow.items[2] == float(w.category) and trow.items[5] == w.acquire, f'{rid}: row')
        for lang in zw.LANGS:
            tr = zw.text_row(texts[lang][i], w, lang)
            check(tr.items[0] == w.text[lang][0], f'{rid} {lang}: name')
            stats = w.tune.stats if w.kind == 'tuned' else zw.CARBINE_STATS
            for k in stats:
                line = tr.items[2].items[k]
                check(len(line.items) == 2 and '$' not in line.items[1], f'{rid} {lang} line {k}: {dsgo.to_py(line)}')
print(f'runeblade_weapons: {checks} checks passed')
