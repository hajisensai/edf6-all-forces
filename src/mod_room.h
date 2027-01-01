#pragma once
#include <cstdint>
namespace crew {
// Wire namespace is outside every vanilla/Coop SEARCH_TYPE range. The low byte
// preserves the room kind and Coop capacity family; protocol changes get a new prefix.
// The room protocol: every machine in a room runs the same wire protocols (PvP, support, room sync). A change any of
// them cannot read takes the next number: an older build then neither finds nor joins the room (its own namespace
// check), and this one refuses the older build's rooms. No compatibility with older builds (CLAUDE.md).
//   1: up to 2026-10-25;  2: the named PvP factions (pvp_protocol.h v3, team_native.h's 16 teams);
//   3 (2026-10-26): every support from the map's bar for pt (the support catalog with the strikes, support_call.h; the
//      barrages' BRGS channel; the support call weapons retired from the weapon table);
//   4 (2026-10-27): the support pt shared by a team, kept by the host (support_points_net.h: the SPTS channel).
//   5 (2026-10-30): the X-Morph infantry kind (SupportWeapon 14; an older build rejects the composed loadout), the
//      support channel's re-handshake keeping its transactions (support_protocol.cpp), the gunner seats' STUR channel.
//   6 (2026-10-31): every channel names a player by its mission slot (net_object_ref.h), not its NetId (a stock
//      mission numbers those per machine; the support wire keeps v2 for the version notice, its plans' requester changed
//      with PR #300): map commands v8, PVEH v2, BRGS v2, ULTS v2, QMRK v2, GRVT/FGUN v3, enemy control v5; the EDF4.1 /
//      EDF5 BVM seeds each player's NetId from its mission slot (edf5online.cpp, PR #299).
//   7 (2026-10-31): every object on the wire is its reference (net_object_ref.h): a player by its slot with the tag at
//      bytes 20..23 (the targets too: a teammate grabbed, a player marked or attacked), anything else by its NetId; an
//      ultimate's / barrage's caller sent fallen too: QMRK v3, GRVT/FGUN v4, ULTS v3, BRGS v3, map commands v9, PVEH v3,
//      enemy control v6 (its projectiles' targets and the Deiroi / monster codecs v2); the support wire keeps v2.
//   8 (2026-11-08): a support soldier carries the requesting player's weapon one tier below its own and a player's attack
//      coefficient (docs/plans/feature-npc-weapon-tier.md): a request carries the requester's weapons, a unit its own
//      (support_protocol.cpp, Unit::arms; the support wire keeps v2), every peer builds the soldier with it;
//      and the support deployment's strike jet, fighter, interceptor and multirole fly bodies of their own in the
//      model pack's Dreadnought models (jet_internal.h Body::sup*, marks 7061-7064; every machine makes its own copy of a
//      support aircraft from the plan, so an older build would make the stock-bomber one under another mark).
//   9 (2026-11-10), several changes in one step. A mission vehicle's crew (the host's player's weapons), a sea rescue's crew (the swimmer's) and the
//      X-Morph infantry (the Ranger's assault rifles) carry player weapons too (docs/plans/feature-npc-weapon-tier.md 2.4): a
//      crew plan's units carry arms an 8 would build as stock soldiers, an X-Morph arms word an 8 refuses (the support
//      wire keeps v2).
//      And the support vehicles' and aircraft's weapons deal a request's damage at the online story's weapon level
//      cap for the room's difficulty and mission (support_firepower.h, docs/plans/feature-npc-weapon-tier.md §4.1), not the
//      friend attack coefficient: every machine makes its own copy, so an older build's copies would hit by another rule.
//      And the map's DISMOUNT ALL carries its choice (all but the driver, some classes' riders: map commands
//      v10, mapcmd_logic.h DismountParamValid), and the squads following a player ride along with that player
//      (src/ride_along.h; the host runs the guests' squads): an older build in the room would refuse the order or leave
//      a guest's squad on foot.
//      And the support's gunship and paratroop plane fly the model pack's C-130s (jet_internal.h Body::c130Gunship,
//      mark 7065; Body::transportPlane, now mark 7066): an older build would make the bomber401 ones under other marks.
//  10 (2026-11-10): the support's air carrier and blast / doll drone carriers fly the model pack's Helicarrier (jet_internal.h
//      Body::supCarrier / supBlastCarrier / supDollCarrier, marks 7067-7069): an older build would make the V508 ones under
//      the requested twins' marks 7005 / 7009 / 7010.
//      And the Andryusha's fuse switch goes to the vehicle's copies (andryusha_net.h 'AFUZ' on tag 15): every
//      machine writes the rider's fuse into its copy of the launcher, so its carriers burst and split alike. An older
//      build ignores the block (seat_net.h) and keeps its copy's impact fuse: its bomblets would fall elsewhere.
//  11 (2026-11-21): underground an infantry call comes in a drill transport (support_spawn.h kSupportDrillTransport,
//      resource 0x20100; docs/re/insertion-re.md §5): an older build's Validate refuses an infantry plan that has a hull, so
//      the transaction would fail with no reason anyone sees.
//  12 (2026-11-21): every member's own support loadout applies to the supports that member calls (member_config.h): every
//      member publishes it in the room (EDF6X_VCCFG, room_sync_logic.h; the host's file list EDF6X_VCVARIANTS and the
//      pack marker EDF6X_VCPACKS are gone), every machine generates every member's files, and the host plans a member's
//      request with that member's loadout (support_dispatch.cpp PlanForRequester). An older build would neither publish
//      its loadout (its calls would come with the defaults) nor generate the others' files (stock where a plan wants them).
//  13 (2026-11-21): commander mode adds a catalog and host settings field. Older builds cannot negotiate it.
//  14 (2026-11-21): custom mechs add a vehicle body to PVEH v4. Every member must use the same channel version.
//  15 (2026-11-21): host settings v3 synchronizes scope spread and support wire v3 carries both Fencer hands.
//  16 (2026-11-24): every member needs EDF6Coop 2.8.0 (batch poll, recoverable overflow) and sends enemy-control and
//      gravity states by logic frame; a 15 build would sit in the room on an EDF6Coop whose overflow ends its networking.
//  17 (2026-11-24): net-6, the per-feature compatibility layer removed: no extension bits in the support handshake
//      (kExtVariants alone, runtime state), no plugin_net roster / PeerHas, no command protocol negotiation (v10 only),
//      no "older build" notices. Every channel sends to every peer: a 16 would be sent what it cannot read.
//      Same number, net-9: enemy-control protocol 8 / pose wire 2 (each pose sample carries the host's frame and
//      measured motion; the guest interpolates it per logic frame).
//      Same number, net-5: every member needs EDF6Coop 2.9.0 (extension ABI 2, coop_attr.h kRoomCoop*); the per-frame
//      states (enemy-control pose, gravity hold / flight, ultimate keep) go as state messages (plugin_net.h SendState).
//  18 (2026-11-24): host settings v4 carries the preload set (host_settings_logic.h n= / p=): every member preloads the
//      host's room set of the plugin's content instead of all of it, so an older build (which preloads everything but
//      never says what it needs) would leave the host's set without its calls' bodies on the other machines.
//  21: Zenith's aircraft and split missile assets changed together.
//  22 (2026-11-26): a registered jet's engine lever goes to every peer (jet_lever_net.h AFJL, state stream jetLever): the
//      other machines' engine sound, afterburner and exhaust read it instead of guessing from its speed. An older build
//      would neither send it (its jets silent elsewhere: no guess any more) nor read it.
//  23 (2026-11-26): a flown call's request carries its way in (sortie_plan.h RunSpec's heading-only form, the map's G /
//      the caller's facing): an older build rejects that message (its RunValid wants half 0 with no heading). The aura
//      trucks (aura.h AFAU, state stream auraVehicles): the host decides which auras stand and every machine applies
//      them; an older build would neither send nor read them.
//  24 (2026-11-27): a jet sortie flies the pylons configured for its airframe (support_dispatch.cpp HullOf: the dive's,
//      carpet's and hit and run's STRIKE, the missile pass's MULTIROLE, the wolf pack's FIGHTER), a plan unit's variant
//      named under that catalog's body; a ground run's line is at least what its jets need to let every ground store go
//      (sortie_plan.h RunLeast), lengthened by the host. An older build would read such a sortie's variant as none (no
//      body under its own key) and fly it stock, its line where the host's is not.
//  25 (2026-11-27): the sorties are their airframes' 「·出击」 (tools/calls.py FLOWN): the catalog reordered so each sits
//      beside its airframe's guard / follow, the carpet, pop-up, missile hunter and hammer sorties retired (their rows kept
//      as placeholders), no second waves, SortiePass renumbered (jet.h). An older build would read another catalog id and
//      pass under each entry.
//  26 (2026-11-27): the map command card trimmed (command protocol v12: FAST MOVE / SMOKE retired, BOARD's vehicle in
//      the request's focus). An older build would send orders the host refuses and board another vehicle.
//  27 (2026-11-28): the TU-1600 became the Arsenal Bird (docs/feedback/feedback-2026-11-28-arsenal-bird.md): the catalog gained its
//      drone mode's guard / follow (tools/calls.py ARSENAL_BIRD / _F, JetRole::arsenalCarrier, mark 7071) before its sortie,
//      so every entry after them moved by two, and a gun drone is its carrier's (jet_spawn.cpp DroneBody: the Arsenal
//      Bird's resolve to the M101, mark 7072). An older build would read another catalog id and make the gun drone a
//      carrier launches in the stock drone body.
//  28 (2026-11-28): the Arsenal Bird in one airframe: the sortie call 7808 is gone (the catalog lost one entry, every entry
//      after it moved up by one), JetRole::salvo / Body::salvoInterceptor are deleted (the later body indexes and preload
//      bits moved up); the carrier carries its own vertical-launch missiles, is a kind of its own (jet_internal.h
//      Role::arsenal: its CarrierSpec's twelve drone places in pairs, eighty launches) and every carrier's drone table
//      has twelve places (kCarrierDrones; the support drone transaction's slot). An older build would read another
//      catalog id and another body index, and refuse the Arsenal Bird's places past six.
//  29 (2026-11-28): the two new soldier classes (docs/plans/plan-2026-11-28-new-classes-impl.md: 4 Vehicler, 5 Rune Blade)
//      travel as themselves in every member's MissionSync record (0x78E9A0 packs GameStatus+0x6E90 as an int, 0x78D0E0
//      forwards and 0x790600 unpacks it unchecked; docs/re/newclass/online.md). Every machine builds them from its own
//      SoldierInit 4 / 5, its factories and its name-tag table: an older build has none of them and would read the
//      record's class past the game's four. And every member needs EDF6Coop 2.10.0 (coop_attr.h kRoomCoop*), whose
//      loadout guard and armor copy know six classes.
//  30 (2026-11-28): the new classes as support soldiers (support_call.h SupportWeapon::zwVehicler / zwRuneBlade, 17
//      kinds): the room loadout packs 5 bits a soldier (it was 4) and the preload set's words moved (preload_set_logic.h
//      soldier0+16, zwVehicle0=96). An older build would read every packed loadout and preload word wrong.
//  31 (2026-11-28): 准备 in the room (docs/plans/plan-2026-11-28-armory-redesign.md 阶段 5): every member publishes EDF6X_VCRDY
//      (room_sync_logic.h kKeyArmed) and the host's start waits for every guest's. An older build publishes none: its
//      guest would hold every start of the room for good.
//  32 (2026-11-28): the black hole call (src/blackhole.cpp): the map's strikes gained it after the ultimate (calls.STRIKES,
//      catalog id after the airdrops), its show travels on the channel BHOL (blackhole_net_protocol.h) and its keeps as
//      StateStream::blackholeKeep. An older build would read the black hole's catalog id as nothing and play no show.
//      Its pulls move corpses and vehicles too: GRVT / FGUN version 5 (gravity_net_protocol.h), a radial's mask byte;
//      an older build would pull the enemies alone.
//  33 (2026-11-29): the DN jets' guard and follow calls gone (tools/calls.py: each of the four is one sortie under its own
//      key, the old follow rows and SORTIE_DIVE / MISSILE_PASS / WOLFPACK retired): the catalog lost 7 entries before the
//      carrier, so every flown call after them has another index, and a gun run is always flown on its line (Plan: an
//      unmarked one gets the line its route comes in on). An older build would read every catalog id wrong.
//  34 (2026-11-29): the preset share (preset_share_room.h): a member's 分享方案码 is its member attribute EDF6X_VCSHARE
//      (preset_share.h RoomValue, the code EDF6P1-), read by every other member's 整备 for 收下房间分享的方案. An older
//      build reads no such key: its player would never see a teammate's share.
//  35 (2026-11-29): three changes in one step. (a) the host-settings word's feature bit 2048 (kFeatPreloadSet) retired
//      (host_settings_logic.h): the room's preload set needs no bit of its own (this protocol keeps every member on one
//      build); (b) a pylon weighs its rounds and the rails / racks / pods they hang on (support_loadout.h LoadoutMassKg =
//      store_burden.h HolderLoad, the jet's own weight in flight; the user: 「算挂架，和载具统一」), against the same 40 %
//      budget: LoadoutOfVariant refuses a peer's / the host list's variant over it; (c) the room's mission pack switch
//      (room_pack_logic.h): every member's host-settings word is v6 (k=, its installed mission packs), the host's in-room
//      pack list offers only a pack every member takes, and a guest whose room follows one it does not take leaves the
//      room. A build of 34 still publishes bit 2048, accepts a loadout this one refuses, and writes a v5 word (no k=,
//      read as no word): it would be named as lacking the preload set, fly a loaded jet stock, and skip the pack checks.
// 36 (2026-11-29): the terrain destruction channel (terrain_destruct.cpp, terrain_destruct_net.h, magic TDIG v2: the
//      host's craters numbered per piece, a joining guest's catch-up, the host's hash rounds and a differing guest's
//      piece grid). A build of 35 neither sends nor reads it: its ground would stay whole where the host's is dug.
// 37 (2026-11-30): TDIG v4 (a guest's hello at its mission start naming the run it left, which it never takes again,
//      hash rounds of no row carrying the run: a retry of the same map no longer keeps the last run's craters on a
//      guest, whichever of host and guest starts first), the guest digs by its host's events whatever its
//      own ini says, and the host-settings word v7 (g=, the member's terrain dig data: a guest whose data is not its
//      host's: no 准备 and the room left, room_pack.cpp). A build of 36 sends TDIG v2 (refused here) and writes a v6 word.
// 38 (2026-11-30): the ultimate's show without lasers and its burst running out fast first (ultimate_plan.h: the cannon
//      4 s, the rings from the impact on, BurstOut), the black hole's pull setting a velocity in to its core instead of
//      adding one (gravity_logic.h RadialVelocity), and the Arsenal Bird as a sortie (tools/calls.py
//      EDF6VC_CALL_ARSENAL_BIRD: one lap round the mark, then away; its follow call retired), so every flown call after
//      it has another catalog index, as in 33. A build of 37 replays the old ultimate timeline from the same ULTS message,
//      flings the pulled out past the core on its own machine, and reads the catalog ids after the Arsenal Bird wrong.
// 39 (2026-11-30): the host's terrain destruction gate (room_pack.cpp): every member's host-settings word carries its
//      room pack hook state (host_settings_logic.h kStateRoomDig, in f=), and the host digs only while every other
//      member's word has it and its g= is the host's. A build of 38 never sets the bit (its host would dig alone while a
//      guest without the hooks digs nothing, its guests would hold every host of 39 closed).
// 40 (2026-11-30): vehicle shields (vehicle_shield.cpp; pylib/vehicle_shields.py): the X-Morph advanced tank's and
//      the Tortuga's hits spend a shield before the hull, counted on the vehicle's damage owner and sent to the other
//      copies (object_net kind VSHD). A build of 39 lets every hit through to the hull on its own machine and shows no
//      shield for the owner it hears nothing from.
// 40 (2026-11-30): the container airdrop online (airdrop_protocol.h): every machine makes the container under its copy of
//      the registered transport helicopter and registers it by the identity derived from the helicopter's (the vehicle
//      it makes then registered alike on every machine), and the host tells its guests where it lets go (channel AFAD).
//      A build of 39 refuses the airdrop entry in a session and has no AFAD: a guest of it would answer the host's
//      transaction with no container, and never let one go.
// 40 (2026-11-30): the walking mechs' jump (mech_jump.cpp): the stock A|B|L3 press patched out and the press sent as
//      object kind 'MCJP' (tag 15) from the machine that presses to every copy. A build of 39 still jumps on B / L3 and
//      never replays its copies' jumps, so a host's NPC walker jumps on the host alone.
// 41 (2026-11-30): two additions in one step.
//      (a) the Air Raider support soldier (support_call.h SupportWeapon::airRaider, kind 17: its own Engineer body
//      EDF6VC_AIRRAIDER[_LEADER].SGO from tools/make_air_raider_npc.py), a commander Air Raider's NPC and a composition
//      panel row of its own (class 4). A build of 40 refuses kind 17 in every plan and list (count 17), so its guest would
//      refuse the host's commander transaction for an Air Raider and drop that row of a squad list.
//      (b) the Tortuga's shield dome (aura.cpp, vehicle_shield_logic.h Dome): friends within 32 m of it spend one
//      shared pool before their hulls, each machine counting what its own hits took and sending that running total to the
//      Tortuga's copies (object_net kind DOME). A build of 40 has no dome and no DOME: its hits never reach the pool, and
//      the pool of the others is never spent by its hits.
// 42 (2026-12-03): pre-join terrain destruction data admission (mod_room.cpp AF_TERRAIN, EDF6AF_RoomTerrainCompatible):
//      the host publishes its Mods\MAP\*.DESTRUCT fingerprint beside AF_PROFILE, and guests check it before JoinLobby,
//      refusing entry immediately if terrain data differs instead of waiting or kicking inside the room.
// 43: TDIG v5 replicates voxel layers and their partial damage. The building channel replicates detached parts and poses.
// 44: PVEH v6 counts dedicated equipment requests only. Older builds count stock vehicle containers in the same sequence.
// 45 (2026-12-08): the building channel BULD v2: a group sample carries the host's motion
//      (velocity, spin, acceleration, clearance to the floor) that its guests extrapolate and ease between samples, and
//      the host pushes its collapse effects (dust, screen shake) and its shatters (a falling group handed to the native
//      CrashModel at the host's pose) as they happen. A build of 44 sends BULD v1 (refused here) and would neither shake
//      nor raise the dust its host's collapses do; its guests would break the falling groups wherever their last pose was.
// 46 (2026-12-10): the air sweep (tools/calls.py SORTIE_PASSES airSweep, jet.h SortiePass 6): the DN fighter's and
//      interceptor's sorties (their stock stores all air-to-air) fight the flyers about the mark alone, no line drawn.
//      A build of 45 still asks the fighter's call for a ground run's line, which this host refuses (SupportGroundRun),
//      and would show its guests a gun run's / missile pass's route where the host flies a sweep.
// EDF6Coop reads both values from All Forces (EDF6AF_RoomPrefix / EDF6AF_RoomProfile) rather than keeping its own.
// 47: AFCD proximity audio and TDIG v6 terrain boundaries and surface response.
// 48 (2026-12-12): the support units' arrivals (support_arrival.h). A ground vehicle under open sky is paradropped: its
//      plan's hull made high over its crew's ground (support_arrival_logic.h IsDropPlan), which a build of 47 would make
//      in the air with its crew walking up to board it; every ground hull's crew is made seated in it (NpcSeatCrewNow
//      before its NetIds are registered); the drill transport's bore down is told by the host (ARRV v1). A build of 47
//      would neither seat, nor draw the canopies, nor take ARRV.
// 49 (2026-12-12, both changes required because both branches used 48): the support deployment's strike jet, fighter, interceptor and multirole fly real aircraft (the A-10,
//      J-20, MiG-31 and J-16: jet_internal.h Body::sup*, marks 7073-7076, EDF6VC_REALJET_SUPPORT_*.SGO), no longer the
//      Dreadnought fighters (7061-7064). Every machine makes its own copy of a support aircraft from the plan: a build of
//      47 would make a Dreadnought fighter under the old mark, where this one flies the real aircraft.
// 50: the applied plan hull's loadout determines a sortie's pass and whether a run line is valid.
// 51: range and PvP placements retain their IDs but use the real aircraft and their collision shapes.
//     A peer on 50 would also spawn the old gunship and could still equip the retired requests.
// 53: TDIG v8, depth depends on the placed collision field.
// 54 (2026-12-14): the units' own goals (npc_goal_logic.h) and their map marks (command protocol v13 Kind::goal); a build of
//     53 would neither run them nor decode the host's goals.
// 55 (2026-12-15): the support hello announces no capability bits (support_protocol.h: kCapSoldierVariants, kCapAirborneAir,
//     kCapTransports and kCapLoadout and every host fallback for a peer without one removed). A build of 54 would read this
//     build's hellos as an older peer's and plan rifles, the call's own load and no air support for the room.
// 56 (2026-12-15): EDF6Coop extension ABI 3 (EDF6Coop 2.11.0, af-support/3): per-peer links, a member's own link ending is
//     that member's alone (support_protocol.h Session::LinkDown, the channels' per-peer left / joined), each channel on its
//     lane; the support hello carries no detail bits. A build of 55 speaks extension ABI 2 and is refused by its EDF6Coop.
// 57: TDIG v9 transmits streamed terrain edits and block state events.
// 59: Host weather and meteor phase snapshots.
// 60: Infantry weapon fuze snapshots (IFFZ).
// 61: Streamed battlefields use a common vertical origin and keep every occupied block.
// 62 (2026-12-22): the shared disc's sound is 48 kHz stereo AAC (disc_wire.h version 2).
// 63: The host's squad numbers (command protocol v14); a build of 62 would refuse the messages that carry them.
// 64 (2026-12-22): the big world. BULD v3, the building as the room's u64 id (a map record + 1, or
//     2^63 | a streamed prop's id); PROPS v6; STREAM v2, AF_TERRAIN (and g=) also over every STREAM, PROPS and PACKS file
//     and the hi-res / surface packs' tables. The streamed world's origin moves for the whole room (streamworld_net.h kind
//     shift), every message with local positions goes under its sender's origin (plugin_net_logic.h OriginTag); a streamed
//     map's physics world +-65636 m (a real place's +-20580 m), its sky 32768 m. A build of 63 names a streamed building
//     by its own record, fingerprints *.DESTRUCT alone and reads the positions of another origin as its own.
// 65: the voxel buildings (voxel_runtime.h, channel VOXB): which buildings break by voxels is the host's word, what breaks off them
//     its events; a build of 64 would break the same buildings part by part, on its own (BULD, no more). AF_TERRAIN (and g=) is over the cities'
//     voxels too (Mods\MAP\VOXEL_STOCK.VXST): with others the same hole would be another there, so nobody with others comes in. Nor does a build that
//     makes the generated buildings' shapes otherwise (EDF6_VOXEL_RULES, cmake/voxel_rules.cmake).
//     PROPS v9: a template's trunks and its voxel recipe, each with a count of its own, and no storeys.
// 66: TDIG v10, shape bit 8: repeated ant openings take the maximum depth on streamed terrain. A build of 65
//     computes a different collision surface and cannot share the room.
// 67: AFCA host worm pose, transit and release. Older guests would see no boss.
// 68: AF_ROOM v8 carries host campaign progress, SOS, deployment and facility levels.
// 69: mission actors, crew creation and the script's Odaiba group sizes must agree on all peers.
constexpr std::int64_t kAllForcesRoomProtocol=69;
constexpr std::int64_t kAllForcesRoomPrefix=0x41460000+(kAllForcesRoomProtocol<<8);
constexpr std::int64_t kAllForcesRoomInvalid=-1;
constexpr bool AllForcesWireType(std::int64_t value) noexcept {
    return value>=kAllForcesRoomPrefix && value<kAllForcesRoomPrefix+0x100;
}
constexpr std::int64_t EncodeAllForcesRoom(std::int64_t value) noexcept {
    return value>=0 && value<0x100 ? kAllForcesRoomPrefix+value : value;
}
constexpr std::int64_t DecodeAllForcesRoom(std::int64_t value) noexcept {
    return AllForcesWireType(value) ? value-kAllForcesRoomPrefix : kAllForcesRoomInvalid;
}
// The room protocol of another build's All Forces room (its SEARCH_TYPE 0x4146PP00+kind, PP not this one's): PP, or 0
// for anything else (a vanilla room, this protocol's own). What the join refusal tells the player (mod_room.cpp).
constexpr std::int64_t OtherAllForcesProtocol(std::int64_t value) noexcept {
    const std::int64_t protocol=(value-0x41460000)>>8;
    return value>=0x41460000 && value<0x41470000 && protocol>0 && protocol!=kAllForcesRoomProtocol ? protocol : 0;
}
static_assert(OtherAllForcesProtocol(0x41460000+(15<<8)+0x93)==15 && OtherAllForcesProtocol(kAllForcesRoomPrefix+0x93)==0 &&
              OtherAllForcesProtocol(0x93)==0,"another protocol's room told apart");
bool InstallModRoom() noexcept;
// The mission this machine's room last published (the game's DLC and MISSION_NO attributes, as the host publishes them
// whenever it picks one): false until it published both. Any thread.
bool PublishedRoomMission(std::int64_t* content,std::int64_t* mission) noexcept;
}
