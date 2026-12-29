"""Custom ground vehicles (docs/plans/feature-2026-12-01-ground-custom.md; the player, 2026-12-01: "地面载具（蜘蛛车，坦克和我们新加
的坦克，放空车，排除x系列）全弄成自定义和机甲一样，分成车体，武器/炮塔这样的，按类别来，车辆是车辆的，蜘蛛车是蜘蛛车的。同时把速度改成
和飞机一样的实际速度，要根据实际马力，重量，阻力等计算"): the parts, the rules and the real numbers, the one Python source.

  SupportVehicle_OWN_GROUND=<request>,<hull>,<slot 1>,<slot 2>,<slot 3>,<slot 4>,<engine>
  SupportVehicle_OWN_GROUND=MPACK_A_WEAPON072,TITAN,RAILGUN,MG,SUB_SMOOTHBORE,SIDE_MISSILE,MB873
  SupportVehicle_OWN_CRAWLER=MPACK_B_WEAPON110,-,SNIPER_CANNON,INCINERATOR,FK210,-,QSB67

Two families, never mixed (the player: 车辆是车辆的，蜘蛛车是蜘蛛车的): FAMILIES 'vehicle' (the tanks, the Naegling, the
EMC, the Kepler and the plugin's tracked combat vehicles; not the X-series, not the cars / trucks / emplacements / the
drill) and 'crawler' (the Depth Crawler). Each request, hull, weapon and engine is one family's.

  request   one of REQUESTS: the template for the separate custom equipment. Its armour (setup[0]) and level
            determine the vehicle's starting values and the parts available.
  hull      one of HULLS (the model, its class, its weapon rows, its movement block), - the request's own
  slots     four, each the hull's (Hull.slots: which rows, Hull.accepts: which weapon mounts); - the hull's own weapon
            there (Hull.stock; a slot the hull lacks stays -). A plugin hull's weapons are its own (no slot accepts any:
            its muzzles, fire control and sounds are made for them)
  engine    one of ENGINES, - the hull's own (Hull.engine): its power (src/ground_drive.h makes the speed of it)
  A hull, weapon or engine is never above the request's level (the lowest level of the stock requests / plugin calls
  carrying it).

The stock tables were read from Root.cpk (every request of WEAPONTABLE whose vehicle is one of the stock hull files;
their weapon SGOs' and WEAPONTEXT's four-language names; twin weapons' names without "(Right)"); tests/ground_parts_test.py
compares them with Root.cpk when the game is there. tools/gen_ground_parts.py writes src/ground_parts.inc (the C++ tables,
the physics numbers among them) from this module; src/ground_loadout.h and src/support_loadout.h hold the same rules.

The speed (src/ground_drive.h, the one place it is computed): every hull is a real vehicle's numbers (Hull.spec: its mass,
frontal area, documented top speed, each with its source) and every engine a real engine's rated power (Engine.source).

The generated file EDF6VC_LO_GROUND_<variant>.SGO / EDF6VC_LO_CRAWLER_<variant>.SGO (src/support_loadout.h
VehicleVariantFile): the hull's SGO with vehicle_setup = mission_setup = the hull's setup block (the request's own when
the hull is the request's, else the hull's lowest request's / a plugin hull's own) with the request's armour [0] and the
slots' weapon paths in their rows, and a resource list of its weapons.
"""
from __future__ import annotations

import struct
from dataclasses import dataclass
from typing import Callable

import dsgo

FAMILIES = ('vehicle', 'crawler')
MOUNTS = ('main', 'twin', 'sub', 'side', 'arm', 'gatling')


@dataclass(frozen=True)
class Weapon:
    token: str
    labels: tuple[str, ...]          # en, zh-CN, zh-TW, ja
    family: str
    mount: str                       # MOUNTS: what slots take it (Hull.accepts)
    stem: str                        # WEAPON/<stem>.sgo (single) or <stem>_l / _r.sgo
    single: bool
    level: float                     # the lowest level of the stock requests carrying it


@dataclass(frozen=True)
class Request:
    token: str
    file: str                        # Root.cpk WEAPON/<file>
    labels: tuple[str, ...]
    level: float                     # WEAPONTABLE column 4 (the float the container is configured with)
    vehicle: str                     # the hull file its container makes
    slots: tuple[str, ...] = ('-', '-', '-', '-')   # its own weapon in each slot of its hull ('-' none)


@dataclass(frozen=True)
class Spec:
    """The real vehicle a hull's numbers are (src/ground_drive.h): mass, frontal area (width x height) and the documented
    road top speed (its governor / tracks: the engine never takes it past this)."""
    analog: str
    mass_kg: float
    width_m: float
    height_m: float
    top_kmh: float
    source: str


@dataclass(frozen=True)
class Engine:
    token: str
    labels: tuple[str, ...]
    family: str
    level: float
    power_kw: float                  # rated (gross) power
    source: str


@dataclass(frozen=True)
class Hull:
    token: str
    file: str                        # OBJECT/<file> (Root.cpk; a plugin hull's: Mods/OBJECT, tools/make_tracked_combat.py)
    labels: tuple[str, ...]
    family: str
    level: float
    slots: tuple[tuple[tuple[str, int], ...], ...]   # per slot: (side 'l' / 'r', setup row) each row it fills
    accepts: tuple[tuple[str, ...], ...]             # per slot: the mounts it takes
    stock: tuple[str, ...]                           # per slot: its own weapon ('-' none / a plugin hull's own)
    engine: str
    spec: Spec
    aliases: tuple[str, ...] = ()                    # other object files of the same vehicle (AI / mission copies)
    plugin: bool = False


NONE = '-'
SLOT_COUNT = 4
FIELDS = 3 + SLOT_COUNT   # request, hull, four weapons, engine
VEHICLE, GROUND = 1 << 62, 1 << 60   # support_loadout.h kVariantVehicle, kVariantGround
SLOT_LABELS = {
    'vehicle': (('Main gun', '主炮', '主砲', '主砲'), ('Secondary', '副武器', '副武器', '副武装'),
                ('Hull gun', '车体武器', '車體武器', '車体武装'), ('Side launchers', '侧发射器', '側發射器', '側面発射器')),
    'crawler': (('Right arm', '右臂', '右臂', '右腕'), ('Left arm', '左臂', '左臂', '左腕'),
                ('Gatling', '机炮', '機砲', '機関砲'), ('-', '-', '-', '-')),
}

# --- Common physics constants (src/ground_drive.h holds the same, generated) ---
G = 9.81                 # m/s^2
RHO = 1.225              # kg/m^3, ISA sea level
TRACK_CD = 1.0           # a tracked vehicle's drag coefficient (a bluff box; Hucho, Aerodynamics of Road Vehicles, 4th ed.,
                         # bluff bodies ~0.8-1.2)
TRACK_CRR = 0.04         # tracked rolling resistance on a firm road (Wong, Theory of Ground Vehicles, 4th ed., Table 3.4:
                         # tracks on hard ground 0.03-0.05)
TRACK_ETA = 0.75         # engine to sprocket (Wong: tracked transmissions, final drives and tracks 0.7-0.8)
TRACK_MU = 0.75          # rubber-padded tracks on dry concrete / asphalt (Wong Table 2.x: 0.6-0.9)
MASS_FACTOR = 1.2        # the rotating masses' share in acceleration (Wong's mass factor γm, tracked, mid gears)
TRACK_GEAR_TOP_KMH = 72.0   # the fastest a tracked running gear is governed to (KNDS Leopard 2A7 data: 72 km/h): a hull's
                            # documented top is its own powerpack's governor; with another engine this is the limit
LEG_COT = 0.2            # a large legged walker's specific resistance P / (m g v) (Gabrielli & von Kármán 1950; Tucker 1975,
                         # "The energetic cost of moving about", Am. Sci. 63: large quadrupeds ~0.2)
LEG_FROUDE = 2.5         # the fastest gait a leg keeps: v^2 / (g L) at the trot-gallop change (Alexander & Jayes 1983,
                         # J. Zool. 201: 135)
LEG_LENGTH_M = 4.0       # the Depth Crawler's leg (hip height), estimated from its model: an estimate, docs list it

WEAPONS = (
    Weapon('COMPACT_CANNON', ('Compact Cannon', '紧凑型加农炮', '緊湊型加農砲', 'コンパクト・キャノン'), 'crawler', 'arm', 'v_502_groundrobo_Cannon01', False, 0.07000000029802322),
    Weapon('INCINERATOR', ('Incinerator', '烧燃炮', '燒燃砲', 'インシネレーター'), 'crawler', 'arm', 'v_502_groundrobo_FlameGun01', False, 0.44999998807907104),
    Weapon('HEAVY_SHOTGUN', ('Heavy Shotgun', '重型散弹枪', '重型散彈鎗', 'ヘビーショットガン'), 'crawler', 'arm', 'v_502_groundrobo_ShotGun01', False, 0.7799999713897705),
    Weapon('SNIPER_CANNON', ('Sniper Cannon', '狙击加农炮', '狙擊加農砲', 'スナイパーキャノン'), 'crawler', 'arm', 'v_502_groundrobo_Snipe01', False, 0.7799999713897705),
    Weapon('BURST_CANNON', ('Burst Cannon', '爆裂加农炮', '爆裂加農砲', 'バーストキャノン'), 'crawler', 'arm', 'v_502_groundrobo_Cannon01B', False, 1.25),
    Weapon('RAPID_BAZOOKA', ('Rapid Bazooka', '速射火箭筒', '速射火箭筒', 'ラピッドバズーカ砲'), 'crawler', 'arm', 'v_502_groundrobo_Missile01', False, 1.850000023841858),
    Weapon('HIGH_CYCLE', ('High-Cycle Launcher', '高周波发射器', '高週波發射器', 'ハイサイクル・ランチャー'), 'crawler', 'arm', 'v_502_groundrobo_Missile01_dlc', False, 4.150000095367432),
    Weapon('FK200', ('FK200 Gatling Gun', 'ＦＫ２００格林机炮', 'ＦＫ２００格林機砲', 'ＦＫ２００ガトリング砲'), 'crawler', 'gatling', 'v_502_groundrobo_gatling', True, 0.07000000029802322),
    Weapon('FK210', ('FK210 Gatling Gun', 'ＦＫ２１０格林机炮', 'ＦＫ２１０格林機砲', 'ＦＫ２１０ガトリング砲'), 'crawler', 'gatling', 'v_502_groundrobo_gatling_dlc', True, 4.150000095367432),
    Weapon('MISSILE_CANNON', ('Guided Missile', '导引飞弹', '導引飛彈', '誘導ミサイル'), 'vehicle', 'main', 'v_402rocket_rocketcannon', True, 0.23999999463558197),
    Weapon('H105', ('105mm Howitzer', '１０５毫米榴弹炮', '１０５毫米榴彈砲', '１０５ミリ榴弾砲'), 'vehicle', 'main', 'v_505tank_cannon01', True, 0.23999999463558197),
    Weapon('DISPERSAL', ('Dispersal Howitzer', '散射榴弹炮', '散射榴彈砲', '拡散榴弾砲'), 'vehicle', 'main', 'v_505tank_dlc_edf4_1_cannon', True, 0.23999999463558197),
    Weapon('SB90', ('90mm Smooth-Bore Gun', '９０毫米滑膛炮', '９０毫米滑膛砲', '９０ミリ滑腔砲'), 'vehicle', 'main', 'v_505tank_cannon01s', True, 0.2800000011920929),
    Weapon('RAILGUN', ('Railgun', '电磁炮', '電磁砲', 'レールガン'), 'vehicle', 'main', 'v_403tank_cannon01', True, 0.4000000059604645),
    Weapon('REQUIEM', ('Requiem Cannon', '镇魂炮', '鎮魂砲', 'レクイエム砲'), 'vehicle', 'main', 'v_404bigtank_mainCannon', True, 0.47999998927116394),
    Weapon('ATOMIC_RAY', ('Atomic Ray Cannon', '原子光线炮', '原子光線砲', '原子光線砲'), 'vehicle', 'main', 'v_510_maser_thunder01', True, 0.47999998927116394),
    Weapon('H120', ('120mm Howitzer', '１２０毫米榴弹炮', '１２０毫米榴彈砲', '１２０ミリ榴弾砲'), 'vehicle', 'main', 'v_505tank_cannon02', True, 0.6399999856948853),
    Weapon('MELTGUN', ('Meltgun', '热熔枪', '熱熔鎗', 'メルトガン'), 'vehicle', 'main', 'v_505tank_puke', True, 0.7400000095367432),
    Weapon('HP120', ('120mm High-Pressure Howitzer', '120毫米高压榴弹炮', '120毫米高壓榴彈砲', '１２０ミリ高圧榴弾砲'), 'vehicle', 'main', 'v601_tank_cannon01', True, 0.800000011920929),
    Weapon('CONVERGENCE', ('Convergence Guided Missile Cannon', '聚合导引飞弹炮', '聚合導引飛彈砲', '収束誘導ミサイル砲'), 'vehicle', 'main', 'v_402rocket_rocketcannon02', True, 0.8500000238418579),
    Weapon('LH115', ('115mm Long-Range Howitzer', '１１５毫米长距离榴弹炮', '１１５毫米長距離榴彈砲', '１１５ミリ長距離榴弾砲'), 'vehicle', 'main', 'v_505tank_cannon02L', True, 0.9599999785423279),
    Weapon('MENACE', ('Menace Electromagnetic Launcher', '威吓式电磁投射炮', '威嚇式電磁投射砲', 'メナス電磁投射砲'), 'vehicle', 'main', 'v_403tank_cannon02', True, 1.2000000476837158),
    Weapon('HP125', ('125mm High-Pressure Howitzer', '125毫米高压榴弹炮', '125毫米高壓榴彈砲', '１２５ミリ高圧榴弾砲'), 'vehicle', 'main', 'v601_tank_cannon02', True, 1.7000000476837158),
    Weapon('H130', ('130mm Howitzer', '１３０毫米榴弹炮', '１３０毫米榴彈砲', '１３０ミリ榴弾砲'), 'vehicle', 'main', 'v_505tank_cannon03', True, 1.9199999570846558),
    Weapon('LH125', ('125mm Long-Range Howitzer', '１２５毫米长距离榴弹炮', '１２５毫米長距離榴彈砲', '１２５ミリ長距離榴弾砲'), 'vehicle', 'main', 'v_505tank_cannon03L', True, 2.1500000953674316),
    Weapon('MENACE_4D', ('Menace 4D Burst', '威吓式４Ｄ爆裂炮', '威嚇式４Ｄ爆裂砲', 'メナス４Ｄバースト'), 'vehicle', 'main', 'v_403tank_cannon02B', True, 2.200000047683716),
    Weapon('EPSILON_BLAST', ('Epsilon Blast', '艾普瑟隆爆破炮', '艾普瑟隆爆破砲', 'イプシロンブラスト'), 'vehicle', 'main', 'v_403tank_cannon03', True, 2.7699999809265137),
    Weapon('LH135', ('135mm Long-Range Howitzer', '１３５毫米长距离榴弹炮', '１３５毫米長距離榴彈砲', '１３５ミリ長距離榴弾砲'), 'vehicle', 'main', 'v_505tank_cannon04L', True, 3.119999885559082),
    Weapon('SB110', ('110mm Smooth-Bore Gun', '１１０毫米滑膛炮', '１１０毫米滑膛砲', '１１０ミリ滑腔砲'), 'vehicle', 'main', 'v_505tank_cannon02s', True, 3.450000047683716),
    Weapon('H140', ('140mm Howitzer', '１４０毫米榴弹炮', '１４０毫米榴彈砲', '１４０ミリ榴弾砲'), 'vehicle', 'main', 'v_505tank_cannon04', True, 3.5),
    Weapon('HP130', ('130mm High-Pressure Howitzer', '130毫米高压榴弹炮', '130毫米高壓榴彈砲', '１３０ミリ高圧榴弾砲'), 'vehicle', 'main', 'v601_tank_cannon03', True, 3.5999999046325684),
    Weapon('XE_REQUIEM', ('XE Requiem Cannon', 'ＸＥ镇魂炮', 'ＸＥ鎮魂砲', 'ＸＥレクイエム砲'), 'vehicle', 'main', 'v_404bigtank_dlc_mainCannon', True, 4.099999904632568),
    Weapon('HP140', ('140mm High Pressure Howitzer', '１４０毫米高压榴弹炮', '１４０毫米高壓榴彈砲', '１４０ミリ高圧榴弾砲'), 'vehicle', 'main', 'v601_tank_cannon04_dlc', True, 4.239999771118164),
    Weapon('LH140', ('140mm Long-Range Howitzer', '１４０毫米长距离榴弹炮', '１４０毫米長距離榴彈砲', '１４０ミリ長距離榴弾砲'), 'vehicle', 'main', 'v_505tank_dlc_cannon04L', True, 4.25),
    Weapon('PBEAM_GUIDED', ('Guided Particle Beam Cannon', '导引粒子光束炮', '導引粒子光束砲', '誘導粒子ビーム砲'), 'vehicle', 'main', 'v_402rocket_dlc2_rocketcannon', True, 4.449999809265137),
    Weapon('NU_EPSILON', ('Nu Epsilon Electromagnetic Cannon', 'Ｎｕ艾普瑟隆电磁投射炮', 'Ｎｕ艾普瑟隆電磁投射砲', 'Ｎｕイプシロン電磁投射砲'), 'vehicle', 'main', 'v_403tank_dlc2_cannon03', True, 4.449999809265137),
    Weapon('SIDE_GRENADE', ('Grenade Discharger', '榴弹发射器', '榴彈發射器', 'グレネード射出器'), 'vehicle', 'side', 'v_404bigtank_sidegrenade', False, 0.47999998927116394),
    Weapon('SIDE_MISSILE', ('Missile Launcher', '飞弹发射器', '飛彈發射器', 'ミサイルランチャー'), 'vehicle', 'side', 'v_404bigtank_sidemissile', False, 1.2999999523162842),
    Weapon('MG', ('Machine Gun', '机枪', '機鎗', 'マシンガン'), 'vehicle', 'sub', 'v_403tank_machinegun', True, 0.4000000059604645),
    Weapon('HULL_MG', ('Machine Gun', '机枪', '機鎗', '機関銃'), 'vehicle', 'sub', 'v_404bigtank_gatling', True, 0.47999998927116394),
    Weapon('SUB_HOWITZER', ('Howitzer', '榴弹炮', '榴彈砲', '榴弾砲'), 'vehicle', 'sub', 'v_404bigtank_subCannon', True, 0.47999998927116394),
    Weapon('SUB_SMOOTHBORE', ('Smooth-Bore Gun', '滑膛炮', '滑膛砲', '滑腔砲'), 'vehicle', 'sub', 'v_404bigtank_subCannonSolid', True, 1.2999999523162842),
    Weapon('MELT_STREAMER', ('Melt Streamer', '腐蚀流射器', '腐蝕流射器', 'メルトストリーマー'), 'vehicle', 'sub', 'v_404bigtank_dlc_meltCannon', True, 4.099999904632568),
    Weapon('FLAK', ('Anti-Aircraft Machine Gun', '高射机炮', '高射機砲', '高射機関砲'), 'vehicle', 'twin', 'v603_flak_gun01', False, 0.11999999731779099),
    Weapon('FLAK_V2', ('V2 Anti-Aircraft Gun', 'Ｖ２高射机炮', 'Ｖ２高射機砲', 'Ｖ２高射機関砲'), 'vehicle', 'twin', 'v603_flak_gun02', False, 0.5400000214576721),
    Weapon('FLAK_V3', ('V3 Anti-Aircraft Gun', 'Ｖ３高射机炮', 'Ｖ３高射機砲', 'Ｖ３高射機関砲'), 'vehicle', 'twin', 'v603_flak_gun03', False, 2.5),
    Weapon('FLAK_HV', ('HV Anti-Aircraft Machine Gun', 'ＨＶ高射机炮', 'ＨＶ高射機砲', 'ＨＶ高射機関砲'), 'vehicle', 'twin', 'v603_flak_gunH01_dlc', False, 4.119999885559082),
    Weapon('FLAK_EXPLOSIVE', ('Anti-Aircraft Explosive Artillery', '高射炸药炮', '高射炸藥砲', '高射炸薬砲'), 'vehicle', 'twin', 'v603_flak_GlGun01_dlc', False, 4.28000020980835),
)
REQUESTS = (
    Request('DLC_VEHICLE_V402_ROCKET_EDF6BENEFITS', 'DLC_VEHICLE_V402_ROCKET_EDF6BENEFITS.SGO', ('Naegling No. 6', '尼库林格 ６号', '尼庫林格 ６號', 'ネグリング ナンバー６'), 0.23999999463558197, 'V402_ROCKET_EDF6BENEFITS.SGO', ('MISSILE_CANNON', '-', '-', '-')),
    Request('EWEAPON418', 'EWEAPON418.SGO', ('Blacker E1', '布莱克战车Ｅ１', '布萊克戰車Ｅ１', 'ブラッカーＥ１'), 0.23999999463558197, 'V505_TANK.SGO', ('H105', '-', '-', '-')),
    Request('EWEAPON419', 'EWEAPON419.SGO', ('Blacker A1', '布莱克战车Ａ１', '布萊克戰車Ａ１', 'ブラッカーＡ１'), 0.2800000011920929, 'V505_TANK.SGO', ('SB90', '-', '-', '-')),
    Request('EWEAPON421', 'EWEAPON421.SGO', ('Blacker E2', '布莱克战车Ｅ２', '布萊克戰車Ｅ２', 'ブラッカーＥ２'), 0.6399999856948853, 'V505_TANK.SGO', ('H120', '-', '-', '-')),
    Request('EWEAPON422', 'EWEAPON422.SGO', ('Blacker A2', '布莱克战车Ａ２', '布萊克戰車Ａ２', 'ブラッカーＡ２'), 0.699999988079071, 'V505_TANK.SGO', ('SB90', '-', '-', '-')),
    Request('EWEAPON423', 'EWEAPON423.SGO', ('Melt Buster', '腐蚀毁灭战车', '腐蝕毀滅戰車', 'メルトバスター'), 0.7400000095367432, 'V505_TANK.SGO', ('MELTGUN', '-', '-', '-')),
    Request('EWEAPON424', 'EWEAPON424.SGO', ('Blacker SPC', '布莱克战车ＳＰＣ', '布萊克戰車ＳＰＣ', 'ブラッカーＳＰＣ'), 0.9599999785423279, 'V505_TANK.SGO', ('LH115', '-', '-', '-')),
    Request('EWEAPON425', 'EWEAPON425.SGO', ('Blacker E2D', '布莱克战车Ｅ２Ｄ', '布萊克戰車Ｅ２Ｄ', 'ブラッカーＥ２Ｄ'), 1.0199999809265137, 'V505_TANK.SGO', ('H120', '-', '-', '-')),
    Request('EWEAPON427', 'EWEAPON427.SGO', ('Blacker A2D', '布莱克战车Ａ２Ｄ', '布萊克戰車Ａ２Ｄ', 'ブラッカーＡ２Ｄ'), 1.600000023841858, 'V505_TANK.SGO', ('SB90', '-', '-', '-')),
    Request('EWEAPON428', 'EWEAPON428.SGO', ('Blacker E3', '布莱克战车Ｅ３', '布萊克戰車Ｅ３', 'ブラッカーＥ３'), 1.9199999570846558, 'V505_TANK.SGO', ('H130', '-', '-', '-')),
    Request('EWEAPON429', 'EWEAPON429.SGO', ('Blacker SPS', '布莱克战车ＳＰＳ', '布萊克戰車ＳＰＳ', 'ブラッカーＳＰＳ'), 2.1500000953674316, 'V505_TANK.SGO', ('LH125', '-', '-', '-')),
    Request('EWEAPON430', 'EWEAPON430.SGO', ('Blacker A3', '布莱克战车Ａ３', '布萊克戰車Ａ３', 'ブラッカーＡ３'), 2.3499999046325684, 'V505_TANK.SGO', ('SB90', '-', '-', '-')),
    Request('EWEAPON431', 'EWEAPON431.SGO', ('Blacker E3G1', '布莱克战车Ｅ３Ｇ１', '布萊克戰車Ｅ３Ｇ１', 'ブラッカーＥ３Ｇ１'), 2.509999990463257, 'V505_TANK.SGO', ('H130', '-', '-', '-')),
    Request('EWEAPON432', 'EWEAPON432.SGO', ('Blacker E3G2', '布莱克战车Ｅ３Ｇ２', '布萊克戰車Ｅ３Ｇ２', 'ブラッカーＥ３Ｇ２'), 2.859999895095825, 'V505_TANK.SGO', ('H130', '-', '-', '-')),
    Request('EWEAPON433', 'EWEAPON433.SGO', ('Blacker E4', '布莱克战车Ｅ４', '布萊克戰車Ｅ４', 'ブラッカーＥ４'), 3.119999885559082, 'V505_TANK.SGO', ('LH135', '-', '-', '-')),
    Request('EWEAPON435', 'EWEAPON435.SGO', ('Blacker A9', '布莱克战车Ａ９', '布萊克戰車Ａ９', 'ブラッカーＡ９'), 3.450000047683716, 'V505_TANK.SGO', ('SB110', '-', '-', '-')),
    Request('EWEAPON436', 'EWEAPON436.SGO', ('Blacker E9', '布莱克战车Ｅ９', '布萊克戰車Ｅ９', 'ブラッカーＥ９'), 3.5, 'V505_TANK.SGO', ('H140', '-', '-', '-')),
    Request('MPACK_A_WEAPON072', 'MPACK_A_WEAPON072.SGO', ('Blacker E10', '布莱克战车Ｅ１０', '布萊克戰車Ｅ１０', 'ブラッカーＥ１０'), 4.25, 'V505_TANK.SGO', ('LH140', '-', '-', '-')),
    Request('DLC_VEHICLE_V505_TANK_EDF6BENEFITS', 'DLC_VEHICLE_V505_TANK_EDF6BENEFITS.SGO', ('Blacker No. 6', '布莱克战车 ６号', '布萊克戰車 ６號', 'ブラッカー ナンバー６'), 0.23999999463558197, 'V505_TANK_EDF6BENEFITS.SGO', ('DISPERSAL', '-', '-', '-')),
    Request('MPACK_B_WEAPON103', 'MPACK_B_WEAPON103.SGO', ('Blacker E11 Early', '布莱克战车Ｅ１１早期型', '布萊克戰車Ｅ１１早期型', 'ブラッカーＥ１１アーリー'), 4.449999809265137, 'V505_TANK_MPACK2.SGO', ('LH140', '-', '-', '-')),
    Request('AWEAPON348', 'AWEAPON348.SGO', ('EMC', 'ＥＭＣ', 'ＥＭＣ', 'ＥＭＣ'), 0.47999998927116394, 'V510_MASER.SGO', ('ATOMIC_RAY', '-', '-', '-')),
    Request('AWEAPON358', 'AWEAPON358.SGO', ('EMCS', 'ＥＭＣＳ', 'ＥＭＣＳ', 'ＥＭＣＳ'), 2.4800000190734863, 'V510_MASER.SGO', ('ATOMIC_RAY', '-', '-', '-')),
    Request('AWEAPON363', 'AWEAPON363.SGO', ('EMCX', 'ＥＭＣＸ', 'ＥＭＣＸ', 'ＥＭＣＸ'), 3.4800000190734863, 'V510_MASER.SGO', ('ATOMIC_RAY', '-', '-', '-')),
    Request('AWEAPON351', 'AWEAPON351.SGO', ('Varius TZ1', '霸里亚斯ＴＺ１', '霸里亞斯ＴＺ１', 'バリアスＴＺ１'), 0.800000011920929, 'V601_TANK.SGO', ('HP120', '-', '-', '-')),
    Request('AWEAPON355', 'AWEAPON355.SGO', ('Varius TZ2', '霸里亚斯ＴＺ２', '霸里亞斯ＴＺ２', 'バリアスＴＺ２'), 1.7000000476837158, 'V601_TANK.SGO', ('HP125', '-', '-', '-')),
    Request('AWEAPON357', 'AWEAPON357.SGO', ('Varius TZ2E', '霸里亚斯ＴＺ２Ｅ', '霸里亞斯ＴＺ２Ｅ', 'バリアスＴＺ２Ｅ'), 2.4000000953674316, 'V601_TANK.SGO', ('HP125', '-', '-', '-')),
    Request('AWEAPON364', 'AWEAPON364.SGO', ('Varius TZ3', '霸里亚斯ＴＺ３', '霸里亞斯ＴＺ３', 'バリアスＴＺ３'), 3.5999999046325684, 'V601_TANK.SGO', ('HP130', '-', '-', '-')),
    Request('MPACK_A_WEAPON017', 'MPACK_A_WEAPON017.SGO', ('Varius TZ4', '霸里亚斯ＴＺ４', '霸里亞斯ＴＺ４', 'バリアスＴＺ４'), 4.239999771118164, 'V601_TANK.SGO', ('HP140', '-', '-', '-')),
    Request('MPACK_B_WEAPON026', 'MPACK_B_WEAPON026.SGO', ('Varius TZ4-R', '霸里亚斯ＴＺ４－Ｒ', '霸里亞斯ＴＺ４－Ｒ', 'バリアスＴＺ４－Ｒ'), 4.349999904632568, 'V601_TANK.SGO', ('HP140', '-', '-', '-')),
    Request('MPACK_B_WEAPON029', 'MPACK_B_WEAPON029.SGO', ('Varius TZ4-S', '霸里亚斯ＴＺ４－Ｓ', '霸里亞斯ＴＺ４－Ｓ', 'バリアスＴＺ４－Ｓ'), 4.650000095367432, 'V601_TANK.SGO', ('HP140', '-', '-', '-')),
    Request('AWEAPON346', 'AWEAPON346.SGO', ('KG6 Kepler', 'ＫＧ６克卜勒', 'ＫＧ６克卜勒', 'ＫＧ６ケブラー'), 0.11999999731779099, 'V603_FLAK.SGO', ('FLAK', '-', '-', '-')),
    Request('AWEAPON349', 'AWEAPON349.SGO', ('KG6 Kepler E', 'ＫＧ６克卜勒Ｅ', 'ＫＧ６克卜勒Ｅ', 'ＫＧ６ケブラーＥ'), 0.5400000214576721, 'V603_FLAK.SGO', ('FLAK_V2', '-', '-', '-')),
    Request('AWEAPON352', 'AWEAPON352.SGO', ('KG6 Kepler F', 'ＫＧ６克卜勒Ｆ', 'ＫＧ６克卜勒Ｆ', 'ＫＧ６ケブラーＦ'), 1.2000000476837158, 'V603_FLAK.SGO', ('FLAK_V2', '-', '-', '-')),
    Request('AWEAPON359', 'AWEAPON359.SGO', ('KG6 Kepler YE', 'ＫＧ６克卜勒ＹＥ', 'ＫＧ６克卜勒ＹＥ', 'ＫＧ６ケブラーＹＥ'), 2.5, 'V603_FLAK.SGO', ('FLAK_V3', '-', '-', '-')),
    Request('AWEAPON361', 'AWEAPON361.SGO', ('KG6 Kepler YF', 'ＫＧ６克卜勒ＹＦ', 'ＫＧ６克卜勒ＹＦ', 'ＫＧ６ケブラーＹＦ'), 3.200000047683716, 'V603_FLAK.SGO', ('FLAK_V3', '-', '-', '-')),
    Request('MPACK_A_WEAPON016', 'MPACK_A_WEAPON016.SGO', ('KG6 Kepler YF-HV', 'ＫＧ６克卜勒ＹＦ－ＨＶ', 'ＫＧ６克卜勒ＹＦ－ＨＶ', 'ＫＧ６ケブラーＹＦ－ＨＶ'), 4.119999885559082, 'V603_FLAK.SGO', ('FLAK_HV', '-', '-', '-')),
    Request('MPACK_B_WEAPON025', 'MPACK_B_WEAPON025.SGO', ('KG7 Volus', 'ＫＧ７玻尔斯', 'ＫＧ７玻爾斯', 'ＫＧ７ボルス'), 4.28000020980835, 'V603_FLAK.SGO', ('FLAK_EXPLOSIVE', '-', '-', '-')),
    Request('MPACK_B_WEAPON028', 'MPACK_B_WEAPON028.SGO', ('KG7 Volus B', 'ＫＧ７玻尔斯Ｂ', 'ＫＧ７玻爾斯Ｂ', 'ＫＧ７ボルスＢ'), 4.480000019073486, 'V603_FLAK.SGO', ('FLAK_EXPLOSIVE', '-', '-', '-')),
    Request('EWEAPON401', 'EWEAPON401.SGO', ('Naegling Self-Propelled Missile Launcher', '尼库林格移动飞弹', '尼庫林格移動飛彈', 'ネグリング自走ミサイル'), 0.27000001072883606, 'VEHICLE402_ROCKET.SGO', ('MISSILE_CANNON', '-', '-', '-')),
    Request('EWEAPON405', 'EWEAPON405.SGO', ('Naegling Self-Propelled Missile Launcher XM', '尼库林格移动飞弹ＸＭ', '尼庫林格移動飛彈ＸＭ', 'ネグリング自走ミサイルＸＭ'), 0.8500000238418579, 'VEHICLE402_ROCKET.SGO', ('CONVERGENCE', '-', '-', '-')),
    Request('EWEAPON409', 'EWEAPON409.SGO', ('Naegling Self-Propelled Missile Launcher D1', '尼库林格移动飞弹Ｄ１', '尼庫林格移動飛彈Ｄ１', 'ネグリング自走ミサイルＤ１'), 1.75, 'VEHICLE402_ROCKET.SGO', ('MISSILE_CANNON', '-', '-', '-')),
    Request('EWEAPON412', 'EWEAPON412.SGO', ('Naegling Self-Propelled Missile Launcher D2', '尼库林格移动飞弹Ｄ２', '尼庫林格移動飛彈Ｄ２', 'ネグリング自走ミサイルＤ２'), 2.5999999046325684, 'VEHICLE402_ROCKET.SGO', ('MISSILE_CANNON', '-', '-', '-')),
    Request('EWEAPON417', 'EWEAPON417.SGO', ('Naegling Self-Propelled Missile Launcher XEM', '尼库林格移动飞弹ＸＥＭ', '尼庫林格移動飛彈ＸＥＭ', 'ネグリング自走ミサイルＸＥＭ'), 3.2300000190734863, 'VEHICLE402_ROCKET.SGO', ('CONVERGENCE', '-', '-', '-')),
    Request('MPACK_B_WEAPON108', 'MPACK_B_WEAPON108.SGO', ('Trinity Self-Propelled Wave Cannon', '三合一移动导引波炮', '三合一移動導引波砲', 'トリニティ自走誘導波砲'), 4.449999809265137, 'VEHICLE402_ROCKET.SGO', ('PBEAM_GUIDED', '-', '-', '-')),
    Request('AWEAPON347', 'AWEAPON347.SGO', ('Epsilon Self-Propelled Railgun', '艾普瑟隆移动电磁炮', '艾普瑟隆移動電磁砲', 'イプシロン自走レールガン'), 0.4000000059604645, 'VEHICLE403_TANK.SGO', ('RAILGUN', 'MG', '-', '-')),
    Request('AWEAPON350', 'AWEAPON350.SGO', ('Epsilon Self-Propelled Railgun M2', '艾普瑟隆移动电磁炮Ｍ２', '艾普瑟隆移動電磁砲Ｍ２', 'イプシロン自走レールガンＭ２'), 0.7699999809265137, 'VEHICLE403_TANK.SGO', ('RAILGUN', 'MG', '-', '-')),
    Request('AWEAPON353', 'AWEAPON353.SGO', ('Menace Self-Propelled Railgun', '威吓式移动电磁炮', '威嚇式移動電磁砲', 'メナス自走レールガン'), 1.2000000476837158, 'VEHICLE403_TANK.SGO', ('MENACE', 'MG', '-', '-')),
    Request('AWEAPON354', 'AWEAPON354.SGO', ('Menace Self-Propelled Railgun M2', '威吓式移动电磁炮Ｍ２', '威嚇式移動電磁砲Ｍ２', 'メナス自走レールガンＭ２'), 1.649999976158142, 'VEHICLE403_TANK.SGO', ('MENACE', 'MG', '-', '-')),
    Request('AWEAPON356', 'AWEAPON356.SGO', ('Menace 4D Self-Propelled Railgun', '威吓式４Ｄ移动电磁炮', '威嚇式４Ｄ移動電磁砲', 'メナス４Ｄ自走レールガン'), 2.200000047683716, 'VEHICLE403_TANK.SGO', ('MENACE_4D', 'MG', '-', '-')),
    Request('AWEAPON360', 'AWEAPON360.SGO', ('Epsilon Blast Proto Railgun', '艾普瑟隆爆破炮 原初电磁炮', '艾普瑟隆爆破砲 原初電磁砲', 'イプシロンブラスト プロトレールガン'), 2.7699999809265137, 'VEHICLE403_TANK.SGO', ('EPSILON_BLAST', 'MG', '-', '-')),
    Request('AWEAPON362', 'AWEAPON362.SGO', ('Epsilon Blast Self-Propelled Railgun', '艾普瑟隆爆破移动电磁炮', '艾普瑟隆爆破移動電磁砲', 'イプシロンブラスト自走レールガン'), 3.369999885559082, 'VEHICLE403_TANK.SGO', ('EPSILON_BLAST', 'MG', '-', '-')),
    Request('MPACK_B_WEAPON027', 'MPACK_B_WEAPON027.SGO', ('Nu Epsilon Self-Propelled Railgun', 'Ｎｕ艾普瑟隆移动电磁炮', 'Ｎｕ艾普瑟隆移動電磁砲', 'Ｎｕイプシロン自走レールガン'), 4.449999809265137, 'VEHICLE403_TANK.SGO', ('NU_EPSILON', 'MG', '-', '-')),
    Request('EWEAPON420', 'EWEAPON420.SGO', ('B651 Titan', 'Ｂ６５１泰坦', 'Ｂ６５１泰坦', 'Ｂ６５１タイタン'), 0.47999998927116394, 'VEHICLE404_BIGTANK.SGO', ('REQUIEM', 'SUB_HOWITZER', 'HULL_MG', 'SIDE_GRENADE')),
    Request('EWEAPON426', 'EWEAPON426.SGO', ('B651 Titan M2', 'Ｂ６５１泰坦Ｍ２', 'Ｂ６５１泰坦Ｍ２', 'Ｂ６５１タイタンＭ２'), 1.2999999523162842, 'VEHICLE404_BIGTANK.SGO', ('REQUIEM', 'SUB_SMOOTHBORE', 'HULL_MG', 'SIDE_MISSILE')),
    Request('EWEAPON434', 'EWEAPON434.SGO', ('B651 Titan M3', 'Ｂ６５１泰坦Ｍ３', 'Ｂ６５１泰坦Ｍ３', 'Ｂ６５１タイタンＭ３'), 3.3499999046325684, 'VEHICLE404_BIGTANK.SGO', ('REQUIEM', 'SUB_SMOOTHBORE', 'HULL_MG', 'SIDE_MISSILE')),
    Request('MPACK_A_WEAPON073', 'MPACK_A_WEAPON073.SGO', ('Powered Titan', '强化泰坦', '強化泰坦', 'パワード·タイタン'), 4.099999904632568, 'VEHICLE404_BIGTANK.SGO', ('XE_REQUIEM', 'MELT_STREAMER', 'HULL_MG', 'SIDE_GRENADE')),
    Request('GROUNDROBO01', 'GROUNDROBO01.SGO', ('Depth Crawler I', '深渊爬行战车Ⅰ', '深淵爬行戰車Ⅰ', 'デプスクロウラーⅠ'), 0.07000000029802322, 'VEHICLE502_GROUNDROBO.SGO', ('COMPACT_CANNON', 'COMPACT_CANNON', 'FK200', '-')),
    Request('EWEAPON379', 'EWEAPON379.SGO', ('Depth Crawler Flame', '深渊爬行战车 火焰号', '深淵爬行戰車 火焰號', 'デプスクロウラー フレイム'), 0.44999998807907104, 'VEHICLE502_GROUNDROBO.SGO', ('INCINERATOR', 'INCINERATOR', 'FK200', '-')),
    Request('EWEAPON380', 'EWEAPON380.SGO', ('Depth Crawler II', '深渊爬行战车Ⅱ', '深淵爬行戰車Ⅱ', 'デプスクロウラーⅡ'), 0.7799999713897705, 'VEHICLE502_GROUNDROBO.SGO', ('HEAVY_SHOTGUN', 'SNIPER_CANNON', 'FK200', '-')),
    Request('EWEAPON381', 'EWEAPON381.SGO', ('Depth Crawler Heavy Custom', '深渊爬行战车 重型特制机体', '深淵爬行戰車 重型特製機體', 'デプスクロウラー ヘビーカスタム'), 1.25, 'VEHICLE502_GROUNDROBO.SGO', ('BURST_CANNON', 'BURST_CANNON', 'FK200', '-')),
    Request('EWEAPON382', 'EWEAPON382.SGO', ('Depth Crawler III', '深渊爬行战车Ⅲ', '深淵爬行戰車Ⅲ', 'デプスクロウラーⅢ'), 1.850000023841858, 'VEHICLE502_GROUNDROBO.SGO', ('RAPID_BAZOOKA', 'RAPID_BAZOOKA', 'FK200', '-')),
    Request('EWEAPON383', 'EWEAPON383.SGO', ('Depth Crawler S Range Custom', '深渊爬行战车 Ｓ距离特制机体', '深淵爬行戰車 Ｓ距離特製機體', 'デプスクロウラー Ｓレンジカスタム'), 2.119999885559082, 'VEHICLE502_GROUNDROBO.SGO', ('HEAVY_SHOTGUN', 'INCINERATOR', 'FK200', '-')),
    Request('EWEAPON384', 'EWEAPON384.SGO', ('Depth Crawler L Range Custom', '深渊爬行战车 Ｌ距离特制机体', '深淵爬行戰車 Ｌ距離特製機體', 'デプスクロウラー Ｌレンジカスタム'), 2.680000066757202, 'VEHICLE502_GROUNDROBO.SGO', ('SNIPER_CANNON', 'SNIPER_CANNON', 'FK200', '-')),
    Request('EWEAPON385', 'EWEAPON385.SGO', ('Depth Crawler IV', '深渊爬行战车Ⅳ', '深淵爬行戰車Ⅳ', 'デプスクロウラーⅣ'), 3.0999999046325684, 'VEHICLE502_GROUNDROBO.SGO', ('BURST_CANNON', 'BURST_CANNON', 'FK200', '-')),
    Request('EWEAPON386', 'EWEAPON386.SGO', ('Depth Crawler IV Custom', '深渊爬行战车Ⅳ特制机体', '深淵爬行戰車Ⅳ特製機體', 'デプスクロウラーⅣカスタム'), 3.4000000953674316, 'VEHICLE502_GROUNDROBO.SGO', ('RAPID_BAZOOKA', 'RAPID_BAZOOKA', 'FK200', '-')),
    Request('MPACK_A_WEAPON074', 'MPACK_A_WEAPON074.SGO', ('Depth Crawler V', '深渊爬行战车Ⅴ', '深淵爬行戰車Ⅴ', 'デプスクロウラーⅤ'), 4.150000095367432, 'VEHICLE502_GROUNDROBO.SGO', ('HIGH_CYCLE', 'HIGH_CYCLE', 'FK210', '-')),
    Request('MPACK_B_WEAPON110', 'MPACK_B_WEAPON110.SGO', ('Depth Crawler V2', '深渊爬行战车Ⅴ２', '深淵爬行戰車Ⅴ２', 'デプスクロウラーⅤ２'), 4.300000190734863, 'VEHICLE502_GROUNDROBO.SGO', ('HIGH_CYCLE', 'HIGH_CYCLE', 'FK210', '-')),
)

# --- Engines: real engines' rated power. A vehicle engine's level is the lowest level of the hulls carrying it as their
# own; a crawler engine's the first crawler request at least as fast as the engine makes the crawler (stock move[0]). ---
_TYPE10 = 'Type 10 MBT (Japan MoD / Mitsubishi Heavy Industries data)'
ENGINES = (
    Engine('MB838', ('MTU MB 838 CaM-500 (610 kW)', 'MTU MB 838 CaM-500（610 千瓦）', 'MTU MB 838 CaM-500（610 千瓦）',
                     'MTU MB 838 CaM-500（610 kW）'), 'vehicle', 0.12, 610.0,
           'Leopard 1 / Gepard: 830 PS (610 kW) at 2,200 rpm (Krauss-Maffei Gepard data; Jane\'s Armour and Artillery)'),
    Engine('8VA34', ('Mitsubishi 8VA34WTK (883 kW)', '三菱 8VA34WTK（883 千瓦）', '三菱 8VA34WTK（883 千瓦）',
                     '三菱 8VA34WTK（883 kW）'), 'vehicle', 0.24, 883.0, f'1,200 PS (883 kW), the {_TYPE10}'),
    Engine('VTA903', ('Cummins VTA-903T (373 kW)', '康明斯 VTA-903T（373 千瓦）', '康明斯 VTA-903T（373 千瓦）',
                      'カミンズ VTA-903T（373 kW）'), 'vehicle', 0.24, 373.0,
           'M270 MLRS: 500 hp (373 kW) (US Army TM 9-1055-646-10; Lockheed Martin M270 fact sheet)'),
    Engine('10ZG32', ('Mitsubishi 10ZG32WT (1,100 kW)', '三菱 10ZG32WT（1100 千瓦）', '三菱 10ZG32WT（1100 千瓦）',
                      '三菱 10ZG32WT（1100 kW）'), 'vehicle', 0.4, 1100.0,
           'Type 90 MBT: 1,500 PS (1,100 kW) (Japan MoD / Mitsubishi Heavy Industries data)'),
    Engine('MB509', ('Daimler-Benz MB 509 (794 kW)', '戴姆勒-奔驰 MB 509（794 千瓦）', '戴姆勒-賓士 MB 509（794 千瓦）',
                     'ダイムラー・ベンツ MB 509（794 kW）'), 'vehicle', 0.48, 794.0,
           'Panzer VIII Maus V1: 1,080 PS (794 kW) (Jentz & Doyle, Panzer Tracts 6-4 "Panzerkampfwagen Maus")'),
    Engine('V46_1', ('V-46-1 (618 kW)', 'V-46-1（618 千瓦）', 'V-46-1（618 千瓦）', 'V-46-1（618 kW）'), 'vehicle', 0.48, 618.0,
           '2S7 Pion: 840 hp (618 kW) (Jane\'s Armour and Artillery)'),
    Engine('MB873', ('MTU MB 873 Ka-501 (1,103 kW)', 'MTU MB 873 Ka-501（1103 千瓦）', 'MTU MB 873 Ka-501（1103 千瓦）',
                     'MTU MB 873 Ka-501（1103 kW）'), 'vehicle', 0.8, 1103.0,
           'Leopard 2: 1,500 PS (1,103 kW) at 2,600 rpm (KNDS Leopard 2 data; Jane\'s Armour and Artillery)'),
    Engine('6V53', ('Detroit Diesel 6V53 (158 kW)', '底特律柴油 6V53（158 千瓦）', '底特律柴油 6V53（158 千瓦）',
                    'デトロイト・ディーゼル 6V53（158 kW）'), 'vehicle', 1.0, 158.0,
           'M113A1 / M163: 212 hp (158 kW) at 2,800 rpm (US Army TM 9-2350-261-10)'),
    Engine('VTA903T', ('Cummins VTA-903T 660 (492 kW)', '康明斯 VTA-903T 660（492 千瓦）', '康明斯 VTA-903T 660（492 千瓦）',
                       'カミンズ VTA-903T 660（492 kW）'), 'vehicle', 1.2, 492.0,
           'AS-90: 660 hp (492 kW) (BAE Systems AS-90 data; Jane\'s Armour and Artillery)'),
    Engine('V92S2', ('V-92S2 (736 kW)', 'V-92S2（736 千瓦）', 'V-92S2（736 千瓦）', 'V-92S2（736 kW）'), 'vehicle', 1.2, 736.0,
           'T-90A / BMPT: 1,000 hp (736 kW) (Uralvagonzavod data)'),
    Engine('V46_6', ('V-46-6 (574 kW)', 'V-46-6（574 千瓦）', 'V-46-6（574 千瓦）', 'V-46-6（574 kW）'), 'vehicle', 1.4, 574.0,
           '2S6M Tunguska: 780 hp (574 kW) (Jane\'s Land-Based Air Defence)'),
    Engine('HL230', ('Maybach HL 230 P45 (515 kW)', '迈巴赫 HL 230 P45（515 千瓦）', '邁巴赫 HL 230 P45（515 千瓦）',
                     'マイバッハ HL 230 P45（515 kW）'), 'vehicle', 1.5, 515.0,
           'Tiger II / Sturmtiger: 700 PS (515 kW) at 3,000 rpm (Jentz & Doyle, Germany\'s Tiger Tanks)'),
    Engine('MT881', ('MTU MT 881 Ka-500 (736 kW)', 'MTU MT 881 Ka-500（736 千瓦）', 'MTU MT 881 Ka-500（736 千瓦）',
                     'MTU MT 881 Ka-500（736 kW）'), 'vehicle', 1.6, 736.0,
           'PzH 2000: 1,000 hp (736 kW) (KNDS PzH 2000 data)'),
    Engine('V84MS', ('V-84MS (618 kW)', 'V-84MS（618 千瓦）', 'V-84MS（618 千瓦）', 'V-84MS（618 kW）'), 'vehicle', 1.7, 618.0,
           'T-72B / TOS-1A: 840 hp (618 kW) (Jane\'s Armour and Artillery)'),
    Engine('2DG8M', ('2DG-8M (736 kW)', '2DG-8M（736 千瓦）', '2DG-8M（736 千瓦）', '2DG-8M（736 kW）'), 'vehicle', 2.2, 736.0,
           'Object 279: 1,000 hp (736 kW) (Kubinka tank museum placard; Solyankin et al., Soviet heavy tanks)'),
    Engine('QSB45', ('Cummins QSB4.5 (119 kW)', '康明斯 QSB4.5（119 千瓦）', '康明斯 QSB4.5（119 千瓦）',
                     'カミンズ QSB4.5（119 kW）'), 'crawler', 0.07, 119.0,
           'Cummins QSB4.5 industrial rating 160 hp (119 kW) (Cummins spec sheet)'),
    Engine('QSB67', ('Cummins QSB6.7 (194 kW)', '康明斯 QSB6.7（194 千瓦）', '康明斯 QSB6.7（194 千瓦）',
                     'カミンズ QSB6.7（194 kW）'), 'crawler', 0.45, 194.0,
           'Cummins QSB6.7 industrial rating 260 hp (194 kW) (Cummins spec sheet)'),
    Engine('QSL9', ('Cummins QSL9 (250 kW)', '康明斯 QSL9（250 千瓦）', '康明斯 QSL9（250 千瓦）', 'カミンズ QSL9（250 kW）'),
           'crawler', 3.1, 250.0, 'Cummins QSL9 industrial rating 335 hp (250 kW) (Cummins spec sheet)'),
    Engine('QSX15', ('Cummins QSX15 (448 kW)', '康明斯 QSX15（448 千瓦）', '康明斯 QSX15（448 千瓦）', 'カミンズ QSX15（448 kW）'),
           'crawler', 3.1, 448.0, 'Cummins QSX15 industrial rating 600 hp (448 kW) (Cummins spec sheet)'),
)

# --- Hulls ---
_MAIN = ('main', 'twin')
_SINGLE = (((('r', 0),), (), (), ()), (_MAIN, (), (), ()))
_KEPLER = (((('l', 0), ('r', 1)), (), (), ()), (_MAIN, (), (), ()))
_EPSILON = (((('r', 0),), (('r', 1), ('r', 2)), (), ()), (_MAIN, ('sub',), (), ()))
_TITAN = (((('r', 0),), (('r', 1), ('r', 2)), (('r', 3),), (('l', 4), ('r', 5))), (_MAIN, ('sub',), ('sub',), ('side',)))
_CRAWLER = (((('r', 2),), (('l', 1),), (('r', 0),), ()), (('arm',), ('arm',), ('gatling',), ()))
_FIXED = (((), (), (), ()), ((), (), (), ()))
_NO = ('-', '-', '-')

_S_TYPE10 = Spec('Type 10 MBT', 44000.0, 3.24, 2.30, 70.0, f'{_TYPE10}: 44 t, 3.24 m wide, 2.30 m high, 70 km/h')
_S_M270 = Spec('M270 MLRS', 24950.0, 2.97, 2.59, 64.0,
               'Lockheed Martin M270 fact sheet / FM 6-60: 24.95 t combat loaded, 2.97 m wide, 2.59 m high (stowed), 64 km/h')
_S_GEPARD = Spec('Flakpanzer Gepard 1A2', 47500.0, 3.71, 3.01, 65.0,
                 'Krauss-Maffei Gepard data / Jane\'s: 47.5 t, 3.71 m wide, 3.01 m high (search radar folded), 65 km/h')
_S_M163 = Spec('M163 VADS', 12310.0, 2.85, 2.74, 67.0, 'US Army TM 9-2350-261-10 (M163A1): 12.31 t, 2.85 m wide, 2.74 m high, 67 km/h')


def _plugin(kind: str, labels: tuple[str, ...], level: float, engine: str, spec: Spec) -> Hull:
    return Hull(kind.upper(), f'EDF6VC_{kind.upper()}.SGO', labels, 'vehicle', level, *_FIXED, ('-',) + _NO, engine, spec,
                plugin=True)


HULLS = (
    Hull('BLACKER', 'V505_TANK.SGO', ('Blacker', '布莱克战车', '布萊克戰車', 'ブラッカー'), 'vehicle', 0.239999995, *_SINGLE,
         ('H105',) + _NO, '8VA34', _S_TYPE10,
         ('V505_TANK_AI.SGO', 'V505_TANK_EDF4.SGO', 'V505_TANK_EDF5.SGO', 'V505_TANK_MISSION.SGO')),
    Hull('BLACKER_NO6', 'V505_TANK_EDF6BENEFITS.SGO', ('Blacker No. 6', '布莱克战车 ６号', '布萊克戰車 ６號', 'ブラッカー ナンバー６'),
         'vehicle', 0.239999995, *_SINGLE, ('DISPERSAL',) + _NO, '8VA34', _S_TYPE10),
    Hull('BLACKER_E11', 'V505_TANK_MPACK2.SGO', ('Blacker E11 Early', '布莱克战车Ｅ１１早期型', '布萊克戰車Ｅ１１早期型',
         'ブラッカーＥ１１アーリー'), 'vehicle', 4.44999981, *_SINGLE, ('LH140',) + _NO, '8VA34', _S_TYPE10),
    Hull('VARIUS', 'V601_TANK.SGO', ('Varius', '霸里亚斯', '霸里亞斯', 'バリアス'), 'vehicle', 0.800000012, *_SINGLE, ('HP120',) + _NO,
         'MB873', Spec('Leopard 2A6', 62300.0, 3.75, 3.00, 68.0,
                       'KNDS Leopard 2A6 data / Jane\'s: 62.3 t, 3.75 m wide, 3.00 m high, 68 km/h'), ('V601_TANK_AI.SGO',)),
    Hull('EPSILON', 'VEHICLE403_TANK.SGO', ('Epsilon Self-Propelled Railgun', '艾普瑟隆移动电磁炮', '艾普瑟隆移動電磁砲',
         'イプシロン自走レールガン'), 'vehicle', 0.400000006, *_EPSILON, ('RAILGUN', 'MG', '-', '-'), '10ZG32',
         Spec('Type 90 MBT', 50200.0, 3.40, 2.30, 70.0, 'Japan MoD / Mitsubishi Heavy Industries Type 90 data: 50.2 t, 3.40 m wide, '
              '2.30 m high, 70 km/h'), ('VEHICLE403_TANK_AI.SGO', 'VEHICLE403_TANK_MISSION.SGO')),
    Hull('TITAN', 'VEHICLE404_BIGTANK.SGO', ('B651 Titan', 'Ｂ６５１泰坦', 'Ｂ６５１泰坦', 'Ｂ６５１タイタン'), 'vehicle', 0.479999989,
         *_TITAN, ('REQUIEM', 'SUB_HOWITZER', 'HULL_MG', 'SIDE_GRENADE'), 'MB509',
         Spec('Panzer VIII Maus', 188000.0, 3.67, 3.63, 20.0, 'Jentz & Doyle, Panzer Tracts 6-4 (Maus): 188 t, 3.67 m wide, '
              '3.63 m high, 20 km/h (design)'), ('VEHICLE404_BIGTANK_AI.SGO',)),
    Hull('NAEGLING', 'VEHICLE402_ROCKET.SGO', ('Naegling Self-Propelled Missile Launcher', '尼库林格移动飞弹', '尼庫林格移動飛彈',
         'ネグリング自走ミサイル'), 'vehicle', 0.270000011, *_SINGLE, ('MISSILE_CANNON',) + _NO, 'VTA903', _S_M270,
         ('VEHICLE402_ROCKET_AI.SGO',)),
    Hull('NAEGLING_NO6', 'V402_ROCKET_EDF6BENEFITS.SGO', ('Naegling No. 6', '尼库林格 ６号', '尼庫林格 ６號', 'ネグリング ナンバー６'),
         'vehicle', 0.239999995, *_SINGLE, ('MISSILE_CANNON',) + _NO, 'VTA903', _S_M270),
    Hull('EMC', 'V510_MASER.SGO', ('EMC', 'ＥＭＣ', 'ＥＭＣ', 'ＥＭＣ'), 'vehicle', 0.479999989, *_SINGLE, ('ATOMIC_RAY',) + _NO, 'V46_1',
         Spec('2S7 Pion', 46500.0, 3.38, 3.00, 50.0, 'Jane\'s Armour and Artillery (2S7): 46.5 t, 3.38 m wide, 3.00 m high, 50 km/h'),
         ('V510_MASER_AI.SGO', 'V510_MASER_AI2.SGO', 'V510_MASER_MISSION.SGO', 'V510_MASER_MISSION_M092.SGO')),
    Hull('KEPLER', 'V603_FLAK.SGO', ('KG6 Kepler', 'ＫＧ６克卜勒', 'ＫＧ６克卜勒', 'ＫＧ６ケブラー'), 'vehicle', 0.119999997, *_KEPLER,
         ('FLAK',) + _NO, 'MB838', _S_GEPARD, ('V603_FLAK_AI.SGO', 'V603_FLAK_MISSION.SGO', 'V603_FLAK_WEAK_AI.SGO')),
    _plugin('artillery', ('Self-Propelled Howitzer', '自行榴弹炮', '自行榴彈砲', '自走榴弾砲'), 1.2, 'VTA903T', Spec('AS-90', 45000.0, 3.50, 3.00, 55.0, 'BAE Systems AS-90 data / Jane\'s: 45 t, 3.50 m wide, 3.00 m high, 55 km/h')),
    _plugin('vulcan', ('M163 Vulcan', 'M163 火神防空车', 'M163 火神防空車', 'M163 バルカン対空車両'), 1.0, '6V53', _S_M163),
    _plugin('bmpt', ('BMPT Tank Support Vehicle', 'BMPT 坦克支援车', 'BMPT 戰車支援車', 'BMPT 戦車支援戦闘車'), 1.2, 'V92S2', Spec('BMPT Terminator', 47000.0, 3.46, 3.37, 60.0, 'Uralvagonzavod BMPT data: 47 t, 3.46 m wide, 3.37 m high, 60 km/h')),
    _plugin('gdf005', ('GDF-005 Twin 35 mm', 'GDF-005 双联高炮', 'GDF-005 雙聯高砲', 'GDF-005 連装高射機関砲'), 1.2, 'MB838', _S_GEPARD),
    _plugin('quadvulcan', ('Quad Vulcan', '四联装火神防空车', '四聯裝火神防空車', '4連装バルカン対空車両'), 1.4, '6V53', _S_M163),
    _plugin('tunguska', ('2S6 Tunguska', '2S6 通古斯卡防空车', '2S6 通古斯卡防空車', '2S6 ツングースカ'), 1.4, 'V46_6', Spec('2S6M Tunguska', 34000.0, 3.24, 3.36, 65.0, 'Jane\'s Land-Based Air Defence (2S6M): 34 t, 3.24 m wide, 3.36 m high (radar stowed), 65 km/h')),
    _plugin('sturmtiger', ('Sturmtiger', '突击虎', '突擊虎', 'シュトゥルムティーガー'), 1.5, 'HL230', Spec('Sturmtiger', 65000.0, 3.57, 2.85, 40.0, 'Jentz & Doyle, Panzer Tracts 8 (Sturmmoerser): 65 t, 3.57 m wide, 2.85 m high, 40 km/h')),
    _plugin('pzh2000', ('PzH 2000', 'PzH 2000 自行榴弹炮', 'PzH 2000 自走榴彈砲', 'PzH 2000 自走榴弾砲'), 1.6, 'MT881', Spec('PzH 2000', 55800.0, 3.58, 3.06, 60.0, 'KNDS PzH 2000 data: 55.8 t, 3.58 m wide, 3.06 m high, 60 km/h')),
    _plugin('tos1', ('TOS-1 Buratino', 'TOS-1 喷火兵火箭炮', 'TOS-1 噴火兵火箭砲', 'TOS-1 ブラチーノ'), 1.7, 'V84MS', Spec('TOS-1A', 45300.0, 3.46, 2.22, 60.0, 'Jane\'s Armour and Artillery (TOS-1A): 45.3 t, 3.46 m wide, 2.22 m high, 60 km/h')),
    _plugin('patriot', ('MIM-104 Patriot', '爱国者防空导弹', '愛國者防空飛彈', 'パトリオット対空ミサイル'), 2.0, 'VTA903', _S_M270),
    _plugin('apocalypse', ('Apocalypse Tank', '天启坦克', '天啟坦克', 'アポカリプス戦車'), 2.2, '2DG8M', Spec('Object 279', 60000.0, 3.40, 2.48, 55.0, 'Kubinka tank museum placard (Object 279): 60 t, 3.40 m wide, 2.48 m high, 55 km/h')),
    # The Depth Crawler: a walker (src/ground_drive.h: its speed from LEG_COT and LEG_FROUDE, not tracks); the mass is the
    # plugin's own for it (src/vehicleram.h), its frontal area unused.
    Hull('CRAWLER', 'VEHICLE502_GROUNDROBO.SGO', ('Depth Crawler', '深渊爬行战车', '深淵爬行戰車', 'デプスクロウラー'), 'crawler',
         0.0700000003, *_CRAWLER, ('COMPACT_CANNON', 'COMPACT_CANNON', 'FK200', '-'), 'QSB45',
         Spec('legged walker', 10000.0, 3.0, 3.0, 0.0, 'src/vehicleram.h 502_GroundRobo: 10 t; speed: LEG_COT / LEG_FROUDE'),
         ('VEHICLE502_GROUNDROBOGOLD.SGO',)),
)
PLUGIN_KINDS = tuple(h.token.lower() for h in HULLS if h.plugin)

FAMILY_OF_REQUEST: dict[str, str] = {}
WEAPON_BY = {w.token: w for w in WEAPONS}
ENGINE_BY = {e.token: e for e in ENGINES}
HULL_BY = {h.token: h for h in HULLS}
REQUEST_BY = {r.token: r for r in REQUESTS}
HULL_OF_FILE = {f: h.token for h in HULLS for f in (h.file, *h.aliases)}


def hull_of_request(r: Request) -> Hull:
    return HULL_BY[HULL_OF_FILE[r.vehicle]]


def family_of(r: Request) -> str:
    return hull_of_request(r).family


def base_request(h: Hull) -> Request | None:
    """A stock hull's lowest request (its setup is the hull's when a request of another hull takes it); None: a plugin hull
    (its own SGO's setup)."""
    mine = [r for r in REQUESTS if HULL_OF_FILE[r.vehicle] == h.token]
    return min(mine, key=lambda r: (cents(r.level), r.token)) if mine else None


class Invalid(ValueError):
    """A value the plugin refuses: args (Chinese, English)."""


def f32(x: float) -> float:
    return struct.unpack('<f', struct.pack('<f', x))[0]


def cents(level: float) -> int:
    return int(round(level * 100))


def fits(w: Weapon, slot: int, h: Hull) -> bool:
    """`w` goes into slot `slot` of hull `h` (its family, the slot's rows and mounts)."""
    return 0 <= slot < SLOT_COUNT and w.family == h.family and bool(h.slots[slot]) and w.mount in h.accepts[slot]


def allowed(w: Weapon, slot: int, h: Hull, r: Request) -> bool:
    return fits(w, slot, h) and cents(w.level) <= cents(r.level)


def hull_allowed(h: Hull, r: Request) -> bool:
    return h.family == family_of(r) and cents(h.level) <= cents(r.level)


def engine_allowed(e: Engine, r: Request) -> bool:
    return e.family == family_of(r) and cents(e.level) <= cents(r.level)


def weapon_path(w: Weapon, side: str) -> str:
    return f'app:/weapon/{w.stem}.sgo' if w.single else f'app:/weapon/{w.stem}_{side}.sgo'


@dataclass(frozen=True)
class Ground:
    """One loadout (src/ground_loadout.h, the MechLoadout shape): tokens, '' for '-'."""
    request: str
    hull: str = ''
    weapons: tuple[str, ...] = ('', '', '', '')
    engine: str = ''

    def hull_row(self) -> Hull:
        return HULL_BY[self.hull] if self.hull else hull_of_request(REQUEST_BY[self.request])

    def engine_row(self) -> Engine:
        return ENGINE_BY[self.engine or self.hull_row().engine]

    def own_hull(self) -> bool:
        return self.hull_row() is hull_of_request(REQUEST_BY[self.request])

    def weapon_in(self, slot: int) -> str:
        """The weapon slot `slot` carries ('' none): its own, else the request's own (its hull) or the hull's."""
        t = self.weapons[slot] or (REQUEST_BY[self.request].slots if self.own_hull() else self.hull_row().stock)[slot]
        return '' if t == NONE else t


def check(g: Ground, family: str | None = None) -> None:
    """Raises Invalid unless `g` is one the plugin accepts (support_loadout.h ParseGroundLoadout's rules); `family`, given:
    the body's (a crawler loadout under OWN_GROUND is refused)."""
    req = REQUEST_BY.get(g.request)
    if req is None:
        raise Invalid(f'未知的载具请求：{g.request}', f'not a ground vehicle request: {g.request}')
    fam = family_of(req)
    if family and fam != family:
        raise Invalid(f'请求不是这一类载具的：{g.request}', f'the request is not of this kind of vehicle: {g.request}')
    if g.hull:
        h = HULL_BY.get(g.hull)
        if h is None:
            raise Invalid(f'未知的车体：{g.hull}', f'not a hull: {g.hull}')
        if h.family != fam:
            raise Invalid(f'车体不是这一类载具的：{g.hull}', f'the hull is not of this kind of vehicle: {g.hull}')
        if not hull_allowed(h, req):
            raise Invalid(f'车体等级高于底座请求：{g.hull}', f'a hull above the request\'s level: {g.hull}')
    h = g.hull_row()
    if len(g.weapons) != SLOT_COUNT:
        raise Invalid('载具有 4 个武器槽', 'a ground vehicle has 4 weapon slots')
    for slot, t in enumerate(g.weapons):
        if not t:
            continue
        w = WEAPON_BY.get(t)
        if w is None:
            raise Invalid(f'未知的载具武器：{t}', f'not a ground vehicle weapon: {t}')
        if not fits(w, slot, h):
            raise Invalid(f'第 {slot + 1} 槽装不了：{t}', f'slot {slot + 1} cannot take: {t}')
        if not allowed(w, slot, h, req):
            raise Invalid(f'武器等级高于底座请求：{t}', f'a weapon above the request\'s level: {t}')
    if g.engine:
        e = ENGINE_BY.get(g.engine)
        if e is None:
            raise Invalid(f'未知的引擎：{g.engine}', f'not an engine: {g.engine}')
        if e.family != fam:
            raise Invalid(f'引擎不是这一类载具的：{g.engine}', f'the engine is not of this kind of vehicle: {g.engine}')
        if not engine_allowed(e, req):
            raise Invalid(f'引擎等级高于底座请求：{g.engine}', f'an engine above the request\'s level: {g.engine}')


def parse(tokens: list[str], family: str) -> Ground:
    """A SupportVehicle_OWN_GROUND / OWN_CRAWLER value's tokens into a Ground; Invalid when the plugin would refuse it."""
    if len(tokens) != FIELDS:
        raise Invalid('写成 底座请求,车体,槽1,槽2,槽3,槽4,引擎（7 项，原样写 -）',
                      'write REQUEST,HULL,SLOT1,SLOT2,SLOT3,SLOT4,ENGINE (7 items, - as it comes)')
    t = ['' if x.strip() == NONE else x.strip().upper() for x in tokens]
    if not t[0]:
        raise Invalid('第一项是底座请求', 'the first item is the request')
    g = Ground(t[0], t[1], tuple(t[2:6]), t[6])
    check(g, family)
    return g


def format_ground(g: Ground) -> str:
    return ','.join(x or NONE for x in (g.request, g.hull, *g.weapons, g.engine))


def stock(r: Request) -> Ground:
    return Ground(r.token)


def _index(table: tuple, token: str) -> int:
    return 0 if not token else [x.token for x in table].index(token) + 1


def variant(g: Ground) -> int:
    """support_loadout.h LoadoutVariant of a ground loadout: bit 62 vehicle, 60 ground; bits 0-6 the request, 7-11 the
    hull, 12-16 the engine, 17-40 the four weapons, 6 bits each (1-based, 0 = the hull's / the request's own)."""
    v = VEHICLE | GROUND | _index(REQUESTS, g.request) | _index(HULLS, g.hull) << 7 | _index(ENGINES, g.engine) << 12
    for slot, t in enumerate(g.weapons):
        v |= _index(WEAPONS, t) << (17 + 6 * slot)
    return v


def of_variant(v: int, family: str | None = None) -> Ground | None:
    """support_loadout.h LoadoutOfVariant of a ground loadout: None when it does not decode (the parser's rules)."""
    bits = v & ~(1 << 63)
    flags = VEHICLE | GROUND
    if bits & flags != flags or (bits & ~flags) >> 41:   # src/ground_loadout.h kGroundVariantBits
        return None

    def pick(table: tuple, i: int) -> str | None:
        return '' if not i else table[i - 1].token if i <= len(table) else None

    req = pick(REQUESTS, bits & 127)
    hull, engine = pick(HULLS, bits >> 7 & 31), pick(ENGINES, bits >> 12 & 31)
    weapons = tuple(pick(WEAPONS, bits >> (17 + 6 * s) & 63) for s in range(SLOT_COUNT))
    if not req or hull is None or engine is None or None in weapons:
        return None
    g = Ground(req, hull, weapons, engine)
    try:
        check(g, family)
    except Invalid:
        return None
    return g


# ------------------------------------------------------------------------------------------------ the file
Read = Callable[[str, str], 'bytes | None']   # (folder, name) -> the file, None: not there


def reader(game, mods: str | None) -> Read:
    """The stock requests and hulls from Root.cpk (never their Mods copies: tools/make_stock_stores.py rewrites the stock
    requests with its store rows, which a custom vehicle does not carry); a plugin hull (EDF6VC_*) from `mods`
    (<game>/Mods, where its installer put it)."""
    import os

    def read(folder: str, name: str) -> bytes | None:
        if name.upper().startswith('EDF6VC_'):
            path = os.path.join(mods, folder, name) if mods else None
            if path and os.path.isfile(path):
                with open(path, 'rb') as f:
                    return f.read()
            return None
        try:
            return game.read(folder, name)
        except KeyError:
            return None
    return read


def _load(read: Read, folder: str, name: str) -> dict:
    import sgo
    data = read(folder, name)
    if data is None:
        raise ValueError(f'{folder}/{name} 不在（插件车体要先装好）')
    return sgo.load(data=data)


def _request_setup(read: Read, r: Request) -> list:
    setup = _load(read, 'WEAPON', r.file)['Ammo_CustomParameter'][4][3]
    if not isinstance(setup, list) or len(setup) < 3:
        raise ValueError(f'{r.file} 的设定块不是原版载具请求的样子（被别的 MOD 改过？）')
    return setup


def rows_of(g: Ground) -> list[tuple[int, str]]:
    """(setup row, weapon path) of each slot's own weapon (a '-' slot keeps its row: the setup block's own)."""
    h, out = g.hull_row(), []
    for slot, t in enumerate(g.weapons):
        if t:
            out += [(row, weapon_path(WEAPON_BY[t], side)) for side, row in h.slots[slot]]
    return out


def setup_of(read: Read, g: Ground) -> list:
    """The setup block the vehicle is made with (plain values): its hull's (the request's own when the hull is the
    request's), the request's armour [0], the slots' weapons in their rows."""
    import copy
    req, h = REQUEST_BY[g.request], g.hull_row()
    if h.plugin:
        base = _load(read, 'OBJECT', h.file)['vehicle_setup']
    else:
        base = _request_setup(read, req if g.own_hull() else base_request(h))
    base = copy.deepcopy(base)
    base[0] = copy.deepcopy(_request_setup(read, req)[0])
    for row, path in rows_of(g):
        base[2][row][0] = path
    return base


def _sgo(v: object) -> object:
    import sgo
    if isinstance(v, list):
        return [_sgo(c) for c in v]
    return sgo.Float(struct.pack('<f', v)) if isinstance(v, float) else v


def _dsgo(v: object) -> object:
    return dsgo.Node([_dsgo(c) for c in v]) if isinstance(v, list) else v


def ground_sgo(read: Read, g: Ground) -> bytes:
    """EDF6VC_LO_GROUND_ / _CRAWLER_<variant>.SGO: the hull (SGO or DSGO, written back in its own format) with the setup
    (vehicle_setup and mission_setup, which the summon applies: src/player_vehicle.cpp) and its weapons' preload list."""
    check(g)
    h = g.hull_row()
    data = read('OBJECT', h.file)
    if data is None:
        raise ValueError(f'OBJECT/{h.file} 不在（插件车体要先装好）')
    setup = setup_of(read, g)
    import sgo
    old = sgo.load(data=data).get('resource') or []
    resource = list(dict.fromkeys([*old, *(path for _, path in rows_of(g))]))
    if data[:4] == b'DSGO':
        doc = dsgo.parse(data)
        for key in ('vehicle_setup', 'mission_setup'):
            doc.root.set(key, _dsgo(setup))
        doc.root.set('resource', _dsgo(resource))
        return dsgo.write(doc)
    version, members = sgo.read(data)
    for key in ('vehicle_setup', 'mission_setup'):
        members[key] = _sgo(setup)
    members['resource'] = list(resource)
    return sgo.write_depth_first(version, members)


def check_sgo(made: bytes, hull: bytes, g: Ground) -> None:
    """A ground vehicle file differs from its hull only in its setup (both members, equal, the rows' count and shape the
    hull's) and its preload list."""
    import sgo
    a, b = sgo.load(data=made), sgo.load(data=hull)
    assert set(a) == set(b) | {'mission_setup', 'resource'}, 'the hull\'s members, the setup and the preloads'
    for key in b:
        if key not in ('vehicle_setup', 'mission_setup', 'resource'):
            assert a[key] == b[key], key
    assert a['vehicle_setup'] == a['mission_setup'], 'one setup'
    got, own = a['mission_setup'], b['vehicle_setup']
    assert len(got) == len(own) and len(got[1]) == len(own[1]) and len(got[2]) == len(own[2]), 'the hull\'s setup shape'
    for row, path in rows_of(g):
        assert got[2][row][0] == path, (row, path)
    for path in (p for _, p in rows_of(g)):
        assert path in a['resource'], path
