//! The source guards: edf6guards [--root DIR] NAME... (--list: the names). Exit 1 on a failure.
//! Each guard is guards/src/<name>.rs: READS (the files it may read) and run().
mod repo;
mod srcscan;

use repo::{Repo, Res};
use std::{path::PathBuf, process::ExitCode};

struct Guard {
    name: &'static str,
    reads: &'static [&'static str],
    run: fn(&Repo) -> Res,
}

macro_rules! guards {
    ($($name:ident),* $(,)?) => {
        $(mod $name;)*
        const GUARDS: &[Guard] = &[$(Guard { name: stringify!($name), reads: $name::READS, run: $name::run }),*];
    };
}

guards!(
    allclass_guard,
    bullet_step_guard,
    d3d_calls_guard,
    crowd_pose_guard,
    delete_entry_guard,
    frame_rate_net_guard,
    frame_rate_off_guard,
    input_source_guard,
    online_gate_bridge_guard,
    online_gate_guard,
    picture_reads_guard,
    player_identity_guard,
    radar_dots_guard,
    redirect_owner_guard,
    rescue_support_guard,
    seh_finally_guard,
    sound_async_guard,
    streamworld_landing_guard,
    streamworld_parked_guard,
    streamworld_props_voxel_guard,
    terrain_landing_guard,
    unit_step_guard,
    worm_carry_guard,
);

fn main() -> ExitCode {
    let mut root = PathBuf::from(".");
    let mut chosen: Vec<&Guard> = Vec::new();
    let mut args = std::env::args().skip(1);
    while let Some(a) = args.next() {
        match a.as_str() {
            "--list" => {
                GUARDS.iter().for_each(|g| println!("{}", g.name));
                return ExitCode::SUCCESS;
            }
            "--root" => match args.next() {
                Some(dir) => root = dir.into(),
                None => return usage("--root needs a folder"),
            },
            name => match GUARDS.iter().find(|g| g.name == name) {
                Some(g) => chosen.push(g),
                None => return usage(&format!("no guard named {name}")),
            },
        }
    }
    if chosen.is_empty() {
        return usage("name a guard");
    }
    let mut ok = true;
    for g in chosen {
        let repo = Repo::new(root.clone(), g.reads);
        let ended = (g.run)(&repo);
        let (checks, mut failures) = repo.done();
        failures.extend(ended.err());
        for f in &failures {
            println!("FAIL {f}");
        }
        println!("{}: {checks} checks, {} failures", g.name, failures.len());
        ok &= failures.is_empty() && checks > 0;
    }
    if ok { ExitCode::SUCCESS } else { ExitCode::FAILURE }
}

fn usage(why: &str) -> ExitCode {
    eprintln!("edf6guards: {why}\nedf6guards [--root DIR] NAME... | --list");
    ExitCode::from(2)
}
