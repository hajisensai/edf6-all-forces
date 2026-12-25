//! 场景文件（JSON，`version` = 1）：地图白模、单位类型表、摆放、小队目标、指令、胜负条件、等级与旋钮、设计意图、变体。
//!
//! 结构错误（缺字段、拼错字段、类型不对）由 serde_path_to_error 给出字段路径；语义错误（引用了不存在的类型 / 点位、
//! 数值越界）由 [`Scenario::validate`] 逐条给出字段路径。

use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::collections::BTreeMap;

pub const VERSION: u32 = 1;

#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct Scenario {
    #[serde(default)]
    pub strikes: Vec<Strike>,
    pub version: u32,
    pub name: String,
    /// 说明（示例场景在这里注明「数值自拟」）。
    #[serde(default)]
    pub note: String,
    #[serde(default)]
    pub sim: SimConfig,
    #[serde(default)]
    pub level: LevelConfig,
    #[serde(default)]
    pub knobs: Knobs,
    #[serde(default)]
    pub intent: Option<Intent>,
    pub map: MapDef,
    pub unit_types: BTreeMap<String, UnitType>,
    #[serde(default)]
    pub squads: BTreeMap<String, SquadDef>,
    pub placements: Vec<Placement>,
    #[serde(default)]
    pub players: Vec<PlayerDef>,
    #[serde(default)]
    pub commands: Vec<Command>,
    #[serde(default)]
    pub victory: Victory,
    #[serde(default)]
    pub variants: Vec<Variant>,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields, default)]
pub struct SimConfig {
    /// 固定步长（秒）。
    pub dt: f32,
    /// 寻路 / 遮挡网格的格边长（米）。
    pub grid_cell: f32,
    pub spawn_snap: f32,
    /// Campaign elimination scenarios only. Allow a free NPC team to seek distant objectives.
    pub campaign_clearance: bool,
    /// Optional additional time to follow unfinished fights. Always record the original deadline.
    pub followup_seconds: f32,
    /// 阵亡热力的格边长（米）。
    pub heat_cell: f32,
    /// 单位重新选目标的间隔（秒）。
    pub retarget: f32,
    /// 单位路径重算的最短间隔（秒）。
    pub path_refresh: f32,
    /// 锚定目标的拴绳（米）：活动半径 = 守点 / 推进点半径 + 它（插件 ini NpcGoalLeash，默认 kLeashExtra）。
    pub leash: f32,
}

impl Default for SimConfig {
    fn default() -> Self {
        SimConfig { campaign_clearance: false, followup_seconds: 0.0, spawn_snap: 0.0, dt: 0.1, grid_cell: 4.0, heat_cell: 50.0, retarget: 0.5, path_refresh: 3.0, leash: crate::goal::K_LEASH_EXTRA }
    }
}

#[derive(Serialize, Deserialize, Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
#[serde(rename_all = "snake_case")]
pub enum Difficulty {
    Easy,
    Normal,
    Hard,
    Hardest,
    Inferno,
}

/// 原版等级缩放的输入（公式见 level.rs，出处是逆向笔记）。
#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields, default)]
pub struct LevelConfig {
    pub difficulty: Difficulty,
    /// 关卡进度 0..1（= 关卡序号 / (任务数 − 1)）。
    pub progress: f32,
    /// 直接给任务等级 lv（如 17）；给了就不按进度插值，进度由它反推（援军界面等级要用）。
    pub mission_level: Option<f32>,
    /// 覆盖难度行的 [lvMin, lvMax]。
    pub level_range: Option<[f32; 2]>,
    /// 难度耐久系数（敌怪，0xD7720 的难度部分）。
    pub enemy_durability_factor: f32,
    /// 联机人数系数（敌怪耐久）。
    pub online_factor: f32,
    /// 难度行的友军攻击系数（原版任务友军，0xD77B0 / 0xD7870）。
    pub ally_attack_factor: f32,
    /// 友军 HP 系数（0xD7810 / 0xD78D0）。
    pub ally_durability_factor: f32,
    /// 敌怪伤害随有效等级缩放：没有 `by_level.damage` 曲线的武器 × s（默认开：已解出的敌人公式全都随 s 涨，
    /// 难度只经等级区间起作用——敌人子弹伤害过的 0xD7700 是恒等函数，见 docs/plans/feature-2026-12-14-balance-sim.md）。
    pub enemy_damage_scales_with_level: bool,
    /// 覆盖援军界面等级表（联机剧情 CONFIG.SGO 成员 7[难度] 元素 6 的原始值）。
    pub support_ui_table: Option<Vec<f32>>,
    /// 援军载具 / 飞机的伤害曲线：[[界面等级, 伤害倍率], ...]，线性插值、两端保持（tools/call_weapons.py request_tier）。
    pub support_damage_curve: Vec<[f32; 2]>,
}

impl Default for LevelConfig {
    fn default() -> Self {
        LevelConfig {
            difficulty: Difficulty::Normal,
            progress: 0.0,
            mission_level: None,
            level_range: None,
            enemy_durability_factor: 1.0,
            online_factor: 1.0,
            ally_attack_factor: 1.0,
            ally_durability_factor: 1.0,
            enemy_damage_scales_with_level: true,
            support_ui_table: None,
            support_damage_curve: Vec::new(),
        }
    }
}

/// 叠在原版等级缩放之上的额外乘数（平衡旋钮）。
#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields, default)]
pub struct Knobs {
    pub enemy_hp: f32,
    pub enemy_damage: f32,
    /// 友军 NPC（非载具、非玩家）伤害，用来模拟「NPC 不拿满级武器」。
    pub npc_damage: f32,
    /// 友军 NPC 射击间隔与装填时间的乘数（>1 更慢）。
    pub npc_reload: f32,
    pub vehicle_hp: f32,
    pub vehicle_damage: f32,
    pub player_hp: f32,
    pub player_damage: f32,
    /// 按场上友军 NPC 战力给敌方血量的额外乘数（可选）。
    pub enemy_hp_by_ally_power: Option<AllyPowerScaling>,
}

impl Default for Knobs {
    fn default() -> Self {
        Knobs {
            enemy_hp: 1.0,
            enemy_damage: 1.0,
            npc_damage: 1.0,
            npc_reload: 1.0,
            vehicle_hp: 1.0,
            vehicle_damage: 1.0,
            player_hp: 1.0,
            player_damage: 1.0,
            enemy_hp_by_ally_power: None,
        }
    }
}

/// 敌方血量额外乘数 = clamp(base + coef × (P / ref_power)^exponent, min, max)，P = 友军 NPC 战力（Σ 血量 × 持续 DPS）。
#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct AllyPowerScaling {
    pub ref_power: f64,
    #[serde(default = "one")]
    pub base: f32,
    pub coef: f32,
    #[serde(default = "one")]
    pub exponent: f32,
    #[serde(default = "one")]
    pub min: f32,
    #[serde(default = "big")]
    pub max: f32,
}

fn one() -> f32 {
    1.0
}
fn big() -> f32 {
    1e9
}
fn yes() -> bool {
    true
}

#[derive(Serialize, Deserialize, Clone, Copy, Debug, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum Stance {
    /// 友军优势
    AllyAdvantage,
    /// 均势
    Even,
    /// 友军劣势
    AllyDisadvantage,
    /// 无友军（玩家独战）
    Solo,
}

/// 设计意图与目标区间；没写的区间按 stance 的默认值（metrics.rs default_targets）。
#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct Intent {
    pub stance: Stance,
    #[serde(default)]
    pub win_rate_no_player: Option<[f32; 2]>,
    #[serde(default)]
    pub win_rate_with_player: Option<[f32; 2]>,
    #[serde(default)]
    pub duration: Option<[f32; 2]>,
    #[serde(default)]
    pub player_damage_share: Option<[f32; 2]>,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(untagged)]
pub enum PointRef {
    Name(String),
    Xz([f32; 2]),
}

#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct MapDef {
    /// [xmin, zmin, xmax, zmax]（米）。
    pub bounds: [f32; 4],
    #[serde(default)]
    pub obstacles: Vec<BoxDef>,
    /// 高度区（高地）：站在上面的单位视线抬高 height 米。
    #[serde(default)]
    pub heights: Vec<BoxDef>,
    #[serde(default)]
    pub points: BTreeMap<String, [f32; 2]>,
    #[serde(default)]
    pub routes: BTreeMap<String, Vec<PointRef>>,
}

/// 方块（建筑 / 高度区）：中心、长宽（x、z 方向，转角前）、绕竖轴的转角、高度、可选血量（可被打掉）。
#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct BoxDef {
    #[serde(default)]
    pub name: String,
    pub center: [f32; 2],
    pub size: [f32; 2],
    #[serde(default)]
    pub angle_deg: f32,
    #[serde(default = "ten")]
    pub height: f32,
    #[serde(default)]
    pub hp: Option<f32>,
}

fn ten() -> f32 {
    10.0
}

#[derive(Serialize, Deserialize, Clone, Copy, Debug, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum Scaling {
    /// 敌怪：HP × s × 难度耐久系数 × 人数系数。
    Enemy,
    /// 原版任务脚本放的友军（含载具）：HP × s × 友军 HP 系数，伤害 × 友军攻击系数 × s。
    MissionAlly,
    /// 插件呼叫的援军步兵：HP 同上，攻击系数固定 1（武器在类型表里就写「前一型号」的数值）。
    SupportInfantry,
    /// 插件援军载具 / 飞机：HP 同上，伤害 × 界面等级曲线。
    SupportVehicle,
    /// 玩家替身：不随等级缩放（类型表里直接写玩家的装备数值）。
    Player,
    /// 不缩放。
    Fixed,
}

#[derive(Serialize, Deserialize, Clone, Copy, Debug, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum Behavior {
    /// 有近战无武器 → 近战冲锋，否则远程保持射程。
    Auto,
    Melee,
    Ranged,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct UnitType {
    #[serde(default)]
    pub medic: Option<Medic>,
    /// 基础血量（等级 1 / s = 1 时）。
    pub hp: f32,
    /// 移速（米 / 秒）。
    pub speed: f32,
    #[serde(default = "half")]
    pub radius: f32,
    #[serde(default)]
    pub flying: bool,
    /// 飞行高度（米，飞行单位）。
    #[serde(default)]
    pub altitude: f32,
    #[serde(default = "sight")]
    pub sight: f32,
    pub scaling: Scaling,
    /// 载具（吃载具旋钮）。
    #[serde(default)]
    pub vehicle: bool,
    #[serde(default)]
    pub weapons: Vec<Weapon>,
    #[serde(default)]
    pub melee: Option<Melee>,
    /// 倒地 / 救起（没有就是直接阵亡）。
    #[serde(default)]
    pub down: Option<DownRule>,
    /// 会去救倒地的队友。
    #[serde(default)]
    pub revives: bool,
    #[serde(default = "auto_behavior")]
    pub behavior: Behavior,
    /// 远程单位保持在 keep_range × 射程处交战。
    #[serde(default = "keep")]
    pub keep_range: f32,
    #[serde(default = "yes")]
    pub fire_while_moving: bool,
    /// 每秒回血（模拟回复道具，主要给玩家替身用）。
    #[serde(default)]
    pub regen: f32,
    /// 攻击（伤害或节奏）是占位值、没从游戏数据解出来：run / suite 统计这类单位的占比并在占比高时警告。
    #[serde(default)]
    pub placeholder: bool,
    /// 类型自带的等级倍率（SGO game_object_level_adjust：金蚁 5、银蛛 1.5…）；s = placement.level × 它 × lv / 10。
    #[serde(default = "one_f")]
    pub level_adjust: f32,
    /// 不攻击也不移动（蚁卵、巢、生成器、运输船…）：只当靶子。
    #[serde(default)]
    pub passive: bool,
}

fn half() -> f32 {
    0.5
}
fn sight() -> f32 {
    150.0
}
fn keep() -> f32 {
    0.8
}
fn auto_behavior() -> Behavior {
    Behavior::Auto
}

#[derive(Serialize, Deserialize, Clone, Copy, Debug, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum TargetFilter {
    Any,
    Ground,
    Air,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct Medic {
    pub heal: f32,
    pub ammo: u32,
    pub range: f32,
    pub radius: f32,
    pub interval: f32,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct Salvo {
    pub children: u32,
    pub delay: f32,
    pub burst: u32,
    pub gap: f32,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct Strike {
    pub time: f32,
    pub source: String,
    pub point: [f32; 2],
    pub damage: f32,
    pub blast: f32,
    #[serde(default)]
    pub target: Option<String>,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct Weapon {
    #[serde(default)]
    pub free_fall: bool,
    #[serde(default)]
    pub salvo: Option<Salvo>,
    #[serde(default)]
    pub name: String,
    /// 每发伤害（等级 1）。
    pub damage: f32,
    /// 每次射击的弹丸数（霰弹）。
    #[serde(default = "one_u")]
    pub pellets: u32,
    /// 弹匣容量。
    #[serde(default = "one_u")]
    pub magazine: u32,
    /// 射击间隔（秒）。
    pub interval: f32,
    /// 装填时间（秒）。
    #[serde(default)]
    pub reload: f32,
    pub range: f32,
    #[serde(default)]
    pub min_range: f32,
    /// 弹速（米 / 秒）；不写 = 即中。
    #[serde(default)]
    pub speed: Option<f32>,
    /// 散布半角（度）。
    #[serde(default = "spread")]
    pub spread_deg: f32,
    #[serde(default)]
    pub blast_radius: f32,
    #[serde(default)]
    pub friendly_fire: bool,
    #[serde(default = "any_target")]
    pub targets: TargetFilter,
    /// 敌人的量随等级系数 s 变（从原版公式导出）；写了就替代对应的固定值。只对 `scaling: enemy` 生效。
    #[serde(default)]
    pub by_level: Option<ByLevel>,
}

/// 随等级变的量：`k[0] + k[1]·s + k[2]·s² + k[3]/s`，再夹到 [min, max]。s = 敌人等级系数（placement.level × lv / 10，
/// 对象 +0x49C / 10）。
#[derive(Serialize, Deserialize, Clone, Debug, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct Curve {
    pub k: Vec<f32>,
    #[serde(default)]
    pub min: Option<f32>,
    #[serde(default)]
    pub max: Option<f32>,
}

impl Curve {
    pub fn at(&self, s: f32) -> f32 {
        let c = |i: usize| self.k.get(i).copied().unwrap_or(0.0);
        let s = s.max(1e-3);
        let mut v = c(0) + c(1) * s + c(2) * s * s + c(3) / s;
        if let Some(m) = self.min {
            v = v.max(m);
        }
        if let Some(m) = self.max {
            v = v.min(m);
        }
        v
    }
    fn check(&self, path: &str, errs: &mut Vec<(String, &'static str)>) {
        if self.k.is_empty() || self.k.len() > 4 || self.k.iter().any(|v| !v.is_finite()) {
            errs.push((format!("{path}.k"), "要 1~4 个有限数（k0 + k1·s + k2·s² + k3/s）"));
        }
        if let (Some(a), Some(b)) = (self.min, self.max) {
            if a > b {
                errs.push((path.to_string(), "min > max"));
            }
        }
    }
}

/// 武器 / 近战随等级变的量（伤害：每发 / 每下；弹丸数取整；间隔、装填：秒）。
#[derive(Serialize, Deserialize, Clone, Debug, Default, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct ByLevel {
    #[serde(default)]
    pub damage: Option<Curve>,
    #[serde(default)]
    pub pellets: Option<Curve>,
    #[serde(default)]
    pub interval: Option<Curve>,
    #[serde(default)]
    pub reload: Option<Curve>,
}

impl ByLevel {
    fn check(&self, path: &str, melee: bool, errs: &mut Vec<(String, &'static str)>) {
        for (k, c) in [("damage", &self.damage), ("pellets", &self.pellets), ("interval", &self.interval), ("reload", &self.reload)] {
            if let Some(c) = c {
                c.check(&format!("{path}.{k}"), errs);
                if melee && (k == "pellets" || k == "reload") {
                    errs.push((format!("{path}.{k}"), "近战只有 damage / interval"));
                }
            }
        }
    }
}

fn one_f() -> f32 {
    1.0
}
fn one_u() -> u32 {
    1
}
fn spread() -> f32 {
    1.0
}
fn any_target() -> TargetFilter {
    TargetFilter::Any
}

#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct Melee {
    pub damage: f32,
    pub interval: f32,
    pub reach: f32,
    #[serde(default)]
    pub by_level: Option<ByLevel>,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct DownRule {
    /// 倒地后多久没人救就阵亡（秒）。
    #[serde(default = "bleed")]
    pub bleedout: f32,
    /// 救起所需时间（秒）。
    #[serde(default = "three")]
    pub revive_time: f32,
    /// 救起后的血量比例。
    #[serde(default = "revive_hp")]
    pub revive_hp: f32,
    /// 最多倒地几次，再倒就阵亡。
    #[serde(default = "three_u")]
    pub max_downs: u32,
}

fn bleed() -> f32 {
    60.0
}
fn three() -> f32 {
    3.0
}
fn revive_hp() -> f32 {
    0.3
}
fn three_u() -> u32 {
    3
}

#[derive(Serialize, Deserialize, Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
#[serde(rename_all = "snake_case")]
pub enum Side {
    Friend,
    Enemy,
}

impl Side {
    pub fn index(self) -> usize {
        match self {
            Side::Friend => 0,
            Side::Enemy => 1,
        }
    }
    pub fn name(self) -> &'static str {
        match self {
            Side::Friend => "friend",
            Side::Enemy => "enemy",
        }
    }
}

#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct Placement {
    #[serde(default)]
    pub parent: Option<String>,
    #[serde(default)]
    pub mounted: bool,
    #[serde(default)]
    pub prefer_group: Option<String>,
    pub name: String,
    pub side: Side,
    pub unit: String,
    #[serde(default = "one_u")]
    pub count: u32,
    pub at: PointRef,
    /// 成员在出生点周围散开的半径（米）。
    #[serde(default = "spread_m")]
    pub spread: f32,
    /// 所属小队（默认 = 条目名）。
    #[serde(default)]
    pub squad: Option<String>,
    /// 计数分组（触发条件「某组存活数低于 N」用）。
    #[serde(default)]
    pub groups: Vec<String>,
    /// 脚本 level 倍率（CreateEnemy 第三参数，常见 1.0 / 0.5 / 0.75）。
    #[serde(default = "one")]
    pub level: f32,
    #[serde(default)]
    pub trigger: Trigger,
    /// 满足条件后再追加的次数与间隔（增援）。
    #[serde(default)]
    pub repeat: Option<Repeat>,
}

fn spread_m() -> f32 {
    10.0
}

#[derive(Serialize, Deserialize, Clone, Debug, Default)]
#[serde(deny_unknown_fields)]
pub struct Trigger {
    /// 最早出现时刻（秒）。
    #[serde(default)]
    pub time: f32,
    /// 并且某组存活数低于 count 时才出现。
    #[serde(default)]
    pub group_below: Option<GroupBelow>,
    /// Evaluate the gate once at the scheduled time instead of waiting for losses.
    #[serde(default)]
    pub skip_if_full: bool,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct GroupBelow {
    pub group: String,
    pub count: u32,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct Repeat {
    pub interval: f32,
    pub times: u32,
}

#[derive(Serialize, Deserialize, Clone, Copy, Debug, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum PlayerPolicy {
    /// 跟随友军主力（存活最多的友军小队）。
    FollowMain,
    /// 优先集火威胁最高者（血量 × DPS 最大的可见敌人）。
    FocusThreat,
    /// 按雷达追最近的存活敌群，进入视野后按威胁选目标。雷达只参与移动。
    Sweep,
    /// 守在出生点。
    Hold,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct PlayerDef {
    pub name: String,
    pub unit: String,
    pub at: PointRef,
    #[serde(default = "follow_main")]
    pub policy: PlayerPolicy,
    /// 血量低于这个比例时后撤到主力身后。
    #[serde(default = "retreat")]
    pub retreat_hp: f32,
}

fn follow_main() -> PlayerPolicy {
    PlayerPolicy::FollowMain
}
fn retreat() -> f32 {
    0.3
}

/// 小队的自带目标（基础目标）；规则见 goal.rs（与 src/npc_goal_logic.h 同一套）。
#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct SquadDef {
    pub goal: GoalDef,
}

/// 基础目标（C++ Base）。support / regroup 不是基础目标，由规则自选。
#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(tag = "kind", rename_all = "snake_case", deny_unknown_fields)]
pub enum GoalDef {
    /// 没有基础目标：自由小队（搜剿 200 m 内的敌群，没有就原地待命）。友军小队不写目标时就是它。
    None {},
    /// 跟着玩家（招募来的小队；有玩家替身时跟最近的那个，没有玩家时原地待命）。不参与支援 / 收拢。
    Follow {},
    /// 守点：敌进半径迎击，清完回位。锚点 = 这个点。
    Hold {
        point: PointRef,
        #[serde(default = "hold_r")]
        radius: f32,
    },
    /// 沿路线 / 点（最多 8 个）推进，边打边走，到点且点上没敌群算到达，全部到过守最后一个。锚点 = 正在去的点。
    Advance {
        #[serde(default)]
        route: Option<String>,
        #[serde(default)]
        points: Vec<PointRef>,
        #[serde(default = "hold_r")]
        radius: f32,
    },
    /// 护送某小队（它全灭后改守它最后的位置）。
    Escort {
        squad: String,
        #[serde(default = "hold_r")]
        radius: f32,
    },
    /// 搜剿最近敌群（友军：200 m 内；敌军：全图最近的友方单位）。
    Hunt {},
}

fn hold_r() -> f32 {
    30.0
}

/// 玩家指令（C++ mapcmd::Command）：move = 只走；guard = 守那个点；attack_move = 边打边走。
#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct PlayerOrder {
    pub kind: OrderKind,
    pub at: PointRef,
}

#[derive(Serialize, Deserialize, Clone, Copy, Debug, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum OrderKind {
    Move,
    Guard,
    AttackMove,
}

/// 时刻指令：改自带目标（脚本的 Advance 之类）、下玩家指令、取消玩家指令。
#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct Command {
    pub time: f32,
    pub squad: String,
    #[serde(default)]
    pub set_base: Option<GoalDef>,
    #[serde(default)]
    pub order: Option<PlayerOrder>,
    #[serde(default)]
    pub cancel_order: bool,
}

#[derive(Serialize, Deserialize, Clone, Copy, Debug, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum Outcome {
    Friend,
    Enemy,
    Draw,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields, default)]
pub struct Victory {
    pub time_limit: f32,
    pub on_timeout: Outcome,
    /// 任一条件成立即友军胜。
    pub friend: Vec<Cond>,
    /// 任一条件成立即敌军胜。
    pub enemy: Vec<Cond>,
}

impl Default for Victory {
    fn default() -> Self {
        Victory {
            time_limit: 600.0,
            on_timeout: Outcome::Draw,
            friend: vec![Cond::Annihilate {}],
            enemy: vec![Cond::Annihilate {}],
        }
    }
}

#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(tag = "kind", rename_all = "snake_case", deny_unknown_fields)]
pub enum Cond {
    /// 对方全灭（含尚未出场的增援都用完；友军全部倒地也算全灭）。
    Annihilate {},
    /// 守住 / 占领：本方有单位在半径内、对方没有，连续 seconds 秒。
    Hold {
        point: PointRef,
        radius: f32,
        seconds: f32,
    },
    /// 玩家替身全部阵亡（只在带玩家替身时有意义）。
    PlayersDead {},
}

#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct Variant {
    pub name: String,
    pub patch: Vec<PatchOp>,
}

/// JSON 补丁（RFC 6902 的 add / replace / remove，加一个 scale：数值乘以 value）。路径是 JSON Pointer。
#[derive(Serialize, Deserialize, Clone, Debug)]
#[serde(deny_unknown_fields)]
pub struct PatchOp {
    pub op: PatchKind,
    pub path: String,
    #[serde(default)]
    pub value: Value,
}

#[derive(Serialize, Deserialize, Clone, Copy, Debug, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum PatchKind {
    Add,
    Replace,
    Remove,
    Scale,
}

/// 读场景：结构错误带字段路径。
pub fn parse_value(v: Value) -> Result<Scenario, String> {
    let s: Scenario = serde_path_to_error::deserialize(v).map_err(|e| {
        let path = e.path().to_string();
        format!("{}: {}", if path == "." { "(根)".to_string() } else { path }, e.inner())
    })?;
    s.validate()?;
    Ok(s)
}

pub fn parse_str(text: &str) -> Result<Scenario, String> {
    let v: Value = serde_json::from_str(text).map_err(|e| format!("JSON 语法错误: {e}"))?;
    parse_value(v)
}

/// 场景原文（Value）+ 展开出来的变体（基准在第 0 个，名字 "base"）。
pub fn expand_variants(root: &Value) -> Result<Vec<(String, Value)>, String> {
    let mut base = root.clone();
    let variants = match base.as_object_mut().and_then(|o| o.remove("variants")) {
        Some(v) => v,
        None => Value::Array(Vec::new()),
    };
    let list: Vec<Variant> =
        serde_path_to_error::deserialize(variants).map_err(|e| format!("variants{}: {}", e.path(), e.inner()))?;
    let mut out = vec![("base".to_string(), base.clone())];
    for (i, var) in list.iter().enumerate() {
        let mut v = base.clone();
        for (j, op) in var.patch.iter().enumerate() {
            apply_patch(&mut v, op).map_err(|e| format!("variants[{i}].patch[{j}] ({}): {e}", var.name))?;
        }
        out.push((var.name.clone(), v));
    }
    Ok(out)
}

fn unescape(token: &str) -> String {
    token.replace("~1", "/").replace("~0", "~")
}

/// 应用一条补丁。
pub fn apply_patch(root: &mut Value, op: &PatchOp) -> Result<(), String> {
    if !op.path.starts_with('/') {
        return Err(format!("路径 {:?} 要以 / 开头（JSON Pointer）", op.path));
    }
    let tokens: Vec<String> = op.path[1..].split('/').map(unescape).collect();
    let (last, parents) = tokens.split_last().ok_or("空路径")?;
    let mut cur = &mut *root;
    for t in parents {
        cur = match cur {
            Value::Object(m) => m.get_mut(t).ok_or_else(|| format!("{}: 没有字段 {t:?}", op.path))?,
            Value::Array(a) => {
                let i: usize = t.parse().map_err(|_| format!("{}: {t:?} 不是数组下标", op.path))?;
                let n = a.len();
                a.get_mut(i).ok_or_else(|| format!("{}: 下标 {i} 越界（长度 {n}）", op.path))?
            }
            _ => return Err(format!("{}: {t:?} 的上一级不是对象或数组", op.path)),
        };
    }
    match (op.op, cur) {
        (PatchKind::Add, Value::Object(m)) => {
            m.insert(last.clone(), op.value.clone());
        }
        (PatchKind::Add, Value::Array(a)) => {
            if last == "-" {
                a.push(op.value.clone());
            } else {
                let i: usize = last.parse().map_err(|_| format!("{}: {last:?} 不是数组下标", op.path))?;
                if i > a.len() {
                    return Err(format!("{}: 下标 {i} 越界", op.path));
                }
                a.insert(i, op.value.clone());
            }
        }
        (PatchKind::Replace, Value::Object(m)) => {
            if !m.contains_key(last) {
                return Err(format!("{}: 没有字段 {last:?} 可替换（新增用 add）", op.path));
            }
            m.insert(last.clone(), op.value.clone());
        }
        (PatchKind::Replace, Value::Array(a)) => {
            let i: usize = last.parse().map_err(|_| format!("{}: {last:?} 不是数组下标", op.path))?;
            let slot = a.get_mut(i).ok_or_else(|| format!("{}: 下标 {i} 越界", op.path))?;
            *slot = op.value.clone();
        }
        (PatchKind::Remove, Value::Object(m)) => {
            m.remove(last).ok_or_else(|| format!("{}: 没有字段 {last:?}", op.path))?;
        }
        (PatchKind::Remove, Value::Array(a)) => {
            let i: usize = last.parse().map_err(|_| format!("{}: {last:?} 不是数组下标", op.path))?;
            if i >= a.len() {
                return Err(format!("{}: 下标 {i} 越界", op.path));
            }
            a.remove(i);
        }
        (PatchKind::Scale, parent) => {
            let factor = op.value.as_f64().ok_or_else(|| format!("{}: scale 的 value 要是数字", op.path))?;
            let slot = match parent {
                Value::Object(m) => m.get_mut(last),
                Value::Array(a) => last.parse::<usize>().ok().and_then(|i| a.get_mut(i)),
                _ => None,
            }
            .ok_or_else(|| format!("{}: 找不到要缩放的值", op.path))?;
            *slot = scale_value(slot, factor).ok_or_else(|| format!("{}: 要缩放的值不是数字", op.path))?;
        }
        (_, _) => return Err(format!("{}: 上一级不是对象或数组", op.path)),
    }
    Ok(())
}

fn scale_value(v: &Value, factor: f64) -> Option<Value> {
    if let Some(i) = v.as_u64() {
        return Some(Value::from((i as f64 * factor).round().max(0.0) as u64));
    }
    if let Some(i) = v.as_i64() {
        return Some(Value::from((i as f64 * factor).round() as i64));
    }
    v.as_f64().map(|f| Value::from(f * factor))
}

/// 一个 `--set /路径=值`：值按 JSON 解析，解析不了当字符串。
pub fn parse_set(spec: &str) -> Result<(String, Vec<Value>), String> {
    let (path, values) = spec.split_once('=').ok_or_else(|| format!("--set {spec:?} 要写成 /路径=值1,值2,..."))?;
    let mut out = Vec::new();
    // 数组 / 对象值整体当一个 JSON（以 [ 或 { 开头时按 ';' 分隔多个取值）。
    let sep = if values.trim_start().starts_with(['[', '{']) { ';' } else { ',' };
    for raw in values.split(sep) {
        let raw = raw.trim();
        if raw.is_empty() {
            continue;
        }
        out.push(serde_json::from_str(raw).unwrap_or_else(|_| Value::String(raw.to_string())));
    }
    if out.is_empty() {
        return Err(format!("--set {spec:?} 没有取值"));
    }
    Ok((path.to_string(), out))
}

impl Scenario {
    pub fn point_exists(&self, p: &PointRef) -> bool {
        match p {
            PointRef::Name(n) => self.map.points.contains_key(n),
            PointRef::Xz(_) => true,
        }
    }

    /// 语义校验：引用、数值范围。错误信息以字段路径开头。
    pub fn validate(&self) -> Result<(), String> {
        let mut errs: Vec<String> = Vec::new();
        let mut err = |path: String, msg: &str| errs.push(format!("{path}: {msg}"));
        if self.version != VERSION {
            err("version".into(), &format!("只支持 {VERSION}，这里是 {}", self.version));
        }
        let s = &self.sim;
        if !(s.dt > 0.0 && s.dt <= 1.0) {
            err("sim.dt".into(), "要在 (0, 1] 秒内");
        }
        if s.grid_cell < 0.5 {
            err("sim.grid_cell".into(), "至少 0.5 米");
        }
        if s.heat_cell <= 0.0 {
            err("sim.heat_cell".into(), "要 > 0");
        }
        if s.retarget <= 0.0 || s.path_refresh <= 0.0 {
            err("sim.retarget / sim.path_refresh".into(), "要 > 0");
        }
        let b = self.map.bounds;
        if !(b[2] > b[0] && b[3] > b[1]) {
            err("map.bounds".into(), "要写成 [xmin, zmin, xmax, zmax] 且 max > min");
        }
        if !(0.0..=30.0).contains(&s.spawn_snap) { err("sim.spawn_snap".into(), "expected 0..30 m"); }
        let cells = ((b[2] - b[0]) / s.grid_cell.max(0.5)) as f64 * ((b[3] - b[1]) / s.grid_cell.max(0.5)) as f64;
        if cells > 16.0e6 {
            err("sim.grid_cell".into(), &format!("网格 {cells:.0} 格太多（上限 1600 万），加大格边长"));
        }
        let inside = |p: [f32; 2]| p[0] >= b[0] && p[0] <= b[2] && p[1] >= b[1] && p[1] <= b[3];
        for (k, p) in &self.map.points {
            if !inside(*p) {
                err(format!("map.points.{k}"), "在 map.bounds 之外");
            }
        }
        for (list, name) in [(&self.map.obstacles, "obstacles"), (&self.map.heights, "heights")] {
            for (i, o) in list.iter().enumerate() {
                if o.size[0] <= 0.0 || o.size[1] <= 0.0 {
                    err(format!("map.{name}[{i}].size"), "长宽要 > 0");
                }
                if o.height < 0.0 {
                    err(format!("map.{name}[{i}].height"), "不能为负");
                }
                if let Some(hp) = o.hp {
                    if hp <= 0.0 {
                        err(format!("map.{name}[{i}].hp"), "要 > 0（不可破坏就不写）");
                    }
                }
            }
        }
        for (k, r) in &self.map.routes {
            if r.is_empty() {
                err(format!("map.routes.{k}"), "至少一个点");
            }
            for (i, p) in r.iter().enumerate() {
                if !self.point_exists(p) {
                    err(format!("map.routes.{k}[{i}]"), "引用了不存在的点位");
                }
            }
        }
        for (k, t) in &self.unit_types {
            let p = format!("unit_types.{k}");
            if t.hp <= 0.0 {
                err(format!("{p}.hp"), "要 > 0");
            }
            if t.speed < 0.0 {
                err(format!("{p}.speed"), "不能为负");
            }
            if t.radius <= 0.0 {
                err(format!("{p}.radius"), "要 > 0");
            }
            if t.sight <= 0.0 {
                err(format!("{p}.sight"), "要 > 0");
            }
            if t.weapons.is_empty() && t.melee.is_none() && !t.passive {
                err(p.clone(), "既没有 weapons 也没有 melee，打不了任何人（只当靶子就写 passive: true）");
            }
            if t.level_adjust.is_nan() || t.level_adjust <= 0.0 || !t.level_adjust.is_finite() {
                err(format!("{p}.level_adjust"), "要 > 0");
            }
            if t.behavior == Behavior::Melee && t.melee.is_none() {
                err(format!("{p}.behavior"), "melee 行为要有 melee 攻击");
            }
            if t.behavior == Behavior::Ranged && t.weapons.is_empty() {
                err(format!("{p}.behavior"), "ranged 行为要有 weapons");
            }
            if !(0.1..=1.0).contains(&t.keep_range) {
                err(format!("{p}.keep_range"), "要在 [0.1, 1]");
            }
            for (i, w) in t.weapons.iter().enumerate() {
                let wp = format!("{p}.weapons[{i}]");
                if w.damage < 0.0 {
                    err(format!("{wp}.damage"), "不能为负");
                }
                if w.interval <= 0.0 {
                    err(format!("{wp}.interval"), "要 > 0");
                }
                if w.reload < 0.0 {
                    err(format!("{wp}.reload"), "不能为负");
                }
                if w.range <= 0.0 || w.min_range < 0.0 || w.min_range >= w.range {
                    err(format!("{wp}.range"), "要 0 <= min_range < range");
                }
                if w.magazine == 0 || w.pellets == 0 {
                    err(format!("{wp}.magazine / pellets"), "至少 1");
                }
                if let Some(v) = w.speed {
                    if v <= 0.0 {
                        err(format!("{wp}.speed"), "要 > 0（即中就不写）");
                    }
                }
                if !(0.0..90.0).contains(&w.spread_deg) {
                    err(format!("{wp}.spread_deg"), "要在 [0, 90)");
                }
                if w.blast_radius < 0.0 {
                    err(format!("{wp}.blast_radius"), "不能为负");
                }
                if let Some(b) = &w.by_level {
                    let mut e = Vec::new();
                    b.check(&format!("{wp}.by_level"), false, &mut e);
                    for (path, m) in e {
                        err(path, m);
                    }
                }
            }
            if let Some(m) = &t.melee {
                if m.interval <= 0.0 || m.reach <= 0.0 || m.damage < 0.0 {
                    err(format!("{p}.melee"), "interval、reach 要 > 0，damage 不能为负");
                }
                if let Some(b) = &m.by_level {
                    let mut e = Vec::new();
                    b.check(&format!("{p}.melee.by_level"), true, &mut e);
                    for (path, m) in e {
                        err(path, m);
                    }
                }
            }
            if let Some(d) = &t.down {
                if d.bleedout <= 0.0 || d.revive_time <= 0.0 || !(0.0..=1.0).contains(&d.revive_hp) || d.revive_hp == 0.0 {
                    err(format!("{p}.down"), "bleedout、revive_time 要 > 0，revive_hp 在 (0, 1]");
                }
            }
            if t.scaling == Scaling::SupportVehicle && self.level.support_damage_curve.is_empty() {
                err(format!("{p}.scaling"), "support_vehicle 需要 level.support_damage_curve（tools/sim_export.py types 会导出）");
            }
        }
        let mut names = std::collections::BTreeSet::new();
        let mut squad_side: BTreeMap<String, Side> = BTreeMap::new();
        for (i, pl) in self.placements.iter().enumerate() {
            let p = format!("placements[{i}]");
            if !names.insert(pl.name.clone()) {
                err(format!("{p}.name"), &format!("重名 {:?}", pl.name));
            }
            match self.unit_types.get(&pl.unit) {
                None => err(format!("{p}.unit"), &format!("类型 {:?} 不在 unit_types 里", pl.unit)),
                Some(t) if t.scaling == Scaling::Player => {
                    err(format!("{p}.unit"), "player 缩放的类型只能放在 players 里")
                }
                _ => {}
            }
            if pl.count == 0 {
                err(format!("{p}.count"), "至少 1");
            }
            if !self.point_exists(&pl.at) {
                err(format!("{p}.at"), "引用了不存在的点位");
            }
            if pl.level <= 0.0 {
                err(format!("{p}.level"), "要 > 0");
            }
            if let Some(r) = &pl.repeat {
                if r.interval <= 0.0 {
                    err(format!("{p}.repeat.interval"), "要 > 0");
                }
            }
            let sq = pl.squad.clone().unwrap_or_else(|| pl.name.clone());
            if let Some(prev) = squad_side.insert(sq.clone(), pl.side) {
                if prev != pl.side {
                    err(format!("{p}.squad"), &format!("小队 {sq:?} 同时有友军和敌军"));
                }
            }
        }
        let groups: std::collections::BTreeSet<&String> = self.placements.iter().flat_map(|p| &p.groups).collect();
        for (i, pl) in self.placements.iter().enumerate() {
            if let Some(g) = &pl.trigger.group_below {
                if !groups.contains(&g.group) {
                    err(format!("placements[{i}].trigger.group_below.group"), &format!("没有条目属于组 {:?}", g.group));
                }
            }
        }
        for (i, pd) in self.players.iter().enumerate() {
            let p = format!("players[{i}]");
            if !names.insert(pd.name.clone()) {
                err(format!("{p}.name"), &format!("和其他条目重名 {:?}", pd.name));
            }
            match self.unit_types.get(&pd.unit) {
                None => err(format!("{p}.unit"), &format!("类型 {:?} 不在 unit_types 里", pd.unit)),
                Some(t) if t.scaling != Scaling::Player => err(format!("{p}.unit"), "玩家替身的类型要用 scaling = player"),
                _ => {}
            }
            if !self.point_exists(&pd.at) {
                err(format!("{p}.at"), "引用了不存在的点位");
            }
            if squad_side.contains_key(&pd.name) {
                err(format!("{p}.name"), "和某个小队重名");
            }
        }
        let check_goal = |g: &GoalDef, path: String, errs: &mut Vec<String>| {
            let mut e = |m: &str| errs.push(format!("{path}: {m}"));
            match g {
                GoalDef::Escort { squad: sq, radius } => {
                    if !squad_side.contains_key(sq) {
                        e(&format!("小队 {sq:?} 不存在"));
                    }
                    if *radius <= 0.0 {
                        e("radius 要 > 0");
                    }
                }
                GoalDef::Hold { point, radius } => {
                    if !self.point_exists(point) {
                        e("point 引用了不存在的点位");
                    }
                    if *radius <= 0.0 {
                        e("radius 要 > 0");
                    }
                }
                GoalDef::Advance { route, points, radius } => {
                    let mut n = points.len();
                    match route {
                        Some(r) => match self.map.routes.get(r) {
                            Some(v) => n += v.len(),
                            None => e(&format!("路线 {r:?} 不存在")),
                        },
                        None if points.is_empty() => e("要写 route 或 points"),
                        _ => {}
                    }
                    if n > crate::goal::K_ROUTE_MOST {
                        e(&format!("推进点最多 {} 个（和插件一致），现在 {n} 个", crate::goal::K_ROUTE_MOST));
                    }
                    if points.iter().any(|p| !self.point_exists(p)) {
                        e("points 引用了不存在的点位");
                    }
                    if *radius <= 0.0 {
                        e("radius 要 > 0");
                    }
                }
                _ => {}
            }
        };
        for (k, sd) in &self.squads {
            if !squad_side.contains_key(k) {
                errs.push(format!("squads.{k}: 没有摆放条目属于这个小队"));
            }
            check_goal(&sd.goal, format!("squads.{k}.goal"), &mut errs);
        }
        for (i, c) in self.commands.iter().enumerate() {
            let p = format!("commands[{i}]");
            if !squad_side.contains_key(&c.squad) {
                errs.push(format!("{p}.squad: 小队 {:?} 不存在", c.squad));
            }
            if c.set_base.is_none() && c.order.is_none() && !c.cancel_order {
                errs.push(format!("{p}: set_base / order / cancel_order 至少写一个"));
            }
            if c.order.is_some() && c.cancel_order {
                errs.push(format!("{p}: order 和 cancel_order 不能同时写"));
            }
            if let Some(g) = &c.set_base {
                check_goal(g, format!("{p}.set_base"), &mut errs);
            }
            if let Some(o) = &c.order {
                if !self.point_exists(&o.at) {
                    errs.push(format!("{p}.order.at: 引用了不存在的点位"));
                }
            }
        }
        if !(0.0..=7200.0).contains(&s.followup_seconds) {
            errs.push("sim.followup_seconds: expected 0..7200".into());
        }
        if self.victory.time_limit <= 0.0 {
            errs.push("victory.time_limit: 要 > 0".into());
        }
        for (side, list) in [("friend", &self.victory.friend), ("enemy", &self.victory.enemy)] {
            for (i, c) in list.iter().enumerate() {
                if let Cond::Hold { point, radius, seconds } = c {
                    if !self.point_exists(point) || *radius <= 0.0 || *seconds < 0.0 {
                        errs.push(format!("victory.{side}[{i}]: point 要存在、radius > 0、seconds >= 0"));
                    }
                }
            }
        }
        let l = &self.level;
        if !(0.0..=1.0).contains(&l.progress) {
            errs.push("level.progress: 要在 [0, 1]".into());
        }
        if let Some(lv) = l.mission_level {
            if lv <= 0.0 {
                errs.push("level.mission_level: 要 > 0".into());
            }
        }
        if let Some(t) = &l.support_ui_table {
            if t.is_empty() {
                errs.push("level.support_ui_table: 至少一个值".into());
            }
        }
        if l.support_damage_curve.windows(2).any(|w| w[1][0] <= w[0][0]) {
            errs.push("level.support_damage_curve: 界面等级要严格递增".into());
        }
        let k = &self.knobs;
        for (name, v) in [
            ("enemy_hp", k.enemy_hp),
            ("enemy_damage", k.enemy_damage),
            ("npc_damage", k.npc_damage),
            ("npc_reload", k.npc_reload),
            ("vehicle_hp", k.vehicle_hp),
            ("vehicle_damage", k.vehicle_damage),
            ("player_hp", k.player_hp),
            ("player_damage", k.player_damage),
        ] {
            if v <= 0.0 {
                errs.push(format!("knobs.{name}: 要 > 0"));
            }
        }
        if let Some(a) = &k.enemy_hp_by_ally_power {
            if a.ref_power <= 0.0 || a.min > a.max {
                errs.push("knobs.enemy_hp_by_ally_power: ref_power 要 > 0，min <= max".into());
            }
        }
        if let Some(it) = &self.intent {
            for (name, r) in [
                ("win_rate_no_player", it.win_rate_no_player),
                ("win_rate_with_player", it.win_rate_with_player),
                ("duration", it.duration),
                ("player_damage_share", it.player_damage_share),
            ] {
                if let Some(r) = r {
                    if r[0] > r[1] {
                        errs.push(format!("intent.{name}: 下限大于上限"));
                    }
                }
            }
        }
        if errs.is_empty() {
            Ok(())
        } else {
            Err(errs.join("\n"))
        }
    }
}
