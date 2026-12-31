//! The pose batch has a single join and no game-thread services in the worker.
use crate::{re, repo::{Repo, Res}, srcscan::Src};

pub const READS: &[&str] = &[
    "src/crowd_pose.cpp", "src/crowd_pose_logic.h", "src/native_bone_update.cpp",
];

fn worker(body: &str) -> bool {
    !body.trim().is_empty()
        && !re!(r"\b(?:Log\b|Cfg\s*\(|new\b|Readable\b|stepobj\s*::|image\s*\+|FlushObjectUpdates\b|rand\w*)")
            .is_match(&Src::from_code(body.into()).mask)
}

pub fn run(repo: &Repo) -> Res {
    let bad = Src::new("void Body() { Log(1); }");
    repo.need(!worker(bad.body("void Body(")), "accepted logging in the pose worker")?;
    for (file, head) in READS.iter().zip(["void Body(", "bool Plain(", "bool BuildWorldFrom("]) {
        let src = repo.src(file)?;
        repo.expect(worker(src.body(head)), format!("{file}: missing or unsafe worker {head}"));
        if *file == READS[0] {
            repo.expect(re!(r"\bParallelFor\s*\(").find_iter(&src.mask).count() == 1,
                        "crowd_pose must dispatch exactly once");
        }
    }
    Ok(())
}
