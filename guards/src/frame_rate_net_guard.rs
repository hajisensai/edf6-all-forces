//! The plugin's online traffic keeps the rate of the ticks with the frame gate on (docs/re/unlimited-fps-re.md §2.1, §2.2,
//! §4.2, §4.4). A frame may run with 0 ticks (src/frame_rate.cpp): System::Update (0x1198DA0) and Application::Update
//! (0x705530) still run, but the scene step count System+0xCE0 is written only inside the two per-tick loops (0x1198EEA,
//! 0x1198FDA), and every object stage (0x1199131..0x119950B, the soldiers' pre-update 0x572DF0 that drives map.cpp
//! MapHumanFrame, the vehicles' input that drives crew.cpp InputHook) runs inside them.
//!
//! So:
//!   - the four network pieces of the gate stand: Steam callbacks 0x705633, 0x788460 at 0x705693, EOS_Platform_Tick
//!     through 0x12ADB30 at 0x7056AE (EDF6Coop's per-frame work) run on frames with ticks only, and the gate goes in only
//!     when all 8 guards did (all or nothing, its own 3 writes all or none);
//!   - the plugin's own channels (plugin_net) are pumped once per logic frame: RunSupportNetTick returns at once unless
//!     GameFrame() moved, GameFrame only moves when SeeFrame sees +0xCE0 move, and SeeFrame is called from per-tick hooks
//!     only; plugin_net::Update / Receive and the extension poll live in that pump alone;
//!   - every file that sends (plugin_net::Send / Broadcast / SendHost, object_net::Send, edf41net::Send) or pumps
//!     (SupportNetTick) is a known one, reviewed as tick driven; the per-presented-frame hooks (render, HUD, Present, UI,
//!     window procedure, fps-9) send nothing and pump nothing;
//!   - periodic sends are paced by time (roster kRosterGapMs) or by logic frames (enemy control kSampleFrames), never by
//!     calls.
//! A new sender or pumper fails this guard on purpose: check what drives it (a tick hook, or every presented frame) and
//! add it to the list.
use crate::{re, repo::{base, find, Repo, Res, SOURCES}, srcscan::{not_after, qualified, Src}};
use std::rc::Rc;

pub const READS: &[&str] = &["src/*", "common/edf/game_frame.h"];

/// Ship AI, vehicle input, Think, PvpFrame, SupportActorFrame.
const SEE_FRAME: &[&str] = &["carrierlaser.cpp", "crew.cpp", "npcai.cpp", "pvp.cpp", "support_dispatch.cpp",
                            "unit_step.cpp"];   // StepLists at 0x1199232, inside the step loop

const PER_FRAME_FILES: &[&str] = &[
    "dmgnum.cpp", "firstperson.cpp", "frame_pacing.cpp", "frame_rate.cpp", "frame_rate_view.cpp", "frame_rate_objects.cpp",
    "render_record.cpp", "hud.cpp", "hud_text.cpp", "hud_vehicle.cpp", "hud_air.cpp", "hud_map.cpp", "hud_scope.cpp",
    "infantryscope.cpp", "map.cpp", "perf_probe.cpp", "room_preview.cpp", "room_ui.cpp", "scope_lens.cpp", "sightzoom.cpp",
    "swap_flip.cpp", "thermal.cpp", "thermal_gpu.cpp", "thermal_models.cpp", "worldmap.cpp", "worldmap_gpu.cpp",
    "worldmap_text.cpp", "worldmap_tiles.cpp",
];

const PLUGIN_SENDERS: &[&str] = &[
    "mech_worm.cpp", // CombinedArms logic tick: ride transitions reliable, poses paced at 50 ms.
    "airdrop.cpp",            // AirdropTick from the player's pre-update (map.cpp, a logic frame): one AFAD a drop, when the
                              // host's helicopter lets its container go
    "ammo_ballistics.cpp",    // IFFZ: on a press or after kRefreshMs from AmmoBallisticsTick
    "barrage.cpp",
    "blackhole.cpp",          // as ultimate.cpp: start / end once a show, a keep every kKeepMs (GetTickCount64)
    "combined_arms.cpp",      // Module tick + plugin_net pump; host roster broadcasts paced by 500 ms wall clock.
    "floatgun.cpp",
    "gravity_net.cpp",
    "player_vehicle.cpp",
    "runeblade.cpp",          // both from AssultSoldier's frame slot 5 (chained, an object stage: per tick only)
    "runeblade_melee.cpp",
    "streamworld.cpp",        // StreamWorldTick (module tick kAfterHudPublish): a host-numbered dig an event, the hash round
                              // every TerrainDestructHashSeconds (GetTickCount64); replies in Receive
    "support_arrival.cpp",    // From the support tick's withdrawal (support_dispatch.cpp WithdrawGround, module tick): one
                              // ARRV a drill transport, when the host starts its bore down
    "support_points.cpp",
    "terrain_destruct.cpp",   // TerrainDestructTick (module tick kAfterHudPublish): an event a host blast dug, the hash
                              // round every TerrainDestructHashSeconds (GetTickCount64)
    "ultimate.cpp",
    "vehicler_logistics.cpp", // VehiclerLogisticsTick (the module tick, a logic frame), state paced by kStateGapMs /
                              // kStateKeepMs, and from the plugin_net pump (Receive, Joined) and zw_vehicle_dispatch's
                              // transaction (the support tick)
    "voxel_runtime.cpp",      // VoxelBuildingsTick (the same module tick as voxel_world.cpp): a guest's word that it has no
                              // voxel buildings, once a second (GetTickCount64) while the host still has them on
    "voxel_world.cpp",        // VoxelBuildingsTick (module tick kAfterHudPublish): the host's switch once a second, the
                              // ledger's events, hashes and poses by voxel_net.h's seconds (GetTickCount64)
    "zw_ringgun.cpp",         // ZwRingGunTick from ZwVehicleGearTick (module tick kAfterHudPublish, SharedFrameTick: once a
                              // logic frame); a shot a zwring::Fire clock step (kInterval logic frames) held
];

const PUMPERS: &[&str] = &["command_net.cpp", "support_dispatch.cpp", "support_net.cpp"];

/// The ones without a note: vehicle input / object update hooks.
const NATIVE_SENDERS: &[&str] = &[
    "andryusha.cpp", "dreadnought_turrets.inc", "drill_net.cpp", "edf41mother.cpp", "edf41mother401.cpp", "edf41robo.cpp",
    "payload.cpp", "proteus_net.cpp", "sazabi_net.cpp", "seat_turret.cpp",
    "mech_jump.cpp",          // MechJumpFrame (vehicle stage kAfterStockInput): one MCJP on a press's rising edge
    "aura.cpp",               // DomeFrame (the Tortuga's dome total, from AuraVehicleFrame): paced by vshield::DomeSendDue
    "vehicle_shield.cpp",     // VehicleShieldFrame (vehicle stage kFrame): paced by vshield::SendDue (kSendMinMs, kHeartbeatMs)
    "edf41ai.cpp",            // BaseUpdateHook (the Hector's own update, a logic frame): one SWHY a kSwaySendEvery updates at
                              // most, only while this machine's hits added something
    "ammo_ballistics.cpp",    // SendVehicleFuze, only from payload.cpp PayloadFrame (vehicle stage kFrame): one AMFZ a fuze key
                              // press (AmmoCycleWeapon*Fuze), else paced by ammo_net::Due (kRefreshMs)
    "close_combat.cpp",       // SendPose, from WalkerInput / WalkerFrame (vehicle stages): one BRWL cue a swing begun (Walker::swung)
                              // and one a swing that lands (Sequence::Impact, Walker::seenHit)
];

pub fn run(r: &Repo) -> Res {
    let mut src: Vec<(String, Rc<Src>)> = Vec::new();
    for rel in r.list("src", SOURCES, false)? {
        let text = r.src(&rel)?;
        src.push((base(&rel).to_string(), text));
    }
    let get = |name: &str| src.iter().find(|(n, _)| n == name).map(|(_, s)| s.clone()).ok_or(format!("src/{name} is gone"));
    let files = |test: &dyn Fn(&str, &str) -> bool| -> Vec<&str> { src.iter().filter(|(n, s)| test(n, &s.code)).map(|(n, _)| n.as_str()).collect() };

    // --- 1. The gate's network guards (src/frame_rate.cpp) ---
    let fr_src = get("frame_rate.cpp")?;
    let fr = fr_src.code.as_str();
    r.need(re!(r"\bkSteamCall=0x705633\b").is_match(fr), "kSteamCall is 0x705633 (SteamAPI_RunCallbacks)")?;
    r.need(re!(r"\bkNetCall=0x705693\b").is_match(fr) && re!(r"\bkNet=0x788460\b").is_match(fr), "kNetCall 0x705693 calls 0x788460")?;
    r.need(re!(r"\bkEosCall=0x7056AE\b").is_match(fr) && re!(r"\bkEos=0x12ADB30\b").is_match(fr), "kEosCall 0x7056AE calls 0x12ADB30 (EOS_Platform_Tick)")?;
    let guards = fr_src.body_re(re!(r"int InstallGuards\(\) noexcept \{"));
    r.need(!guards.is_empty(), "InstallGuards found")?;
    r.need(guards.contains("RedirectImportCall(image+kSteamCall,kSteamSig,reinterpret_cast<void*>(&SteamGuard)"), "the Steam callbacks call goes through SteamGuard")?;
    r.need(guards.contains("RedirectCall(image+kNetCall,image+kNet,reinterpret_cast<void*>(&NetGuard)"), "0x705693 goes through NetGuard")?;
    r.need(guards.contains("RedirectCall(image+kEosCall,image+kEos,reinterpret_cast<void*>(&EosGuard)"), "0x7056AE goes through EosGuard")?;
    r.need(re!(r"\+\+done|done\+=").find_iter(guards).count() == 8, "InstallGuards counts 8 guards")?;
    r.need(fr.contains("constexpr int kGuards=8;"), "kGuards is 8")?;
    for (name, head) in [("SteamGuard", re!(r"void SteamGuard\(\) noexcept\s*\{")), ("NetGuard", re!(r"void NetGuard\(void\* self\)\s*\{")),
                         ("EosGuard", re!(r"void EosGuard\(void\* self\)\s*\{"))] {
        r.need(fr_src.body_re(head).trim().starts_with("if(Steps())"), format!("{name} calls through only on a frame with ticks"))?;
    }
    r.need(fr.contains("bool Steps() noexcept { return !gateOn || finalTicks; }"), "Steps(): the gate off, or the frame's final tick count above 0")?;
    let install = fr_src.body_re(re!(r"void InstallFrameRate\(\) noexcept \{"));
    r.need(!install.is_empty(), "InstallFrameRate found")?;
    let miss = find(install, "if(guards!=kGuards || takes!=2 || !sync)");
    r.need(miss >= 0 && find(install, "gateOn=viewOn && InstallGate();") > miss, "the gate is tried only after every guard went in")?;
    r.need(re!(r"if\(guards!=kGuards \|\| takes!=2 \|\| !sync\) \{[^}]*return;\s*\}").is_match(install), "a missing guard returns before the gate")?;
    let set: Vec<&str> = re!(r"\bgateOn=[^;]*;").find_iter(fr).map(|m| m.as_str()).filter(|s| *s != "gateOn=false;").collect();
    r.need(set == ["gateOn=viewOn && InstallGate();"], "gateOn is set in one place (from InstallGate, with the view on)")?;
    let ig = fr_src.body_re(re!(r"bool InstallGate\(\) noexcept \{"));
    r.need(ig.contains("while(written<3 && edf::PatchCode(") && ig.contains("if(written<3) {"), "the gate's 3 writes are all or none")?;
    r.need(ig.contains("for(int i=written-1;i>=0;--i)back=edf::PatchCode("), "a failed gate write puts back the ones before it")?;
    r.need(find(ig, "SetFramePacingGate(") > find(ig, "if(written<3)"), "the pacing follows the gate only once it is in")?;
    r.need(ig.contains("&finalTicks"), "the final n (after the clamp and the [rdi+9] reset) is what the guards read")?;

    // --- 2. The pump: once per logic frame, GameFrame tick-locked ---
    let sn_src = get("support_net.cpp")?;
    let sn = sn_src.code.as_str();
    let pump = sn_src.body_re(re!(r"void RunSupportNetTick\(\) noexcept \{"));
    r.need(!pump.is_empty(), "RunSupportNetTick found")?;
    r.need(re!(r"\A\s*const ULONGLONG frame=GameFrame\(\);\s*if\(lastFrame==frame\)return;\s*lastFrame=frame;").is_match(pump),
           "RunSupportNetTick returns at once unless the logic frame moved (no GetTickCount64 dedupe)")?;
    r.need(pump.contains("api.poll("), "the extension poll is in RunSupportNetTick")?;   // EDF6Coop ABI 3 poll
    r.need(sn.matches("api.poll(").count() == 1, "the extension poll is nowhere else")?;
    r.need(re!(r"(?s)void SupportNetTick\(\) noexcept \{.*?__try \{RunSupportNetTick\(\);\}").is_match(sn), "SupportNetTick runs the pump through RunSupportNetTick")?;
    r.need(re!(r"\bRunSupportNetTick\(\)").find_iter(sn).count() == 2, "RunSupportNetTick is called from SupportNetTick only")?;
    for (n, s) in src.iter().filter(|(n, _)| !n.starts_with("plugin_net")) {
        let here = n == "support_net.cpp";
        let count = |what: &str| s.code.matches(what).count();
        r.need(count("plugin_net::Receive(") == 0 || here && count("plugin_net::Receive(") == 1 && pump.contains("plugin_net::Receive("),
               format!("plugin_net::Receive only inside RunSupportNetTick (src/{n})"))?;
        r.need(count("plugin_net::Update(") == 0 || here && count("plugin_net::Update(") == 1, format!("plugin_net::Update only in support_net.cpp (src/{n})"))?;
        r.need(count("plugin_net::RegisterChannel(") == 0 || here, format!("channels are registered by support_net.cpp only (src/{n})"))?;
    }
    r.need(sn_src.body_re(re!(r"void CommandContext\(ULONGLONG now\) noexcept \{")).contains("plugin_net::Update("), "plugin_net::Update is in CommandContext")?;

    let crew = get("crew.cpp")?;
    r.need(crew.code.contains("ULONGLONG GameFrame() noexcept { return frameClock.logical; }"), "GameFrame() only reads the clock (it observes nothing itself)")?;
    let seen = crew.body_re(re!(r"void SeeFrame\(const void\*\) noexcept \{"));
    let clock = r.text("common/edf/game_frame.h")?;
    r.need(seen.contains("gameframe::ReadStep(image,s)") && seen.contains("frameClock.Observe(s.system,s.scene,s.count)")
               && clock.contains("kSystemScene=0x68,kSystemStep=0xCE0;") && clock.contains("edf::At<std::uint32_t>(system,kSystemStep)"),
           "SeeFrame steps the clock by System+0xCE0 (written in the tick loops only), read by gameframe::ReadStep")?;
    let observers = files(&|_, t| t.contains("frameClock.Observe("));
    r.need(observers == ["crew.cpp"] && crew.code.matches("frameClock.Observe(").count() == 1, format!("the frame clock is observed by SeeFrame only: {observers:?}"))?;
    let see = files(&|n, t| !n.ends_with(".h") && not_after(re!(r"SeeFrame\("), t, qualified).iter().any(|m| !t[m.end()..].starts_with("const void*)")));
    known(r, &see, SEE_FRAME, "SeeFrame is called from tick hooks only (new caller: check its driver)")?;
    // The soldier pre-update observes the step through SupportActorFrame, before it reads the step.
    let map = get("map.cpp")?;
    let human = map.body_re(re!(r"\bbool\s+__fastcall\s+MapHumanFrame\s*\("));
    let observed = re!(r"\bSupportActorFrame\s*\(\s*human\s*\)\s*;").find(human);
    let read = re!(r"\bGameFrame\s*\(").find(human);
    r.need(matches!((observed, read), (Some(a), Some(b)) if a.end() <= b.start()),
           "map.cpp: MapHumanFrame observes the step (SupportActorFrame) before reading it")?;
    for (file, name, head) in [("crew.cpp", "SharedFrameTick", re!(r"void SharedFrameTick\(\) noexcept \{")),
                               ("support_dispatch.cpp", "SupportDispatchTick", re!(r"void SupportDispatchTick\(\) noexcept \{")),
                               ("pvp.cpp", "PvpFrame", re!(r"void PvpFrame\(\) noexcept \{"))] {
        r.need(re!(r"GameFrame\(\);?\s*\n?\s*if\(.*==\s*frame\)return;|if\(\w+==GameFrame\(\)\)return;").is_match(get(file)?.body_re(head)), format!("{name} runs once a logic frame"))?;
    }

    // --- 3. Who sends, who pumps ---
    let mut present = 0;
    for (n, s) in src.iter().filter(|(n, _)| PER_FRAME_FILES.contains(&n.as_str())) {
        present += 1;
        let hit = re!(concat!(r#"plugin_net::|#include "plugin_net\.h"|\bSupportNetTick\(|object_net::Send\(|edf41net::Send\(|"#,
                              r"\bSubmit(?:SupportRequest|MapCommand|PreparedSupportPlan)\(|\bMapCommandNetworkReady\(|",
                              r"\bSupport(?:StrikeAt|CallAt|CallUnpaidAt|CallComposedAt)\(|\bUltimateStart\(|\bBarrageStart\(|",
                              r"\bSupportPoints(?:KeepHeld|Refund)\(")).find(&s.code);
        r.need(hit.is_none(), format!("src/{n} (runs on every presented frame) neither sends nor pumps: {}", hit.map_or("", |m| m.as_str())))?;
    }
    r.need(present >= 15, "the per-frame files are where this guard looks")?;
    let senders = files(&|n, t| n != "plugin_net.cpp" && re!(r"plugin_net::(?:Send|Broadcast|SendHost)\(").is_match(t));
    known(r, &senders, PLUGIN_SENDERS, "plugin_net senders are the reviewed ones (check its driver)")?;
    known(r, PLUGIN_SENDERS, &senders, "every reviewed plugin_net sender still sends (gone: drop it)")?;
    let yard = files(&|_, t| re!(r"\byard\.Tick\(").is_match(t));
    let vr = get("voxel_runtime.cpp")?;
    r.need(yard == ["voxel_runtime.cpp"] && vr.body_re(re!(r"(?m)^void Tick\s*\(")).contains("yard.Tick(")
               && vr.body_re(re!(r"\bvoid VoxelBuildingsTick\s*\(")).contains("Tick(now)")
               && not_after(re!(r"Tick\(now\)"), &vr.code, |c| qualified(c) || c == '.' || c == '>').len() == 1,
           format!("the buildings' ledger is driven only by the voxel module tick: {yard:?}"))?;
    let ring = files(&|_, t| !not_after(re!(r"ZwRingGunTick\(\);"), t, qualified).is_empty());
    r.need(ring == ["zw_vehicle_gear.cpp"] && get("module_table.h")?.code.contains("{TP::kAfterHudPublish,Id::kZwVehicleGear,PROFILE_WRAPPED(Call,ZwVehicleGearTick)}"),
           format!("the V9 ring gun sends from the module tick only (ZwVehicleGearTick, SharedFrameTick): {ring:?}"))?;
    let pumpers = files(&|_, t| !not_after(re!(r"SupportNetTick\(\);"), t, qualified).is_empty());
    r.need(pumpers == PUMPERS, format!("SupportNetTick callers are the reviewed ones: {pumpers:?}"))?;
    // edf41net.cpp is the EDF4.1 kind itself (its Send over object_net::Send): its senders are the classes listed above
    let native = files(&|n, t| n != "edf41net.cpp" && re!(r"(?:object_net|edf41net)::Send\(").is_match(t));
    known(r, &native, NATIVE_SENDERS, "native object senders are the reviewed ones")?;
    // The same file composes poses for rendering. Keep the network send on the vehicle tick.
    let combat = get("close_combat.cpp")?;
    let pose = combat.body_re(re!(r"\bvoid\s+SendPose\s*\("));
    let draw = combat.body_re(re!(r"\bvoid\s+ComposeForDraw\s*\("));
    let input = crew.body_re(re!(r"\bvoid\s+__fastcall\s+InputHook\s*\("));
    let sends = re!(r"\b(?:object_net|edf41net)::Send\s*\(");
    r.need(sends.find_iter(&combat.mask).count() == 1 && sends.is_match(pose)
           && input.contains("closecombat::WalkerFrame(v)") && !draw.is_empty()
           && !re!(r"\b(?:SendPose|WalkerFrame|BargaFrame|NixFrame)\s*\(").is_match(draw),
           "close_combat.cpp: SendPose from the vehicle tick only, never ComposeForDraw")?;
    // An input pass can repeat within a frame (dt 0): elapsed stays 0 then, so it cannot say that a swing has just begun.
    let frame = combat.body_re(re!(r"\bvoid\s+WalkerFrame\s*\("));
    r.need(re!(r"if\s*\(\s*w\.swung\s*\)\s*\{\s*w\.swung\s*=\s*false\s*;").is_match(frame)
           && !re!(r"elapsed\s*==\s*0").is_match(frame)
           && re!(r"\bSendPose\s*\(").find_iter(&combat.mask).count() == 4,
           "close_combat.cpp: a swing's start is told once (Walker::swung), not while elapsed is 0")?;

    // --- 4. Periodic traffic is paced by time or by logic frames, not by calls ---
    let pn = get("plugin_net.cpp")?;
    // No roster any more (net-6, #390): joins are told when the room's peers change (peers.Joins), not every call.
    r.need(!pn.code.contains("rosterSum") && !pn.code.contains("kRosterGapMs"), "plugin_net sends no periodic roster (net-6)")?;
    // The frame itself is plugin_net_logic.h Stack::Update (plugin_net.cpp Update forwards to it, 2026-12-14): the joins
    // per peer session (Peers::Joins), each channel's update once.
    let pnl = get("plugin_net_logic.h")?;
    r.need(pnl.code.contains("peers_.Joins(registry_,up ? c.peerCount : 0,sessionOf,"), "joins are told through peers.Joins")?;
    r.need(pnl.code.contains("for(std::size_t i=0;i<registry_.Count();++i)if(registry_.At(i).update)registry_.At(i).update(c,now);"),
           "each channel's update runs once a plugin_net::Update")?;
    let ec = get("enemy_control_net.cpp")?;
    r.need(ec.code.contains("constexpr std::uint64_t kSampleFrames=2;"), "enemy control samples every 2 logic frames")?;
    r.need(re!(r"GameFrame\(\)-sample(?:->|\.)(?:lastFrame|sentFrame)>=kSampleFrames").find_iter(&ec.code).count() >= 2,
           "enemy control pacing reads GameFrame, not a call count")?;
    r.need(get("enemy_control.cpp")?.body_re(re!(r"void EnemyControlFrame\(\) noexcept \{")).contains("if(s.frame==GameFrame())continue;"),
           "the enemy control input is sent from EnemyControlFrame once a logic frame")
}

fn known(r: &Repo, have: &[&str], list: &[&str], why: &str) -> Res {
    let new: Vec<&&str> = have.iter().filter(|n| !list.contains(n)).collect();
    r.need(new.is_empty(), format!("{why}: {new:?}"))
}
