use crate::{re, repo::{Repo, Res}, srcscan::Src};

pub const READS: &[&str] = &["src/unit_step.cpp", "src/seat_pick_logic.h", "src/npcai.cpp",
                            "src/wheel_probe_logic.h", "src/wheel_probe.cpp"];

fn worker(body: &str) -> bool {
    let masked = Src::from_code(body.into()).mask;
    let code = re!(r"\bstatic\s+constexpr\b").replace_all(&masked, "");
    !body.is_empty() && !re!(r"\b(?:(?:Log|Readable|SeeFrame|GameFrame|Cfg|RaiseHelp|StakeFire|WastedFire|HoldFire|EnemyPointsThisStep|rand|srand|random|Random|Rng)\s*\(|stepobj\s*::|(?:static|new|mt19937|random_device)\b|0x705570)").is_match(&code)
}

pub fn run(repo: &Repo) -> Res {
    let fake = Src::new("void Pick(){Log(1);}");
    repo.need(!worker(fake.body("void Pick(")), "accepted worker logging")?;
    for (file, name) in [
        (READS[1], "void Pick("), (READS[1], "Verdict Judge("), (READS[2], "void PrepareItem("),
        (READS[3], "void Prepare("), (READS[3], "void __fastcall Collect("), (READS[4], "void PrepareItem("),
        (READS[3], "bool Pose("), (READS[3], "void InitHit("), (READS[3], "__m128 Transform("),
        (READS[3], "void Matrix("), (READS[3], "void* Body("),
        (READS[3], "const void* BodyShape("), (READS[3], "const void* BodyEntry("),
    ] {
        repo.expect(worker(repo.src(file)?.body(name)), format!("{file} {name} missing or unsafe"));
    }
    repo.expect(re!(r"\bRunHavokRows\s*\(").find_iter(&repo.src(READS[0])?.mask).count()==1,
                "unit step requires exactly one dispatch path");
    Ok(())
}
