//! Calibrate a single campaign encounter. No target or skill is written to the game.
use edf6sim::{
    level,
    rng::run_seed,
    scenario::{self, Outcome},
    sim,
};
use serde_json::json;
use std::{env, io};

fn main() {
    let args: Vec<_> = env::args().collect();
    let lo: f64 = args[1].parse().unwrap();
    let hi: f64 = args[2].parse().unwrap();
    let base: f64 = args[3].parse().unwrap();
    let mut data: serde_json::Value = serde_json::from_reader(io::stdin()).unwrap();
    let exponents: Vec<i32> =
        serde_json::from_value(data.as_object_mut().unwrap().remove("adjust").unwrap()).unwrap();
    let s = scenario::parse_value(data).unwrap();
    let mut c = sim::compile(&s, true).unwrap();
    assert_eq!(exponents.len(), c.placements.len());
    let target = (lo + hi) * 0.5;
    let gap = |p: f64| (lo - p).max(p - hi).max(0.);
    let mut best = (gap(base), 1.0, base);
    let mut trials = Vec::new();
    let (mut left, mut right) = if base < lo { (0.25, 1.0) } else { (1.0, 3.0) };
    for _ in 0..6 {
        if best.0 == 0.0 {
            break;
        }
        let f = ((left * right as f64).sqrt() * 100.).round() / 100.;
        if f <= left || f >= right {
            break;
        }
        for ((pl, src), e) in c.placements.iter_mut().zip(&s.placements).zip(&exponents) {
            let scale = match e {
                1 => f,
                -1 => (100. / f).round() / 100.,
                _ => 1.0,
            };
            pl.mult = level::multipliers(
                &c.types[pl.ty].def,
                pl.side,
                src.level * scale as f32,
                &s.level,
                &c.level,
                &s.knobs,
            );
        }
        let (mut wins, mut n, mut pending) = (0, 0, 0);
        for r in 0..12 {
            let v = sim::run_one(&c, run_seed(20001, r));
            n += 1;
            wins += i32::from(v.winner == Outcome::Friend);
            pending += i32::from(v.unresolved);
            if n == 3 && ((wins == 0 && lo >= 0.45) || (wins == 3 && hi <= 0.65)) {
                break;
            }
            if n == 6 && (wins == 0 || wins == 6) {
                break;
            }
        }
        let p = wins as f64 / n as f64;
        trials.push(json!([f, wins, n, pending]));
        if pending == 0 && n >= 6 && gap(p) < best.0 {
            best = (gap(p), f, p);
        }
        if p < target {
            right = f;
        } else {
            left = f;
        }
    }
    println!(
        "{}",
        json!({"factor":best.1,"estimate":best.2,"trials":trials})
    );
}
