//! The objects' identity on the wire. A stock (AngelScript) mission registers every object, the players too, under its
//! script thread's own count (1D94C0): the enemies' and the NPCs' NetIds agree between the room's machines, a player's
//! does not (2026-10-31: the guests dropped the host's vehicle syncs, barrages, plans). What it holds in place:
//!   - every channel names a player by its reference (net_object_ref.h: its mission slot, net_object_resolve.h
//!     EncodeNetRef / command_identity.h PlayerRequesterOf), never by ReadNativeObjectId of the player;
//!   - a channel's targets (a Q mark's, a grab's, a map command's focus, a controlled enemy's attack) are references too
//!     (EncodeNetRef: a player by its slot), never a bare ReadNativeObjectId, and are found by ResolveNetRef(s);
//!   - the resolvers find a player by that slot alone (net_object_resolve.cpp), the older ones are thin over them;
//!   - no protocol checks a caller / target / requester as a native ID (CanonicalId, wire Id): a player's reference has
//!     its tag at bytes 20..23, where a NetId is zero;
//!   - the ultimate's and the barrage's caller is the reference taken when it started (never a live-only
//!     PlayerRequesterOf of the caller), checked on receipt by SenderOwns (found here or not);
//!   - every file that reads a NetId (ReadNativeObjectId) is listed with what it names (never a player: an NPC, a
//!     vehicle, the native registry's record), and a 32-byte wire field is never checked as a NetId's form (bytes 20..23
//!     zero) in the protocols and the controlled enemies' code, where a player's reference has its tag;
//!   - a reference names an object, whether it is found is the receiver's (EncodeNetRef asks no "not deleted"), a player
//!     is matched by its slot alone (never by NetId in the walk), and an absent player is an empty actor to the
//!     projectile streams, not a pending one;
//!   - the room protocol and the channels' versions moved with it, so an older build is left out (CLAUDE.md: no
//!     compatibility with older builds).
use crate::{re, repo::{base, find, Repo, Res}};

pub const READS: &[&str] = &["src/*", "autoturret/*"];

/// The senders: each sends its own player by its reference.
const SENDERS: &[&str] = &[
    "src/player_vehicle.cpp",
    "src/barrage.cpp",
    "src/ultimate.cpp",
    "src/qmark.cpp",
    "src/floatgun.cpp",
    "src/gravity_net.cpp",
    "src/command_net.cpp",
    "src/enemy_control.cpp",
    "src/support_dispatch.cpp",
    "src/support_net.cpp",
    "src/pvp_support.cpp",
];
/// The channels that send a target (any object, a player too): no ReadNativeObjectId in them, every object by EncodeNetRef.
const TARGET_SENDERS: &[&str] = &[
    "src/qmark.cpp",
    "src/gravity_net.cpp",
    "src/command_net.cpp",
    "src/ultimate.cpp",
    "src/barrage.cpp",
    "src/enemy_control_action_native.cpp",
    "src/enemy_control_target.cpp",
];
/// Every file that reads a NetId (file: what it names). None is a player: a player is named by EncodeNetRef alone.
const NETID_READERS: &[(&str, &str)] = &[
    ("src/support_soldier.cpp", "the reader itself (ReadNativeObjectId)"),
    ("src/support_soldier.h", "the reader itself (ReadNativeObjectId)"),
    ("src/net_object_resolve.cpp", "the resolver: an NPC by its NetId; a player soldier never (PlayerSoldier before it)"),
    ("src/floatgun.cpp", "a drop's colonist (an enemy NPC) by its NetId: FGUN's drop `who` (ValidNative on the wire)"),
    ("src/enemy_control_projectile_native.cpp", "ReadNativeActorId checks the native registry's (75C910) record of a NetId"),
    ("src/enemy_control.cpp", "the controlled enemy (an NPC: the lease target, its candidate ID); the owner by PlayerRequesterOf"),
    ("src/enemy_control_net.cpp", "the lease's controlled enemy (an NPC) against its NetId"),
    ("src/enemy_control_timeship_pods_net.cpp", "the TimeShip's pod bodies (enemy NPCs)"),
    ("src/jet_carrier.cpp", "the plugin's carrier jets (NPC-driven vehicles) and their drones' parent"),
    ("src/jet_spawn.cpp", "a support drone's parent carrier (an NPC-driven vehicle)"),
    ("src/npcai.cpp", "a remote NPC squad's top NPC (IsAnyPlayer excluded before it)"),
    ("src/subcarrier.cpp", "the submarine carrier and its children (NPC vehicles)"),
    ("src/support_dispatch.cpp", "a carrier support's parent vehicle"),
    ("src/support_source.cpp", "a support source's vehicle (its key)"),
    ("src/mission_crew_support.cpp", "a crew vehicle's NetId; the host's own player only as a local anchor (LOCAL_ONLY)"),
];
/// A NetId's form (bytes 20..23 zero) checked on a 32-byte field: a player's reference fails it. Scanned in the protocols
/// and every controlled enemy's file; allowed only where the field is never a player (file: why).
const NETID_FORM_OK: &[(&str, &str)] = &[
    ("src/command_protocol.cpp", "CanonicalId: a map command's unit (an NPC; ValidNative for the request's units)"),
    ("src/support_protocol.cpp", "an existing vehicle unit's NetId (a vehicle, never a player)"),
];
/// The receivers: what they are sent is found by ResolveNetRef(s).
const RESOLVERS: &[&str] = &[
    "src/qmark.cpp",
    "src/gravity_net.cpp",
    "src/ultimate.cpp",
    "src/barrage.cpp",
    "src/player_vehicle.cpp",
    "src/enemy_control_projectile_native.cpp",
    "src/command_identity.cpp",
    "src/enemy_control_target.cpp",
];
/// Protocols / codecs: no player-bearing field read or checked as a native ID.
const PROTOCOLS: &[&str] = &[
    "src/qmark_protocol.cpp",
    "src/gravity_net_protocol.cpp",
    "src/ultimate_net_protocol.h",
    "src/barrage_net_protocol.h",
    "src/player_vehicle_logic.h",
    "src/command_protocol.cpp",
    "src/enemy_control_protocol.h",
    "src/support_protocol.cpp",
    "src/enemy_control_deiroi_net_codec.h",
    "src/enemy_control_net_input.h",
    "src/enemy_control_logic.cpp",
];
/// A player's NetId read where it never leaves the machine (file: why).
const LOCAL_ONLY: &[(&str, &str)] = &[
    ("src/mission_crew_support.cpp", "the host checks its own player is registered before a crew transaction"),
];
/// The wire versions that moved with the references: at least these.
const VERSIONS: &[(&str, &str, u32)] = &[
    ("src/mod_room.h", "kAllForcesRoomProtocol=", 20),
    ("src/command_protocol.h", "kVersion=", 10),
    ("src/player_vehicle_logic.h", "kVersion=", 4),
    ("src/barrage_net_protocol.h", "kVersion=", 5),
    ("src/ultimate_net_protocol.h", "kVersion=", 3),
    ("src/qmark_protocol.h", "kVersion=", 3),
    ("src/gravity_net_protocol.h", "kVersion=", 4),
    ("src/enemy_control_protocol.h", "kVersion=", 8),
    ("src/enemy_control_pose_codec.h", "kWireVersion=", 2),
    ("src/enemy_control_net_input.h", "kInputVersion=", 4),
    ("src/enemy_control_deiroi_net_codec.h", "kVersion=", 2),
    ("src/enemy_control_monster_net_codec.h", "kVersion=", 2),
    ("src/enemy_control_action_native.cpp", "kRootVersion=", 2),
];

fn listed(table: &[(&str, &str)], rel: &str) -> bool {
    table.iter().any(|(f, _)| *f == rel)
}

/// Loops / tests over bytes 20..23 of a field, one name through the whole of it.
fn netid_forms(code: &str) -> Vec<&str> {
    let one_name = |re: &regex::Regex| -> Vec<(usize, usize)> {
        re.captures_iter(code).filter(|c| c[1] == c[2]).map(|c| c.get(0).unwrap()).map(|m| (m.start(), m.end())).collect()
    };
    let mut at = one_name(re!(r"for\s*\(\s*(?:unsigned|int|std::size_t|auto)?\s*(\w+)\s*=\s*20\s*;\s*(\w+)\s*<\s*24"));
    at.extend(one_name(re!(r"\b(\w+)\s*>=\s*20\s*&&\s*(\w+)\s*<\s*24")));
    at.into_iter().map(|(a, b)| &code[a..b]).collect()
}

pub fn run(r: &Repo) -> Res {
    for rel in SENDERS {
        let src = r.src(rel)?;
        r.expect(src.code.contains("PlayerRequesterOf(") || src.code.contains("EncodeNetRef("), format!("{rel}: no player sent by its reference (EncodeNetRef / PlayerRequesterOf)"));
    }
    r.expect(r.src("src/support_net.cpp")?.code.contains("netref::MakePlayer("), "src/support_net.cpp: a plan's requester is not made from the player's mission slot");
    r.expect(!r.exists("src/player_requester.h")?, "src/player_requester.h: the old requester layout is back (net_object_ref.h replaced it)");
    let layout = r.src("src/net_object_ref.h")?;
    r.expect(layout.code.contains("kTagAt=20") && layout.code.contains("kPlayerTag=0x52504641u"),
             "src/net_object_ref.h: a player's tag is not at bytes 20..23 (where a native NetId is always zero)");
    for rel in TARGET_SENDERS {
        let src = r.src(rel)?;
        r.expect(!src.code.contains("ReadNativeObjectId("), format!("{rel}: a target read by ReadNativeObjectId: send it by EncodeNetRef (a player is its slot)"));
        r.expect(src.code.contains("EncodeNetRef("), format!("{rel}: no object sent by EncodeNetRef"));
    }
    // PVEH sends the player's decision and variant, not a target object. Bind it to
    // the requesting soldier and verify the resolving peer owns that same player.
    let pveh = r.src("src/player_vehicle.cpp")?;
    r.expect(["PlayerRequesterOf(who,p.requester)", "engine.Decide(p.requester,", "ResolveNetRef(m.requester,NetLife::present,&who) && SenderOwns(who,puid)"]
                 .iter().all(|w| pveh.code.contains(w)),
             "src/player_vehicle.cpp: vehicle decision must use the requesting player reference and verify its sender");

    let mut readers = Vec::new();
    for folder in ["src", "autoturret"] {
        for rel in r.list(folder, &[".cpp", ".h"], false)? {
            let src = r.src(&rel)?;
            if !listed(LOCAL_ONLY, &rel) {
                for m in re!(r"ReadNativeObjectId\(\s*(?:PlayerHuman\(\)|me|human|who|by|caller|s\.by|static_cast<const unsigned char\*>\(\s*(?:requester|actor|owner|ownerPlayer)\.obj\s*\))\s*,").find_iter(&src.code) {
                    r.expect(false, format!("{rel}: a player's NetId read ({}...): name it by EncodeNetRef", m.as_str()));
                }
            }
            if src.code.contains("ReadNativeObjectId(") {
                r.expect(listed(NETID_READERS, &rel), format!("{rel}: reads a NetId (ReadNativeObjectId) unlisted: a player or a target goes by EncodeNetRef; \
                                                               an NPC-only read is listed in NETID_READERS with what it names"));
                readers.push(rel.clone());
            }
            if (PROTOCOLS.contains(&rel.as_str()) || base(&rel).starts_with("enemy_control")) && !listed(NETID_FORM_OK, &rel) {
                for form in netid_forms(&src.code) {
                    r.expect(false, format!("{rel}: a field checked as a NetId's form ({form}): a player's reference has its tag there; check it with netref::Valid"));
                }
            }
        }
    }
    for (rel, what) in NETID_READERS {
        r.expect(readers.iter().any(|f| f == rel), format!("{rel}: listed as a NetId reader ({what}) but reads none: drop it from NETID_READERS"));
    }
    for (rel, _) in NETID_FORM_OK {
        r.expect(!netid_forms(&r.src(rel)?.code).is_empty(), format!("{rel}: listed in NETID_FORM_OK but checks no NetId's form: drop it"));
    }
    for rel in RESOLVERS {
        r.expect(re!(r"\bResolveNetRefs?\(").is_match(&r.src(rel)?.code), format!("{rel}: what it is sent is not found by ResolveNetRef(s)"));
    }
    for rel in PROTOCOLS {
        for m in re!(r"CanonicalId\(\s*(?:m|r|g|s)\.(?:caller|target|marker|grabber|requester|who|focus|spec\.requesterPlayer)\b|\.Id\(\s*(?:m|g|s)\.(?:caller|target|marker|grabber|requester|who)\b|\bIdOk\(\s*s\.(?:marker|target)\b")
            .find_iter(&r.src(rel)?.code) {
            r.expect(false, format!("{rel}: a player-bearing field read or checked as a native ID ({}): wire Ref / netref", m.as_str()));
        }
    }
    for rel in ["src/ultimate.cpp", "src/barrage.cpp"] {
        let src = r.src(rel)?;
        r.expect(!re!(r"PlayerRequesterOf\(\s*(?:s\.by|caller)\b").is_match(&src.code), format!("{rel}: the caller sent only while alive (PlayerRequesterOf): send the reference taken at its start"));
        r.expect(src.code.contains("SenderOwns("), format!("{rel}: the caller not checked by SenderOwns (a fallen or absent caller's messages dropped)"));
    }
    r.expect(r.src("src/ultimate.cpp")?.code.contains("s.callerRef"), "src/ultimate.cpp: the show does not keep its caller's reference from its start");

    let resolver = r.src("src/command_identity.cpp")?;
    r.expect(!resolver.code.contains("ReadNativeObjectId("), "src/command_identity.cpp: the older resolvers read NetIds themselves (they are thin over ResolveNetRefs)");
    r.expect(resolver.code.contains("netref::IsPlayer(requester)"), "src/command_identity.cpp: the command resolver does not take its requester as a player's reference");
    r.expect(resolver.code.contains("netref::IsPlayer(marker)"), "src/command_identity.cpp: the mark resolver does not take its marker as a player's reference");
    let walk = r.src("src/net_object_resolve.cpp")?;
    r.expect(walk.body("NetResolved Result(").contains("s.slot!=q.slot"), "src/net_object_resolve.cpp: a player is not found by its slot");
    let visit = walk.body("void __fastcall Visit(");
    let soldier = find(visit, "PlayerSoldier(object)");
    r.expect(0 <= soldier && soldier < find(visit, "ReadNativeObjectId(object,id)"), "src/net_object_resolve.cpp: the walk matches a player soldier by its NetId (a player only by its slot)");
    let encode = walk.body("bool EncodeNetRef(const ObjRef& who");
    r.expect(encode.contains("Named(object,&ref)") && !encode.contains("Present(") && !encode.contains("0x18"),
             "src/net_object_resolve.cpp: EncodeNetRef asks more than what the object is called (deleted / dead is the receiver's NetLife)");
    let projectile = r.src("src/enemy_control_projectile_native.cpp")?;
    let actor = projectile.body("bool ResolveActor(");
    r.expect(actor.contains("found.ambiguous") && actor.contains("if(!found.found)return true;"),
             "src/enemy_control_projectile_native.cpp ResolveActor: a player not here must be an empty actor (only two of its slot fail)");
    let control = r.src("src/enemy_control.cpp")?;
    let lock = control.body("bool EnemyControlWeaponLockIdentity(");
    r.expect(lock.contains("EncodeNetRef(focus.actor") && !lock.contains("ReadNativeObjectId("), "src/enemy_control.cpp EnemyControlWeaponLockIdentity: the Deiroi entity shot's target is not its reference");
    let target = r.src("src/enemy_control_target.cpp")?;
    r.expect(target.code.contains("ResolveNetRef(id,NetLife::live") && target.code.contains("StillNetRef(id,NetLife::live"),
             "src/enemy_control_target.cpp: a focus reference is not found live and rechecked (ResolveNetRef / StillNetRef)");
    let barrage = r.src("src/barrage.cpp")?;
    let receive = barrage.body("bool ReceiveBarrageNetwork(");
    r.expect(receive.contains("m.team") && receive.contains("PlayerHuman()"), "src/barrage.cpp: a barrage whose caller is not here neither warns nor fires from a stand-in of its side");

    // This machine's player is what the soldier is (soldier_identity.h LocalPlayerSoldier: any local pad, offline split
    // screen's second too), never "the camera's player" (PlayerHuman: null before the first camera step, the first camera's
    // only): a vehicle request's, a commander's leader, a Vehicler's start / delivery.
    r.expect(pveh.code.contains("p.local=LocalPlayerSoldier(who)"), "src/player_vehicle.cpp: a vehicle request is this machine's by the camera player, not LocalPlayerSoldier");
    let commander = r.src("src/commander.cpp")?;
    r.expect(!commander.body("void Activate(").contains("PlayerHuman(") && commander.code.contains("PlayerRequesterOf(human,offlinePlan.requester)"),
             "src/commander.cpp: an offline commander's leader is not the soldier that asked (its requester slot)");
    for rel in ["src/vehicler_start.cpp", "src/zw_vehicle_dispatch.cpp"] {
        r.expect(!re!(r"[!=]=\s*PlayerHuman\(\)").is_match(&r.src(rel)?.code), format!("{rel}: this machine's player told by PlayerHuman (the camera's): LocalPlayerSoldier"));
    }
    for (rel, name, least) in VERSIONS {
        let src = r.src(rel)?;
        let version = src.code.split_once(name).map(|(_, v)| &v[..v.find(|c: char| !c.is_ascii_digit()).unwrap_or(v.len())]);
        r.expect(version.and_then(|v| v.parse::<u32>().ok()).is_some_and(|v| v >= *least), format!("{rel}: {name} below {least} (an older build would still be spoken to)"));
    }
    Ok(())
}
