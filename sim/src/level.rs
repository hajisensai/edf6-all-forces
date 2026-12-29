//! 原版等级缩放（逆向结论，未经实机逐项验证）：
//! - docs/notes/edf41-classes.md 第 3 节：SetLevel 0x54E740，+0x49C = 有效等级，耐久 = SGO 耐久 × +0x49C / 10 × 0xD7720（难度耐久 × 人数系数）。
//! - docs/feedback/feedback-2026-10-17-eartheater.md 第 3 节：EDF6 各难度 [lvMin, lvMax]，有效等级按关卡进度线性插值，s = 有效等级 / 10。
//! - docs/plans/feature-npc-weapon-tier.md 第 1 节：原版任务友军攻击系数 = 难度行系数 × s；第 2 节：插件援军步兵攻击系数固定 1；
//!   4.1 节：援军载具 / 飞机伤害按「界面等级」表（联机剧情 CONFIG.SGO 元素 6，×25 截断），血量仍按原版缩放。
//!
//! 场景里的全局旋钮（Knobs）是叠在这之上的额外乘数，见 [`Multipliers`]。

use crate::scenario::{Difficulty, Knobs, LevelConfig, Melee, Scaling, Side, UnitType, Weapon};

/// EDF6 本篇各难度的 [lvMin, lvMax]（eartheater 笔记第 3 节，EDF6 列）。
pub fn level_range(d: Difficulty) -> [f32; 2] {
    match d {
        Difficulty::Easy => [5.0, 15.0],
        Difficulty::Normal => [10.0, 24.0],
        Difficulty::Hard => [20.0, 60.0],
        Difficulty::Hardest => [70.0, 150.0],
        Difficulty::Inferno => [160.0, 280.0],
    }
}

/// 联机剧情 ModeList 成员 7[难度] 的元素 6（界面等级 / 25），feature-npc-weapon-tier.md 4.1 节。
pub fn support_ui_table(d: Difficulty) -> &'static [f32] {
    match d {
        Difficulty::Easy | Difficulty::Normal => &[0.1, 1.1],
        Difficulty::Hard => &[0.2, 2.1],
        Difficulty::Hardest => &[1.4, 3.1],
        Difficulty::Inferno => &[2.4, 3.2, 3.999, 3.999],
    }
}

/// 任务等级 lv（未乘脚本 level 倍率）。
pub fn mission_level(cfg: &LevelConfig) -> f32 {
    if let Some(lv) = cfg.mission_level {
        return lv;
    }
    let [lo, hi] = cfg.level_range.unwrap_or_else(|| level_range(cfg.difficulty));
    lo + (hi - lo) * cfg.progress.clamp(0.0, 1.0)
}

/// 关卡进度：直接给了任务等级时按区间反推。
pub fn progress(cfg: &LevelConfig) -> f32 {
    match cfg.mission_level {
        None => cfg.progress.clamp(0.0, 1.0),
        Some(lv) => {
            let [lo, hi] = cfg.level_range.unwrap_or_else(|| level_range(cfg.difficulty));
            if hi > lo {
                ((lv - lo) / (hi - lo)).clamp(0.0, 1.0)
            } else {
                0.0
            }
        }
    }
}

/// 援军界面等级：照抄 0xE2710（进度夹到 [0,1]、floor 定格、最后一格取末元素、×25 截断）。
pub fn support_ui_level(cfg: &LevelConfig) -> u32 {
    let table: &[f32] = match &cfg.support_ui_table {
        Some(t) => t,
        None => support_ui_table(cfg.difficulty),
    };
    let p = progress(cfg);
    let raw = if table.len() == 1 {
        table[0]
    } else {
        let pos = p * (table.len() - 1) as f32;
        let i = pos.floor() as usize;
        if i >= table.len() - 1 {
            table[table.len() - 1]
        } else {
            let t = pos - i as f32;
            table[i] + (table[i + 1] - table[i]) * t
        }
    };
    (raw * 0.25 * 100.0) as u32
}

/// 援军载具 / 飞机的伤害倍率（曲线线性插值、两端保持）。
pub fn support_damage(curve: &[[f32; 2]], ui_level: u32) -> f32 {
    let l = ui_level as f32;
    if curve.is_empty() {
        return 1.0;
    }
    if l <= curve[0][0] {
        return curve[0][1];
    }
    for w in curve.windows(2) {
        if l <= w[1][0] {
            let t = (l - w[0][0]) / (w[1][0] - w[0][0]);
            return w[0][1] + (w[1][1] - w[0][1]) * t;
        }
    }
    curve[curve.len() - 1][1]
}

/// 一个单位生成时的最终乘数。
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Multipliers {
    pub hp: f32,
    /// 没有等级曲线的武器的伤害乘数（等级 × 旋钮）。
    pub damage: f32,
    /// 射击间隔与装填时间的乘数。
    pub cycle: f32,
    /// 等级系数 s（placement.level × lv / 10）。
    pub s: f32,
    /// 伤害里旋钮那一份（有 `by_level.damage` 曲线的武器：曲线值 × 它）。
    pub knob_damage: f32,
    /// 是否用武器的 `by_level` 曲线（只有 `scaling: enemy`）。
    pub curves: bool,
}

/// 一个单位某件武器此刻的数值（等级曲线已代入，伤害已乘旋钮；间隔 / 装填还没乘 cycle）。
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct WeaponAt {
    pub damage: f32,
    pub pellets: u32,
    pub interval: f32,
    pub reload: f32,
}

pub fn weapon_at(w: &Weapon, m: &Multipliers) -> WeaponAt {
    let b = if m.curves { w.by_level.as_ref() } else { None };
    let damage = match b.and_then(|b| b.damage.as_ref()) {
        Some(c) => c.at(m.s) * m.knob_damage,
        None => w.damage * m.damage,
    };
    let pellets = b.and_then(|b| b.pellets.as_ref()).map_or(w.pellets, |c| c.at(m.s).floor().max(1.0) as u32);
    let interval = b.and_then(|b| b.interval.as_ref()).map_or(w.interval, |c| c.at(m.s).max(1e-3));
    let reload = b.and_then(|b| b.reload.as_ref()).map_or(w.reload, |c| c.at(m.s).max(0.0));
    WeaponAt { damage, pellets, interval, reload }
}

/// 近战此刻的 (每下伤害, 间隔秒)。
pub fn melee_at(me: &Melee, m: &Multipliers) -> (f32, f32) {
    let b = if m.curves { me.by_level.as_ref() } else { None };
    let damage = match b.and_then(|b| b.damage.as_ref()) {
        Some(c) => c.at(m.s) * m.knob_damage,
        None => me.damage * m.damage,
    };
    let interval = b.and_then(|b| b.interval.as_ref()).map_or(me.interval, |c| c.at(m.s).max(1e-3));
    (damage, interval)
}

/// 全场共用的等级量（每局开始算一次）。
#[derive(Clone, Copy, Debug)]
pub struct LevelState {
    pub lv: f32,
    pub ui_level: u32,
    pub support_damage: f32,
    /// 按友军战力给敌方血量的额外乘数（没开为 1）。
    pub ally_power_hp: f32,
}

impl LevelState {
    pub fn new(cfg: &LevelConfig) -> Self {
        let ui = support_ui_level(cfg);
        LevelState { lv: mission_level(cfg), ui_level: ui, support_damage: support_damage(&cfg.support_damage_curve, ui), ally_power_hp: 1.0 }
    }
}

/// 原版缩放 × 旋钮。`placement_level` 是脚本 level 倍率。
pub fn multipliers(t: &UnitType, side: Side, placement_level: f32, cfg: &LevelConfig, st: &LevelState, k: &Knobs) -> Multipliers {
    let s = placement_level * t.level_adjust * st.lv / 10.0;
    let (mut hp, dmg_level) = match t.scaling {
        Scaling::Enemy => (
            s * cfg.enemy_durability_factor * cfg.online_factor,
            if cfg.enemy_damage_scales_with_level { s } else { 1.0 },
        ),
        Scaling::MissionAlly => (s * cfg.ally_durability_factor, cfg.ally_attack_factor * s),
        Scaling::SupportInfantry => (s * cfg.ally_durability_factor, 1.0),
        Scaling::SupportVehicle => (s * cfg.ally_durability_factor, st.support_damage),
        Scaling::Player | Scaling::Fixed => (1.0, 1.0),
    };
    let mut cycle = 1.0;
    let knob;
    if t.scaling == Scaling::Player {
        hp *= k.player_hp;
        knob = k.player_damage;
    } else if side == Side::Enemy {
        hp *= k.enemy_hp * st.ally_power_hp;
        knob = k.enemy_damage;
    } else if t.vehicle {
        hp *= k.vehicle_hp;
        knob = k.vehicle_damage;
    } else {
        knob = k.npc_damage;
        cycle *= k.npc_reload;
    }
    Multipliers { hp, damage: dmg_level * knob, cycle, s, knob_damage: knob, curves: t.scaling == Scaling::Enemy }
}

/// 持续 DPS（含装填）：Σ 每发伤害 × 弹丸 × 弹匣 / (弹匣 × 间隔 + 装填) + 近战。
pub fn sustained_dps(t: &UnitType, m: &Multipliers) -> f64 {
    let mut d = 0.0f64;
    for w in &t.weapons {
        let a = weapon_at(w, m);
        let mag = w.magazine as f64;
        let cycle = (mag * a.interval as f64 + a.reload as f64) * m.cycle as f64;
        d += a.damage as f64 * a.pellets as f64 * mag / cycle.max(1e-3);
    }
    if let Some(me) = &t.melee {
        let (dmg, iv) = melee_at(me, m);
        d += dmg as f64 / (iv * m.cycle).max(1e-3) as f64;
    }
    d
}

#[cfg(test)]
mod tests {
    use super::*;

    fn cfg(d: Difficulty, p: f32) -> LevelConfig {
        LevelConfig { difficulty: d, progress: p, ..Default::default() }
    }

    #[test]
    fn mission_level_matches_eartheater_table() {
        // eartheater 笔记：M018（末关）普通 s = 2.40、困难 6.00；M019（序号 45 → 进度 44/88）普通 1.70。
        assert!((mission_level(&cfg(Difficulty::Normal, 1.0)) / 10.0 - 2.4).abs() < 1e-5);
        assert!((mission_level(&cfg(Difficulty::Hard, 1.0)) / 10.0 - 6.0).abs() < 1e-5);
        assert!((mission_level(&cfg(Difficulty::Normal, 44.0 / 88.0)) / 10.0 - 1.70).abs() < 1e-3);
    }

    #[test]
    fn support_ui_level_matches_table() {
        // feature-npc-weapon-tier.md 4.1：简单 / 普通 2→27，困难 5→52，硬核 35→77，炼狱 60→99。
        for (d, first, last) in [
            (Difficulty::Easy, 2, 27),
            (Difficulty::Normal, 2, 27),
            (Difficulty::Hard, 5, 52),
            (Difficulty::Hardest, 35, 77),
            (Difficulty::Inferno, 60, 99),
        ] {
            assert_eq!(support_ui_level(&cfg(d, 0.0)), first, "{d:?} 首关");
            assert_eq!(support_ui_level(&cfg(d, 1.0)), last, "{d:?} 末关");
        }
    }

    #[test]
    fn support_damage_curve_interpolates_and_holds() {
        let c = [[10.0, 1.0], [30.0, 3.0]];
        assert_eq!(support_damage(&c, 0), 1.0);
        assert_eq!(support_damage(&c, 20), 2.0);
        assert_eq!(support_damage(&c, 99), 3.0);
    }

    #[test]
    fn by_level_curves_only_for_enemies() {
        let w: Weapon = serde_json::from_value(serde_json::json!({
            "damage": 9, "interval": 2, "range": 50, "pellets": 2,
            "by_level": { "damage": { "k": [0, 5], "min": 1 }, "pellets": { "k": [1, 2], "max": 16 }, "interval": { "k": [0.75, 0, 0, 1.5] } }
        }))
        .unwrap();
        let m = Multipliers { hp: 1.0, damage: 3.0, cycle: 1.0, s: 3.0, knob_damage: 2.0, curves: true };
        let a = weapon_at(&w, &m);
        assert_eq!(a.damage, 30.0, "曲线 5·s = 15，× 旋钮 2");
        assert_eq!(a.pellets, 7, "floor(1 + 2·3)");
        assert!((a.interval - 1.25).abs() < 1e-6, "0.75 + 1.5/3");
        let m = Multipliers { s: 20.0, ..m };
        assert_eq!(weapon_at(&w, &m).pellets, 16, "封顶");
        let m = Multipliers { curves: false, ..m };
        let a = weapon_at(&w, &m);
        assert!(a.damage == 27.0 && a.pellets == 2 && a.interval == 2.0, "非敌人：曲线不用，伤害 = 基数 × 乘数");
    }
}
