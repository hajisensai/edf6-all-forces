"""The Vehicler's vehicles (docs/newclass-re/vehicler-plan.md §1.2, §5 M1; pylib/zw_vehicles.py, tools/make_zw_vehicles.py,
tools/gen_zw_vehicles.py): every vehicle row has its vehicle and the other way round, the generated src/zw_vehicles.inc
is current, the files' ledger lifecycle, the Gyrojet's final numbers, and, when Root.cpk is at hand, the built SGOs:
mission_setup == vehicle_setup, class / seats / vtable as the table says, each gun found by the vehicle-weapon scan, the
envelope covering the stock model's bounds. Plain asserts: python tests/zw_vehicles_test.py"""
from pathlib import Path
import os
import re
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'pylib'))
sys.path.insert(0, str(ROOT / 'tools'))
import gamedir  # noqa: E402
import gen_vehicle_weapons  # noqa: E402
import gen_zw_vehicles  # noqa: E402
import ledger  # noqa: E402
import make_zw_vehicles as mzv  # noqa: E402
import zw_vehicles as zv  # noqa: E402
import zw_weapons as zw  # noqa: E402

checks = 0


def check(ok: bool, why: str) -> None:
    global checks
    checks += 1
    assert ok, why


# rows <-> vehicles: each vehicle row (category 400, aSupportNone, its texts) names its vehicle, in the registry's order
rows = [w for w in zw.WEAPONS if w.kind == 'vehicle']
check([w.id for w in rows] == ['ZW_V1_HSTVL', 'ZW_V2_M247', 'ZW_V3_MBT70', 'ZW_V4_OBJ279', 'ZW_V5_OBJ760', 'ZW_V6_AH56',
                               'ZW_V7_1K17', 'ZW_V8_TV8', 'ZW_V9_VZ9'], 'vehicle rows, in order')
check([w.vehicle for w in rows] == [v.row for v in zv.VEHICLES] == [w.id for w in rows], 'row -> vehicle')
for w in rows:
    check(w.category == 400 and w.template == zw.NONE_TEMPLATE and set(w.text) == set(zw.LANGS), f'{w.id}: a V row')
    check((w.acquire == zw.ACQUIRE) == (zv.BY_ROW[w.vehicle].unlock == 'start'), f'{w.id}: owned by a new save only when a start vehicle')
check(all(w.acquire == zw.ACQUIRE for w in zw.WEAPONS if w.kind not in ('vehicle', 'tuned')),
      'only later vehicles and the Rune Blade rows still without their run time are not owned at the start')
check(zw.BY_ID['ZW_VehicleNone'].kind == 'none', 'ZW_VehicleNone stays: on foot')
check(all(w.vehicle == '' for w in zw.WEAPONS if w.kind != 'vehicle'), 'only vehicle rows name a vehicle')
check(zw.RELEASED['vehicler stage 2 (2026-11-28)'][0] == 8 <= len(zw.IDS), 'stage 2 released at 8 rows, later ones after')
check(zw.RELEASED['vehicler stage 4 (2026-11-28)'][0] == 22 == len(zw.IDS), 'stage 4 (V4..V9) released at 22 rows')
check(zw.IDS[16:22] == tuple(w.id for w in rows[3:]), 'V4..V9 appended after the Rune Blade rows')

# the registry: class known, guns one per stock weapon, files once each, the V3 todo kept, placeholders marked
check(mzv.OWNER in ledger.OWNERS, 'zwvehicle is a ledger owner')
for v in zv.VEHICLES:
    check(v.cls in zv.CLASS_VTABLES and v.seats >= 1 and all(x > 0 for x in v.envelope), f'{v.row}: spec')
    check(v.state == ('model' if v.model else 'placeholder') and (not v.model or v.model in zv.MODEL_KINDS),
          f'{v.row}: its own model (V1..V3) or its stock hull, marked')
    check(not v.model or (v.stock == 'V603_FLAK' and v.cls == 'Vehicle603_Flak' and len(v.guns) == 2),
          f'{v.row}: a model vehicle is the stock V603 with its two holders')
    check(not v.alternate or len(v.guns) == 2, f'{v.row}: an alternating pair')
    check(v.logistics_cost > 0 and v.durability > 0 and (v.speed == v.force == 0 if v.flying else v.speed > 0),
          f'{v.row}: numbers (a flying hull keeps its stock flight)')
    check(v.unlock in zv.UNLOCKS and v.behavior in zv.BEHAVIORS and all(g.cls in zv.GUN_CLASSES for g in v.guns),
          f'{v.row}: unlock / behaviour / gun classes known')
    check(v.curve in zv.CURVES, f'{v.row}: a firepower curve the plugin has')
    check(0 < v.logistics_cost <= zv.LOGISTICS_GAUGE, f'{v.row}: its price fits the gauge')
gauge = re.search(r'kZwLogisticsGauge=(\d+)u', (ROOT / 'src' / 'zw_vehicle_catalog.h').read_text(encoding='utf-8'))
check(gauge is not None and int(gauge.group(1)) == zv.LOGISTICS_GAUGE, 'the plugin gauge is the registry one')
check(any('液压' in t for t in zv.BY_ROW['ZW_V3_MBT70'].todo), 'V3: hydraulic suspension left as todo')
check(all(g.values['LockonTargetType'] == zv.MARK_AIR for g in zv.BY_ROW['ZW_V2_M247'].guns), 'V2: radar air mark')
start = [v for v in zv.VEHICLES if v.unlock == 'start']
check([v.row for v in start] == ['ZW_V1_HSTVL', 'ZW_V2_M247', 'ZW_V3_MBT70'], 'V1..V3 at the start')
check(zv.BY_ROW['ZW_V1_HSTVL'].speed > max(v.speed for v in start if v.row != 'ZW_V1_HSTVL'), 'V1 fastest at the start')
check(zv.BY_ROW['ZW_V5_OBJ760'].speed == max(v.speed for v in zv.VEHICLES), 'V5 the hovercraft fastest')
check([v.unlock for v in zv.VEHICLES[3:]] == ['mid', 'mid', 'mid', 'late', 'late', 'final'], 'V4..V9 unlock stages')
check([v.row for v in zv.VEHICLES if v.capture] == ['ZW_V4_OBJ279'], 'V4 alone can be captured')
check(zv.BY_ROW['ZW_V7_1K17'].behavior == 'heat' and zv.BY_ROW['ZW_V8_TV8'].behavior == 'fallout', 'V7 heat, V8 fallout')
check(zv.BY_ROW['ZW_V5_OBJ760'].behavior == 'skim' and zv.BY_ROW['ZW_V9_VZ9'].behavior == 'saucer', 'V5 skim, V9 saucer')
check([v.row for v in zv.VEHICLES if v.ride] == ['ZW_V5_OBJ760'] and zv.BY_ROW['ZW_V5_OBJ760'].ride == zv.V5_RIDE and
      zv.V5_RIDE[0] > 0.6 and zv.V5_RIDE[1] > 0.0, 'only V5 rides on its cushion: higher, with travel')
check(zv.BY_ROW['ZW_V6_AH56'].flying and zv.BY_ROW['ZW_V9_VZ9'].flying, 'V6 / V9 fly')
check(zv.BY_ROW['ZW_V4_OBJ279'].durability > zv.BY_ROW['ZW_V3_MBT70'].durability
      and zv.BY_ROW['ZW_V4_OBJ279'].logistics_cost == zv.LOGISTICS_GAUGE == zv.BY_ROW['ZW_V8_TV8'].logistics_cost,
      'the later 279 / TV-8 heavier and at a full gauge')
for v in zv.VEHICLES[3:]:
    check(any(('尚未' in t or '要' in t or '真模型' in t or '代替' in t) for t in v.todo), f'{v.row}: its gaps listed')
check(len(zv.files()) == len(set(zv.files())), 'files once each')
check([v.model for v in zv.VEHICLES[:3]] == list(zv.MODEL_KINDS), 'V1..V3 are the model vehicles')
twins = zv.twin_barrels(10)
check(twins == [(g.file.upper() + '.SGO', 10 + i // 2) for i, g in
                enumerate(g for v in zv.VEHICLES if v.alternate for g in v.guns)], 'twin barrels: a pair each')
stores = (ROOT / 'src' / 'stores.inc').read_text(encoding='utf-8')
check(all(f'L"{f}",' in stores for f, _ in twins), 'the alternate guns are in kTwinBarrels (tools/gen_stores.py)')

# the generated table is current and says the registry
check(gen_zw_vehicles.render() == (ROOT / 'src' / 'zw_vehicles.inc').read_text(encoding='utf-8').replace('\r\n', '\n'),
      'src/zw_vehicles.inc is current (python tools/gen_zw_vehicles.py)')
inc = gen_zw_vehicles.render()
for v in zv.VEHICLES:
    check(f'L"{v.row}",L"{v.path}",L"{v.sgo.upper()}.SGO",0x{v.vtable:X}u,{v.seats}u' in inc, f'{v.row}: in the table')

# the Gyrojet's final numbers: six single shots, a round that speeds up (accel > 0) to about 280 m
check(zw.GYROJET['AmmoCount'] == 6.0 and zw.GYROJET_CUSTOM[3] > 0, 'gyrojet: 6 rounds, accelerating')
check(250.0 <= zw.gyrojet_range() <= 300.0, f'gyrojet range {zw.gyrojet_range():.0f} m')
check(not any('（试作型）' in w.text['SC'][0] for w in zw.WEAPONS if w.id == 'ZW_Gyrojet01'), 'gyrojet: final name')

# ledger lifecycle in a scratch game dir: write, refresh with one fewer (released), remove
with tempfile.TemporaryDirectory(prefix='edf6vc-zwv-') as game:
    files = {rel: f'fake {rel}'.encode() for rel in zv.files()}
    written = mzv.install(game, files)
    check(len(written) == len(files) and all(os.path.isfile(p) for p in written), 'install writes every file')
    dropped = zv.files()[-1]
    again = mzv.install(game, {k: b for k, b in files.items() if k != dropped})
    check(not again and not os.path.exists(written[-1]), 'refresh rewrites nothing unchanged and releases what it no longer writes')
    deleted, kept = mzv.remove(game)
    check(len(deleted) == len(files) - 1 and not kept and not any(os.path.exists(p) for p in written), 'remove all')

game_root = gamedir.find()
if game_root is None:
    print('zw_vehicles: no game here, Root.cpk part skipped')
else:
    import dsgo  # noqa: E402
    import jet_models  # noqa: E402
    import rootcpk  # noqa: E402
    import sgo  # noqa: E402
    from mdb import mdb_read, rab_read  # noqa: E402
    built = mzv.build(game_root)
    check(list(built) == zv.files(), 'build writes every registered file')
    game = rootcpk.Game(game_root)
    for v in zv.VEHICLES:
        m = sgo.load(data=built[v.rel])
        check(m['xgs_scene_object_class'] == v.cls and zv.CLASS_VTABLES[m['xgs_scene_object_class']] == v.vtable,
              f'{v.row}: class / vtable')
        check(len(m['vehicle_riding_position']) == v.seats, f'{v.row}: seats')
        check(m['mission_setup'] == m['vehicle_setup'], f'{v.row}: mission_setup == vehicle_setup')
        setup = m['vehicle_setup']
        stock_setup = sgo.load(data=game.read('OBJECT', f'{v.stock.upper()}.SGO'))['vehicle_setup']
        if v.flying:
            check(len(setup) == 4 and setup[1] == stock_setup[1] and setup[2] == stock_setup[2], f'{v.row}: stock flight kept')
        else:
            check(abs(setup[1][1] - v.speed) < 1e-4 and abs(setup[1][2] - v.force) < 1e-6, f'{v.row}: speed / force')
        check(m['game_object_durability'] == v.durability, f'{v.row}: durability')
        if 'car_base_wheel' in m and not v.model:   # a model vehicle's wheels are its model's
            stock_wheels = sgo.load(data=game.read('OBJECT', f'{v.stock.upper()}.SGO'))['car_base_wheel']
            want = [[*w[:3], *(v.ride or w[3:5]), *w[5:]] for w in stock_wheels]
            check(len(m['car_base_wheel']) == len(stock_wheels) and all(
                a[0] == b[0] and all(abs(x - y) < 1e-5 for x, y in zip(a[2:10], b[2:10])) and a[10:] == b[10:]
                for a, b in zip(m['car_base_wheel'], want)), f'{v.row}: wheels (ride {v.ride or "stock"})')
        kept = [w[0] for w in setup[-1] if any(w[0] == f'app:/weapon/{k}.sgo' for k in zv.KEPT_WEAPONS)]
        scanned = [p for p in gen_vehicle_weapons.weapons_of(built[v.rel]) if p not in kept]
        check(scanned == [g.path for g in v.guns], f'{v.row}: weapon scan')
        for g in v.guns:
            gm = sgo.load(data=built[g.rel])
            check(gm['xgs_scene_object_class'] == g.cls, f'{g.file}: a vehicle gun')
            check(all(abs(gm[k] - x) < 1e-4 for k, x in g.values.items()), f'{g.file}: values')
            check(all(gm[zv.NAME_KEYS[lang]] == g.names[lang] for lang in zv.LANGS), f'{g.file}: names')
        # the envelope covers the model's bind-pose bounds (rounded out): its own built archive, else the stock one
        ref = m['animation_model'][0]
        arc_name = ref[0].split('/')[-1]
        if v.model:
            check(ref[0] == 'app:/Object/' + zv.model_files(v)[0].split('/')[-1].lower(), f'{v.row}: draws its own model')
            check(all(built[rel] for rel in zv.model_files(v)), f'{v.row}: model files built')
            for g in v.guns:
                gm = sgo.load(data=built[g.rel])
                shell = sgo.load(data=game.read('WEAPON', f'{g.shell.upper()}.SGO')) if g.shell else None
                check(not shell or gm['AmmoClass'] == shell['AmmoClass'], f'{g.file}: the tank round')
        rab = rab_read(built[zv.model_files(v)[0]] if v.model else game.read('OBJECT', arc_name))
        model = mdb_read(next(f.data for f in rab.files if f.name.lower() == ref[1].lower()))
        lo, hi = jet_models.bbox(jet_models.bind_positions(model))
        half_w, half_l, height = v.envelope
        check(max(-lo[0], hi[0]) <= half_w and max(-lo[2], hi[2]) <= half_l and hi[1] <= height,
              f'{v.row}: envelope {v.envelope} covers {lo} .. {hi}')
    # the vehicle rows' SGOs: inert accessories named as the vehicle, custom_parameter empty
    import call_weapons as cw  # noqa: E402
    sgos = zw.build(lambda rel: cw.stock(game_root, rel))
    for w in rows:
        r = dsgo.parse(sgos[zw.sgo_file(w)]).root
        check(r.get('xgs_scene_object_class') == 'Weapon_Accessory' and dsgo.to_py(r.get('custom_parameter')) == [],
              f'{w.id}: inert accessory')
        check(r.get('name.sc') == w.text['SC'][0], f'{w.id}: named')
    g = dsgo.parse(sgos[zw.sgo_file(zw.BY_ID['ZW_Gyrojet01'])]).root
    check(dsgo.to_py(g.get('Ammo_CustomParameter')) == zw.GYROJET_CUSTOM and g.get('AmmoSpeed') == zw.GYROJET['AmmoSpeed'],
          'gyrojet SGO: accelerating rocket read back')
    # zw_unlock_logic.h: the EDF6 story's rows (kStoryMissions, the last the final mission) and the ruin mission (kRuinRow)
    unlock = (ROOT / 'src' / 'zw_unlock_logic.h').read_text(encoding='utf-8')
    story_rows = int(re.search(r'kStoryMissions=(\d+);', unlock).group(1))
    ruin_row = int(re.search(r'kRuinRow=(\d+);', unlock).group(1))
    for listed in ('MISSIONLIST.OFFLINE.LIST.SGO', 'MISSIONLIST.ONLINE.LIST.SGO'):
        table = dsgo.parse(game.read('MISSION', listed)).root.get('table').items
        check(len(table) == story_rows and dsgo.to_py(table[-1])[2] == 'EDF6/M152', f'{listed}: {story_rows} story rows')
        check(dsgo.to_py(table[ruin_row])[2] == 'EDF6/M008', f'{listed}: row {ruin_row} the ruin mission M008')
print(f'zw_vehicles: {checks} checks passed')
