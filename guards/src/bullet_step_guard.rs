//! Sampling depends on list order and cannot run in a worker.
use crate::{re, repo::{Repo, Res}, srcscan::Src};

pub const READS: &[&str] = &[
    "src/bullet_step.cpp", "src/bullet_step_logic.h",
    "src/bullet_expand_cull.cpp", "src/bullet_expand_cull_logic.h",
];

fn ordered(body: &str) -> bool {
    let scope = re!(r"\bbulletcandidates\s*::\s*Scope\b").find(body);
    let mut samples = re!(r"\bTakeBulletSample\s*\(").find_iter(body);
    let dispatch = re!(r"\bRunHavokRows\s*\(").find(body);
    matches!((scope, samples.next(), dispatch), (Some(a), Some(b), Some(c))
        if a.start() < b.start() && b.start() < c.start() && samples.next().is_none())
}
fn prepared(body: &str) -> bool {
    matches!((re!(r"\bPrepareSources\s*\(").find(body), re!(r"\brun\s*\(").find(body)),
             (Some(a), Some(b)) if a.start() < b.start())
}
fn flushes(code: &str) -> bool {
    re!(r"\bFlushObjectUpdates\s*\(").is_match(code)
}
fn worker(body: &str) -> bool {
    !body.trim().is_empty() && !re!(r"\b(?:Log\s*\(|stepobj\s*::|static\b)").is_match(body)
}
fn cast(body: &str) -> bool {
    !body.trim().is_empty() && !re!(r"\b(?:TakeBulletSample\b|islandprobe\b|Log\s*\()").is_match(body)
}
fn barriers(code: &str) -> bool {
    re!(r"\bkCastCalls\s*\[[^]]*\]\s*=?\s*\{([^}]*)\}").captures(code)
        .is_some_and(|c| !re!(r"(?i)\b0x0*234b98").is_match(&c[1]))
}

pub fn run(repo: &Repo) -> Res {
    for bad in [
        "TakeBulletSample(); bulletcandidates::Scope s; RunHavokRows();",
        "bulletcandidates::Scope s; RunHavokRows(); TakeBulletSample();",
        "bulletcandidates::Scope s; TakeBulletSample(); TakeBulletSample(); RunHavokRows();",
    ] {
        repo.need(!ordered(bad), "accepted unordered or duplicate sampling")?;
    }
    repo.need(!prepared("run(b); PrepareSources(n);"), "accepted late preparation")?;
    repo.need(!flushes("PrepareTerrainQueries();"), "accepted missing object flush")?;
    for bad in ["Log (x);", "stepobj::Update();", "static int n;"] {
        repo.need(!worker(bad), format!("accepted worker code {bad}"))?;
    }
    for bad in ["TakeBulletSample(c);", "islandprobe::observer;", "Log(x);"] {
        repo.need(!cast(bad), format!("accepted cast code {bad}"))?;
    }
    repo.need(!barriers("kCastCalls[]{0x234334,0x234B98};"), "accepted stock type 0 redirect")?;

    let step = repo.src(READS[0])?;
    let logic = repo.src(READS[1])?;
    let cull = repo.src(READS[2])?;
    let calls = repo.src(READS[3])?;
    let masked = |body: &str| Src::from_code(body.into()).mask;
    repo.expect(ordered(&masked(step.body_re(re!(r"\bvoid\s+Run\s*\(\s*Batch\s*&")))),
                "Run must publish the snapshot, sample once and then dispatch");
    repo.expect(prepared(&masked(logic.body_re(re!(r"\bvoid\s+Advance\s*\(")))),
                "Advance must prepare sources before running the segment");
    repo.expect(flushes(&step.mask), "missing FlushObjectUpdates");
    for (name, head) in [("Sweep", re!(r"\bvoid\s+Sweep\s*\(")), ("Work", re!(r"\bvoid\s+Work\s*\("))] {
        repo.expect(worker(&masked(logic.body_re(head))), format!("{name} missing or unsafe on workers"));
    }
    for (name, head) in [("CastBulletSweep", re!(r"\bCastBulletSweep\s*\(")), ("CastWith", re!(r"\bCastWith\s*\("))] {
        repo.expect(cast(&masked(cull.body_re(head))), format!("{name} missing or has game-thread side effects"));
    }
    repo.expect(barriers(&calls.mask), "kCastCalls must leave 0x234B98 alone");
    Ok(())
}
