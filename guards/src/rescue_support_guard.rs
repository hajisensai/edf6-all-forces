//! The sea rescue (2026-10-09, the user: 「给救援加一个支援目录项，走正规的呼叫支援流程」):
//!   - nothing makes a helicopter with an empty or dummy seat for the rescue: the old spawner (HeliLaunch, a 410 made 60 m
//!     over the carrier deck with SpawnJet's seat path, its seats empty since the real crews came in) is gone, and the
//!     rescue's code (src/heli.cpp) makes no object at all;
//!   - the rescue's trigger asks for the support catalog's rescue entry (SupportRescueAt) and its heli is only ever the one
//!     the support deployment hands over (RescueHeliDeployed), after the deployment seated its real pilot;
//!   - the rescue entry is the catalog's last (older indices keep their wire meaning), carries its pilot and one door
//!     gunner (the other door is the swimmer's); no per-peer rescue bit (net-6, 2026-11-24: the room protocol keeps older
//!     builds out: no kExtSeaRescue / kExtRescueChannel, no SupportPeersAcceptRescue);
//!   - 2026-10-10: it is held to no mission support rule, never queued behind, cooled down by or written over the map's
//!     support; it takes off from a carrier's deck before the edge; its heli is the requester's (no nearest-swimmer search).
use crate::{re, repo::{Repo, Res, SOURCES}, srcscan::precedes};

pub const READS: &[&str] = &["src/*"];

/// Calls that make an object or seat a rider on their own: none belongs in the rescue (src/heli.cpp).
const MAKERS: &[&str] = &["HeliLaunch(", "SpawnJet(", "CreateJet(", "PrepareSupportAircraft(", "SeatNpcRider(", "RideAi(", "kCopyHere"];

pub fn run(r: &Repo) -> Res {
    for rel in r.list("src", SOURCES, false)? {
        r.expect(!r.src(&rel)?.code.contains("HeliLaunch"), format!("{rel}: HeliLaunch is back (a heli made with an empty seat for the rescue)"));
    }
    let heli_src = r.src("src/heli.cpp")?;
    let heli = heli_src.code.as_str();
    for maker in MAKERS {
        r.expect(!heli.contains(maker), format!("src/heli.cpp: {maker} in the heli module (the rescue must not make or seat anything itself)"));
    }
    let start = heli_src.body("void StartRescue(");
    r.expect(start.contains("SupportRescueAt("), "src/heli.cpp StartRescue: the trigger does not ask for the support catalog's rescue entry (SupportRescueAt)");
    // The rescue's heli is the deployment's: its vehicle set only where the dispatcher hands it over.
    let handover = heli_src.body("void RescueHeliDeployed(");
    r.expect(handover.contains("r->vehicle=vehicle") && handover.contains("call.vehicle=vehicle"), "src/heli.cpp RescueHeliDeployed: the hand-over no longer takes the deployment's heli");
    let outside = if handover.is_empty() { heli.to_string() } else { heli.replace(handover, "") };
    r.expect(!re!(r"(?:\.|->)vehicle=(?:[^=]|\z)").is_match(&outside), "src/heli.cpp: a rescue heli taken from somewhere other than the deployment's hand-over");

    let dispatch_src = r.src("src/support_dispatch.cpp")?;
    let dispatch = dispatch_src.code.as_str();
    r.expect(precedes(dispatch_src.body("bool SpawnDeployment("), "BoardAirborne(", "RescueHeliDeployed("),
             "src/support_dispatch.cpp SpawnDeployment: the rescue gets its heli before the real pilot is seated");
    // Since 2026-10-26 the strikes come between the airdrops and the rescue: RescueCatalog stands after them, SupportCallKey
    // names it apart from the ground keys.
    let keys = re!(r"static const wchar_t\* keys\[\]=\{([^}]*)\}").captures(dispatch);
    r.expect(keys.is_some_and(|k| !k[1].contains("L\"RESCUE\""))
                 && dispatch.contains("return static_cast<std::uint32_t>(StrikeStart()+SupportStrikeCount());")
                 && dispatch.contains("if(index==SupportRescueCatalog())return L\"RESCUE\";"),
             "src/support_dispatch.cpp: RESCUE is not the catalog's last entry, after the strikes");
    r.expect(dispatch_src.body("unsigned AirCrew(").contains("if(IsRescue(catalog))return 2u;"),
             "src/support_dispatch.cpp AirCrew: the rescue heli is not its pilot and one door gunner (one door is the swimmer's)");
    let plan = dispatch_src.body("support_net::PlanResult Plan(");
    r.expect(!plan.contains("SupportPeersAcceptRescue") && plan.contains("PlanAirSupport("), "src/support_dispatch.cpp Plan: a per-peer rescue gate is back (or the rescue is not planned)");
    r.expect(plan.contains("!IsRescue(catalog) && !support::Allowed(") && dispatch_src.body("bool Validate(").contains("!IsRescue(plan.catalogId) && !support::Allowed("),
             "src/support_dispatch.cpp Plan / Validate: the rescue is held to the mission's support rules");
    r.expect(precedes(plan, "PlanTakeoffSupport(", "PlanAirSupport("), "src/support_dispatch.cpp Plan: the rescue does not try its takeoff point before the edge");
    let own = format!("{}{}", dispatch_src.body("bool RescueRequest("), dispatch_src.body("bool RescueHere("));
    r.expect(!own.is_empty() && !["offlinePending", "callAt", "Status(", "localRequest"].iter().any(|w| own.contains(w)),
             "src/support_dispatch.cpp RescueRequest: the rescue shares the map's queue, cooldown, status or request notice");
    r.expect(!heli.contains("SwimmerNear") && !heli.contains("kSwimmerClaim") && handover.contains("r->swimmer=requester"),
             "src/heli.cpp: the rescue heli looks for the nearest swimmer instead of its requester");
    let session_src = r.src("src/support_protocol.cpp")?;
    let session = session_src.body("void Session::HostRequest(");
    r.expect(session.contains("ownChannel") && !session.contains("PeersHaveExtension") && session.contains("rescueAt_[peer]"),
             "src/support_protocol.cpp HostRequest: the rescue has no channel or cooldown of its own (or a per-peer bit is back)");
    r.expect(start.contains("CooldownLeft("), "src/heli.cpp StartRescue: this player rescue cooldown is not held");
    let protocol = r.src("src/support_protocol.h")?;
    r.expect(!["kExtSeaRescue", "kExtRescueChannel", "kCapSeaRescue", "kCapRescueChannel", "kExtBuilt"].iter().any(|w| protocol.code.contains(w)),
             "src/support_protocol.h: a sea rescue capability / extension bit is back (the room protocol keeps older builds out)");
    let hello = session_src.body("void Session::Tick(");
    r.expect(hello.contains("backend_.hooks.variants(") && !hello.contains("kExtBuilt"), "src/support_protocol.cpp Tick: the hello extension word is not the variants hook word alone");
    let net = r.src("src/support_net.cpp")?;
    r.expect(!net.code.contains("SupportPeersAcceptRescue") && !net.code.contains("version_notice"), "src/support_net.cpp: the rescue peer gate or the version notice is back");
    Ok(())
}
