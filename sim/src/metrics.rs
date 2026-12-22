//! 批量汇总：均值 / 分位数 / 95% 置信区间、胜率（Wilson 区间）、阵亡热力、设计意图检查、变体对比的显著性标记、文本表。

use crate::scenario::{Outcome, Stance};
use crate::sim::{Compiled, Power, RunResult};
use serde::Serialize;
use std::collections::BTreeMap;
use std::fmt::Write;

#[derive(Clone, Debug, Serialize)]
pub struct Stat {
    /// 有值的局数（比如「首次接敌」在没接敌的局里没有值）。
    pub n: usize,
    pub mean: f64,
    pub sd: f64,
    pub p10: f64,
    pub p50: f64,
    pub p90: f64,
    /// 均值的 95% 置信区间（正态近似）。
    pub ci95: [f64; 2],
    /// 有值的局占比。
    pub present: f64,
}

pub fn stat(values: &mut [f64], total: usize) -> Stat {
    let n = values.len();
    if n == 0 {
        return Stat { n: 0, mean: f64::NAN, sd: f64::NAN, p10: f64::NAN, p50: f64::NAN, p90: f64::NAN, ci95: [f64::NAN; 2], present: 0.0 };
    }
    values.sort_by(|a, b| a.partial_cmp(b).unwrap_or(std::cmp::Ordering::Equal));
    let mean = values.iter().sum::<f64>() / n as f64;
    let var = if n > 1 { values.iter().map(|v| (v - mean).powi(2)).sum::<f64>() / (n - 1) as f64 } else { 0.0 };
    let sd = var.sqrt();
    let q = |p: f64| {
        let pos = p * (n - 1) as f64;
        let i = pos.floor() as usize;
        let f = pos - i as f64;
        if i + 1 < n {
            values[i] * (1.0 - f) + values[i + 1] * f
        } else {
            values[n - 1]
        }
    };
    let half = 1.96 * sd / (n as f64).sqrt();
    Stat { n, mean, sd, p10: q(0.1), p50: q(0.5), p90: q(0.9), ci95: [mean - half, mean + half], present: n as f64 / total.max(1) as f64 }
}

/// Wilson 95% 区间。
pub fn wilson(k: usize, n: usize) -> [f64; 2] {
    if n == 0 {
        return [0.0, 1.0];
    }
    let z = 1.96f64;
    let p = k as f64 / n as f64;
    let nn = n as f64;
    let den = 1.0 + z * z / nn;
    let c = (p + z * z / (2.0 * nn)) / den;
    let h = z * ((p * (1.0 - p) / nn + z * z / (4.0 * nn * nn)).sqrt()) / den;
    [(c - h).max(0.0), (c + h).min(1.0)]
}

#[derive(Clone, Debug, Serialize)]
pub struct WinRate {
    pub friend: f64,
    pub enemy: f64,
    pub draw: f64,
    pub friend_ci95: [f64; 2],
}

#[derive(Clone, Debug, Serialize)]
pub struct Hotspot {
    /// 热力格中心（米）。
    pub x: f32,
    pub z: f32,
    pub friend_per_run: f64,
    pub enemy_per_run: f64,
}

#[derive(Clone, Debug, Serialize)]
pub struct Check {
    pub metric: String,
    pub target: [f64; 2],
    pub value: f64,
    /// in / low / high
    pub status: String,
    /// 落在区间外多少（区间内为 0）。
    pub off_by: f64,
}

#[derive(Clone, Debug, Serialize)]
pub struct IntentReport {
    pub stance: Stance,
    pub checks: Vec<Check>,
    /// Σ 胜率与伤害占比的偏差（无量纲，便于跨关比较）。
    pub deviation: f64,
}

#[derive(Clone, Debug, Serialize)]
pub struct LevelReport {
    pub mission_level: f32,
    pub support_ui_level: u32,
    pub support_damage: f32,
    pub enemy_hp_ally_power: f32,
}

#[derive(Clone, Debug, Serialize)]
pub struct Summary {
    pub scenario: String,
    pub variant: String,
    /// no_player / with_player
    pub mode: String,
    pub runs: usize,
    pub seed: u64,
    pub win: WinRate,
    pub power: Power,
    pub power_ratio: f64,
    pub level: LevelReport,
    pub metrics: BTreeMap<String, Stat>,
    pub hotspots: Vec<Hotspot>,
    pub intent: Option<IntentReport>,
    pub elapsed_ms: f64,
    pub ms_per_run: f64,
}

pub fn mode_name(with_players: bool) -> &'static str {
    if with_players {
        "with_player"
    } else {
        "no_player"
    }
}

/// 一个目标区间 [下限, 上限]；None = 不考核。
pub type Range = Option<[f32; 2]>;

/// 没写目标区间时按 stance 的默认值：(无玩家胜率, 有玩家胜率, 玩家伤害占比)。
pub fn default_targets(s: Stance) -> (Range, Range, Range) {
    match s {
        Stance::AllyAdvantage => (Some([0.65, 0.9]), Some([0.85, 1.0]), Some([0.0, 0.35])),
        Stance::Even => (Some([0.4, 0.6]), Some([0.7, 0.85]), Some([0.1, 0.5])),
        Stance::AllyDisadvantage => (Some([0.1, 0.35]), Some([0.55, 0.75]), Some([0.25, 0.65])),
        Stance::Solo => (None, Some([0.6, 0.85]), Some([0.8, 1.0])),
    }
}

fn check(metric: &str, target: [f32; 2], value: f64) -> Check {
    let (lo, hi) = (target[0] as f64, target[1] as f64);
    let (status, off) = if value.is_nan() {
        ("n/a", 0.0)
    } else if value < lo {
        ("low", lo - value)
    } else if value > hi {
        ("high", value - hi)
    } else {
        ("in", 0.0)
    };
    Check { metric: metric.into(), target: [lo, hi], value, status: status.into(), off_by: off }
}

pub fn summarize(c: &Compiled, variant: &str, runs: &[RunResult], seed: u64, elapsed_ms: f64) -> Summary {
    let n = runs.len();
    let mut metrics: BTreeMap<String, Stat> = BTreeMap::new();
    let mut put = |name: String, mut vals: Vec<f64>| {
        let s = stat(&mut vals, n);
        metrics.insert(name, s);
    };
    let col = |f: &dyn Fn(&RunResult) -> Option<f64>| runs.iter().filter_map(f).collect::<Vec<f64>>();
    let wins = runs.iter().filter(|r| r.winner == Outcome::Friend).count();
    let losses = runs.iter().filter(|r| r.winner == Outcome::Enemy).count();
    put("win.friend".into(), col(&|r| Some(if r.winner == Outcome::Friend { 1.0 } else { 0.0 })));
    put("over_window".into(), col(&|r| Some(if r.over_window { 1.0 } else { 0.0 })));
    put("unresolved".into(), col(&|r| Some(if r.unresolved { 1.0 } else { 0.0 })));
    put("duration".into(), col(&|r| Some(r.duration as f64)));
    put("first_contact".into(), col(&|r| r.first_contact.map(|v| v as f64)));
    put("firefight".into(), col(&|r| Some(r.firefight as f64)));
    put("firefight_share".into(), col(&|r| Some(r.firefight as f64 / r.duration.max(1e-3) as f64)));
    put("downs".into(), col(&|r| Some(r.downs as f64)));
    put("revives".into(), col(&|r| Some(r.revives as f64)));
    put("friendly_fire".into(), col(&|r| Some(r.friendly_fire as f64)));
    put("obstacles_destroyed".into(), col(&|r| Some(r.obstacles_destroyed as f64)));
    put("survivors.friend".into(), col(&|r| Some(r.survivors[0] as f64)));
    if c.types.iter().any(|t| t.def.weapons.iter().any(|w| w.free_fall)) {
        put("air.bombs".into(), col(&|r| Some(r.bombs as f64)));
    }
    if c.types.iter().any(|t| t.def.medic.is_some()) {
        put("medic.healed".into(), col(&|r| Some(r.healed as f64)));
    }
    if !c.strikes.is_empty() || c.placements.iter().any(|p| p.mounted) || c.types.iter().any(|t| t.def.weapons.iter().any(|w| w.salvo.is_some())) {
        put("battery.enemy".into(), col(&|r| Some(r.batteries[1] as f64)));
        put("battery.friend".into(), col(&|r| Some(r.batteries[0] as f64)));
        put("missile.launched".into(), col(&|r| Some(r.launches as f64)));
        put("missile.children".into(), col(&|r| Some(r.children as f64)));
        put("missile.screen_locks".into(), col(&|r| Some(r.screen_locks as f64)));
        put("support.impacts".into(), col(&|r| Some(r.support_hits as f64)));
    }
    put("survivors.enemy".into(), col(&|r| Some(r.survivors[1] as f64)));
    if c.with_players {
        put(
            "player_damage_share".into(),
            col(&|r| if r.friend_damage > 0.0 { Some(r.player_damage as f64 / r.friend_damage as f64) } else { None }),
        );
    }
    for (si, side) in ["friend", "enemy"].iter().enumerate() {
        put(format!("lost.{side}.total"), col(&|r| Some(r.lost[si].iter().sum::<u32>() as f64)));
        for (ti, t) in c.types.iter().enumerate() {
            if runs.iter().any(|r| r.spawned[si][ti] > 0) {
                put(format!("lost.{side}.{}", t.name), col(&|r| Some(r.lost[si][ti] as f64)));
            }
        }
    }
    for (ti, t) in c.types.iter().enumerate() {
        if runs.iter().any(|r| r.spawned[0][ti] + r.spawned[1][ti] > 0 || r.dmg_dealt[ti] > 0.0) {
            put(format!("dmg_dealt.{}", t.name), col(&|r| Some(r.dmg_dealt[ti] as f64)));
            put(format!("dmg_taken.{}", t.name), col(&|r| Some(r.dmg_taken[ti] as f64)));
        }
    }
    for (si, sq) in c.squads.iter().enumerate() {
        let name = &sq.name;
        let life = |r: &RunResult| {
            let s = &r.squads[si];
            (s.moving + s.engaged + s.idle) as f64
        };
        if runs.iter().all(|r| life(r) <= 0.0) {
            continue;
        }
        put(format!("squad.{name}.moving"), col(&|r| (life(r) > 0.0).then(|| r.squads[si].moving as f64 / life(r))));
        put(format!("squad.{name}.engaged"), col(&|r| (life(r) > 0.0).then(|| r.squads[si].engaged as f64 / life(r))));
        put(format!("squad.{name}.idle"), col(&|r| (life(r) > 0.0).then(|| r.squads[si].idle as f64 / life(r))));
        if !sq.player {
            put(format!("squad.{name}.supports"), col(&|r| Some(r.squads[si].supports as f64)));
            put(format!("squad.{name}.regroups"), col(&|r| Some(r.squads[si].regroups as f64)));
            if runs.iter().any(|r| r.squads[si].arrive.is_some()) {
                put(format!("squad.{name}.arrive"), col(&|r| r.squads[si].arrive.map(|v| v as f64)));
            }
        }
    }
    for (k, name) in c.cond_names.iter().enumerate() {
        put(format!("objective.{name}"), col(&|r| r.objectives[k].map(|v| v as f64)));
    }
    // 热力
    let cells = c.heat_w * c.heat_h;
    let mut heat = vec![[0u32; 2]; cells];
    for r in runs {
        for &(cell, side) in &r.deaths {
            heat[cell as usize][side as usize] += 1;
        }
    }
    let mut order: Vec<usize> = (0..cells).filter(|&i| heat[i][0] + heat[i][1] > 0).collect();
    order.sort_by(|&a, &b| (heat[b][0] + heat[b][1]).cmp(&(heat[a][0] + heat[a][1])).then(a.cmp(&b)));
    let hc = c.cfg.heat_cell;
    let hotspots = order
        .iter()
        .take(8)
        .map(|&i| Hotspot {
            x: c.bounds[0] + ((i % c.heat_w) as f32 + 0.5) * hc,
            z: c.bounds[1] + ((i / c.heat_w) as f32 + 0.5) * hc,
            friend_per_run: heat[i][0] as f64 / n.max(1) as f64,
            enemy_per_run: heat[i][1] as f64 / n.max(1) as f64,
        })
        .collect();
    let win = WinRate {
        friend: wins as f64 / n.max(1) as f64,
        enemy: losses as f64 / n.max(1) as f64,
        draw: (n - wins - losses) as f64 / n.max(1) as f64,
        friend_ci95: wilson(wins, n),
    };
    let intent = c.intent.as_ref().map(|it| {
        let (d_no, d_with, d_share) = default_targets(it.stance);
        let mut checks = Vec::new();
        if c.with_players {
            if let Some(t) = it.win_rate_with_player.or(d_with) {
                checks.push(check("win_rate_with_player", t, win.friend));
            }
            if let Some(t) = it.player_damage_share.or(d_share) {
                let v = metrics.get("player_damage_share").map_or(f64::NAN, |s| s.mean);
                checks.push(check("player_damage_share", t, v));
            }
        } else if let Some(t) = it.win_rate_no_player.or(d_no) {
            checks.push(check("win_rate_no_player", t, win.friend));
        }
        if let Some(t) = it.duration {
            checks.push(check("duration", t, metrics["duration"].mean));
        }
        let deviation = checks.iter().filter(|c| c.metric != "duration").map(|c| c.off_by).sum();
        IntentReport { stance: it.stance, checks, deviation }
    });
    Summary {
        scenario: c.name.clone(),
        variant: variant.into(),
        mode: mode_name(c.with_players).into(),
        runs: n,
        seed,
        win,
        power: c.power,
        power_ratio: c.power.ratio(),
        level: LevelReport {
            mission_level: c.level.lv,
            support_ui_level: c.level.ui_level,
            support_damage: c.level.support_damage,
            enemy_hp_ally_power: c.level.ally_power_hp,
        },
        metrics,
        hotspots,
        intent,
        elapsed_ms,
        ms_per_run: elapsed_ms / n.max(1) as f64,
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// 对比

#[derive(Clone, Debug, Serialize)]
pub struct Delta {
    pub metric: String,
    pub base: f64,
    pub variant: f64,
    pub change: f64,
    /// variant / base（base 为 0 时无）。
    pub ratio: Option<f64>,
    /// 检验统计量（胜率用两比例 z，其他用 Welch t）。
    pub z: f64,
    pub significant: bool,
}

/// 显著：|z| ≥ 3（约 p < 0.003），且相对变化 ≥ 10%（基准接近 0 时看绝对变化）。
pub fn delta(metric: &str, a: &Stat, b: &Stat) -> Delta {
    let z = if metric == "win.friend" {
        let (n1, n2) = (a.n as f64, b.n as f64);
        let p = (a.mean * n1 + b.mean * n2) / (n1 + n2).max(1.0);
        let se = (p * (1.0 - p) * (1.0 / n1.max(1.0) + 1.0 / n2.max(1.0))).sqrt();
        if se > 0.0 {
            (b.mean - a.mean) / se
        } else if (b.mean - a.mean).abs() > 0.0 {
            f64::INFINITY
        } else {
            0.0
        }
    } else {
        let se = (a.sd.powi(2) / a.n.max(1) as f64 + b.sd.powi(2) / b.n.max(1) as f64).sqrt();
        if se > 0.0 {
            (b.mean - a.mean) / se
        } else if (b.mean - a.mean).abs() > 1e-9 {
            f64::INFINITY
        } else {
            0.0
        }
    };
    let change = b.mean - a.mean;
    let ratio = if a.mean.abs() > 1e-9 { Some(b.mean / a.mean) } else { None };
    let rel = ratio.map_or(change.abs() > 1e-6, |r| (r - 1.0).abs() >= 0.10);
    let both = a.n >= 2 && b.n >= 2;
    Delta { metric: metric.into(), base: a.mean, variant: b.mean, change, ratio, z, significant: both && z.abs() >= 3.0 && rel }
}

pub fn compare(base: &Summary, var: &Summary) -> Vec<Delta> {
    let mut out = Vec::new();
    for (k, a) in &base.metrics {
        if let Some(b) = var.metrics.get(k) {
            if a.n == 0 && b.n == 0 {
                continue;
            }
            out.push(delta(k, a, b));
        }
    }
    out
}

// ---------------------------------------------------------------------------------------------------------------------
// 文本

const KEY_METRICS: &[(&str, &str)] = &[
    ("win.friend", "友军胜率"),
    ("duration", "对局时长 s"),
    ("first_contact", "首次接敌 s"),
    ("firefight", "交火总时长 s"),
    ("lost.friend.total", "友军阵亡"),
    ("lost.enemy.total", "敌军阵亡"),
    ("survivors.friend", "友军存活"),
    ("downs", "友军倒地"),
    ("revives", "被救起"),
    ("friendly_fire", "误伤量"),
    ("player_damage_share", "玩家伤害占比"),
];

fn fmt_num(v: f64) -> String {
    if v.is_nan() {
        "-".into()
    } else if v.abs() >= 1000.0 {
        format!("{v:.0}")
    } else if v.abs() >= 10.0 {
        format!("{v:.1}")
    } else {
        format!("{v:.3}")
    }
}

fn label(metric: &str) -> String {
    KEY_METRICS.iter().find(|(k, _)| *k == metric).map_or(metric.to_string(), |(_, l)| format!("{l} ({metric})"))
}

pub fn intent_line(r: &IntentReport) -> String {
    let mut s = format!("设计意图 {:?}：", r.stance);
    for c in &r.checks {
        let mark = match c.status.as_str() {
            "in" => "在区间内".to_string(),
            "low" => format!("偏低 {}", fmt_num(c.off_by)),
            "high" => format!("偏高 {}", fmt_num(c.off_by)),
            _ => "无数据".to_string(),
        };
        let _ = write!(s, " {} = {} 目标 [{}, {}] {}；", c.metric, fmt_num(c.value), fmt_num(c.target[0]), fmt_num(c.target[1]), mark);
    }
    let _ = write!(s, " 偏差合计 {}", fmt_num(r.deviation));
    s
}

pub fn text_summary(s: &Summary) -> String {
    let mut o = String::new();
    let _ = writeln!(o, "== {} [{}] {}：{} 局，种子 {}，{:.1} ms（{:.3} ms/局）", s.scenario, s.variant, s.mode, s.runs, s.seed, s.elapsed_ms, s.ms_per_run);
    let _ = writeln!(
        o,
        "友军胜率 {:.1}%（95% 区间 {:.1}–{:.1}%），敌胜 {:.1}%，平 {:.1}%",
        s.win.friend * 100.0,
        s.win.friend_ci95[0] * 100.0,
        s.win.friend_ci95[1] * 100.0,
        s.win.enemy * 100.0,
        s.win.draw * 100.0
    );
    let _ = writeln!(
        o,
        "战力（Σ 血量×DPS）：友军 NPC {:.3e}（{} 个），敌 {:.3e}（{} 个），玩家 {:.3e}；友/敌 = {:.2}；任务等级 {:.1}，援军界面等级 {}（伤害 ×{:.2}），敌血按友军战力 ×{:.2}",
        s.power.friend_npc,
        s.power.friend_npc_count,
        s.power.enemy,
        s.power.enemy_count,
        s.power.player,
        s.power_ratio,
        s.level.mission_level,
        s.level.support_ui_level,
        s.level.support_damage,
        s.level.enemy_hp_ally_power
    );
    let share = s.power.placeholder_share();
    if share > 0.0 {
        let warn = if share > crate::sim::PLACEHOLDER_WARN { "  警告：占位过多，胜率 / 伤害只能看相对变化，不能当绝对值" } else { "" };
        let _ = writeln!(o, "占位单位（攻击没从游戏数据解出）：{} / {} = {:.1}%{warn}", s.power.placeholder_units, s.power.placed_units, share * 100.0);
    }
    if let Some(r) = &s.intent {
        let _ = writeln!(o, "{}", intent_line(r));
    }
    let _ = writeln!(o, "{} {} {:>10} {:>10} {:>10} {}", pad("指标", 44), rpad("均值", 10), "p10", "p50", "p90", rpad("有值%", 6));
    let mut keys: Vec<&String> = s.metrics.keys().collect();
    keys.sort_by_key(|k| (KEY_METRICS.iter().position(|(m, _)| m == k).unwrap_or(usize::MAX), (*k).clone()));
    for k in keys {
        let st = &s.metrics[k];
        let _ = writeln!(
            o,
            "{} {:>10} {:>10} {:>10} {:>10} {:>6.0}",
            pad(&label(k), 44),
            fmt_num(st.mean),
            fmt_num(st.p10),
            fmt_num(st.p50),
            fmt_num(st.p90),
            st.present * 100.0
        );
    }
    if !s.hotspots.is_empty() {
        let _ = writeln!(o, "阵亡热点（每局平均阵亡数，格心坐标）：");
        for h in &s.hotspots {
            let _ = writeln!(o, "  ({:>7.0}, {:>7.0})  友军 {:>6.2}  敌军 {:>6.2}", h.x, h.z, h.friend_per_run, h.enemy_per_run);
        }
    }
    o
}

/// 终端显示宽度（中日韩全角字符算 2 格）。
pub fn display_width(s: &str) -> usize {
    s.chars()
        .map(|c| {
            let u = c as u32;
            if (0x1100..=0x115F).contains(&u) || (0x2E80..=0xA4CF).contains(&u) || (0xAC00..=0xD7A3).contains(&u) || (0xF900..=0xFAFF).contains(&u) || (0xFE30..=0xFE4F).contains(&u) || (0xFF00..=0xFF60).contains(&u) || (0xFFE0..=0xFFE6).contains(&u) {
                2
            } else {
                1
            }
        })
        .sum()
}

/// 按显示宽度左对齐。
pub fn pad(s: &str, w: usize) -> String {
    let n = display_width(s);
    if n >= w {
        s.to_string()
    } else {
        format!("{s}{}", " ".repeat(w - n))
    }
}

/// 按显示宽度右对齐。
pub fn rpad(s: &str, w: usize) -> String {
    let n = display_width(s);
    if n >= w {
        s.to_string()
    } else {
        format!("{}{s}", " ".repeat(w - n))
    }
}

pub fn text_compare(base: &Summary, vars: &[Summary]) -> String {
    let mut o = String::new();
    let _ = writeln!(o, "== 对比（{}，基准 {}，每组 {} 局，同一批种子）", base.mode, base.variant, base.runs);
    let mut head = format!("{} {}", pad("指标", 44), rpad(&base.variant, 10));
    for v in vars {
        let _ = write!(head, " {}", rpad(&v.variant, 22));
    }
    let _ = writeln!(o, "{head}");
    let deltas: Vec<Vec<Delta>> = vars.iter().map(|v| compare(base, v)).collect();
    let mut rows: Vec<String> = KEY_METRICS.iter().map(|(k, _)| k.to_string()).filter(|k| base.metrics.contains_key(k)).collect();
    for ds in &deltas {
        for d in ds {
            if d.significant && !rows.contains(&d.metric) {
                rows.push(d.metric.clone());
            }
        }
    }
    for m in rows {
        let Some(b) = base.metrics.get(&m) else { continue };
        let mut line = format!("{} {:>10}", pad(&label(m.as_str()), 44), fmt_num(b.mean));
        for ds in &deltas {
            match ds.iter().find(|d| d.metric == m) {
                Some(d) => {
                    let mut cell = fmt_num(d.variant);
                    if d.significant {
                        let tag = match d.ratio {
                            Some(r) if r >= 2.0 => format!(" !!×{r:.1}"),
                            Some(r) if r <= 0.5 && r > 0.0 => format!(" !!×{r:.2}"),
                            Some(r) => format!(" !{:+.0}%", (r - 1.0) * 100.0),
                            None => " !".to_string(),
                        };
                        cell.push_str(&tag);
                    }
                    let _ = write!(line, " {cell:>22}");
                }
                None => {
                    let _ = write!(line, " {:>22}", "-");
                }
            }
        }
        let _ = writeln!(o, "{line}");
    }
    for v in vars {
        if let Some(r) = &v.intent {
            let _ = writeln!(o, "[{}] {}", v.variant, intent_line(r));
        }
    }
    let _ = writeln!(o, "（! = 显著：|z| ≥ 3 且相对变化 ≥ 10%；!! = 翻倍或减半）");
    o
}
