//! A ground ray cannot take the streaming lock. Every pool state change must publish its parked ID.
use crate::{re, repo::{Repo, Res}, srcscan::Src};

pub const READS: &[&str] = &[
    "src/streamworld.cpp", "src/heli.cpp", "src/crew.cpp", "src/ant_burrow.cpp", "src/mech_worm.cpp",
    "src/terrain_destruct.cpp",
];

pub fn run(repo: &Repo) -> Res {
    let src = repo.src(READS[0])?;
    let code = &src.mask;
    let writes = re!(r"\.\s*(?:live|resolved)\s*=[^=]|=\s*Block\s*\{\s*\}");
    let note = re!(r"\bNoteParked\s*\(");
    let mut count = 0;
    for change in writes.find_iter(code) {
        // Check each write in its own scope so a call in another branch or function cannot cover it.
        let tail = &code[change.end()..];
        let scope = &tail[..tail.find(['{', '}']).unwrap_or(tail.len())];
        let line = code[..change.start()].matches('\n').count() + 1;
        repo.expect(note.is_match(scope), format!("{}:{line} missing NoteParked after pool state change", READS[0]));
        count += 1;
    }
    repo.need(count > 0, "no streamed block state changes found")?;

    // Match calls only inside the definitions, with comments and literals masked.
    let heli = repo.src("src/heli.cpp")?;
    let hit = Src::from_code(heli.body_re(re!(r"\bfloat\s+GroundHit\s*\(")).into());
    repo.expect(re!(r"\bStreamWorldParkedBody\s*\(").is_match(&hit.mask),
                "heli.cpp: GroundHit must filter parked bodies with StreamWorldParkedBody");

    let crew = repo.src("src/crew.cpp")?;
    let probe = Src::from_code(crew.body_re(re!(r"\bvoid\s+ProbeFloors\s*\(")).into());
    let ray = re!(r"\bMapGroundRay\s*\(");
    repo.expect(ray.find_iter(&probe.mask).count() == 2, "ProbeFloors must sample above and below");
    for (name, signature) in [("SampleUnderground", re!(r"\bSample\s+SampleUnderground\s*\(")),
                              ("WatchUnder", re!(r"\bvoid\s+WatchUnder\s*\("))] {
        let caller = Src::from_code(crew.body_re(signature).into());
        let ready = re!(r"\bStreamWorldRouteReady\s*\(").find(&caller.mask);
        let call = re!(r"\bProbeFloors\s*\(").find(&caller.mask);
        repo.expect(!ray.is_match(&caller.mask) && matches!((ready, call), (Some(a), Some(b)) if a.start() < b.start()),
                    format!("crew.cpp: {name} must gate ProbeFloors on route readiness"));
    }

    let ants = repo.src("src/ant_burrow.cpp")?;
    let trace = Src::from_code(ants.body_re(re!(r"\bvoid\s+SurfaceTrace\s*\(")).into());
    let opening = re!(r"\bTerrainMeltAt\s*\((?:[^,;]+,){3}\s*true\s*,\s*false\s*,[^,;]+,\s*true\s*\)");
    repo.expect(opening.is_match(&trace.mask),
                "ant_burrow.cpp: SurfaceTrace must set reuse=true on the opening");

    let worm = repo.src("src/mech_worm.cpp")?;
    let calls = re!(r"\bTerrainMeltAt\s*\(").find_iter(&worm.mask).count();
    let incremental = re!(r"\bTerrainMeltAt\s*\((?:[^,;]+,){5}[^,;]+\)\s*;");
    repo.need(calls > 0 && incremental.find_iter(&worm.mask).count() == calls,
              "mech_worm.cpp: every TerrainMeltAt call must omit the seventh argument (incremental depth)")?;

    // The flags are adjacent bools: a swapped pair would still compile and dig a shaft or raise a bank.
    let dig = repo.src("src/terrain_destruct.cpp")?;
    repo.expect(re!(r"\bStreamWorldMelt\s*\([^;]*,\s*m\.opening\s*,\s*m\.ridge\s*,\s*m\.reuse\s*\)").is_match(&dig.mask),
                "terrain_destruct.cpp: StreamWorldMelt takes opening, ridge, reuse in this order");
    repo.expect(re!(r"m\.opening\s*,\s*m\.ridge\s*,\s*m\.paving\s*,\s*m\.reuse\s*\}").is_match(&dig.mask),
                "terrain_destruct.cpp: HostMelts fills opening, ridge, paving, reuse in this order");
    repo.expect(re!(r"\bvoid\s+StreamWorldMelt\s*\([^)]*\bbool\s+opening\s*,\s*bool\s+ridge\s*,\s*bool\s+reuse\s*\)").is_match(code)
                && re!(r"ridge\s*\?\s*sw::kRidge\s*:[^;]*opening\s*\?\s*sw::kOpening[^;]*reuse\s*\?\s*sw::kReuse").is_match(code),
                "streamworld.cpp: StreamWorldMelt maps ridge, opening and reuse to their own shape bits");
    Ok(())
}
