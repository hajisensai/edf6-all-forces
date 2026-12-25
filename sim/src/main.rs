//! 命令行：
//!
//! ```text
//! edf6sim check   场景.json...                         校验并打印战力 / 等级
//! edf6sim run     场景.json [--variant 名字]            跑一个场景（默认基准）
//! edf6sim compare 基准.json [变体.json...]              基准 vs 各变体（文件里的 variants 一并展开）
//! edf6sim sweep   场景.json|目录... --sweep /路径=v1,v2  对一批场景扫一个参数
//! edf6sim suite   目录|场景.json...                     按关卡出总表
//! 共用：--runs N（默认 200）--seed S（默认 1）--jobs J（默认一半逻辑核）--players auto|on|off
//!       --set /路径=值（可多次，跑之前改场景）--json 输出.json
//! ```

use edf6sim::batch::{self, Opts, Players};
use edf6sim::metrics::{self, pad, rpad, Summary};
use edf6sim::scenario;
use edf6sim::sim;
use serde_json::{json, Value};
use std::fmt::Write as _;
use std::path::{Path, PathBuf};
use std::process::ExitCode;

struct Args {
    cmd: String,
    targets: Vec<String>,
    opts: Opts,
    sets: Vec<(String, Value)>,
    sweep: Option<(String, Vec<Value>)>,
    variant: Option<String>,
    json: Option<PathBuf>,
}

const USAGE: &str = "用法：edf6sim <check|run|compare|sweep|suite> 场景.json|目录... [--runs N] [--seed S] [--jobs J] \
[--players auto|on|off] [--set /路径=值]... [--sweep /路径=v1,v2,...] [--variant 名字] [--json 输出.json]\n\
说明见 docs/plans/feature-2026-12-14-balance-sim.md";

fn parse_args() -> Result<Args, String> {
    let mut it = std::env::args().skip(1);
    let cmd = it.next().ok_or(USAGE)?;
    if cmd == "-h" || cmd == "--help" {
        return Err(USAGE.into());
    }
    let mut a = Args {
        cmd,
        targets: Vec::new(),
        opts: Opts { runs: 200, seed: 1, jobs: batch::default_jobs(), players: Players::Auto },
        sets: Vec::new(),
        sweep: None,
        variant: None,
        json: None,
    };
    while let Some(x) = it.next() {
        let mut val = |name: &str| it.next().ok_or_else(|| format!("{name} 后面缺值"));
        match x.as_str() {
            "--runs" => a.opts.runs = val("--runs")?.parse().map_err(|e| format!("--runs: {e}"))?,
            "--seed" => a.opts.seed = val("--seed")?.parse().map_err(|e| format!("--seed: {e}"))?,
            "--jobs" => a.opts.jobs = val("--jobs")?.parse::<usize>().map_err(|e| format!("--jobs: {e}"))?.max(1),
            "--players" => {
                a.opts.players = match val("--players")?.as_str() {
                    "auto" => Players::Auto,
                    "on" => Players::On,
                    "off" => Players::Off,
                    o => return Err(format!("--players {o}: 只能是 auto / on / off")),
                }
            }
            "--set" => {
                let (p, mut vs) = scenario::parse_set(&val("--set")?)?;
                if vs.len() != 1 {
                    return Err("--set 只给一个值（扫多个值用 --sweep）".into());
                }
                a.sets.push((p, vs.remove(0)));
            }
            "--sweep" => a.sweep = Some(scenario::parse_set(&val("--sweep")?)?),
            "--variant" => a.variant = Some(val("--variant")?),
            "--json" => a.json = Some(PathBuf::from(val("--json")?)),
            o if o.starts_with("--") => return Err(format!("不认识的参数 {o}\n{USAGE}")),
            _ => a.targets.push(x),
        }
    }
    if a.targets.is_empty() {
        return Err(USAGE.into());
    }
    if a.opts.runs == 0 {
        return Err("--runs 至少 1".into());
    }
    Ok(a)
}

/// 目录展开成其中的 *.json（按文件名排序，不递归）。
fn scenario_files(targets: &[String]) -> Result<Vec<PathBuf>, String> {
    let mut out = Vec::new();
    for t in targets {
        let p = PathBuf::from(t);
        if p.is_dir() {
            let mut v: Vec<PathBuf> = std::fs::read_dir(&p)
                .map_err(|e| format!("{t}: {e}"))?
                .filter_map(|e| e.ok().map(|e| e.path()))
                .filter(|p| p.extension().is_some_and(|x| x.eq_ignore_ascii_case("json")))
                .collect();
            v.sort();
            out.extend(v);
        } else {
            out.push(p);
        }
    }
    if out.is_empty() {
        return Err("没有找到场景文件".into());
    }
    Ok(out)
}

fn load(p: &Path, sets: &[(String, Value)]) -> Result<Vec<(String, Value)>, String> {
    let mut v = batch::load_value(p)?;
    for (path, val) in sets {
        batch::set_path(&mut v, path, val.clone()).map_err(|e| format!("{}: --set {e}", p.display()))?;
    }
    scenario::expand_variants(&v).map_err(|e| format!("{}: {e}", p.display()))
}

fn ctx(p: &Path, e: String) -> String {
    format!("{}:\n{e}", p.display())
}

fn write_json(path: &Option<PathBuf>, v: &Value) -> Result<(), String> {
    if let Some(p) = path {
        let text = serde_json::to_string_pretty(v).map_err(|e| e.to_string())?;
        std::fs::write(p, text).map_err(|e| format!("{}: {e}", p.display()))?;
        eprintln!("JSON 写到 {}", p.display());
    }
    Ok(())
}

fn by_mode(list: &[Summary], mode: &str) -> Option<Summary> {
    list.iter().find(|s| s.mode == mode).cloned()
}

fn pct(v: Option<f64>) -> String {
    v.map_or("-".into(), |x| format!("{:.0}%", x * 100.0))
}

fn main() -> ExitCode {
    let a = match parse_args() {
        Ok(a) => a,
        Err(e) => {
            eprintln!("{e}");
            return ExitCode::from(2);
        }
    };
    match real_main(&a) {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("错误：{e}");
            ExitCode::from(1)
        }
    }
}

fn real_main(a: &Args) -> Result<(), String> {
    let files = scenario_files(&a.targets)?;
    let o = a.opts;
    eprintln!("{} 局 × 场景，种子 {}，{} 线程", o.runs, o.seed, o.jobs);
    match a.cmd.as_str() {
        "check" => {
            for f in &files {
                for (name, v) in load(f, &a.sets)? {
                    let s = scenario::parse_value(v).map_err(|e| ctx(f, e))?;
                    let c = sim::compile(&s, true).map_err(|e| ctx(f, e))?;
                    let p = c.power;
                    println!(
                        "{} [{}] 通过：{} 类型，{} 条摆放，{} 个小队；任务等级 {:.1}，援军界面等级 {}；战力 友军 NPC {:.3e}（{} 个）/ 敌 {:.3e}（{} 个）= {:.2}，玩家 {:.3e}",
                        f.display(), name, c.types.len(), c.placements.len(), c.squads.len(), c.level.lv, c.level.ui_level,
                        p.friend_npc, p.friend_npc_count, p.enemy, p.enemy_count, p.ratio(), p.player
                    );
                }
            }
            Ok(())
        }
        "run" => {
            let mut all = Vec::new();
            for f in &files {
                let variants = load(f, &a.sets)?;
                let want = a.variant.clone().unwrap_or_else(|| "base".into());
                let (name, v) = variants.iter().find(|(n, _)| *n == want).ok_or_else(|| format!("{}: 没有变体 {want:?}", f.display()))?;
                for s in batch::run_scenario(v, name, &o).map_err(|e| ctx(f, e))? {
                    print!("{}", metrics::text_summary(&s));
                    all.push(s);
                }
            }
            write_json(&a.json, &json!({ "summaries": all }))
        }
        "compare" => {
            let mut entries: Vec<(String, Value)> = Vec::new();
            for f in &files {
                let stem = f.file_stem().map_or("?".into(), |s| s.to_string_lossy().to_string());
                for (name, v) in load(f, &a.sets)? {
                    let label = if files.len() > 1 { format!("{stem}:{name}") } else { name };
                    entries.push((label, v));
                }
            }
            if entries.len() < 2 {
                return Err("compare 至少要两个场景（或一个带 variants 的场景）".into());
            }
            let mut results: Vec<Vec<Summary>> = Vec::new();
            for (name, v) in &entries {
                results.push(batch::run_scenario(v, name, &o)?);
            }
            let mut out = Vec::new();
            for mode in ["no_player", "with_player"] {
                let Some(base) = by_mode(&results[0], mode) else { continue };
                let vars: Vec<Summary> = results[1..].iter().filter_map(|r| by_mode(r, mode)).collect();
                print!("{}", metrics::text_compare(&base, &vars));
                let deltas: Vec<Value> = vars
                    .iter()
                    .map(|v| json!({ "variant": v.variant, "deltas": metrics::compare(&base, v) }))
                    .collect();
                out.push(json!({ "mode": mode, "base": base, "variants": vars, "comparison": deltas }));
            }
            write_json(&a.json, &json!({ "compare": out }))
        }
        "suite" => {
            let mut rows = Vec::new();
            let mut text = String::new();
            let _ = writeln!(
                text,
                "{} {} {} {} {} {} {} {} {} {}  偏离",
                pad("关卡", 30),
                pad("意图", 16),
                rpad("友军NPC", 7),
                rpad("敌军", 6),
                rpad("战力比", 7),
                rpad("无玩家胜", 9),
                rpad("有玩家胜", 9),
                rpad("玩家伤害", 9),
                rpad("时长s", 7),
                rpad("占位%", 6)
            );
            for f in &files {
                let variants = load(f, &a.sets)?;
                let (_, v) = &variants[0];
                let sums = batch::run_scenario(v, "base", &o).map_err(|e| ctx(f, e))?;
                let no = by_mode(&sums, "no_player");
                let with = by_mode(&sums, "with_player");
                let first = &sums[0];
                let share = with.as_ref().and_then(|s| s.metrics.get("player_damage_share")).map(|m| m.mean);
                let stance = first.intent.as_ref().map_or("-".to_string(), |r| format!("{:?}", r.stance));
                let mut dev = String::new();
                let mut total = 0.0;
                for s in sums.iter() {
                    if let Some(r) = &s.intent {
                        total += r.deviation;
                        for c in &r.checks {
                            if c.status == "low" || c.status == "high" {
                                let _ = write!(dev, "{} {}{:.2} ", c.metric, if c.status == "low" { "-" } else { "+" }, c.off_by);
                            }
                        }
                    }
                }
                if dev.is_empty() && first.intent.is_some() {
                    dev = "在意图内".into();
                }
                let dur = with.as_ref().or(no.as_ref()).map_or(0.0, |s| s.metrics["duration"].mean);
                let _ = writeln!(
                    text,
                    "{} {} {:>7} {:>6} {:>7.2} {:>9} {:>9} {:>9} {:>7.0} {:>6}  {}",
                    pad(&first.scenario, 30),
                    pad(&stance, 16),
                    first.power.friend_npc_count,
                    first.power.enemy_count,
                    first.power_ratio,
                    pct(no.as_ref().map(|s| s.win.friend)),
                    pct(with.as_ref().map(|s| s.win.friend)),
                    pct(share),
                    dur,
                    format!("{:.0}{}", first.power.placeholder_share() * 100.0, if first.power.placeholder_share() > sim::PLACEHOLDER_WARN { "!" } else { "" }),
                    dev
                );
                rows.push(json!({ "file": f.display().to_string(), "summaries": sums, "deviation": total }));
            }
            print!("{text}");
            write_json(&a.json, &json!({ "suite": rows }))
        }
        "sweep" => {
            let (path, values) = a.sweep.clone().ok_or("sweep 要给 --sweep /路径=v1,v2,...")?;
            let mut text = String::new();
            let _ = writeln!(text, "== 扫参 {path}（{} 个取值 × {} 个场景）", values.len(), files.len());
            let _ = writeln!(
                text,
                "{} {} {} {} {} {}  偏离",
                rpad("取值", 12),
                pad("关卡", 30),
                rpad("无玩家胜", 9),
                rpad("有玩家胜", 9),
                rpad("玩家伤害", 9),
                rpad("时长s", 7)
            );
            let mut rows = Vec::new();
            let mut totals = Vec::new();
            for val in &values {
                let mut sum_dev = 0.0;
                for f in &files {
                    let mut sets = a.sets.clone();
                    sets.push((path.clone(), val.clone()));
                    let variants = load(f, &sets)?;
                    let (_, v) = &variants[0];
                    let sums = batch::run_scenario(v, &format!("{path}={val}"), &o).map_err(|e| ctx(f, e))?;
                    let no = by_mode(&sums, "no_player");
                    let with = by_mode(&sums, "with_player");
                    let share = with.as_ref().and_then(|s| s.metrics.get("player_damage_share")).map(|m| m.mean);
                    let dev: f64 = sums.iter().filter_map(|s| s.intent.as_ref()).map(|r| r.deviation).sum();
                    let has_intent = sums.iter().any(|s| s.intent.is_some());
                    sum_dev += dev;
                    let _ = writeln!(
                        text,
                        "{:>12} {} {:>9} {:>9} {:>9} {:>7.0}  {}",
                        val.to_string(),
                        pad(&sums[0].scenario, 30),
                        pct(no.as_ref().map(|s| s.win.friend)),
                        pct(with.as_ref().map(|s| s.win.friend)),
                        pct(share),
                        with.as_ref().or(no.as_ref()).map_or(0.0, |s| s.metrics["duration"].mean),
                        if has_intent { format!("{dev:.3}") } else { "-".into() }
                    );
                    rows.push(json!({ "value": val, "file": f.display().to_string(), "summaries": sums, "deviation": dev }));
                }
                totals.push((val.clone(), sum_dev));
            }
            let _ = writeln!(text, "各取值的偏差合计（越小越贴近设计意图）：");
            for (v, d) in &totals {
                let _ = writeln!(text, "  {:>12}  {:.3}", v.to_string(), d);
            }
            print!("{text}");
            write_json(&a.json, &json!({ "sweep": path, "rows": rows, "totals": totals.iter().map(|(v, d)| json!({"value": v, "deviation": d})).collect::<Vec<_>>() }))
        }
        other => Err(format!("不认识的子命令 {other}\n{USAGE}")),
    }
}
