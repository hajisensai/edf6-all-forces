//! The online gates (src/online_authority.h):
//!   - the session / host / operator functions (0x7748F0, 0x784210, 0x630F90, 0x630DF0) are called for a decision only
//!     from src/online_authority.cpp (and read by the NET probe, src/netprobe.cpp): no module asks them on its own;
//!   - plugins recruit through SeatNpcRider, behind OnlineMaySeatNpc. The fixed wing registers a slot 50 adapter
//!     for native mission requests. Only an inactive adapter forwards to the stock implementation;
//!   - AutoCrew (crew.cpp Crew) asks OnlineMaySeatNpc before it seats a driver;
//!   - every plugin damage round (jet_bay.cpp ShellMake: the ram, the drill, the EMC, the gunship's guns, the Proteus) is
//!     made with no damage except on the one machine where it counts (OnlineShotCounts; the player's own rounds marked,
//!     every copy's owner recorded, a call's copies its caller's);
//!   - the NPC heli pilot flies only where the heli is run (heli.cpp HeliFrame's Replica before Fly), puts its input on
//!     seat 0's stick (Fly -> MirrorStick), and a replica copies that stick back with the same signs;
//!   - the shield's push, the crawler's NPC driver, the jets' NPC pilot run where the vehicle is run, and a teleportation
//!     ship's portal laser starts only where the ship is run;
//!   - the Air Raider's calls: online along the call's own heading (offline as before), the pick sent in the seed and
//!     decoded only from a call another machine sent;
//!   - IsPlayer (common/seat.cpp) leaves out another machine's player; the tests of "a player aboard" ask AnyPlayerIn.
use crate::{re, repo::{find, Repo, Res, SOURCES}, srcscan::{precedes, Src}};

pub const READS: &[&str] = &["src/*", "common/*", "autoturret/src/*"];

/// In capitals: they are looked for in the code in capitals.
pub const DECISION_RVAS: &[&str] = &["0X7748F0", "0X784210", "0X630F90", "0X630DF0"];

/// `code` without the exact stock ABI replay sites, never a file-wide authority exemption: native retarget and
/// accepted-action hooks must execute the displaced stock gate. These are not independent plugin authority decisions.
/// Their original bytes / arguments are also covered by the corresponding native audits.
pub fn native_bridge_code(rel: &str, code: &str) -> String {
    let code = re!(r"\{0x7748F0,\{[0-9A-Fa-fxX,\s]+\}\}").replace_all(code, "{STOCK_SESSION_SIGNATURE,{}}").into_owned();
    let swap = |src: &Src, native: &str, from: &str, to: &str| src.code.replacen(native, &native.replace(from, to), 1);
    let src = Src::from_code(code);
    match rel {
        "src/enemy_control_deiroi_net.cpp" => {
            let native = src.body("bool __fastcall MainNetwork(");
            let expected = "return Fn<NetActiveFn>(0x7748F0)(netObject);";
            let out = if native.contains("NativeActionRole(root,&authority)") && native.contains(expected) {
                swap(&src, native, expected, "return STOCK_NETWORK_GATE(netObject);")
            } else {
                src.code.clone()
            };
            // The original-call table is data paired with MainNetwork's one detour.
            re!(r"(constexpr unsigned targets\[\]=\{[^}]*),0x7748F0(\};)").replace_all(&out, "${1},STOCK_NETWORK_GATE${2}").into_owned()
        }
        "src/enemy_control_target.cpp" => {
            let native = src.body("void Notify(");
            let expected = "reinterpret_cast<bool(__fastcall*)(void*)>(image+kOnline)(bytes+0x120)";
            if native.matches(expected).count() != 1 || !["(bytes[0x128]&1)", "network[14]", "vtable[37]"].iter().all(|w| native.contains(w)) {
                return src.code;
            }
            let out = swap(&src, native, expected, "STOCK_NETWORK_GATE(bytes+0x120)");
            if out.contains("image+kOnline") { out } else { out.replacen("kOnline=0x7748F0;", "kOnline=STOCK_NETWORK_GATE;", 1) }
        }
        "src/enemy_control_weapon_aim.cpp" => {
            let native = src.body("bool InstallMeteor(");
            let expected = "Address(b,image+0x7748F0);";
            if native.matches(expected).count() != 1
                || !["constexpr unsigned at=0x443A93;", "Jump(b,image+0x443AA1)", "BossMeteorPoint"].iter().all(|w| native.contains(w)) {
                return src.code;
            }
            swap(&src, native, expected, "Address(b,STOCK_NETWORK_GATE);")
        }
        _ => src.code,
    }
}

fn compact(code: &str) -> String {
    Src::from_code(code.to_owned()).mask.split_whitespace().collect()
}

// A write to the private dispatch table is not a call. Permit only this
// one write in Prepare, never another access in the same translation unit.
fn ride_slot_ok(rel: &str, src: &Src) -> bool {
    let access = re!(r"\[\s*kSlotRideAi\s*\]");
    if rel != "src/aircraft_class.cpp" {
        return !access.is_match(&src.mask);
    }
    let prepare = compact(src.body("bool Prepare()"));
    access.find_iter(&src.mask).count() == 1
        && precedes(&prepare, "auto**vp=tables.main+1;", ";vp[kSlotRideAi]=reinterpret_cast<void*>(&FixedWingRide);")
}

fn wing_crew_ok(src: &Src) -> bool {
    let ride = compact(src.body("void __fastcall aircraft::FixedWingRide("));
    let frame = compact(src.body("void MissionCrewVehicleFrame("));
    ride == concat!("{if(!installed||!CrewInstalled()||!Cfg().enabled){",
                    "reinterpret_cast<RideFn>(image+kStockRide)(v,spawned);return;}",
                    "RequestRide(static_cast<unsignedchar*>(v),spawned);}")
        && re!(r"\bfactory\s*\(").find_iter(&src.mask).count() == 1
        && frame.contains("if(factory&&OnlineMaySeatNpc(v))e->dispatched=factory(v,e->restored);")
}

// The simulation call moved out of HeliFrame. The four-argument JetFrame
// in booster.cpp only draws exhaust. No other one-argument call may fly a jet.
fn jet_call_ok(rel: &str, src: &Src) -> bool {
    if rel != "src/jet_dispatch.inc" {
        return !re!(r"\bJetFrame\s*\([^,;{}]*\)\s*;").is_match(&src.mask);
    }
    let pilot = compact(src.body("void JetPilotStep(unsigned char* vehicle)"));
    pilot.starts_with("{if(!IsJet(vehicle))return;")
        && pilot.ends_with(concat!("if(!JetFliesItself(vehicle)&&!NpcDriver(vehicle)){JetPilotOff(vehicle);return;}",
                                  "if(Cfg().jetPilot&&OnlineRunsHere(vehicle))JetFrame(vehicle);elseJetPilotOff(vehicle);}"))
        && re!(r"\bJetFrame\s*\(").find_iter(&src.mask).count() == 1
}

pub fn run(r: &Repo) -> Res {
    let mut files = Vec::new();
    for folder in ["src", "common", "autoturret/src"] {
        files.extend(r.list(folder, SOURCES, true)?);
    }
    for rel in &files {
        let src = r.src(rel)?;
        if !["src/online_authority.cpp", "src/netprobe.cpp"].contains(&rel.as_str()) {
            let has = |code: &str| { let code = code.to_uppercase(); DECISION_RVAS.iter().find(|rva| code.contains(**rva)).copied() };
            let own = has(&src.code).and_then(|_| has(&native_bridge_code(rel, &src.code)));
            r.expect(own.is_none(), format!("{rel}: calls {} itself; ask src/online_authority.h (InSession / OnlineHostOnly / IsOnlineAuthority)", own.unwrap_or("")));
        }
        r.expect(ride_slot_ok(rel, &src), format!("{rel}: only the private FixedWingRide table assignment may access slot RideAi"));
        r.expect(jet_call_ok(rel, &src), format!("{rel}: only JetPilotStep may call JetFrame, after the pilot and OnlineRunsHere gates"));
        r.expect(!re!(r"\bIsRoomHost\b").is_match(&src.code), format!("{rel}: IsRoomHost is back; ask OnlineHostOnly (online_authority.h)"));
    }
    ride_ai(r)?;
    damage(r)?;
    heli(r)?;
    frames(r)?;
    calls(r)?;
    let probe = r.src("src/netprobe.cpp")?;
    r.expect(session_mode_ok(&probe),
             "src/netprobe.cpp: both session modes must reject an unknown native profile before reading state");
    any_player(r)?;
    npc_ai(r)?;
    player(r)
}

// The online cache and the uncached permission for offline-only probes
// both read through the same checked graph. Unknown is neither mode.
fn session_mode_ok(probe: &Src) -> bool {
    let graph = compact(probe.body("bool SessionMatches(bool wantOnline)"));
    compact(probe.body("bool InSession()")) == "{returnstepobj::Once(session,&ReadSession);}"
        && compact(probe.body("bool ReadSession()")) == "{returnSessionMatches(true);}"
        && compact(probe.body("bool ConfirmedOfflineSession()")) == "{returnSessionMatches(false);}"
        && graph.starts_with("{constauto*base=image;if(!SessionCodeKnown(base))returnfalse;")
        && precedes(&graph, "if(!SessionCodeKnown(base))returnfalse;", "At<constunsignedchar*>(base,kGameStatus)")
        && graph.contains("returnonline==wantOnline;")
        && graph.contains("__except(SessionReadFault(GetExceptionCode())){returnfalse;}")
}

fn ride_ai(r: &Repo) -> Res {
    r.expect(wing_crew_ok(r.src("src/mission_crew.cpp")?.as_ref()),
             "src/mission_crew.cpp: active fixed wings must recruit through the authority-gated crew factory");
    r.expect(precedes(r.src("src/online_authority.cpp")?.body("bool SeatNpcRider("), "OnlineMaySeatNpc(", "NpcRequestCrew("),
             "src/online_authority.cpp SeatNpcRider: real crew recruitment is not behind OnlineMaySeatNpc");
    r.expect(precedes(r.src("src/crew.cpp")?.body("void Crew(unsigned char* vehicle,int cls)"), "OnlineMaySeatNpc(vehicle)", "SeatNpcRider("),
             "src/crew.cpp Crew: AutoCrew seats a driver without asking OnlineMaySeatNpc first");
    Ok(())
}

fn damage(r: &Repo) -> Res {
    let bay = r.src("src/jet_bay.cpp")?;
    let make = bay.body("unsigned char* ShellMake(");
    r.expect(make.contains("if(damage>0.0f && !OnlineShotCounts(owner,by))damage=0.0f;") && precedes(make, "OnlineShotCounts(owner,by)", "ShellCreate("),
             "src/jet_bay.cpp ShellMake: a damage round is made without the exactly-once gate (OnlineShotCounts)");
    r.expect(precedes(make, "OnlineAttacker(owner,by)", "image+kIfcOwner"),
             "src/jet_bay.cpp ShellMake: the round's attacker is not OnlineAttacker's (coop's hit authority would drop it)");
    let hooks = r.src("src/jet_hooks.cpp")?;
    r.expect(precedes(hooks.body("void __fastcall AddBodyHook("), "SparesOwnRide(collector,body)", "nextAddBody(collector,body)"),
             "src/jet_hooks.cpp AddBodyHook: a round named the player is not kept off the vehicle they ride (self-hit)");
    let spare = hooks.body("bool SparesOwnRide(");
    r.expect(precedes(spare, "if(!OnlineNow())return false;", "Candidate(") && spare.contains("online::SparesRide(true,IsPlayer(human),target,target)"),
             "src/jet_hooks.cpp SparesOwnRide: not the online-only rule (offline must stay stock)");
    r.expect(hooks.body("bool OnlineNow(").contains("return f ? f->session : InSession();"),
             "src/jet_hooks.cpp OnlineNow: the ride exemption must use the sweep session or InSession()");
    r.expect(r.src("src/bullet_candidates.h")?.body("Scope() noexcept").contains("facts_.session=InSession();"),
             "src/bullet_candidates.h Scope: the sweep session must come from InSession()");
    for head in ["bool PlayerShell(", "bool PlayerSideGun("] {
        r.expect(bay.body(head).contains("online::Shooter::localPlayer"), format!("src/jet_bay.cpp {head}): the player's own round is not marked as theirs (nobody would count it)"));
    }
    r.expect(bay.body("bool GunShot(").contains("damage,true,gun.name,by)"), "src/jet_bay.cpp GunShot: side guns discard the player shot authority");
    // Every copy the plugin makes is recorded with its owner, and a call's copies are its caller's.
    for (rel, head) in [("src/jet_spawn.cpp", "Jet* Launch("), ("src/jet_spawn.cpp", "unsigned char* PrepareSupportAircraft("), ("src/subcarrier.cpp", "unsigned char* SubLaunch(")] {
        r.expect(r.src(rel)?.body(head).contains("NoteLocalCopy("), format!("{rel} {head}): a copy is made without its owner recorded (its damage would count on the host only)"));
    }
    let map = r.src("src/map.cpp")?;
    let frame = map.body("bool __fastcall MapHumanFrame(");
    let service = find(frame, "SupportActorFrame(human)");
    r.expect(service >= 0 && service <= find(frame, "IsPlayer(human)"), "mission support service must advance before filtering local player input");
    // A strike from the map's bar is this machine's player's (its peers play it from its own channel, never call it again).
    r.expect(r.src("src/airstrike.cpp")?.body("bool SupportStrikeAt(").contains("unsigned char* const caller=PlayerHuman();"),
             "src/airstrike.cpp SupportStrikeAt: a strike must be called by this machine's player");
    let barrage = r.src("src/barrage.cpp")?;
    let receive = barrage.body("bool ReceiveBarrageNetwork(");
    r.expect(barrage.body("BarrageResult BarrageStart(").contains("return Start(kind,caller,team,at,heading,damage,IsPlayer(caller),steel);")
                 && barrage.body("BarrageResult Start(").contains("if(tell)Tell(kind,caller,at,heading,s.damage,steel);")
                 && receive.contains("SenderOwns(who,puid)")
                 && receive.contains("Start(m.kind,by,m.team,m.at,m.heading,damage,false,m.steel);"),
             "src/barrage.cpp: only this machine's player's barrage is told, and a peer's only for its own player");
    let support = r.src("src/support_dispatch.cpp")?;
    let dispatch = support.body("bool SpawnDeployment(");
    r.expect(dispatch.contains("RegisterSupportObject(vehicle,unit.netId)") && dispatch.contains("HoldSupportSoldier(object,true)")
                 && !dispatch.contains("NpcBoardCrew(") && !dispatch.contains("FollowSupportSoldier("),
             "support spawn must register native IDs and hold new crew without emitting cross-channel boarding or follow work");
    r.expect(precedes(support.body("void SupportDispatchTick("), "SupportTransactionActive(deployed.id)", "Assign(deployed)"),
             "crew assignment must wait for all-peer spawn acknowledgment");
    for (rel, call) in [("src/vehicleram.cpp", "ImpactDamage("), ("src/drill.cpp", "DrillCharge("), ("src/emc.cpp", "EmcFire(")] {
        r.expect(r.src(rel)?.code.contains(call), format!("{rel}: no longer deals its damage through {call} (ShellMake's gate): gate the new path too"));
    }
    Ok(())
}

fn heli(r: &Repo) -> Res {
    let heli = r.src("src/heli.cpp")?;
    let rotor = compact(heli.body("void HeliFrame(unsigned char* vehicle)"));
    r.expect(rotor.starts_with("{if(IsJet(vehicle))return;") && !rotor.contains("JetPilotStep(") && !rotor.contains("JetFrame("),
             "src/heli.cpp HeliFrame: rotor dispatch must reject fixed wings before touching pilot state");
    r.expect(precedes(heli.body("void HeliFrame(unsigned char* vehicle)"), "Replica(vehicle)", "Fly("), "src/heli.cpp HeliFrame: the NPC pilot flies before the replica test");
    r.expect(heli.body("void Fly(Heli& h,unsigned char* v,bool playerAboard)").contains("MirrorStick(v,c);"), "src/heli.cpp Fly: the pilot's input is not put on seat 0's stick (MirrorStick)");
    r.expect(heli.body("bool Replica(unsigned char* v)").contains("OnlineRunsHere(v)"), "src/heli.cpp Replica: does not ask OnlineRunsHere");
    let replay = heli.body("void Replay(unsigned char* v)");
    r.expect(precedes(replay, "StickLive(", "ReplicaOf("), "src/heli.cpp Replay: a heli with no stick coming in takes a replica record (the stock frame count +0x1D7C cycles)");
    let mirror = heli.body("void MirrorStick(unsigned char* v,const Control& c)");
    for (put, back) in [("kSeatLX,-c.stickL", "kInLateral,-SeatAxis(seat,kSeatLX)"), ("kSeatLY,-c.stickF", "kInForward,-SeatAxis(seat,kSeatLY)"),
                        ("kSeatRX,-c.yaw", "kInYaw,-SeatAxis(seat,kSeatRX)"), ("kSeatAscend,Clamp(c.throttle", "kInThrottle,Clamp(At<float>(seat,kSeatAscend)")] {
        r.expect(mirror.contains(put) && replay.contains(back), format!("src/heli.cpp: MirrorStick ({put}) and Replay ({back}) no longer the stock copy's signs"));
    }
    Ok(())
}

/// Per-frame plugin work on another machine's object: each must ask the gate first (file, function, the gate's call).
fn frames(r: &Repo) -> Res {
    let jets = r.src("src/jet.cpp")?;
    let vehicle = jets.body("void JetVehicle(unsigned char* v)");
    r.expect(jets.code.contains("#include \"jet_dispatch.inc\"") && vehicle.contains("JetPilotStep(v)")
                 && r.exists("src/jet_dispatch.inc")?,
             "src/jet.cpp JetVehicle: fixed-wing input must use the checked JetPilotStep");
    for (rel, head, gate, work) in [
        ("src/shield.cpp", "void ShieldVehicle(unsigned char* v)", "OnlineRunsHere(v)", "kSetLinVel"),
        ("src/ground.cpp", "void GroundFrame(unsigned char* vehicle)", "OnlineRunsHere(vehicle)", "Drive("),
        ("src/carrierlaser.cpp", "bool Start(Ship& s,const Carriers& live,ULONGLONG ms)", "IsOnlineAuthority(s.ship)", "s.carrier="),
    ] {
        r.expect(precedes(r.src(rel)?.body(head), gate, work), format!("{rel} {head}: {work} runs without {gate} before it"));
    }
    Ok(())
}

fn calls(r: &Repo) -> Res {
    let strikes = r.src("src/airstrike.cpp")?;
    let dispatch = r.src("src/support_dispatch.cpp")?;
    // Every map / radio call goes through SupportCallComposedAt (a composed load or none; SupportCallAt only delegates),
    // which refuses the sea rescue's entry and hands the rest to the one gated request path (Request).
    let request = dispatch.body("bool Request(int index,");
    r.expect(dispatch.body("bool SupportCallAt(").contains("return SupportCallComposedAt(index,target,nullptr,note,capacity);"),
             "SupportCallAt must only delegate to SupportCallComposedAt (one gated path)");
    r.expect(dispatch.body("bool SupportCallComposedAt(").contains("return Request(index,target,load,SupportCallPrice(index),note,capacity,strikeHeading,run);"),
             "src/support_dispatch.cpp SupportCallComposedAt: not through the request path (Request) for its price");
    // A strike is never planned or deployed by the host: it is started here (SupportStrikeAt), before the online branch.
    r.expect(precedes(request, "StrikeCatalog(static_cast<std::uint32_t>(index),strike)", "else if(InSession())"),
             "src/support_dispatch.cpp Request: a strike must start here, never be sent to the host as a deployment");
    // The sea rescue: its own path (no map queue / cooldown), the same host transaction for any non-local machine.
    r.expect(dispatch.body("bool SupportRescueAt(").contains("RescueRequest(")
                 && precedes(dispatch.body("bool RescueRequest("), "InSession() && !LocalAuthority()", "SubmitSupportRequest("),
             "src/support_dispatch.cpp SupportRescueAt: an online rescue does not go through the host-planned protocol");
    r.expect(precedes(request, "else if(InSession())", "SubmitSupportRequest(") && precedes(request, "SubmitSupportRequest(", "else if(offlinePending)"),
             "all online support must go through the reliable host-planned deployment protocol");
    // Even a one-participant online world uses Session tokens/native IDs. A
    // separate local counter can collide when a dynamic child is created later.
    r.expect(dispatch.code.contains("bool LocalAuthority() noexcept {return !InSession();}"),
             "local support deployment must remain strictly offline, including one-participant online worlds");
    let spawn = dispatch.body("bool SpawnDeployment(");
    r.expect(spawn.contains("unit.matrix") && !spawn.contains("PlanAirSupport(") && !spawn.contains("player.pos"),
             "peers must apply explicit support matrices, never recalculate entry against their own player");
    // No support of the plugin's is a radio call any more (2026-10-26): the stock calls are left wholly native.
    r.expect(!strikes.body("bool InstallAirstrikes()").contains("RedirectCall(") && !strikes.code.contains("RadioStartHook") && !strikes.code.contains("SeedSendHook"),
             "src/airstrike.cpp: a stock radio call is hooked again (the supports are the map bar's)");
    Ok(())
}

/// "A player is aboard, leave it to them" asks for a player of any machine (AnyPlayerIn); "this machine's player" (its
/// fix, its keys) for Rider::player. Each: (file, function, what must be in it).
fn any_player(r: &Repo) -> Res {
    for (rel, head, need) in [
        ("src/crew.cpp", "void Crew(unsigned char* vehicle,int cls)", "anyPlayer=anyPlayer || AnyPlayerIn("),
        ("src/crew.cpp", "void Crew(unsigned char* vehicle,int cls)", "if(localPlayer)SeePlayer("),
        ("src/heli.cpp", "void DoorGun(Door& g,const ObjRef& share,bool refill,unsigned char* v,int i,bool hold,float dt,ULONGLONG ms)", "if(AnyPlayerIn(seat) && !theirs)"),
        ("src/heli.cpp", "void HeliFrame(unsigned char* vehicle)", "playerAboard=playerAboard || AnyPlayerIn("),
        ("src/jet.cpp", "Rider Aboard(unsigned char* v)", "if(AnyPlayerIn("),
    ] {
        r.expect(r.src(rel)?.body(head).contains(need), format!("{rel} {head}: lost \"{need}\" (another machine's player aboard is a player too)"));
    }
    Ok(())
}

fn npc_ai(r: &Repo) -> Res {
    let ai = r.src("src/npcai.cpp")?;
    r.expect(!re!(r"kNet\)&1|0x128\)&1").is_match(&ai.code), "src/npcai.cpp: a soldier's own network bit read for a decision; ask IsOnlineAuthority");
    r.expect(!re!(r"!IsPlayer\(|\|\| IsPlayer\(").is_match(&ai.code), "src/npcai.cpp: IsPlayer used to tell an NPC from a player; ask IsAnyPlayer (IsPlayer is this machine's only)");
    r.expect(precedes(ai.body("bool DismountSquad("), "OnlineMaySeatNpc(v)", "kSeatKick"), "src/npcai.cpp DismountSquad: riders kicked where NPC riders may not be seated");
    let gunner = ai.body("void NpcGunnersInput(");
    let role = ai.body("bool AiGunner(");
    r.expect(!gunner.contains("|| InSession() ||") && !role.contains("|| InSession())return"), "src/npcai.cpp: the offline-only NPC gunner gate is back");
    r.expect(precedes(gunner, "ReleaseGunnerInputs(v)", "if(!ok") && gunner.contains("if(!AiGunner(v,seat))continue;"), "src/npcai.cpp: NPC gunner inputs bypass their ownership/lifecycle checks");
    r.expect(["OnlineHostOnly()", "IsOnlineAuthority(rider)", "!IsAnyPlayer(rider)"].iter().all(|w| role.contains(w)), "src/npcai.cpp: Dummy/local NPC authority or human-seat exclusion is missing");
    let heli = r.src("src/heli.cpp")?;
    r.expect(precedes(heli.body("void HeliFrame("), "CrewDoorGuns(vehicle)", "Replica(vehicle)"), "src/heli.cpp: remote pilot suppresses local NPC door gunners");
    r.expect(heli.body("void CrewDoorGuns(").contains("if(InSession() && !NpcGunnerAimReady())return;"), "src/heli.cpp: online door gunners lack the verified native aim bridge");
    r.expect(r.src("src/online_authority.cpp")?.body("bool VehicleAuthority(").contains("IsOnlineAuthority(vehicle)"),
             "src/online_authority.cpp VehicleAuthority: the gunner recoil's authority is not the one rule");
    Ok(())
}

fn player(r: &Repo) -> Res {
    let seat = r.src("common/seat.cpp")?;
    r.expect(seat.body("bool IsAnyPlayer(").contains("RemoteRider(human)"), "common/seat.cpp IsAnyPlayer: another machine's player copied here is no longer a player");
    r.expect(seat.body("bool IsPlayer(").contains("!RemoteRider(human)"), "common/seat.cpp IsPlayer: another machine's player counts as this machine's");
    r.expect(!re!(r"\bkOnline\b").is_match(&r.src("src/seatswitch.cpp")?.code), "src/seatswitch.cpp: its own session check is back; ask InSession");
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn unknown_session_is_not_offline_and_both_paths_share_the_profile_check() {
        let good = concat!("bool SessionMatches(bool wantOnline) {const auto* base=image;",
            "if(!SessionCodeKnown(base))return false; __try { auto m=At<const unsigned char*>(base,kGameStatus);",
            "return online==wantOnline;} __except(SessionReadFault(GetExceptionCode())) {return false;}}",
            "bool ReadSession(){ return SessionMatches(true); }",
            "bool InSession(){ return stepobj::Once(session,&ReadSession); }",
            "bool ConfirmedOfflineSession(){ return SessionMatches(false); }");
        assert!(session_mode_ok(&Src::new(good)));
        for bad in [good.replace("SessionMatches(false)", "!InSession()"),
                    good.replace("SessionMatches(true)", "SessionMatches(false)"),
                    good.replace("if(!SessionCodeKnown(base))return false;", ""),
                    good.replace("if(!SessionCodeKnown(base))", "if(SessionCodeKnown(base))"),
                    good.replace("return online==wantOnline;", "return online;"),
                    good.replace("return false;}}", "return true;}}"),
                    good.replace("const auto* base=image;", "const auto* base=image; auto early=At<const unsigned char*>(base,kGameStatus);")] {
            assert!(!session_mode_ok(&Src::new(&bad)));
        }
    }

    #[test]
    fn private_table_write_does_not_exempt_calls_or_another_table() {
        let write = "bool Prepare() {auto** vp=tables.main+1; vp[kSlotRideAi]=reinterpret_cast<void*>(&FixedWingRide);}";
        let file = "src/aircraft_class.cpp";
        assert!(ride_slot_ok(file, &Src::new(write)));
        assert!(!ride_slot_ok("src/crew.cpp", &Src::new(write)));
        for bad in [write.replace("tables.main", "stock"), write.replace("FixedWingRide", "StockRide"),
                    format!("{write}\nvoid Bad() {{ vp[ kSlotRideAi ](v,true); }}")] {
            assert!(!ride_slot_ok(file, &Src::new(&bad)));
        }
    }

    #[test]
    fn only_an_inactive_wing_can_replay_ride_and_seating_requires_authority() {
        let mission = concat!("void __fastcall aircraft::FixedWingRide(void* v,bool spawned) noexcept {",
                              "if(!installed || !CrewInstalled() || !Cfg().enabled) {",
                              "reinterpret_cast<RideFn>(image+kStockRide)(v,spawned);return;}",
                              "RequestRide(static_cast<unsigned char*>(v),spawned);}",
                              "void MissionCrewVehicleFrame(unsigned char* v) {",
                              "if(factory && OnlineMaySeatNpc(v))e->dispatched=factory(v,e->restored);}");
        assert!(wing_crew_ok(&Src::new(mission)));
        for bad in [mission.replace("!installed", "installed"), mission.replace(" && OnlineMaySeatNpc(v)", ""),
                    mission.replace("OnlineMaySeatNpc(v)", "OnlineMaySeatNpc(other)"),
                    format!("{mission} void Bad() {{ factory (v,true); }}")] {
            assert!(!wing_crew_ok(&Src::new(&bad)));
        }
    }

    #[test]
    fn an_ungated_or_duplicate_jet_update_fails() {
        let file = "src/jet_dispatch.inc";
        let step = concat!("void JetPilotStep(unsigned char* vehicle) noexcept {if(!IsJet(vehicle))return;",
                           "if(!JetFliesItself(vehicle) && !NpcDriver(vehicle)){JetPilotOff(vehicle);return;}",
                           "if(Cfg().jetPilot && OnlineRunsHere(vehicle))JetFrame(vehicle);else JetPilotOff(vehicle);}");
        assert!(jet_call_ok(file, &Src::new(step)));
        assert!(!jet_call_ok("src/heli.cpp", &Src::new(step)));
        for bad in [step.replace("&& OnlineRunsHere(vehicle)", ""), step.replace("&& OnlineRunsHere", "|| OnlineRunsHere"),
                    step.replace("OnlineRunsHere(vehicle)", "OnlineRunsHere(other)"),
                    step.replace("!NpcDriver(vehicle)", "false"), step.replace("else JetPilotOff(vehicle);", ""),
                    step.replace("{JetPilotOff(vehicle);return;}", "return;"), format!("{step} void Bad() {{ JetFrame (v); }}")] {
            assert!(!jet_call_ok(file, &Src::new(&bad)));
        }
    }
}
