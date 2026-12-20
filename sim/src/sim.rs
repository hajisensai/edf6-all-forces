//! 模拟内核：固定步长、单线程、确定性（同一场景 + 同一种子 → 逐位相同的结果）。
//!
//! - 不用 HashMap 迭代顺序；所有遍历按下标；随机数只来自本局的 [`Rng`]。
//! - 热路径不分配：空间哈希、待结算弹药、路径缓冲都复用。
//! - 射击不模拟真实弹道：开火时按散布与目标体型算命中概率，弹速有限时按飞行时间延后结算，并按目标横移量降低命中率；
//!   没打中的弹落在目标附近，爆炸照样波及（含误伤）。

use crate::goal::{self, Kind, Order};
use crate::level::{self, LevelState, Multipliers};
use crate::map::{Grid, V2};
use crate::rng::Rng;
use crate::scenario::*;
use serde::Serialize;
use std::collections::BTreeMap;

pub const NONE: u32 = u32::MAX;

/// 队形里第 slot 个位置相对队形中心的偏移：黄金角螺旋，间距按单位半径。
fn formation_offset(radius: f32, slot: u32) -> V2 {
    let k = slot as f32;
    let spacing = (radius * 3.0).max(2.0);
    let ang = k * 2.399_963; // 黄金角
    let rad = spacing * k.sqrt();
    [rad * ang.cos(), rad * ang.sin()]
}

fn dist2(a: V2, b: V2) -> f32 {
    (a[0] - b[0]).powi(2) + (a[1] - b[1]).powi(2)
}
fn dist(a: V2, b: V2) -> f32 {
    dist2(a, b).sqrt()
}

// ---------------------------------------------------------------------------------------------------------------------
// 编译：场景 → 下标化的只读数据（所有局共用）

#[derive(Clone, Debug)]
pub struct TypeInfo {
    pub name: String,
    pub def: UnitType,
    pub melee_behavior: bool,
    pub max_range: f32,
    /// 能不能打 [地面目标, 空中目标]（武器的 targets 与近战合起来）。
    pub hits: [bool; 2],
}

#[derive(Clone, Debug)]
pub struct PlacementC {
    pub parent: Option<usize>,
    pub mounted: bool,
    pub platform: bool,
    pub prefer_group: Option<usize>,
    pub side: Side,
    pub ty: usize,
    pub count: u32,
    pub at: V2,
    pub spread: f32,
    pub squad: usize,
    pub groups: Vec<usize>,
    pub mult: Multipliers,
    pub time: f32,
    pub group_below: Option<(usize, u32)>,
    pub skip_if_full: bool,
    pub total_waves: u32,
    pub interval: f32,
}

#[derive(Clone, Debug)]
pub struct PlayerC {
    pub name: String,
    pub ty: usize,
    pub at: V2,
    pub policy: PlayerPolicy,
    pub retreat_hp: f32,
    pub squad: usize,
    pub mult: Multipliers,
}

#[derive(Clone, Debug)]
pub struct SquadC {
    pub name: String,
    pub side: Side,
    pub base: goal::Base,
    /// escort 的护送对象（小队下标）。
    pub escort: Option<usize>,
    /// 出生点（follow 没有玩家可跟时原地待命的点）。
    pub start: V2,
    pub player: bool,
}

#[derive(Clone, Debug)]
pub enum CommandC {
    SetBase(goal::Base, Option<usize>),
    Order(goal::Command),
    Cancel,
}

#[derive(Clone, Debug)]
pub enum CondC {
    Annihilate,
    Hold { point: V2, radius: f32, seconds: f32 },
    PlayersDead,
}

/// 粗算战力：Σ 血量 × 持续 DPS（含增援全部波次）。
#[derive(Clone, Copy, Debug, Default, Serialize)]
pub struct Power {
    pub friend_npc: f64,
    pub enemy: f64,
    pub player: f64,
    pub friend_npc_count: u32,
    pub enemy_count: u32,
    pub player_count: u32,
    /// 摆放的单位（两边，含后续波次，不含玩家替身）里，类型标了 `placeholder`（攻击是占位值）的个数 / 总数。
    pub placeholder_units: u32,
    pub placed_units: u32,
}

/// 占位单位占比超过它时，结果打警告。
pub const PLACEHOLDER_WARN: f64 = 0.2;

impl Power {
    pub fn placeholder_share(&self) -> f64 {
        if self.placed_units > 0 {
            self.placeholder_units as f64 / self.placed_units as f64
        } else {
            0.0
        }
    }

    pub fn ratio(&self) -> f64 {
        if self.enemy > 0.0 {
            self.friend_npc / self.enemy
        } else {
            f64::INFINITY
        }
    }
}

pub struct Compiled {
    pub strikes: Vec<(Strike, usize, Option<usize>)>,
    pub name: String,
    pub cfg: SimConfig,
    pub types: Vec<TypeInfo>,
    pub placements: Vec<PlacementC>,
    pub players: Vec<PlayerC>,
    pub squads: Vec<SquadC>,
    pub commands: Vec<(f32, usize, CommandC)>,
    pub friend_conds: Vec<CondC>,
    pub enemy_conds: Vec<CondC>,
    pub cond_names: Vec<String>,
    pub time_limit: f32,
    pub on_timeout: Outcome,
    pub groups: Vec<String>,
    pub level: LevelState,
    pub power: Power,
    pub with_players: bool,
    pub grid: Grid,
    pub heat_w: usize,
    pub heat_h: usize,
    pub bounds: [f32; 4],
    pub intent: Option<Intent>,
}

fn resolve_point(s: &Scenario, p: &PointRef) -> V2 {
    match p {
        PointRef::Xz(v) => *v,
        PointRef::Name(n) => s.map.points[n],
    }
}

fn base_of(s: &Scenario, g: &GoalDef, squad_ix: &BTreeMap<String, usize>) -> (goal::Base, Option<usize>) {
    match g {
        GoalDef::None {} => (goal::Base::default(), None),
        GoalDef::Follow {} => (goal::follow_base(), None),
        GoalDef::Hold { point, radius } => (goal::hold_base(resolve_point(s, point), *radius), None),
        GoalDef::Advance { route, points, radius } => {
            let mut pts: Vec<V2> = Vec::new();
            if let Some(r) = route {
                pts.extend(s.map.routes[r].iter().map(|p| resolve_point(s, p)));
            }
            pts.extend(points.iter().map(|p| resolve_point(s, p)));
            (goal::advance_base(&pts, *radius), None)
        }
        GoalDef::Escort { squad, radius } => (goal::escort_base(*radius), Some(squad_ix[squad])),
        GoalDef::Hunt {} => (goal::hunt_base(), None),
    }
}

fn order_of(s: &Scenario, o: &PlayerOrder) -> goal::Command {
    let order = match o.kind {
        OrderKind::Move => Order::Move,
        OrderKind::Guard => Order::Guard,
        OrderKind::AttackMove => Order::AttackMove,
    };
    goal::Command { order, at: resolve_point(s, &o.at) }
}

pub fn compile(s: &Scenario, with_players: bool) -> Result<Compiled, String> {
    s.validate()?;
    let type_ix: BTreeMap<String, usize> = s.unit_types.keys().enumerate().map(|(i, k)| (k.clone(), i)).collect();
    let types: Vec<TypeInfo> = s
        .unit_types
        .iter()
        .map(|(k, t)| {
            let melee_behavior = match t.behavior {
                Behavior::Melee => true,
                Behavior::Ranged => false,
                Behavior::Auto => t.weapons.is_empty(),
            };
            let max_range = t.weapons.iter().map(|w| w.range).fold(0.0f32, f32::max).max(t.melee.as_ref().map_or(0.0, |m| m.reach));
            let reach = |flying: bool| {
                t.weapons.iter().any(|w| match w.targets {
                    TargetFilter::Any => true,
                    TargetFilter::Ground => !flying,
                    TargetFilter::Air => flying,
                }) || (t.melee.is_some() && (!flying || t.flying))
            };
            TypeInfo { name: k.clone(), def: t.clone(), melee_behavior, max_range, hits: [reach(false), reach(true)] }
        })
        .collect();
    // 小队：按首次出现顺序（摆放顺序，然后玩家）
    let mut squad_ix: BTreeMap<String, usize> = BTreeMap::new();
    let mut squads: Vec<SquadC> = Vec::new();
    for pl in &s.placements {
        let name = pl.squad.clone().unwrap_or_else(|| pl.name.clone());
        if !squad_ix.contains_key(&name) {
            squad_ix.insert(name.clone(), squads.len());
            let at = resolve_point(s, &pl.at);
            // 默认：友军 = 自由小队（没有基础目标），敌军 = 搜剿
            let base = if pl.side == Side::Friend { goal::Base::default() } else { goal::hunt_base() };
            squads.push(SquadC { name, side: pl.side, base, escort: None, start: at, player: false });
        }
    }
    let players_on = with_players && !s.players.is_empty();
    if players_on {
        for pd in &s.players {
            squad_ix.insert(pd.name.clone(), squads.len());
            let at = resolve_point(s, &pd.at);
            squads.push(SquadC {
                name: format!("player:{}", pd.name),
                side: Side::Friend,
                base: goal::hold_base(at, goal::K_HOLD_RADIUS),
                escort: None,
                start: at,
                player: true,
            });
        }
    }
    for (k, sd) in &s.squads {
        let i = squad_ix[k];
        (squads[i].base, squads[i].escort) = base_of(s, &sd.goal, &squad_ix);
    }
    let mut commands: Vec<(f32, usize, CommandC)> = Vec::new();
    for c in &s.commands {
        let i = squad_ix[&c.squad];
        if let Some(g) = &c.set_base {
            let (b, e) = base_of(s, g, &squad_ix);
            commands.push((c.time, i, CommandC::SetBase(b, e)));
        }
        if let Some(o) = &c.order {
            commands.push((c.time, i, CommandC::Order(order_of(s, o))));
        }
        if c.cancel_order {
            commands.push((c.time, i, CommandC::Cancel));
        }
    }
    commands.sort_by(|a, b| a.0.partial_cmp(&b.0).unwrap_or(std::cmp::Ordering::Equal)); // 稳定排序：同时刻按书写顺序
    let mut groups: Vec<String> = s.placements.iter().flat_map(|p| p.groups.iter().cloned()).collect();
    groups.sort();
    groups.dedup();
    let group_ix = |g: &str| groups.binary_search_by(|x| x.as_str().cmp(g)).unwrap();

    // 等级与战力：先不带「按友军战力」乘数算一遍友军战力，再定敌方乘数
    let mut lvl = LevelState::new(&s.level);
    let mut power = Power::default();
    for pl in &s.placements {
        let t = &types[type_ix[&pl.unit]];
        let m = level::multipliers(&t.def, pl.side, pl.level, &s.level, &lvl, &s.knobs);
        let n = pl.count * (1 + pl.repeat.as_ref().map_or(0, |r| r.times));
        let p = (t.def.hp * m.hp) as f64 * level::sustained_dps(&t.def, &m) * n as f64;
        if pl.side == Side::Friend {
            power.friend_npc += p;
            power.friend_npc_count += n;
        }
    }
    if let Some(a) = &s.knobs.enemy_hp_by_ally_power {
        let r = (power.friend_npc / a.ref_power).max(0.0) as f32;
        lvl.ally_power_hp = (a.base + a.coef * r.powf(a.exponent)).clamp(a.min, a.max);
    }
    let mut placements = Vec::new();
    for pl in &s.placements {
        let ty = type_ix[&pl.unit];
        let t = &types[ty];
        let m = level::multipliers(&t.def, pl.side, pl.level, &s.level, &lvl, &s.knobs);
        let waves = 1 + pl.repeat.as_ref().map_or(0, |r| r.times);
        if pl.side == Side::Enemy {
            power.enemy += (t.def.hp * m.hp) as f64 * level::sustained_dps(&t.def, &m) * (pl.count * waves) as f64;
            power.enemy_count += pl.count * waves;
        }
        power.placed_units += pl.count * waves;
        if t.def.placeholder {
            power.placeholder_units += pl.count * waves;
        }
        let parent = pl.parent.as_ref().map(|name| {
            s.placements[..placements.len()].iter().position(|p| p.name == *name && p.count == 1 && p.side == pl.side)
                .ok_or_else(|| format!("{}: missing earlier single parent {}", pl.name, name))
        }).transpose()?;
        if pl.mounted && parent.is_none() { return Err(format!("{}: mount requires parent", pl.name)); }
        placements.push(PlacementC {
            parent, mounted: pl.mounted, platform: s.placements.iter().any(|v| v.mounted && v.parent.as_ref()==Some(&pl.name)),
            prefer_group: pl.prefer_group.as_ref().map(|n| group_ix(n)),
            side: pl.side,
            ty,
            count: pl.count,
            at: resolve_point(s, &pl.at),
            spread: pl.spread,
            squad: squad_ix[pl.squad.as_ref().unwrap_or(&pl.name)],
            groups: pl.groups.iter().map(|g| group_ix(g)).collect(),
            mult: m,
            time: pl.trigger.time,
            group_below: pl.trigger.group_below.as_ref().map(|g| (group_ix(&g.group), g.count)),
            skip_if_full: pl.trigger.skip_if_full,
            total_waves: waves,
            interval: pl.repeat.as_ref().map_or(0.0, |r| r.interval),
        });
    }
    let mut players = Vec::new();
    if players_on {
        for pd in &s.players {
            let ty = type_ix[&pd.unit];
            let t = &types[ty];
            let m = level::multipliers(&t.def, Side::Friend, 1.0, &s.level, &lvl, &s.knobs);
            power.player += (t.def.hp * m.hp) as f64 * level::sustained_dps(&t.def, &m);
            power.player_count += 1;
            players.push(PlayerC {
                name: pd.name.clone(),
                ty,
                at: resolve_point(s, &pd.at),
                policy: pd.policy,
                retreat_hp: pd.retreat_hp,
                squad: squad_ix[&pd.name],
                mult: m,
            });
        }
    }
    let conds = |list: &Vec<Cond>| -> Vec<CondC> {
        list.iter()
            .map(|c| match c {
                Cond::Annihilate {} => CondC::Annihilate,
                Cond::Hold { point, radius, seconds } => CondC::Hold { point: resolve_point(s, point), radius: *radius, seconds: *seconds },
                Cond::PlayersDead {} => CondC::PlayersDead,
            })
            .collect()
    };
    let friend_conds = conds(&s.victory.friend);
    let enemy_conds = conds(&s.victory.enemy);
    let name_of = |side: &str, i: usize, c: &Cond| match c {
        Cond::Annihilate {} => format!("{side}[{i}].annihilate"),
        Cond::Hold { .. } => format!("{side}[{i}].hold"),
        Cond::PlayersDead {} => format!("{side}[{i}].players_dead"),
    };
    let mut cond_names: Vec<String> = s.victory.friend.iter().enumerate().map(|(i, c)| name_of("friend", i, c)).collect();
    cond_names.extend(s.victory.enemy.iter().enumerate().map(|(i, c)| name_of("enemy", i, c)));
    let b = s.map.bounds;
    let grid = Grid::new(b, s.sim.grid_cell, &s.map.obstacles, &s.map.heights);
    let heat_w = (((b[2] - b[0]) / s.sim.heat_cell).ceil() as usize).max(1);
    let heat_h = (((b[3] - b[1]) / s.sim.heat_cell).ceil() as usize).max(1);
    let mut strikes = Vec::new();
    for st in &s.strikes {
        let ty = *type_ix.get(&st.source).ok_or_else(|| format!("unknown strike {}", st.source))?;
        let target = st.target.as_ref().map(|name| s.placements.iter().position(|p| p.name == *name)
            .ok_or_else(|| format!("unknown strike target {name}"))).transpose()?;
        if st.time < 0. || st.damage < 0. || st.blast <= 0. { return Err("invalid strike".into()); }
        strikes.push((st.clone(), ty, target));
    }
    strikes.sort_by(|a,b| a.0.time.total_cmp(&b.0.time));
    for t in &types {
        for w in &t.def.weapons {
            if let Some(salvo) = &w.salvo {
                if !(1..=32).contains(&salvo.children) || salvo.delay < 0. || salvo.burst == 0 || salvo.gap < 0. {
                    return Err(format!("invalid salvo {}", w.name));
                }
            }
        }
    }
    Ok(Compiled {
        strikes,
        name: s.name.clone(),
        cfg: s.sim.clone(),
        types,
        placements,
        players,
        squads,
        commands,
        friend_conds,
        enemy_conds,
        cond_names,
        time_limit: s.victory.time_limit,
        on_timeout: s.victory.on_timeout,
        groups,
        level: lvl,
        power,
        with_players: players_on,
        grid,
        heat_w,
        heat_h,
        bounds: b,
        intent: s.intent.clone(),
    })
}

// ---------------------------------------------------------------------------------------------------------------------
// 每局结果

#[derive(Clone, Debug, Serialize, PartialEq)]
pub struct SquadStat {
    pub moving: f32,
    pub engaged: f32,
    pub idle: f32,
    pub arrive: Option<f32>,
    pub supports: u32,
    pub regroups: u32,
}

#[derive(Clone, Debug, Serialize, PartialEq)]
pub struct RunResult {
    pub launches: u32,
    pub children: u32,
    pub screen_locks: u32,
    pub batteries: [u32; 2],
    pub support_hits: u32,
    pub healed: f32,
    pub bombs: u32,
    pub seed: u64,
    pub winner: Outcome,
    pub duration: f32,
    pub over_window: bool,
    pub unresolved: bool,
    pub last_damage: f32,
    pub first_contact: Option<f32>,
    pub firefight: f32,
    /// [阵营][类型]
    pub spawned: [Vec<u32>; 2],
    pub lost: [Vec<u32>; 2],
    pub survivors: [u32; 2],
    pub downs: u32,
    pub revives: u32,
    pub friendly_fire: f32,
    pub dmg_dealt: Vec<f32>,
    pub dmg_taken: Vec<f32>,
    pub friend_damage: f32,
    pub player_damage: f32,
    pub squads: Vec<SquadStat>,
    pub objectives: Vec<Option<f32>>,
    /// 阵亡格：(热力格下标, 阵营)
    pub deaths: Vec<(u32, u8)>,
    pub obstacles_destroyed: u32,
}

// ---------------------------------------------------------------------------------------------------------------------
// 运行时

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
enum UState {
    Up,
    Down,
    Dead,
}

#[derive(Clone, Copy, Debug)]
struct WState {
    ammo: u32,
    cd: f32,
    /// 这个单位这件武器的数值（等级曲线、旋钮已代入）。
    at: level::WeaponAt,
}

struct Unit {
    medical_ammo: u32,
    ty: u16,
    side: u8,
    squad: u16,
    player: i16,
    placement: i32,
    state: UState,
    down_timer: f32,
    downs: u32,
    pos: V2,
    hp: f32,
    max_hp: f32,
    cycle: f32,
    threat: f32,
    eye: f32,
    wstart: u32,
    melee_cd: f32,
    melee_dmg: f32,
    melee_iv: f32,
    target: u32,
    target_los: bool,
    retarget_at: f32,
    last_attacker: u32,
    last_hit_at: f32,
    path: Vec<V2>,
    path_i: usize,
    path_goal: V2,
    path_at: f32,
    path_ver: u32,
    /// 队形偏移（由 slot 与半径定，出生时算好）。
    form: V2,
    revive_prog: f32,
    revive_of: u32,
    acted: bool,
    moved: bool,
}

/// 小队成员此刻怎么走、怎么打（C++：Effective(玩家指令, CommandOf(当前目标)) 交给成员的那一层）。
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Mode {
    /// 跟着玩家（招募小队的默认）。
    Follow,
    /// 守点：敌进半径迎击，清完回位。
    Guard,
    /// 边打边走：射程内有敌就打。
    AttackMove,
    /// 只走（后撤重整、玩家的移动指令）。
    Move,
    /// 追着敌群打。
    Hunt,
}

#[derive(Clone, Copy, Debug)]
struct Drive {
    mode: Mode,
    at: V2,
    radius: f32,
}

struct SquadR {
    goal: goal::State,
    escort: Option<usize>,
    /// 玩家指令（Order::None = 没有）。
    order: goal::Command,
    drive: Drive,
    members: Vec<u32>,
    maxhp_sum: f32,
    /// 带队的（第一个站着的成员；C++ 的 top）、全队中心、站着的人数、血量和（power）、最近一次被敌人打的时刻。
    top: V2,
    center: V2,
    alive: u32,
    power: f32,
    hurt_at: f32,
    stat: SquadStat,
    next_slot: u32,
}

/// 威胁权重：大型敌人算 3（C++：分值 ≥ kLargePoints；这里用碰撞半径 ≥ 4 m 近似），其余算 1。
fn threat_weight(t: &TypeInfo) -> f32 {
    if t.def.radius >= 4.0 {
        3.0
    } else {
        1.0
    }
}

/// 一次威胁列表最多几个（C++ kMaxThreats）。
const MAX_THREATS: usize = 64;
/// 友军压力表最多隔多久重做一次、最多几支（C++ kGoalFriendsMs / kGoalFriendsMost）。
const GOAL_FRIENDS_MS: u64 = 500;
const GOAL_FRIENDS_MOST: usize = 64;

struct PlacementR {
    first: u32,
    waves_left: u32,
    next_time: f32,
}

#[derive(Clone, Copy)]
struct Impact {
    ground: bool,
    time: f32,
    src: u32,
    src_ty: u16,
    src_side: u8,
    src_player: bool,
    target: u32,
    point: V2,
    damage: f32,
    blast: f32,
    ff: bool,
}

/// 空间哈希的一项：列号 + 单位下标。
#[derive(Clone, Copy, Default, PartialEq, Eq, PartialOrd, Ord)]
struct HItem {
    x: u32,
    i: u32,
}

#[derive(Clone, Copy, Default)]
struct SquadAcc {
    top: V2,
    sum: [f32; 2],
    alive: u32,
    hp: f32,
}

pub struct Sim<'a> {
    c: &'a Compiled,
    grid: Grid,
    rng: Rng,
    now: f32,
    units: Vec<Unit>,
    /// 没阵亡（站着或倒地）的单位下标，升序；每帧开头剔掉阵亡的。逐帧的遍历都走它，不扫整个 units。
    live: Vec<u32>,
    /// 每方站着的单位数（spawn / 倒地 / 阵亡 / 救起时增减）。
    up_count: [u32; 2],
    /// 每支小队成员最近一次挨敌人打的时刻（成员的 last_hit_at 只增不减，取最大值即可增量维护）。
    squad_hurt: Vec<f32>,
    /// 每支小队倒地（等救）的人数；为 0 时救人的不用扫成员。
    squad_down: Vec<u32>,
    wstate: Vec<WState>,
    squads: Vec<SquadR>,
    placements: Vec<PlacementR>,
    group_alive: Vec<u32>,
    next_cmd: usize,
    next_strike: usize,
    splits: Vec<(f32, u32, Impact)>,
    impacts: Vec<Impact>,
    impacts_back: Vec<Impact>,
    // 空间哈希（站着的单位），两方各一份。按行分桶：rstart[side][行] 是 ritems[side] 里该行的起点，行内按
    // （列, 下标）升序。每帧重建只碰站着的单位和 hh 个行头，不扫整张格子表。
    hb: f32,
    hw: usize,
    hh: usize,
    rstart: [Vec<u32>; 2],
    ritems: [Vec<HItem>; 2],
    hkeys: Vec<(u32, HItem)>,
    scratch: Vec<u32>,
    friends: Vec<(usize, goal::Friend)>,
    friends_at: Option<u64>,
    friend_buf: Vec<goal::Friend>,
    squad_acc: Vec<SquadAcc>,
    squad_flags: Vec<u8>,
    threats: Vec<(f32, u32)>,
    tpos: Vec<V2>,
    tweight: Vec<f32>,
    groups: Vec<goal::Group>,
    hold_timers: Vec<f32>,
    res: RunResult,
    main_squad: Option<usize>,
    player_units: Vec<u32>,
    /// 测试用：每帧检查不变量，违例记在这里。
    check: bool,
    violations: Vec<String>,
}

impl<'a> Sim<'a> {
    pub fn new(c: &'a Compiled, seed: u64) -> Self {
        let b = c.bounds;
        let extent = (b[2] - b[0]).max(b[3] - b[1]);
        let hb = (extent / 64.0).max(32.0);
        let hw = (((b[2] - b[0]) / hb).ceil() as usize).max(1);
        let hh = (((b[3] - b[1]) / hb).ceil() as usize).max(1);
        let nt = c.types.len();
        let squads = c
            .squads
            .iter()
            .map(|sq| {
                let mut g = goal::State::default();
                goal::set_base(&mut g, sq.base.clone());
                SquadR {
                    goal: g,
                    escort: sq.escort,
                    order: goal::Command::default(),
                    drive: Drive { mode: Mode::Guard, at: sq.start, radius: goal::K_HOLD_RADIUS },
                    members: Vec::new(),
                    maxhp_sum: 0.0,
                    top: sq.start,
                    center: sq.start,
                    alive: 0,
                    power: 0.0,
                    hurt_at: f32::NEG_INFINITY,
                    stat: SquadStat { moving: 0.0, engaged: 0.0, idle: 0.0, arrive: None, supports: 0, regroups: 0 },
                    next_slot: 0,
                }
            })
            .collect();
        let placements = c.placements.iter().map(|p| PlacementR { first: NONE, waves_left: p.total_waves, next_time: p.time }).collect();
        let ncond = c.friend_conds.len() + c.enemy_conds.len();
        Sim {
            c,
            grid: c.grid.clone_for_run(),
            rng: Rng::new(seed),
            now: 0.0,
            units: Vec::new(),
            wstate: Vec::new(),
            squads,
            placements,
            group_alive: vec![0; c.groups.len()],
            live: Vec::new(),
            up_count: [0, 0],
            squad_hurt: vec![f32::NEG_INFINITY; c.squads.len()],
            squad_down: vec![0; c.squads.len()],
            next_cmd: 0,
            next_strike: 0,
            splits: Vec::new(),
            impacts: Vec::new(),
            impacts_back: Vec::new(),
            hb,
            hw,
            hh,
            rstart: [vec![0; hh + 1], vec![0; hh + 1]],
            ritems: [Vec::new(), Vec::new()],
            hkeys: Vec::new(),
            scratch: Vec::new(),
            friends: Vec::new(),
            friends_at: None,
            friend_buf: Vec::new(),
            squad_acc: Vec::new(),
            squad_flags: Vec::new(),
            threats: Vec::new(),
            tpos: Vec::new(),
            tweight: Vec::new(),
            groups: Vec::new(),
            hold_timers: vec![0.0; ncond],
            res: RunResult {
                launches: 0, children: 0, screen_locks: 0, batteries: [0;2], support_hits: 0, healed: 0., bombs: 0,
                seed,
                winner: Outcome::Draw,
                duration: 0.0,
                over_window: false,
                unresolved: false,
                last_damage: 0.0,
                first_contact: None,
                firefight: 0.0,
                spawned: [vec![0; nt], vec![0; nt]],
                lost: [vec![0; nt], vec![0; nt]],
                survivors: [0, 0],
                downs: 0,
                revives: 0,
                friendly_fire: 0.0,
                dmg_dealt: vec![0.0; nt],
                dmg_taken: vec![0.0; nt],
                friend_damage: 0.0,
                player_damage: 0.0,
                squads: Vec::new(),
                objectives: vec![None; ncond],
                deaths: Vec::new(),
                obstacles_destroyed: 0,
            },
            main_squad: None,
            player_units: Vec::new(),
            check: false,
            violations: Vec::new(),
        }
    }

    /// 不变量（测试用）：单位在边界内；地面单位不在障碍格里（出生时就在的除外）；血量不超上限；阵亡不复活；
    /// 计数自洽。
    fn check_invariants(&mut self, was_dead: &mut Vec<bool>) {
        let b = self.c.bounds;
        was_dead.resize(self.units.len(), false);
        for (i, u) in self.units.iter().enumerate() {
            let t = &self.c.types[u.ty as usize].def;
            if u.pos[0] < b[0] || u.pos[0] > b[2] || u.pos[1] < b[1] || u.pos[1] > b[3] {
                self.violations.push(format!("{:.1}s 单位 {i} 出界 {:?}", self.now, u.pos));
            }
            if u.state == UState::Up && !t.flying && u.moved && self.grid.blocked(u.pos) {
                self.violations.push(format!("{:.1}s 地面单位 {i} 走进障碍 {:?}", self.now, u.pos));
            }
            if u.hp > u.max_hp + 1e-3 {
                self.violations.push(format!("{:.1}s 单位 {i} 血量超上限", self.now));
            }
            if was_dead[i] && u.state != UState::Dead {
                self.violations.push(format!("{:.1}s 单位 {i} 阵亡后复活", self.now));
            }
            was_dead[i] = u.state == UState::Dead;
        }
        for side in 0..2 {
            for t in 0..self.c.types.len() {
                if self.res.lost[side][t] > self.res.spawned[side][t] {
                    self.violations.push(format!("{:.1}s 阵亡数超过出场数", self.now));
                }
            }
        }
        if self.res.revives > self.res.downs {
            self.violations.push(format!("{:.1}s 救起次数超过倒地次数", self.now));
        }
    }

    pub fn run(self) -> RunResult {
        self.run_inner().0
    }

    fn run_inner(mut self) -> (RunResult, Vec<String>) {
        let mut was_dead: Vec<bool> = Vec::new();
        let dt = self.c.cfg.dt;
        // 玩家替身在 0 秒出场
        for p in 0..self.c.players.len() {
            let pc = &self.c.players[p];
            let at = if self.c.types[pc.ty].def.flying { pc.at } else { self.grid.spawn_site(pc.at, self.c.cfg.spawn_snap) };
            let id = self.spawn_unit(pc.ty, Side::Friend, pc.squad, at, pc.mult, -1, p as i16);
            self.player_units.push(id);
        }
        let window = (self.c.time_limit / dt).ceil() as u64;
        let steps = window + (self.c.cfg.followup_seconds / dt).ceil() as u64;
        let mut outcome = None;
        for step in 1..=steps {
            if step > window { self.res.over_window = true; }
            self.now = step as f32 * dt;
            self.commands();
            self.spawns();
            self.build_hash();
            self.update_squads();
            let mut combat = false;
            for k in 0..self.live.len() {
                let i = self.live[k] as usize;
                if self.units[i].state == UState::Up {
                    self.unit_tick(i, dt);
                    combat |= self.units[i].acted;
                }
            }
            self.support();
            combat |= self.resolve_impacts();
            self.update_mounts();
            self.after_units(dt);
            if combat {
                self.res.firefight += dt;
                if self.res.first_contact.is_none() {
                    self.res.first_contact = Some(self.now);
                }
            }
            if self.check {
                self.check_invariants(&mut was_dead);
            }
            if let Some(o) = self.check_victory(dt) {
                outcome = Some(o);
                break;
            }
        }
        self.res.unresolved = outcome.is_none();
        self.res.over_window |= self.res.unresolved;
        self.res.winner = outcome.unwrap_or(self.c.on_timeout);
        self.res.duration = self.now;
        if outcome.is_none() && std::env::var_os("EDF6SIM_TRACE").is_some() {
            eprintln!("pending {}s {}", self.now, self.placements.iter().filter(|p| p.waves_left>0).count());
            for (i,u) in self.units.iter().enumerate().filter(|(_,u)| u.state==UState::Up).take(60) {
                eprintln!("{} {} {} hp {:.0}/{:.0} pos {:.1?} target {} los {} goal {:.1?} next {:.1?} speed {}",
                    i,u.side,self.c.types[u.ty as usize].name,u.hp,u.max_hp,u.pos,u.target,u.target_los,u.path_goal,
                    u.path.get(u.path_i),self.c.types[u.ty as usize].def.speed);
            }
        }
        for u in &self.units {
            if u.state != UState::Dead {
                if u.placement >= 0 && self.c.placements[u.placement as usize].mounted {
                    self.res.batteries[u.side as usize] += 1;
                } else {
                    self.res.survivors[u.side as usize] += 1;
                }
            }
        }
        self.res.squads = self
            .squads
            .iter()
            .map(|s| s.stat.clone())
            .collect();
        (self.res, self.violations)
    }

    // -------------------------------------------------------------------------------------------------------------
    // 指令与出场

    fn commands(&mut self) {
        while self.next_cmd < self.c.commands.len() && self.c.commands[self.next_cmd].0 <= self.now {
            let c = self.c;
            let (_, sq, cmd) = &c.commands[self.next_cmd];
            let sq = &mut self.squads[*sq];
            match cmd {
                CommandC::SetBase(b, e) => {
                    goal::set_base(&mut sq.goal, b.clone());
                    sq.escort = *e;
                }
                CommandC::Order(o) => sq.order = *o,
                CommandC::Cancel => sq.order = goal::Command::default(),
            }
            self.next_cmd += 1;
        }
    }

    fn spawns(&mut self) {
        let c = self.c;
        for pi in 0..self.placements.len() {
            let p = &c.placements[pi];
            let r = &self.placements[pi];
            if r.waves_left == 0 || self.now < r.next_time {
                continue;
            }
            let mut origin = p.at;
            if let Some(parent) = p.parent {
                let id = self.placements[parent].first;
                if id == NONE { continue; }
                if self.units[id as usize].state != UState::Up {
                    self.placements[pi].waves_left = 0;
                    continue;
                }
                if !p.mounted { origin = self.units[id as usize].pos; }
            }
            if let Some((g, n)) = p.group_below {
                if self.group_alive[g] >= n {
                    if p.skip_if_full {
                        let r = &mut self.placements[pi];
                        r.waves_left -= 1;
                        r.next_time = self.now + p.interval;
                    }
                    continue;
                }
            }
            self.placements[pi].first = self.units.len() as u32;
            for k in 0..p.count {
                let ang = self.rng.range(0.0, std::f32::consts::TAU);
                let rad = p.spread * self.rng.f32().sqrt();
                let mut at = self.grid.clamp([origin[0] + rad * ang.cos(), origin[1] + rad * ang.sin()]);
                let def = &c.types[p.ty].def;
                let embedded = c.cfg.campaign_clearance && def.flying && def.passive
                    && self.grid.blocked(at)
                    && self.grid.obstacles[self.grid.occ[self.grid.index(at)] as usize].height >= def.altitude;
                if !def.flying || embedded {
                    at = self.grid.spawn_site(at, c.cfg.spawn_snap);
                }
                let _ = k;
                self.spawn_unit(p.ty, p.side, p.squad, at, p.mult, pi as i32, -1);
            }
            let r = &mut self.placements[pi];
            r.waves_left -= 1;
            r.next_time = self.now + p.interval;
        }
    }

    #[allow(clippy::too_many_arguments)]
    fn spawn_unit(&mut self, ty: usize, side: Side, squad: usize, at: V2, m: Multipliers, placement: i32, player: i16) -> u32 {
        let c = self.c;
        let t = &c.types[ty].def;
        let id = self.units.len() as u32;
        let wstart = self.wstate.len() as u32;
        for w in &t.weapons {
            let at = level::weapon_at(w, &m);
            self.wstate.push(WState { ammo: w.magazine, cd: self.rng.range(0.0, at.interval), at });
        }
        let (melee_dmg, melee_iv) = t.melee.as_ref().map_or((0.0, 1.0), |me| level::melee_at(me, &m));
        let max_hp = t.hp * m.hp;
        let eye = if t.flying { t.altitude.max(5.0) } else { 1.5 + t.radius };
        let sq = &mut self.squads[squad];
        let slot = sq.next_slot;
        sq.next_slot += 1;
        let form = formation_offset(t.radius, slot);
        sq.members.push(id);
        sq.maxhp_sum += max_hp;
        let threat = level::sustained_dps(t, &m) as f32;
        self.units.push(Unit {
            medical_ammo: t.medic.as_ref().map_or(0, |m| m.ammo),
            ty: ty as u16,
            side: side.index() as u8,
            squad: squad as u16,
            player,
            placement,
            state: UState::Up,
            down_timer: 0.0,
            downs: 0,
            pos: at,
            hp: max_hp,
            max_hp,
            cycle: m.cycle,
            threat,
            eye,
            wstart,
            melee_cd: 0.0,
            melee_dmg,
            melee_iv,
            target: NONE,
            target_los: false,
            retarget_at: self.now + self.rng.range(0.0, self.c.cfg.retarget),
            last_attacker: NONE,
            last_hit_at: f32::NEG_INFINITY,
            path: Vec::new(),
            path_i: 0,
            path_goal: at,
            path_at: f32::NEG_INFINITY,
            path_ver: 0,
            form,
            revive_prog: 0.0,
            revive_of: NONE,
            acted: false,
            moved: false,
        });
        self.res.spawned[side.index()][ty] += 1;
        self.live.push(id);
        self.up_count[side.index()] += 1;
        if placement >= 0 {
            for &g in &self.c.placements[placement as usize].groups {
                self.group_alive[g] += 1;
            }
        }
        id
    }

    // -------------------------------------------------------------------------------------------------------------
    // 空间哈希

    fn bucket(&self, p: V2) -> (usize, usize) {
        let b = self.c.bounds;
        let x = (((p[0] - b[0]) / self.hb).floor().max(0.0) as usize).min(self.hw - 1);
        let z = (((p[1] - b[1]) / self.hb).floor().max(0.0) as usize).min(self.hh - 1);
        (x, z)
    }

    fn build_hash(&mut self) {
        let units = &self.units;
        self.live.retain(|&i| units[i as usize].state != UState::Dead);
        let hh = self.hh;
        let mut keys = std::mem::take(&mut self.hkeys);
        keys.clear();
        for side in 0..2 {
            self.rstart[side].fill(0);
        }
        // 小队汇总顺手在这一遍做：live 升序遍历，与逐队按 members（也是升序）累加的顺序相同，结果逐位一致
        let mut acc = std::mem::take(&mut self.squad_acc);
        acc.clear();
        acc.resize(self.squads.len(), SquadAcc::default());
        // 第一遍：算格子、数每行人数。keys[k] = (side·hh + 行, 列与下标)
        for &i in &self.live {
            let u = &self.units[i as usize];
            if u.state == UState::Up {
                let (x, z) = self.bucket(u.pos);
                let side = u.side as usize;
                self.rstart[side][z + 1] += 1;
                keys.push(((side * hh + z) as u32, HItem { x: x as u32, i }));
                let a = &mut acc[u.squad as usize];
                if a.alive == 0 {
                    a.top = u.pos;
                }
                a.sum[0] += u.pos[0];
                a.sum[1] += u.pos[1];
                a.alive += 1;
                a.hp += u.hp;
            }
        }
        self.squad_acc = acc;
        for side in 0..2 {
            let rs = &mut self.rstart[side];
            for z in 0..hh {
                rs[z + 1] += rs[z];
            }
            let total = rs[hh] as usize;
            self.ritems[side].clear();
            self.ritems[side].resize(total, HItem::default());
        }
        // 第二遍：按行散开（live 升序，所以行内先按下标升序），再把每行按 (列, 下标) 排好
        self.scratch.clear();
        self.scratch.extend_from_slice(&self.rstart[0][..hh]);
        self.scratch.extend_from_slice(&self.rstart[1][..hh]);
        for &(row, h) in &keys {
            let side = row as usize / hh;
            let w = &mut self.scratch[row as usize];
            self.ritems[side][*w as usize] = h;
            *w += 1;
        }
        for side in 0..2 {
            let rs = &self.rstart[side];
            let it = &mut self.ritems[side];
            for z in 0..hh {
                let row = &mut it[rs[z] as usize..rs[z + 1] as usize];
                if row.len() > 1 {
                    row.sort_unstable();
                }
            }
        }
        self.hkeys = keys;
    }

    /// `side` 方第 z 行里列在 x0..=x1 的项（按列、列内下标升序）。
    fn row(&self, side: usize, z: usize, x0: usize, x1: usize) -> &[HItem] {
        let it = &self.ritems[side][self.rstart[side][z] as usize..self.rstart[side][z + 1] as usize];
        let a = it.partition_point(|h| (h.x as usize) < x0);
        let b = it.partition_point(|h| (h.x as usize) <= x1);
        &it[a..b]
    }

    /// 对 p 半径 r 内（按桶粗筛）`side` 方站着的单位调用 f；顺序 = 按格（行优先）、格内下标升序。
    fn near_side(&self, p: V2, r: f32, side: u8, mut f: impl FnMut(u32)) {
        let (x0, z0) = self.bucket([p[0] - r, p[1] - r]);
        let (x1, z1) = self.bucket([p[0] + r, p[1] + r]);
        for z in z0..=z1 {
            for h in self.row(side as usize, z, x0, x1) {
                f(h.i);
            }
        }
    }

    /// 对 p 半径 r 内（按桶粗筛）两方站着的单位调用 f；顺序 = 按格（行优先）、格内两方合起来按下标升序。
    fn near(&self, p: V2, r: f32, mut f: impl FnMut(u32)) {
        let (x0, z0) = self.bucket([p[0] - r, p[1] - r]);
        let (x1, z1) = self.bucket([p[0] + r, p[1] + r]);
        for z in z0..=z1 {
            let (a, b) = (self.row(0, z, x0, x1), self.row(1, z, x0, x1));
            let (mut ia, mut ib) = (0, 0);
            while ia < a.len() || ib < b.len() {
                if ib >= b.len() || (ia < a.len() && a[ia] < b[ib]) {
                    f(a[ia].i);
                    ia += 1;
                } else {
                    f(b[ib].i);
                    ib += 1;
                }
            }
        }
    }

    // -------------------------------------------------------------------------------------------------------------
    // 小队

    fn ms(&self) -> u64 {
        (self.now as f64 * 1000.0).round() as u64
    }

    /// 小队汇总（build_hash 里已按 live 累加好）→ 位置 / 人数 / 血量，再到点的小队想一次目标。
    fn update_squads(&mut self) {
        let acc = std::mem::take(&mut self.squad_acc);
        let mut best_main: Option<(u32, usize)> = None;
        for (si, &a) in acc.iter().enumerate() {
            let side = self.c.squads[si].side;
            let sq = &mut self.squads[si];
            if a.alive > 0 {
                sq.top = a.top;
                sq.center = [a.sum[0] / a.alive as f32, a.sum[1] / a.alive as f32];
            }
            sq.alive = a.alive;
            sq.power = a.hp;
            sq.hurt_at = self.squad_hurt[si];
            if side == Side::Friend && !self.c.squads[si].player && a.alive > 0 && best_main.is_none_or(|(b, _)| a.alive > b) {
                best_main = Some((a.alive, si));
            }
        }
        self.squad_acc = acc;
        self.main_squad = best_main.map(|(_, i)| i);
        let ms = self.ms();
        for si in 0..self.squads.len() {
            if self.squads[si].alive == 0 || self.c.squads[si].player {
                continue;
            }
            if goal::due(&self.squads[si].goal, ms) {
                if self.c.squads[si].side == Side::Friend {
                    // C++ GoalFriends：表最多每 500 ms 重做一次，各小队想的时候共用
                    if self.friends_at.is_none_or(|at| ms < at || ms - at >= GOAL_FRIENDS_MS) {
                        self.make_friends();
                        self.friends_at = Some(ms);
                    }
                    self.friend_think(si, ms);
                } else {
                    self.enemy_think(si, ms);
                }
                let b = &self.squads[si].goal.base;
                if b.kind == Kind::Advance && b.next >= b.at.len() && self.squads[si].stat.arrive.is_none() {
                    self.squads[si].stat.arrive = Some(self.now);
                }
            }
            self.squads[si].drive = self.drive_of(si);
        }
    }

    /// 友军小队的压力表（C++ GoalFriends）：每支站着的 NPC 小队，60 m 内敌人权重 / 人数，5 s 内挨过打 +0.5。
    fn make_friends(&mut self) {
        let mut out = std::mem::take(&mut self.friends);
        out.clear();
        for si in 0..self.squads.len() {
            let sq = &self.squads[si];
            if sq.alive == 0 || self.c.squads[si].player || self.c.squads[si].side != Side::Friend {
                continue;
            }
            let top = sq.top;
            let r = goal::K_PRESSURE_RANGE;
            let mut w = 0.0f32;
            self.near_side(top, r, 1, |j| {
                let u = &self.units[j as usize];
                if dist2(u.pos, top) < r * r {
                    w += threat_weight(&self.c.types[u.ty as usize]);
                }
            });
            let f = goal::Friend {
                key: si as u32 + 1,
                at: top,
                pressure: goal::pressure(w, sq.alive as i32, self.now - sq.hurt_at < 5.0),
                follows: sq.goal.base.kind == Kind::Follow,
            };
            out.push((si, f));
            if out.len() >= GOAL_FRIENDS_MOST {
                break;
            }
        }
        self.friends = out;
    }

    fn friend_think(&mut self, si: usize, ms: u64) {
        let top = self.squads[si].top;
        // 200 m 内的敌人，按距离取最近的 MAX_THREATS 个（C++ 取网格里先遇到的 64 个，再单问最近的一个）
        let mut th = std::mem::take(&mut self.threats);
        th.clear();
        let r = goal::K_HUNT_RANGE;
        self.near_side(top, r, 1, |j| {
            let u = &self.units[j as usize];
            let d = dist2(u.pos, top);
            if d < r * r {
                th.push((d, j));
            }
        });
        th.sort_by(|a, b| a.0.total_cmp(&b.0).then(a.1.cmp(&b.1)));
        th.truncate(MAX_THREATS);
        let mut tp = std::mem::take(&mut self.tpos);
        let mut tw = std::mem::take(&mut self.tweight);
        tp.clear();
        tw.clear();
        for &(_, j) in &th {
            let u = &self.units[j as usize];
            tp.push(u.pos);
            tw.push(threat_weight(&self.c.types[u.ty as usize]));
        }
        let mut groups = std::mem::take(&mut self.groups);
        goal::groups(&tp, &tw, top, &mut groups, goal::K_GROUPS_MOST);
        let near_engaged = th.first().is_some_and(|&(d, _)| d.sqrt() <= goal::K_ENGAGE_RANGE);
        let mut friends = std::mem::take(&mut self.friend_buf);
        friends.clear();
        friends.extend(self.friends.iter().filter(|(k, _)| *k != si).map(|(_, f)| *f).take(GOAL_FRIENDS_MOST));
        let (escort_alive, escort_at) = match self.squads[si].escort {
            Some(e) if self.squads[e].alive > 0 => (true, self.squads[e].top),
            _ => (false, [0.0, 0.0]),
        };
        let ctx = goal::Context {
            leash: self.c.cfg.leash,
            ms,
            at: top,
            power: self.squads[si].power,
            engaged: goal::engaged(&groups) || near_engaged,
            friends: &friends,
            groups: &groups,
            escort_alive,
            escort_at,
        };
        let sq = &mut self.squads[si];
        let was = sq.goal.current.kind;
        if goal::step(&mut sq.goal, &ctx) {
            let now = sq.goal.current.kind;
            if now != was {
                match now {
                    Kind::Support => sq.stat.supports += 1,
                    Kind::Regroup => sq.stat.regroups += 1,
                    _ => {}
                }
            }
        }
        self.threats = th;
        self.tpos = tp;
        self.tweight = tw;
        self.groups = groups;
        self.friend_buf = friends;
    }

    /// 敌军小队：不走友军规则，只按基础目标——搜剿（全图最近的友方单位）/ 守点 / 沿点推进 / 护送。
    fn enemy_think(&mut self, si: usize, ms: u64) {
        let top = self.squads[si].top;
        let target = match self.squads[si].goal.base.kind {
            Kind::Hunt | Kind::None | Kind::Follow => self.nearest_unit(top, 0),
            _ => None,
        };
        let escort = match self.squads[si].escort {
            Some(e) if self.squads[e].alive > 0 => Some(self.squads[e].top),
            _ => None,
        };
        let sq = &mut self.squads[si];
        sq.goal.thought = ms;
        let b = &mut sq.goal.base;
        let g = match b.kind {
            Kind::Hold => goal::Goal { kind: Kind::Hold, at: b.at[0], radius: b.radius, param: 0 },
            Kind::Advance => {
                while b.next < b.at.len() && goal::horiz(top, b.at[b.next]) <= b.radius {
                    b.next += 1;
                }
                if b.next < b.at.len() {
                    goal::Goal { kind: Kind::Advance, at: b.at[b.next], radius: b.radius, param: 0 }
                } else {
                    goal::Goal { kind: Kind::Hold, at: b.at[b.at.len() - 1], radius: b.radius, param: 0 }
                }
            }
            Kind::Escort => match escort {
                Some(at) => goal::Goal { kind: Kind::Escort, at, radius: b.radius, param: 0 },
                None => goal::Goal { kind: Kind::Hold, at: sq.goal.current.at, radius: b.radius, param: 0 },
            },
            _ => match target {
                Some(at) => goal::Goal { kind: Kind::Hunt, at, radius: goal::K_GROUP_RADIUS, param: 0 },
                None => goal::Goal { kind: Kind::Hold, at: top, radius: goal::K_HOLD_RADIUS, param: goal::K_HOME },
            },
        };
        sq.goal.current = g;
    }

    /// 离 `p` 最近的、`side` 方站着的单位的位置。
    fn nearest_unit(&self, p: V2, side: u8) -> Option<V2> {
        let mut best: Option<(f32, V2)> = None;
        for &i in &self.live {
            let u = &self.units[i as usize];
            if u.state != UState::Up || u.side != side {
                continue;
            }
            let d = dist2(u.pos, p);
            if best.is_none_or(|(bd, _)| d < bd) {
                best = Some((d, u.pos));
            }
        }
        best.map(|b| b.1)
    }

    /// 玩家指令压过目标（C++ Effective），再换成成员的走法。
    fn drive_of(&self, si: usize) -> Drive {
        let sq = &self.squads[si];
        if goal::player_drives(&sq.order) {
            let mode = match sq.order.order {
                Order::Move => Mode::Move,
                Order::Guard => Mode::Guard,
                _ => Mode::AttackMove,
            };
            return Drive { mode, at: sq.order.at, radius: goal::K_HOLD_RADIUS };
        }
        // In the campaign experiment an unassigned squad gets a clearance
        // objective after combat dies down. Never override a route or a player order.
        if self.c.cfg.campaign_clearance && !self.c.with_players && self.c.squads[si].side == Side::Friend
            && sq.goal.base.kind == Kind::None && self.now - self.res.last_damage >= 30.0 {
            if let Some(at) = self.nearest_unit(sq.top, 1) {
                return Drive { mode: Mode::Hunt, at, radius: goal::K_GROUP_RADIUS };
            }
        }
        let g = sq.goal.current;
        let d = |mode| Drive { mode, at: g.at, radius: g.radius.max(1.0) };
        match g.kind {
            Kind::Follow => {
                // 招募小队：跟最近的玩家替身；没有玩家时在出生点待命
                let mut best: Option<(f32, V2)> = None;
                for &pu in &self.player_units {
                    let u = &self.units[pu as usize];
                    let dd = dist2(u.pos, sq.top);
                    if u.state != UState::Dead && best.is_none_or(|(b, _)| dd < b) {
                        best = Some((dd, u.pos));
                    }
                }
                match best {
                    Some((_, at)) => Drive { mode: Mode::Follow, at, radius: 20.0 },
                    None => Drive { mode: Mode::Guard, at: self.c.squads[si].start, radius: goal::K_HOLD_RADIUS },
                }
            }
            Kind::Hold | Kind::Escort => d(Mode::Guard),
            Kind::Advance | Kind::Support => d(Mode::AttackMove),
            Kind::Hunt => d(Mode::Hunt),
            Kind::Regroup => d(Mode::Move),
            Kind::None => Drive { mode: Mode::Guard, at: sq.top, radius: goal::K_HOLD_RADIUS },
        }
    }

    /// 单位都动完之后的一遍：倒地计时（到点阵亡）与各小队这一帧在打 / 在走 / 闲着的时长。
    fn after_units(&mut self, dt: f32) {
        // flags: 1 有人站着，2 有人开火，4 有人移动
        let mut fl = std::mem::take(&mut self.squad_flags);
        fl.clear();
        fl.resize(self.squads.len(), 0);
        for k in 0..self.live.len() {
            let t = self.live[k] as usize;
            let u = &mut self.units[t];
            match u.state {
                UState::Up => fl[u.squad as usize] |= 1 | (u.acted as u8) << 1 | (u.moved as u8) << 2,
                UState::Down => {
                    u.down_timer -= dt;
                    if u.down_timer <= 0.0 {
                        self.kill(t);
                    }
                }
                UState::Dead => {}
            }
        }
        for (sq, &f) in self.squads.iter_mut().zip(&fl) {
            if f & 1 == 0 {
                continue;
            }
            if f & 2 != 0 {
                sq.stat.engaged += dt;
            } else if f & 4 != 0 {
                sq.stat.moving += dt;
            } else {
                sq.stat.idle += dt;
            }
        }
        self.squad_flags = fl;
    }

    // -------------------------------------------------------------------------------------------------------------
    // 单位

    fn can_hit(&self, attacker: &Unit, target: &Unit) -> bool {
        let flying = self.c.types[target.ty as usize].def.flying;
        self.c.types[attacker.ty as usize].hits[flying as usize]
    }

    fn retarget(&mut self, i: usize) {
        let u = &self.units[i];
        let t = &self.c.types[u.ty as usize];
        let sight = t.def.sight;
        let focus_threat = u.player >= 0 && matches!(self.c.players[u.player as usize].policy, PlayerPolicy::FocusThreat | PlayerPolicy::Sweep);
        // 最近的若干个候选（按距离），再依次查视线
        let mut cand: [(f32, u32); 6] = [(f32::INFINITY, NONE); 6];
        let mut best_threat: (f32, u32) = (f32::NEG_INFINITY, NONE);
        let pos = u.pos;
        let side = u.side;
        self.near_side(pos, sight, 1 - side, |j| {
            let v = &self.units[j as usize];
            let d = dist2(v.pos, pos);
            if d > sight * sight || !self.can_hit(u, v) {
                return;
            }
            if focus_threat {
                let score = v.threat / (1.0 + d.sqrt() / 100.0);
                if score > best_threat.0 || (score == best_threat.0 && j < best_threat.1) {
                    best_threat = (score, j);
                }
            }
            if d < cand[5].0 || (d == cand[5].0 && j < cand[5].1) {
                let mut k = 5;
                cand[k] = (d, j);
                while k > 0 && (cand[k].0 < cand[k - 1].0 || (cand[k].0 == cand[k - 1].0 && cand[k].1 < cand[k - 1].1)) {
                    cand.swap(k, k - 1);
                    k -= 1;
                }
            }
        });
        // 仇恨：近期打我的人在视野里，且不比最近的远太多
        let u = &self.units[i];
        let mut chosen = NONE;
        let mut los = false;
        if focus_threat && best_threat.1 != NONE && self.los_between(i, best_threat.1 as usize) {
            chosen = best_threat.1;
            los = true;
        }
        if chosen == NONE && u.side == 1 && u.last_attacker != NONE && self.now - u.last_hit_at < 3.0 {
            let a = &self.units[u.last_attacker as usize];
            let near_d = cand[0].0;
            if a.state == UState::Up && dist2(a.pos, u.pos) <= sight * sight && dist2(a.pos, u.pos) <= near_d * 2.25 {
                chosen = u.last_attacker;
                los = self.los_between(i, chosen as usize);
            }
        }
        if chosen == NONE {
            for &(d, j) in &cand {
                if j == NONE || !d.is_finite() {
                    break;
                }
                if self.los_between(i, j as usize) {
                    chosen = j;
                    los = true;
                    break;
                }
            }
            if chosen == NONE && cand[0].1 != NONE {
                // 看不见也记住最近的（近战去绕路找，远程往前压）
                chosen = cand[0].1;
                los = false;
            }
        }
        let u = &mut self.units[i];
        u.target = chosen;
        u.target_los = los;
        u.retarget_at = self.now + self.c.cfg.retarget;
    }

    fn los_between(&self, a: usize, b: usize) -> bool {
        let ua = &self.units[a];
        let ub = &self.units[b];
        let ea = ua.eye + if self.c.types[ua.ty as usize].def.flying { 0.0 } else { self.grid.ground_at(ua.pos) };
        let eb = ub.eye + if self.c.types[ub.ty as usize].def.flying { 0.0 } else { self.grid.ground_at(ub.pos) };
        self.grid.los(ua.pos, ea, ub.pos, eb)
    }

    fn formation(&self, i: usize, center: V2) -> V2 {
        let f = self.units[i].form;
        [center[0] + f[0], center[1] + f[1]]
    }

    fn unit_tick(&mut self, i: usize, dt: f32) {
        {
            let u = &mut self.units[i];
            u.acted = false;
            u.moved = false;
        }
        let ty = self.units[i].ty as usize;
        let c = self.c;
        let tdef = &c.types[ty].def;
        let tinfo = &c.types[ty];
        // 回血、冷却
        {
            let u = &mut self.units[i];
            if tdef.regen > 0.0 {
                u.hp = (u.hp + tdef.regen * dt).min(u.max_hp);
            }
            u.melee_cd -= dt;
        }
        let ws = self.units[i].wstart as usize;
        for k in 0..tdef.weapons.len() {
            let w = &mut self.wstate[ws + k];
            w.cd -= dt;
        }
        if let Some(m) = &tdef.medic {
            let pos = self.units[i].pos;
            let side = self.units[i].side;
            if self.units[i].medical_ammo > 0 && self.units[i].melee_cd <= 0. {
                let mut best = (0.0, pos);
                self.near_side(pos, m.range, side, |id| {
                    let u = &self.units[id as usize];
                    if id as usize != i && u.state == UState::Up && u.max_hp-u.hp > best.0
                        && dist2(pos, u.pos) <= m.range*m.range {
                        best = (u.max_hp-u.hp, u.pos);
                    }
                });
                if best.0 > 0. {
                    let mut hits = std::mem::take(&mut self.scratch);
                    hits.clear();
                    self.near_side(best.1, m.radius, side, |id| hits.push(id));
                    for &id in &hits {
                        let u = &mut self.units[id as usize];
                        if u.state == UState::Up && dist2(best.1, u.pos) <= m.radius*m.radius {
                            let amount = m.heal.min(u.max_hp-u.hp);
                            u.hp += amount;
                            self.res.healed += amount;
                        }
                    }
                    self.scratch = hits;
                    self.units[i].medical_ammo -= 1;
                    self.units[i].melee_cd = m.interval;
                }
            }
        }
        if tdef.passive && tdef.medic.is_none() && !(self.units[i].placement >= 0 && c.placements[self.units[i].placement as usize].platform) {
            return;
        }
        // 目标
        let tgt = self.units[i].target;
        if (tgt != NONE && self.units[tgt as usize].state != UState::Up) || self.now >= self.units[i].retarget_at {
            self.retarget(i);
        }
        let u = &self.units[i];
        let pos = u.pos;
        let tgt = u.target;
        let tpos = if tgt != NONE { Some(self.units[tgt as usize].pos) } else { None };
        let tdist = tpos.map_or(f32::INFINITY, |p| dist(p, pos));
        let t_radius = if tgt != NONE { self.c.types[self.units[tgt as usize].ty as usize].def.radius } else { 0.0 };
        let melee_reach = tdef.melee.as_ref().map_or(0.0, |m| m.reach + tdef.radius + t_radius);
        let engage_r = if tinfo.melee_behavior { melee_reach * 0.9 } else { tinfo.max_range * tdef.keep_range };

        // 去哪
        let (mut dest, mut stop) = (pos, false);
        let mut reviving = false;
        // 救人（友军，会救人的类型）
        if tdef.revives && u.side == 0 && (tgt == NONE || tdist > 25.0) && (u.player >= 0 || self.squad_down[u.squad as usize] > 0) {
            let sq = &self.squads[u.squad as usize];
            let mut best: Option<(f32, u32)> = None;
            // Player proxies occupy separate command squads but can rescue one another.
            let candidates = if u.player >= 0 { &self.player_units } else { &sq.members };
            for &m in candidates {
                let v = &self.units[m as usize];
                if v.state == UState::Down {
                    let d = dist2(v.pos, pos);
                    if d <= 60.0 * 60.0 && best.is_none_or(|(bd, _)| d < bd) {
                        best = Some((d, m));
                    }
                }
            }
            if let Some((d, m)) = best {
                reviving = true;
                if d.sqrt() <= 3.0 {
                    stop = true;
                    let rt = self.c.types[self.units[m as usize].ty as usize].def.down.as_ref().map_or(3.0, |d| d.revive_time);
                    let u = &mut self.units[i];
                    if u.revive_of != m {
                        u.revive_of = m;
                        u.revive_prog = 0.0;
                    }
                    u.revive_prog += dt;
                    if u.revive_prog >= rt {
                        u.revive_prog = 0.0;
                        u.revive_of = NONE;
                        self.revive(m as usize);
                    }
                } else {
                    dest = self.units[m as usize].pos;
                }
            }
        }
        if !reviving {
            let u = &self.units[i];
            if u.player >= 0 {
                (dest, stop) = self.player_dest(i, tpos, tdist, engage_r);
            } else {
                let dr = self.squads[u.squad as usize].drive;
                let gd = self.formation(i, dr.at);
                dest = gd;
                if let Some(tp) = tpos {
                    let chase = match dr.mode {
                        Mode::Move => false,
                        Mode::Hunt => true,
                        Mode::AttackMove => tdist <= tinfo.max_range.max(melee_reach) || (tinfo.melee_behavior && tdist < 40.0),
                        Mode::Follow if dist(pos, dr.at) > dr.radius * 1.5 => tdist <= engage_r,
                        // 守点 / 跟随范围内：敌进半径迎击
                        _ => dist(tp, dr.at) <= dr.radius + 30.0 || tdist <= engage_r,
                    };
                    if chase {
                        if tdist > engage_r || !self.units[i].target_los {
                            dest = tp;
                        } else {
                            stop = true;
                        }
                    }
                }
            }
        }
        // 开火 / 近战
        let moving_intent = !stop && dist2(dest, pos) > 0.25;
        if tgt != NONE && self.units[i].target_los {
            let target_flying = self.c.types[self.units[tgt as usize].ty as usize].def.flying;
            let can_fire = tdef.speed == 0.0 || tdef.fire_while_moving || !moving_intent;
            if can_fire {
                for k in 0..tdef.weapons.len() {
                    let w = &tdef.weapons[k];
                    if w.free_fall || tdist > w.range || tdist < w.min_range {
                        continue;
                    }
                    let ok = match w.targets {
                        TargetFilter::Any => true,
                        TargetFilter::Ground => !target_flying,
                        TargetFilter::Air => target_flying,
                    };
                    if !ok || self.wstate[ws + k].cd > 0.0 {
                        continue;
                    }
                    let debt = self.wstate[ws+k].cd.max(-dt);
                    self.fire(i, k, tgt as usize, tdist);
                    if w.salvo.is_some() {
                        self.wstate[ws+k].cd += debt;
                        while self.wstate[ws+k].cd < -0.00001 {
                            let left = self.wstate[ws+k].cd;
                            self.fire(i, k, tgt as usize, tdist);
                            self.wstate[ws+k].cd += left;
                        }
                    }
                }
            }
            if tdef.melee.is_some() && tdist <= melee_reach && self.units[i].melee_cd <= 0.0 && (!target_flying || tdef.flying) {
                let dmg = self.units[i].melee_dmg;
                self.units[i].melee_cd = self.units[i].melee_iv * self.units[i].cycle;
                self.units[i].acted = true;
                let (src_ty, src_side, src_player) = (ty as u16, self.units[i].side, self.units[i].player >= 0);
                self.damage(tgt as usize, dmg, i as u32, src_ty, src_side, src_player);
            }
        }
        if !stop && tdef.speed > 0.0 {
            self.move_toward(i, dest, dt);
            if tdef.flying && tdef.altitude >= 100.0 {
                for (k, w) in tdef.weapons.iter().enumerate() {
                    if !w.free_fall || self.wstate[ws+k].cd > 0.0 { continue; }
                    // Bombs inherit horizontal velocity. Test the projected impact
                    // point, never steer a released bomb onto a moving target.
                    let now = self.units[i].pos;
                    let flight = (2.0*tdef.altitude/14.7).sqrt();
                    let travel = dist(pos, now);
                    if travel < 0.01 { continue; }
                    let factor = flight * (1.0/dt + w.speed.unwrap_or(0.)/travel);
                    let aim = [now[0]+(now[0]-pos[0])*factor, now[1]+(now[1]-pos[1])*factor];
                    let mut found = false;
                    let side = self.units[i].side;
                    self.near_side(aim, w.blast_radius, 1-side, |id| {
                        let u = &self.units[id as usize];
                        if u.state == UState::Up && !c.types[u.ty as usize].def.flying
                            && dist2(aim, u.pos) <= w.blast_radius*w.blast_radius { found = true; }
                    });
                    if !found { continue; }
                    let st = &mut self.wstate[ws+k];
                    st.ammo -= 1;
                    st.cd = st.at.interval;
                    if st.ammo == 0 { st.ammo = w.magazine; st.cd += st.at.reload; }
                    self.impacts.push(Impact { ground: true, time: self.now+flight, src:i as u32, src_ty:ty as u16,
                        src_side:side, src_player:false, target:NONE, point:aim, damage:st.at.damage,
                        blast:w.blast_radius, ff:w.friendly_fire });
                    self.res.bombs += 1;
                    self.units[i].acted = true;
                }
            }
        }
    }

    fn player_dest(&self, i: usize, tpos: Option<V2>, tdist: f32, engage_r: f32) -> (V2, bool) {
        let u = &self.units[i];
        let pc = &self.c.players[u.player as usize];
        let main = self.main_squad.map(|s| self.squads[s].center);
        // If every scout is down, a surviving support player takes over the sweep.
        let sweep = pc.policy == PlayerPolicy::Sweep || (pc.policy != PlayerPolicy::Hold
            && self.c.players.iter().any(|p| p.policy == PlayerPolicy::Sweep)
            && !self.player_units.iter().any(|&j| {
                let member = &self.units[j as usize];
                member.state == UState::Up && self.c.players[member.player as usize].policy == PlayerPolicy::Sweep
            }));
        let anchor = match pc.policy {
            PlayerPolicy::Hold => pc.at,
            _ => main.unwrap_or(pc.at),
        };
        if u.hp < pc.retreat_hp * u.max_hp
            && (!sweep || (u.target_los && tdist < engage_r * 0.65)) {
            // 后撤到主力身后：从最近的敌人那边退开 30 m
            let mut dest = anchor;
            if let Some(tp) = tpos {
                let d = dist(tp, anchor).max(1.0);
                dest = [anchor[0] + (anchor[0] - tp[0]) / d * 30.0, anchor[1] + (anchor[1] - tp[1]) / d * 30.0];
            }
            return (self.grid.clamp(dest), false);
        }
        match tpos {
            Some(tp) => {
                let leash_ok = pc.policy != PlayerPolicy::Hold || dist(tp, pc.at) <= 80.0;
                if leash_ok && (tdist > engage_r || !u.target_los) {
                    (tp, false)
                } else if leash_ok {
                    (u.pos, true)
                } else {
                    (anchor, false)
                }
            }
            None if sweep => {
                // Radar steers the surrogate only. Firing still requires normal target acquisition and LOS.
                let nearest = self.squads.iter().zip(&self.c.squads)
                    .filter(|(sq, def)| sq.alive > 0 && def.side == Side::Enemy)
                    .map(|(sq, _)| sq.center)
                    .min_by(|a, b| dist2(u.pos, *a).total_cmp(&dist2(u.pos, *b)));
                (nearest.unwrap_or(anchor), false)
            }
            None => (self.formation(i, anchor), false),
        }
    }

    fn move_toward(&mut self, i: usize, dest: V2, dt: f32) {
        let ty = self.units[i].ty as usize;
        let c = self.c;
        let t = &c.types[ty].def;
        let step = t.speed * dt;
        if step <= 0.0 {
            return;
        }
        let dest = self.grid.clamp(dest);
        let pos = self.units[i].pos;
        if dist2(dest, pos) < 0.04 {
            return;
        }
        let next = if t.flying {
            dest
        } else {
            // 路径缓存：到时间、目的地挪远了、或障碍变了才重算
            let refresh = self.c.cfg.path_refresh;
            let cell = self.grid.cell;
            let u = &self.units[i];
            let moved_goal = dist(dest, u.path_goal);
            let stale = u.path.is_empty()
                || u.path_i >= u.path.len()
                || u.path_ver != self.grid.version
                || self.now >= u.path_at + refresh
                || moved_goal > (4.0 * cell).max(0.1 * dist(pos, dest));
            if stale {
                let mut path = std::mem::take(&mut self.units[i].path);
                path.clear();
                // A flying target above a building is not itself a ground waypoint.
                // Find a walkable firing position with clear LOS, retaining normal shot checks.
                let mut approach = None;
                if u32::MAX != self.units[i].target && !self.units[i].target_los
                    && !t.weapons.is_empty() && self.grid.blocked(dest) {
                    let target = &self.units[self.units[i].target as usize];
                    let height = target.eye + if c.types[target.ty as usize].def.flying { 0.0 } else { self.grid.ground_at(target.pos) };
                    let range = c.types[ty].max_range.min(t.sight);
                    let angle = (pos[1]-dest[1]).atan2(pos[0]-dest[0]);
                    'rings: for fraction in [0.45,0.75,0.95,0.2] {
                        for k in 0..16 {
                            let offset = ((k+1)/2) as f32 * if k%2==0 { -1.0 } else { 1.0 };
                            let (sin,cos) = (angle+offset*std::f32::consts::PI/8.0).sin_cos();
                            let q = self.grid.clamp([dest[0]+cos*range*fraction,dest[1]+sin*range*fraction]);
                            if !self.grid.blocked(q) && self.grid.los(q,self.units[i].eye+self.grid.ground_at(q),target.pos,height)
                                && self.grid.find_path(pos,q,&mut path) {
                                approach = Some(q);
                                break 'rings;
                            }
                        }
                    }
                }
                if approach.is_some() {
                    // find_path already supplied the route.
                } else if self.grid.walkable(pos, dest) {
                    path.push(dest);
                } else if !self.grid.find_path(pos, dest, &mut path) {
                    path.clear();
                    path.push(dest);
                }
                let ver = self.grid.version;
                let u = &mut self.units[i];
                u.path = path;
                u.path_i = 0;
                u.path_goal = dest;
                u.path_at = self.now;
                u.path_ver = ver;
            } else if u.path.len() == 1 && !self.grid.blocked(dest) && self.grid.walkable(pos, dest) {
                // 直线路径：目的地小幅移动时直接跟上
                self.units[i].path[0] = dest;
                self.units[i].path_goal = dest;
            }
            let u = &mut self.units[i];
            while u.path_i + 1 < u.path.len() && dist2(u.path[u.path_i], pos) < (step * step).max(1.0)
                && self.grid.walkable(pos, u.path[u.path_i+1]) {
                u.path_i += 1;
            }
            u.path[u.path_i.min(u.path.len() - 1)]
        };
        let d = dist(next, pos);
        if d < 1e-4 {
            return;
        }
        let k = (step / d).min(1.0);
        let np = self.grid.clamp([pos[0] + (next[0] - pos[0]) * k, pos[1] + (next[1] - pos[1]) * k]);
        if !t.flying && self.grid.blocked(np) && !self.grid.blocked(pos) {
            // 撞墙：作废路径，下帧重算
            self.units[i].path.clear();
            return;
        }
        let u = &mut self.units[i];
        u.pos = np;
        u.moved = true;
    }

    // -------------------------------------------------------------------------------------------------------------
    // 射击与伤害

    fn fire(&mut self, i: usize, k: usize, tgt: usize, d: f32) {
        let ty = self.units[i].ty as usize;
        let c = self.c;
        let w = &c.types[ty].def.weapons[k];
        let ws = self.units[i].wstart as usize + k;
        let cycle = self.units[i].cycle;
        let at = {
            let st = &mut self.wstate[ws];
            st.ammo -= 1;
            if st.ammo == 0 {
                st.ammo = w.magazine;
                st.cd = (st.at.interval + st.at.reload) * cycle;
            } else {
                st.cd = st.at.interval * cycle;
            }
            st.at
        };
        self.units[i].acted = true;
        if let Some(s) = &w.salvo {
            let st = &mut self.wstate[ws];
            if st.ammo != w.magazine && (w.magazine - st.ammo) % s.burst == 0 {
                st.cd += (s.gap - at.interval * s.burst as f32).max(0.0);
            }
            let ammo = st.ammo;
            let pos = self.units[i].pos;
            let side = self.units[i].side;
            let preferred = if self.units[i].placement >= 0 {
                c.placements[self.units[i].placement as usize].prefer_group
            } else { None };
            let mut ids = std::mem::take(&mut self.scratch);
            ids.clear();
            self.near_side(pos, w.range, 1-side, |j| {
                let u = &self.units[j as usize];
                if u.state == UState::Up && dist2(u.pos,pos) <= w.range*w.range && self.los_between(i,j as usize) {
                    ids.push(j);
                }
            });
            let screen = |id: u32| {
                let pi = self.units[id as usize].placement;
                pi >= 0 && preferred.is_some_and(|g| c.placements[pi as usize].groups.contains(&g))
            };
            if preferred.is_some() && ids.iter().any(|&id| screen(id)) { ids.retain(|&id| screen(id)); }
            if ids.is_empty() { ids.push(tgt as u32); }
            let start = i + (w.magazine - ammo) as usize * at.pellets as usize;
            for j in 0..at.pellets as usize {
                let id = ids[(start + j) % ids.len()];
                let point = self.units[id as usize].pos;
                let delay = s.delay;
                let flight = dist(pos,point) / w.speed.unwrap_or(660.0);
                let imp = Impact { ground: false, time: self.now + delay + flight, src: i as u32, src_ty: ty as u16,
                    src_side: side, src_player: false, target: id, point, damage: at.damage,
                    blast: w.blast_radius, ff: w.friendly_fire };
                self.res.launches += 1;
                if screen(id) { self.res.screen_locks += 1; }
                if s.children == 1 { self.impacts.push(imp); }
                else { self.splits.push((self.now + delay, s.children, imp)); }
            }
            self.scratch = ids;
            return;
        }
        let tu = &self.units[tgt];
        let tt = &c.types[tu.ty as usize].def;
        let t_radius = tt.radius;
        let tpos = tu.pos;
        let cone = (d * w.spread_deg.to_radians().tan()).max(0.01);
        let (flight, lateral) = match w.speed {
            Some(v) => {
                let f = d / v;
                (f, tt.speed * f * if tu.moved { 1.0 } else { 0.0 })
            }
            None => (0.0, 0.0),
        };
        let mut p = (t_radius / cone).min(1.0);
        if lateral > 0.0 {
            p *= t_radius / (t_radius + lateral * 0.5);
        }
        let src = self.units[i].side;
        let src_player = self.units[i].player >= 0;
        let dmg = at.damage;
        for _ in 0..at.pellets {
            let hit = self.rng.chance(p);
            let point = if hit {
                tpos
            } else {
                let a = self.rng.range(0.0, std::f32::consts::TAU);
                let r = t_radius + self.rng.f32() * (cone + lateral);
                self.grid.clamp([tpos[0] + r * a.cos(), tpos[1] + r * a.sin()])
            };
            let imp = Impact {
                ground: false,
                time: self.now + flight,
                src: i as u32,
                src_ty: ty as u16,
                src_side: src,
                src_player,
                target: if hit { tgt as u32 } else { NONE },
                point,
                damage: dmg,
                blast: w.blast_radius,
                ff: w.friendly_fire,
            };
            if flight <= 0.0 {
                self.apply_impact(imp);
            } else {
                self.impacts.push(imp);
            }
        }
    }

    fn update_mounts(&mut self) {
        for (pi, p) in self.c.placements.iter().enumerate() {
            if !p.mounted || self.placements[pi].first == NONE { continue; }
            let parent = p.parent.unwrap();
            let hull = self.placements[parent].first as usize;
            let base = self.c.placements[parent].at;
            let pos = self.units[hull].pos;
            let start = self.placements[pi].first as usize;
            for j in start..start+p.count as usize {
                if self.units[j].state != UState::Up { continue; }
                if self.units[hull].state != UState::Up { self.kill(j); }
                else { self.units[j].pos = self.grid.clamp([pos[0]+p.at[0]-base[0], pos[1]+p.at[1]-base[1]]); }
            }
        }
    }

    fn support(&mut self) {
        while let Some((s, ty, to)) = self.c.strikes.get(self.next_strike) {
            if s.time > self.now { break; }
            self.next_strike += 1;
            let target = to.map_or(NONE, |p| self.placements[p].first);
            if to.is_some() && (target == NONE || self.units[target as usize].state != UState::Up) { continue; }
            self.res.support_hits += 1;
            self.apply_impact(Impact { ground: target==NONE, time: self.now, src: NONE, src_ty: *ty as u16, src_side: 0,
                src_player: false, target, point: s.point, damage: s.damage, blast: s.blast, ff: true });
        }
        let mut j = 0;
        while j < self.splits.len() {
            if self.splits[j].0 > self.now { j += 1; continue; }
            let (_, n, imp) = self.splits.swap_remove(j);
            self.res.children += n;
            // A destroyed lock leaves the last aim point. No free new lock.
            for _ in 0..n {
                let mut child = imp;
                child.time += self.rng.range(0.0, 0.1);
                self.impacts.push(child);
            }
        }
    }

    fn resolve_impacts(&mut self) -> bool {
        if self.impacts.is_empty() {
            return false;
        }
        let mut list = std::mem::take(&mut self.impacts);
        let mut back = std::mem::take(&mut self.impacts_back);
        back.clear();
        let mut any = false;
        for imp in list.drain(..) {
            if imp.time <= self.now {
                self.apply_impact(imp);
                any = true;
            } else {
                back.push(imp);
            }
        }
        self.impacts = back;
        self.impacts_back = list;
        any
    }

    fn apply_impact(&mut self, imp: Impact) {
        if imp.blast <= 0.0 {
            if imp.target != NONE {
                let t = imp.target as usize;
                // 弹到时目标还站着且没跑出体型太多才算命中
                let tu = &self.units[t];
                let r = self.c.types[tu.ty as usize].def.radius;
                if tu.state == UState::Up && dist(tu.pos, imp.point) <= r + 2.0 + self.c.types[tu.ty as usize].def.speed * 0.5 {
                    self.damage(t, imp.damage, imp.src, imp.src_ty, imp.src_side, imp.src_player);
                }
            }
            return;
        }
        let point = if imp.target != NONE && self.units[imp.target as usize].state == UState::Up {
            self.units[imp.target as usize].pos
        } else {
            imp.point
        };
        let r = imp.blast;
        let mut hits = std::mem::take(&mut self.scratch);
        hits.clear();
        self.near(point, r, |j| hits.push(j));
        for &j in &hits {
            let u = &self.units[j as usize];
            if u.side == imp.src_side && !imp.ff {
                continue;
            }
            let def = &self.c.types[u.ty as usize].def;
            let dy = if imp.ground && def.flying { def.altitude } else { 0.0 };
            let d = ((dist2(u.pos, point) + dy*dy).sqrt() - def.radius).max(0.0);
            if d > r {
                continue;
            }
            let falloff = 1.0 - 0.5 * d / r;
            self.damage(j as usize, imp.damage * falloff, imp.src, imp.src_ty, imp.src_side, imp.src_player);
        }
        self.scratch = hits;
        // 可破坏障碍
        for oi in 0..self.grid.obstacles.len() {
            let o = &self.grid.obstacles[oi];
            if o.alive && o.hp.is_some() && o.distance(point) <= r && self.grid.damage_obstacle(oi, imp.damage) {
                self.res.obstacles_destroyed += 1;
            }
        }
    }

    fn damage(&mut self, t: usize, amount: f32, src: u32, src_ty: u16, src_side: u8, src_player: bool) {
        let u = &mut self.units[t];
        if u.state != UState::Up || amount <= 0.0 {
            return;
        }
        let eff = amount.min(u.hp);
        let tty = u.ty as usize;
        let tside = u.side;
        u.hp -= amount;
        if src_side != tside {
            if eff > 0.0 { self.res.last_damage = self.now; }
            u.last_attacker = src;
            u.last_hit_at = self.now;
            let sq = u.squad as usize;
            self.squad_hurt[sq] = self.now;
        }
        let dead = u.hp <= 0.0;
        self.res.dmg_taken[tty] += eff;
        if src_side == tside {
            self.res.friendly_fire += eff;
        } else {
            self.res.dmg_dealt[src_ty as usize] += eff;
            if src_side == 0 {
                self.res.friend_damage += eff;
                if src_player {
                    self.res.player_damage += eff;
                }
            }
        }
        if dead {
            let down = self.c.types[tty].def.down.clone();
            match down {
                Some(d) if self.units[t].downs < d.max_downs => {
                    let u = &mut self.units[t];
                    u.state = UState::Down;
                    u.hp = 0.0;
                    u.downs += 1;
                    u.down_timer = d.bleedout;
                    u.target = NONE;
                    self.up_count[tside as usize] -= 1;
                    self.squad_down[u.squad as usize] += 1;
                    self.res.downs += 1;
                }
                _ => self.kill(t),
            }
        }
    }

    fn kill(&mut self, t: usize) {
        let u = &mut self.units[t];
        match u.state {
            UState::Up => self.up_count[u.side as usize] -= 1,
            UState::Down => self.squad_down[u.squad as usize] -= 1,
            UState::Dead => {}
        }
        u.state = UState::Dead;
        u.hp = 0.0;
        u.target = NONE;
        let (side, ty, pos, pl) = (u.side as usize, u.ty as usize, u.pos, u.placement);
        self.res.lost[side][ty] += 1;
        let b = self.c.bounds;
        let hc = self.c.cfg.heat_cell;
        let x = (((pos[0] - b[0]) / hc).floor().max(0.0) as usize).min(self.c.heat_w - 1);
        let z = (((pos[1] - b[1]) / hc).floor().max(0.0) as usize).min(self.c.heat_h - 1);
        self.res.deaths.push(((z * self.c.heat_w + x) as u32, side as u8));
        if pl >= 0 {
            for &g in &self.c.placements[pl as usize].groups {
                self.group_alive[g] -= 1;
            }
        }
    }

    fn revive(&mut self, t: usize) {
        let ty = self.units[t].ty as usize;
        let frac = self.c.types[ty].def.down.as_ref().map_or(0.3, |d| d.revive_hp);
        let u = &mut self.units[t];
        if u.state != UState::Down {
            return;
        }
        u.state = UState::Up;
        self.up_count[u.side as usize] += 1;
        self.squad_down[u.squad as usize] -= 1;
        u.hp = u.max_hp * frac;
        u.retarget_at = self.now;
        self.res.revives += 1;
    }

    // -------------------------------------------------------------------------------------------------------------
    // 胜负

    fn side_wiped(&self, side: u8) -> bool {
        if self.up_count[side as usize] > 0 {
            return false;
        }
        let s = if side == 0 { Side::Friend } else { Side::Enemy };
        // A reinforcement conditional on killing surviving enemies cannot
        // rescue a wiped team. Preserve timed waves and already fired shots.
        let sealed = self.c.cfg.campaign_clearance && side == 0 && self.impacts.is_empty()
            && self.squad_down.iter().all(|&n| n == 0);
        !self.c.placements.iter().zip(&self.placements).any(|(p, r)| {
            p.side == s && r.waves_left > 0 && !(sealed &&
                p.group_below.is_some_and(|(g,n)| self.group_alive[g] >= n))
        })
    }

    fn cond_met(&mut self, idx: usize, side: u8, c: &CondC, dt: f32) -> bool {
        match c {
            CondC::Annihilate => self.side_wiped(1 - side),
            CondC::PlayersDead => {
                !self.player_units.is_empty() && self.player_units.iter().all(|&p| self.units[p as usize].state == UState::Dead)
            }
            CondC::Hold { point, radius, seconds } => {
                let r2 = radius * radius;
                let mut mine = false;
                let mut theirs = false;
                self.near(*point, *radius, |j| {
                    let u = &self.units[j as usize];
                    if dist2(u.pos, *point) <= r2 {
                        if u.side == side {
                            mine = true;
                        } else {
                            theirs = true;
                        }
                    }
                });
                if mine && !theirs {
                    self.hold_timers[idx] += dt;
                } else {
                    self.hold_timers[idx] = 0.0;
                }
                self.hold_timers[idx] >= *seconds
            }
        }
    }

    fn check_victory(&mut self, dt: f32) -> Option<Outcome> {
        let c = self.c;
        let nf = c.friend_conds.len();
        let mut f_win = false;
        let mut e_win = false;
        for k in 0..nf {
            if self.cond_met(k, 0, &c.friend_conds[k], dt) {
                f_win = true;
                if self.res.objectives[k].is_none() {
                    self.res.objectives[k] = Some(self.now);
                }
            }
        }
        for k in 0..c.enemy_conds.len() {
            if self.cond_met(nf + k, 1, &c.enemy_conds[k], dt) {
                e_win = true;
                if self.res.objectives[nf + k].is_none() {
                    self.res.objectives[nf + k] = Some(self.now);
                }
            }
        }
        match (f_win, e_win) {
            (true, true) => Some(Outcome::Draw),
            (true, false) => Some(Outcome::Friend),
            (false, true) => Some(Outcome::Enemy),
            _ => None,
        }
    }
}

/// 跑一局。
pub fn run_one(c: &Compiled, seed: u64) -> RunResult {
    Sim::new(c, seed).run()
}

/// 跑一局并每帧检查不变量（测试用，慢）。
pub fn run_checked(c: &Compiled, seed: u64) -> (RunResult, Vec<String>) {
    let mut s = Sim::new(c, seed);
    s.check = true;
    s.run_inner()
}
