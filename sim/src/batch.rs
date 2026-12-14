//! 批量运行：rayon 线程池并行跑多局；第 i 局的种子只取决于（总种子, i），结果按局序号收集，与线程数无关。

use crate::metrics::{self, Summary};
use crate::rng::run_seed;
use crate::scenario::{self, Scenario};
use crate::sim::{self, Compiled, RunResult};
use rayon::prelude::*;
use serde_json::Value;
use std::path::Path;
use std::time::Instant;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Players {
    /// 场景定义了玩家替身就两种都跑（无玩家 / 有玩家），否则只跑无玩家。
    Auto,
    On,
    Off,
}

#[derive(Clone, Copy, Debug)]
pub struct Opts {
    pub runs: u32,
    pub seed: u64,
    pub jobs: usize,
    pub players: Players,
}

/// 默认线程数：不超过一半逻辑核（测试别占满整机）。
pub fn default_jobs() -> usize {
    std::thread::available_parallelism().map_or(1, |n| (n.get() / 2).max(1))
}

pub fn run_batch(c: &Compiled, runs: u32, seed: u64, jobs: usize) -> Vec<RunResult> {
    let pool = rayon::ThreadPoolBuilder::new().num_threads(jobs.max(1)).build().expect("线程池");
    pool.install(|| (0..runs).into_par_iter().map(|r| sim::run_one(c, run_seed(seed, r as u64))).collect())
}

pub fn load_value(path: &Path) -> Result<Value, String> {
    let text = std::fs::read_to_string(path).map_err(|e| format!("{}: 读不了: {e}", path.display()))?;
    serde_json::from_str(&text).map_err(|e| format!("{}: JSON 语法错误: {e}", path.display()))
}

/// `--set /路径=值`：中间缺的对象自动补上。
pub fn set_path(root: &mut Value, path: &str, v: Value) -> Result<(), String> {
    if !path.starts_with('/') {
        return Err(format!("路径 {path:?} 要以 / 开头"));
    }
    let tokens: Vec<String> = path[1..].split('/').map(|t| t.replace("~1", "/").replace("~0", "~")).collect();
    let mut cur = root;
    for (i, t) in tokens.iter().enumerate() {
        let last = i + 1 == tokens.len();
        cur = match cur {
            Value::Object(m) => {
                if last {
                    m.insert(t.clone(), v);
                    return Ok(());
                }
                m.entry(t.clone()).or_insert_with(|| Value::Object(Default::default()))
            }
            Value::Array(a) => {
                let k: usize = t.parse().map_err(|_| format!("{path}: {t:?} 不是数组下标"))?;
                let n = a.len();
                let slot = a.get_mut(k).ok_or_else(|| format!("{path}: 下标 {k} 越界（长度 {n}）"))?;
                if last {
                    *slot = v;
                    return Ok(());
                }
                slot
            }
            _ => return Err(format!("{path}: {t:?} 的上一级不是对象或数组")),
        };
    }
    Ok(())
}

pub fn modes(s: &Scenario, p: Players) -> Vec<bool> {
    match p {
        Players::Off => vec![false],
        Players::On => vec![true],
        Players::Auto if s.players.is_empty() => vec![false],
        // 没有友军 NPC 的关（玩家单干）只跑有玩家：无玩家开局即全灭，没有意义
        Players::Auto if !s.placements.iter().any(|p| p.side == scenario::Side::Friend) => vec![true],
        Players::Auto => vec![false, true],
    }
}

/// 跑一个场景（已展开的某个变体）的各模式，返回每个模式一份汇总。
pub fn run_scenario(v: &Value, variant: &str, o: &Opts) -> Result<Vec<Summary>, String> {
    let s = scenario::parse_value(v.clone())?;
    let mut out = Vec::new();
    for with in modes(&s, o.players) {
        let c = sim::compile(&s, with)?;
        let t0 = Instant::now();
        let results = run_batch(&c, o.runs, o.seed, o.jobs);
        let ms = t0.elapsed().as_secs_f64() * 1000.0;
        out.push(metrics::summarize(&c, variant, &results, o.seed, ms));
    }
    Ok(out)
}
