//! While the worm owns a rider's movement no other floor correction may move them.
use crate::{re, repo::{Repo, Res}, srcscan::Src};

pub const READS: &[&str] = &["src/crew.cpp", "src/mech_worm.cpp", "src/tick_class.h"];

pub fn run(repo: &Repo) -> Res {
    let crew = repo.src("src/crew.cpp")?;
    let watch = re!(r"\b(?:WatchUnder|SampleUnderground|RecoverHuman|RecoverVehicle)\s*\(");
    for (entry, head, gate) in [
        ("UnderPlayer", re!(r"\bvoid\s+UnderPlayer\s*\("),
         re!(r"if\s*\(\s*worm::Carries\(\s*human\s*\)\s*\)\s*\{\s*playerRecover\.underSince\s*=\s*0\s*;\s*return\s*;\s*\}")),
        ("UnderVehicle", re!(r"\bvoid\s+UnderVehicle\s*\("),
         re!(r"if\s*\(\s*worm::Carries\(\s*v\s*\)\s*\)\s*\{\s*if\s*\(\s*vehicleRecover\.tracked\s*==\s*v\s*\)\s*vehicleRecover\.underSince\s*=\s*0\s*;\s*return\s*;\s*\}")),
    ] {
        let body = Src::from_code(crew.body_re(head).into());
        let first = watch.find(&body.mask);
        repo.expect(first.is_some_and(|start| gate.is_match(&body.mask[..start.start()])),
                    format!("{entry}: interrupt the carried object's fall before the first underground probe"));
    }
    let exit = Src::from_code(crew.body_re(re!(r"\bvoid\s+ExitGroundTick\s*\(")).into());
    let snap = re!(r"\bgroundsnap::Correct\s*\(").find(&exit.mask);
    repo.expect(snap.is_some_and(|start| re!(r"\bworm::Carries\(\s*human\s*\)").is_match(&exit.mask[..start.start()])),
                "ExitGroundTick: a recent dismount cannot warp a swallowed player");
    let worm = repo.src("src/mech_worm.cpp")?;
    let carries = Src::from_code(worm.body_re(re!(r"\bbool\s+Carries\s*\(")).into());
    for key in ["st.transit.held", "st.driver.Is(", "st.passenger.Is("] {
        repo.expect(carries.mask.contains(key), format!("worm::Carries must check {key}"));
    }
    let roles: String = repo.src("src/tick_class.h")?.code.split_whitespace().collect();
    for name in ["frame::UnderPlayerTick", "frame::UnderVehicleStep", "frame::ExitGroundWatchTick", "CombinedArmsTick"] {
        repo.expect(roles.contains(&format!("\"{name}\",Class::kMain")),
                    format!("{name}: access to the live transit is game-thread only"));
    }
    Ok(())
}
