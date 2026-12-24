"""Order of battle shared by mission generators. Keys are OBJECT stems."""
from __future__ import annotations

from dataclasses import dataclass
from math import isfinite


@dataclass(frozen=True)
class Team:
    leader: str
    member: str
    size: int = 4


@dataclass(frozen=True)
class Force:
    teams: tuple[Team, ...] = ()
    vehicles: tuple[str, ...] = ()
    aircraft: tuple[str, ...] = ()

    @property
    def personnel(self):
        return sum(t.size for t in self.teams)

    @property
    def strength(self):
        return self.personnel + 8 * len(self.vehicles) + 12 * len(self.aircraft)


RIFLE = Team('aiarmysoldier_s_af_leader', 'aiarmysoldier_s_follower1')
HEAVY = Team('aiheavyarmor_sc_leader', 'aiheavyarmor_sc')
WING = Team('aipalewing_lance_leader', 'aipalewing_lance')
HQ = Team('edf6vc_airraider_leader', RIFLE.member)
SQUAD = (RIFLE, RIFLE, HEAVY)
PLATOON = SQUAD * 3 + (HQ,)
# The specified components sum to 148, including two full fire-support squads.
COMPANY = PLATOON * 3 + (HEAVY,) * 3 + (WING,) * 3 + (HQ,)
TANK, TITAN, FRAME, AA = 'v505_tank_ai', 'vehicle404_bigtank_ai', 'v504_begaruta_ai', 'edf6vc_quadvulcan'
ARMOR = (TANK,) * 4
TANK_COMPANY = ARMOR * 3 + (TANK,) * 2
HEAVY_COMPANY = (TITAN,) * 8 + (FRAME,) * 4 + (TITAN,) * 2
AIR_DEFENCE = (AA,) * 4
PAIR = ('edf6vc_jet_fighter',) * 2
FLIGHT = PAIR * 2
HELICOPTERS = ('edf6vc_heli_506',) * 2 + ('edf6vc_heli_410',) * 2
COMBINED = Force(COMPANY, TANK_COMPANY + AIR_DEFENCE, HELICOPTERS)
# Each element is a separate echelon. Background infantry battalions have no spawn entry.
FORMATIONS = {
    '组': (Force((RIFLE,)),), '班': (Force(SQUAD),), '排': (Force(PLATOON),),
    '连': (Force(COMPANY),), '装甲排': (Force(vehicles=ARMOR),),
    '装甲连': (Force(vehicles=TANK_COMPANY),), '重装连': (Force(vehicles=HEAVY_COMPANY),),
    '防空排': (Force(vehicles=AIR_DEFENCE),), '泰坦护卫': (Force(SQUAD, (TITAN,)),),
    '陆舰护卫': (Force(SQUAD, ('edf6vc_land_battleship',)),),
    '双机': (Force(aircraft=PAIR),), '小队': (Force(aircraft=FLIGHT),),
    '中队': (Force(aircraft=FLIGHT*3),), '直升机分队': (Force(aircraft=HELICOPTERS),),
    '巡逻队': (Force(SQUAD, (TANK,)),), '加强排': (Force(PLATOON, ARMOR),),
    '合成连': (COMBINED,), '合成营': (COMBINED,) * 3,
    '撤退纵队': (Force(SQUAD, HEAVY_COMPANY[:4] + ARMOR + HEAVY_COMPANY[-2:]),
             Force(SQUAD, HEAVY_COMPANY[8:12]), Force(vehicles=ARMOR)),
}


def formation(name, survivors=6):
    if name == '残部':
        if not 3 <= survivors <= 8:
            raise ValueError('Remnant needs 3..8 survivors')
        return (Force((Team(RIFLE.leader, RIFLE.member, survivors),)),)
    return FORMATIONS[name]


THREAT = {
    'e650_giantant01': 1, 'e650_giantant02b': 2, 'e651_spider01_light': 2,
    'giantbee01charge': 2, 'e507_goldufo': 3, 'e503_frog_af': 4, 'e503_frog_lc': 6,
    'e503_armorfrog_af': 7, 'e601_martian_gs': 8, 'e513_shieldbearer': 10,
    'hector301cc': 12, 'deiroi401': 16, 'e602_berserker_large': 16,
    'e503_armorfrog_lc_leader': 9, 'e601_martian_ggss': 12,
    'e508_carrier': 30, 'e505_generator': 24, 'monster501': 90,
    'edf6vc_jet_enemy_fighter': 12, 'edf6tr_jet_enemy_fighter_mission': 12,
    'e510_fortress': 160, 'alien4legtank301': 140, 'uforobo401': 100,
}
SWARM = 12
BASE_POINTS = {'小关': 60, '标准': 160, '大关': 480, '会战': 1440}


def budget(tier, players=1, difficulty=1.0):
    if players < 1 or not isfinite(difficulty) or difficulty <= 0:
        raise ValueError('Invalid mission settings')
    return int(BASE_POINTS[tier] * (9 + players) * difficulty / 10 + 1e-8)


# Only the variable groups draw from the wave budget. Scripted bosses and
# generators retain their mission triggers. Distribute the spare points by
# weight after reserving one enemy per spawn. Difficulty is the EDF enum.
def wave_terms(tier, groups, leader_cost=0):
    """GroupSize's arguments for each group."""
    costs = [THREAT[k] for k, _ in groups]
    total = sum(w for _, w in groups)
    if not total or min(w for _, w in groups) <= 0 or sum(costs) + leader_cost > .9 * BASE_POINTS[tier]:
        raise ValueError('Invalid wave weights or insufficient budget')
    return [(BASE_POINTS[tier], sum(costs) + leader_cost, w, total * cost) for (_, w), cost in zip(groups, costs)]


def wave_counts(tier, groups, leader_cost=0):
    return ['GroupSize({}, {}, {}, {})'.format(*t) for t in wave_terms(tier, groups, leader_cost)]


def group_size(base, reserved, weight, divisor, players, difficulty):
    """SCRIPT's GroupSize, for what looks at a script's waves from outside."""
    points = base * (9 + difficulty) * (9 + players) // 100
    return max(1, min(SWARM, 1 + int((points - reserved) * weight / divisor)))


SCRIPT = f"""
int GroupSize(int base, int reserved, int weight, int divisor)
{{
    int players = int(PlayerCount());
    int difficulty = int(GetDifficulty());
    int points = base * (9 + difficulty) * (9 + players) / 100;
    int n = 1 + (points - reserved) * weight / divisor;
    if (n < 1) return 1;
    if (n > {SWARM}) return {SWARM};
    return n;
}}
"""


def allocate(tier, groups, players=1, difficulty=1.0):
    """Split wave points by authored weights. Keep every lane and cap a swarm at 12."""
    points = budget(tier, players, difficulty)
    total = sum(weight for _, weight in groups)
    costs = [THREAT[kind] for kind, _ in groups]
    if sum(costs) > points or any(weight <= 0 for _, weight in groups):
        raise ValueError('Wave cannot fund all groups')
    extra = points - sum(costs)
    return [min(SWARM, 1 + extra * weight // (total * cost))
            for (_, weight), cost in zip(groups, costs)]


def balance(echelons, points):
    ratio = sum(f.strength for f in echelons) / points
    return next(label for minimum, label in ((2, '碾压'), (1.25, '优势'), (.8, '均势'), (.5, '劣势'), (0, '绝境'))
                if ratio >= minimum)
