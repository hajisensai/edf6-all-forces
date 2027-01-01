cmake_minimum_required(VERSION 3.20)
# The debug information format as a target property (/Z7 for the compile cache: cmake/compiler_cache.cmake).
if(POLICY CMP0141)
  cmake_policy(SET CMP0141 NEW)
endif()
project(EDF6VehicleCrew VERSION 0.10.0 LANGUAGES CXX)

# The compile cache shared by the worktrees, debug information only where it is used (cmake/compiler_cache.cmake).
include("${CMAKE_SOURCE_DIR}/cmake/compiler_cache.cmake")
edf6_exe_no_debug_at_end()

include("${CMAKE_SOURCE_DIR}/cmake/test_pythonpath.cmake")
# Every exe / DLL this file builds carries a version resource (cmake/versioninfo.cmake: antivirus false positives).
include("${CMAKE_SOURCE_DIR}/cmake/versioninfo.cmake")
edf6_version_info_at_end()
# The tests and tools link the CRT as a DLL, the plugins keep it static (cmake/toolcrt.cmake: the same false positives).
include("${CMAKE_SOURCE_DIR}/cmake/toolcrt.cmake")
edf6_tool_crt_at_end()
set(EDF6_GAME_DIR "" CACHE PATH "Optional EDF6 game directory for read-only generated-asset checks (tools/check.py sets it from pylib/gamedir)")
set(EDF6_NATIVE_DLL "" CACHE FILEPATH "Optional supported EDF.dll for isolated native checks (tools/check.py sets it from pylib/gamedir)")
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_library(EDF6VehicleCrew SHARED src/plugin.cpp src/crew.cpp src/modules.cpp src/modules_load.cpp src/heli.cpp src/ground.cpp src/jet.cpp src/jet_flight.cpp src/jet_combat.cpp src/jet_carrier.cpp src/jet_bay.cpp src/jet_spawn.cpp src/jet_hooks.cpp src/airstrike.cpp src/loadout.cpp src/subcarrier.cpp src/carrierlaser.cpp src/hud.cpp src/hud_text.cpp src/hud_vehicle.cpp src/hud_air.cpp src/hud_map.cpp src/hud_scope.cpp src/launcher.cpp src/barga_aim.cpp src/katyusha.cpp src/highcam.cpp src/helisight.cpp src/jetsound.cpp src/jetaudio.cpp src/playerjet.cpp src/missile.cpp src/stores.cpp src/bigworld.cpp src/edf41sound.cpp src/edf41ai.cpp src/edf41leaf.cpp src/edf41classes.cpp src/edf41_persist.cpp src/edf41mother.cpp src/edf41fortress.cpp src/edf41dragon.cpp src/fieldshare.cpp src/jetprops.cpp src/booster.cpp src/shield.cpp src/body_box.cpp src/view.cpp src/mission.cpp src/mission_watch.cpp src/crash_dump.cpp src/body506.cpp src/airframe_shape.cpp src/physics.cpp src/drill.cpp src/gear.cpp src/netprobe.cpp src/glyphs.cpp src/edf5campaign.cpp src/edf5online.cpp src/turretaim.cpp src/rounds.cpp src/vhud.cpp src/stockgauge.cpp src/warn.cpp src/payload.cpp src/seatswitch.cpp src/sidecar.cpp src/turretcam.cpp src/vehsound.cpp src/blastsound.cpp src/sightzoom.cpp src/drivegear.cpp src/ground_drive.cpp)
# The sources the vehicles' sounds are made by (src/trace_rec.cpp records a run of them, tests/vehsound_replay_test.cpp
# plays it back): their hash in a recording's header and in the replay, which holds a recording made from the same sources
# to exactly what the game did (docs/notes/trace-replay.md).
set(EDF6_TRACE_SOURCE_FILES src/vehsound.cpp src/vehmix.h src/sound_event.h src/autocannon_burst.h src/gun_punch.h src/physical_recoil.h src/vsynth.h src/surround.h src/sound_place.h src/wt_clips.h src/jetaudio.h)
set(edf6_trace_hashes "")
foreach(f ${EDF6_TRACE_SOURCE_FILES})
    file(SHA256 "${CMAKE_SOURCE_DIR}/${f}" h)
    string(APPEND edf6_trace_hashes "${h}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${f}")
endforeach()
string(SHA256 EDF6_TRACE_SOURCES "${edf6_trace_hashes}")
target_sources(EDF6VehicleCrew PRIVATE src/trace_rec.cpp)
set_source_files_properties(src/trace_rec.cpp PROPERTIES COMPILE_DEFINITIONS "EDF6_TRACE_SOURCES=\"${EDF6_TRACE_SOURCES}\"")
target_sources(EDF6VehicleCrew PRIVATE src/edf41robo.cpp)
# The Nix's torso twist (its own line: the source list above is where every feature branch adds).
target_sources(EDF6VehicleCrew PRIVATE src/nix.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/sound_async.cpp src/sound_async_core.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/edf41mother401.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/edf41deiroi.cpp)
# Every class in every seat (ini AllClassesRide; its own line, as above).
target_sources(EDF6VehicleCrew PRIVATE src/allclass.cpp)
# CRI File System's loader pool sized for the plugin's content (its own line, as above).
target_sources(EDF6VehicleCrew PRIVATE src/fsbudget.cpp)
# The ground vehicles' ram (its own line, as above).
target_sources(EDF6VehicleCrew PRIVATE src/vehicleram.cpp)
# The gravity operations (src/gravity.cpp, the pure part src/gravity_logic.h checked by tools/gravity_check.cpp; its own line).
target_sources(EDF6VehicleCrew PRIVATE src/gravity.cpp)
# The soldiers' weight: their collision mass with their weapons in it (src/crew_mass.h; tests/soldier_mass_test.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/soldier_mass.cpp)
# The unified explosion model (src/blast_wave.cpp; the physics src/blast_physics_logic.h, tests/blast_physics_logic_test.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/blast_wave.cpp)
# Its propagation over the real ground (src/blast_propagation.cpp; the model src/blast_propagation_logic.h, tests/blast_propagation_logic_test.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/blast_propagation.cpp)
# Its fragments (src/blast_fragments.cpp; the physics src/blast_fragments_logic.h, tests/blast_fragments_logic_test.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/blast_fragments.cpp)
# Its crater, ejecta, fireball, thermal and building parts (src/blast_effects.cpp; the physics src/blast_effects_logic.h, tests/blast_effects_logic_test.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/blast_effects.cpp)
# Its travel as shown and heard: the shake and the ring at the front's arrival (src/blast_present.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/blast_present.cpp)
# Ammunition types, penetration, finite piercing, spalling, fuze switching and 'AMFZ' sync (src/ammo_ballistics.cpp;
# pure logic src/ammo_logic.h, wire src/ammo_net.h, tests/ammo_logic_test.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/ammo_ballistics.cpp)
# The gravity gun (src/gravitygun.cpp: tools/calls.py EDF6VC_CALL_GRAVITY_GUN, the Laser Guide Kit that grabs and throws).
target_sources(EDF6VehicleCrew PRIVATE src/gravitygun.cpp)
# Their online sharing (src/gravity_net.cpp, the float guns' too: the wire src/gravity_net_protocol.cpp, tests/gravity_net_test.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/gravity_net.cpp src/gravity_net_protocol.cpp)
# The plugin's online message channels (src/plugin_net.cpp: the registry every plugin-to-plugin message goes through, the
# host's roster of the peers' features; the pure part src/plugin_net_logic.h and src/wire.h, tests/plugin_net_test.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/plugin_net.cpp)
# The shared disc (src/disc.cpp): a sounding app the player picks (disc_source.cpp), its process loopback (disc_capture.cpp),
# AAC on the wire (disc_codec.cpp), what the others in range share played back (disc_output.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/disc.cpp src/disc_source.cpp src/disc_capture.cpp src/disc_codec.cpp src/disc_output.cpp)
target_link_libraries(EDF6VehicleCrew PRIVATE mmdevapi wmcodecdspuuid version)
# The float guns (src/floatgun.cpp: EDF5's last mission's dropped colonist guns and vehicle guns that float round the player).
target_sources(EDF6VehicleCrew PRIVATE src/floatgun.cpp)
# The gun stabilizer (its own line, as the Nix's).
target_sources(EDF6VehicleCrew PRIVATE src/stab.cpp)
# A remote gunner's recoil on the vehicle's authority (src/gunnerrecoil.cpp, docs/re/online-re.md §10).
target_sources(EDF6VehicleCrew PRIVATE src/gunnerrecoil.cpp src/physical_recoil.cpp src/fixed_wing.cpp)
# The Epsilon 403's store holders past its seats on its slot 48 (src/storerecoil.cpp, docs/re/recoil-re.md §3.1).
target_sources(EDF6VehicleCrew PRIVATE src/storerecoil.cpp)
# The map view (src/map.cpp: the overhead camera, the input hold, the marks it gathers).
target_sources(EDF6VehicleCrew PRIVATE src/map.cpp)
# A soldier's zoomed scope as a real optic (src/infantryscope.cpp: the cue, the stock crosshair's draw held back).
target_sources(EDF6VehicleCrew PRIVATE src/infantryscope.cpp)
# The player's scoped weapons spread by the scope (src/scope_spread.cpp: the weapon creation's call, the shot entry's round).
target_sources(EDF6VehicleCrew PRIVATE src/scope_spread.cpp)
# First person on foot (src/firstperson.cpp: the camera at the head, the arms and weapon drawn as a viewmodel; the
# arithmetic in src/fp_view.h, checked offline by tools/fp_view_check.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/firstperson.cpp src/fp_vehicle.cpp src/fp_skin_gpu.cpp src/vehicle_look.cpp)
# The damage statistics (src/damagestats.cpp: the damage hook and the round tags; the page in src/hud_stats.inc).
target_sources(EDF6VehicleCrew PRIVATE src/damagestats.cpp)
# The damage numbers' colours and the allies' numbers (src/dmgnum.cpp; the pure part src/dmgnum.h, tools/dmgnum_check.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/dmgnum.cpp)
# The EDF4.1 port's kill counters in the battle record (src/killcount.cpp; docs/re/kill-counter-re.md).
target_sources(EDF6VehicleCrew PRIVATE src/killcount.cpp)
# Fire that cannot hurt its target (src/wastedfire.cpp, src/wasted_fire.h): fed by the damage hook, asked by the AI.
target_sources(EDF6VehicleCrew PRIVATE src/wastedfire.cpp)
# The soldiers' parallel Decide (src/worker_pool.h): a fork-join pool the game thread runs and waits for in one call.
target_sources(EDF6VehicleCrew PRIVATE src/worker_pool.cpp)
add_executable(worker_pool_test EXCLUDE_FROM_ALL tests/worker_pool_test.cpp src/worker_pool.cpp)
target_include_directories(worker_pool_test PRIVATE src)
target_compile_options(worker_pool_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME worker_pool COMMAND worker_pool_test)
# The step's snapshot for the picture thread (src/snapshot.h).
target_sources(EDF6VehicleCrew PRIVATE src/snapshot.cpp)
add_executable(snapshot_test EXCLUDE_FROM_ALL tests/snapshot_test.cpp src/snapshot.cpp src/worker_pool.cpp)
target_include_directories(snapshot_test PRIVATE src common)
target_compile_options(snapshot_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME snapshot COMMAND snapshot_test)
target_sources(EDF6VehicleCrew PRIVATE src/snapshot_picture.cpp src/snapshot_capture.cpp src/snapshot_probe.cpp
    src/snapshot_feed.cpp src/picture_poses.cpp)
add_executable(snapshot_picture_test EXCLUDE_FROM_ALL tests/snapshot_picture_test.cpp src/snapshot_picture.cpp src/snapshot.cpp src/worker_pool.cpp)
target_include_directories(snapshot_picture_test PRIVATE src common)
target_compile_options(snapshot_picture_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME snapshot_picture COMMAND snapshot_picture_test)
add_executable(snapshot_capture_test EXCLUDE_FROM_ALL tests/snapshot_capture_test.cpp src/snapshot_capture.cpp
    src/snapshot.cpp src/snapshot_probe.cpp src/snapshot_feed.cpp src/snapshot_picture.cpp
    src/worker_pool.cpp src/native_bone_update_avx.cpp)
target_include_directories(snapshot_capture_test PRIVATE src common)
target_link_libraries(snapshot_capture_test PRIVATE edf6common)
target_compile_options(snapshot_capture_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME snapshot_capture COMMAND snapshot_capture_test)
add_executable(picture_modes_test EXCLUDE_FROM_ALL tests/picture_modes_test.cpp)
target_include_directories(picture_modes_test PRIVATE src)
target_compile_options(picture_modes_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME picture_modes COMMAND picture_modes_test)
target_sources(EDF6VehicleCrew PRIVATE src/picture_modes.cpp src/picture_record.cpp src/picture_shadow.cpp
    src/picture_camera.cpp src/picture_rounds.cpp src/picture_rounds_logic.cpp src/picture_effects.cpp)
add_executable(picture_shadow_test EXCLUDE_FROM_ALL tests/picture_shadow_test.cpp src/picture_shadow.cpp)
target_include_directories(picture_shadow_test PRIVATE src common)
target_compile_options(picture_shadow_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME picture_shadow COMMAND picture_shadow_test)
add_executable(picture_record_test EXCLUDE_FROM_ALL tests/picture_record_test.cpp)
target_include_directories(picture_record_test PRIVATE src common)
target_link_libraries(picture_record_test PRIVATE edf6common)
target_compile_options(picture_record_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME picture_record COMMAND picture_record_test)
add_executable(picture_install_test EXCLUDE_FROM_ALL tests/picture_install_test.cpp src/picture_modes.cpp)
target_include_directories(picture_install_test PRIVATE src common)
target_compile_options(picture_install_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME picture_install COMMAND picture_install_test)
foreach(reason owner fence reader)
  add_test(NAME picture_install_${reason} COMMAND picture_install_test ${reason})
endforeach()
add_executable(picture_poses_test EXCLUDE_FROM_ALL tests/picture_poses_test.cpp src/snapshot.cpp src/worker_pool.cpp)
target_include_directories(picture_poses_test PRIVATE src common)
target_compile_options(picture_poses_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME picture_poses COMMAND picture_poses_test)
add_executable(snapshot_feed_test EXCLUDE_FROM_ALL tests/snapshot_feed_test.cpp src/snapshot.cpp src/snapshot_feed.cpp)
target_include_directories(snapshot_feed_test PRIVATE src common)
target_compile_options(snapshot_feed_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME snapshot_feed COMMAND snapshot_feed_test)
add_executable(picture_poses_window_test EXCLUDE_FROM_ALL tests/picture_poses_window_test.cpp
    src/picture_poses.cpp src/snapshot.cpp src/snapshot_feed.cpp src/worker_pool.cpp)
target_include_directories(picture_poses_window_test PRIVATE src common)
target_compile_options(picture_poses_window_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME picture_poses_window COMMAND picture_poses_window_test)
# The map's NPC commands (src/mapcmd.cpp, src/mapcmd_logic.h); HOLD FIRE's table every firing module asks
# (src/unit_hold_fire.cpp: the tests of those modules link it as they are).
target_sources(EDF6VehicleCrew PRIVATE src/mapcmd.cpp src/unit_hold_fire.cpp src/map_signal.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/support_dispatch.cpp)
# The map's support pt (src/support_points.cpp, rules in src/support_points_logic.h; tests/support_points_test.cpp) and the
# supports' warnings on the ground (src/support_warning.cpp, src/support_warning_logic.h; tests/support_warning_test.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/support_points.cpp src/support_warning.cpp)
# The squads' transports (src/transport.cpp, rules in src/transport_logic.h; tools/transport_check.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/transport.cpp)
# The container airdrops (src/airdrop.cpp, the stock container's data and the carrier's decisions in src/airdrop_logic.h;
# tools/airdrop_check.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/airdrop.cpp)
# Combined Arms Plain Assault mission (EDF6/EDF6TR_COMBINED_ARMS: pre-deploy minimap, airfield rearm, FARP, CSAR).
target_sources(EDF6VehicleCrew PRIVATE src/combined_arms.cpp src/hud_combined_arms.cpp src/mech_worm.cpp src/mech_worm.rc)
set_source_files_properties(src/mech_worm.rc PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/mech_worm.bin")
add_executable(combined_arms_test tests/combined_arms_test.cpp)
target_include_directories(combined_arms_test PRIVATE src)
target_compile_options(combined_arms_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME combined_arms COMMAND combined_arms_test)
add_executable(steel_fire_plan tools/steel_fire_plan.cpp)
target_include_directories(steel_fire_plan PRIVATE src)
target_compile_options(steel_fire_plan PRIVATE /W4 /WX /utf-8 /permissive-)
# The X-Morph APC's troops let off at its rear door (src/apc_troops.cpp; where they stand in src/apc_troops_logic.h,
# tests/apc_troops_logic_test.cpp; docs/plans/feature-apc-troops.md).
target_sources(EDF6VehicleCrew PRIVATE src/apc_troops.cpp)
add_executable(apc_troops_logic_test tests/apc_troops_logic_test.cpp)
target_compile_options(apc_troops_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME apc_troops_logic COMMAND apc_troops_logic_test)
# The squad's owner: the container's requester (tests/apc_troops_owner_test.cpp, src/apc_troops.cpp with stubs).
add_executable(apc_troops_owner_test EXCLUDE_FROM_ALL tests/apc_troops_owner_test.cpp)
target_link_libraries(apc_troops_owner_test PRIVATE edf6common)
target_include_directories(apc_troops_owner_test PRIVATE src common)
target_compile_options(apc_troops_owner_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME apc_troops_owner COMMAND apc_troops_owner_test)
# The jets a player summons with a vehicle request, loaded before the battle (src/player_vehicle.cpp; the decision and the
# wire in src/player_vehicle_logic.h; tests/player_vehicle_test.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/player_vehicle.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/support_policy.cpp)
# Out-of-mission support configuration: callable units and their crews' stock weapons (src/support_config.h).
target_sources(EDF6VehicleCrew PRIVATE src/support_config.cpp)
# The EMC's charged beam (src/emc.cpp, src/emc_plan.h).
target_sources(EDF6VehicleCrew PRIVATE src/emc.cpp)
# The ultimate strike (src/ultimate.cpp, src/ultimate_plan.h).
target_sources(EDF6VehicleCrew PRIVATE src/ultimate.cpp)
# The black hole call (src/blackhole.cpp, src/blackhole_plan.h, src/blackhole_net_protocol.h).
target_sources(EDF6VehicleCrew PRIVATE src/blackhole.cpp)
# The long-range barrages (src/barrage.cpp, src/barrage_plan.h; docs/plans/plan-2026-10-25-strikes.md).
target_sources(EDF6VehicleCrew PRIVATE src/barrage.cpp)
# The Rune Blade's Ether Barrage Beacon: the kind ether where it lands, its pillars' light (src/runeblade_beacon.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/runeblade_beacon.cpp)
# The Andryusha's incendiary cluster rockets (src/andryusha.cpp, src/andryusha.h; docs/re/andryusha-re.md).
target_sources(EDF6VehicleCrew PRIVATE src/andryusha.cpp)
# A dead round's flame shrinks from its tail TrailShrinkScale times slower (src/trail_shrink.cpp, src/trail_shrink.h).
target_sources(EDF6VehicleCrew PRIVATE src/trail_shrink.cpp)
# The sorties: one pass at the mark, then away (src/jet_sortie.cpp, src/heli.cpp HeliSortie, src/sortie_plan.h).
target_sources(EDF6VehicleCrew PRIVATE src/jet_sortie.cpp)
# A registered jet's engine lever online (src/jet_lever_net.cpp; the wire src/jet_lever_protocol.h, tests/jet_lever_net_test.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/jet_lever_net.cpp)
# The aura trucks (src/aura.cpp; the rules src/aura_logic.h, tests/aura_logic_test.cpp; docs/plans/feature-aura-vehicles.md).
target_sources(EDF6VehicleCrew PRIVATE src/aura.cpp)
# The vehicle shields (src/vehicle_shield.cpp; the rules src/vehicle_shield_logic.h; docs/plans/feature-vehicle-shield.md).
target_sources(EDF6VehicleCrew PRIVATE src/vehicle_shield.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/heli_shield_gate.cpp)
# Terrain destruction (src/terrain_destruct.cpp; the pure part src/terrain_destruct_logic.h, tests/terrain_destruct_test.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/terrain_destruct.cpp src/terrain_props.cpp src/building_structure_runtime.cpp src/building_views.cpp src/building_wreck_group.cpp)
# The origin shift probe, run only on the autopilot's `probe swshift` (src/streamworld_shift.cpp; the pure part
# src/streamworld_shift_logic.h, tools/streamworld_shift_check.cpp; docs/re/streamworld-re.md §9.1).
target_sources(EDF6VehicleCrew PRIVATE src/streamworld_shift.cpp)
# The streamed world's terrain blocks: the pool moved under the player, shaped by the base ground and the edit table
# (src/streamworld.cpp; the pure part src/streamworld_logic.h, tools/streamworld_check.cpp; docs/re/streamworld-re.md §9.8).
target_sources(EDF6VehicleCrew PRIVATE src/streamworld.cpp src/streamworld_outer.cpp)
# The map objects probe, run only on the autopilot's `probe swobj` (src/streamworld_objects.cpp; the pure part
# src/streamworld_objects_logic.h, tools/streamworld_objects_check.cpp; docs/re/streamworld-objects-re.md §4).
target_sources(EDF6VehicleCrew PRIVATE src/streamworld_objects.cpp)
# The streamed world's site props (src/streamworld_props.cpp; the pure part src/streamworld_props_logic.h, the format
# pylib/streamworld_props.py, docs/notes/streamworld-props.md).
target_sources(EDF6VehicleCrew PRIVATE src/streamworld_props.cpp src/streamworld_walk.cpp)
# Extra map resource packs mounted mid-mission (src/map_packs.h; docs/re/streamworld-objects-re.md §5.6).
target_sources(EDF6VehicleCrew PRIVATE src/map_packs.cpp)
# A build worker's culling registrations kept apart from the steps' run of them (src/cull_queue.h; tests/cull_queue_test.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/cull_queue.cpp)
# Exhaust plume heat (src/plume_heat.cpp; the physics src/plume_logic.h, src/plume_material.h; tests/plume_logic_test.cpp; docs/notes/plume-heat.md).
target_sources(EDF6VehicleCrew PRIVATE src/plume_heat.cpp)
# The Proteus rework (its own line too).
target_sources(EDF6VehicleCrew PRIVATE src/proteus.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/proteus_net.cpp)
# The walking mechs' jump (src/mech_jump.cpp, src/mech_jump_logic.h; docs/re/mech-jump-re.md).
target_sources(EDF6VehicleCrew PRIVATE src/mech_jump.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/boarding.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/primer.cpp src/insect_effects.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/sazabi.cpp src/melee_contact.cpp src/close_combat.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/dreadnought.cpp)
# The fixed emplacements: never driven (src/emplacement.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/emplacement.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/sazabi_sound.cpp)
# What a blocked jet ran into, logged (src/impact.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/impact.cpp)
# The map's real play area: the walls where its ground ends (src/playarea.cpp, src/playarea.h).
target_sources(EDF6VehicleCrew PRIVATE src/playarea.cpp)
# The stock split missiles (MissileBullet02) split short of a big target's surface.
target_sources(EDF6VehicleCrew PRIVATE src/splitmissile.cpp src/fortress_aa.cpp src/ant_burrow.cpp)
# Support units (SupportUnitBullet01) stick to allies instead of passing through them.
target_sources(EDF6VehicleCrew PRIVATE src/supportunit.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/route_guide.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/edf41natives.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/edf41before.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/viewdiag.cpp)
# The DLC's EDF4.1 small dragons: the hit reaction on 4.1's ragdoll bodies (src/edf41smalldragon.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/edf41smalldragon.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/edf41insects.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/edf41mech_boost.cpp)
# Which machine runs the plugin's work on an object online (src/online_authority.h, docs/re/online-re.md section 3).
target_sources(EDF6VehicleCrew PRIVATE src/online_authority.cpp)
# The EDF4.1 classes online (src/edf41net.h, docs/notes/edf41-classes.md 联机): child identities, the host's decisions as events.
target_sources(EDF6VehicleCrew PRIVATE src/edf41net.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/drill_net.cpp src/object_net.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/sazabi_net.cpp)
# Every stock homing round (MissileBullet01/02, HomingLaserBullet01) steers by proportional navigation (src/pn.h).
target_sources(EDF6VehicleCrew PRIVATE src/guidance.cpp)
# Every lock-on weapon's lock: the order it locks in (the player's nearest the view), the target cycle, reading it.
target_sources(EDF6VehicleCrew PRIVATE src/lockon.cpp)
# The Tempest cruise missiles flown from their nose (TV guidance; the view and the hold are the map's).
target_sources(EDF6VehicleCrew PRIVATE src/tvguide.cpp)
# The friendly NPC soldiers' own AI (src/npcai.cpp, decisions in src/npc_logic.h; docs/notes/npc-ai-design.md).
target_sources(EDF6VehicleCrew PRIVATE src/npcai.cpp src/npcpost.cpp src/npc_backpack.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/ground_navigation.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/npc_navmesh.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/mission_crew_support.cpp src/mission_crew_team.cpp src/mission_crew_radar.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/commander.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/support_soldier.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/npc_arms.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/npc_gunner_aim.cpp src/real_driver_native.cpp src/mission_crew.cpp src/vehicle_target.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/command_unit.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/support_spawn.cpp src/support_firepower.cpp src/support_arrival.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/zw_vehicle_catalog.cpp src/zw_vehicle_dispatch.cpp)
# The Vehicler's V4..V9: unlocks by progress and capture, 1K17's heat, TV-8's fallout (src/zw_vehicle_gear.h).
target_sources(EDF6VehicleCrew PRIVATE src/zw_vehicle_gear.cpp)
# V9's saucer flight and V5's slide (src/zw_hover.h); V9's 360-degree gun ring, plugin_net "zw ring gun" (src/zw_ringgun.h).
target_sources(EDF6VehicleCrew PRIVATE src/zw_hover.cpp src/zw_ringgun.cpp)
# The generated variant files (coloured soldiers, loaded vehicles) a mission preloads (src/support_variants.h).
target_sources(EDF6VehicleCrew PRIVATE src/support_variants.cpp)
# The debug spawn tool (ini DebugSpawn, off by default; src/debug_spawn.h, docs/notes/debug-spawn.md).
target_sources(EDF6VehicleCrew PRIVATE src/debug_spawn.cpp)
# The in-game loadout menu's saving: the ini writer, the background variant generator (src/loadout_store.h).
# The world map mission select (src/worldmap.h: the stock select's list as a satellite map; docs/re/worldmap-select-re.md).
target_sources(EDF6VehicleCrew PRIVATE src/worldmap_strategy.cpp src/worldmap.cpp src/ui_gpu.cpp src/ui_text.cpp src/ui_skin.cpp src/ui_chrome.cpp src/armory.cpp src/armory_draw.cpp src/armory_presets.cpp src/preset_share_room.cpp src/armory_look.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/worldmap_tiles.cpp src/loadout_store.cpp src/loadout_file.cpp src/room_preview.cpp src/room_sync.cpp src/room_ui.cpp src/room_dialog.cpp src/pack_switch.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/outfit41.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/keyconfig.cpp)
# The weapon records past 0x800 (src/weapon_records_logic.h, docs/re/loadout-re.md 8.8).
target_sources(EDF6VehicleCrew PRIVATE src/weapon_records.cpp)
# Six player classes: SoldierInit / SoldierWeaponCategory copies with ZwVehicler / ZwRuneBlade (src/soldier_classes_logic.h).
target_sources(EDF6VehicleCrew PRIVATE src/soldier_classes.cpp)
# The new classes' player objects and the per-type tables made to hold types 4 / 5 (src/soldier_type_logic.h,
# docs/plans/plan-2026-11-28-new-classes-impl.md §2 B).
target_sources(EDF6VehicleCrew PRIVATE src/soldier_factory.cpp src/soldier_type_patches.cpp src/aircraft_class.cpp)
# The new classes' save: a stock stand-in in MAIN.GST, the real class back after a load (src/soldier_save_logic.h).
target_sources(EDF6VehicleCrew PRIVATE src/soldier_save.cpp src/base_view.cpp src/campaign_field.cpp src/campaign_strategy_save.cpp src/campaign_strategy_net.cpp)
# The Vehicler on foot: no dash, the Gyrojet's damage growing with its flight (src/vehicler_foot_logic.h).
target_sources(EDF6VehicleCrew PRIVATE src/vehicler_foot.cpp)
# The Vehicler's start seat: its start vehicle asked for, the owner seated in the driver seat (src/vehicler_start_logic.h).
target_sources(EDF6VehicleCrew PRIVATE src/vehicler_start.cpp)
# The Vehicler's logistics points, its HUD gauge and the resupply call (src/vehicler_logistics_logic.h, docs/re/newclass/vehicler-plan.md §3).
target_sources(EDF6VehicleCrew PRIVATE src/vehicler_logistics.cpp)
# The Rune Blade: its ether gauge, rune steps, the combo state, the ZWRB channel (docs/re/newclass/runeblade-plan.md).
target_sources(EDF6VehicleCrew PRIVATE src/runeblade.cpp)

# The RuneBlade's melee and special arms: the combo extras, the lance, the ring, the smash, the iaido, R2 / R3 (src/runeblade_melee_logic.h, docs/re/newclass/runeblade-melee-plan.md).
target_sources(EDF6VehicleCrew PRIVATE src/runeblade_melee.cpp)
# 整备界面武器页的游戏侧（src/weapon_equip.h，docs/re/weapon-select-re.md）：读表 / 持有 / 上限，写一个槽。
target_sources(EDF6VehicleCrew PRIVATE src/weapon_equip.cpp src/mission_armor_floor.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/frame_pacing.cpp src/render_arrays.cpp src/frame_seam.cpp)
# The measurement probes (src/perf_probe.h: frame anchor, SLOW FRAME, the frame split, Present, the online channels).
target_sources(EDF6VehicleCrew PRIVATE src/perf_probe.cpp src/perf_census.cpp src/perf_hud.cpp src/perf_standard.cpp src/nan_watch.cpp src/cling_hit.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/perf_bodies.cpp src/perf_wake.cpp)
target_compile_definitions(EDF6VehicleCrew PRIVATE EDF_RENDER_COVERAGE=1)
target_sources(EDF6VehicleCrew PRIVATE src/render_coverage.cpp)
# The frame's GPU time by pass and the recording / ring counts (ini PerfGpuTime, src/perf_d0.h).
target_sources(EDF6VehicleCrew PRIVATE src/gpu_timeline.cpp src/gpu_node_time.cpp src/perf_d0.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/frame_rate.cpp src/frame_rate_view.cpp src/frame_rate_objects.cpp src/frame_rate_tick_pose.cpp src/render_record.cpp src/swap_flip.cpp)
set_source_files_properties(src/native_bone_update_avx.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX")
target_sources(EDF6VehicleCrew PRIVATE src/native_bone_update.cpp src/native_bone_update_avx.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/native_body_math.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/target_grid.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/sim_lod.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/lock_walk.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/team_wake.cpp)
set_source_files_properties(src/bullet_expand_cull_avx.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX")
target_sources(EDF6VehicleCrew PRIVATE src/bullet_step.cpp src/bullet_expand_cull.cpp src/bullet_expand_cull_avx.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/bullet_blocks.cpp)
# Pump-action tube shotguns: shell-by-shell interruptible reload (src/pump_reload.cpp, src/pump_reload_logic.h).
target_sources(EDF6VehicleCrew PRIVATE src/pump_reload.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/particle_throttle.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/object_update_mt.cpp src/scene_pool.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/step_ab.cpp src/step_ab_hooks.cpp src/crowd_pose.cpp)
target_link_libraries(EDF6VehicleCrew PRIVATE Synchronization)
target_sources(EDF6VehicleCrew PRIVATE src/body_quality.cpp)
# The game thread's synchronous file reads in the resource cache 0x84E80 (src/sync_load_probe.h, docs/re/sync-load-re.md).
target_sources(EDF6VehicleCrew PRIVATE src/sync_load_probe.cpp)
# The mission load: the shader caches' key fix and the LOADTIME lines (src/loadtime.h, docs/re/loadtime-re.md).
target_sources(EDF6VehicleCrew PRIVATE src/loadtime.cpp)
# The mission scripts' own preloads chained: a script-placed vehicle's weapon SGOs queued with it (src/script_preload.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/script_preload.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/coop_attr.cpp src/host_settings.cpp src/preload_set.cpp)
# More than four players in an EDF5 / EDF4.1 script mission online: EDF6Coop's BvmPlayerTableHooks and every member's
# word (src/edf5online_room.h; the creation and the table: src/edf5online.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/edf5online_room.cpp)
# One-key room sharing: Ctrl+Shift+C / V in the room / HQ, +connect_lobby (src/room_share.h; the pure parts room_share_logic.h).
target_sources(EDF6VehicleCrew PRIVATE src/room_share.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/room_native.cpp)
# The room's mission pack switch: the host's list offers only packs every member takes, a guest never follows one it does
# not (src/room_pack.h; the pure parts room_pack_logic.h).
target_sources(EDF6VehicleCrew PRIVATE src/room_pack.cpp)
# The camcorder: a free / fixed / follow camera, its picture-in-picture (viewport 3), photos (WIC PNG) and recordings
# (Media Foundation H.264 MP4) taken at the Present (src/camcorder.h, src/camcorder_capture.h).
target_sources(EDF6VehicleCrew PRIVATE src/camcorder.cpp src/camcorder_capture.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/smokecap.cpp)   # development probe (SmokeProbeCapture)
target_sources(EDF6VehicleCrew PRIVATE src/gunpunch_bench.cpp)   # development bench (EDF6Autopilot's probe gunpunch)
target_sources(EDF6VehicleCrew PRIVATE src/bench_view.cpp)   # development view of the render bench (EDF6Autopilot's probe benchview)
target_link_libraries(EDF6VehicleCrew PRIVATE mfplat mfreadwrite mfuuid)
# edf6common: the memory / patch / image / seat code both plugins link (common/)
add_subdirectory(common)
target_link_libraries(EDF6VehicleCrew PRIVATE edf6common)
configure_file(src/version.h.in "${CMAKE_BINARY_DIR}/generated/version.h" @ONLY)
# generated/build_id.h: the commit, at every build (cmake/build_id.cmake), for both plugins' load line.
add_custom_target(edf6_build_id
    COMMAND "${CMAKE_COMMAND}" "-DSRC=${CMAKE_SOURCE_DIR}" "-DOUT=${CMAKE_BINARY_DIR}/generated/build_id.h"
            -P "${CMAKE_SOURCE_DIR}/cmake/build_id.cmake"
    BYPRODUCTS "${CMAKE_BINARY_DIR}/generated/build_id.h"
    COMMENT "Recording the build's commit" VERBATIM)
add_dependencies(EDF6VehicleCrew edf6_build_id)
# generated/voxel_rules.h: which shapes the voxel buildings get, as one number (cmake/voxel_rules.cmake), for who is let into a room.
set(EDF6_VOXEL_RULES src/voxel_carve.cpp src/voxel_structure.cpp src/voxel_boxes.cpp src/voxel_codec.cpp src/voxel_forms.cpp src/voxel_source.cpp
    src/voxel_stock.cpp src/voxel_types.h src/voxel_core.h src/voxel_core_detail.h src/voxel_forms.h src/voxel_source.h src/voxel_stock.h)
set(_voxel_rules ${EDF6_VOXEL_RULES})
list(TRANSFORM _voxel_rules PREPEND "${CMAKE_SOURCE_DIR}/")
add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/generated/voxel_rules.h"
    COMMAND "${CMAKE_COMMAND}" "-DSRC=${CMAKE_SOURCE_DIR}" "-DFILES=${EDF6_VOXEL_RULES}" "-DOUT=${CMAKE_BINARY_DIR}/generated/voxel_rules.h"
            -P "${CMAKE_SOURCE_DIR}/cmake/voxel_rules.cmake"
    DEPENDS ${_voxel_rules} "${CMAKE_SOURCE_DIR}/cmake/voxel_rules.cmake" COMMENT "Numbering the voxel buildings' rules" VERBATIM)
target_sources(EDF6VehicleCrew PRIVATE "${CMAKE_BINARY_DIR}/generated/voxel_rules.h")
target_include_directories(EDF6VehicleCrew PRIVATE third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(EDF6VehicleCrew PRIVATE xaudio2 sapi ole32)
target_compile_options(EDF6VehicleCrew PRIVATE /W4 /WX /utf-8 /permissive-)
# /MAP: build/EDF6VehicleCrew.map, outside Mods/Plugins (never shipped): plugin_image_size_guard reads it to name the
# biggest objects in .data.
# /INCREMENTAL:NO /OPT:REF /OPT:NOICF (PR #379): RelWithDebInfo links /INCREMENTAL, whose jump thunks and padding
# made the DLL 21.3 MB; a full link drops unreferenced code and data: 15.4 MB, .text 8.4 -> 5.0 MB, .data 21.2 ->
# 17.7 MB virtual. Identical-code folding stays off: it saved 1.7% more, and the code compares function addresses
# for identity (hook slots, crash_dump's filter chain), which folding makes unsound; it also names the wrong
# function in crash stacks. crash_dump's TLS callback is kept by its /INCLUDE.
target_link_options(EDF6VehicleCrew PRIVATE /DYNAMICBASE /NXCOMPAT /PDBALTPATH:EDF6VehicleCrew.pdb
    "/MAP:${CMAKE_BINARY_DIR}/EDF6VehicleCrew.map" /INCREMENTAL:NO /OPT:REF /OPT:NOICF)
# Build output, never tracked: build/Mods/Plugins holds both plugins and their ini files, laid out as they go
# into the game (tools/installer.py and tools/build_release.py take them from there).
set_target_properties(EDF6VehicleCrew PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/Mods/Plugins")
configure_file(EDF6VehicleCrew.ini "${CMAKE_BINARY_DIR}/Mods/Plugins/EDF6VehicleCrew.ini" COPYONLY)
# The War Thunder gun sounds (tools/wt_sound.py): the plugin reads Mods/Plugins/EDF6VehicleCrew_wt/<clip>_<i>.wav.
file(GLOB _wt_wavs CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/assets/sound/wt/*.wav")
foreach(_wav ${_wt_wavs})
  get_filename_component(_wav_name "${_wav}" NAME)
  configure_file("${_wav}" "${CMAKE_BINARY_DIR}/Mods/Plugins/EDF6VehicleCrew_wt/${_wav_name}" COPYONLY)
endforeach()

# Recast (third_party/recastnavigation/Recast): 3D voxelization & polygonization for tiled Havok NavMesh baking.
add_library(recast STATIC
  third_party/recastnavigation/Recast/Source/Recast.cpp
  third_party/recastnavigation/Recast/Source/RecastAlloc.cpp
  third_party/recastnavigation/Recast/Source/RecastArea.cpp
  third_party/recastnavigation/Recast/Source/RecastAssert.cpp
  third_party/recastnavigation/Recast/Source/RecastContour.cpp
  third_party/recastnavigation/Recast/Source/RecastFilter.cpp
  third_party/recastnavigation/Recast/Source/RecastLayers.cpp
  third_party/recastnavigation/Recast/Source/RecastMesh.cpp
  third_party/recastnavigation/Recast/Source/RecastMeshDetail.cpp
  third_party/recastnavigation/Recast/Source/RecastRasterization.cpp
  third_party/recastnavigation/Recast/Source/RecastRegion.cpp
)
target_include_directories(recast PUBLIC third_party/recastnavigation/Recast/Include)
if(MSVC)
  target_compile_options(recast PRIVATE /W0 /utf-8)
endif()

# The installer's native helpers (native/*.cpp: the CMPL codec, CRILAYLA, the SK maps' greedy LZSS and collision trees,
# the texture encoders, PNG's scanline filters, 3D Recast NavMesh baker):
# pylib/edf6native.py loads them with ctypes, tools/build_release.py bundles the DLL. Each is a port of a Python
# reference that stays the fallback (tests/test_native_*.py: the same bytes).
# The voxel buildings' judge (native/voxel_bake.cpp, voxel_hold.cpp) is no port: it is the plugin's own core.
set(EDF6_VOXEL_CORE src/voxel_carve.cpp src/voxel_structure.cpp src/voxel_boxes.cpp src/voxel_codec.cpp src/voxel_forms.cpp)
# MODULE, not SHARED: nothing links it, and SHARED libraries are the game's plugins (selftest pack_ships_every_plugin).
add_library(edf6cmpl MODULE native/cmpl.cpp native/crilayla.cpp native/lzss_greedy.cpp native/aabb_tree.cpp native/dxt1.cpp native/bc7.cpp native/png.cpp native/underlay.cpp native/navbake.cpp native/hkcms_native.cpp native/nav_clip.cpp native/cockpit_ray.cpp
            native/voxel_bake.cpp native/voxel_hold.cpp native/voxel_measure.cpp src/voxel_source.cpp src/voxel_stock.cpp ${EDF6_VOXEL_CORE})
target_include_directories(edf6cmpl PRIVATE src native)
target_link_libraries(edf6cmpl PRIVATE recast cabinet)
target_compile_options(edf6cmpl PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(edf6cmpl PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/pylib")
set(INSTALL_TILES_DLL "${CMAKE_BINARY_DIR}/pylib/edf_tiles.dll")
add_custom_command(OUTPUT "${INSTALL_TILES_DLL}"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/pylib"
  COMMAND rustc --edition=2021 --crate-type=cdylib -O
          "${CMAKE_CURRENT_SOURCE_DIR}/native/install_tiles.rs" -o "${INSTALL_TILES_DLL}"
  DEPENDS native/install_tiles.rs native/install_files.rs native/install_assets.rs VERBATIM)
add_custom_target(install_tiles ALL DEPENDS "${INSTALL_TILES_DLL}")

# The source guards in Rust (guards/): one exe, a guard by its name. Each names the files it reads (READS), which is also
# what tools/test_domains.py selects it by. cargo decides what to compile again; the touch tells ninja it is done.
set(EDF6_GUARDS "${CMAKE_BINARY_DIR}/guards/release/edf6guards${CMAKE_EXECUTABLE_SUFFIX}")
file(GLOB EDF6_GUARDS_SOURCES CONFIGURE_DEPENDS guards/src/*.rs)
add_custom_command(OUTPUT "${EDF6_GUARDS}"
  COMMAND cargo build --release --locked --quiet --manifest-path "${CMAKE_CURRENT_SOURCE_DIR}/guards/Cargo.toml"
          --target-dir "${CMAKE_BINARY_DIR}/guards"
  COMMAND ${CMAKE_COMMAND} -E touch "${EDF6_GUARDS}"
  DEPENDS guards/Cargo.toml guards/Cargo.lock ${EDF6_GUARDS_SOURCES} VERBATIM)
add_custom_target(edf6guards ALL DEPENDS "${EDF6_GUARDS}")

# EDF6AutoTurret: the flak / Bohr auto-aim and the tank side guns (autoturret/README.md)
add_subdirectory(autoturret)

add_executable(log_test EXCLUDE_FROM_ALL tools/log_test.cpp)
target_link_libraries(log_test PRIVATE edf6common)
target_compile_options(log_test PRIVATE /W4 /WX /utf-8 /permissive-)
# edf6common's load helpers: the strict ini number, the DLL file line, a patch putting the page protection back.
# The plugin's check whether 原版启动 left the saves in the vanilla set (src/save_mode.h, tools/vanilla_launch.py _mode).
add_executable(save_mode_check EXCLUDE_FROM_ALL tools/save_mode_check.cpp)
target_include_directories(save_mode_check PRIVATE src)
target_compile_options(save_mode_check PRIVATE /W4 /WX /utf-8 /permissive-)
add_executable(common_host_check EXCLUDE_FROM_ALL tools/common_host_check.cpp)
target_link_libraries(common_host_check PRIVATE edf6common)
target_compile_options(common_host_check PRIVATE /W4 /WX /utf-8 /permissive-)
# Production sidecar boarding against stand-in objects and a recording warp (no game required).
add_executable(sidecar_board_check EXCLUDE_FROM_ALL tools/sidecar_board_check.cpp)
target_include_directories(sidecar_board_check PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(sidecar_board_check PRIVATE edf6common)
target_compile_options(sidecar_board_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(sidecar_board_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# A rotor craft's acceleration budget flown offline (tools/hover_lift_check.cpp, src/hover_lift.h); not part of the plugin build:
# cmake --build build --target hover_lift_check && build\hover_lift_check.exe
add_executable(hover_lift_check EXCLUDE_FROM_ALL tools/hover_lift_check.cpp)
target_compile_options(hover_lift_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(hover_lift_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# A player aircraft on the ground on its contacts (tools/ground_contact_check.cpp, src/pjet_handling.h GroundContact):
# cmake --build build --target ground_contact_check && build\ground_contact_check.exe
add_executable(ground_contact_check EXCLUDE_FROM_ALL tools/ground_contact_check.cpp)
target_compile_options(ground_contact_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(ground_contact_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The boardable aircraft's flight numbers checked offline (tools/pjet_kinds.cpp); not part of the plugin build:
# cmake --build build --target pjet_kinds && build\pjet_kinds.exe
add_executable(pjet_kinds EXCLUDE_FROM_ALL tools/pjet_kinds.cpp)
target_include_directories(pjet_kinds PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_compile_options(pjet_kinds PRIVATE /W4 /WX /utf-8 /permissive-)
# The fixed wings' speed under War Thunder's engine and drag (tools/pjet_energy_check.cpp: src/pjet_handling.h Accelerate).
# cmake --build build --target pjet_energy_check && build\pjet_energy_check.exe
add_executable(pjet_energy_check EXCLUDE_FROM_ALL tools/pjet_energy_check.cpp)
target_include_directories(pjet_energy_check PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_compile_options(pjet_energy_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(pjet_energy_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The air by height (src/atmosphere.h: the ISA against its table) and each airframe's ceiling and speeds in it (aero.h,
# heli_aero.h): cmake --build build --target atmo_check && build\atmo_check.exe
add_executable(atmo_check EXCLUDE_FROM_ALL tools/atmo_check.cpp)
target_include_directories(atmo_check PRIVATE src)
target_compile_options(atmo_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(atmo_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The fixed wings' turn handling under the player's flight model (tools/pjet_turn_sim.cpp: src/pjet_handling.h against the
# code before 2026-10-06), and its bounds (--check, in CTest):
# cmake --build build --target pjet_turn_sim && build\pjet_turn_sim.exe --both
add_executable(pjet_turn_sim EXCLUDE_FROM_ALL tools/pjet_turn_sim.cpp)
target_include_directories(pjet_turn_sim PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_compile_options(pjet_turn_sim PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(pjet_turn_sim PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The stock heli's mouse-aim flight (src/heliaim.h) against a stand-in of its flight law, offline: the signs of the keys and
# the mouse (tools/heli_aim_check.cpp). Not part of the plugin build:
# cmake --build build --target heli_aim_check && build\heli_aim_check.exe
add_executable(heli_aim_check EXCLUDE_FROM_ALL tools/heli_aim_check.cpp)
target_compile_options(heli_aim_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(heli_aim_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The NPC helis' unguided store (the 506's napalm gun and drop pod: src/roundaim.h, heli.cpp kStoreHolder) against
# targets at several ranges, heights and speeds, the miss before and after (tools/heli_fire_check.cpp). Not part of the
# plugin build: cmake --build build --target heli_fire_check && build\heli_fire_check.exe
add_executable(heli_fire_check EXCLUDE_FROM_ALL tools/heli_fire_check.cpp)
target_compile_options(heli_fire_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(heli_fire_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The player's turret aim (autoturret/src/aimmath.h: the lead circle's solve, the lock's pick order) against the game's
# per-frame round step, offline (tools/turret_lead_check.cpp). Not part of the plugin build:
# cmake --build build --target turret_lead_check && build\turret_lead_check.exe
add_executable(turret_lead_check EXCLUDE_FROM_ALL tools/turret_lead_check.cpp)
target_include_directories(turret_lead_check PRIVATE common)
target_link_libraries(turret_lead_check PRIVATE edf6common)
target_compile_options(turret_lead_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(turret_lead_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The game clock through the pause menu (src/game_clock.h), offline (tools/pause_clock_check.cpp).
# Not part of the plugin build: cmake --build build --target pause_clock_check && build\pause_clock_check.exe
add_executable(pause_clock_check EXCLUDE_FROM_ALL tools/pause_clock_check.cpp)
target_compile_options(pause_clock_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(pause_clock_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The Nix's torso hold (src/nix_twist.h) against a stand-in of the stock update's order, offline (tools/nix_twist_check.cpp).
# Not part of the plugin build: cmake --build build --target nix_twist_check && build\nix_twist_check.exe
add_executable(nix_twist_check EXCLUDE_FROM_ALL tools/nix_twist_check.cpp)
target_compile_options(nix_twist_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(nix_twist_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The Sazabi's poses (src/sazabi_pose.h) on its model's joints, offline (tools/sazabi_pose_check.cpp; with --dump,
# tools/sazabi_pose_view.py draws them on the model).
add_executable(sazabi_pose_check EXCLUDE_FROM_ALL tools/sazabi_pose_check.cpp)
target_compile_options(sazabi_pose_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(sazabi_pose_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The Sazabi's flight control (src/sazabi_flight.h) flown offline over flat ground, and its thrusters' flame levels
# (src/sazabi_flames.h): tools/sazabi_flight_check.cpp.
add_executable(sazabi_flight_check EXCLUDE_FROM_ALL tools/sazabi_flight_check.cpp)
target_compile_options(sazabi_flight_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(sazabi_flight_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The Sazabi's funnels' flight (src/sazabi_funnels.h) flown offline round enemies (tools/sazabi_funnel_check.cpp).
add_executable(sazabi_funnel_check EXCLUDE_FROM_ALL tools/sazabi_funnel_check.cpp)
target_compile_options(sazabi_funnel_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(sazabi_funnel_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The Sazabi's aim assist (src/sazabi_assist.h): the pick round the reticle, the camera's pull onto it
# (tools/sazabi_assist_check.cpp).
add_executable(sazabi_assist_check EXCLUDE_FROM_ALL tools/sazabi_assist_check.cpp)
target_compile_options(sazabi_assist_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(sazabi_assist_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

add_executable(seat_aim_check EXCLUDE_FROM_ALL tools/seat_aim_check.cpp)
target_include_directories(seat_aim_check PRIVATE common)
target_compile_options(seat_aim_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(seat_aim_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The vehicles' round models (src/rounds.h: the arcs, MissileBullet01's motor, the first ground along them) against their
# closed forms and the stock rockets' numbers, offline (tools/rounds_check.cpp). Not part of the plugin build:
# cmake --build build --target rounds_check && build\rounds_check.exe
add_executable(rounds_check EXCLUDE_FROM_ALL tools/rounds_check.cpp)
target_compile_options(rounds_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(rounds_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The damage statistics' book and page (src/damage_stats.h, tools/damage_stats_check.cpp). Not part of the plugin build:
# cmake --build build --target damage_stats_check && build\damage_stats_check.exe
add_executable(damage_stats_check EXCLUDE_FROM_ALL tools/damage_stats_check.cpp)
target_compile_options(damage_stats_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(damage_stats_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The damage numbers' colours, the weak spot / friendly fire call and the allies' numbers (src/dmgnum.h, tools/dmgnum_check.cpp).
add_executable(dmgnum_check EXCLUDE_FROM_ALL tools/dmgnum_check.cpp)
target_compile_options(dmgnum_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(dmgnum_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The map's command buttons (src/map_buttons.h): their layout and the click's button, offline
# (tools/map_buttons_check.cpp). Not part of the plugin build:
# cmake --build build --target map_buttons_check && build\map_buttons_check.exe
add_executable(map_buttons_check EXCLUDE_FROM_ALL tools/map_buttons_check.cpp)
target_compile_options(map_buttons_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(map_buttons_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# A stock vehicle's seat events (src/seat_events.h): a crew created aboard plays no boarding sound, offline
# (tools/seat_events_check.cpp).
add_executable(seat_events_check EXCLUDE_FROM_ALL tools/seat_events_check.cpp)
target_compile_options(seat_events_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(seat_events_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# A magnified sight's picture (src/scopeview.h): the dark round the field, offline (tools/scopeview_check.cpp).
# Not part of the plugin build: cmake --build build --target scopeview_check && build\scopeview_check.exe
add_executable(scopeview_check EXCLUDE_FROM_ALL tools/scopeview_check.cpp)
target_compile_options(scopeview_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(scopeview_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The picture-in-picture scope's arithmetic (src/scope_pip.h): the lens shows the stock zoom's angles (tools/scope_pip_check.cpp).
add_executable(scope_pip_check EXCLUDE_FROM_ALL tools/scope_pip_check.cpp)
target_compile_options(scope_pip_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(scope_pip_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# A vehicle gun's fire-control system (src/firecontrol.h): each gun's system and what it shows, offline
# (tools/firecontrol_check.cpp). cmake --build build --target firecontrol_check && build\firecontrol_check.exe
add_executable(firecontrol_check EXCLUDE_FROM_ALL tools/firecontrol_check.cpp)
target_compile_options(firecontrol_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(firecontrol_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The squad's box sweep (src/pickup.h): who goes for which box, the health-box rules, offline
# (tools/pickup_check.cpp). Not part of the plugin build:
# cmake --build build --target pickup_check && build\pickup_check.exe
add_executable(pickup_check EXCLUDE_FROM_ALL tools/pickup_check.cpp)
target_compile_options(pickup_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(pickup_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The squads' formations (src/formation.h): the slots, the heading, bounding overwatch, giving a blocked slot up,
# offline (tools/formation_check.cpp). Not part of the plugin build:
# cmake --build build --target formation_check && build\formation_check.exe
add_executable(formation_check EXCLUDE_FROM_ALL tools/formation_check.cpp)
target_compile_options(formation_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(formation_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# A vehicle gun's range ladder (src/gunsight.h) against the round flown as the game flies it (roundaim.h), offline
# (tools/gunsight_check.cpp). Not part of the plugin build:
# cmake --build build --target gunsight_check && build\gunsight_check.exe
add_executable(gunsight_check EXCLUDE_FROM_ALL tools/gunsight_check.cpp)
target_compile_options(gunsight_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(gunsight_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The sights' styles by weapon (src/reticle.h): which style each real vehicle weapon gets and each style's geometry,
# offline (tools/reticle_check.cpp). Not part of the plugin build: cmake --build build --target reticle_check && build\reticle_check.exe
add_executable(reticle_check EXCLUDE_FROM_ALL tools/reticle_check.cpp)
target_compile_options(reticle_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(reticle_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The turret camera's rig and turret command (src/turretcam.h) against the stock aim axis step, offline
# (tools/turret_cam_check.cpp). Not part of the plugin build:
# cmake --build build --target turret_cam_check && build\turret_cam_check.exe
add_executable(turret_cam_check EXCLUDE_FROM_ALL tools/turret_cam_check.cpp)
target_compile_options(turret_cam_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(turret_cam_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The ram's pure part (src/vehicleram.h: the kinetic-energy formula the jets and the ground vehicles share, the parts that
# hit, the contact, the impact charge's pick) and representative rams' damage, offline (tools/vehicle_ram_check.cpp).
# Not part of the plugin build: cmake --build build --target vehicle_ram_check && build\vehicle_ram_check.exe
add_executable(vehicle_ram_check EXCLUDE_FROM_ALL tools/vehicle_ram_check.cpp)
target_compile_options(vehicle_ram_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(vehicle_ram_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The gravity operations' pure part (src/gravity_logic.h: the carry's cap, the throw's speed and energy for the mass, the
# impacts of a flight) and representative throws' damage, offline (tools/gravity_check.cpp).
# Not part of the plugin build: cmake --build build --target gravity_check && build\gravity_check.exe
add_executable(gravity_check EXCLUDE_FROM_ALL tools/gravity_check.cpp)
target_compile_options(gravity_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(gravity_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The Katyusha's rack (src/katyusha_rack.h: which rockets are on their rails) against its launcher stepped as the game
# steps it, offline (tools/katyusha_rack_check.cpp). Not part of the plugin build:
# cmake --build build --target katyusha_rack_check && build\katyusha_rack_check.exe
add_executable(katyusha_rack_check EXCLUDE_FROM_ALL tools/katyusha_rack_check.cpp)
target_compile_options(katyusha_rack_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(katyusha_rack_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The Katyusha's firing floor over its cab (common/edf/katyusha_cab.h, the table tools/gen_katyusha_cab.py measures on
# the model) and the pose's frame under it, offline (tools/katyusha_cab_check.cpp; the rays themselves:
# tests/katyusha_cab_check.py, with the game). cmake --build build --target katyusha_cab_check && build\katyusha_cab_check.exe
add_executable(katyusha_cab_check EXCLUDE_FROM_ALL tools/katyusha_cab_check.cpp)
target_compile_options(katyusha_cab_check PRIVATE /W4 /WX /utf-8 /permissive-)
target_include_directories(katyusha_cab_check PRIVATE ${CMAKE_SOURCE_DIR}/common)
set_target_properties(katyusha_cab_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The Balam's impact marker's pure part (src/barga_aim.h: the cannon's sweep, the combo's availability, the hit spheres,
# the reach arcs; the tables tools/gen_barga_reach.py), offline. cmake --build build --target barga_aim_check
add_executable(barga_aim_check EXCLUDE_FROM_ALL tools/barga_aim_check.cpp)
target_compile_options(barga_aim_check PRIVATE /W4 /WX /utf-8 /permissive-)
target_include_directories(barga_aim_check PRIVATE ${CMAKE_SOURCE_DIR}/src)
set_target_properties(barga_aim_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The gunship's muzzle (src/gunmuzzle.h) on the circles it flies: no round's line through its airframe, its start where the
# muzzle is when it leaves, against the old origin start and the shell's stock wait, offline (tools/gunship_muzzle_check.cpp).
# Not part of the plugin build: cmake --build build --target gunship_muzzle_check && build\gunship_muzzle_check.exe
add_executable(gunship_muzzle_check EXCLUDE_FROM_ALL tools/gunship_muzzle_check.cpp)
target_compile_options(gunship_muzzle_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(gunship_muzzle_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The bullets' candidate collector's verdict for the plugin's jets (src/ownround.h): a jet's own round never on its own
# airframe (its object or any of its own body ids), wingmen as before, all else stock, offline (tools/own_round_check.cpp).
# Not part of the plugin build: cmake --build build --target own_round_check && build\own_round_check.exe
add_executable(own_round_check EXCLUDE_FROM_ALL tools/own_round_check.cpp)
target_compile_options(own_round_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(own_round_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The exhausts' frame (src/exhaust_pose.h): a jet flown frame by frame in the game's order, its flame's root against its
# nozzle as drawn, before / after carrying the bone record to this frame (tools/exhaust_pose_check.cpp). Not part of the
# plugin build: cmake --build build --target exhaust_pose_check && build\exhaust_pose_check.exe
add_executable(exhaust_pose_check EXCLUDE_FROM_ALL tools/exhaust_pose_check.cpp)
target_compile_options(exhaust_pose_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(exhaust_pose_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The exhausts' nozzles read off the model (src/exhaust_nozzles.h: its nozzle bones, the stock models' src/nozzles_gen.h)
# and placed where the game draws them, a carrier's tilting pods too (tools/exhaust_nozzles_check.cpp). Not part of the
# plugin build: cmake --build build --target exhaust_nozzles_check && build\exhaust_nozzles_check.exe
add_executable(exhaust_nozzles_check EXCLUDE_FROM_ALL tools/exhaust_nozzles_check.cpp)
target_compile_options(exhaust_nozzles_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(exhaust_nozzles_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The arrival's smoke (src/smoke_trail.h): a jet arriving, its trail laid and drawn as the stock LineStripObject does,
# the smoke's head on its nozzle and every node where it was laid (tools/smoke_trail_check.cpp). Not part of the plugin build:
# cmake --build build --target smoke_trail_check && build\smoke_trail_check.exe
add_executable(smoke_trail_check EXCLUDE_FROM_ALL tools/smoke_trail_check.cpp)
target_compile_options(smoke_trail_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(smoke_trail_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The gun stabilizer (src/stab.h) on a hull driven over bumps and through turns against the stock aim axis step, the
# gun's world pointing error with and without it, offline (tools/stab_check.cpp). Not part of the plugin build:
# cmake --build build --target stab_check && build\stab_check.exe
add_executable(stab_check EXCLUDE_FROM_ALL tools/stab_check.cpp)
target_compile_options(stab_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(stab_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_executable(stab_native_readback_test EXCLUDE_FROM_ALL tests/stab_native_readback_test.cpp)
target_include_directories(stab_native_readback_test PRIVATE src common)
target_link_libraries(stab_native_readback_test PRIVATE edf6common)
target_compile_options(stab_native_readback_test PRIVATE /W4 /WX /utf-8 /permissive-)

# The Proteus rework's rules (src/proteus_logic.h: the stances and their stagger, the shield's heat / HP / break / refill,
# who operates each stock weapon mount, the step height) offline (tools/proteus_check.cpp). Not part of the plugin build:
# cmake --build build --target proteus_check && build\proteus_check.exe
# The hit prediction's intercept and window logic (tools/hit_predict_check.cpp, src/hit_predict.h).
add_executable(hit_predict_check EXCLUDE_FROM_ALL tools/hit_predict_check.cpp)
target_compile_options(hit_predict_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(hit_predict_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The shared rubble pass (tools/rubble_pass_check.cpp, src/rubble_pass.h).
add_executable(rubble_pass_check EXCLUDE_FROM_ALL tools/rubble_pass_check.cpp)
target_compile_options(rubble_pass_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(rubble_pass_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# BodyMark's test order on real memory (tools/body_mark_check.cpp, src/body506.cpp).
add_executable(body_mark_check EXCLUDE_FROM_ALL tools/body_mark_check.cpp)
target_link_libraries(body_mark_check PRIVATE edf6common_dyn)
target_compile_options(body_mark_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(body_mark_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The gunner seats' shared enemy points (tools/enemy_points_check.cpp, common/edf/enemy_points.h).
add_executable(enemy_points_check EXCLUDE_FROM_ALL tools/enemy_points_check.cpp)
target_include_directories(enemy_points_check PRIVATE common)
target_compile_options(enemy_points_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(enemy_points_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The soldiers' frame grid (tools/npc_grid_check.cpp, common/edf/npc_grid.h + src/npc_grid.h): its answers are the brute-force scans'.
add_executable(npc_grid_check EXCLUDE_FROM_ALL tools/npc_grid_check.cpp)
target_include_directories(npc_grid_check PRIVATE common)
target_compile_options(npc_grid_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(npc_grid_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The battle-size tables' key index (tools/hash_index_check.cpp, common/edf/hash_index.h).
add_executable(hash_index_check EXCLUDE_FROM_ALL tools/hash_index_check.cpp)
target_include_directories(hash_index_check PRIVATE common)
target_compile_options(hash_index_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(hash_index_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# Fire that cannot hurt its target held (tools/wasted_fire_check.cpp, src/wasted_fire.h).
add_executable(wasted_fire_check EXCLUDE_FROM_ALL tools/wasted_fire_check.cpp)
target_include_directories(wasted_fire_check PRIVATE common)
target_compile_options(wasted_fire_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(wasted_fire_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# What the charge drones and the gunship go for and when a charge drone gives up (tools/air_chase_check.cpp,
# src/air_chase.h). Not part of the plugin build.
add_executable(air_chase_check EXCLUDE_FROM_ALL tools/air_chase_check.cpp)
target_compile_options(air_chase_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(air_chase_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The NPC helis' rotor clearance offline (tools/rotor_clear_check.cpp, src/rotor_clear.h). Not part of the plugin build.
add_executable(rotor_clear_check EXCLUDE_FROM_ALL tools/rotor_clear_check.cpp)
target_compile_options(rotor_clear_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(rotor_clear_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The flyers' soft edge's rules offline (tools/airbound_check.cpp, src/airbound.h). Not part of the plugin build.
add_executable(airbound_check EXCLUDE_FROM_ALL tools/airbound_check.cpp)
target_compile_options(airbound_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(airbound_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

add_executable(proteus_check EXCLUDE_FROM_ALL tools/proteus_check.cpp)
target_compile_options(proteus_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(proteus_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# NPC jets against buildings, offline (tools/jet_obstacle_sim.cpp): the plugin's own jet_flight.cpp, jet_combat.cpp and
# body506.cpp against a stand-in world of flat ground and box buildings; tools/jet_obstacle_view.py draws its trace.
# jet_obstacle_sim_before: the same with Wing's Ahead call and Strike's InSight test cut out of copies of the two files,
# to show what they change. Not part of the plugin build:
# cmake --build build --target jet_obstacle_sim jet_obstacle_sim_before
file(READ src/jet_flight.cpp EDF6_SIM_FLIGHT)
file(READ src/jet_combat.cpp EDF6_SIM_COMBAT)
string(REPLACE "    Ahead(j,pos,ms);\n" "" EDF6_SIM_FLIGHT_BEFORE "${EDF6_SIM_FLIGHT}")
string(REPLACE " && InSight(pos,lead)" "" EDF6_SIM_COMBAT_BEFORE "${EDF6_SIM_COMBAT}")
set(EDF6_SIMS jet_obstacle_sim)
add_executable(jet_obstacle_sim EXCLUDE_FROM_ALL tools/jet_obstacle_sim.cpp src/jet_flight.cpp src/jet_combat.cpp src/jet_sortie.cpp src/body506.cpp)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/jet_flight.cpp src/jet_combat.cpp)
# The cut not found (the code moved): no "before" build, never a failed configure of the plugin's own.
if(EDF6_SIM_FLIGHT_BEFORE STREQUAL EDF6_SIM_FLIGHT OR EDF6_SIM_COMBAT_BEFORE STREQUAL EDF6_SIM_COMBAT)
    message(WARNING "jet_obstacle_sim_before skipped: the Ahead call or the InSight test is no longer where the copy cuts it")
else()
    file(WRITE "${CMAKE_BINARY_DIR}/sim/jet_flight_before.cpp" "${EDF6_SIM_FLIGHT_BEFORE}")
    file(WRITE "${CMAKE_BINARY_DIR}/sim/jet_combat_before.cpp" "${EDF6_SIM_COMBAT_BEFORE}")
    add_executable(jet_obstacle_sim_before EXCLUDE_FROM_ALL tools/jet_obstacle_sim.cpp "${CMAKE_BINARY_DIR}/sim/jet_flight_before.cpp"
                   "${CMAKE_BINARY_DIR}/sim/jet_combat_before.cpp" src/jet_sortie.cpp src/body506.cpp)
    list(APPEND EDF6_SIMS jet_obstacle_sim_before)
endif()
foreach(sim ${EDF6_SIMS})
    target_include_directories(${sim} PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
    target_link_libraries(${sim} PRIVATE edf6common)
    target_compile_options(${sim} PRIVATE /W3 /utf-8 /permissive-)
    target_compile_definitions(${sim} PRIVATE _CRT_SECURE_NO_WARNINGS)
    set_target_properties(${sim} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
endforeach()

# The cockpit's warnings offline (tools/warn_check.cpp): the ground-proximity cases, the launch detection, the callouts'
# scheduler, and every warning sound written out as a WAV (no sound played). Not part of the plugin build:
# cmake --build build --target warn_check && build\warn_check.exe
add_executable(warn_check EXCLUDE_FROM_ALL tools/warn_check.cpp src/warn.cpp)
target_include_directories(warn_check PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(warn_check PRIVATE edf6common xaudio2 sapi ole32)
target_compile_options(warn_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(warn_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The ground vehicles' sounds offline (tools/vsound_check.cpp): every clip src/vsynth.h makes written out as a WAV, their
# levels and loops measured, src/vehmix.h's rules against cases, a tank's scenario mixed down (no sound played). Not part
# of the plugin build: cmake --build build --target vsound_check && build\vsound_check.exe
add_executable(vsound_check EXCLUDE_FROM_ALL tools/vsound_check.cpp)
target_include_directories(vsound_check PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(vsound_check PRIVATE edf6common xaudio2 sapi ole32)
target_compile_options(vsound_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(vsound_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The shared disc: its codec (budget, loss, damaged packets; 77 without Windows' AAC transforms) and which process tree a
# source is (the game and its launcher never).
add_executable(disc_codec_test tests/disc_codec_test.cpp src/disc_codec.cpp)
target_link_libraries(disc_codec_test PRIVATE ole32 mfplat mfuuid wmcodecdspuuid)
add_executable(disc_source_test tests/disc_source_test.cpp)
foreach(disc_test disc_codec disc_source)
    target_compile_options(${disc_test}_test PRIVATE /W4 /WX /utf-8 /permissive-)
    add_test(NAME ${disc_test} COMMAND ${disc_test}_test)
endforeach()
set_tests_properties(disc_codec PROPERTIES SKIP_RETURN_CODE 77)
# The same against this machine's sound (tools/disc_live_check.cpp): starts itself as a quiet tone player, finds it among
# the sounding apps, captures it through a restart, and nothing of its own. Needs an audio output, no ctest:
# cmake --build build --target disc_live_check && build\disc_live_check.exe --audible   (plays tones aloud: ask first)
add_executable(disc_live_check EXCLUDE_FROM_ALL tools/disc_live_check.cpp src/disc_source.cpp src/disc_capture.cpp src/disc_codec.cpp
    src/disc_output.cpp)
target_include_directories(disc_live_check PRIVATE src common)
target_link_libraries(disc_live_check PRIVATE edf6common ole32 xaudio2 mmdevapi mfplat mfuuid wmcodecdspuuid version)
target_compile_options(disc_live_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(disc_live_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# How many engine voices XAudio2 carries and at what CPU (tools/jet_voice_bench.cpp): needs an audio output, no ctest.
# cmake --build build --target jet_voice_bench && build\jet_voice_bench.exe
add_executable(jet_voice_bench EXCLUDE_FROM_ALL tools/jet_voice_bench.cpp)
target_include_directories(jet_voice_bench PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(jet_voice_bench PRIVATE edf6common xaudio2 sapi ole32)
target_compile_options(jet_voice_bench PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(jet_voice_bench PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The EMC's charged beam offline (tools/emc_check.cpp: src/emc_plan.h's trigger cycle, damage budget and the scan along the
# beam against a stand-in line of buildings and a hill). Not part of the plugin build:
# cmake --build build --target emc_check && build\emc_check.exe
add_executable(emc_check EXCLUDE_FROM_ALL tools/emc_check.cpp)
target_compile_options(emc_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(emc_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The ultimate strike's show offline (tools/ultimate_check.cpp: src/ultimate_plan.h's timeline, seeded replay, area and load).
# Not part of the plugin build:
# cmake --build build --target ultimate_check && build\ultimate_check.exe
add_executable(ultimate_check EXCLUDE_FROM_ALL tools/ultimate_check.cpp)
target_compile_options(ultimate_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(ultimate_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The Andryusha's fuses and bomblets offline (tools/andryusha_check.cpp: src/andryusha.h; docs/re/andryusha-re.md).
# cmake --build build --target andryusha_check && build\andryusha_check.exe
add_executable(andryusha_check EXCLUDE_FROM_ALL tools/andryusha_check.cpp)
target_compile_options(andryusha_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(andryusha_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The long-range barrages offline (tools/barrage_check.cpp: src/barrage_plan.h's rounds, curves and replay).
# cmake --build build --target barrage_check && build\barrage_check.exe
add_executable(barrage_check EXCLUDE_FROM_ALL tools/barrage_check.cpp)
target_compile_options(barrage_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(barrage_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The sorties' geometry offline (tools/sortie_check.cpp: src/sortie_plan.h's pass line, carpet, lap and circle).
# cmake --build build --target sortie_check && build\sortie_check.exe
add_executable(sortie_check EXCLUDE_FROM_ALL tools/sortie_check.cpp)
target_compile_options(sortie_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(sortie_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# Where a sound is heard from the camera offline (tools/sound_place_check.cpp, src/sound_place.h: SoundAt's arithmetic,
# a still sound given no velocity). cmake --build build --target sound_place_check && build\sound_place_check.exe
add_executable(sound_place_check EXCLUDE_FROM_ALL tools/sound_place_check.cpp)
target_compile_options(sound_place_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(sound_place_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# Where a sound goes among the speakers offline (tools/surround_check.cpp, src/surround.h: jetaudio.cpp's output matrices
# for stereo, 2.1, quad, 5.1 and 7.1). cmake --build build --target surround_check && build\surround_check.exe
add_executable(surround_check EXCLUDE_FROM_ALL tools/surround_check.cpp)
target_compile_options(surround_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(surround_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The ground guns' War Thunder layers offline (tools/sound_event_check.cpp, src/sound_event.h: vehsound.cpp's events).
# cmake --build build --target sound_event_check && build\sound_event_check.exe
add_executable(sound_event_check EXCLUDE_FROM_ALL tools/sound_event_check.cpp)
target_compile_options(sound_event_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(sound_event_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The sample autocannons' burst offline (tools/autocannon_render.cpp): the sound before and after as WAVs in a directory
# given it, and their peak, loudness, bands, attack and voices measured. Plays nothing.
# cmake --build build --target autocannon_render && build\autocannon_render.exe assets\sound\wt tmp\autocannon
add_executable(autocannon_render EXCLUDE_FROM_ALL tools/autocannon_render.cpp)
target_include_directories(autocannon_render PRIVATE src)
target_compile_options(autocannon_render PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(autocannon_render PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# An NPC wing's engine lever and afterburner offline (tools/wing_engine_check.cpp, src/wing_engine.h: jet_flight.cpp JetSteer).
# cmake --build build --target wing_engine_check && build\wing_engine_check.exe
add_executable(wing_engine_check EXCLUDE_FROM_ALL tools/wing_engine_check.cpp)
target_compile_options(wing_engine_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(wing_engine_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The engines' War Thunder layers offline (tools/sound_engine_check.cpp, src/sound_engine.h: jetsound.cpp and vehsound.cpp).
# cmake --build build --target sound_engine_check && build\sound_engine_check.exe
add_executable(sound_engine_check EXCLUDE_FROM_ALL tools/sound_engine_check.cpp)
target_compile_options(sound_engine_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(sound_engine_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The jets' engines mixed together offline (tools/jet_mix_check.cpp, src/jet_mix.h: jetsound.cpp's Mix): the far
# rolloff, the fades, the ranking. cmake --build build --target jet_mix_check && build\jet_mix_check.exe
add_executable(jet_mix_check EXCLUDE_FROM_ALL tools/jet_mix_check.cpp)
target_compile_options(jet_mix_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(jet_mix_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The aircraft's HUD drawn offline (tools/hud_view.cpp: src/hud.cpp and its parts hud_*.cpp against a stand-in image whose draw functions record;
# tools/hud_view.py makes the PNGs): the warnings' layout to look at. Not part of the plugin build:
# cmake --build build --target hud_view && build\hud_view.exe && python tools\hud_view.py %TEMP%\edf6_hud_view
add_executable(hud_view EXCLUDE_FROM_ALL tools/hud_view.cpp)
target_include_directories(hud_view PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(hud_view PRIVATE edf6common)
target_compile_options(hud_view PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(hud_view PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The HUD's string table offline (tools/hudtext_check.cpp: src/hudtext.h): every text in every language, the same printf
# arguments as the English, the run-time words, the language picked from the game and the ini. Not part of the plugin build:
# cmake --build build --target hudtext_check && build\hudtext_check.exe
add_executable(hudtext_check EXCLUDE_FROM_ALL tools/hudtext_check.cpp)
target_compile_options(hudtext_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(hudtext_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The map view's camera and grid math (src/map_cam.h: the eye, the drag that grabs the ground, the zoom's limits, the
# grid's reach), offline (tools/map_cam_check.cpp). Not part of the plugin build:
# cmake --build build --target map_cam_check && build\map_cam_check.exe
add_executable(map_cam_check EXCLUDE_FROM_ALL tools/map_cam_check.cpp)
target_compile_options(map_cam_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(map_cam_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The map's NPC commands (src/mapcmd_logic.h: the pointer's ground point, the box / click / cycle selection, the keys,
# the guard formation),
# offline (tools/map_cmd_check.cpp). Not part of the plugin build:
# cmake --build build --target map_cmd_check && build\map_cmd_check.exe
add_executable(map_cmd_check EXCLUDE_FROM_ALL tools/map_cmd_check.cpp)
target_compile_options(map_cmd_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(map_cmd_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The squads' transports' rules (src/transport_logic.h) offline: phases, drop points, the paratroop stick and canopy.
# The transports executed (src/transport.cpp against a world model: trips, an assault, WITHDRAW, the paratroop drop).
add_executable(transport_runtime_test EXCLUDE_FROM_ALL tests/transport_runtime_test.cpp)
target_link_libraries(transport_runtime_test PRIVATE edf6common)
target_include_directories(transport_runtime_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_compile_options(transport_runtime_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME transport_runtime COMMAND transport_runtime_test)
# The one object reference and liveness test (src/objref.h, docs/re/objref-re.md) on forged control blocks.
add_executable(objref_test EXCLUDE_FROM_ALL tests/objref_test.cpp)
target_link_libraries(objref_test PRIVATE edf6common)
target_include_directories(objref_test PRIVATE src common)
target_compile_options(objref_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME objref COMMAND objref_test)
add_executable(airdrop_check EXCLUDE_FROM_ALL tools/airdrop_check.cpp)
target_compile_options(airdrop_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(airdrop_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The squads riding along with the player, the seats by distance, DISMOUNT ALL's choices (src/ride_along.h; test site #45).
add_executable(ride_along_check EXCLUDE_FROM_ALL tools/ride_along_check.cpp)
target_compile_options(ride_along_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(ride_along_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_executable(transport_check EXCLUDE_FROM_ALL tools/transport_check.cpp)
target_compile_options(transport_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(transport_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The Depth Crawler's driving on a floor, a wall and a ceiling (src/crawl_logic.h), offline (tools/crawl_check.cpp).
# Not part of the plugin build:
# cmake --build build --target crawl_check && build\crawl_check.exe
add_executable(crawl_check EXCLUDE_FROM_ALL tools/crawl_check.cpp)
target_compile_options(crawl_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(crawl_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# EDF4.1's ObjectAction on its fortress (src/edf41fortress_action.h), offline (tools/edf41_fortress_check.cpp): 4.1's seven
# actions run as 4.1 runs them, none through MovingFortress's own table (M117 crash, docs/feedback/feedback-2026-10-18-edf41-m16-crash.md).
add_executable(edf41_fortress_check EXCLUDE_FROM_ALL tools/edf41_fortress_check.cpp)
target_compile_options(edf41_fortress_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(edf41_fortress_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# Exercise the production installer and patched vtable slots with the optional Hector AI disabled and enabled.
add_executable(edf41fortress_runtime_test EXCLUDE_FROM_ALL tests/edf41fortress_runtime_test.cpp)
target_link_libraries(edf41fortress_runtime_test PRIVATE edf6common)
target_include_directories(edf41fortress_runtime_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_compile_options(edf41fortress_runtime_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME edf41fortress_runtime COMMAND edf41fortress_runtime_test)
# EDF4.1 Hector's arm gate and back-off cycle (src/hector_ai.h), offline (tools/hector_ai_check.cpp). Not part of the plugin build:
# cmake --build build --target hector_ai_check && build\hector_ai_check.exe
add_executable(hector_ai_check EXCLUDE_FROM_ALL tools/hector_ai_check.cpp)
target_compile_options(hector_ai_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(hector_ai_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# What the map marks of the friendly side (src/map_marks.h: team 5's walk, the aircraft's icon), offline
# (tools/map_marks_check.cpp). Not part of the plugin build:
# cmake --build build --target map_marks_check && build\map_marks_check.exe
add_executable(map_marks_check EXCLUDE_FROM_ALL tools/map_marks_check.cpp)
target_compile_options(map_marks_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(map_marks_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The HUD's switch cues (src/hud_cue.h: the banner of a store / aim-mode switch, a store's picture), offline
# (tools/hud_cue_check.cpp). Not part of the plugin build:
# cmake --build build --target hud_cue_check && build\hud_cue_check.exe
add_executable(hud_cue_check EXCLUDE_FROM_ALL tools/hud_cue_check.cpp)
target_compile_options(hud_cue_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(hud_cue_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The NPC AI's decisions (src/npc_logic.h: fire lanes, arms, crowding, the combat spot, squads, the mark, the way back to a
# post) offline (tools/npc_ai_check.cpp). Not part of the plugin build:
# cmake --build build --target npc_ai_check && build\npc_ai_check.exe
# The NPCs' backpack weapons (src/npc_backpack.h, src/npc_pack_table.h; docs/re/npc-backpack-re.md) offline:
# cmake --build build --target npc_backpack_check && build\npc_backpack_check.exe
add_executable(npc_backpack_check EXCLUDE_FROM_ALL tools/npc_backpack_check.cpp)
target_include_directories(npc_backpack_check PRIVATE src)
target_compile_options(npc_backpack_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(npc_backpack_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# Execute the production native slot reader and all readiness/state-machine gates against recording entry points.
add_executable(npc_backpack_native_check EXCLUDE_FROM_ALL tools/npc_backpack_native_check.cpp)
target_include_directories(npc_backpack_native_check PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(npc_backpack_native_check PRIVATE edf6common)
target_compile_options(npc_backpack_native_check PRIVATE /W4 /WX /utf-8 /permissive-)
add_executable(npc_ai_check EXCLUDE_FROM_ALL tools/npc_ai_check.cpp)
target_compile_options(npc_ai_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(npc_ai_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The soldiers' own dashes (src/npc_mobility.h; docs/re/npc-mobility-re.md) offline:
# cmake --build build --target npc_mobility_check && build\npc_mobility_check.exe
add_executable(npc_mobility_check EXCLUDE_FROM_ALL tools/npc_mobility_check.cpp)
target_compile_options(npc_mobility_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(npc_mobility_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The Primer creatures' pose code run offline (tools/primer_pose_view.py, tools/primer_chain_view.py render it):
# not part of the plugin.
add_executable(primer_pose_sim tools/primer_pose_sim.cpp)
target_compile_options(primer_pose_sim PRIVATE /utf-8)
set_target_properties(primer_pose_sim PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The Primer creatures' flight and fight run without the game (tools/primer_flight_sim.cpp): the plugin's own
# primer.cpp and the jets' flight code against a stand-in world; tools/primer_trace_view.py draws its trace.
add_executable(primer_flight_sim tools/primer_flight_sim.cpp src/primer.cpp src/jet_flight.cpp src/body506.cpp)
target_compile_options(primer_flight_sim PRIVATE /utf-8)
target_link_libraries(primer_flight_sim PRIVATE edf6common)
set_target_properties(primer_flight_sim PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

include(CTest)
if(BUILD_TESTING)
    add_executable(primer_ballistics_test tools/primer_ballistics_test.cpp)
    add_test(NAME primer_ballistics COMMAND primer_ballistics_test)
    add_test(NAME primer_lifecycle COMMAND primer_flight_sim --selftest)
endif()
enable_testing()
target_sources(EDF6VehicleCrew PRIVATE src/unit_step.cpp src/unit_stats.cpp src/wheel_probe.cpp)
add_executable(wheel_probe_test EXCLUDE_FROM_ALL tests/wheel_probe_test.cpp)
target_include_directories(wheel_probe_test PRIVATE src common)
target_compile_options(wheel_probe_test PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
target_compile_definitions(wheel_probe_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(wheel_probe_test PRIVATE edf6common)
add_test(NAME wheel_probe COMMAND wheel_probe_test "${EDF6_NATIVE_DLL}")
set_tests_properties(wheel_probe PROPERTIES TIMEOUT 170 SKIP_RETURN_CODE 77)
add_executable(unit_stats_test EXCLUDE_FROM_ALL tests/unit_stats_test.cpp)
target_include_directories(unit_stats_test PRIVATE src common)
target_compile_options(unit_stats_test PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
target_compile_definitions(unit_stats_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
add_test(NAME unit_stats COMMAND unit_stats_test "${EDF6_NATIVE_DLL}")
set_tests_properties(unit_stats PROPERTIES TIMEOUT 170 SKIP_RETURN_CODE 77)
foreach(name unit_step seat_pick perf_bodies perf_wake)
    add_executable(${name}_test EXCLUDE_FROM_ALL tests/${name}_test.cpp)
    target_include_directories(${name}_test PRIVATE src common)
    target_compile_options(${name}_test PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
    target_compile_definitions(${name}_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    add_test(NAME ${name} COMMAND ${name}_test)
    set_tests_properties(${name} PROPERTIES TIMEOUT 170)
endforeach()
target_sources(perf_bodies_test PRIVATE src/perf_bodies.cpp src/perf_wake.cpp)
target_link_libraries(perf_bodies_test PRIVATE edf6common)
target_compile_definitions(perf_bodies_test PRIVATE EDF6_TEST_AIRCRAFT_CLASS=1)
target_sources(seat_pick_test PRIVATE src/vehicle_target.cpp)
target_compile_definitions(seat_pick_test PRIVATE EDF6_SEAT_PICK_TEST)
target_link_libraries(seat_pick_test PRIVATE edf6common)
add_executable(support_spawn_test tests/support_spawn_test.cpp)
target_include_directories(support_spawn_test PRIVATE common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_compile_options(support_spawn_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME support_spawn COMMAND support_spawn_test)
# A diagnostic logged once per distinct answer (src/log_once.h: heli.cpp LogSea) offline.
add_executable(log_once_test tests/log_once_test.cpp)
target_compile_options(log_once_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME log_once COMMAND log_once_test)
# The debug spawn tool's catalog, menu and placement (src/debug_spawn.h) offline.
add_executable(debug_spawn_test tests/debug_spawn_test.cpp)
target_compile_options(debug_spawn_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME debug_spawn COMMAND debug_spawn_test)
# The test range's 「摆放」 panel on the M map (src/range_place.h) offline.
add_executable(range_place_test tests/range_place_test.cpp)
target_compile_options(range_place_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME range_place COMMAND range_place_test)
add_executable(sightzoom_test tests/sightzoom_test.cpp)
target_link_libraries(sightzoom_test PRIVATE edf6common)
target_compile_options(sightzoom_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME sightzoom COMMAND sightzoom_test)
# The stock crosshair held back under a vehicle sight's field (src/scope_hold.h, infantryscope.cpp CrossDrawHook).
add_executable(scope_crosshair_test tests/scope_crosshair_test.cpp src/scope_pip_gpu.cpp)
target_link_libraries(scope_crosshair_test PRIVATE edf6common d3d11 d3dcompiler)
target_compile_options(scope_crosshair_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME scope_crosshair COMMAND scope_crosshair_test)
# The picture-in-picture scope's production flow (src/infantryscope.cpp InfantryScope=2: the camera step, the HUD's lens
# flag, the world's end on a D3D11 WARP device).
add_executable(infantry_scope_pip_test tests/infantry_scope_pip_test.cpp src/scope_pip_gpu.cpp)
target_link_libraries(infantry_scope_pip_test PRIVATE edf6common d3d11 d3dcompiler)
target_compile_options(infantry_scope_pip_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME infantry_scope_pip COMMAND infantry_scope_pip_test)
set_tests_properties(infantry_scope_pip PROPERTIES TIMEOUT 90)
# The picture-in-picture scope's lens view (src/scope_lens.cpp: viewport 3's camera, viewport 0's tail in place and the
# lens command) on a stand-in of the engine's System and recording (its native anchors: scope_lens_native below).
add_executable(scope_lens_test tests/scope_lens_test.cpp src/picture_shadow.cpp)
target_link_libraries(scope_lens_test PRIVATE edf6common)
target_compile_options(scope_lens_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME scope_lens COMMAND scope_lens_test)
# The camcorder's pure part (src/camcorder_logic.h): modes, flight, follow, the picture-in-picture's rectangle, pacing.
add_executable(camcorder_logic_test tests/camcorder_logic_test.cpp)
target_include_directories(camcorder_logic_test PRIVATE src)
target_compile_options(camcorder_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME camcorder_logic COMMAND camcorder_logic_test)
add_executable(screen_view_test tests/screen_view_test.cpp)
target_compile_options(screen_view_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME screen_view COMMAND screen_view_test)
add_executable(highcam_input_test EXCLUDE_FROM_ALL tests/highcam_input_test.cpp)
target_include_directories(highcam_input_test PRIVATE src common)
target_link_libraries(highcam_input_test PRIVATE edf6common user32)
target_compile_options(highcam_input_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME highcam_input COMMAND highcam_input_test)
add_executable(turret_cam_runtime_check EXCLUDE_FROM_ALL tools/turret_cam_runtime_check.cpp src/rounds.cpp src/launcher.cpp)
target_include_directories(turret_cam_runtime_check PRIVATE src common)
target_link_libraries(turret_cam_runtime_check PRIVATE edf6common user32)
target_compile_options(turret_cam_runtime_check PRIVATE /Gy /W4 /WX /utf-8 /permissive-)
target_link_options(turret_cam_runtime_check PRIVATE /OPT:REF)
add_test(NAME turret_cam_runtime COMMAND turret_cam_runtime_check)
add_executable(boarding_hit_test tests/boarding_hit_test.cpp)
target_link_libraries(boarding_hit_test PRIVATE edf6common)
target_compile_options(boarding_hit_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME boarding_hit COMMAND boarding_hit_test)

# src/airstrike.cpp without a running game: the player predicates, the flown supports' entry planner, the strikes of the
# map's bar, the retired support rows, the stock radio calls left native.
add_executable(airstrike_test tests/airstrike_test.cpp)
target_link_libraries(airstrike_test PRIVATE edf6common)
target_include_directories(airstrike_test PRIVATE third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_compile_options(airstrike_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME airstrike COMMAND airstrike_test)
add_executable(support_entry_test tests/support_entry_test.cpp)
target_compile_options(support_entry_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME support_entry COMMAND support_entry_test)
# The support units' arrival / departure as seen (src/support_arrival_logic.h, 2026-12-12): the paradrop's fall, the landing
# point, the drill transport's boring out / in, the aircraft's deletion out of sight.
add_executable(support_arrival_test tests/support_arrival_test.cpp)
target_compile_options(support_arrival_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME support_arrival COMMAND support_arrival_test)
# A jet's marked gun run flown offline (src/strike_path.h; 2026-11-29: no lap, onto its lane by the window).
add_executable(strike_path_test tests/strike_path_test.cpp)
target_compile_options(strike_path_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME strike_path COMMAND strike_path_test)
# An Arsenal Bird's M101 strafing its mother's line flown offline (src/drone_strafe_logic.h; 2026-11-30).
add_executable(drone_strafe_test tests/drone_strafe_test.cpp)
target_compile_options(drone_strafe_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME drone_strafe COMMAND drone_strafe_test)
# A flight's plan before it comes in: lanes, layers, the dive's floor, level bombing, traffic (src/flight_plan.h).
add_executable(flight_plan_test tests/flight_plan_test.cpp)
target_compile_options(flight_plan_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME flight_plan COMMAND flight_plan_test)
# The Havok group filter's info as EDF.dll packs and tests it, and the Arsenal Bird's family kept in one group
# (src/collision_group_logic.h, docs/re/havok-group-filter-re.md).
add_executable(collision_group_test tests/collision_group_test.cpp)
target_compile_options(collision_group_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME collision_group COMMAND collision_group_test)
# A giant among what an aircraft's obstacle ray meets: the met body's own world box (src/aircraft_obstacle_logic.h).
add_executable(aircraft_obstacle_test tests/aircraft_obstacle_test.cpp)
target_compile_options(aircraft_obstacle_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME aircraft_obstacle COMMAND aircraft_obstacle_test)
add_executable(hull_boxes_test tests/hull_boxes_test.cpp)
target_compile_options(hull_boxes_test PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
add_test(NAME hull_boxes COMMAND hull_boxes_test)
set_tests_properties(hull_boxes PROPERTIES TIMEOUT 170)
# The paratroop plane's passes along one straight line through its drop point (src/ferry_line.h; 2026-10-10).
add_executable(ferry_line_test tests/ferry_line_test.cpp)
target_compile_options(ferry_line_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME ferry_line COMMAND ferry_line_test)
# The support configuration's parse and validation, and the ini it really reads (src/support_config.cpp).
add_executable(support_config_test tests/support_config_test.cpp)
target_compile_options(support_config_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME support_config COMMAND support_config_test)
# The out-of-game loadouts' pure logic: preset / round-mix syntax, the per-tank ratio allocation, generated file names
# (src/support_loadout.h; docs/plans/feature-2026-10-09-loadout-editor.md).
add_executable(support_loadout_test tests/support_loadout_test.cpp)
target_compile_options(support_loadout_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME support_loadout COMMAND support_loadout_test)
# The custom ground vehicles' rules and real speed (src/ground_loadout.h, src/ground_drive_logic.h;
# docs/plans/feature-2026-12-01-ground-custom.md).
add_executable(ground_loadout_test tests/ground_loadout_test.cpp)
target_compile_options(ground_loadout_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME ground_loadout COMMAND ground_loadout_test)
# The room / HQ loadout menu's model, navigation, save and snapshot (src/room_menu.h; docs/plans/feature-2026-10-12-room-loadout-menu.md).
add_executable(room_menu_test tests/room_menu_test.cpp)
target_compile_options(room_menu_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME room_menu COMMAND room_menu_test)
# The room / HQ 3D preview's pure logic (src/room_preview_logic.h: menu SGO / class / weapons, colours, the Desc rewrite,
# the camera shift, the planner; docs/re/room-3d-preview-re.md plan A).
add_executable(room_preview_test tests/room_preview_test.cpp)
target_compile_options(room_preview_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME room_preview COMMAND room_preview_test)
# The preview's placement in a design rect and its camera presets (src/preview_camera.h; docs/re/room-3d-preview-re.md 6.2).
add_executable(preview_camera_test tests/preview_camera_test.cpp)
target_compile_options(preview_camera_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME preview_camera COMMAND preview_camera_test)
# The world map mission select's pure logic (src/worldmap_logic.h + the generated src/worldmap.inc: the table,
# projection, view, routes, marker fan, picking; docs/plans/plan-2026-11-10-worldmap.md).
add_executable(worldmap_test tests/worldmap_test.cpp)
target_compile_options(worldmap_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME worldmap COMMAND worldmap_test)
# Draw both map passes off screen, testing the actual clip, margins and launch pixels.
add_executable(menu_render_test EXCLUDE_FROM_ALL tests/menu_render_test.cpp src/ui_gpu.cpp src/ui_text.cpp src/armory_draw.cpp)
target_include_directories(menu_render_test PRIVATE src common)
target_compile_options(menu_render_test PRIVATE /W4 /WX /utf-8 /permissive-)
target_link_libraries(menu_render_test PRIVATE d3d11 d3dcompiler dxgi gdi32 user32)
add_test(NAME worldmap_render COMMAND menu_render_test)
# Check the four UI languages against the original fonts, in memory only.
add_test(NAME menu_text_fonts COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_SOURCE_DIR}/tests/menu_text_fonts.py"
         $<TARGET_FILE:menu_render_test> "${EDF6_GAME_DIR}")
set_tests_properties(worldmap_render menu_text_fonts PROPERTIES SKIP_RETURN_CODE 77)
# The base map tiles file's reader and WIC decoder (src/worldmap_tiles.cpp); run as the test worldmap_tiles below.
add_executable(worldmap_tiles_test tests/worldmap_tiles_test.cpp src/worldmap_tiles.cpp)
target_compile_options(worldmap_tiles_test PRIVATE /W4 /WX /utf-8 /permissive-)
target_link_libraries(worldmap_tiles_test PRIVATE windowscodecs ole32)
# The EDF4.1 outfit's pure logic (src/outfit41_logic.h: its files, the stored choice, the popup's layout).
add_executable(outfit41_test tests/outfit41_test.cpp)
target_include_directories(outfit41_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(outfit41_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME outfit41 COMMAND outfit41_test)
# The weapon records' pure part (src/weapon_records_logic.h): the site list's own consistency, the relocated constants,
# the sidecar's format, the mirror between the block's table and the relocated one.
add_executable(weapon_records_test tests/weapon_records_test.cpp)
target_include_directories(weapon_records_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(weapon_records_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME weapon_records COMMAND weapon_records_test)
# The new classes' pure part (src/sgo_build_logic.h, src/soldier_classes_logic.h): SGO blocks read back with the
# game's accessor arithmetic, the classes 4 / 5 against the plan, the refusals, the play count stub.
add_executable(soldier_classes_test tests/soldier_classes_test.cpp)
target_include_directories(soldier_classes_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(soldier_classes_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME soldier_classes COMMAND soldier_classes_test)
# The new classes' pure part (src/soldier_type_logic.h): the script mapping, the nameplate and damage colours, the damage
# colour stub's bytes, the site list (src/soldier_sites.inc) decoding.
add_executable(soldier_type_test tests/soldier_type_test.cpp)
target_include_directories(soldier_type_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(soldier_type_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME soldier_type COMMAND soldier_type_test)
# The new classes' save (src/soldier_save_logic.h): the stand-in, the restore, a class changed in a stock game, two players.
add_executable(campaign_strategy_save_test tests/campaign_strategy_save_test.cpp src/campaign_strategy_net.cpp src/campaign_strategy_save.cpp src/loadout_file.cpp)
target_include_directories(campaign_strategy_save_test PRIVATE src)
target_compile_options(campaign_strategy_save_test PRIVATE /W4 /WX /utf-8 /permissive-)
target_link_libraries(campaign_strategy_save_test PRIVATE edf6common)
add_test(NAME campaign_strategy_save COMMAND campaign_strategy_save_test)
add_executable(campaign_strategy_logic_test tests/campaign_strategy_logic_test.cpp src/campaign_strategy_net.cpp)
target_include_directories(campaign_strategy_logic_test PRIVATE src)
target_compile_options(campaign_strategy_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME campaign_strategy_logic COMMAND campaign_strategy_logic_test)
add_executable(soldier_save_test tests/soldier_save_test.cpp)
target_include_directories(soldier_save_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(soldier_save_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME soldier_save COMMAND soldier_save_test)
# The Vehicler on foot (src/vehicler_foot_logic.h): the sites decode, the gate rule, the falloff mirror, the gate's code run.
add_executable(vehicler_foot_test tests/vehicler_foot_test.cpp)
target_include_directories(vehicler_foot_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(vehicler_foot_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME vehicler_foot COMMAND vehicler_foot_test)
# The Rune Blade's weapons (src/runeblade_weapons_logic.h): the rounds' marks, Matins Bell's 2-enemy pierce limit.
add_executable(runeblade_weapons_test tests/runeblade_weapons_test.cpp)
target_include_directories(runeblade_weapons_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(runeblade_weapons_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME runeblade_weapons COMMAND runeblade_weapons_test)
# The Ether Barrage Beacon's pillars (src/runeblade_beacon_logic.h over barrage_plan.h's kind ether): their phases, heads, ends.
add_executable(runeblade_beacon_test tests/runeblade_beacon_test.cpp)
target_include_directories(runeblade_beacon_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(runeblade_beacon_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME runeblade_beacon COMMAND runeblade_beacon_test)
# The Vehicler's start seat (src/vehicler_start_logic.h): the request's gate, what follows it, the NPCs' driver-seat bar.
add_executable(vehicler_start_test tests/vehicler_start_test.cpp)
target_include_directories(vehicler_start_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(vehicler_start_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME vehicler_start COMMAND vehicler_start_test)
# The Vehicler's logistics (src/vehicler_logistics_logic.h / _net.h): kill worth and attribution, the host's book, the ZWLG codec.
add_executable(vehicler_logistics_test tests/vehicler_logistics_test.cpp)
target_include_directories(vehicler_logistics_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(vehicler_logistics_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME vehicler_logistics COMMAND vehicler_logistics_test)
# The Rune Blade (src/runeblade_ether_logic.h, _combo_logic.h, _net.h): the ether gauge, rune steps, the glide, the combo
# machine, the ZWRB codec (docs/re/newclass/runeblade-plan.md).
add_executable(runeblade_test tests/runeblade_test.cpp)
target_include_directories(runeblade_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(runeblade_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME runeblade COMMAND runeblade_test)

# The RuneBlade's arms (src/runeblade_melee_logic.h / _net.h, src/runeblade_ether.h): each arm's frames, the strike queue, the ring, the ZWRB codec.
add_executable(runeblade_melee_test tests/runeblade_melee_test.cpp)
target_include_directories(runeblade_melee_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(runeblade_melee_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME runeblade_melee COMMAND runeblade_melee_test)
# The room / HQ loadout screen's pure side: element names, keyboard / pad mapping, the input gate, row looks, texts,
# catalog units, preview and save pairing (src/room_ui_logic.h; src/room_ui.cpp draws with it).
# The menu as the game's own dialogs: pages, buttons, paging, cancel, the edits and saves they make
# (src/room_dialog_logic.h; src/room_dialog.cpp opens them).
add_executable(room_dialog_test tests/room_dialog_test.cpp)
target_compile_options(room_dialog_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME room_dialog COMMAND room_dialog_test)
# The HQ's mission pack switch, its pure side: the mode Q / E go to, the routine compiled into MAINSCRIPT, the keys'
# edge (src/pack_switch_logic.h; src/pack_switch.cpp hooks with it), and its addresses against the real EDF.dll and
# MAINSCRIPT.AS (tests/pack_switch_native_audit.py, skipped without the game).
add_executable(pack_switch_test tests/pack_switch_test.cpp)
target_compile_options(pack_switch_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME pack_switch COMMAND pack_switch_test)
# The online room's pack switch, its pure side: the k= field of every member's host-settings word, which packs a
# member takes, a guest's admission to the pack its room follows (src/room_pack_logic.h; src/room_pack.cpp hooks with it),
# and its addresses against the real EDF.dll (tests/room_pack_native_audit.py, skipped without the game).
add_executable(room_pack_test tests/room_pack_test.cpp)
target_compile_options(room_pack_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME room_pack COMMAND room_pack_test)
# The PvP unit catalogue: the enemy rows a PvP player can be and their sides (src/pvp_units.h; src/pvp_units.inc is
# written by tools/gen_pvp_units.py).
add_executable(pvp_units_test tests/pvp_units_test.cpp)
target_compile_options(pvp_units_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME pvp_units COMMAND pvp_units_test)
# The native team manager's capacity sites and the PvP relation overlay (src/team_native_logic.h), and the same sites
# against the real EDF.dll (tests/team_native_sig_audit.py, skipped without one).
# hknp 物理多线程的站点、补丁字节与每帧决策（src/havok_mt_logic.h），离线；对真 EDF.dll 的原字节、调用点唯一性、
# 复位路径与 vtable 槽见 tests/havok_mt_audit.py，unicorn 跑 processTaskQueue / waitForCompletion / pool 析构与改写后的
# 调用点见 tests/havok_mt_sim.py（缺 EDF.dll、capstone 或 unicorn 时跳过）。
add_executable(hud_msaa_pair_test EXCLUDE_FROM_ALL tests/hud_msaa_pair_test.cpp)
target_include_directories(hud_msaa_pair_test PRIVATE src common)
target_link_libraries(hud_msaa_pair_test PRIVATE edf6common d3d11 d3dcompiler)
target_compile_options(hud_msaa_pair_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME hud_msaa_pair COMMAND hud_msaa_pair_test --hud-warp)
set_tests_properties(hud_msaa_pair PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME swap_flip_clear_sim COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_SOURCE_DIR}/tests/swap_flip_clear_sim.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(swap_flip_clear_sim PROPERTIES SKIP_RETURN_CODE 77)
add_executable(havok_mt_test tests/havok_mt_test.cpp)
target_compile_options(havok_mt_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME havok_mt COMMAND havok_mt_test)
add_executable(bullet_blocks_test EXCLUDE_FROM_ALL tests/bullet_blocks_test.cpp)
target_link_libraries(bullet_blocks_test PRIVATE edf6common)
target_compile_options(bullet_blocks_test PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
add_test(NAME bullet_blocks COMMAND bullet_blocks_test "${EDF6_NATIVE_DLL}")
set_tests_properties(bullet_blocks PROPERTIES SKIP_RETURN_CODE 77)
add_executable(havok_cast_test EXCLUDE_FROM_ALL tests/havok_cast_test.cpp)
target_compile_options(havok_cast_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME havok_cast COMMAND havok_cast_test "${EDF6_NATIVE_DLL}")
set_tests_properties(havok_cast PROPERTIES SKIP_RETURN_CODE 77)
# 贴图共享池的调用点、指纹与查找决策（src/texture_pool_logic.h），离线；对真 EDF.dll 的原字节、0x110F110 里两处 find
# 恰好且都在全局锁里、0x192870 的调用者见 tests/texture_pool_audit.py（缺 EDF.dll 或 capstone 时跳过）。
add_executable(texture_pool_test tests/texture_pool_test.cpp)
target_compile_options(texture_pool_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME texture_pool COMMAND texture_pool_test)
add_executable(team_native_test tests/team_native_test.cpp)
target_compile_options(team_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME team_native COMMAND team_native_test)
# hknpEventDispatcher's uint32 index sites (src/havok_props_logic.h) offline, and against the real EDF.dll: every
# site's bytes, no uint16 index access left, and the patched code run under unicorn past 0xFFFF nodes
# (tests/havok_props_audit.py / havok_props_sim.py, skipped without EDF.dll or capstone / unicorn).
add_executable(havok_props_test tests/havok_props_test.cpp)
target_compile_options(havok_props_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME havok_props COMMAND havok_props_test)
# The hknp body quality upgrade (src/body_quality_logic.h): presets, remap table, caves; EDF.dll's sites when given.
add_executable(body_quality_test tests/body_quality_test.cpp)
target_compile_options(body_quality_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME body_quality COMMAND body_quality_test "${EDF6_NATIVE_DLL}")
set_tests_properties(body_quality PROPERTIES SKIP_RETURN_CODE 77)
# ai::World's agent capacity sites (src/aiworld_capacity_logic.h) offline, and against the real EDF.dll: every site's
# bytes, and no access to the stock agent table outside them (tests/aiworld_capacity_audit.py, skipped without one).
add_executable(aiworld_capacity_test tests/aiworld_capacity_test.cpp)
target_compile_options(aiworld_capacity_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME aiworld_capacity COMMAND aiworld_capacity_test)
# The PvP match as data: factions, roles, relations, the native overlay (src/pvp_match.h).
add_executable(pvp_match_test tests/pvp_match_test.cpp)
target_compile_options(pvp_match_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME pvp_match COMMAND pvp_match_test)
# The room's PvP setup, the pure side: attribute codecs and the start lock (src/room_pvp_logic.h).
add_executable(room_pvp_test tests/room_pvp_test.cpp)
target_compile_options(room_pvp_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME room_pvp COMMAND room_pvp_test)
# The players' own loaded jets (src/player_vehicle_logic.h): the room value, the PVEH wire, and several machines' engines
# against each other: every machine makes the same jet for a request, whatever arrives when.
add_executable(player_vehicle_test tests/player_vehicle_test.cpp)
target_compile_options(player_vehicle_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME player_vehicle COMMAND player_vehicle_test)
# What the room menu's dialogs and the HQ outfit popup share (src/game_dialog.h: the items vector's growth, the
# std::function vtable; common/edf/wstr.h: the game's std::wstring layout), over fakes of the game's functions.
add_executable(game_dialog_test tests/game_dialog_test.cpp)
target_include_directories(game_dialog_test PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/common)
target_compile_options(game_dialog_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME game_dialog COMMAND game_dialog_test)
# The ini text read / rewritten key by key (src/ini_text.h: the room menu's ini and the EDF4.1 outfit's file).
add_executable(ini_text_test tests/ini_text_test.cpp)
target_include_directories(ini_text_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(ini_text_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME ini_text COMMAND ini_text_test "${CMAKE_SOURCE_DIR}/tests/data/plugin_ini_rewrite.json")
# EDF6Coop's member attributes as every module reads them (src/coop_attr.h) over a fake table, and the host's settings /
# the room's builds word (src/host_settings_logic.h).
add_executable(coop_attr_test tests/coop_attr_test.cpp)
target_include_directories(coop_attr_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(coop_attr_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME coop_attr COMMAND coop_attr_test)
# The mission preload's set (src/preload_set_logic.h): call rows, the room's set, the sync's decision, the word's text.
add_executable(preload_set_test tests/preload_set_test.cpp)
target_include_directories(preload_set_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(preload_set_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME preload_set COMMAND preload_set_test)
# The load probe's buckets and the shader cache keys' normalisation (src/loadtime_logic.h).
add_executable(loadtime_test tests/loadtime_test.cpp)
target_include_directories(loadtime_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(loadtime_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME loadtime COMMAND loadtime_test)
# The Vehicler's start vehicles' placement (src/zw_vehicle_dispatch_logic.h) and the table's lookups (src/zw_vehicle_catalog.h).
add_executable(zw_dispatch_test tests/zw_dispatch_test.cpp)
target_include_directories(zw_dispatch_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(zw_dispatch_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME zw_dispatch COMMAND zw_dispatch_test)
# A support Vehicler soldier's own vehicle (src/zw_crew_vehicle_logic.h): asking, retrying, the ticket.
add_executable(zw_crew_vehicle_test tests/zw_crew_vehicle_test.cpp)
target_include_directories(zw_crew_vehicle_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(zw_crew_vehicle_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME zw_crew_vehicle COMMAND zw_crew_vehicle_test)
# A Rune Blade NPC's hop (src/runeblade_npc_logic.h): takeoff, steps, rest, the gauge kept.
add_executable(runeblade_npc_test tests/runeblade_npc_test.cpp)
target_include_directories(runeblade_npc_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(runeblade_npc_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME runeblade_npc COMMAND runeblade_npc_test)
# The Vehicler's V4..V9 (src/zw_unlock_logic.h, src/zw_heat_logic.h): unlock stages, capture, the beam's heat, the zone.
add_executable(zw_v4v9_test tests/zw_v4v9_test.cpp)
target_include_directories(zw_v4v9_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(zw_v4v9_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME zw_v4v9 COMMAND zw_v4v9_test)
# The vehicles' weapon SGOs queued with them (src/vehicle_weapons_logic.h): the scan, the stock rows of the hitch2 SYNC
# LOAD list; the stock table covers every stock vehicle the plugin preloads; against the game's SGOs (skip 77 without it).
add_executable(vehicle_weapons_test tests/vehicle_weapons_test.cpp)
target_include_directories(vehicle_weapons_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(vehicle_weapons_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME vehicle_weapons COMMAND vehicle_weapons_test)
# The queued list lives as long as the scene's group 2: freed with it, queued again; a RETRY keeps it (src/vehicle_weapons.h).
add_executable(vehicle_weapons_scene_test tests/vehicle_weapons_scene_test.cpp)
target_include_directories(vehicle_weapons_scene_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(vehicle_weapons_scene_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME vehicle_weapons_scene COMMAND vehicle_weapons_scene_test)
# The scoped weapons' spread rule (src/scope_spread_logic.h); its guard and native audit are with the Python tests below.
add_executable(scope_spread_test tests/scope_spread_test.cpp)
target_include_directories(scope_spread_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(scope_spread_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME scope_spread COMMAND scope_spread_test)
add_executable(room_ui_test tests/room_ui_test.cpp)
target_compile_options(room_ui_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME room_ui COMMAND room_ui_test)
# The loadout menu's ini writer (BOM / CRLF / comments kept, checked with the plugin's parsers), the atomic replace,
# the generator's status and its hidden process (src/loadout_ini.h, src/loadout_file.cpp).
add_executable(loadout_writer_test tests/loadout_writer_test.cpp src/loadout_file.cpp)
target_compile_options(loadout_writer_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME loadout_writer COMMAND loadout_writer_test)
add_executable(loadout_preset_test tests/loadout_preset_test.cpp)
target_compile_options(loadout_preset_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME loadout_preset COMMAND loadout_preset_test)
add_executable(preset_share_test tests/preset_share_test.cpp)
target_compile_options(preset_share_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME preset_share COMMAND preset_share_test)
add_executable(armory_skin_test tests/armory_skin_test.cpp)
target_compile_options(armory_skin_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME armory_skin COMMAND armory_skin_test)
add_executable(ui_chrome_logic_test tests/ui_chrome_logic_test.cpp)
target_compile_options(ui_chrome_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME ui_chrome_logic COMMAND ui_chrome_logic_test)
add_executable(ui_skin_logic_test tests/ui_skin_logic_test.cpp)
target_compile_options(ui_skin_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME ui_skin_logic COMMAND ui_skin_logic_test)
add_executable(player_slots_test tests/player_slots_test.cpp)
target_compile_options(player_slots_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME player_slots COMMAND player_slots_test)
add_executable(armory_logic_test tests/armory_logic_test.cpp)
target_compile_options(armory_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME armory_logic COMMAND armory_logic_test)
add_executable(armory_nav_test tests/armory_nav_test.cpp)
target_compile_options(armory_nav_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME armory_nav COMMAND armory_nav_test)
# 整备界面逐控件遍历（tests/armory_walk_test.cpp）：每一页每个能点的，鼠标 / 键盘 / 手柄都到得了、触发同一件事；命中区不重叠、
# 至少 40 高；文字不越界、不互相压、对比度够；四种语言。
add_executable(armory_walk_test tests/armory_walk_test.cpp)
target_compile_options(armory_walk_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME armory_walk COMMAND armory_walk_test)
# 同一批假页面离线出图（docs/plans/design-2026-12-22-armory-ui.md），不是用例。
add_executable(armory_shots EXCLUDE_FROM_ALL tools/armory_shots.cpp src/worldmap_tiles.cpp src/armory_draw.cpp src/ui_gpu.cpp src/ui_text.cpp src/ui_skin.cpp src/ui_chrome.cpp)
target_compile_options(armory_shots PRIVATE /W4 /WX /utf-8 /permissive-)
target_link_libraries(armory_shots PRIVATE windowscodecs ole32 edf6common d3d11 d3dcompiler dxgi gdi32 user32)
add_executable(armory_edit_test tests/armory_edit_test.cpp)
target_compile_options(armory_edit_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME armory_edit COMMAND armory_edit_test)
add_executable(armory_ui_test tests/armory_ui_test.cpp)
target_compile_options(armory_ui_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME armory_ui COMMAND armory_ui_test)
add_executable(text_fit_test tests/text_fit_test.cpp)
target_compile_options(text_fit_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME text_fit COMMAND text_fit_test)
# 整备's 支援编成 / 载具 edit interfaces (src/support_edit_logic.h): edits through room_menu.h, the one atomic save, the 3D viewport.
add_executable(support_edit_logic_test tests/support_edit_logic_test.cpp)
target_compile_options(support_edit_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME support_edit_logic COMMAND support_edit_logic_test)
# 整备界面武器页的纯逻辑（src/weapon_list_logic.h）与生成的系列数据（src/weapon_series.inc，tools/gen_weapon_series.py）。
add_executable(weapon_list_logic_test tests/weapon_list_logic_test.cpp)
target_compile_options(weapon_list_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME weapon_list_logic COMMAND weapon_list_logic_test)
# 整备界面的武器页（src/weapon_page_logic.h）：框架里用键鼠驱动、假游戏侧接小表（类别 / 来源 / 搜索 / 首字跳转 /
# 装备与拒绝原因 / 收藏 / 3D 预览试拿与换回）。
add_executable(weapon_page_logic_test tests/weapon_page_logic_test.cpp)
target_compile_options(weapon_page_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME weapon_page_logic COMMAND weapon_page_logic_test)
add_executable(weapon_view_logic_test tests/weapon_view_logic_test.cpp)
target_compile_options(weapon_view_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME weapon_view_logic COMMAND weapon_view_logic_test)
add_executable(squad_view_logic_test tests/squad_view_logic_test.cpp)
target_compile_options(squad_view_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME squad_view_logic COMMAND squad_view_logic_test)
add_executable(hardpoint_view_logic_test tests/hardpoint_view_logic_test.cpp)
target_compile_options(hardpoint_view_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME hardpoint_view_logic COMMAND hardpoint_view_logic_test)
# 整备房间版（src/room_view_logic.h）：成员列、开始条件、房主规则。
add_executable(room_view_logic_test tests/room_view_logic_test.cpp)
target_compile_options(room_view_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME room_view_logic COMMAND room_view_logic_test)
add_executable(room_workspace_logic_test tests/room_workspace_logic_test.cpp)
target_compile_options(room_workspace_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME room_workspace_logic COMMAND room_workspace_logic_test)
# 整备界面的外观页（src/armory_look_logic.h）：GameStatus 偏移、色块换算、选项表、确认键写外观 / 配色、3D 预览洞，
# 框架里用键盘驱动、假游戏侧。
add_executable(armory_look_logic_test tests/armory_look_logic_test.cpp)
target_compile_options(armory_look_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME armory_look_logic COMMAND armory_look_logic_test)
# Its shared disc's source list (src/look_source.h).
add_executable(look_source_test tests/look_source_test.cpp)
target_compile_options(look_source_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME look_source COMMAND look_source_test)
# It waits for its stand-in children however long a busy machine takes (they run at normal priority; only the
# plugin's own generator is below normal, VariantGenerator): the hang guard is here.
set_tests_properties(loadout_writer PROPERTIES TIMEOUT 900)
add_executable(room_coop_capability_test tests/room_coop_capability_test.cpp)
target_compile_options(room_coop_capability_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME room_coop_capability COMMAND room_coop_capability_test)
# The room pre-sync over EDF6Coop's member attributes against a fake Coop table (src/room_sync_logic.h; the design doc's 阶段 6).
add_executable(room_sync_test tests/room_sync_test.cpp)
target_compile_options(room_sync_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME room_sync COMMAND room_sync_test)
# A room member's support loadout line (src/member_config.h): written, read back, left out past the budget, refused whole.
add_executable(member_config_test tests/member_config_test.cpp)
target_compile_options(member_config_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME member_config COMMAND member_config_test text_fit_test)
# The mission's variant preload set (configuration + the room host's list + the pending list's newest, never a
# directory scan) and the hello's filter (src/support_variants_logic.h; the design doc's 阶段 R).
add_executable(support_variants_test tests/support_variants_test.cpp)
target_compile_options(support_variants_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME support_variants COMMAND support_variants_test)
add_executable(support_policy_test EXCLUDE_FROM_ALL tests/support_policy_test.cpp)
target_link_libraries(support_policy_test PRIVATE edf6common)
target_compile_options(support_policy_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME support_policy COMMAND support_policy_test)
add_library(support_dispatch_fixture OBJECT EXCLUDE_FROM_ALL tests/support_dispatch_fixture.cpp)
add_library(test_ground_navigation OBJECT EXCLUDE_FROM_ALL src/ground_navigation.cpp)
add_library(test_unit_hold_fire OBJECT EXCLUDE_FROM_ALL src/unit_hold_fire.cpp)
# Match the offline executables (cmake/toolcrt.cmake and compiler_cache.cmake apply to EXECUTABLE targets).
foreach(check_code IN ITEMS support_dispatch_fixture test_ground_navigation test_unit_hold_fire)
    target_include_directories(${check_code} PRIVATE src common)
    target_compile_options(${check_code} PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
    set_target_properties(${check_code} PROPERTIES
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL" MSVC_DEBUG_INFORMATION_FORMAT "")
endforeach()
add_executable(support_dispatch_test EXCLUDE_FROM_ALL tests/support_dispatch_entry.cpp $<TARGET_OBJECTS:support_dispatch_fixture>)
target_compile_definitions(support_dispatch_test PRIVATE EDF6_DISPATCH_SCENARIO=RunSupportDispatch)
target_link_libraries(support_dispatch_test PRIVATE edf6common)
target_compile_options(support_dispatch_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME support_dispatch COMMAND support_dispatch_test)
# crew::LazyRows lifetime (mem-4): first-use allocation, no realloc / free on re-entry, failure = one log line.
add_executable(lazy_rows_test EXCLUDE_FROM_ALL tests/lazy_rows_test.cpp)
target_link_libraries(lazy_rows_test PRIVATE edf6common)
target_compile_options(lazy_rows_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME lazy_rows COMMAND lazy_rows_test)
add_executable(support_infantry_route_test EXCLUDE_FROM_ALL tests/support_infantry_route_test.cpp $<TARGET_OBJECTS:test_ground_navigation>)
target_link_libraries(support_infantry_route_test PRIVATE edf6common user32)
target_compile_options(support_infantry_route_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(support_infantry_route_test PRIVATE /OPT:REF)
add_test(NAME support_infantry_route COMMAND support_infantry_route_test)
add_executable(support_vehicle_route_test EXCLUDE_FROM_ALL tests/support_vehicle_route_test.cpp $<TARGET_OBJECTS:test_ground_navigation>)
target_link_libraries(support_vehicle_route_test PRIVATE edf6common)
target_compile_options(support_vehicle_route_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME support_vehicle_route COMMAND support_vehicle_route_test)
# The remote gunner's recoil on the vehicle's authority (src/gunnerrecoil.cpp) against a stand-in EDF.dll.
add_executable(gunner_recoil_test tests/gunner_recoil_test.cpp)
target_link_libraries(gunner_recoil_test PRIVATE edf6common)
target_include_directories(gunner_recoil_test PRIVATE third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_compile_options(gunner_recoil_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME gunner_recoil COMMAND gunner_recoil_test)
# The 403's slot 48 hook for its store holders (src/storerecoil.cpp) against a stand-in EDF.dll.
add_executable(store_recoil_test tests/store_recoil_test.cpp)
target_link_libraries(store_recoil_test PRIVATE edf6common)
target_include_directories(store_recoil_test PRIVATE third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_compile_options(store_recoil_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME store_recoil COMMAND store_recoil_test)
# What stores and their pylons weigh, a jet's and a stock helicopter's (src/store_burden.h, test hub #39).
add_executable(store_burden_test tests/store_burden_test.cpp)
target_compile_options(store_burden_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME store_burden COMMAND store_burden_test)

add_executable(map_hud_check EXCLUDE_FROM_ALL tools/map_hud_check.cpp)
target_compile_options(map_hud_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(map_hud_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The stock armor gauge hidden while riding (src/stock_armor_hud.h) and the seat switch's presses and next seat
# (src/seat_switch_logic.h), checked off the game.
add_executable(armor_hud_check EXCLUDE_FROM_ALL tools/armor_hud_check.cpp)
target_compile_options(armor_hud_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(armor_hud_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The stock red aim lines per seat: an NPC's hidden, real crews too (tools/aim_line_want_check.cpp).
add_executable(aim_line_want_check EXCLUDE_FROM_ALL tools/aim_line_want_check.cpp)
target_compile_options(aim_line_want_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(aim_line_want_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_executable(seat_switch_check EXCLUDE_FROM_ALL tools/seat_switch_check.cpp)
target_compile_options(seat_switch_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(seat_switch_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

add_executable(grape_turret_check EXCLUDE_FROM_ALL tools/grape_turret_check.cpp)
target_compile_options(grape_turret_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(grape_turret_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The view distance's clip planes (src/view_clip.h: the far pass keeps drawing the far-only scenery), offline.
# cmake --build build --target view_clip_check && build\view_clip_check.exe
add_executable(view_clip_check EXCLUDE_FROM_ALL tools/view_clip_check.cpp)
target_compile_options(view_clip_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(view_clip_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The split missiles' surface distance against a simulated Blood Storm flight (src/split_fuse.h).
add_executable(split_fuse_test tests/split_fuse_test.cpp)
target_compile_options(split_fuse_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME split_fuse COMMAND split_fuse_test)
# The stock route guide's field corrections (src/route_guide.h).
add_executable(route_guide_test tests/route_guide_test.cpp)
target_compile_options(route_guide_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME route_guide COMMAND route_guide_test)
# The online gates (src/online_authority.h): their rules on every case, and a source guard that the plugin asks them.
add_executable(online_authority_test tests/online_authority_test.cpp)
target_compile_options(online_authority_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME online_authority COMMAND online_authority_test)
add_executable(drill_net_test tests/drill_net_test.cpp)
target_compile_options(drill_net_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME drill_net COMMAND drill_net_test)
# The walking mechs' jump: the press's source, the NPC driver's decision, the MCJP message (src/mech_jump_logic.h).
add_executable(mech_jump_test tests/mech_jump_test.cpp)
target_compile_options(mech_jump_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME mech_jump COMMAND mech_jump_test)
# The object messages' tag 15 kinds: the seat pick (src/seat_net.h) and the old kinds' layouts under the common head.
add_executable(seat_net_test tests/seat_net_test.cpp)
target_compile_options(seat_net_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME seat_net COMMAND seat_net_test)
# The object message layer (src/object_net.h): head, gates, the kinds' registry, the class table, two kinds on one object.
add_executable(object_net_test tests/object_net_test.cpp)
target_compile_options(object_net_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME object_net COMMAND object_net_test)
add_executable(dreadnought_net_test tests/dreadnought_net_test.cpp)
target_compile_options(dreadnought_net_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME dreadnought_net COMMAND dreadnought_net_test)
add_executable(dreadnought_deck_test tests/dreadnought_deck_test.cpp)
target_compile_options(dreadnought_deck_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME dreadnought_deck COMMAND dreadnought_deck_test)
# A wing's velocity steered as a wing (src/wing_turn.h: the Dreadnought's hangar flying a fighter home; test hub #42).
add_executable(wing_turn_test tests/wing_turn_test.cpp)
target_compile_options(wing_turn_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME wing_turn COMMAND wing_turn_test)
# ...and the hangar's whole flight home: its capture, its nose, its speed held (src/hangar_recover.h; test hub #42). Its
# negative controls run under playerjet_recovery_<I> (tools/playerjet_recovery_check.py).
add_executable(hangar_recover_test tests/hangar_recover_test.cpp)
target_compile_options(hangar_recover_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME hangar_recover COMMAND hangar_recover_test)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME unit_step_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" unit_step_guard)
add_test(NAME unit_stats_compare COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_SOURCE_DIR}/tests/unit_stats_compare_test.py")
set_tests_properties(unit_stats_compare PROPERTIES TIMEOUT 170)
# The installer's support menu (tools/support_config.py) against the plugin's keys and weapons, and its ini edits.
# In COCKPIT_BUILD_SHARDS parts run side by side (its units: tests/cockpit_build_test.py units; all in one run took ~15 min).
set(COCKPIT_BUILD_SHARDS 20)
math(EXPR _cockpit_last "${COCKPIT_BUILD_SHARDS} - 1")
foreach(_shard RANGE ${_cockpit_last})
  add_test(NAME cockpit_build_${_shard} COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/cockpit_build_test.py"
           --shard ${_shard}/${COCKPIT_BUILD_SHARDS})
  set_tests_properties(cockpit_build_${_shard} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 3600)
endforeach()
# Every generated ground vehicle's seats have their first-person eye: fitted, grafted, rebuilt on a fit change.
add_test(NAME cockpit_coverage_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/cockpit_coverage_guard.py")
# The compile cache's launcher keeps ninja's header dependencies in this worktree (cmake/compiler_cache.cmake).
# The streamed range's grass is set on the samples the plugin lays (streamworld_check holds the same digest).
add_test(NAME stream_range_grass COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_stream_range_grass.py")
add_test(NAME campaign_rework COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_campaign_rework.py")
add_test(NAME campaign_matrix COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_campaign_matrix.py")
add_test(NAME cc_launcher COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/cc_launcher_test.py")
# tools/check.py builds only what the chosen tests run and configures only when build/ is not set up as build.cmd would.
add_test(NAME check_build_targets COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/check_build_targets_test.py")
# Every gun camera seat (remote_display) of a V603 vehicle sees along its gun at every elevation: nothing of the vehicle
# swings through the aim line from its eye (pylib/cockpit_sweep.py; the TOS-1's launcher pack did from 31 deg up).
add_test(NAME gun_camera_sweep_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/gun_camera_sweep_guard.py")
# Every ported X-Morph unit (pylib/xm_units.py) is in every vehicle registry, from the catalog alone.
add_test(NAME xmorph_registry_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/xmorph_registry_guard.py")
add_test(NAME cabin_view COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/cabin_view_test.py")
add_test(NAME cockpit_instruments COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/cockpit_instruments_test.py")
add_test(NAME cockpit_retrofit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/cockpit_retrofit_test.py")
add_test(NAME cockpit_shell COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/cockpit_shell_test.py")
add_test(NAME cockpit_tub COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/cockpit_tub_test.py")
add_test(NAME cockpit_panoramic COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/cockpit_panoramic_test.py")
# The new player classes' weapon rows and resources (tools/zw_weapons.py, tools/make_zw_classes.py); the Root.cpk part skips without the game.
add_test(NAME zw_classes COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/zw_classes_test.py")
# The Air Raider support soldier's bodies (tools/make_air_raider_npc.py); the Root.cpk part skips without the game.
add_test(NAME air_raider_npc COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/air_raider_npc_test.py")
# The installer's store of generated asset groups on the test site (pylib/prebuilt.py: keys, upload, download).
add_test(NAME prebuilt COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/prebuilt_test.py")
# The Vehicler's vehicles (pylib/zw_vehicles.py, tools/make_zw_vehicles.py) and src/zw_vehicles.inc being current.
add_test(NAME zw_vehicles COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/zw_vehicles_test.py")
# The Vehicler's Gyrojet SGO (tools/zw_weapons.py): six single shots, slow then fast, damage growing with flight, a thin trail;
# the Root.cpk part skips without the game.
add_test(NAME zw_vehicler_sgo COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/zw_vehicler_sgo_test.py")
set_tests_properties(zw_vehicler_sgo PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8 SKIP_RETURN_CODE 77)
# The Rune Blade's weapon rows and SGOs (tools/zw_weapons.py tuned rows, src/runeblade_weapons_logic.h marks); the Root.cpk
# part skips without the game.
add_test(NAME runeblade_weapons_sgo COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/runeblade_weapons_test.py")
set_tests_properties(runeblade_weapons_sgo PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
add_test(NAME texshare COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/texshare_test.py")
# The map texture pool (pylib/maptexpool.py): shared map textures into the per-map pool groups MAP/_SHARED_<KK>.RAB (+ index _SHARED.IDX) and back, a fake Mods/MAP.
add_test(NAME maptexpool COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/maptexpool_test.py")
# The map underlay step's jobs (tools/make_map_underlay.py _job, in worker processes) never open the ledger install
# is saving meanwhile (a replace over a file another process holds open: WinError 5).
add_test(NAME map_underlay_worker_ledger COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/map_underlay_worker_ledger_test.py")
add_test(NAME mapcache COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_mapcache.py")
# The streamed terrain's install side (pylib/streamworld.py install_range): the STREAM file, the parking, the
# fold, the ledger; the pool built from the stock map where the game is. The guard compares the grid with src/streamworld_logic.h.
add_test(NAME streamworld_install COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_streamworld.py")
add_test(NAME streamworld_layers COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_streamworld_layers.py")
add_test(NAME worldhires_pack COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_worldhires_pack.py")
# The real places' buildings made at install (tools/worldbuildings_pack.py): installed, installed again, mended, taken out,
# never over another mod's file; the shipped plan read back; a small place made whole where the game is.
add_test(NAME worldbuildings_pack COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_worldbuildings_pack.py")
# The navigation mesh of a real place's ground (pylib/placenav.py), and the real places' missions (tools/bigworld_mission.py): their
# rows and pins, the script's files and points, each point on dry open ground at its height where the model packs are.
add_test(NAME placenav COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_placenav.py")
add_test(NAME bigworld_mission COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_bigworld_mission.py")
# A map's resource list derived from its records (pylib/map_resources.py): each rule, Marc.build completing externals.sgo,
# every stock map resolving whole and building back byte for byte where the game is.
add_test(NAME map_resources COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_map_resources.py")
# Real buildings -> map packs (pylib/building_footprints.py, pylib/building_gen.py; docs/notes/streamworld-buildings.md): footprints
# from an Overpass answer and a mesh, ear clipping, the stock winding, shared models, the mdb read back; where the game and
# the native DLL are, the built-in three-building pack built and every object resolving in its own pack.
add_test(NAME worldmap_buildings COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_worldmap_buildings.py")
add_test(NAME streamworld_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/streamworld_guard.py")
add_test(NAME streamworld_landing_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" streamworld_landing_guard)
add_test(NAME streamworld_parked_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" streamworld_parked_guard)
add_test(NAME worm_carry_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" worm_carry_guard)
add_test(NAME sound_async_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" sound_async_guard)
set_tests_properties(sound_async_guard PROPERTIES TIMEOUT 170)
add_test(NAME underlay_writer_settled COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_underlay_writer_settled.py")
add_test(NAME zw_build_groups COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_zw_build_groups.py")
add_test(NAME jet_extents_once COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_jet_extents_once.py")
add_test(NAME gltf_glb COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/gltf_glb_test.py")
# No `return` out of a __try with a __finally (a stack walk each time: the glyph hooks, 2026-12-31).
add_test(NAME seh_finally_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" seh_finally_guard)
add_test(NAME input_source_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" input_source_guard)
# The soldiers' parallel Decide reads only (tests/npc_parallel_guard.py: its call graph, the memo wrappers).
add_test(NAME npc_parallel_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/npc_parallel_guard.py")
# The stock crosshair hidden while its player controls an enemy (tests/enemy_control_crosshair_guard.py).
add_test(NAME enemy_control_crosshair_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_crosshair_guard.py")
# Every channel names a player by its mission slot, never its NetId (guards/src/player_identity_guard.rs).
add_test(NAME player_identity_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" player_identity_guard)
# The shipped ini parsed back equals tools/config_keys.py (defaults, config.h Config initialisers via src/config.inc).
add_test(NAME config_roundtrip COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/config_roundtrip_test.py")
# The translations (docs/notes/i18n.md): tools/gen_i18n.py's msgid collection and hash, and its --check on the repository.
add_test(NAME i18n_catalog COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/i18n_catalog_test.py")
set_tests_properties(i18n_catalog PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
add_test(NAME support_config_ini COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/support_config_ini_test.py")
# The menu prints Chinese: UTF-8 like the workflow's other Python steps, not the runner's cp1252 console.
set_tests_properties(support_config_ini PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# The loadout editor and generator (tools/support_loadout.py) against src/support_loadout.h; with the game installed, the
# files it makes from Root.cpk (read only).
add_test(NAME support_loadout_ini COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/support_loadout_ini_test.py")
# The custom mech parts (pylib/mech_parts.py): the rules, and with the game every table entry against Root.cpk.
add_test(NAME mech_parts COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/mech_parts_test.py")
# The custom ground vehicle parts (pylib/ground_parts.py): the rules, and with the game every request against Root.cpk
# and every vehicle file built.
add_test(NAME ground_parts COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/ground_parts_test.py")
add_test(NAME custom_request_assets COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_custom_request_assets.py")
set_tests_properties(ground_parts PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
set_tests_properties(support_loadout_ini PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# The installer's headless loadout-generate the in-game menu runs (no prompt, new files only, status file).
add_test(NAME loadout_generate COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/loadout_generate_test.py")
set_tests_properties(loadout_generate PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# The room / HQ 3D preview's menu SGOs (tools/menu_preview.py): ledger install / remove, the installer's wiring; with the
# game installed, the files built from Root.cpk (read only).
add_test(NAME menu_preview COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/menu_preview_test.py")
set_tests_properties(menu_preview PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# The loaded mechs' and jets' merged menu models and callouts (pylib/menu_graft.py): every variant's battle keys equal,
# the menu key on the merged archive, the grafted bones and the callout points; with the game installed (read only).
set(MENU_GRAFT_GROUPS stock jets a10 j20 mig31 j16)
foreach(group IN LISTS MENU_GRAFT_GROUPS)
    add_test(NAME menu_graft_${group} COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/menu_graft_test.py" --group ${group} --registered ${MENU_GRAFT_GROUPS})
    set_tests_properties(menu_graft_${group} PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
endforeach()
# The base map tiles file's reader (worldmap_tiles_test above) on a small pyramid the script builds.
add_test(NAME worldmap_tiles COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/worldmap_tiles_test.py" $<TARGET_FILE:worldmap_tiles_test>)
set_tests_properties(worldmap_tiles PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# The world map's data (pylib/worldmap.py, worldmap/missions.json, src/worldmap.inc current, the base map tool); with the
# game installed, the mission table re-read from Root.cpk (read only).
add_test(NAME worldmap_data COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/worldmap_data_test.py")
set_tests_properties(worldmap_data PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# The world map's base textures in the model pack (tools/worldmap_basemap.py textures, tools/worldmap_pack.py install /
# remove) on synthetic images; with the developer's model folder also that folder.
add_test(NAME worldmap_pack COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_worldmap_pack.py")
set_tests_properties(worldmap_pack PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# Streaming-world hi-res data (docs/notes/streamworld-data.md): local grid maths, the EDWH file, the 32 m -> 4 m integer upsampling, the COG reader.
add_test(NAME worldmap_hires COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_worldmap_hires.py")
set_tests_properties(worldmap_hires PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
foreach(earth_test IN ITEMS worlddem_fetch worldcover_fetch streamworld_journey streamworld_local_trip perf_surface earth_local_spawn streamworld_recovery earth_survey streamworld_island ui_sample_check compute_pass_check cluster_pass_check native_pass_check hud_present_check hud_pass_check trail_pass_check)
    add_test(NAME ${earth_test} COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_${earth_test}.py")
    set_tests_properties(${earth_test} PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
endforeach()
# The preview's signatures, vtable slots and tables against the game's EDF.dll / Root.cpk (read only; skipped without).
add_test(NAME room_preview_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/room_preview_native_audit.py")
set_tests_properties(room_preview_native PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# The EDF4.1 outfit's signatures, call sites and vtables against the game's EDF.dll, its files against the shipped
# registry and the plugin's paths (read only; the EDF.dll / Root.cpk parts skipped without the game).
add_test(NAME outfit41_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/outfit41_native_audit.py")
set_tests_properties(outfit41_native PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# The weapon records' sites against the game's EDF.dll (read only; skipped without the game): every row is the
# instruction there, no other instruction addresses the records, every wrapped call calls what the plugin expects.
add_test(NAME weapon_records_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/weapon_records_native_audit.py")
set_tests_properties(weapon_records_native PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
add_test(NAME soldier_classes_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/soldier_classes_native_audit.py" $<TARGET_FILE:soldier_classes_test>)
set_tests_properties(soldier_classes_native PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# The new classes' sites, the AssultSoldier vtables the clone copies and the slot 83 calls against the game's EDF.dll
# (read only; the EDF.dll part skipped without the game).
add_test(NAME soldier_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/soldier_native_audit.py")
set_tests_properties(soldier_native PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# The new classes' save hooks against the game's EDF.dll (read only; skipped without the game).
add_test(NAME soldier_save_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/soldier_save_native_audit.py")
set_tests_properties(soldier_save_native PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# The Vehicler on foot's sites and the falloff 0x231080 run natively with a growing AmmoDamageReduce (read only; skipped without the game).
add_test(NAME vehicler_foot_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/vehicler_foot_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(vehicler_foot_native PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8 SKIP_RETURN_CODE 77)
# The start ride's natives (src/ride_native.h) against the game's EDF.dll (read only; skipped without it).
add_test(NAME vehicler_start_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/vehicler_start_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(vehicler_start_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)
# The slim generator install copies for the menu and the room pre-sync (tools/loadout_generator.py, build_release.py).
add_test(NAME slim_generator COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/slim_generator_test.py")
set_tests_properties(slim_generator PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
add_test(NAME generator_excludes COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/generator_excludes_test.py")
set_tests_properties(generator_excludes PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# 原版启动.cmd: ModLoader.ini off for one run and back (tools/vanilla_launch.py).
add_test(NAME vanilla_launch COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/vanilla_launch_test.py")
set_tests_properties(vanilla_launch PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# The saves backed up before every start, thinned with age (tools/save_backup.py).
add_test(NAME save_backup COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/save_backup_test.py")
set_tests_properties(save_backup PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
add_test(NAME frozen_cockpit_package COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_frozen_cockpit_package.py")
set_tests_properties(frozen_cockpit_package PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# The installer's own window (tools/installer_ui.py, pywebview) and its anonymous feedback (testhub.py, /api/exe-feedback),
# offline; build_release passes pywebview / pythonnet and the page to PyInstaller.
add_test(NAME installer_ui COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_installer_ui.py")
set_tests_properties(installer_ui PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
add_test(NAME texture_acceleration COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_texture_acceleration.py")
add_test(NAME bc5_normals COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_bc5_normals.py")
# The model conversion chain's quality fixes (docs/notes/model-quality-1110.md): DXT1 candidates, auto-smoothed normals,
# glTF surface maps, float positions past obj_model.PRECISE_EXTENT.
add_test(NAME model_quality COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_model_quality.py")
add_test(NAME model_workers COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_model_workers.py")
# Its two parallel jobs wait for each other however long the second worker takes to start: the hang guard is here.
set_tests_properties(model_workers PROPERTIES TIMEOUT 600)
add_test(NAME native_cmpl COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_native_cmpl.py")
add_test(NAME native_helpers COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_native_helpers.py")
add_test(NAME native_accel_perf COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_native_accel_perf.py")
# The dig steps' speed-ups give the slow definitions' bytes: level-by-level section trees, the per-content MDB AABB memo.
add_test(NAME map_dig_perf COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_map_dig_perf.py")
add_test(NAME native_dxt1 COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_native_dxt1.py")
add_test(NAME native_bc7 COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_native_bc7.py")
# tools/edf41_maps.py converting maps in processes of their own writes what one by one writes (skipped without the games)
add_test(NAME edf41_maps_parallel COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_edf41_maps_parallel.py")
set_tests_properties(texture_acceleration bc5_normals model_workers edf41_maps_parallel PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# Exported share bundles must include the current mandatory maps, sounds and menu assets, not only a valid old manifest.
add_test(NAME edf41_install_safety COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_edf41_install_safety.py")
set_tests_properties(edf41_install_safety PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
add_test(NAME optics_model_reference COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_optics_model_reference.py")
set_tests_properties(optics_model_reference PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# The native dialogs' code checks (src/room_dialog.cpp, tools/room_dialog_sigs.py) against EDF.dll (skipped without the game).
add_test(NAME room_dialog_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/room_dialog_native_audit.py")
set_tests_properties(room_dialog_native PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# 武器页写槽所依据的代码（src/weapon_equip.cpp，tools/weapon_equip_sigs.py）与生成的武器数据对 EDF.dll / Root.cpk（没有游戏则跳过）。
# The HQ's pack switch against EDF.dll and MAINSCRIPT.AS (src/pack_switch.cpp; skipped without the game).
add_test(NAME pack_switch_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/pack_switch_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(pack_switch_native PROPERTIES SKIP_RETURN_CODE 77)
# The online room's pack switch against EDF.dll (src/room_pack.cpp; skipped without the game).
add_test(NAME room_pack_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/room_pack_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(room_pack_native PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME weapon_equip_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/weapon_equip_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(weapon_equip_native PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# The 整备 look page: its signatures and GameStatus offsets against EDF.dll read as a file (skipped without the game).
add_test(NAME armory_look_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/armory_look_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(armory_look_native PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8 SKIP_RETURN_CODE 77)
# The players' own loaded jets: the wiring (src/player_vehicle.cpp) and the transporter / container code it rests on.
add_test(NAME player_vehicle_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/player_vehicle_native_audit.py")
set_tests_properties(player_vehicle_native PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# The room menu screen's code checks (src/room_ui.cpp) against EDF.dll read as a file (skipped without the game).
add_test(NAME team_native_sigs COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/team_native_sig_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(team_native_sigs PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME havok_props_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/havok_props_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(havok_props_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)
add_test(NAME havok_props_sim COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/havok_props_sim.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(havok_props_sim PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)
add_test(NAME havok_mt_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/havok_mt_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(havok_mt_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)
add_test(NAME havok_mt_sim COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/havok_mt_sim.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(havok_mt_sim PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)
add_test(NAME texture_pool_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/texture_pool_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(texture_pool_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)
add_test(NAME aiworld_capacity_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/aiworld_capacity_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(aiworld_capacity_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)
add_test(NAME room_ui_sigs COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/room_ui_sig_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(room_ui_sigs PROPERTIES SKIP_RETURN_CODE 77)
# 整备's own addresses (src/armory.cpp: the Draw slots, HUiBase::Draw, the draw context's +8 / +0x398;
# src/armory_presets.cpp: the weapon table, GameStatus and the player offsets) against the real EDF.dll, read as a file.
add_test(NAME armory_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/armory_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(armory_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)
# The world map select's code checks (src/worldmap.cpp InstallWorldMap) against the real EDF.dll, read as a file.
add_test(NAME worldmap_sigs COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/worldmap_sig_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(worldmap_sigs PROPERTIES SKIP_RETURN_CODE 77)
# The frame step's wait to the next tick boundary against the game's tick clock 0x11DAE60 (src/frame_pacing_logic.h),
# offline: cmake --build build --target frame_pacing_check && build\frame_pacing_check.exe
add_executable(frame_pacing_check EXCLUDE_FROM_ALL tools/frame_pacing_check.cpp)
target_compile_options(frame_pacing_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(frame_pacing_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The frame rate decoupling's pure parts (src/frame_rate_logic.h, docs/re/unlimited-fps-re.md): slots, the tick clock asked only
# for a frame that runs, the render phase, the rigid interpolation, the input edges' shadow.
# offline: cmake --build build --target frame_rate_check && build\frame_rate_check.exe
add_executable(frame_rate_check EXCLUDE_FROM_ALL tools/frame_rate_check.cpp)
target_compile_options(frame_rate_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(frame_rate_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The game's two waits the frame pacing redirects (src/frame_pacing.cpp, docs/re/frame-pacing-re.md).
add_test(NAME frame_pacing_sigs COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/frame_pacing_sig_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(frame_pacing_sigs PROPERTIES SKIP_RETURN_CODE 77)
# The unlimited frame rate's stage 2 sites (src/frame_rate.cpp, docs/re/unlimited-fps-re.md): the gate, the guards, the input, the sync interval.
add_test(NAME frame_rate_sigs COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/frame_rate_sig_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(frame_rate_sigs PROPERTIES SKIP_RETURN_CODE 77)
# Same-thread queue model and the private binary read as data. No production transition is installed here.
foreach(part IN ITEMS ring umbra)
    add_executable(picture_${part}_test EXCLUDE_FROM_ALL tests/picture_${part}_test.cpp)
    target_include_directories(picture_${part}_test PRIVATE src)
    target_compile_options(picture_${part}_test PRIVATE /W4 /WX /utf-8 /permissive-)
    add_test(NAME picture_${part} COMMAND picture_${part}_test)
endforeach()
add_test(NAME picture_ring_sigs COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_SOURCE_DIR}/tests/picture_ring_sig_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(picture_ring_sigs PROPERTIES SKIP_RETURN_CODE 77)
# Each of the two waits installed on its own checks only (tests/frame_pacing_install_guard.py).
add_test(NAME frame_pacing_install_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/frame_pacing_install_guard.py")
# FrameRateCap=0 installs nothing above 59.94 Hz; the developer switch FrameRateDev is gone (guards/src/frame_rate_off_guard.rs).
add_test(NAME frame_rate_off_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" frame_rate_off_guard)
# Every game call site redirected from one file (0x1198FA4: src/render_record.cpp, the others chained in its turns).
add_test(NAME redirect_owner_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" redirect_owner_guard)
# 0-tick frames (n = 0) run no online pump and send nothing: the pump dedups on the logical frame, the senders sit on
# tick paths, the per-frame files send nothing (guards/src/frame_rate_net_guard.rs, docs/re/unlimited-fps-re.md §4.4).
add_test(NAME frame_rate_net_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" frame_rate_net_guard)
# Every HUD text in its 4 languages against its line's 127 characters and its slot's width (tests/hudtext_fit.py: hud_view's glyph table).
add_test(NAME hudtext_fit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/hudtext_fit.py")
# The stock key configuration menu and binding store the key-binding plan builds on (docs/re/keyconfig-re.md).
# The plugins' keys in the game's key store and the key config pages' stubs (common/edf/keybind.h, src/keyconfig_menu.h):
# the codes, the slot catalog against both shipped inis, the conflict matrix, every stub decoded.
add_executable(keybind_test tests/keybind_test.cpp)
target_include_directories(keybind_test PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/common)
target_compile_options(keybind_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME keybind COMMAND keybind_test "${CMAKE_SOURCE_DIR}/EDF6VehicleCrew.ini" "${CMAKE_SOURCE_DIR}/autoturret/EDF6AutoTurret.ini")
add_test(NAME keyconfig_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/keyconfig_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(keyconfig_native PROPERTIES SKIP_RETURN_CODE 77)
# The lock registry's node count bounds the plugins' registry walks (tests/lock_registry_native_audit.py).
add_test(NAME lock_registry_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/lock_registry_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(lock_registry_native PROPERTIES SKIP_RETURN_CODE 77)
# The installer side of the room menu's review fixes: the ledger merged on save, every Mods writer under the generator's
# lock, the room layouts never stopping an install, stale generated variant files removed (a fake game directory).
add_test(NAME installer_lock COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/installer_lock_test.py")
set_tests_properties(installer_lock PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# The ledger as snapshot + append-only journal: rewritten rarely, torn tails ignored, a killed process loses no finished put.
add_test(NAME ledger_journal COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/ledger_journal_test.py")
# The ledger's provenance: an earlier product of ours is overwritten (DESTRUCT, MAD), a file of unknown origin is left
# and fails the install with its list, an old-format underlay is rebuilt or fails the install (a fake game directory).
add_test(NAME ledger_provenance COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/ledger_provenance_test.py")
set_tests_properties(ledger_provenance PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
add_test(NAME modelpack COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/modelpack_test.py")
# The screens' switches (Enabled / RoomPreSync) and screen identity, from its source (no game needed).
add_test(NAME room_ui_wiring COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/room_ui_wiring_guard.py")
# The stock UI skin: tools/ui_skin.py against src/ui_skin_logic.h (the texture list, sizes, file format) and its wiring.
add_test(NAME ui_skin_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/ui_skin_guard.py")
# EDF6Coop's member attributes taken in one place, the host's switches read through host_settings.h (tests/coop_attr_guard.py).
add_test(NAME coop_attr_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/coop_attr_guard.py")
# The room menu's palette (src/hq_palette.inc) against the game's HQ colour-select chips (Root.cpk CUSTOMCOLOR*.SGO, EDF.dll
# read as files; skipped without the game).
add_test(NAME hq_palette COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/hq_palette_audit.py")
set_tests_properties(hq_palette PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)
add_test(NAME support_resources COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/support_resource_audit.py")
set_tests_properties(support_resources PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME online_gate_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" online_gate_guard)
# The sea rescue comes only through the support deployment (a catalog entry, real pilot seated): no seatless spawner.
add_test(NAME rescue_support_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" rescue_support_guard)
# The installer's logs send only crash dumps this install wrote (tools/testhub.py dump_matches).
add_test(NAME testhub_dump_source COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/testhub_dump_source_test.py")
add_test(NAME testhub_calls COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/testhub_calls_test.py")
set_tests_properties(testhub_calls PROPERTIES TIMEOUT 170)
# The rescue's cancel reasons and its takeoff point (pure: src/rescue_logic.h, support_entry.h).
add_executable(rescue_logic_test tests/rescue_logic_test.cpp)
target_compile_options(rescue_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME rescue_logic COMMAND rescue_logic_test)
# Automatic underground fall recovery state machine (pure: src/underground_recover_logic.h).
add_executable(underground_recover_test tests/underground_recover_test.cpp)
target_compile_options(underground_recover_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME underground_recover COMMAND underground_recover_test)
add_test(NAME burrow_check COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_burrow_check.py")
add_executable(sync_load_logic_test tests/sync_load_logic_test.cpp)
target_compile_options(sync_load_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME sync_load_logic COMMAND sync_load_logic_test)
# The debug spawn tool ships off and an upgraded ini keeps it off; its natives and stock SGOs against the installed game
# (skip 77 without it).
add_test(NAME debug_spawn_ini COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/debug_spawn_ini_test.py")
set_tests_properties(debug_spawn_ini PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
add_test(NAME debug_spawn_resources COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/debug_spawn_resource_audit.py")
set_tests_properties(debug_spawn_resources PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)
# The queued list cleared where group 2 is released, not at MissionStart (tests/vehicle_weapons_scene_guard.py).
add_test(NAME vehicle_weapons_scene_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/vehicle_weapons_scene_guard.py")
# The mission's key holds (map, TV, camera, combined arms) let go where group 2 is released (tests/map_scene_keys_guard.py).
add_test(NAME map_scene_keys_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/map_scene_keys_guard.py")
# The vehicles' weapon SGOs (tests/vehicle_weapons_test.cpp): the stock table covers every stock vehicle the plugin
# preloads; it is Root.cpk's; the plugin's scan of every vehicle row's real SGO queues the hitch2 SYNC LOAD list (77: no game).
add_test(NAME vehicle_weapons_covers COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/gen_vehicle_weapons.py" --covers)
add_test(NAME vehicle_weapons_stock COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/gen_vehicle_weapons.py" --check)
set_tests_properties(vehicle_weapons_stock PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)
add_test(NAME vehicle_weapons_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/vehicle_weapons_native_audit.py"
         "$<TARGET_FILE:vehicle_weapons_test>")
set_tests_properties(vehicle_weapons_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)
# The recorded sound pack (tools/sound_pack.py) on a stand-in archive: every clip it names is one the plugin reads, as
# the plugin reads it (ReadWav), the loops seamless, the recordings' DC out, never louder than the plugin's own clip.
add_test(NAME sound_pack COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/sound_pack_test.py")
# The War Thunder gun sounds: src/wt_clips.h, tools/wt_sound.py's table and assets/sound/wt agree (no source needed).
add_test(NAME wt_sound COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/wt_sound_test.py")
set_tests_properties(sound_pack PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# It never launches a crewed aircraft without its crew (JetLaunch / HeliLaunch): those come as support calls.
add_test(NAME debug_spawn_launch_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/debug_spawn_launch_guard.py")
set_tests_properties(debug_spawn_launch_guard PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# The plugin's writable data section stays small: big per-session tables are crew::LazyRows (mem-4,
# tests/plugin_image_size_guard.py reads the built DLL's PE header; near the limit it names the biggest objects from
# the linker map the plugin's link writes, /MAP above).
add_test(NAME plugin_image_size_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/plugin_image_size_guard.py"
    "$<TARGET_FILE:EDF6VehicleCrew>" "${CMAKE_BINARY_DIR}/EDF6VehicleCrew.map")
# An empty vehicle it makes is CreateVehicle2's (0x633280), never SetLevel's: off the native AI list, so the player in
# it drives and fires; with EDF6_NATIVE_DLL its signatures are compared with the DLL.
add_test(NAME debug_spawn_vehicle_level_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/debug_spawn_vehicle_level_guard.py")
set_tests_properties(debug_spawn_vehicle_level_guard PROPERTIES ENVIRONMENT "PYTHONIOENCODING=utf-8;EDF6_NATIVE_DLL=${EDF6_NATIVE_DLL}")
# The doll drone's doll follows its drone once a frame, whoever flies it (src/jet_carrier.cpp DollsFollow).
add_test(NAME doll_follow_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/doll_follow_guard.py")
set_tests_properties(doll_follow_guard PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# The plugin's launched drones fly with no one aboard; crewed aircraft never launched empty (src/jet_internal.h Unmanned).
add_test(NAME unmanned_launch_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/unmanned_launch_guard.py")
set_tests_properties(unmanned_launch_guard PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# The Dreadnought: every per-ship slot array reset together, its pilots ejected unless put aboard at their own bay's mouth,
# its hangars per fitted socket (sorties out of and home to their own bay), its own fault step.
add_test(NAME dreadnought_slot_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/dreadnought_slot_guard.py")
set_tests_properties(dreadnought_slot_guard PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# ...its hangar modules fitted per socket: one not fitted in neither its model nor its collision (pylib/dreadnought_model.py).
add_test(NAME dreadnought_fitting COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/dreadnought_fitting_test.py")
set_tests_properties(dreadnought_fitting PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
add_test(NAME arsenal_bay COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/arsenal_bay_test.py")
set_tests_properties(arsenal_bay PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8 SKIP_RETURN_CODE 77)
add_test(NAME npc_car_aim_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/npc_car_aim_guard.py")
set_tests_properties(npc_car_aim_guard PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# Proportional navigation (src/pn.h) against the stock pure pursuit at the same turn limit.
add_executable(pn_test tests/pn_test.cpp)
target_compile_options(pn_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME pn COMMAND pn_test)
# The plugin missiles' warhead safety (src/fuze.h): armed only while the burst cannot reach the launcher.
add_executable(fuze_test tests/fuze_test.cpp)
target_compile_options(fuze_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME fuze COMMAND fuze_test)
# What an unarmed missile's dud (no burst, blast sound or fireball) rests on in EDF.dll (skipped without the game).
add_test(NAME missile_dud_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/missile_dud_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(missile_dud_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)

# The first person's arithmetic (src/fp_view.h: the viewmodel transform, the collapse, the eye) offline
# (tools/fp_view_check.cpp). cmake --build build --target fp_view_check && buildp_view_check.exe
# The cockpit screens' canvas map (src/cockpit_canvas.h), checked offline.
add_executable(cockpit_canvas_check EXCLUDE_FROM_ALL tools/cockpit_canvas_check.cpp)
target_compile_options(cockpit_canvas_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(cockpit_canvas_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The ported content unlock's offline parts (src/unlock_ported.h): which packs, the mission select's rows, the weapon rows.
add_executable(unlock_ported_check EXCLUDE_FROM_ALL tools/unlock_ported_check.cpp)
target_compile_options(unlock_ported_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(unlock_ported_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_executable(fp_view_check EXCLUDE_FROM_ALL tools/fp_view_check.cpp)
target_compile_options(fp_view_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(fp_view_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The first person's muzzle flash edit (src/fp_flash.h: its sizes and colour in the weapon's document) offline.
add_executable(fp_flash_check EXCLUDE_FROM_ALL tools/fp_flash_check.cpp)
target_compile_options(fp_flash_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(fp_flash_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The first person's aim convergence and stock-action arms (src/fp_aim.h) offline.
add_executable(fp_aim_check EXCLUDE_FROM_ALL tools/fp_aim_check.cpp)
target_compile_options(fp_aim_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(fp_aim_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The HUD's world text (src/world_text.h: the fixed hologram plates, their layers, size held, facings kept) offline.
add_executable(world_text_check EXCLUDE_FROM_ALL tools/world_text_check.cpp)
target_compile_options(world_text_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(world_text_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# A jet's escort of the player it follows (src/jet_escort.h: the slot, the racetrack round a slow player) offline.
add_executable(jet_escort_check EXCLUDE_FROM_ALL tools/jet_escort_check.cpp)
target_compile_options(jet_escort_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(jet_escort_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# A flight's aircraft kept apart (src/flight_spread.h: lanes, breaks, claims, separation) offline.
add_executable(flight_spread_check EXCLUDE_FROM_ALL tools/flight_spread_check.cpp)
target_compile_options(flight_spread_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(flight_spread_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# Run the feature checks in CI as well as locally; these targets remain optional for plugin-only builds.
set(EDF6_OFFLINE_CHECKS log_test common_host_check save_mode_check pjet_kinds pjet_energy_check atmo_check heli_aim_check heli_fire_check
    nix_twist_check seat_aim_check rounds_check turret_cam_check turret_lead_check warn_check grape_turret_check vehicle_ram_check gravity_check katyusha_rack_check katyusha_cab_check barga_aim_check stab_check vsound_check map_cam_check map_cmd_check crawl_check hector_ai_check edf41_fortress_check map_marks_check hud_cue_check emc_check ultimate_check barrage_check sortie_check sound_place_check surround_check sound_event_check sound_engine_check jet_mix_check wing_engine_check proteus_check sidecar_board_check map_hud_check pause_clock_check hudtext_check gunship_muzzle_check exhaust_pose_check airbound_check rotor_clear_check hover_lift_check view_clip_check npc_ai_check npc_mobility_check npc_backpack_check sazabi_pose_check sazabi_flight_check sazabi_funnel_check gunsight_check reticle_check formation_check pickup_check map_buttons_check scopeview_check sazabi_assist_check armor_hud_check seat_switch_check ground_contact_check transport_check seat_events_check airdrop_check aim_line_want_check air_chase_check wasted_fire_check rubble_pass_check enemy_points_check body_mark_check hit_predict_check own_round_check exhaust_nozzles_check smoke_trail_check damage_stats_check dmgnum_check fp_view_check fp_flash_check cockpit_canvas_check unlock_ported_check firecontrol_check hash_index_check npc_grid_check frame_pacing_check fp_aim_check frame_rate_check scope_pip_check andryusha_check ride_along_check world_text_check jet_escort_check flight_spread_check)
add_custom_target(offline_checks DEPENDS ${EDF6_OFFLINE_CHECKS} hud_view jet_obstacle_sim)
add_dependencies(offline_checks picture_ring_test picture_umbra_test)
add_dependencies(offline_checks transport_runtime_test edf41fortress_runtime_test npc_backpack_native_check)
add_dependencies(offline_checks apc_troops_owner_test)
add_dependencies(offline_checks objref_test)
add_dependencies(offline_checks menu_render_test)
add_dependencies(offline_checks hud_msaa_pair_test)
add_dependencies(offline_checks worker_pool_test)
add_dependencies(offline_checks snapshot_test snapshot_picture_test snapshot_capture_test picture_modes_test picture_shadow_test picture_record_test picture_install_test)
add_dependencies(offline_checks picture_poses_test snapshot_feed_test picture_poses_window_test)
add_dependencies(offline_checks keybind_test)
add_dependencies(offline_checks vehicle_weapons_test vehicle_weapons_scene_test)
add_dependencies(offline_checks rip_sampler)   # built in CI so it keeps compiling; never run there
add_test(NAME npc_backpack_native_check COMMAND npc_backpack_native_check)
add_dependencies(offline_checks stab_native_readback_test)
add_test(NAME stab_native_readback COMMAND stab_native_readback_test "${EDF6_NATIVE_DLL}")
set_tests_properties(stab_native_readback PROPERTIES SKIP_RETURN_CODE 77)
add_dependencies(offline_checks turret_cam_runtime_check)
add_dependencies(offline_checks highcam_input_test)
foreach(check IN LISTS EDF6_OFFLINE_CHECKS)
    add_test(NAME ${check} COMMAND ${check})
endforeach()
add_test(NAME hud_layout COMMAND hud_view --out "${CMAKE_BINARY_DIR}/hud-review")
# The jets' attack runs offline (tools/jet_obstacle_sim.cpp --selftest): Guard's predicted pull-out (src/jet_pullout.h) clears
# the ground in every dive it is given, and a called strike jet's guns and missiles fire as it arrives.
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/jet-attack-runs")
add_test(NAME jet_attack_runs COMMAND jet_obstacle_sim --selftest --out "${CMAKE_BINARY_DIR}/jet-attack-runs")
# The NPC flyers' soft edge (src/airbound.h): its rules (airbound_check) and the jets' real flight code flown at the play
# edge (jet_obstacle_sim --edge-suite).
add_test(NAME jet_edge_suite COMMAND jet_obstacle_sim --edge-suite WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")
# A called jet made past that soft edge (off the map) arrives: it flies in at its own heading, held by an arrival box drawn
# in after it, not turned "back in first" round and round at the edge (jet_obstacle_sim --entry-suite; the user,
# 2026-11-27: 「他怎么入场一直在边缘晃悠」).
add_test(NAME jet_entry_suite COMMAND jet_obstacle_sim --entry-suite WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")
# A withdrawing jet (fuel, ammo, damage, a sortie's pass made) is not held by that soft edge: it leaves the map and is
# reaped out of sight (jet_obstacle_sim --withdraw-suite; the user, 2026-10-26: 「空中支援不会退场」).
add_test(NAME jet_withdraw_suite COMMAND jet_obstacle_sim --withdraw-suite WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")
# The support aircraft's way out in the source: a heli sortie keeps the call it is laid on, a withdrawal is not held by the
# soft edge (tests/support_exit_guard.py).
add_test(NAME support_exit_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/support_exit_guard.py")
set_tests_properties(support_exit_guard PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
# Delete's entry check stays clear of ObjectUpdateMT's gate (guards/src/delete_entry_guard.rs).
add_test(NAME delete_entry_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" delete_entry_guard)
# Ground attack runs on a stock-size map, whose soft box is narrower than the strike's own run (jet_obstacle_sim
# --strike-room-suite; the 2026-10-09 log's multirole jets that never fired).
add_test(NAME jet_strike_room COMMAND jet_obstacle_sim --strike-room-suite --out "${CMAKE_BINARY_DIR}")
# An extend Strike begins is flown, not ended the next frame and planned again (jet_obstacle_sim --extend-flip-suite;
# the 2026-11-26 perfrun log's fighter: 245 approach / extend flips and teardrop lines in a minute).
add_test(NAME jet_extend_flip COMMAND jet_obstacle_sim --extend-flip-suite --out "${CMAKE_BINARY_DIR}")
# A wing flown level holds its wings level once on its heading or its pass line (jet_obstacle_sim --wobble-suite; the
# user, 2026-11-27: 「飞机会左右摇摆，即便是在平飞的时候」: JetSteer's acos snap, the gunship's roll-out).
add_test(NAME jet_wobble COMMAND jet_obstacle_sim --wobble-suite)
# The play area's walls (src/playarea.h: the ground's edge found by map rays, the walls' turn), a jet flown out at them
# offline (tools/play_area_check.cpp). Not part of the plugin build:
# cmake --build build --target play_area_check && build\play_area_check.exe
add_executable(play_area_check EXCLUDE_FROM_ALL tools/play_area_check.cpp)
target_include_directories(play_area_check PRIVATE src)
target_compile_options(play_area_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(play_area_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_dependencies(offline_checks play_area_check)
add_test(NAME play_area_check COMMAND play_area_check)
# The streamed world's pure logic (src/streamworld_logic.h, docs/re/streamworld-re.md): base ground bit-exactness, edit table
# hash / bytes, block ring scheduling, impact prediction (tools/streamworld_check.cpp). Not part of the plugin build:
# cmake --build build --target streamworld_check && build\streamworld_check.exe
add_executable(streamworld_check EXCLUDE_FROM_ALL tools/streamworld_check.cpp)
target_include_directories(streamworld_check PRIVATE src)
target_compile_options(streamworld_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(streamworld_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_dependencies(offline_checks streamworld_check)
add_test(NAME streamworld_check COMMAND streamworld_check)
add_executable(bigworld_window_test EXCLUDE_FROM_ALL tests/bigworld_window_test.cpp)
target_compile_options(bigworld_window_test PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(bigworld_window_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_dependencies(offline_checks bigworld_window_test)
add_test(NAME bigworld_window COMMAND bigworld_window_test)
# What the game puts into its physics worlds, read back (src/world_fit_logic.h), and the probe's rays against the group filter's
# rules (src/layer_check_logic.h).
foreach(name world_fit layer_check)
  add_executable(${name}_test EXCLUDE_FROM_ALL tests/${name}_test.cpp)
  target_compile_options(${name}_test PRIVATE /W4 /WX /utf-8 /permissive-)
  set_target_properties(${name}_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
  add_dependencies(offline_checks ${name}_test)
  add_test(NAME ${name} COMMAND ${name}_test)
endforeach()
# The real places' ground (src/streamworld_site.h) against its Python reference, bit for bit, on a small made-up pack and, where
# the developer's hi-res pack is, on three real places (tests/test_streamworld_site.py, tools/streamworld_site_check.cpp).
add_executable(streamworld_site_check EXCLUDE_FROM_ALL tools/streamworld_site_check.cpp)
target_include_directories(streamworld_site_check PRIVATE src)
target_compile_options(streamworld_site_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(streamworld_site_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_dependencies(offline_checks streamworld_site_check)
add_test(NAME earth_local_osm COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_earth_local_osm.py" "$<TARGET_FILE:streamworld_surface_check>")
set_tests_properties(earth_local_osm PROPERTIES ENVIRONMENT PYTHONIOENCODING=utf-8)
add_test(NAME streamworld_site COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_streamworld_site.py" "$<TARGET_FILE:streamworld_site_check>")
# What covers the streamed ground (src/streamworld_surface.h): classes and tints, water, roads, craters, the far ground, on made-up
# packs (tests/test_streamworld_surface.py, tools/streamworld_surface_check.cpp).
add_executable(streamworld_surface_check EXCLUDE_FROM_ALL tools/streamworld_surface_check.cpp)
target_include_directories(streamworld_surface_check PRIVATE src)
target_sources(streamworld_surface_check PRIVATE src/worldmap_tiles.cpp)
target_link_libraries(streamworld_surface_check PRIVATE windowscodecs ole32)
target_compile_options(streamworld_surface_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(streamworld_surface_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_dependencies(offline_checks streamworld_surface_check)
add_test(NAME streamworld_surface COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_streamworld_surface.py" "$<TARGET_FILE:streamworld_surface_check>")
# The streamed blocks' racetrack verdict (tests/autopilot/streamworld_analyze.py, src/streamworld.cpp) on made-up logs.
add_test(NAME streamworld_analyze COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/streamworld_analyze_test.py")
# Whether the physics worlds keep what the game puts into them (tests/autopilot/world_fit.py), on made-up rows and on a run's own.
add_test(NAME world_fit_analyze COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/world_fit_analyze_test.py")
# The whole big world's verdict (tests/autopilot/bigworld_analyze.py) and its run script's missions, on a made-up launch.
add_test(NAME bigworld_analyze COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/bigworld_analyze_test.py")
# The voxel buildings' probe and acceptance (docs/plan-2026-12-22-voxel-buildings.md §10, §11): the verdicts on made-up launches,
# held to the rows tests/autopilot/voxel_probe.cpp writes; the runner's photo handshake, mission and map check without the game.
add_test(NAME voxel_judge COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_voxel_judge.py")
add_test(NAME voxel_probe_run COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_voxel_probe_run.py")
add_test(NAME voxel_city_run COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_voxel_city_run.py")
add_test(NAME bigworld_voxel COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_bigworld_voxel.py")
# The AI's step read on the game's own city map (tests/autopilot/stock_ai_step.py): its missions and its reading, on made-up rows.
add_test(NAME stock_ai_step COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/stock_ai_step_test.py")
add_dependencies(offline_checks pjet_turn_sim)
add_test(NAME pjet_turn_check COMMAND pjet_turn_sim --check)
# The hail's approach flown offline: the logged crashes (legacy law) against src/hail_glide.h, and a sweep.
add_executable(hail_glide_check EXCLUDE_FROM_ALL tools/hail_glide_check.cpp)
target_include_directories(hail_glide_check PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_compile_options(hail_glide_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(hail_glide_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_dependencies(offline_checks hail_glide_check)
# In HAIL_GLIDE_SHARDS parts run side by side; the check splits its units itself (Shard in tools/hail_glide_check.cpp).
set(HAIL_GLIDE_SHARDS 4)
math(EXPR _hail_last "${HAIL_GLIDE_SHARDS} - 1")
foreach(_shard RANGE ${_hail_last})
  add_test(NAME hail_glide_${_shard} COMMAND hail_glide_check --shard ${_shard}/${HAIL_GLIDE_SHARDS})
endforeach()
# the split (every unit in one part), what a failing unit shows, and the unit list (every wing's every part, none cut short)
add_test(NAME hail_glide_shard_test COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/hail_glide_shard_test.py"
         "$<TARGET_FILE:hail_glide_check>")

add_executable(map_command_runtime_check EXCLUDE_FROM_ALL tools/map_command_runtime_check.cpp)
target_link_libraries(map_command_runtime_check PRIVATE edf6common user32)
target_compile_options(map_command_runtime_check PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks map_command_runtime_check)
add_dependencies(offline_checks support_dispatch_test)
add_dependencies(offline_checks lazy_rows_test preload_set_test zw_dispatch_test zw_v4v9_test)
add_dependencies(offline_checks campaign_strategy_save_test campaign_strategy_logic_test soldier_type_test soldier_classes_test soldier_save_test worldmap_tiles_test support_loadout_test ground_loadout_test support_config_test support_spawn_test room_menu_test room_preview_test preview_camera_test worldmap_test outfit41_test weapon_records_test room_ui_test room_dialog_test pvp_units_test team_native_test aiworld_capacity_test havok_mt_test havok_props_test pvp_match_test room_pvp_test player_vehicle_test game_dialog_test ini_text_test coop_attr_test loadout_writer_test loadout_preset_test preset_share_test armory_skin_test player_slots_test armory_logic_test armory_nav_test armory_walk_test armory_shots armory_edit_test armory_ui_test support_edit_logic_test weapon_list_logic_test weapon_page_logic_test weapon_view_logic_test squad_view_logic_test hardpoint_view_logic_test room_view_logic_test room_workspace_logic_test armory_look_logic_test room_coop_capability_test room_sync_test member_config_test ui_chrome_logic_test ui_skin_logic_test)
add_dependencies(offline_checks support_infantry_route_test)
add_dependencies(offline_checks support_vehicle_route_test)
add_dependencies(offline_checks support_policy_test)
add_test(NAME map_command_runtime COMMAND map_command_runtime_check)
add_test(NAME jet_player_rotor_suite COMMAND jet_obstacle_sim --player-rotor-suite)
# The Arsenal Bird's flight (src/jet_flight.cpp Cruise): banked turns, eased speed and climb, a held orbit.
add_test(NAME jet_cruise_suite COMMAND jet_obstacle_sim --cruise-suite)
add_test(NAME jet_ground_settle COMMAND jet_obstacle_sim --ground-settle-suite)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME playerjet_catch COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/playerjet_catch_check.py"
    --compiler "${CMAKE_CXX_COMPILER}")

add_executable(lockon_test EXCLUDE_FROM_ALL tests/lockon_test.cpp)
target_link_libraries(lockon_test PRIVATE edf6common)
target_include_directories(lockon_test PRIVATE src common)
target_compile_options(lockon_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks lockon_test)
add_test(NAME lockon COMMAND lockon_test)

add_executable(tvguide_test EXCLUDE_FROM_ALL tests/tvguide_test.cpp)
target_link_libraries(tvguide_test PRIVATE edf6common)
target_compile_options(tvguide_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks tvguide_test)
add_test(NAME tvguide COMMAND tvguide_test)

add_executable(module_registry_test EXCLUDE_FROM_ALL tests/module_registry_test.cpp)
target_compile_options(module_registry_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks module_registry_test)
add_test(NAME module_registry COMMAND module_registry_test)
# plugin.cpp / mission.cpp list no installs / resets of their own; every module keeps the reset rule (src/module_table.h).
add_test(NAME module_registry_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/module_registry_guard.py")

add_executable(tick_class_test EXCLUDE_FROM_ALL tests/tick_class_test.cpp)
target_compile_options(tick_class_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks tick_class_test)
add_test(NAME tick_class COMMAND tick_class_test)

add_executable(crew_first_use_test EXCLUDE_FROM_ALL tests/crew_first_use_test.cpp)
target_link_libraries(crew_first_use_test PRIVATE edf6common)
target_compile_options(crew_first_use_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(crew_first_use_test PRIVATE /OPT:REF)
add_dependencies(offline_checks crew_first_use_test)
add_test(NAME crew_first_use COMMAND crew_first_use_test)

# The ground finders (src/ground_snap.h) and the ground ray past moving bodies (src/map_floor.h FixedHit) offline.
add_executable(ground_snap_check EXCLUDE_FROM_ALL tools/ground_snap_check.cpp)
target_compile_options(ground_snap_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(ground_snap_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_dependencies(offline_checks ground_snap_check)
add_test(NAME ground_snap_check COMMAND ground_snap_check)

foreach(check IN ITEMS proteus_frame_test gunner_aim_object_test stab_interpolation_test heli_player_input_test landship_flight_test landship_guns_test)
    add_executable(${check} EXCLUDE_FROM_ALL tests/${check}.cpp)
    target_include_directories(${check} PRIVATE src common)
    target_compile_options(${check} PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
    add_dependencies(offline_checks ${check})
    add_test(NAME ${check} COMMAND ${check})
endforeach()
target_link_libraries(proteus_frame_test PRIVATE edf6common user32)
add_executable(proteus_net_test tests/proteus_net_test.cpp)
target_compile_options(proteus_net_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME proteus_net COMMAND proteus_net_test)
add_executable(proteus_net_runtime_test EXCLUDE_FROM_ALL tests/proteus_net_runtime_test.cpp)
target_include_directories(proteus_net_runtime_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(proteus_net_runtime_test PRIVATE edf6common user32)
target_compile_options(proteus_net_runtime_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(proteus_net_runtime_test PRIVATE /OPT:REF)
add_dependencies(offline_checks proteus_net_test proteus_net_runtime_test)
add_test(NAME proteus_net_runtime COMMAND proteus_net_runtime_test)
add_test(NAME proteus_net_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/proteus_net_guard.py")
add_executable(proteus_net_native_test EXCLUDE_FROM_ALL tests/proteus_net_native_test.cpp src/drill_net.cpp src/sazabi_net.cpp)
target_include_directories(proteus_net_native_test PRIVATE src common)
target_link_libraries(proteus_net_native_test PRIVATE edf6common user32)
target_compile_options(proteus_net_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
target_link_libraries(gunner_aim_object_test PRIVATE edf6common)
target_link_libraries(heli_player_input_test PRIVATE edf6common user32)
add_executable(present_timing_test EXCLUDE_FROM_ALL tests/present_timing_test.cpp)
target_include_directories(present_timing_test PRIVATE src)
target_compile_options(present_timing_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks present_timing_test)
add_test(NAME present_timing COMMAND present_timing_test)
add_executable(wind_sound_test EXCLUDE_FROM_ALL tests/wind_sound_test.cpp)
target_include_directories(wind_sound_test PRIVATE src)
target_compile_options(wind_sound_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks wind_sound_test)
add_test(NAME wind_sound COMMAND wind_sound_test)
add_executable(jetsound_check EXCLUDE_FROM_ALL tools/jetsound_check.cpp)
target_include_directories(jetsound_check PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_compile_options(jetsound_check PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks jetsound_check)
add_test(NAME jetsound_check COMMAND jetsound_check)
add_test(NAME vehicle_cas COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_cas_pose.py")
add_test(NAME heli_request_setup COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_heli_setup.py")
# The Begaruta family (Proteus too) chains its per-frame slot 4; with the game present, against EDF.dll.
add_test(NAME begaruta_family_profile COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/begaruta_family_native_profile_test.py")
add_test(NAME proteus_visual_profile COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/proteus_visual_native_profile.py")
set_tests_properties(proteus_visual_profile PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME proteus_assets COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/test_proteus_assets.py")
add_test(NAME proteus_text COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/proteus_text_test.py")
add_test(NAME proteus_install COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/proteus_install_test.py")
add_test(NAME proteus_range COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/proteus_range_test.py")
add_test(NAME primer_ragdoll COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_primer_ragdoll.py")
add_test(NAME battle_feedback COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_battle_feedback.py")
add_test(NAME combined_arms_mission COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_combined_arms_mission.py")
add_test(NAME landship_pack COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_landship_pack.py")
add_test(NAME range_tracked_reuse COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/range_tracked_reuse_test.py")
add_test(NAME perfrun COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/perfrun_test.py")
add_test(NAME picture_receipts COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/picture_receipts_test.py")
add_test(NAME render_stacks COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/render_stacks_test.py")
add_test(NAME d3d_calls_collect COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/d3d_calls_collect_test.py")
set_tests_properties(perfrun d3d_calls_collect PROPERTIES TIMEOUT 170)
add_test(NAME d3d_calls_report COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/d3d_calls_report_test.py")
set_tests_properties(d3d_calls_report PROPERTIES TIMEOUT 170)
add_test(NAME perf_standard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/perf_standard_test.py")
add_test(NAME net_accept COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/net_accept_test.py")
add_test(NAME body_report COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/body_report_test.py")
set_tests_properties(body_report PROPERTIES TIMEOUT 170)
add_test(NAME busy_gate COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/busy_gate_test.py")
add_test(NAME test_domains COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_domains_test.py")
add_test(NAME testpool COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/testpool_test.py")
# pylib/srcscan.py: the source guards' one C++ reader (comments, literals, definitions, calls), on synthetic sources.
add_test(NAME srcscan COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/srcscan_test.py")
add_test(NAME vehicle_shapes COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/test_vehicle_model_shapes.py")
add_test(NAME aircraft_collision COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/aircraft_collision_check.py")

foreach(check IN ITEMS heli_command_test jet_command_test bullet_pass_test rocket_guide_prediction_test rocket_impact_readout_test npc_post_test map_command_identity_test net_session_lifecycle_test jet_lever_dispatch_test)
    add_executable(${check} EXCLUDE_FROM_ALL tests/${check}.cpp)
    target_include_directories(${check} PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
    target_link_libraries(${check} PRIVATE edf6common user32)
    target_compile_options(${check} PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
    target_link_options(${check} PRIVATE /OPT:REF)
    add_dependencies(offline_checks ${check})
    add_test(NAME ${check} COMMAND ${check})
endforeach()
add_executable(bullet_candidates_test EXCLUDE_FROM_ALL tests/bullet_candidates_test.cpp)
target_include_directories(bullet_candidates_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(bullet_candidates_test PRIVATE edf6common user32)
target_compile_options(bullet_candidates_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(bullet_candidates_test PRIVATE /OPT:REF)
add_dependencies(offline_checks bullet_candidates_test)
add_test(NAME bullet_candidates COMMAND bullet_candidates_test)
set_tests_properties(bullet_candidates PROPERTIES TIMEOUT 170)
target_sources(jet_command_test PRIVATE src/jet_flight.cpp)
target_sources(map_command_runtime_check PRIVATE src/command_unit.cpp src/map_signal.cpp)
target_sources(map_command_identity_test PRIVATE src/command_unit.cpp src/map_signal.cpp)
target_sources(npc_post_test PRIVATE src/command_unit.cpp)
add_executable(npc_core_check EXCLUDE_FROM_ALL tools/npc_core_check.cpp $<TARGET_OBJECTS:test_ground_navigation>)
target_include_directories(npc_core_check PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(npc_core_check PRIVATE edf6common user32)
target_compile_options(npc_core_check PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(npc_core_check PRIVATE /OPT:REF)
add_dependencies(offline_checks npc_core_check)
add_test(NAME npc_core_check COMMAND npc_core_check)
# The NPC vehicles' tactical target (src/tactical_target.h: gun reach, threat score, hold, help, blast among friends).
add_executable(tactical_target_test EXCLUDE_FROM_ALL tests/tactical_target_test.cpp)
target_include_directories(tactical_target_test PRIVATE src common third_party/EDFModLoader)
target_compile_options(tactical_target_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks tactical_target_test)
add_test(NAME tactical_target COMMAND tactical_target_test)
# The side's tactical layer (src/tactical_team.h: fire board, guarding the player, key targets, back-off, huddle).
add_executable(tactical_team_test EXCLUDE_FROM_ALL tests/tactical_team_test.cpp)
target_include_directories(tactical_team_test PRIVATE src common third_party/EDFModLoader)
target_compile_options(tactical_team_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks tactical_team_test)
add_test(NAME tactical_team COMMAND tactical_team_test)
add_test(NAME net_session_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/net_session_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(net_session_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "PYTHONIOENCODING=utf-8;PYTHONUTF8=1")
add_test(NAME net_ground_probe_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/net_ground_probe_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(net_ground_probe_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "PYTHONIOENCODING=utf-8;PYTHONUTF8=1")
add_test(NAME item_pickup_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/item_pickup_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(item_pickup_native PROPERTIES SKIP_RETURN_CODE 77)
# EDF4.1's pre-mission scenes (src/edf41before.cpp): the patched call in Before(), _DeleteAllMenuUi, the fade screen name.
add_test(NAME edf41_before_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/edf41_before_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(edf41_before_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "PYTHONIOENCODING=utf-8;PYTHONUTF8=1")
# The 406 Begaruta's jet group (src/edf41mech_boost.h): the stubs run on fake slots; the EDF.dll facts behind them.
add_executable(edf41mech_boost_test tests/edf41mech_boost_test.cpp)
target_include_directories(edf41mech_boost_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(edf41mech_boost_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME edf41mech_boost COMMAND edf41mech_boost_test)
add_dependencies(offline_checks edf41mech_boost_test)
add_test(NAME edf41mech_boost_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/edf41mech_boost_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(edf41mech_boost_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "PYTHONIOENCODING=utf-8;PYTHONUTF8=1")
# V301 on Vehicle601_Tank (pylib/edf41tank.py CLASS_POSED): the class turns the gun bone's local in place each frame.
add_test(NAME edf41tank_pose_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/edf41tank_pose_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(edf41tank_pose_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "PYTHONIOENCODING=utf-8;PYTHONUTF8=1")
# The stock join mark (hidden while the map recruits) and the free-squad cover a recruited squad keeps (src/npcai.cpp
# InstallFreeSquadCover): the patched bytes and the original visit run on stand-ins against the real EDF.dll.
add_test(NAME npc_cover_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/npc_cover_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(npc_cover_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "PYTHONIOENCODING=utf-8;PYTHONUTF8=1")
# The soldiers' own dashes (src/npcai.cpp Mobility; docs/re/npc-mobility-re.md): the signatures it checks, the states the
# presses enter, the only writers of d7B / d72, the Wing Diver's energy spend run on a stand-in.
add_test(NAME npc_mobility_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/npc_mobility_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(npc_mobility_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "PYTHONIOENCODING=utf-8;PYTHONUTF8=1")
# The Proteus shield's round carries its model into the IFC (src/ifc_model.h; test hub report #6, the B-key crash):
# the copy against fake visitors, its wiring in jet_bay.cpp / make_proteus.py, and the contract on the real EDF.dll.
add_executable(ifc_model_test EXCLUDE_FROM_ALL tests/ifc_model_test.cpp)
target_compile_options(ifc_model_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks ifc_model_test)
add_test(NAME ifc_model COMMAND ifc_model_test)
add_test(NAME ifc_model_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/ifc_model_guard.py")
add_test(NAME ifc_model_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/ifc_model_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(ifc_model_native PROPERTIES SKIP_RETURN_CODE 77)
# In shares run side by side (each case a compile of its own): every 4th case from the I-th.
foreach(_shard RANGE 0 3)
  add_test(NAME playerjet_recovery_${_shard} COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/playerjet_recovery_check.py"
      --build-dir "${CMAKE_BINARY_DIR}" --negative-controls --shard ${_shard}/4)
endforeach()
# Production launch heat and cooling, including the overheat latch before the launch frame's cooling.
add_executable(drill_heat_test EXCLUDE_FROM_ALL tests/drill_heat_test.cpp)
target_link_libraries(drill_heat_test PRIVATE edf6common user32)
target_include_directories(drill_heat_test PRIVATE src common)
target_compile_options(drill_heat_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(drill_heat_test PRIVATE /OPT:REF)
add_dependencies(offline_checks drill_heat_test)
add_test(NAME drill_heat COMMAND drill_heat_test)
add_executable(drill_sync_test EXCLUDE_FROM_ALL tests/drill_sync_test.cpp)
target_link_libraries(drill_sync_test PRIVATE edf6common user32)
target_include_directories(drill_sync_test PRIVATE src common)
target_compile_options(drill_sync_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(drill_sync_test PRIVATE /OPT:REF)
add_dependencies(offline_checks drill_net_test mech_jump_test drill_sync_test seat_net_test object_net_test dreadnought_net_test dreadnought_deck_test)
add_test(NAME drill_sync COMMAND drill_sync_test)
add_executable(drill_launch_test EXCLUDE_FROM_ALL tests/drill_launch_test.cpp)
target_link_libraries(drill_launch_test PRIVATE edf6common user32)
target_include_directories(drill_launch_test PRIVATE src common)
target_compile_options(drill_launch_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(drill_launch_test PRIVATE /OPT:REF)
add_dependencies(offline_checks drill_launch_test)
add_test(NAME drill_launch COMMAND drill_launch_test)
add_executable(drill_hud_binding_test EXCLUDE_FROM_ALL tests/drill_hud_binding_test.cpp)
target_include_directories(drill_hud_binding_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(drill_hud_binding_test PRIVATE edf6common)
target_compile_options(drill_hud_binding_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks drill_hud_binding_test)
add_test(NAME drill_hud_binding COMMAND drill_hud_binding_test)
add_test(NAME drill_model_rotation COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/drill_model_rotation_test.py")
# The EDF4.1 classes' network layer (src/edf41net.h): the wire (always), the production code on the real EDF.dll (by hand:
# edf41net_native_test <EDF.dll>, as drill_net_native_test).
add_executable(edf41net_test tests/edf41net_test.cpp)
target_compile_options(edf41net_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME edf41net COMMAND edf41net_test)
# UfoRobo's death is final (src/edf41robo_body.h: after Die only S10 -> S11).
add_executable(edf41robo_body_test tests/edf41robo_body_test.cpp)
target_compile_options(edf41robo_body_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME edf41robo_body COMMAND edf41robo_body_test)
# UfoRobo's robot AI as 4.1's (src/edf41robo_ai.h): A5 holds the AI through the attack, the robot walks between attacks.
add_executable(edf41robo_ai_test tests/edf41robo_ai_test.cpp)
target_compile_options(edf41robo_ai_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME edf41robo_ai COMMAND edf41robo_ai_test)
# EDF6 DragonSmall's get-up rule in its knock-down state (src/edf41dragon_wake.h), logged for 4.1's giant dragon.
add_executable(edf41dragon_wake_test tests/edf41dragon_wake_test.cpp)
target_compile_options(edf41dragon_wake_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME edf41dragon_wake COMMAND edf41dragon_wake_test)
# UfoMother301's rest poses (src/edf41mother_pose.h: the hull closed, the cannons folded until the script enables them).
add_executable(edf41mother_pose_test tests/edf41mother_pose_test.cpp)
target_compile_options(edf41mother_pose_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME edf41mother_pose COMMAND edf41mother_pose_test)
# A ported part's hit bodies on a layer the area damage's query meets (src/edf41_hitlayer.h: rockets / missiles reach the parts).
add_executable(edf41_hitlayer_test tests/edf41_hitlayer_test.cpp)
target_compile_options(edf41_hitlayer_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME edf41_hitlayer COMMAND edf41_hitlayer_test)
# A plugin-made bullet (FireMade, no model) leaves the per-frame model list when its class poses an unchecked model
# (src/edf41_bullet_model_logic.h, docs/re/plugin-bullet-model-re.md).
add_executable(edf41_bullet_model_test tests/edf41_bullet_model_test.cpp)
target_compile_options(edf41_bullet_model_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME edf41_bullet_model COMMAND edf41_bullet_model_test)
add_dependencies(offline_checks edf41_bullet_model_test)
add_test(NAME edf41_bullet_model_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/edf41_bullet_model_guard.py")
add_test(NAME edf41_bullet_model_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/edf41_bullet_model_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(edf41_bullet_model_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "PYTHONIOENCODING=utf-8;PYTHONUTF8=1")
# Native projectile inputs are checked against the installed image without launching it.
add_executable(picture_rounds_test EXCLUDE_FROM_ALL tests/picture_rounds_test.cpp src/picture_rounds_logic.cpp)
target_include_directories(picture_rounds_test PRIVATE src common)
target_compile_options(picture_rounds_test PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
add_dependencies(offline_checks picture_rounds_test)
add_test(NAME picture_rounds COMMAND picture_rounds_test)
add_test(NAME picture_rounds_sigs COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/picture_rounds_sig_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(picture_rounds_sigs PROPERTIES SKIP_RETURN_CODE 77)
add_executable(picture_rounds_window_test EXCLUDE_FROM_ALL tests/picture_rounds_window_test.cpp
    src/picture_rounds_logic.cpp src/snapshot.cpp)
target_include_directories(picture_rounds_window_test PRIVATE src common)
target_compile_options(picture_rounds_window_test PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
add_dependencies(offline_checks picture_rounds_window_test)
add_test(NAME picture_rounds_window COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/picture_rounds_sig_audit.py"
    "${EDF6_NATIVE_DLL}" "$<TARGET_FILE:picture_rounds_window_test>")
set_tests_properties(picture_rounds_window PROPERTIES SKIP_RETURN_CODE 77)
add_executable(edf41net_native_test EXCLUDE_FROM_ALL tests/edf41net_native_test.cpp)
target_link_libraries(edf41net_native_test PRIVATE edf6common user32)
target_include_directories(edf41net_native_test PRIVATE src common)
target_compile_options(edf41net_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
# The sound command queue, the playback tokens and the sound thread (src/sound_async_core.h), against a recording CRI.
add_executable(sound_async_core_test tests/sound_async_core_test.cpp)
target_include_directories(sound_async_core_test PRIVATE src)
target_compile_options(sound_async_core_test PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
add_test(NAME sound_async_core COMMAND sound_async_core_test)
set_tests_properties(sound_async_core PROPERTIES TIMEOUT 170)

# The stock sound module on the real EDF.dll (mapped privately, no entry point), its CRI replaced by a recorder: the same
# calls in the same order with and without src/sound_async.cpp.
add_executable(sound_async_native_test EXCLUDE_FROM_ALL tests/sound_async_native_test.cpp)
target_link_libraries(sound_async_native_test PRIVATE edf6common user32)
target_include_directories(sound_async_native_test PRIVATE src common)
target_compile_options(sound_async_native_test PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
add_dependencies(offline_checks sound_async_native_test)
add_test(NAME sound_async_native COMMAND sound_async_native_test "${EDF6_NATIVE_DLL}")
set_tests_properties(sound_async_native PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 170)
add_executable(drill_net_native_test EXCLUDE_FROM_ALL tests/drill_net_native_test.cpp)
target_link_libraries(drill_net_native_test PRIVATE edf6common user32)
target_include_directories(drill_net_native_test PRIVATE src common)
target_compile_options(drill_net_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_executable(online_authority_seat_test EXCLUDE_FROM_ALL tests/online_authority_seat_test.cpp)
target_link_libraries(online_authority_seat_test PRIVATE edf6common user32)
target_include_directories(online_authority_seat_test PRIVATE src common)
target_compile_options(online_authority_seat_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(online_authority_seat_test PRIVATE /OPT:REF)
add_dependencies(offline_checks online_authority_seat_test)
add_test(NAME online_authority_seat COMMAND online_authority_seat_test)

add_executable(sazabi_runtime_test EXCLUDE_FROM_ALL tests/sazabi_runtime_test.cpp)
target_link_libraries(sazabi_runtime_test PRIVATE edf6common user32)
target_include_directories(sazabi_runtime_test PRIVATE src common)
target_compile_options(sazabi_runtime_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(sazabi_runtime_test PRIVATE /OPT:REF)
add_dependencies(offline_checks sazabi_runtime_test)
add_test(NAME sazabi_runtime COMMAND sazabi_runtime_test)
add_executable(sazabi_net_test tests/sazabi_net_test.cpp)
target_compile_options(sazabi_net_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME sazabi_net COMMAND sazabi_net_test)
add_executable(sazabi_net_runtime_test EXCLUDE_FROM_ALL tests/sazabi_net_runtime_test.cpp)
target_include_directories(sazabi_net_runtime_test PRIVATE src common)
target_link_libraries(sazabi_net_runtime_test PRIVATE edf6common user32)
target_compile_options(sazabi_net_runtime_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(sazabi_net_runtime_test PRIVATE /OPT:REF)
add_dependencies(offline_checks sazabi_net_test sazabi_net_runtime_test)
add_test(NAME sazabi_net_runtime COMMAND sazabi_net_runtime_test)
# The Sazabi's trigger requests (src/sazabi_arms.h Ask): a tap fires once, a release no extra round.
add_executable(sazabi_ask_test EXCLUDE_FROM_ALL tests/sazabi_ask_test.cpp)
target_include_directories(sazabi_ask_test PRIVATE src common third_party/EDFModLoader)
target_compile_options(sazabi_ask_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks sazabi_ask_test)
add_test(NAME sazabi_ask COMMAND sazabi_ask_test)
add_test(NAME sazabi_net_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/sazabi_net_guard.py")
add_executable(sazabi_net_native_test EXCLUDE_FROM_ALL tests/sazabi_net_native_test.cpp src/drill_net.cpp)
target_include_directories(sazabi_net_native_test PRIVATE src common)
target_link_libraries(sazabi_net_native_test PRIVATE edf6common user32)
target_compile_options(sazabi_net_native_test PRIVATE /W4 /WX /utf-8 /permissive-)

add_executable(npc_gunner_aim_test EXCLUDE_FROM_ALL tests/npc_gunner_aim_test.cpp)
target_include_directories(npc_gunner_aim_test PRIVATE src common)
target_link_libraries(npc_gunner_aim_test PRIVATE edf6common)
target_compile_options(npc_gunner_aim_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks npc_gunner_aim_test)
add_test(NAME npc_gunner_aim COMMAND npc_gunner_aim_test)
add_test(NAME sightzoom_native COMMAND sightzoom_test "${EDF6_NATIVE_DLL}")
set_tests_properties(sightzoom_native PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME npc_gunner_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/npc_gunner_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(npc_gunner_native PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME npc_mech_aim_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/npc_mech_aim_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(npc_mech_aim_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)
# The NPCs' backpack weapons: the source guard always, the code read against an installed EDF.dll when one is given.
add_test(NAME npc_backpack_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/npc_backpack_guard.py")
add_test(NAME npc_backpack_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/npc_backpack_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(npc_backpack_native PROPERTIES SKIP_RETURN_CODE 77)
add_executable(airframe_shape_test EXCLUDE_FROM_ALL tests/airframe_shape_test.cpp)
target_include_directories(airframe_shape_test PRIVATE src)
target_compile_options(airframe_shape_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks airframe_shape_test)
add_test(NAME airframe_shape COMMAND airframe_shape_test)
add_executable(airframe_constructor_test EXCLUDE_FROM_ALL tests/airframe_constructor_test.cpp)
target_link_libraries(airframe_constructor_test PRIVATE edf6common)
target_compile_options(airframe_constructor_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(airframe_constructor_test PRIVATE /OPT:REF)
add_dependencies(offline_checks airframe_constructor_test)
add_test(NAME airframe_constructor COMMAND airframe_constructor_test)
add_test(NAME airframe_constructor_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/airframe_constructor_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(airframe_constructor_native PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME aircraft_locator_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/aircraft_locator_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(aircraft_locator_native PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME aircraft_class_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/aircraft_class_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(aircraft_class_native PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME medic_native_heal COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/medic_native_heal_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(medic_native_heal PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME heli_yaw_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/heli_yaw_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(heli_yaw_native PROPERTIES SKIP_RETURN_CODE 77)

add_executable(heli_shield_gate_native_test EXCLUDE_FROM_ALL tests/heli_shield_gate_native_test.cpp)
target_include_directories(heli_shield_gate_native_test PRIVATE src common)
target_link_libraries(heli_shield_gate_native_test PRIVATE edf6common)
target_compile_options(heli_shield_gate_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks heli_shield_gate_native_test)
add_test(NAME heli_shield_gate_native COMMAND heli_shield_gate_native_test "${EDF6_NATIVE_DLL}")
set_tests_properties(heli_shield_gate_native PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME katyusha_native_rack COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/katyusha_native_rack_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(katyusha_native_rack PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME supportunit_allies_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/supportunit_allies_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(supportunit_allies_native PROPERTIES SKIP_RETURN_CODE 77)

add_executable(edf5_campaign_native_test EXCLUDE_FROM_ALL tests/edf5_campaign_native_test.cpp)
target_include_directories(edf5_campaign_native_test PRIVATE src common)
target_link_libraries(edf5_campaign_native_test PRIVATE edf6common)
target_compile_options(edf5_campaign_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks edf5_campaign_native_test)
add_test(NAME edf5_campaign_native COMMAND edf5_campaign_native_test "${EDF6_NATIVE_DLL}")
add_test(NAME edf5_campaign_partial_install COMMAND edf5_campaign_native_test "${EDF6_NATIVE_DLL}" 3)
add_test(NAME edf5_campaign_chained COMMAND edf5_campaign_native_test "${EDF6_NATIVE_DLL}" chain)
add_test(NAME edf5_campaign_foreign_site COMMAND edf5_campaign_native_test "${EDF6_NATIVE_DLL}" foreign)
add_test(NAME ported_missions_unlock_native COMMAND edf5_campaign_native_test "${EDF6_NATIVE_DLL}" unlock)
# The route guide hook on a private EDF.dll mapping: every constructor call redirected, each caller's guide corrected.
# The hit prediction against the game's own hit-acceptance overrides on a private EDF.dll mapping
# (tests/hit_accept_native_test.cpp; src/wastedfire.cpp, src/hit_predict.h).
add_executable(hit_accept_native_test EXCLUDE_FROM_ALL tests/hit_accept_native_test.cpp)
target_include_directories(hit_accept_native_test PRIVATE src common)
target_link_libraries(hit_accept_native_test PRIVATE edf6common)
target_compile_options(hit_accept_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks hit_accept_native_test)
add_test(NAME hit_accept_native COMMAND hit_accept_native_test "${EDF6_NATIVE_DLL}")
set_tests_properties(hit_accept_native PROPERTIES SKIP_RETURN_CODE 77)
add_executable(route_guide_native_test EXCLUDE_FROM_ALL tests/route_guide_native_test.cpp)
target_include_directories(route_guide_native_test PRIVATE src common)
target_link_libraries(route_guide_native_test PRIVATE edf6common)
target_compile_options(route_guide_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks route_guide_native_test)
add_test(NAME route_guide_native COMMAND route_guide_native_test "${EDF6_NATIVE_DLL}")
add_test(NAME route_guide_foreign_site COMMAND route_guide_native_test "${EDF6_NATIVE_DLL}" foreign)
add_test(NAME route_guide_partial_install COMMAND route_guide_native_test "${EDF6_NATIVE_DLL}" partial)
set_tests_properties(route_guide_native route_guide_foreign_site route_guide_partial_install PROPERTIES SKIP_RETURN_CODE 77)
set_tests_properties(edf5_campaign_native edf5_campaign_partial_install edf5_campaign_chained edf5_campaign_foreign_site ported_missions_unlock_native
                     PROPERTIES SKIP_RETURN_CODE 77)
# The mission packs' save marker through EDF.dll's own reset / load-apply / checksum / seen writers (private mapping).
add_executable(mission_pack_save_native_test EXCLUDE_FROM_ALL tests/mission_pack_save_native_test.cpp)
target_compile_options(mission_pack_save_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks mission_pack_save_native_test)
add_test(NAME mission_pack_save_native COMMAND mission_pack_save_native_test "${EDF6_NATIVE_DLL}")
set_tests_properties(mission_pack_save_native PROPERTIES SKIP_RETURN_CODE 77)
# In EDF5_LIFECYCLE_SHARDS parts run side by side, packed by their measured seconds
# (tests/edf5_campaign_lifecycle_seconds.json): whole it took 59 s (2026-12-25).
# Each simulated install creates an independent world map tree. On small test volumes
# run two such trees at once, retaining all four shards and all transaction tests.
option(EDF6_SMALL_TEST_VOLUME "Limit concurrent full campaign scratch copies" OFF)
set(EDF5_LIFECYCLE_SHARDS 4)
math(EXPR _edf5_lifecycle_last "${EDF5_LIFECYCLE_SHARDS} - 1")
foreach(_shard RANGE ${_edf5_lifecycle_last})
  add_test(NAME edf5_campaign_lifecycle_${_shard} COMMAND "${Python3_EXECUTABLE}"
           "${CMAKE_SOURCE_DIR}/tests/test_edf5_campaign_lifecycle.py" --shard ${_shard}/${EDF5_LIFECYCLE_SHARDS})
  if(EDF6_SMALL_TEST_VOLUME)
    math(EXPR _install_volume_lane "${_shard} % 2")
    set_tests_properties(edf5_campaign_lifecycle_${_shard}
                         PROPERTIES RESOURCE_LOCK install_volume_${_install_volume_lane})
  endif()
endforeach()

add_executable(npc_gunners_online_test EXCLUDE_FROM_ALL tests/npc_gunners_online_test.cpp $<TARGET_OBJECTS:test_ground_navigation>)
target_link_libraries(npc_gunners_online_test PRIVATE edf6common user32)
target_include_directories(npc_gunners_online_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_compile_options(npc_gunners_online_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(npc_gunners_online_test PRIVATE /OPT:REF)
add_dependencies(offline_checks npc_gunners_online_test)
add_test(NAME npc_gunners_online COMMAND npc_gunners_online_test)
# rip_sampler: an out-of-process sampling profiler for the running game (tools/rip_sampler.cpp; summarised by
# tools/rip_analyze.py, docs/re/frame-pacing-re.md); never shipped: cmake --build build --target rip_sampler
add_executable(rip_sampler EXCLUDE_FROM_ALL tools/rip_sampler.cpp)
target_link_libraries(rip_sampler PRIVATE dbghelp psapi winmm)
target_compile_options(rip_sampler PRIVATE /W4 /WX /utf-8 /permissive-)
add_executable(rip_sampler_test EXCLUDE_FROM_ALL tests/rip_sampler_test.cpp)
target_compile_options(rip_sampler_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(rip_sampler_test rip_sampler)
add_dependencies(offline_checks rip_sampler_test)
add_test(NAME rip_sampler COMMAND rip_sampler_test)
# perf_ruler: the ruler's standard state on this machine and a stand-in for the game (tools/perf_ruler.cpp; read by
# tools/perf_standard.py); never shipped: cmake --build build --target perf_ruler
add_executable(perf_ruler EXCLUDE_FROM_ALL tools/perf_ruler.cpp src/perf_standard.cpp)
target_include_directories(perf_ruler PRIVATE src)
target_link_libraries(perf_ruler PRIVATE edf6common)
set_target_properties(perf_ruler PROPERTIES CXX_STANDARD 20)   # std::atomic wait, the stand-in's two threads
target_compile_options(perf_ruler PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks perf_ruler)   # built in CI so it keeps compiling; never run there

# Optional companion of the locally built land battleship mission.
add_library(EDF6LandBattleship MODULE native/land_battleship.cpp)
target_include_directories(EDF6LandBattleship PRIVATE third_party/EDFModLoader)
target_link_libraries(EDF6LandBattleship PRIVATE edf6common psapi)
target_compile_options(EDF6LandBattleship PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(EDF6LandBattleship PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tools")

# EDF6Autopilot: a test-only plugin for background measurement runs (tests/autopilot/autopilot.cpp, driven by
# tests/autopilot/drive.py); a MODULE into build/tools, never shipped:
# cmake --build build --target EDF6Autopilot
add_library(EDF6Autopilot MODULE EXCLUDE_FROM_ALL tests/autopilot/autopilot.cpp tests/autopilot/airdrop_probe.cpp
            tests/autopilot/wdenergy_probe.cpp tests/autopilot/hector_probe.cpp tests/autopilot/players_probe.cpp
            tests/autopilot/plasma_probe.cpp tests/autopilot/building_probe.cpp tests/autopilot/mushroom_probe.cpp
            tests/autopilot/umbra_probe.cpp tests/autopilot/heap_probe.cpp tests/autopilot/physics_probe.cpp
            tests/autopilot/audio_mute.cpp tests/autopilot/voxel_probe.cpp)
target_include_directories(EDF6Autopilot PRIVATE third_party/EDFModLoader)
target_link_libraries(EDF6Autopilot PRIVATE edf6common psapi ole32)
target_include_directories(EDF6Autopilot PRIVATE common)
target_compile_options(EDF6Autopilot PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(EDF6Autopilot PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tools")

# The autopilot's heap probe (mem-3) offline: live allocations by call path, freed / reallocated ones not counted.
add_executable(heap_probe_test tests/heap_probe_test.cpp tests/autopilot/heap_probe.cpp)
target_include_directories(heap_probe_test PRIVATE tests/autopilot)
target_link_libraries(heap_probe_test PRIVATE psapi)
target_compile_options(heap_probe_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME heap_probe COMMAND heap_probe_test)
# The autopilot's held keys offline: a key let go before the game's frame read it stays down for one whole frame.
add_executable(key_hold_test tests/key_hold_test.cpp)
target_include_directories(key_hold_test PRIVATE tests/autopilot)
target_compile_options(key_hold_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME key_hold COMMAND key_hold_test)
# The autopilot's silence offline, on made-up audio devices (no real one is opened, nothing is played).
add_executable(audio_mute_test tests/audio_mute_test.cpp tests/autopilot/audio_mute.cpp)
target_include_directories(audio_mute_test PRIVATE tests/autopilot)
target_link_libraries(audio_mute_test PRIVATE ole32)
target_compile_options(audio_mute_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME audio_mute COMMAND audio_mute_test)

add_executable(fieldshare_test tests/fieldshare_test.cpp)
target_include_directories(fieldshare_test PRIVATE src common)
target_link_libraries(fieldshare_test PRIVATE edf6common)
target_compile_options(fieldshare_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME fieldshare COMMAND fieldshare_test)
add_executable(terrain_destruct_test tests/terrain_destruct_test.cpp)
target_include_directories(terrain_destruct_test PRIVATE src common)
target_compile_options(terrain_destruct_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME terrain_destruct COMMAND terrain_destruct_test)
add_test(NAME terrain_landing_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" terrain_landing_guard)
target_sources(EDF6VehicleCrew PRIVATE src/ground_scorch_runtime.cpp)
add_executable(ground_scorch_test tests/ground_scorch_test.cpp src/ground_scorch_runtime.cpp)
target_include_directories(ground_scorch_test PRIVATE src common)
target_compile_options(ground_scorch_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks ground_scorch_test)
add_test(NAME ground_scorch COMMAND ground_scorch_test)
# One building's wreck in one collision group (src/building_wreck_group_logic.h, docs/re/building-collapse-re.md §6.8).
add_executable(building_wreck_group_test tests/building_wreck_group_test.cpp)
target_compile_options(building_wreck_group_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks building_wreck_group_test)
add_test(NAME building_wreck_group COMMAND building_wreck_group_test)
add_test(NAME building_wreck_group_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/building_wreck_group_guard.py")
# The voxel buildings' interfaces (src/voxel_*.h; docs/plan-2026-12-22-voxel-buildings.md).
add_executable(voxel_contract_test tests/voxel_contract_test.cpp)
target_include_directories(voxel_contract_test PRIVATE src common)
target_compile_options(voxel_contract_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks voxel_contract_test)
add_test(NAME voxel_contract COMMAND voxel_contract_test)
# Their core: what an event takes out, what holds, the collision's boxes, the bytes (src/voxel_core.h).
foreach(part carve structure rubble boxes codec forms)
    add_executable(voxel_${part}_test tests/voxel_${part}_test.cpp ${EDF6_VOXEL_CORE})
    target_include_directories(voxel_${part}_test PRIVATE src)
    target_compile_options(voxel_${part}_test PRIVATE /W4 /WX /utf-8 /permissive-)
    add_dependencies(offline_checks voxel_${part}_test)
    add_test(NAME voxel_${part} COMMAND voxel_${part}_test)
endforeach()
# Their collision and what falls off them (src/voxel_collision.h, src/voxel_motion.h), against a port that records.
foreach(part collision motion)
    add_executable(voxel_${part}_test tests/voxel_${part}_test.cpp src/voxel_collision.cpp src/voxel_motion.cpp src/voxel_motion_rules.cpp
        ${EDF6_VOXEL_CORE})
    target_include_directories(voxel_${part}_test PRIVATE src common)
    target_compile_options(voxel_${part}_test PRIVATE /W4 /WX /utf-8 /permissive-)
    add_dependencies(offline_checks voxel_${part}_test)
    add_test(NAME voxel_${part} COMMAND voxel_${part}_test)
endforeach()
# What the runtime decides by sums alone (src/voxel_runtime.h, below its line).
add_executable(voxel_schedule_test tests/voxel_schedule_test.cpp src/voxel_schedule.cpp)
target_include_directories(voxel_schedule_test PRIVATE src common)
target_compile_options(voxel_schedule_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks voxel_schedule_test)
add_test(NAME voxel_schedule COMMAND voxel_schedule_test)
# The game's side of it compiled with the offline checks too; only the plugin links it.
add_library(voxel_havok_compile OBJECT src/voxel_havok.cpp)
target_include_directories(voxel_havok_compile PRIVATE src common third_party/EDFModLoader)
target_compile_options(voxel_havok_compile PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks voxel_havok_compile)
# The shapes themselves, made by the real EDF.dll's functions, against the matter they stand for.
add_executable(voxel_shape_native_test EXCLUDE_FROM_ALL tests/voxel_shape_native_test.cpp src/voxel_havok_shape.cpp src/voxel_collision.cpp src/voxel_motion_rules.cpp ${EDF6_VOXEL_CORE})
target_include_directories(voxel_shape_native_test PRIVATE src common third_party/EDFModLoader)
target_link_libraries(voxel_shape_native_test PRIVATE edf6common)
target_compile_options(voxel_shape_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks voxel_shape_native_test)
add_test(NAME voxel_shape_native COMMAND voxel_shape_native_test "${EDF6_NATIVE_DLL}")
set_tests_properties(voxel_shape_native PROPERTIES SKIP_RETURN_CODE 77)
add_executable(airframe_shape_native_test EXCLUDE_FROM_ALL tests/airframe_shape_native_test.cpp
    src/airframe_shape.cpp src/voxel_havok_shape.cpp src/voxel_collision.cpp src/voxel_motion_rules.cpp ${EDF6_VOXEL_CORE})
target_include_directories(airframe_shape_native_test PRIVATE src common third_party/EDFModLoader)
target_link_libraries(airframe_shape_native_test PRIVATE edf6common)
target_compile_options(airframe_shape_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks airframe_shape_native_test)
add_test(NAME airframe_shape_native COMMAND airframe_shape_native_test "${EDF6_NATIVE_DLL}")
set_tests_properties(airframe_shape_native PROPERTIES SKIP_RETURN_CODE 77)
# The voxel surface's compute shaders (src/voxel_shaders.h), compiled here: whatever builds src/voxel_surface.cpp calls
# edf6_voxel_shaders(<target>) to have their bytecode, voxel_shaders_code.inc.
add_executable(voxel_shader_compile EXCLUDE_FROM_ALL tools/voxel_shader_compile.cpp)
target_include_directories(voxel_shader_compile PRIVATE src common)
target_link_libraries(voxel_shader_compile PRIVATE d3dcompiler)
target_compile_options(voxel_shader_compile PRIVATE /W4 /WX /utf-8 /permissive-)
set(EDF6_VOXEL_SHADERS "${CMAKE_BINARY_DIR}/generated/voxel/voxel_shaders_code.inc")
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/generated/voxel")
add_custom_command(OUTPUT "${EDF6_VOXEL_SHADERS}"
  COMMAND voxel_shader_compile "${EDF6_VOXEL_SHADERS}"
  DEPENDS voxel_shader_compile
  COMMENT "Compiling the voxel surface's shaders" VERBATIM)
add_custom_target(voxel_shaders_code DEPENDS "${EDF6_VOXEL_SHADERS}")
function(edf6_voxel_shaders target)
  add_dependencies(${target} voxel_shaders_code)
  target_include_directories(${target} PRIVATE "${CMAKE_BINARY_DIR}/generated/voxel")
endfunction()
# The voxel buildings' surface: the plan and the compute shaders, run on WARP (src/voxel_surface*.cpp, src/voxel_shaders.h).
add_executable(voxel_surface_test EXCLUDE_FROM_ALL tests/voxel_surface_test.cpp src/voxel_surface.cpp src/voxel_surface_plan.cpp src/voxel_collision.cpp
    src/voxel_motion.cpp src/voxel_motion_rules.cpp ${EDF6_VOXEL_CORE})
edf6_voxel_shaders(voxel_surface_test)
# The voxel buildings in the plugin (src/voxel_runtime.h; docs/plan-2026-12-22-voxel-buildings.md).
target_sources(EDF6VehicleCrew PRIVATE src/voxel_runtime.cpp src/voxel_mark.cpp src/voxel_hits.cpp src/voxel_world.cpp src/voxel_selfcheck.cpp src/voxel_yard.cpp src/voxel_work.cpp src/voxel_litter.cpp
    src/voxel_city.cpp src/voxel_prebake.cpp src/voxel_origin.cpp src/voxel_stock.cpp
    src/voxel_schedule.cpp src/voxel_source.cpp src/voxel_net.cpp src/voxel_collision.cpp src/voxel_havok.cpp src/voxel_havok_shape.cpp src/voxel_motion.cpp
    src/voxel_motion_rules.cpp src/voxel_render.cpp src/voxel_surface.cpp src/voxel_surface_plan.cpp ${EDF6_VOXEL_CORE})
target_link_libraries(EDF6VehicleCrew PRIVATE cabinet)
edf6_voxel_shaders(EDF6VehicleCrew)
target_include_directories(voxel_surface_test PRIVATE src common)
target_link_libraries(voxel_surface_test PRIVATE d3d11 dxguid)
target_compile_options(voxel_surface_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks voxel_surface_test)
foreach(part plan reach formed level city planes versions bodies stray slant5 slant10 slant30 slant45 gable outlines1 outlines2 tall hits30 hits46 hits80 many2 many26 many39 battered pixels blast)
  add_test(NAME voxel_surface_${part} COMMAND voxel_surface_test ${part})
  set_tests_properties(voxel_surface_${part} PROPERTIES TIMEOUT 170)
endforeach()
# A stock building's bodies stray and their look, over memory laid out as 0x157580 and 0x17C9F0 leave it (src/voxel_stock_look.h).
add_executable(voxel_stock_look_test EXCLUDE_FROM_ALL tests/voxel_stock_look_test.cpp)
target_include_directories(voxel_stock_look_test PRIVATE src common)
target_link_libraries(voxel_stock_look_test PRIVATE edf6common)
target_compile_options(voxel_stock_look_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks voxel_stock_look_test)
add_test(NAME voxel_stock_look COMMAND voxel_stock_look_test)
# The surface in the game's passes (src/voxel_render.cpp): its pure half, and the hooks run on WARP over a renderer laid out as the
# game's, four recording threads at once; then the sites against the real EDF.dll.
add_executable(voxel_render_test EXCLUDE_FROM_ALL tests/voxel_render_test.cpp src/voxel_render.cpp src/voxel_surface.cpp src/voxel_surface_plan.cpp)
edf6_voxel_shaders(voxel_render_test)
target_compile_definitions(voxel_render_test PRIVATE EDF6_VOXEL_RENDER_TEST)
target_include_directories(voxel_render_test PRIVATE src common)
target_link_libraries(voxel_render_test PRIVATE edf6common d3d11 dxguid d3dcompiler)
target_compile_options(voxel_render_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks voxel_render_test)
foreach(part logic install draw fault)
  add_test(NAME voxel_render_${part} COMMAND voxel_render_test ${part})
  set_tests_properties(voxel_render_${part} PROPERTIES TIMEOUT 170)
endforeach()
add_test(NAME voxel_render_sites COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/voxel_render_sites_test.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(voxel_render_sites PROPERTIES SKIP_RETURN_CODE 77)
# The fracture material (pylib/voxel_fracture.py): its numbers against src/voxel_shaders.h, the tiles repeating, the mdb read back.
add_test(NAME voxel_fracture COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_voxel_fracture.py")
# The packs' names as the plugin reads and asks them (src/map_pack_names.h), and the fracture pack from its generator to that lookup.
add_executable(map_pack_names_test EXCLUDE_FROM_ALL tests/map_pack_names_test.cpp)
target_include_directories(map_pack_names_test PRIVATE src)
target_compile_options(map_pack_names_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks map_pack_names_test)
add_test(NAME map_pack_names COMMAND map_pack_names_test)
add_test(NAME voxel_fracture_pack COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/voxel_fracture_pack_test.py" "$<TARGET_FILE:map_pack_names_test>")
set_tests_properties(voxel_fracture_pack PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 170)
# The damaged buildings and their frame (src/voxel_yard.h, src/voxel_work.h): what is met is what is drawn, tick by tick.
add_executable(voxel_yard_test tests/voxel_yard_test.cpp src/voxel_hits.cpp src/voxel_selfcheck.cpp src/voxel_yard.cpp src/voxel_work.cpp src/voxel_litter.cpp src/voxel_schedule.cpp src/voxel_source.cpp src/voxel_origin.cpp src/voxel_net.cpp
    src/voxel_collision.cpp src/voxel_motion.cpp src/voxel_motion_rules.cpp src/voxel_surface.cpp src/voxel_surface_plan.cpp ${EDF6_VOXEL_CORE})
edf6_voxel_shaders(voxel_yard_test)
target_include_directories(voxel_yard_test PRIVATE src common)
target_link_libraries(voxel_yard_test PRIVATE d3d11 dxguid)
target_compile_options(voxel_yard_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks voxel_yard_test)
foreach(part hole stock heard late broken apart midway turned demolished veiled wade stuck leaving melted falls leaves people room remote kept fault refused dug sunken cellars basement full cut again leaning sinks forms hang fire budget turns decided timeup lies lieshigh cheap self pictures strays heaps lanes nearest sunk origin relaid inside wayout first)
  add_test(NAME voxel_yard_${part} COMMAND voxel_yard_test ${part})
  set_tests_properties(voxel_yard_${part} PROPERTIES TIMEOUT 170)
endforeach()
set_tests_properties(voxel_yard_heaps PROPERTIES TIMEOUT 300)       # its pictures are drawn on the processor: 110 to 170 s beside another test
# The same of any building, the installed game's and all the generated ones (tools/voxel_break.py): by hand; what it found stays as cases of voxel_yard_test.
add_executable(voxel_break_check EXCLUDE_FROM_ALL tests/voxel_break_check.cpp src/voxel_surface.cpp src/voxel_surface_plan.cpp src/voxel_collision.cpp
    src/voxel_motion.cpp src/voxel_motion_rules.cpp ${EDF6_VOXEL_CORE})
edf6_voxel_shaders(voxel_break_check)
target_include_directories(voxel_break_check PRIVATE src common tests)
target_link_libraries(voxel_break_check PRIVATE d3d11 dxguid)
target_compile_options(voxel_break_check PRIVATE /W4 /WX /utf-8 /permissive-)
# Pictures of the same surface without the game (tools/voxel_surface_shot.py): by hand, no test.
add_executable(voxel_surface_shot EXCLUDE_FROM_ALL tools/voxel_surface_shot.cpp src/voxel_surface.cpp src/voxel_surface_plan.cpp)
edf6_voxel_shaders(voxel_surface_shot)
target_include_directories(voxel_surface_shot PRIVATE src common)
target_link_libraries(voxel_surface_shot PRIVATE d3d11 dxguid d3dcompiler)
target_compile_options(voxel_surface_shot PRIVATE /W4 /WX /utf-8 /permissive-)
# The stock blast mark kept off them, and the soot in its place (src/voxel_mark.h).
add_executable(voxel_mark_test EXCLUDE_FROM_ALL tests/voxel_mark_test.cpp src/voxel_mark.cpp src/gpufx/gpufx_shapes.cpp ${EDF6_VOXEL_CORE})
target_include_directories(voxel_mark_test PRIVATE src common)
target_link_libraries(voxel_mark_test PRIVATE edf6common)
target_compile_options(voxel_mark_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks voxel_mark_test)
add_test(NAME voxel_mark COMMAND voxel_mark_test)
# Where a building's cells come from (src/voxel_source.h): from a recipe; and what the installer bakes from a stock one.
add_executable(voxel_source_test tests/voxel_source_test.cpp src/voxel_source.cpp ${EDF6_VOXEL_CORE})
target_include_directories(voxel_source_test PRIVATE src)
target_compile_options(voxel_source_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks voxel_source_test edf6cmpl)
add_test(NAME voxel_source COMMAND voxel_source_test)
add_test(NAME voxel_bake COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_voxel_bake.py")
# The pure part of their probe (tests/autopilot/voxel_probe.cpp).
add_executable(voxel_probe_logic_test tests/voxel_probe_logic_test.cpp)
target_include_directories(voxel_probe_logic_test PRIVATE tests src common)
target_compile_options(voxel_probe_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks voxel_probe_logic_test)
add_test(NAME voxel_probe_logic COMMAND voxel_probe_logic_test)
# The whole of the city's run without the game: the probe itself on a made town, from its command to its last row, and the judge on those.
add_executable(voxel_probe_city_test EXCLUDE_FROM_ALL tests/voxel_probe_city_test.cpp)
target_include_directories(voxel_probe_city_test PRIVATE tests src common)
target_link_libraries(voxel_probe_city_test PRIVATE edf6common d3d11 dxguid)
target_compile_options(voxel_probe_city_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks voxel_probe_city_test)
add_test(NAME voxel_probe_city COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/voxel_probe_city_run_test.py" "$<TARGET_FILE:voxel_probe_city_test>")
# The judge refuses numbers taken while other programs had the machine (voxel_judge.py busy): nothing else of ctest's runs beside it.
set_tests_properties(voxel_probe_city PROPERTIES RUN_SERIAL TRUE)
add_test(NAME voxel_stock COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_voxel_stock.py")
add_test(NAME make_voxel_stock COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_make_voxel_stock.py")
# The game's own buildings: made before they are hit (src/voxel_prebake.h), and found in their map (src/voxel_city.h).
add_executable(voxel_prebake_test EXCLUDE_FROM_ALL tests/voxel_prebake_test.cpp src/voxel_prebake.cpp)
target_include_directories(voxel_prebake_test PRIVATE src common)
target_compile_options(voxel_prebake_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks voxel_prebake_test)
add_test(NAME voxel_prebake COMMAND voxel_prebake_test)
add_executable(voxel_city_test EXCLUDE_FROM_ALL tests/voxel_city_test.cpp src/voxel_city.cpp src/step_objects_hook.cpp src/voxel_prebake.cpp src/voxel_origin.cpp src/voxel_stock.cpp src/voxel_source.cpp ${EDF6_VOXEL_CORE})
target_include_directories(voxel_city_test PRIVATE src common)
target_link_libraries(voxel_city_test PRIVATE edf6common cabinet)
target_compile_options(voxel_city_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks voxel_city_test edf6cmpl)
add_test(NAME voxel_city COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/voxel_city_test.py" "$<TARGET_FILE:voxel_city_test>")
add_executable(terrain_grass_test tests/terrain_grass_test.cpp)
target_include_directories(terrain_grass_test PRIVATE src common)
target_compile_options(terrain_grass_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME terrain_grass COMMAND terrain_grass_test)
add_executable(terrain_destruct_net_test tests/terrain_destruct_net_test.cpp)
target_include_directories(terrain_destruct_net_test PRIVATE src common)
target_compile_options(terrain_destruct_net_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME terrain_destruct_net COMMAND terrain_destruct_net_test)
# The streamed ground's edit table online (src/streamworld_net.h): a host and its guests through queues.
add_executable(streamworld_net_test tests/streamworld_net_test.cpp)
target_include_directories(streamworld_net_test PRIVATE src common)
target_compile_options(streamworld_net_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks streamworld_net_test)
add_test(NAME streamworld_net COMMAND streamworld_net_test)
# The room's origin moved with the players (src/streamworld_origin.h): 500 km in floats, member windows, the room, the epoch gate.
add_executable(streamworld_origin_test EXCLUDE_FROM_ALL tests/streamworld_origin_test.cpp src/support_protocol.cpp)
target_include_directories(streamworld_origin_test PRIVATE src common)
target_compile_options(streamworld_origin_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks streamworld_origin_test)
add_test(NAME streamworld_origin COMMAND streamworld_origin_test)
add_executable(streamworld_motion_test EXCLUDE_FROM_ALL tests/streamworld_motion_test.cpp)
target_include_directories(streamworld_motion_test PRIVATE src common)
target_compile_options(streamworld_motion_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks streamworld_motion_test)
add_test(NAME streamworld_motion COMMAND streamworld_motion_test)
add_executable(stock_weapon_icon_test EXCLUDE_FROM_ALL tests/stock_weapon_icon_test.cpp)
target_include_directories(stock_weapon_icon_test PRIVATE src)
target_compile_options(stock_weapon_icon_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks stock_weapon_icon_test)
add_test(NAME stock_weapon_icon COMMAND stock_weapon_icon_test "${EDF6_NATIVE_DLL}")
set_tests_properties(stock_weapon_icon PROPERTIES SKIP_RETURN_CODE 77)
add_executable(streamworld_shift_recovery_test EXCLUDE_FROM_ALL tests/streamworld_shift_recovery_test.cpp)
target_include_directories(streamworld_shift_recovery_test PRIVATE src)
target_compile_options(streamworld_shift_recovery_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks streamworld_shift_recovery_test)
add_test(NAME streamworld_shift_recovery COMMAND streamworld_shift_recovery_test)
add_executable(streamworld_shift_reserve_test EXCLUDE_FROM_ALL tests/streamworld_shift_reserve_test.cpp)
target_include_directories(streamworld_shift_reserve_test PRIVATE src)
target_compile_options(streamworld_shift_reserve_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks streamworld_shift_reserve_test)
add_test(NAME streamworld_shift_reserve COMMAND streamworld_shift_reserve_test "${EDF6_NATIVE_DLL}")
set_tests_properties(streamworld_shift_reserve PROPERTIES SKIP_RETURN_CODE 77)
# What a module keeps over a frame goes with the origin (common/edf/origin_shift.h, src/blast_shift.h).
add_executable(origin_shift_test EXCLUDE_FROM_ALL tests/origin_shift_test.cpp)
target_include_directories(origin_shift_test PRIVATE src common)
target_compile_options(origin_shift_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks origin_shift_test)
add_test(NAME origin_shift COMMAND origin_shift_test)
# Every place a module keeps over a frame is listed, and moved by a hook where it must be (tests/origin_shift_state.tsv).
add_test(NAME origin_shift_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/origin_shift_guard.py")
add_test(NAME autopilot_driver COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/autopilot/test_drive.py")
set_tests_properties(autopilot_driver PROPERTIES TIMEOUT 170)
# Real-game tests go to the test laptops while there are any (pylib/live_place.py, tools/remote_live.py).
add_test(NAME live_place COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/live_place_test.py")
# The origin shift probe's request parsing and schedule (src/streamworld_shift_logic.h), and its SWSHIFT analyzer
# (tests/autopilot/streamworld_shift_analyze.py) on made-up logs.
add_executable(streamworld_shift_check EXCLUDE_FROM_ALL tools/streamworld_shift_check.cpp)
target_include_directories(streamworld_shift_check PRIVATE src)
target_compile_options(streamworld_shift_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(streamworld_shift_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_dependencies(offline_checks streamworld_shift_check)
add_test(NAME streamworld_shift_check COMMAND streamworld_shift_check)
add_test(NAME streamworld_shift_analyze COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/streamworld_shift_analyze_test.py")
# The map objects probe's request parsing, fragment and verdicts (src/streamworld_objects_logic.h), and its SWOBJ
# analyzer (tests/autopilot/streamworld_objects_analyze.py) on made-up logs.
add_executable(streamworld_objects_check EXCLUDE_FROM_ALL tools/streamworld_objects_check.cpp)
target_include_directories(streamworld_objects_check PRIVATE src)
target_compile_options(streamworld_objects_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(streamworld_objects_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_dependencies(offline_checks streamworld_objects_check)
add_test(NAME streamworld_objects_check COMMAND streamworld_objects_check)
add_test(NAME streamworld_objects_analyze COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/streamworld_objects_analyze_test.py")
# The extra map pack of one stock model for the streamed-object probe (tools/swobj_pack.py over tools/map_pack.py); the Root.cpk part skips without the game.
add_test(NAME swobj_pack COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/swobj_pack_test.py")
# The extra map pack index (pylib/map_pack_index.py): the names a pack answers, read by src/map_packs.cpp.
add_test(NAME map_pack_index COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/map_pack_index_test.py")
# The streamed world's site props (src/streamworld_props_logic.h): the PROPS table's rules, a prop's fragment, the
# destruction states, the blocks made ready ahead; and the Python writer (pylib/streamworld_props.py) read back by the
# same parser (tests/streamworld_props_test.py runs the check in --file mode).
add_executable(streamworld_props_check EXCLUDE_FROM_ALL tools/streamworld_props_check.cpp)
target_include_directories(streamworld_props_check PRIVATE src)
target_link_libraries(streamworld_props_check PRIVATE edf6common)
target_compile_options(streamworld_props_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(streamworld_props_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_dependencies(offline_checks streamworld_props_check)
add_test(NAME streamworld_props_check COMMAND streamworld_props_check)
# What they decide by the voxel buildings (src/streamworld_props_voxel.h), and that the runtime does decide by it.
add_executable(streamworld_props_voxel_test EXCLUDE_FROM_ALL tests/streamworld_props_voxel_test.cpp src/voxel_origin.cpp src/voxel_source.cpp ${EDF6_VOXEL_CORE})
target_include_directories(streamworld_props_voxel_test PRIVATE src common)
target_link_libraries(streamworld_props_voxel_test PRIVATE edf6common)
target_compile_options(streamworld_props_voxel_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks streamworld_props_voxel_test)
add_test(NAME streamworld_props_voxel COMMAND streamworld_props_voxel_test)
add_test(NAME streamworld_props_voxel_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" streamworld_props_voxel_guard)
# The game behind the voxel buildings (src/voxel_world.cpp) over a game that is not there: who is where, once a frame and after a move.
add_executable(voxel_world_test EXCLUDE_FROM_ALL tests/voxel_world_test.cpp src/voxel_world.cpp)
target_include_directories(voxel_world_test PRIVATE src common third_party/EDFModLoader)
target_link_libraries(voxel_world_test PRIVATE edf6common)
target_compile_options(voxel_world_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks voxel_world_test)
add_test(NAME voxel_world COMMAND voxel_world_test)
# Streamed terrain publication after the render queue is drained.
add_executable(render_landing_test EXCLUDE_FROM_ALL tests/render_landing_test.cpp src/frame_seam.cpp)
target_include_directories(render_landing_test PRIVATE src common)
target_compile_options(render_landing_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks render_landing_test)
add_test(NAME render_landing COMMAND render_landing_test)
# The map model renderer's arrays grown under a running draw (src/render_arrays.cpp, docs/re/streamworld-objects-re.md).
add_executable(render_arrays_check EXCLUDE_FROM_ALL tools/render_arrays_check.cpp)
target_compile_options(render_arrays_check PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(render_arrays_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_dependencies(offline_checks render_arrays_check)
add_test(NAME render_arrays_check COMMAND render_arrays_check)
add_test(NAME render_arrays_sigs COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/render_arrays_sig_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(render_arrays_sigs PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME streamworld_props COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/streamworld_props_test.py"
         "$<TARGET_FILE:streamworld_props_check>")
# Its live run's analyzer (tests/autopilot/streamworld_props_analyze.py) on made-up logs.
add_test(NAME streamworld_props_analyze COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/streamworld_props_analyze_test.py")
# The props' tick counts the near singles after its attaches and replaces a let-go fallen single in the same tick
# (tests/streamworld_props_frame_order_guard.py).
add_test(NAME streamworld_props_frame_order_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/streamworld_props_frame_order_guard.py")
# One real-game test at a time per game folder, first come first served (pylib/gamelease.py, tools/gamequeue.py).
add_test(NAME game_lease COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/game_lease_test.py")
# The test launch of the game without Steam's launch flow (pylib/gamelaunch.py: drive.py, perfrun.py, run_test.py).
add_test(NAME game_launch COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/gamelaunch_test.py")

add_executable(ground_navigation_test tests/ground_navigation_test.cpp)
target_compile_options(ground_navigation_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME ground_navigation COMMAND ground_navigation_test)
# The soldiers' walk along the stock navmesh: the router, the corners, the stall (src/npc_navmesh_logic.h).
add_executable(npc_navmesh_logic_test tests/npc_navmesh_logic_test.cpp)
target_compile_options(npc_navmesh_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME npc_navmesh_logic COMMAND npc_navmesh_logic_test)
add_executable(payload_runtime_test EXCLUDE_FROM_ALL tests/payload_runtime_test.cpp)
target_include_directories(payload_runtime_test PRIVATE src common)
target_link_libraries(payload_runtime_test PRIVATE edf6common user32)
target_compile_options(payload_runtime_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(payload_runtime_test PRIVATE /OPT:REF)
add_dependencies(offline_checks payload_runtime_test)
add_test(NAME payload_runtime COMMAND payload_runtime_test)
add_executable(payload_sight_test EXCLUDE_FROM_ALL tests/payload_sight_test.cpp)
target_include_directories(payload_sight_test PRIVATE src common)
target_link_libraries(payload_sight_test PRIVATE edf6common user32)
target_compile_options(payload_sight_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(payload_sight_test PRIVATE /OPT:REF)
add_dependencies(offline_checks payload_sight_test)
add_test(NAME payload_sight COMMAND payload_sight_test)

add_executable(real_turret_crew_test EXCLUDE_FROM_ALL tests/real_turret_crew_test.cpp)
target_include_directories(real_turret_crew_test PRIVATE common)
target_link_libraries(real_turret_crew_test PRIVATE edf6common)
target_compile_options(real_turret_crew_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(real_turret_crew_test PRIVATE /OPT:REF)
add_dependencies(offline_checks real_turret_crew_test)
add_test(NAME real_turret_crew COMMAND real_turret_crew_test)
target_sources(EDF6VehicleCrew PRIVATE src/mod_room.cpp)
add_executable(mod_room_test tests/mod_room_test.cpp)
target_include_directories(mod_room_test PRIVATE common)
target_link_libraries(mod_room_test PRIVATE edf6common)
target_compile_options(mod_room_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME mod_room_isolation COMMAND mod_room_test "${EDF6_NATIVE_DLL}")
add_executable(support_soldier_test EXCLUDE_FROM_ALL tests/support_soldier_test.cpp)
target_include_directories(support_soldier_test PRIVATE src common)
target_link_libraries(support_soldier_test PRIVATE edf6common)
target_compile_options(support_soldier_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks support_soldier_test)
add_test(NAME support_soldier COMMAND support_soldier_test)
add_executable(npc_tier_test EXCLUDE_FROM_ALL tests/npc_tier_test.cpp)
target_include_directories(npc_tier_test PRIVATE src common)
target_compile_options(npc_tier_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks npc_tier_test)
add_test(NAME npc_tier COMMAND npc_tier_test)
# The weapon / armor level cap's mode rules (src/level_cap_logic.h, docs/re/weapon-level-cap-re.md §4b-4c).
add_executable(level_cap_logic_test EXCLUDE_FROM_ALL tests/level_cap_logic_test.cpp)
target_compile_options(level_cap_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks level_cap_logic_test)
add_test(NAME level_cap_logic COMMAND level_cap_logic_test)
# The friendly squads' own goals (src/npc_goal_logic.h, docs/plans/feature-2026-12-14-npc-goal.md).
add_executable(npc_goal_logic_test EXCLUDE_FROM_ALL tests/npc_goal_logic_test.cpp)
target_include_directories(npc_goal_logic_test PRIVATE src common)
target_compile_options(npc_goal_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks npc_goal_logic_test)
add_test(NAME npc_goal_logic COMMAND npc_goal_logic_test)
# The commander mode's decisions (src/commander_logic.h, docs/plans/feature-2026-11-21-commander-mode.md).
add_executable(commander_logic_test EXCLUDE_FROM_ALL tests/commander_logic_test.cpp)
target_include_directories(commander_logic_test PRIVATE src common)
target_compile_options(commander_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks commander_logic_test)
add_test(NAME commander_logic COMMAND commander_logic_test)
add_test(NAME commander_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/commander_native_audit.py" --dll "${EDF6_NATIVE_DLL}")
set_tests_properties(commander_native PROPERTIES SKIP_RETURN_CODE 77)
# The support vehicles' and aircraft's level and damage by level (src/support_level.h, docs/plans/feature-npc-weapon-tier.md §4.1).
add_executable(support_level_test EXCLUDE_FROM_ALL tests/support_level_test.cpp)
target_include_directories(support_level_test PRIVATE src)
target_compile_options(support_level_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks support_level_test)
add_test(NAME support_level COMMAND support_level_test)
# The support firepower step itself (src/support_firepower.cpp) on a private image: marks, the level taken at the mark,
# +0x678 and every holder's +0x40 written, the table's reuse and refusal.
add_executable(support_firepower_test EXCLUDE_FROM_ALL tests/support_firepower_test.cpp)
target_include_directories(support_firepower_test PRIVATE src common)
target_link_libraries(support_firepower_test PRIVATE edf6common)
target_compile_options(support_firepower_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks support_firepower_test)
add_test(NAME support_firepower COMMAND support_firepower_test)
add_executable(npc_arms_test EXCLUDE_FROM_ALL tests/npc_arms_test.cpp)
target_include_directories(npc_arms_test PRIVATE src common)
target_link_libraries(npc_arms_test PRIVATE edf6common)
target_compile_options(npc_arms_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks npc_arms_test)
add_test(NAME npc_arms COMMAND npc_arms_test)
add_executable(support_soldier_create_native_test EXCLUDE_FROM_ALL tests/support_soldier_create_native_test.cpp)
target_include_directories(support_soldier_create_native_test PRIVATE src common)
target_link_libraries(support_soldier_create_native_test PRIVATE edf6common)
target_compile_options(support_soldier_create_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks support_soldier_create_native_test)
add_test(NAME support_soldier_create_native COMMAND support_soldier_create_native_test "${EDF6_NATIVE_DLL}")
set_tests_properties(support_soldier_create_native PROPERTIES SKIP_RETURN_CODE 77)
add_executable(create_jet_native_test EXCLUDE_FROM_ALL tests/create_jet_native_test.cpp)
target_include_directories(create_jet_native_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(create_jet_native_test PRIVATE edf6common)
target_compile_options(create_jet_native_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(create_jet_native_test PRIVATE /OPT:REF)
add_dependencies(offline_checks create_jet_native_test)
add_test(NAME create_jet_native COMMAND create_jet_native_test "${EDF6_NATIVE_DLL}")
set_tests_properties(create_jet_native PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME support_soldier_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/support_soldier_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(support_soldier_native PROPERTIES SKIP_RETURN_CODE 77)
# Reliable host-authoritative map support protocol (also compiled in production).
target_sources(EDF6VehicleCrew PRIVATE src/support_protocol.cpp src/support_net.cpp)
add_executable(support_protocol_test tests/support_protocol_test.cpp src/support_protocol.cpp)
target_compile_options(support_protocol_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME support_protocol COMMAND support_protocol_test)
add_executable(support_net_runtime_test tests/support_net_runtime_test.cpp src/support_protocol.cpp src/plugin_net.cpp)
target_include_directories(support_net_runtime_test PRIVATE src common third_party/EDFModLoader)
target_compile_options(support_net_runtime_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME support_net_runtime COMMAND support_net_runtime_test)
add_executable(real_npc_crew_test EXCLUDE_FROM_ALL tests/real_npc_crew_test.cpp $<TARGET_OBJECTS:test_ground_navigation>)
target_link_libraries(real_npc_crew_test PRIVATE edf6common user32)
target_include_directories(real_npc_crew_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_compile_options(real_npc_crew_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(real_npc_crew_test PRIVATE /OPT:REF)
add_dependencies(offline_checks real_npc_crew_test)
add_test(NAME real_npc_crew COMMAND real_npc_crew_test)

add_executable(real_driver_native_test EXCLUDE_FROM_ALL tests/real_driver_native_test.cpp)
target_link_libraries(real_driver_native_test PRIVATE edf6common)
target_include_directories(real_driver_native_test PRIVATE src common)
target_compile_options(real_driver_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks real_driver_native_test)
add_test(NAME real_driver_native_fixture COMMAND real_driver_native_test)
if(EXISTS "${EDF6_NATIVE_DLL}")
    add_test(NAME real_driver_native_dll COMMAND real_driver_native_test "${EDF6_NATIVE_DLL}")
endif()

add_test(NAME npc_board_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/npc_board_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(npc_board_native PROPERTIES SKIP_RETURN_CODE 77)

add_executable(mission_crew_test EXCLUDE_FROM_ALL tests/mission_crew_test.cpp)
target_link_libraries(mission_crew_test PRIVATE edf6common)
target_include_directories(mission_crew_test PRIVATE src common)
target_compile_options(mission_crew_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks mission_crew_test)
add_test(NAME mission_crew COMMAND mission_crew_test)
add_executable(mission_crew_support_test EXCLUDE_FROM_ALL tests/mission_crew_support_test.cpp)
target_link_libraries(mission_crew_support_test PRIVATE edf6common)
target_include_directories(mission_crew_support_test PRIVATE src common)
target_compile_options(mission_crew_support_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks mission_crew_support_test)
add_test(NAME mission_crew_support COMMAND mission_crew_support_test)
add_executable(mission_crew_radar_test EXCLUDE_FROM_ALL tests/mission_crew_radar_test.cpp)
target_link_libraries(mission_crew_radar_test PRIVATE edf6common)
target_include_directories(mission_crew_radar_test PRIVATE src common)
target_compile_options(mission_crew_radar_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks mission_crew_radar_test)
add_test(NAME mission_crew_radar COMMAND mission_crew_radar_test)
add_test(NAME mission_crew_radar_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/mission_crew_radar_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(mission_crew_radar_native PROPERTIES SKIP_RETURN_CODE 77)
# Every class in every seat (src/allclass.cpp, ini AllClassesRide; docs/re/all-classes-ride-re.md): the real hooks on a
# private image, the source guard, the native facts on EDF.dll and the Root.cpk census behind them.
add_executable(allclass_test EXCLUDE_FROM_ALL tests/allclass_test.cpp)
target_link_libraries(allclass_test PRIVATE edf6common)
target_include_directories(allclass_test PRIVATE src common)
target_compile_options(allclass_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks allclass_test)
add_test(NAME allclass COMMAND allclass_test)
add_test(NAME allclass_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" allclass_guard)
add_test(NAME bullet_step_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" bullet_step_guard)
add_test(NAME allclass_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/allclass_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(allclass_native PROPERTIES SKIP_RETURN_CODE 77)
# CRI File System's loader pool (src/fsbudget.cpp; docs/re/cri-fs-loaders-re.md): the init sites, the config field and the
# crash a run-out pool led to, on a real EDF.dll.
add_test(NAME fsbudget_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/fsbudget_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(fsbudget_native PROPERTIES SKIP_RETURN_CODE 77)
# The battle record's rows and the counter store (src/killcount_logic.h; docs/re/kill-counter-re.md): the row fill's
# decoding and the tree lookup on made-up bytes, then every site src/killcount.cpp patches on a real EDF.dll.
add_executable(killcount_test EXCLUDE_FROM_ALL tests/killcount_test.cpp)
target_include_directories(killcount_test PRIVATE src)
target_compile_options(killcount_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks killcount_test)
add_test(NAME killcount COMMAND killcount_test)
add_test(NAME killcount_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/killcount_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(killcount_native PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME allclass_census COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/allclass_census_check.py" "${EDF6_GAME_DIR}")
set_tests_properties(allclass_census PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)
add_test(NAME allclass_bench_lift COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/allclass_bench_lift_audit.py" "${EDF6_GAME_DIR}")
set_tests_properties(allclass_bench_lift PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)

add_test(NAME mission_crew_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/mission_crew_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(mission_crew_native PROPERTIES SKIP_RETURN_CODE 77)
add_executable(mission_crew_team_test EXCLUDE_FROM_ALL tests/mission_crew_team_test.cpp)
target_link_libraries(mission_crew_team_test PRIVATE edf6common)
target_include_directories(mission_crew_team_test PRIVATE src common)
target_compile_options(mission_crew_team_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks mission_crew_team_test)
add_test(NAME mission_crew_team_fixture COMMAND mission_crew_team_test)
if(EXISTS "${EDF6_NATIVE_DLL}")
    add_test(NAME mission_crew_team_dll COMMAND mission_crew_team_test "${EDF6_NATIVE_DLL}")
endif()

add_test(NAME npc_reseat_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/npc_reseat_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(npc_reseat_native PROPERTIES SKIP_RETURN_CODE 77)

# Integration checks for observed native crashes, real assets and mission participation.
target_sources(EDF6VehicleCrew PRIVATE src/mission_participants.cpp src/mission_participant_gate.cpp)
add_test(NAME stock_store_recoil COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_stock_store_recoil.py")
add_test(NAME stock_store_loadouts COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_stock_store_loadouts.py")
add_test(NAME stock_store_recoil_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/stock_store_recoil_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(stock_store_recoil_native PROPERTIES SKIP_RETURN_CODE 77)
# The coax's shot no longer runs the main gun's firing motion (src/payload.cpp InstallCoaxMotion): the native facts it
# relies on, on the real EDF.dll (docs/feedback/feedback-2026-10-12-coax-recoil.md).
add_test(NAME coax_fire_motion_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/coax_fire_motion_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(coax_fire_motion_native PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME katyusha_mount COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/katyusha_mount_check.py" "${EDF6_GAME_DIR}")
set_tests_properties(katyusha_mount PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME katyusha_cab COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/katyusha_cab_check.py" "${EDF6_GAME_DIR}")
set_tests_properties(katyusha_cab PROPERTIES SKIP_RETURN_CODE 77)
foreach(check IN ITEMS mission_participants_test mission_participant_gate_test)
    add_executable(${check} EXCLUDE_FROM_ALL tests/${check}.cpp)
    target_include_directories(${check} PRIVATE src common)
    target_link_libraries(${check} PRIVATE edf6common)
    target_compile_options(${check} PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
    target_link_options(${check} PRIVATE /OPT:REF)
    add_dependencies(offline_checks ${check})
    add_test(NAME ${check} COMMAND ${check})
endforeach()
add_test(NAME mission_participants_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/mission_participants_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(mission_participants_native PROPERTIES SKIP_RETURN_CODE 77)

add_executable(npc_driver_payload_test EXCLUDE_FROM_ALL tests/npc_driver_payload_test.cpp $<TARGET_OBJECTS:test_ground_navigation>)
target_include_directories(npc_driver_payload_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(npc_driver_payload_test PRIVATE edf6common user32)
target_compile_options(npc_driver_payload_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(npc_driver_payload_test PRIVATE /OPT:REF)
add_dependencies(offline_checks npc_driver_payload_test)
add_test(NAME npc_driver_payload COMMAND npc_driver_payload_test)
add_test(NAME npc_driver_payload_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/npc_driver_payload_native.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(npc_driver_payload_native PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME npc_vehicle_ai_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/npc_vehicle_ai_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(npc_vehicle_ai_native_audit PROPERTIES SKIP_RETURN_CODE 77)
add_executable(ground_navigation_runtime_test tests/ground_navigation_runtime_test.cpp $<TARGET_OBJECTS:test_ground_navigation>)
target_include_directories(ground_navigation_runtime_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_compile_options(ground_navigation_runtime_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME ground_navigation_runtime COMMAND ground_navigation_runtime_test)

add_executable(payload_click_test EXCLUDE_FROM_ALL tests/payload_click_test.cpp)
target_include_directories(payload_click_test PRIVATE src common)
target_link_libraries(payload_click_test PRIVATE edf6common user32)
target_compile_options(payload_click_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(payload_click_test PRIVATE /OPT:REF)
add_dependencies(offline_checks payload_click_test)
add_test(NAME payload_click COMMAND payload_click_test)

add_executable(aircraft_payload_click_test EXCLUDE_FROM_ALL tests/aircraft_payload_click_test.cpp)
target_include_directories(aircraft_payload_click_test PRIVATE src common)
target_link_libraries(aircraft_payload_click_test PRIVATE edf6common user32)
target_compile_options(aircraft_payload_click_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(aircraft_payload_click_test PRIVATE /OPT:REF)
add_dependencies(offline_checks aircraft_payload_click_test)
add_test(NAME aircraft_payload_click COMMAND aircraft_payload_click_test)

add_executable(playerjet_payload_click_test EXCLUDE_FROM_ALL tests/playerjet_payload_click_test.cpp)
target_include_directories(playerjet_payload_click_test PRIVATE src common)
target_link_libraries(playerjet_payload_click_test PRIVATE edf6common user32)
target_compile_options(playerjet_payload_click_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(playerjet_payload_click_test PRIVATE /OPT:REF)
add_dependencies(offline_checks playerjet_payload_click_test)
add_test(NAME playerjet_payload_click COMMAND playerjet_payload_click_test)
add_executable(fixed_weapon_sight_test EXCLUDE_FROM_ALL tests/fixed_weapon_sight_test.cpp src/rounds.cpp)
target_include_directories(fixed_weapon_sight_test PRIVATE src common)
target_link_libraries(fixed_weapon_sight_test PRIVATE edf6common user32)
target_compile_options(fixed_weapon_sight_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(fixed_weapon_sight_test PRIVATE /OPT:REF)
add_dependencies(offline_checks fixed_weapon_sight_test)
add_test(NAME fixed_weapon_sight COMMAND fixed_weapon_sight_test)

add_executable(heli_physical_sight_test EXCLUDE_FROM_ALL tests/heli_physical_sight_test.cpp src/launcher.cpp src/rounds.cpp)
target_include_directories(heli_physical_sight_test PRIVATE src common)
target_link_libraries(heli_physical_sight_test PRIVATE edf6common user32)
target_compile_options(heli_physical_sight_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(heli_physical_sight_test PRIVATE /OPT:REF)
add_dependencies(offline_checks heli_physical_sight_test)
add_test(NAME heli_physical_sight COMMAND heli_physical_sight_test)
add_test(NAME weapon_mount_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/weapon_mount_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(weapon_mount_native PROPERTIES SKIP_RETURN_CODE 77)
# Authenticated map command RPC shares the support extension consumer.
target_sources(EDF6VehicleCrew PRIVATE src/command_net.cpp src/command_protocol.cpp src/command_identity.cpp src/net_object_resolve.cpp)
# A soldier of any player class, All Forces' 4 / 5 (AssultSoldier clones) by their RTTI pointer (src/soldier_identity_logic.h).
target_sources(EDF6VehicleCrew PRIVATE src/soldier_identity.cpp)
add_executable(soldier_identity_test tests/soldier_identity_test.cpp)
target_include_directories(soldier_identity_test PRIVATE src)
target_compile_options(soldier_identity_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME soldier_identity COMMAND soldier_identity_test)
add_test(NAME soldier_identity_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/soldier_identity_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(soldier_identity_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)
add_executable(command_protocol_test tests/command_protocol_test.cpp src/command_protocol.cpp)
target_compile_options(command_protocol_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME command_protocol COMMAND command_protocol_test)
add_executable(command_identity_test tests/command_identity_test.cpp src/support_soldier.cpp)
target_link_libraries(command_identity_test PRIVATE edf6common)
target_include_directories(command_identity_test PRIVATE src common third_party/EDFModLoader)
target_compile_options(command_identity_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME command_identity COMMAND command_identity_test "${EDF6_NATIVE_DLL}")
# This machine's player soldiers by what they are (soldier_identity.h LocalPlayerSoldier), split screen's second too.
add_executable(local_player_soldier_test EXCLUDE_FROM_ALL tests/local_player_soldier_test.cpp)
target_link_libraries(local_player_soldier_test PRIVATE edf6common)
target_include_directories(local_player_soldier_test PRIVATE src common third_party/EDFModLoader)
target_compile_options(local_player_soldier_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks local_player_soldier_test)
add_test(NAME local_player_soldier COMMAND local_player_soldier_test)
# Object references on the wire (net_object_ref.h): a player by its slot, anything else by its NetId.
add_executable(net_object_ref_test EXCLUDE_FROM_ALL tests/net_object_ref_test.cpp)
target_include_directories(net_object_ref_test PRIVATE src)
target_compile_options(net_object_ref_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks net_object_ref_test)
add_test(NAME net_object_ref COMMAND net_object_ref_test)

add_executable(payload_snapshot_test EXCLUDE_FROM_ALL tests/payload_snapshot_test.cpp)
target_include_directories(payload_snapshot_test PRIVATE src common)
target_link_libraries(payload_snapshot_test PRIVATE edf6common user32)
target_compile_options(payload_snapshot_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(payload_snapshot_test PRIVATE /OPT:REF)
add_dependencies(offline_checks payload_snapshot_test)
add_test(NAME payload_snapshot COMMAND payload_snapshot_test)
add_executable(command_native_dispatch_test tests/command_native_dispatch_test.cpp tests/command_native_id_reader.cpp
    src/command_net.cpp src/command_identity.cpp src/net_object_resolve.cpp src/command_protocol.cpp $<TARGET_OBJECTS:test_ground_navigation>
    src/map_signal.cpp)
target_link_libraries(command_native_dispatch_test PRIVATE edf6common user32)
target_include_directories(command_native_dispatch_test PRIVATE src common third_party/EDFModLoader)
target_compile_options(command_native_dispatch_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(command_native_dispatch_test PRIVATE /OPT:REF)
add_test(NAME command_native_dispatch COMMAND command_native_dispatch_test)

add_test(NAME weapon_style_data COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/weapon_style_data_check.py")
set_tests_properties(weapon_style_data PROPERTIES SKIP_RETURN_CODE 77)
add_executable(launcher_owner_test EXCLUDE_FROM_ALL tests/launcher_owner_test.cpp)
target_include_directories(launcher_owner_test PRIVATE src common)
target_link_libraries(launcher_owner_test PRIVATE edf6common)
target_compile_options(launcher_owner_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks launcher_owner_test)
add_test(NAME launcher_owner COMMAND launcher_owner_test)

# The soldiers' collision mass with their weapons in it, installed over a stand-in game (src/soldier_mass.cpp).
add_executable(soldier_mass_test EXCLUDE_FROM_ALL tests/soldier_mass_test.cpp)
target_include_directories(soldier_mass_test PRIVATE src common)
target_link_libraries(soldier_mass_test PRIVATE edf6common)
target_compile_options(soldier_mass_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks soldier_mass_test)
add_test(NAME soldier_mass COMMAND soldier_mass_test)
# The code it patches and calls, in the real EDF.dll.
add_test(NAME soldier_mass_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/soldier_mass_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(soldier_mass_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)

add_executable(camera_payload_lifecycle_test EXCLUDE_FROM_ALL tests/camera_payload_lifecycle_test.cpp src/payload.cpp src/stores.cpp src/soldier_mass.cpp src/rounds.cpp src/launcher.cpp)
target_include_directories(camera_payload_lifecycle_test PRIVATE src common)
target_link_libraries(camera_payload_lifecycle_test PRIVATE edf6common user32)
target_compile_options(camera_payload_lifecycle_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(camera_payload_lifecycle_test PRIVATE /OPT:REF)
add_dependencies(offline_checks camera_payload_lifecycle_test)
add_test(NAME camera_payload_lifecycle COMMAND camera_payload_lifecycle_test)
# The Proteus's borrowed stock weapon mounts and native shield barrier; native mode maps EDF.dll without DllMain.
add_executable(proteus_weapon_test EXCLUDE_FROM_ALL tests/proteus_weapon_test.cpp)
target_include_directories(proteus_weapon_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(proteus_weapon_test PRIVATE edf6common user32)
target_compile_options(proteus_weapon_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(proteus_weapon_test PRIVATE /OPT:REF)
add_dependencies(offline_checks proteus_weapon_test)
add_test(NAME proteus_weapon COMMAND proteus_weapon_test)
add_test(NAME proteus_weapon_native COMMAND proteus_weapon_test "${EDF6_NATIVE_DLL}")
set_tests_properties(proteus_weapon_native PROPERTIES SKIP_RETURN_CODE 77)

add_test(NAME vehicle_optics_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/vehicle_optics_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(vehicle_optics_native PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME sight_data_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/sight_data_audit.py" --game "${EDF6_GAME_DIR}")
set_tests_properties(sight_data_audit PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME optic_install_integration COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/optic_install_integration_test.py")

add_test(NAME highcam_collision_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/highcam_collision_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(highcam_collision_native PROPERTIES SKIP_RETURN_CODE 77)

add_executable(autoturret_binding_test EXCLUDE_FROM_ALL tests/autoturret_binding_test.cpp src/turretaim.cpp)
target_include_directories(autoturret_binding_test PRIVATE src common)
target_link_libraries(autoturret_binding_test PRIVATE edf6common user32)
target_compile_options(autoturret_binding_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(autoturret_binding_test PRIVATE /OPT:REF)
add_dependencies(offline_checks autoturret_binding_test)
add_test(NAME autoturret_binding COMMAND autoturret_binding_test)
# The one player turret aim (aimlink.h V4) on production designate.cpp: keys, lock rule, lead, flak and tank alike.
add_executable(player_aim_test EXCLUDE_FROM_ALL tests/player_aim_test.cpp)
target_include_directories(player_aim_test PRIVATE common)
target_link_libraries(player_aim_test PRIVATE edf6common user32)
target_compile_options(player_aim_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(player_aim_test PRIVATE /OPT:REF)
add_dependencies(offline_checks player_aim_test)
add_test(NAME player_aim COMMAND player_aim_test)
# The stock spot (Q) from a vehicle along the drawn camera (src/spot_ray.h): production hook, pure math, native contract.
add_executable(spot_ray_test EXCLUDE_FROM_ALL tests/spot_ray_test.cpp)
target_include_directories(spot_ray_test PRIVATE src common)
target_link_libraries(spot_ray_test PRIVATE edf6common user32)
target_compile_options(spot_ray_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(spot_ray_test PRIVATE /OPT:REF)
add_dependencies(offline_checks spot_ray_test)
add_test(NAME spot_ray COMMAND spot_ray_test)
add_test(NAME spot_ray_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/spot_ray_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(spot_ray_native PROPERTIES SKIP_RETURN_CODE 77)
# The custom Q mark that replaces the stock spot (src/qmark.cpp, its wire src/qmark_protocol.cpp, its ray src/qmark_ray.h):
# production qmark.cpp on stand-ins (marks shared and shown, the cues asked for), the protocol, the aim's ray.
target_sources(EDF6VehicleCrew PRIVATE src/qmark.cpp src/qmark_protocol.cpp src/player_name.cpp)
add_executable(qmark_test EXCLUDE_FROM_ALL tests/qmark_test.cpp src/qmark_protocol.cpp)
target_include_directories(qmark_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(qmark_test PRIVATE edf6common user32)
target_compile_options(qmark_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(qmark_test PRIVATE /OPT:REF)
add_dependencies(offline_checks qmark_test)
add_test(NAME qmark COMMAND qmark_test)
# The gravity operations' and the float guns' wire (src/gravity_net_protocol.cpp): round trips, refusals, the grab inbox.
add_executable(gravity_net_test EXCLUDE_FROM_ALL tests/gravity_net_test.cpp src/gravity_net_protocol.cpp)
target_compile_options(gravity_net_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks gravity_net_test)
add_test(NAME gravity_net COMMAND gravity_net_test)
# A vehicle moved whole (src/gravity.cpp ShiftVehicle, VehicleBox) by the real EDF.dll's body functions with ObjectUpdateMT's gates in.
add_executable(gravity_vehicle_native_test EXCLUDE_FROM_ALL tests/gravity_vehicle_native_test.cpp)
target_link_libraries(gravity_vehicle_native_test PRIVATE edf6common user32)
target_include_directories(gravity_vehicle_native_test PRIVATE src common)
target_compile_options(gravity_vehicle_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks gravity_vehicle_native_test)
add_test(NAME gravity_vehicle_native COMMAND gravity_vehicle_native_test "${EDF6_NATIVE_DLL}")
set_tests_properties(gravity_vehicle_native PROPERTIES SKIP_RETURN_CODE 77)
# The plugin's online channels (src/plugin_net_logic.h, src/wire.h): registration, routing by magic, the version and size
# drops, the feature bits (an older peer left out), the joins, the roster's wire.
add_executable(plugin_net_test EXCLUDE_FROM_ALL tests/plugin_net_test.cpp)
target_compile_options(plugin_net_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks plugin_net_test)
add_test(NAME plugin_net COMMAND plugin_net_test)
# The ultimate strike online and its shows (src/ultimate_net_protocol.h's wire, src/ultimate_show.h's slots, dark sky
# holders and seeks; tests/ultimate_net_test.cpp).
add_executable(ultimate_net_test EXCLUDE_FROM_ALL tests/ultimate_net_test.cpp)
target_compile_options(ultimate_net_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks ultimate_net_test)
add_test(NAME ultimate_net COMMAND ultimate_net_test)
# The black hole call's timeline, seeded parts, wire and show slots (src/blackhole_plan.h, src/blackhole_net_protocol.h).
add_executable(blackhole_plan_test EXCLUDE_FROM_ALL tests/blackhole_plan_test.cpp)
target_compile_options(blackhole_plan_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks blackhole_plan_test)
add_test(NAME blackhole_plan COMMAND blackhole_plan_test)
# The map's support pt (src/support_points_logic.h), the supports' warnings (src/support_warning_logic.h) and the
# barrages' online message (src/barrage_net_protocol.h), offline.
add_executable(support_points_test EXCLUDE_FROM_ALL tests/support_points_test.cpp)
target_compile_options(support_points_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks support_points_test)
add_test(NAME support_points COMMAND support_points_test)
add_executable(support_warning_test EXCLUDE_FROM_ALL tests/support_warning_test.cpp)
target_compile_options(support_warning_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks support_warning_test)
add_test(NAME support_warning COMMAND support_warning_test)
add_executable(barrage_net_test EXCLUDE_FROM_ALL tests/barrage_net_test.cpp)
target_compile_options(barrage_net_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks barrage_net_test)
add_test(NAME barrage_net COMMAND barrage_net_test)
# A registered jet's engine lever online (src/jet_lever_protocol.h): its byte, pacing and message, offline.
add_executable(jet_lever_net_test EXCLUDE_FROM_ALL tests/jet_lever_net_test.cpp)
target_compile_options(jet_lever_net_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks jet_lever_net_test)
add_test(NAME jet_lever_net COMMAND jet_lever_net_test)
# The container airdrop online (src/airdrop_protocol.h: the host's release, AFAD) and an offline request's deadline
# (src/support_offline_logic.h), offline.
add_executable(airdrop_net_test EXCLUDE_FROM_ALL tests/airdrop_net_test.cpp)
target_compile_options(airdrop_net_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks airdrop_net_test)
add_test(NAME airdrop_net COMMAND airdrop_net_test)
# The marker's name from the game's own name tag source (src/player_name.cpp), read from EDF.dll without running it.
add_test(NAME player_name_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/player_name_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(player_name_native PROPERTIES SKIP_RETURN_CODE 77)
# The mission start's phase watchdog (src/mission_watch.cpp): phases logged, a stuck one reported with a dump.
add_executable(mission_watch_test tests/mission_watch_test.cpp src/crash_dump.cpp)
target_include_directories(mission_watch_test PRIVATE common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_compile_options(mission_watch_test PRIVATE /W4 /WX /utf-8 /permissive-)
target_link_libraries(mission_watch_test PRIVATE edf6common)   # crash_dump.cpp's redirect: edf::PatchCode
add_test(NAME mission_watch COMMAND mission_watch_test)
# The plugin's crash dump (src/crash_dump.cpp): a child process per crash kind (access violation, C++ throw, stack
# overflow, abort / terminate in ucrtbase and in the static CRT, an invalid CRT parameter, a filter set later, two
# threads at once), each dump's exception stream checked; handled exceptions write none.
# The peer cases: a stand-in EDF6AutoTurret.dll whose buffered lines the crash path must flush (common/log.h).
add_library(crash_flush_peer MODULE tests/crash_flush_peer.cpp)   # MODULE: SHARED is a shipped plugin (selftest _cmake_plugins)
target_compile_options(crash_flush_peer PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(crash_flush_peer PROPERTIES OUTPUT_NAME EDF6AutoTurret
                      LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/crash_flush_peer"
                      ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/crash_flush_peer")
add_executable(crash_dump_test tests/crash_dump_test.cpp)
target_include_directories(crash_dump_test PRIVATE common)
add_dependencies(crash_dump_test crash_flush_peer)
target_compile_options(crash_dump_test PRIVATE /W4 /WX /utf-8 /permissive-)
target_link_libraries(crash_dump_test PRIVATE dbghelp edf6common)   # crash_dump.cpp's redirect: edf::PatchCode
add_test(NAME crash_dump COMMAND crash_dump_test)
set_tests_properties(crash_dump game_lease PROPERTIES TIMEOUT 1500)
# The peer's path comes in at run time, not as a define: sccache hashes paths under the worktree relative to it
# (tools/cc_launcher.py), so a define holding this worktree's absolute path would replay another worktree's object.
# The child has a real-time deadline to notify its unhandled-exception filter.
# Keep kernel dump I/O separate from the large parallel map conversions.
set_tests_properties(crash_dump PROPERTIES RUN_SERIAL TRUE ENVIRONMENT "EDF6_CRASH_PEER_DLL=$<TARGET_FILE:crash_flush_peer>")
# It crashes in the exe's own CRT too: the static one, the plugins' (cmake/toolcrt.cmake).
set_target_properties(crash_dump_test PROPERTIES EDF6_STATIC_CRT ON)
add_dependencies(offline_checks crash_dump_test)
# The crash's log flush (common/log.h CrashFlush): only the open handle and preformatted bytes, with CreateFileW,
# MoveFileExW and _snprintf_s counted (log.cpp compiled into the test, no edf6common).
add_executable(log_crash_test tests/log_crash_test.cpp)
target_include_directories(log_crash_test PRIVATE common)
target_compile_options(log_crash_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME log_crash COMMAND log_crash_test)
add_dependencies(offline_checks log_crash_test)
# The Mods listing ModFileIn answers from (src/mod_file.h), on a made-up game directory under %TEMP%.
add_executable(mod_file_test tests/mod_file_test.cpp)
target_compile_options(mod_file_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME mod_file COMMAND mod_file_test)
add_dependencies(offline_checks mod_file_test)
# More than four in an EDF5 / EDF4.1 script mission online: EDF6Coop's version and hook shape, the room word, and the
# spawn layout both plugins share to the bit (src/edf5online_room.h, src/spawn_layout.h). No game.
add_executable(edf5_online_room_test EXCLUDE_FROM_ALL tests/edf5_online_room_test.cpp)
target_compile_options(edf5_online_room_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks edf5_online_room_test)
add_test(NAME edf5_online_room COMMAND edf5_online_room_test)
# The room code / steam://joinlobby link / +connect_lobby reading of one-key room sharing (src/room_share_logic.h). No game.
add_executable(room_share_test EXCLUDE_FROM_ALL tests/room_share_test.cpp)
target_compile_options(room_share_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks room_share_test)
add_test(NAME room_share COMMAND room_share_test)
add_executable(room_share_runtime_test EXCLUDE_FROM_ALL tests/room_share_runtime_test.cpp)
target_include_directories(room_share_runtime_test PRIVATE src common third_party/EDFModLoader)
target_link_libraries(room_share_runtime_test PRIVATE edf6common user32)
target_compile_options(room_share_runtime_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(room_share_runtime_test PRIVATE /OPT:REF)
add_dependencies(offline_checks room_share_runtime_test)
add_test(NAME room_share_runtime COMMAND room_share_runtime_test)
# The EDF5 scripts' player natives online (src/edf5online.cpp) on a private EDF.dll mapping.
add_executable(edf5_online_native_test EXCLUDE_FROM_ALL tests/edf5_online_native_test.cpp)
target_include_directories(edf5_online_native_test PRIVATE src common)
target_link_libraries(edf5_online_native_test PRIVATE edf6common)
target_compile_options(edf5_online_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks edf5_online_native_test)
add_test(NAME edf5_online_native COMMAND edf5_online_native_test "${EDF6_NATIVE_DLL}")
add_test(NAME edf5_online_foreign_build COMMAND edf5_online_native_test "${EDF6_NATIVE_DLL}" foreign)
add_test(NAME edf5_online_rollback COMMAND edf5_online_native_test "${EDF6_NATIVE_DLL}" rollback)
set_tests_properties(edf5_online_native edf5_online_foreign_build edf5_online_rollback PROPERTIES SKIP_RETURN_CODE 77)
add_executable(edf5_online_netid_test EXCLUDE_FROM_ALL tests/edf5_online_netid_test.cpp)
target_include_directories(edf5_online_netid_test PRIVATE src common)
target_link_libraries(edf5_online_netid_test PRIVATE edf6common)
target_compile_options(edf5_online_netid_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks edf5_online_netid_test)
add_test(NAME edf5_online_netid COMMAND edf5_online_netid_test "${EDF6_NATIVE_DLL}")
set_tests_properties(edf5_online_netid PROPERTIES SKIP_RETURN_CODE 77)
add_executable(fp_ride_lifecycle_test EXCLUDE_FROM_ALL tests/fp_ride_lifecycle_test.cpp)
target_sources(fp_ride_lifecycle_test PRIVATE src/fp_skin_gpu.cpp common/weapon.cpp)
target_include_directories(fp_ride_lifecycle_test PRIVATE src common)
target_link_libraries(fp_ride_lifecycle_test PRIVATE user32)
target_compile_options(fp_ride_lifecycle_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(fp_ride_lifecycle_test PRIVATE /OPT:REF)
add_dependencies(offline_checks fp_ride_lifecycle_test)
add_test(NAME fp_ride_lifecycle COMMAND fp_ride_lifecycle_test)
# The frame rate view's camera / root interpolation state machine (src/frame_rate_view.cpp) on heap fixtures.
add_executable(frame_rate_view_test EXCLUDE_FROM_ALL tests/frame_rate_view_test.cpp)
target_include_directories(frame_rate_view_test PRIVATE src common)
target_link_libraries(frame_rate_view_test PRIVATE edf6common)
target_compile_options(frame_rate_view_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks frame_rate_view_test)
add_test(NAME frame_rate_view COMMAND frame_rate_view_test)
# Interpolation only changes the private camera bound to a recording window.
add_executable(picture_camera_test EXCLUDE_FROM_ALL tests/picture_camera_test.cpp)
target_include_directories(picture_camera_test PRIVATE src common)
target_compile_options(picture_camera_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks picture_camera_test)
add_test(NAME picture_camera COMMAND picture_camera_test)
add_executable(picture_camera_window_test EXCLUDE_FROM_ALL tests/picture_camera_window_test.cpp src/snapshot.cpp)
target_include_directories(picture_camera_window_test PRIVATE src common)
target_compile_options(picture_camera_window_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks picture_camera_window_test)
add_test(NAME picture_camera_window COMMAND picture_camera_window_test)
# The render recording's single owner (src/render_record.cpp): 0x1198FA4 redirected once, the frame rate's and the first
# person's turns in order, each alone.
add_executable(render_record_test EXCLUDE_FROM_ALL tests/render_record_test.cpp)
target_include_directories(render_record_test PRIVATE src common)
target_compile_options(render_record_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks render_record_test)
add_test(NAME render_record COMMAND render_record_test)

# The walks' prefetch hints, merged runs and marked points change no answer (common/edf/walk_trail.h, merge_runs.h, npc_grid.h).
add_executable(walk_order_test EXCLUDE_FROM_ALL tests/walk_order_test.cpp)
target_include_directories(walk_order_test PRIVATE common)
target_compile_options(walk_order_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks walk_order_test)
add_test(NAME walk_order COMMAND walk_order_test)
add_executable(native_bone_update_test EXCLUDE_FROM_ALL tests/native_bone_update_test.cpp src/native_bone_update_avx.cpp)
target_include_directories(native_bone_update_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(native_bone_update_test PRIVATE edf6common)
target_compile_options(native_bone_update_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks native_bone_update_test)
add_test(NAME native_bone_update COMMAND native_bone_update_test "${EDF6_NATIVE_DLL}")
set_tests_properties(native_bone_update PROPERTIES SKIP_RETURN_CODE 77)
add_executable(native_body_math_test EXCLUDE_FROM_ALL tests/native_body_math_test.cpp)
target_include_directories(native_body_math_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(native_body_math_test PRIVATE edf6common)
target_compile_options(native_body_math_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks native_body_math_test)
add_test(NAME native_body_math COMMAND native_body_math_test "${EDF6_NATIVE_DLL}")
set_tests_properties(native_body_math PROPERTIES SKIP_RETURN_CODE 77)
# Exercise the real projectile dispatcher on a private mapping with an empty test broadphase.
add_executable(streamworld_shift_exposure_test EXCLUDE_FROM_ALL tests/streamworld_shift_exposure_test.cpp)
target_include_directories(streamworld_shift_exposure_test PRIVATE src common)
target_link_libraries(streamworld_shift_exposure_test PRIVATE edf6common)
target_compile_options(streamworld_shift_exposure_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks streamworld_shift_exposure_test)
add_test(NAME streamworld_shift_exposure COMMAND streamworld_shift_exposure_test "${EDF6_NATIVE_DLL}")
set_tests_properties(streamworld_shift_exposure PROPERTIES SKIP_RETURN_CODE 77)
add_executable(sim_lod_runtime_test EXCLUDE_FROM_ALL tests/sim_lod_runtime_test.cpp)
target_include_directories(sim_lod_runtime_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(sim_lod_runtime_test PRIVATE edf6common)
target_compile_options(sim_lod_runtime_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks sim_lod_runtime_test)
add_test(NAME sim_lod_runtime COMMAND sim_lod_runtime_test "${EDF6_NATIVE_DLL}")
set_tests_properties(sim_lod_runtime PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 170)

add_executable(target_grid_test EXCLUDE_FROM_ALL tests/target_grid_test.cpp)
target_include_directories(target_grid_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(target_grid_test PRIVATE edf6common)
target_compile_options(target_grid_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks target_grid_test)
add_test(NAME target_grid COMMAND target_grid_test "${EDF6_NATIVE_DLL}")
set_tests_properties(target_grid PROPERTIES SKIP_RETURN_CODE 77)
add_executable(bullet_step_test EXCLUDE_FROM_ALL tests/bullet_step_test.cpp)
target_include_directories(bullet_step_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(bullet_step_test PRIVATE edf6common)
target_compile_options(bullet_step_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks bullet_step_test unit_step_test unit_stats_test seat_pick_test wheel_probe_test)
add_dependencies(offline_checks perf_bodies_test perf_wake_test)
add_dependencies(offline_checks bullet_blocks_test)
add_test(NAME bullet_step COMMAND bullet_step_test "${EDF6_NATIVE_DLL}")
set_tests_properties(bullet_step PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 170)
add_executable(bullet_step_install_test EXCLUDE_FROM_ALL tests/bullet_step_install_test.cpp
    src/bullet_expand_cull.cpp src/bullet_expand_cull_avx.cpp)
target_include_directories(bullet_step_install_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(bullet_step_install_test PRIVATE edf6common)
target_compile_options(bullet_step_install_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks bullet_step_install_test)
add_test(NAME bullet_step_install COMMAND bullet_step_install_test "${EDF6_NATIVE_DLL}")
set_tests_properties(bullet_step_install PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 170)
add_executable(lock_walk_test EXCLUDE_FROM_ALL tests/lock_walk_test.cpp src/lock_walk.cpp)
target_include_directories(lock_walk_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(lock_walk_test PRIVATE edf6common)
target_compile_options(lock_walk_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks lock_walk_test)
add_test(NAME lock_walk_test COMMAND lock_walk_test "${EDF6_NATIVE_DLL}")
set_tests_properties(lock_walk_test PROPERTIES SKIP_RETURN_CODE 77)

add_executable(team_wake_test EXCLUDE_FROM_ALL tests/team_wake_test.cpp src/target_grid.cpp)
target_include_directories(team_wake_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(team_wake_test PRIVATE edf6common)
target_compile_options(team_wake_test PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
add_dependencies(team_wake_test edf6coop_neighbour)
add_dependencies(offline_checks team_wake_test)
add_test(NAME team_wake COMMAND team_wake_test "${EDF6_NATIVE_DLL}" "$<TARGET_FILE:edf6coop_neighbour>")
set_tests_properties(team_wake PROPERTIES SKIP_RETURN_CODE 77)
add_executable(bullet_expand_cull_test EXCLUDE_FROM_ALL tests/bullet_expand_cull_test.cpp src/bullet_expand_cull_avx.cpp)
target_include_directories(bullet_expand_cull_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(bullet_expand_cull_test PRIVATE edf6common)
target_compile_options(bullet_expand_cull_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks bullet_expand_cull_test)
add_test(NAME bullet_expand_cull COMMAND bullet_expand_cull_test "${EDF6_NATIVE_DLL}")
set_tests_properties(bullet_expand_cull PROPERTIES SKIP_RETURN_CODE 77)
add_executable(streamworld_island_load_test EXCLUDE_FROM_ALL tests/streamworld_island_load_test.cpp src/bullet_expand_cull_avx.cpp)
target_include_directories(streamworld_island_load_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(streamworld_island_load_test PRIVATE edf6common)
target_compile_options(streamworld_island_load_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks streamworld_island_load_test)
foreach(mode IN ITEMS normal observe dispatch)
    add_test(NAME streamworld_island_load_${mode} COMMAND streamworld_island_load_test "${EDF6_NATIVE_DLL}" "${mode}")
    set_tests_properties(streamworld_island_load_${mode} PROPERTIES SKIP_RETURN_CODE 77)
endforeach()
# A build worker's culling registrations against the game's own writers, run and clear (src/cull_queue.cpp) in a private EDF.dll mapping.
add_executable(cull_queue_test EXCLUDE_FROM_ALL tests/cull_queue_test.cpp)
target_include_directories(cull_queue_test PRIVATE src common)
target_link_libraries(cull_queue_test PRIVATE edf6common)
target_compile_options(cull_queue_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks cull_queue_test)
add_test(NAME cull_queue COMMAND cull_queue_test "${EDF6_NATIVE_DLL}")
set_tests_properties(cull_queue PROPERTIES SKIP_RETURN_CODE 77)
# Where the mission starts its player, found by the game's own lookup (src/mission_point.h) in a private EDF.dll mapping.
add_executable(mission_point_test EXCLUDE_FROM_ALL tests/mission_point_test.cpp)
target_include_directories(mission_point_test PRIVATE src common)
target_compile_options(mission_point_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks mission_point_test)
add_test(NAME mission_point COMMAND mission_point_test "${EDF6_NATIVE_DLL}")
set_tests_properties(mission_point PROPERTIES SKIP_RETURN_CODE 77)
add_executable(particle_throttle_test EXCLUDE_FROM_ALL tests/particle_throttle_test.cpp)
target_include_directories(particle_throttle_test PRIVATE src)
target_compile_options(particle_throttle_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks particle_throttle_test)
add_test(NAME particle_throttle COMMAND particle_throttle_test)
# Private picture recordings and the input layout of the supported native build.
foreach(component IN ITEMS picture_effects picture_weather)
    add_executable(${component}_test EXCLUDE_FROM_ALL tests/${component}_test.cpp)
    target_include_directories(${component}_test PRIVATE src common)
    target_compile_options(${component}_test PRIVATE /W4 /WX /utf-8 /permissive-)
    add_dependencies(offline_checks ${component}_test)
    add_test(NAME ${component} COMMAND ${component}_test)
endforeach()
add_test(NAME picture_effects_sigs COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/picture_effects_sig_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(picture_effects_sigs PROPERTIES SKIP_RETURN_CODE 77)
add_executable(picture_effects_window_test EXCLUDE_FROM_ALL tests/picture_effects_window_test.cpp)
target_include_directories(picture_effects_window_test PRIVATE src common)
target_compile_options(picture_effects_window_test PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
add_dependencies(offline_checks picture_effects_window_test)
add_test(NAME picture_effects_window COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/picture_effects_sig_audit.py"
    "${EDF6_NATIVE_DLL}" "$<TARGET_FILE:picture_effects_window_test>")
set_tests_properties(picture_effects_window PROPERTIES SKIP_RETURN_CODE 77)
add_executable(scene_pool_test EXCLUDE_FROM_ALL tests/scene_pool_test.cpp)
target_include_directories(scene_pool_test PRIVATE src)
target_compile_options(scene_pool_test PRIVATE /W4 /WX /utf-8 /permissive-)
target_link_libraries(scene_pool_test PRIVATE Synchronization)
add_dependencies(offline_checks scene_pool_test)
add_test(NAME scene_pool COMMAND scene_pool_test)
add_test(NAME scene_pool_sigs COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/scene_pool_sig_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(scene_pool_sigs PROPERTIES SKIP_RETURN_CODE 77)
add_executable(step_ab_test EXCLUDE_FROM_ALL tests/step_ab_test.cpp)
target_include_directories(step_ab_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(step_ab_test PRIVATE edf6common)
target_compile_options(step_ab_test PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
add_test(NAME step_ab COMMAND step_ab_test)
add_test(NAME picture_report COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_SOURCE_DIR}/tests/picture_report_test.py")
add_test(NAME step_ab_report COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_SOURCE_DIR}/tests/step_ab_report_test.py")
add_executable(crowd_pose_test EXCLUDE_FROM_ALL tests/crowd_pose_test.cpp src/step_ab.cpp
    src/native_bone_update.cpp src/native_bone_update_avx.cpp src/worker_pool.cpp)
target_include_directories(crowd_pose_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(crowd_pose_test PRIVATE edf6common)
target_compile_options(crowd_pose_test PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
add_dependencies(offline_checks step_ab_test crowd_pose_test)
add_test(NAME crowd_pose COMMAND crowd_pose_test "${EDF6_NATIVE_DLL}")
set_tests_properties(crowd_pose PROPERTIES SKIP_RETURN_CODE 77)
set_tests_properties(step_ab step_ab_report crowd_pose PROPERTIES TIMEOUT 170)

add_executable(object_update_mt_test EXCLUDE_FROM_ALL tests/object_update_mt_test.cpp)
target_include_directories(object_update_mt_test PRIVATE src)
target_compile_options(object_update_mt_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks object_update_mt_test havok_cast_test)
add_test(NAME object_update_mt COMMAND object_update_mt_test "${EDF6_NATIVE_DLL}")
set_tests_properties(object_update_mt PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
add_test(NAME object_update_mt_sigs COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/object_update_mt_sig_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(object_update_mt_sigs PROPERTIES SKIP_RETURN_CODE 77)
add_executable(frame_rate_objects_test EXCLUDE_FROM_ALL tests/frame_rate_objects_test.cpp)
target_include_directories(frame_rate_objects_test PRIVATE src common)
target_link_libraries(frame_rate_objects_test PRIVATE edf6common)
target_compile_options(frame_rate_objects_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks frame_rate_objects_test)
add_test(NAME frame_rate_objects COMMAND frame_rate_objects_test)
# Who patched which code bytes (common/code_owner.cpp): two files on one site, chains, the caller's file as owner.
add_executable(code_owner_test EXCLUDE_FROM_ALL tests/code_owner_test.cpp)
target_include_directories(code_owner_test PRIVATE common)
target_link_libraries(code_owner_test PRIVATE edf6common)
target_compile_options(code_owner_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks code_owner_test)
add_test(NAME code_owner COMMAND code_owner_test)
# edf::RedirectToThunk / RedirectToCode / AllocateCodeAbove (common/patch.cpp, memory.cpp) on a scratch code page.
add_executable(redirect_thunk_test EXCLUDE_FROM_ALL tests/redirect_thunk_test.cpp)
target_include_directories(redirect_thunk_test PRIVATE common)
target_link_libraries(redirect_thunk_test PRIVATE edf6common)
target_compile_options(redirect_thunk_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks redirect_thunk_test)
add_test(NAME redirect_thunk COMMAND redirect_thunk_test)
add_executable(fp_skin_test EXCLUDE_FROM_ALL tests/fp_skin_test.cpp src/fp_skin_gpu.cpp)
target_include_directories(fp_skin_test PRIVATE src common)
target_link_libraries(fp_skin_test PRIVATE edf6common d3d11)
target_compile_options(fp_skin_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks fp_skin_test)
add_test(NAME fp_skin COMMAND fp_skin_test)
set_tests_properties(fp_skin PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME fp_render_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/fp_render_native_audit.py" --dll "${EDF6_NATIVE_DLL}")
set_tests_properties(fp_render_native PROPERTIES SKIP_RETURN_CODE 77)

add_executable(vehicle_look_test EXCLUDE_FROM_ALL tests/vehicle_look_test.cpp)
target_include_directories(vehicle_look_test PRIVATE src common)
target_link_libraries(vehicle_look_test PRIVATE edf6common user32)
target_compile_options(vehicle_look_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks vehicle_look_test)
add_test(NAME vehicle_look COMMAND vehicle_look_test)

# The vehicle cameras' chase follower (src/chase_cam.h): pure math, header-only.
add_executable(chase_cam_test EXCLUDE_FROM_ALL tests/chase_cam_test.cpp)
target_include_directories(chase_cam_test PRIVATE src common)
target_link_libraries(chase_cam_test PRIVATE edf6common user32)
target_compile_options(chase_cam_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks chase_cam_test)
add_test(NAME chase_cam COMMAND chase_cam_test)

add_test(NAME sedan_build COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/sedan_build_test.py")
set_tests_properties(sedan_build PROPERTIES SKIP_RETURN_CODE 77)
# The X-Morph cars on the V512 (pylib/car_model.py): skipped without Root.cpk or the model pack's car folders.
add_test(NAME xm_car_build COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/xm_car_build_test.py")
set_tests_properties(xm_car_build PROPERTIES SKIP_RETURN_CODE 77)

# The two built plugins loaded for real into one process, in either order (tests/plugin_pair_load_test.cpp): each
# exports its list (aimlink.h and the rest) from its own DLL, aimlink::Resolve finds the peer's names, and with no
# EDF.dll both EML6_Load refuse and log their load line (with the build id) and REFUSED. Copies in the test's own
# scratch directory are loaded (EML6_Load writes its .log beside the DLL, never into Mods/Plugins).
add_executable(plugin_pair_load_test EXCLUDE_FROM_ALL tests/plugin_pair_load_test.cpp)
target_include_directories(plugin_pair_load_test PRIVATE common third_party/EDFModLoader)
target_compile_options(plugin_pair_load_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(plugin_pair_load_test EDF6VehicleCrew EDF6AutoTurret EDF6LandBattleship)
add_dependencies(offline_checks plugin_pair_load_test)
foreach(order crew-first turret-first)
  add_test(NAME plugin_pair_load_${order} COMMAND plugin_pair_load_test "$<TARGET_FILE:EDF6VehicleCrew>" "$<TARGET_FILE:EDF6AutoTurret>"
           "${CMAKE_CURRENT_BINARY_DIR}/test_scratch/plugin_pair_load_${order}" ${order})
endforeach()
# Real three-plugin installation on isolated, copy-on-write game images.
# Use a separate process per order and per negative case. No game DllMain or frames.
foreach(mode land-first crew-first old wrong-offset wrong-target wrong-hull wrong-proxy wrong-read wrong-neighbor clone)
  add_test(NAME plugin_hull_load_${mode} COMMAND plugin_pair_load_test "$<TARGET_FILE:EDF6VehicleCrew>" "$<TARGET_FILE:EDF6AutoTurret>"
           "${CMAKE_CURRENT_BINARY_DIR}/test_scratch/plugin_hull_load_${mode}" hull-${mode} "${EDF6_NATIVE_DLL}" "$<TARGET_FILE:EDF6LandBattleship>")
  set_tests_properties(plugin_hull_load_${mode} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 45 RESOURCE_LOCK edf6_plugin_install)
endforeach()
# Every module installed over a private EDF.dll mapping in module_table.h's order: with the shipped ini, and measuring.
add_executable(plugin_install_order_test EXCLUDE_FROM_ALL tests/plugin_install_order_test.cpp)
target_include_directories(plugin_install_order_test PRIVATE third_party/EDFModLoader)
target_compile_options(plugin_install_order_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(plugin_install_order_test EDF6VehicleCrew EDF6AutoTurret)
add_dependencies(offline_checks plugin_install_order_test)
# EDF6Coop's hooks beside it: the game loads the plugins by name (turret, EDF6Coop, crew); the other orders hold too.
add_library(edf6coop_neighbour MODULE EXCLUDE_FROM_ALL tests/neighbour/edf6coop_hooks.cpp)
target_compile_options(edf6coop_neighbour PRIVATE /W4 /WX /utf-8 /permissive-)
set_target_properties(edf6coop_neighbour PROPERTIES OUTPUT_NAME EDF6Coop
                      LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/test_neighbour")
add_dependencies(plugin_install_order_test edf6coop_neighbour)
foreach(row "shipped;shipped;tnc" "rotation;rotation;tnc" "turret_last;shipped;nct" "coop_last;shipped;tcn"
            "picture;picture;tnc" "picture_rotation;picture_rotation;tnc" "snapshot;snapshot;tnc")
  list(GET row 0 name)
  list(GET row 1 mode)
  list(GET row 2 order)
  add_test(NAME plugin_install_order_${name} COMMAND plugin_install_order_test "$<TARGET_FILE:EDF6VehicleCrew>" "$<TARGET_FILE:EDF6AutoTurret>"
           "${CMAKE_SOURCE_DIR}/EDF6VehicleCrew.ini" "${CMAKE_CURRENT_BINARY_DIR}/test_scratch/plugin_install_order_${name}" "${EDF6_NATIVE_DLL}" ${mode} ${order}
           "$<TARGET_FILE:edf6coop_neighbour>")
  set_tests_properties(plugin_install_order_${name} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 45 RESOURCE_LOCK edf6_plugin_install)
endforeach()
# EDF6VehicleCrew's EDF.dll fingerprints (src/profile_sigs.h) on a private EDF.dll mapping (tests/profile_native_test.cpp):
# every row matches, every byte changed is refused by its table's check; the built plugin refuses each kSignatures row.
add_executable(profile_native_test EXCLUDE_FROM_ALL tests/profile_native_test.cpp)
target_include_directories(profile_native_test PRIVATE src common third_party/EDFModLoader)
target_link_libraries(profile_native_test PRIVATE edf6common)
target_compile_options(profile_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(profile_native_test EDF6VehicleCrew)
add_dependencies(offline_checks profile_native_test)
add_test(NAME profile_native COMMAND profile_native_test "${EDF6_NATIVE_DLL}")
add_test(NAME profile_native_plugin_refusal COMMAND profile_native_test "${EDF6_NATIVE_DLL}" plugin "$<TARGET_FILE:EDF6VehicleCrew>"
         "${CMAKE_CURRENT_BINARY_DIR}/test_scratch/profile_native_plugin_refusal")
set_tests_properties(profile_native profile_native_plugin_refusal PROPERTIES SKIP_RETURN_CODE 77)
# Real runtime instructions: BVM/AS difficulty, fixed multiplier and BVM reset contract.
add_executable(mission_difficulty_native_test EXCLUDE_FROM_ALL tests/mission_difficulty_native_test.cpp)
target_compile_options(mission_difficulty_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks mission_difficulty_native_test)
add_test(NAME mission_difficulty_native COMMAND mission_difficulty_native_test "${EDF6_NATIVE_DLL}")
set_tests_properties(mission_difficulty_native PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30)
add_executable(vehicle_sensor_test EXCLUDE_FROM_ALL tests/vehicle_sensor_test.cpp)
target_include_directories(vehicle_sensor_test PRIVATE src)
target_compile_options(vehicle_sensor_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks vehicle_sensor_test)
add_test(NAME vehicle_sensor COMMAND vehicle_sensor_test)
add_executable(vehicle_sensor_runtime_test EXCLUDE_FROM_ALL tests/vehicle_sensor_runtime_test.cpp)
target_include_directories(vehicle_sensor_runtime_test PRIVATE src common)
target_link_libraries(vehicle_sensor_runtime_test PRIVATE edf6common user32)
target_compile_options(vehicle_sensor_runtime_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(vehicle_sensor_runtime_test PRIVATE /OPT:REF)
add_dependencies(offline_checks vehicle_sensor_runtime_test)
add_test(NAME vehicle_sensor_runtime COMMAND vehicle_sensor_runtime_test)
add_test(NAME outfit41_color COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/outfit41_color_test.py")
add_test(NAME as_registration COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_as_registration.py")
add_test(NAME mission_script_contract COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_mission_script.py")
add_test(NAME bvm41_dataflow COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_bvm41_dataflow.py")
target_sources(EDF6VehicleCrew PRIVATE src/sight_contacts.cpp src/pvp.cpp src/pvp_native.cpp src/team_native.cpp src/room_pvp.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/havok_props.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/havok_mt.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/texture_pool.cpp)
add_dependencies(offline_checks texture_pool_test)
target_sources(EDF6VehicleCrew PRIVATE src/aiworld_capacity.cpp)
target_sources(EDF6VehicleCrew PRIVATE src/step_objects_hook.cpp)
add_executable(debug_spawn_net_test EXCLUDE_FROM_ALL tests/debug_spawn_net_test.cpp src/support_protocol.cpp)
target_include_directories(debug_spawn_net_test PRIVATE src)
target_compile_options(debug_spawn_net_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks debug_spawn_net_test)
add_test(NAME debug_spawn_net COMMAND debug_spawn_net_test)
add_executable(pvp_protocol_check EXCLUDE_FROM_ALL tests/pvp_protocol_check.cpp)
target_include_directories(pvp_protocol_check PRIVATE src)
target_compile_options(pvp_protocol_check PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks pvp_protocol_check)
add_test(NAME pvp_protocol COMMAND pvp_protocol_check)
add_test(NAME vm_slot COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/vm_slot_test.py")
add_test(NAME tracked_combat COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_tracked_combat.py")
add_test(NAME edf41_material_install COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_edf41_material_install.py")
add_test(NAME edf41_materials COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_edf41materials.py")
add_test(NAME shader_sgo COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_shader_sgo.py")
add_test(NAME goldcoat COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_goldcoat.py")
add_executable(decal_depth_native_test EXCLUDE_FROM_ALL tests/decal_depth_native_test.cpp)
target_link_libraries(decal_depth_native_test PRIVATE d3d11)
target_compile_options(decal_depth_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks decal_depth_native_test)
add_test(NAME decal_depth_native COMMAND decal_depth_native_test "${EDF6_NATIVE_DLL}")
set_tests_properties(decal_depth_native PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
# EDF4.1 maps' matte leaves (src/edf41_leaf.h) on the real EDF.dll: the two Deferred pixel shaders differ in one instruction.
add_executable(edf41_leaf_native_test EXCLUDE_FROM_ALL tests/edf41_leaf_native_test.cpp)
target_link_libraries(edf41_leaf_native_test PRIVATE d3d11 d3dcompiler)
target_compile_options(edf41_leaf_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks edf41_leaf_native_test)
add_test(NAME edf41_leaf_native COMMAND edf41_leaf_native_test "${EDF6_NATIVE_DLL}")
set_tests_properties(edf41_leaf_native PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
target_sources(EDF6VehicleCrew PRIVATE src/wind_runtime.cpp src/render_device.cpp src/thermal.cpp src/native_pad.cpp src/thermal_models.cpp src/thermal_gpu.cpp src/scope_pip_gpu.cpp
    src/scope_lens.cpp src/continuous_laser.cpp src/gpufx/gpufx.cpp src/gpufx/gpufx_gpu.cpp src/gpufx/gpufx_compute.cpp src/gpufx/gpufx_air.cpp)
target_link_libraries(EDF6VehicleCrew PRIVATE d3d11 d3dcompiler windowscodecs)
add_executable(debug_spawn_files_check EXCLUDE_FROM_ALL tests/debug_spawn_files_test.cpp)
target_compile_options(debug_spawn_files_check PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks debug_spawn_files_check)
add_test(NAME debug_spawn_files COMMAND debug_spawn_files_check)
add_executable(edf41_sound_channels_test EXCLUDE_FROM_ALL tests/edf41_sound_channels_test.cpp)
target_compile_options(edf41_sound_channels_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks edf41_sound_channels_test)
add_test(NAME edf41_sound_channels COMMAND edf41_sound_channels_test)
add_executable(edf41_sound_bank_test EXCLUDE_FROM_ALL tests/edf41_sound_bank_test.cpp)
target_include_directories(edf41_sound_bank_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_compile_options(edf41_sound_bank_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(edf41_sound_bank_test PRIVATE /OPT:REF)
add_dependencies(offline_checks edf41_sound_bank_test)
add_test(NAME edf41_sound_bank COMMAND edf41_sound_bank_test)
add_test(NAME edf41_sound_lifecycle COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/edf41_sound_lifecycle_test.py")
add_test(NAME tracked_install COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_tracked_install.py")
# The test processes' shared store of the tracked vehicles' builds (pylib/derivedcache.py): off for the installer, a hit
# only for the same key, a torn entry built again, a stored build the same as a fresh one.
add_test(NAME geometry_determinism COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/geometry_determinism_test.py")
set_tests_properties(geometry_determinism PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
add_test(NAME derived_cache COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_derivedcache.py")
# Its lifecycle classes in one test, NativeRangeTests (a ~2 min build a vehicle) one vehicle a shard (EDF6_TEST_SHARD;
# all in one run took ~330 s).
add_test(NAME tracked_range COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_tracked_range.py"
         RangeCatalogTests UndeployedXMorphTests RangeLifecycleTests)
foreach(_shard RANGE 1)
  add_test(NAME tracked_range_native_${_shard} COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_tracked_range.py" NativeRangeTests)
  set_tests_properties(tracked_range_native_${_shard} PROPERTIES ENVIRONMENT "EDF6_TEST_SHARD=${_shard}/2")
endforeach()
# The three full installations decode the same large native range packs.
# Do not let their peak asset generation overlap. Keep every native shard
# and its timeout, while unrelated CTest and self-test jobs stay parallel.
set_tests_properties(tracked_range_native_0 tracked_range_native_1 proteus_range
                     PROPERTIES RESOURCE_LOCK edf6_range_install)
add_executable(gpufx_sim_test EXCLUDE_FROM_ALL tests/gpufx_sim_test.cpp)
target_include_directories(gpufx_sim_test PRIVATE src)
target_compile_options(gpufx_sim_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks gpufx_sim_test)
add_test(NAME gpufx_sim COMMAND gpufx_sim_test)
set_tests_properties(gpufx_sim PROPERTIES TIMEOUT 60)
add_executable(gun_punch_test EXCLUDE_FROM_ALL tests/gun_punch_test.cpp)
target_include_directories(gun_punch_test PRIVATE src)
target_compile_options(gun_punch_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks gun_punch_test)
add_test(NAME gun_punch COMMAND gun_punch_test)
set_tests_properties(gun_punch PROPERTIES TIMEOUT 60)
add_executable(autocannon_sound_test EXCLUDE_FROM_ALL tests/autocannon_sound_test.cpp)
target_include_directories(autocannon_sound_test PRIVATE src)
target_compile_options(autocannon_sound_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks autocannon_sound_test)
add_test(NAME autocannon_sound COMMAND autocannon_sound_test)
set_tests_properties(autocannon_sound PROPERTIES TIMEOUT 60)
# The sample guns' muzzle fire and blast bend (gpufx_shot.h): counts, sizes and lives by calibre, the rings' ages, the heat's ceiling.
add_executable(gpufx_shot_test EXCLUDE_FROM_ALL tests/gpufx_shot_test.cpp)
target_include_directories(gpufx_shot_test PRIVATE src)
target_compile_options(gpufx_shot_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks gpufx_shot_test)
add_test(NAME gpufx_shot COMMAND gpufx_shot_test)
set_tests_properties(gpufx_shot PROPERTIES TIMEOUT 60)
# The gun-punch bench's pure half: its command line, picture schedule, side camera and picture box.
add_executable(gunpunch_bench_test EXCLUDE_FROM_ALL tests/gunpunch_bench_test.cpp)
target_include_directories(gunpunch_bench_test PRIVATE src)
target_compile_options(gunpunch_bench_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks gunpunch_bench_test)
add_test(NAME gunpunch_bench COMMAND gunpunch_bench_test)
set_tests_properties(gunpunch_bench PROPERTIES TIMEOUT 60)
# The render bench's fixed view (src/bench_view_logic.h): its command, when the player is put back, the camera's error.
add_executable(bench_view_test EXCLUDE_FROM_ALL tests/bench_view_test.cpp)
target_include_directories(bench_view_test PRIVATE src)
target_compile_options(bench_view_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks bench_view_test)
add_test(NAME bench_view COMMAND bench_view_test)
set_tests_properties(bench_view PROPERTIES TIMEOUT 60)
# Its analyser on made pictures and logs (tests/autopilot/gunpunch_analyze.py), and the driver's options.
add_test(NAME gunpunch_analyze COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/autopilot/test_gunpunch_analyze.py")
# This set reads and renders complete synthetic shots. Keep the real 120 s limit
# independent of the parallel model converters and large ground fixtures.
set_tests_properties(gunpunch_analyze PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
add_executable(gpufx_gpusim_test EXCLUDE_FROM_ALL tests/gpufx_gpusim_test.cpp)
target_include_directories(gpufx_gpusim_test PRIVATE src)
target_compile_options(gpufx_gpusim_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks gpufx_gpusim_test)
add_test(NAME gpufx_gpusim COMMAND gpufx_gpusim_test)
set_tests_properties(gpufx_gpusim PROPERTIES TIMEOUT 60)
add_executable(weather_sync_test EXCLUDE_FROM_ALL tests/weather_sync_test.cpp)
target_compile_options(weather_sync_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks weather_sync_test)
add_test(NAME weather_sync COMMAND weather_sync_test)
# Spatial wind and its ground / building acquisition are independently testable.
target_sources(EDF6VehicleCrew PRIVATE src/hd_stream.cpp)
add_executable(hd_stream_test EXCLUDE_FROM_ALL tests/hd_stream_test.cpp)
target_include_directories(hd_stream_test PRIVATE src)
target_compile_options(hd_stream_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks hd_stream_test)
add_test(NAME hd_stream COMMAND hd_stream_test "${EDF6_NATIVE_DLL}")
set_tests_properties(hd_stream PROPERTIES SKIP_RETURN_CODE 77)
target_sources(EDF6VehicleCrew PRIVATE src/wind_ground.cpp src/map_wind.cpp src/map_wind_runtime.cpp src/wind_vents.cpp src/wind_tiles.cpp src/streamworld_atlas.cpp)
foreach(test IN ITEMS wind_ground building_airflow wind_vents map_wind distant_pose sim_lod wind_tiles streamworld_fringe streamworld_ordnance streamworld_pressure outfit_motion)
    add_executable(${test}_test EXCLUDE_FROM_ALL tests/${test}_test.cpp)
    target_include_directories(${test}_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
    target_compile_options(${test}_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
    target_link_options(${test}_test PRIVATE /OPT:REF)
    add_dependencies(offline_checks ${test}_test)
    add_test(NAME ${test} COMMAND ${test}_test)
endforeach()
set_tests_properties(sim_lod PROPERTIES TIMEOUT 170)
target_sources(wind_tiles_test PRIVATE src/wind_tiles.cpp src/map_wind.cpp src/wind_vents.cpp)
foreach(test IN ITEMS streamworld_atlas streamworld_fringe_props streamworld_manifest)
    add_executable(${test}_test EXCLUDE_FROM_ALL tests/${test}_test.cpp)
    target_include_directories(${test}_test PRIVATE src common)
    target_compile_options(${test}_test PRIVATE /W4 /WX /utf-8 /permissive-)
    add_dependencies(offline_checks ${test}_test)
endforeach()
add_test(NAME streamworld_manifest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_streamworld_manifest.py" "$<TARGET_FILE:streamworld_manifest_test>")
add_test(NAME streamworld_atlas COMMAND streamworld_atlas_test "${EDF6_NATIVE_DLL}")
set_tests_properties(streamworld_atlas PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME streamworld_atlas_archive COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_streamworld_atlas.py")
add_test(NAME streamworld_fringe_props COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_streamworld_fringe_props.py"
    "$<TARGET_FILE:streamworld_fringe_props_test>" "${EDF6_GAME_DIR}")
add_test(NAME streamworld_fringe_analyze COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/streamworld_fringe_analyze_test.py")
add_test(NAME streamworld_profiles COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_streamworld_profiles.py")
add_test(NAME streamworld_fringe_install COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_install_streamworld.py")
target_sources(wind_vents_test PRIVATE src/map_wind.cpp src/wind_vents.cpp)
target_sources(map_wind_test PRIVATE src/map_wind.cpp src/wind_vents.cpp)
target_sources(distant_pose_test PRIVATE src/native_bone_update_avx.cpp)
target_link_libraries(distant_pose_test PRIVATE edf6common)
set_tests_properties(distant_pose PROPERTIES SKIP_RETURN_CODE 77)

add_executable(atmosphere_test EXCLUDE_FROM_ALL tests/atmosphere_test.cpp)
add_dependencies(offline_checks atmosphere_test)
add_test(NAME atmosphere COMMAND atmosphere_test)
add_executable(gpufx_water_contact_test EXCLUDE_FROM_ALL tests/gpufx_water_contact_test.cpp)
target_include_directories(gpufx_water_contact_test PRIVATE src common)
target_compile_options(gpufx_water_contact_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks gpufx_water_contact_test)
add_test(NAME gpufx_water_contact COMMAND gpufx_water_contact_test)
add_executable(gpufx_foliage_test EXCLUDE_FROM_ALL tests/gpufx_foliage_test.cpp)
target_include_directories(gpufx_foliage_test PRIVATE src)
target_link_libraries(gpufx_foliage_test PRIVATE d3d11 d3dcompiler)
target_compile_options(gpufx_foliage_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks gpufx_foliage_test)
add_test(NAME gpufx_foliage COMMAND gpufx_foliage_test)
set_tests_properties(gpufx_foliage PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
add_executable(gpufx_world_geometry_test EXCLUDE_FROM_ALL tests/gpufx_world_geometry_test.cpp)
target_include_directories(gpufx_world_geometry_test PRIVATE src)
target_compile_options(gpufx_world_geometry_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks gpufx_world_geometry_test)
add_test(NAME gpufx_world_geometry COMMAND gpufx_world_geometry_test)

add_executable(gpufx_world_test EXCLUDE_FROM_ALL tests/gpufx_world_test.cpp)
target_include_directories(gpufx_world_test PRIVATE src)
target_compile_options(gpufx_world_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks gpufx_world_test)
add_test(NAME gpufx_world COMMAND gpufx_world_test)
set_tests_properties(gpufx_world PROPERTIES TIMEOUT 60)
add_executable(continuous_laser_test EXCLUDE_FROM_ALL tests/continuous_laser_test.cpp)
target_include_directories(continuous_laser_test PRIVATE src)
target_compile_options(continuous_laser_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks continuous_laser_test)
add_test(NAME continuous_laser COMMAND continuous_laser_test)

add_executable(gpufx_glow_test EXCLUDE_FROM_ALL tests/gpufx_glow_test.cpp)
target_include_directories(gpufx_glow_test PRIVATE src)
target_compile_options(gpufx_glow_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks gpufx_glow_test)
add_test(NAME gpufx_glow COMMAND gpufx_glow_test)
set_tests_properties(gpufx_glow PROPERTIES TIMEOUT 60)
# A dead round's flame stretched once and aged the stock way (src/trail_shrink.h).
add_executable(trail_shrink_test EXCLUDE_FROM_ALL tests/trail_shrink_test.cpp)
target_include_directories(trail_shrink_test PRIVATE src)
target_compile_options(trail_shrink_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks trail_shrink_test)
add_test(NAME trail_shrink COMMAND trail_shrink_test)
set_tests_properties(trail_shrink PROPERTIES TIMEOUT 60)
add_executable(gpufx_gpu_test EXCLUDE_FROM_ALL tests/gpufx_gpu_test.cpp src/mech_worm.rc src/gpufx/gpufx_gpu.cpp src/gpufx/gpufx_compute.cpp)
target_include_directories(gpufx_gpu_test PRIVATE src)
target_link_libraries(gpufx_gpu_test PRIVATE d3d11)
target_compile_options(gpufx_gpu_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks gpufx_gpu_test)
add_test(NAME gpufx_gpu COMMAND gpufx_gpu_test)
set_tests_properties(gpufx_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
add_executable(gpu_timeline_test EXCLUDE_FROM_ALL tests/gpu_timeline_test.cpp src/gpu_timeline.cpp)
target_link_libraries(gpu_timeline_test PRIVATE d3d11)
target_compile_options(gpu_timeline_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks gpu_timeline_test)
add_test(NAME gpu_timeline COMMAND gpu_timeline_test)
set_tests_properties(gpu_timeline PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
add_executable(gpufx_compute_test EXCLUDE_FROM_ALL tests/gpufx_compute_test.cpp tests/gpufx_worm_stub.cpp src/gpufx/gpufx_gpu.cpp src/gpufx/gpufx_compute.cpp)
target_include_directories(gpufx_compute_test PRIVATE src)
target_link_libraries(gpufx_compute_test PRIVATE d3d11)
target_compile_options(gpufx_compute_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks gpufx_compute_test)
add_test(NAME gpufx_compute COMMAND gpufx_compute_test)
set_tests_properties(gpufx_compute PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
# The GPU shapes (gpufx_shapes.h): the plugin's game glue, and the pure half's offline test.
target_sources(EDF6VehicleCrew PRIVATE src/gpufx/gpufx_shapes.cpp)
add_executable(gpufx_shapes_test EXCLUDE_FROM_ALL tests/gpufx_shapes_test.cpp)
target_include_directories(gpufx_shapes_test PRIVATE src)
target_compile_options(gpufx_shapes_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks gpufx_shapes_test)
add_test(NAME gpufx_shapes COMMAND gpufx_shapes_test)

add_executable(gpufx_lights_test EXCLUDE_FROM_ALL tests/gpufx_lights_test.cpp)
target_include_directories(gpufx_lights_test PRIVATE src)
target_compile_options(gpufx_lights_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks gpufx_lights_test)
add_test(NAME gpufx_lights COMMAND gpufx_lights_test)
set_tests_properties(gpufx_shapes PROPERTIES TIMEOUT 60)
include(cmake/embedded_dxbc.cmake)
edf6_embed_dxbc(EDF6VehicleCrew)
include(cmake/gpufx_rays.cmake)
include(cmake/draw_packets.cmake)
include(cmake/scene_draw.cmake)
add_executable(render_coverage_test EXCLUDE_FROM_ALL tests/render_coverage_test.cpp)
target_include_directories(render_coverage_test PRIVATE src common)
target_compile_definitions(render_coverage_test PRIVATE EDF_RENDER_COVERAGE=1)
target_compile_options(render_coverage_test PRIVATE /W4 /WX /utf-8 /permissive-)
target_link_libraries(render_coverage_test PRIVATE edf6common_dyn)
add_dependencies(offline_checks render_coverage_test)
add_test(NAME render_coverage COMMAND render_coverage_test)
add_test(NAME render_coverage_abort COMMAND render_coverage_test --abort)
add_test(NAME streamworld_island_sim COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_SOURCE_DIR}/tests/streamworld_island_sim.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(streamworld_island_sim PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME render_coverage_log COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/render_coverage_test.py")
add_test(NAME render_coverage_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/render_coverage_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(render_coverage_native PROPERTIES SKIP_RETURN_CODE 77)
edf6_ray_bridge(EDF6VehicleCrew)
edf6_ray_bridge(gpufx_gpu_test)
edf6_ray_bridge(gpufx_compute_test)
add_executable(gpufx_rays_test EXCLUDE_FROM_ALL tests/gpufx_rays_test.cpp)
target_include_directories(gpufx_rays_test PRIVATE src)
target_link_libraries(gpufx_rays_test PRIVATE d3d11)
target_compile_options(gpufx_rays_test PRIVATE /W4 /WX /utf-8 /permissive-)
edf6_ray_bridge(gpufx_rays_test)
if(TARGET gpufx_dxr_shaders)
  target_compile_definitions(gpufx_rays_test PRIVATE EDF6_RAYS_TEST=1)
endif()
add_dependencies(offline_checks gpufx_rays_test)
add_test(NAME gpufx_rays_detach COMMAND gpufx_rays_test detach)
foreach(part IN ITEMS core actors geometry startup)
  add_test(NAME gpufx_rays_${part} COMMAND gpufx_rays_test ${part})
  # Exercise cancellation and simultaneous cold eye creation without
  # competing shader compilers. The test retains its own 15 s deadline.
  set_tests_properties(gpufx_rays_${part} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90 RUN_SERIAL TRUE)
endforeach()

add_executable(thermal_gpu_test EXCLUDE_FROM_ALL tests/thermal_gpu_test.cpp src/thermal_gpu.cpp)
target_include_directories(thermal_gpu_test PRIVATE src)
target_link_libraries(thermal_gpu_test PRIVATE d3d11 d3dcompiler)
target_compile_options(thermal_gpu_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks thermal_gpu_test)
add_test(NAME thermal_gpu COMMAND thermal_gpu_test)
set_tests_properties(thermal_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
# The picture-in-picture scope's lens pass (src/scope_pip_gpu.cpp) on a real D3D11 WARP device.
add_executable(scope_pip_gpu_test EXCLUDE_FROM_ALL tests/scope_pip_gpu_test.cpp src/scope_pip_gpu.cpp)
target_include_directories(scope_pip_gpu_test PRIVATE src)
target_link_libraries(scope_pip_gpu_test PRIVATE d3d11 d3dcompiler)
target_compile_options(scope_pip_gpu_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks scope_pip_gpu_test)
add_test(NAME scope_pip_gpu COMMAND scope_pip_gpu_test)
set_tests_properties(scope_pip_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
add_test(NAME thermal_models_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/thermal_model_native_audit.py" --dll "${EDF6_NATIVE_DLL}")
set_tests_properties(thermal_models_native PROPERTIES SKIP_RETURN_CODE 77)
add_executable(march_pace_test EXCLUDE_FROM_ALL tests/march_pace_test.cpp)
target_compile_options(march_pace_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks march_pace_test)
add_test(NAME march_pace COMMAND march_pace_test)
# The M map's signals kept for the map and the view (src/map_signal.h): their order, their time, their fade.
add_executable(map_signal_test EXCLUDE_FROM_ALL tests/map_signal_test.cpp src/map_signal.cpp)
target_include_directories(map_signal_test PRIVATE src common)
target_compile_options(map_signal_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks map_signal_test)
add_test(NAME map_signal COMMAND map_signal_test)
add_executable(drive_gear_test EXCLUDE_FROM_ALL tests/drive_gear_test.cpp)
target_compile_options(drive_gear_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks drive_gear_test)
add_test(NAME drive_gear COMMAND drive_gear_test)
add_executable(lock_cue_test EXCLUDE_FROM_ALL tests/lock_cue_test.cpp)
target_compile_options(lock_cue_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks lock_cue_test)
add_test(NAME lock_cue COMMAND lock_cue_test)
# Where the gears read each vehicle's own top (CarBase's gear table, the setup's scaler, every geared class's slot 46,
# the units) and the stock SGOs' tops (docs/re/vehicle-top-speed-re.md); without the game: skipped (77).
add_test(NAME drive_gear_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/drive_gear_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(drive_gear_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)
# The scoped weapons' spread: its wiring and the weapon table's sniper categories (offline), and the native sites it stands
# on (src/scope_spread.cpp, docs/re/scope-accuracy-re.md: read-only, EDF6_NATIVE_DLL unset skips).
add_test(NAME scope_spread_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/scope_spread_guard.py")
add_test(NAME gamedir_literal_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/gamedir_literal_guard.py")
add_test(NAME scope_spread_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/scope_spread_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(scope_spread_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)
# The Car's (Grape's) seat inputs and the 505 / 601 / 603's against the keys of the plugin's add-on weapons
# (docs/re/stock-payload-re.md §2.1): read-only, the game's EDF.dll found like drive_gear_native.
add_test(NAME car_input_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/car_input_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(car_input_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)
# Which draw group a building body is filed in (0x158D40) and looked up in (0x1594E0), against the MAPO mode phases
# the plugin writes through Preload_Structure (#114-#116, EDF.dll+0x170B62): read-only, like car_input_native.
add_test(NAME building_preload_modes_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/building_preload_modes_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(building_preload_modes_native PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT PYTHONIOENCODING=utf-8)
add_executable(map_pvp_input_test EXCLUDE_FROM_ALL tests/map_pvp_input_test.cpp)
target_include_directories(map_pvp_input_test PRIVATE src common)
target_compile_options(map_pvp_input_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks map_pvp_input_test)
add_test(NAME map_pvp_input COMMAND map_pvp_input_test)
add_executable(pvp_native_fixture EXCLUDE_FROM_ALL tests/pvp_native_fixture.cpp)
target_include_directories(pvp_native_fixture PRIVATE src common third_party/EDFModLoader)
target_link_libraries(pvp_native_fixture PRIVATE edf6common)
target_compile_options(pvp_native_fixture PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks pvp_native_fixture)
add_test(NAME pvp_native_fixture COMMAND pvp_native_fixture)
# memoepoch::Clock (src/memo_epoch.h), the key of VerdictOf's per-frame memo; offline, unlike hit_accept_native.
add_executable(memo_epoch_test EXCLUDE_FROM_ALL tests/memo_epoch_test.cpp)
target_compile_options(memo_epoch_test PRIVATE /W4 /WX /utf-8 /permissive-)
target_include_directories(memo_epoch_test PRIVATE common)
add_dependencies(offline_checks memo_epoch_test)
add_test(NAME memo_epoch COMMAND memo_epoch_test)
# stepobj (common/step_objects.cpp): the System's objects this period, against a stand-in System's lists.
add_executable(step_objects_test EXCLUDE_FROM_ALL tests/step_objects_test.cpp)
target_include_directories(step_objects_test PRIVATE common)
target_link_libraries(step_objects_test PRIVATE edf6common)
target_compile_options(step_objects_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks step_objects_test)
add_test(NAME step_objects COMMAND step_objects_test)
# The session, the pause and the host read once a frame; the release / teardown hooks keep stepobj's period order (tests/step_objects_guard.py).
add_test(NAME step_objects_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/step_objects_guard.py")
# edf::Readable (common/memory.cpp) on this process's own memory: protections, guard pages, spans, trimmed pages.
add_executable(memory_readable_test EXCLUDE_FROM_ALL tests/memory_readable_test.cpp)
target_link_libraries(memory_readable_test PRIVATE edf6common)
target_compile_options(memory_readable_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks memory_readable_test)
add_test(NAME memory_readable COMMAND memory_readable_test)
add_executable(thermal_models_test EXCLUDE_FROM_ALL tests/thermal_models_test.cpp src/thermal_models.cpp)
target_include_directories(thermal_models_test PRIVATE src common)
target_compile_options(thermal_models_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks thermal_models_test)
add_test(NAME thermal_models COMMAND thermal_models_test)
add_test(NAME thermal_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/thermal_native_audit.py" --dll "${EDF6_NATIVE_DLL}")
set_tests_properties(thermal_native PROPERTIES SKIP_RETURN_CODE 77)
# The picture-in-picture scope's lens view's native anchors (src/scope_lens.cpp, docs/re/scope-pip-re.md §4-§5).
add_test(NAME picture_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/picture_sig_audit.py" --dll "${EDF6_NATIVE_DLL}")
set_tests_properties(picture_native PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME scope_lens_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/scope_lens_native_audit.py" --dll "${EDF6_NATIVE_DLL}")
set_tests_properties(scope_lens_native PROPERTIES SKIP_RETURN_CODE 77)
# The measurement probes' call sites and render anchors (src/perf_probe.cpp, docs/plans/plan-2026-11-24-optimization.md 3 A).
add_test(NAME perf_probe_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/perf_probe_native_audit.py" --dll "${EDF6_NATIVE_DLL}")
set_tests_properties(perf_probe_native PROPERTIES SKIP_RETURN_CODE 77)
# What the GPU time and ring counts hook (src/perf_d0.cpp).
add_test(NAME perf_d0_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/perf_d0_native_audit.py" --dll "${EDF6_NATIVE_DLL}")
set_tests_properties(perf_d0_native PROPERTIES SKIP_RETURN_CODE 77)
# The sync load probe's call sites and the bytes around them in 0x84E80 (src/sync_load_probe.cpp, docs/re/sync-load-re.md).
add_test(NAME sync_load_probe_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/sync_load_probe_native_audit.py" --dll "${EDF6_NATIVE_DLL}")
set_tests_properties(sync_load_probe_native PROPERTIES SKIP_RETURN_CODE 77)
# The load time module's call sites, key builders and the renderer's cache fields (src/loadtime.cpp, docs/re/loadtime-re.md).
add_test(NAME loadtime_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/loadtime_native_audit.py" --dll "${EDF6_NATIVE_DLL}")
set_tests_properties(loadtime_native PROPERTIES SKIP_RETURN_CODE 77)
# The mission scripts' preload sites the plugin chains for the placed vehicles' weapons (src/script_preload.cpp).
add_test(NAME script_preload_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/script_preload_native_audit.py" --dll "${EDF6_NATIVE_DLL}")
set_tests_properties(script_preload_native PROPERTIES SKIP_RETURN_CODE 77)
# The performance panel's means (src/perf_hud.h, docs/notes/perf-hud.md).
add_executable(perf_hud_test EXCLUDE_FROM_ALL tests/perf_hud_test.cpp)
target_include_directories(perf_hud_test PRIVATE src)
target_compile_options(perf_hud_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks perf_hud_test)
add_test(NAME perf_hud COMMAND perf_hud_test)
add_executable(pvp_hud_layout_test EXCLUDE_FROM_ALL tests/pvp_hud_layout_test.cpp)
target_include_directories(pvp_hud_layout_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(pvp_hud_layout_test PRIVATE edf6common)
target_compile_options(pvp_hud_layout_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks pvp_hud_layout_test)
add_test(NAME pvp_hud_layout COMMAND pvp_hud_layout_test)
add_executable(view_depth_lifecycle_test EXCLUDE_FROM_ALL tests/view_depth_lifecycle_test.cpp)
target_include_directories(view_depth_lifecycle_test PRIVATE src common)
target_compile_options(view_depth_lifecycle_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks view_depth_lifecycle_test)
add_test(NAME view_depth_lifecycle COMMAND view_depth_lifecycle_test)
add_executable(thermal_runtime_test EXCLUDE_FROM_ALL tests/thermal_runtime_test.cpp)
target_include_directories(thermal_runtime_test PRIVATE src common)
target_link_libraries(thermal_runtime_test PRIVATE edf6common user32)
target_compile_options(thermal_runtime_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks thermal_runtime_test)
add_test(NAME thermal_runtime COMMAND thermal_runtime_test)
target_sources(EDF6VehicleCrew PRIVATE src/pvp_support.cpp)
add_executable(pvp_support_fixture EXCLUDE_FROM_ALL tests/pvp_support_fixture.cpp)
target_include_directories(pvp_support_fixture PRIVATE src common third_party/EDFModLoader)
target_link_libraries(pvp_support_fixture PRIVATE edf6common)
target_compile_options(pvp_support_fixture PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks pvp_support_fixture)
add_test(NAME pvp_support_fixture COMMAND pvp_support_fixture)
add_test(NAME edf41_vehicle_calls COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_edf41_vehicle_calls.py")
add_test(NAME edf41_vehicle_sounds COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_edf41_vehicle_sounds.py")
add_test(NAME edf41_tank_models COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_edf41tank.py")
add_test(NAME edf41_tank_recoil_binding COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_edf41tank_recoil_binding.py")
add_test(NAME edf41_heli_models COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_edf41heli.py")
add_test(NAME edf41_mech_models COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_edf41mech.py")
add_test(NAME pvp_native_contract COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/pvp_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(pvp_native_contract PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME edf41_vehicle_spawn COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_edf41_vehicle_spawn.py")
add_test(NAME edf41_vehicle_spawn_data COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_edf41_vehicle_spawn_data.py")
target_sources(EDF6VehicleCrew PRIVATE src/edf41bike.cpp src/edf41bike_diag.cpp)
add_executable(edf41bike_check EXCLUDE_FROM_ALL tests/edf41bike_test.cpp)
target_compile_options(edf41bike_check PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks edf41bike_check)
add_test(NAME edf41bike COMMAND edf41bike_check)
add_test(NAME edf41_bike_models COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_edf41bike.py")
add_test(NAME edf41bike_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/edf41bike_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(edf41bike_native PROPERTIES SKIP_RETURN_CODE 77)
add_executable(edf41bike_runtime_test EXCLUDE_FROM_ALL tests/edf41bike_runtime_test.cpp)
target_include_directories(edf41bike_runtime_test PRIVATE src common)
target_compile_options(edf41bike_runtime_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks edf41bike_runtime_test)
add_test(NAME edf41bike_runtime COMMAND edf41bike_runtime_test)
add_executable(payload_aim_api_test EXCLUDE_FROM_ALL tests/payload_aim_api_test.cpp)
target_include_directories(payload_aim_api_test PRIVATE src common third_party/EDFModLoader)
target_link_libraries(payload_aim_api_test PRIVATE edf6common user32)
target_compile_options(payload_aim_api_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(payload_aim_api_test PRIVATE /OPT:REF)
add_dependencies(offline_checks payload_aim_api_test)
add_test(NAME payload_aim_api COMMAND payload_aim_api_test)
add_executable(autoturret_payload_aim_test EXCLUDE_FROM_ALL tests/autoturret_payload_aim_test.cpp)
target_include_directories(autoturret_payload_aim_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(autoturret_payload_aim_test PRIVATE edf6common user32)
target_compile_options(autoturret_payload_aim_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(autoturret_payload_aim_test PRIVATE /OPT:REF)
add_dependencies(offline_checks autoturret_payload_aim_test)
add_test(NAME autoturret_payload_aim COMMAND autoturret_payload_aim_test)
# EDF6AutoTurret's frame is the scene step that ran (one frame however often a vehicle's input runs in it, none while paused; a gun's stamp holds through
# the next step only), and its scan through the world's grid is the linear scan's own list (tests/autoturret_clock_grid_test.cpp).
add_executable(autoturret_clock_grid_test EXCLUDE_FROM_ALL tests/autoturret_clock_grid_test.cpp)
target_include_directories(autoturret_clock_grid_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(autoturret_clock_grid_test PRIVATE edf6common user32)
target_compile_options(autoturret_clock_grid_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(autoturret_clock_grid_test PRIVATE /OPT:REF)
add_dependencies(offline_checks autoturret_clock_grid_test)
add_test(NAME autoturret_clock_grid COMMAND autoturret_clock_grid_test)
add_test(NAME edf41_caption_contract COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/edf41_caption_contract_test.py")

add_executable(enemy_ui_logic_test EXCLUDE_FROM_ALL tests/enemy_ui_logic_test.cpp)
target_include_directories(enemy_ui_logic_test PRIVATE src common third_party/EDFModLoader)
target_compile_options(enemy_ui_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks enemy_ui_logic_test)
add_test(NAME enemy_ui_logic COMMAND enemy_ui_logic_test)
add_test(NAME outfit41_palette_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/outfit41_palette_native_test.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(outfit41_palette_native PROPERTIES SKIP_RETURN_CODE 77)

add_executable(outfit41_color_warp_test EXCLUDE_FROM_ALL tests/outfit41_color_warp_test.cpp)
target_compile_options(outfit41_color_warp_test PRIVATE /W4 /WX /utf-8 /permissive-)
target_link_libraries(outfit41_color_warp_test PRIVATE d3d11 d3dcompiler)
add_dependencies(offline_checks outfit41_color_warp_test)
add_test(NAME outfit41_color_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/outfit41_color_native_test.py" --edf6 "${EDF6_GAME_DIR}" --probe "$<TARGET_FILE:outfit41_color_warp_test>")
set_tests_properties(outfit41_color_native PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
add_executable(enemy_control_protocol_test EXCLUDE_FROM_ALL tests/enemy_control_protocol_test.cpp)
target_compile_options(enemy_control_protocol_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks enemy_control_protocol_test)
add_test(NAME enemy_control_protocol COMMAND enemy_control_protocol_test)
target_sources(EDF6VehicleCrew PRIVATE src/vulcan_rotor.cpp src/barrel_recoil.cpp src/gun_shake.cpp src/seat_turret.cpp)
add_executable(seat_turret_test EXCLUDE_FROM_ALL tests/seat_turret_test.cpp)
target_include_directories(seat_turret_test PRIVATE src common third_party/EDFModLoader)
target_compile_options(seat_turret_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks seat_turret_test)
add_test(NAME seat_turret COMMAND seat_turret_test)
add_executable(vulcan_rotor_test EXCLUDE_FROM_ALL tests/vulcan_rotor_test.cpp)
target_include_directories(vulcan_rotor_test PRIVATE src common third_party/EDFModLoader)
target_compile_options(vulcan_rotor_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks vulcan_rotor_test)
add_test(NAME vulcan_rotor COMMAND vulcan_rotor_test)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control.cpp src/enemy_control_logic.cpp src/enemy_control_native.cpp src/enemy_control_catalog.cpp src/enemy_control_net.cpp src/sub_support_net.cpp)
add_executable(terrain_sampler_native_test EXCLUDE_FROM_ALL tests/terrain_sampler_native_test.cpp)
target_compile_options(terrain_sampler_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
target_link_libraries(terrain_sampler_native_test PRIVATE d3d11 d3dcompiler)
add_dependencies(offline_checks terrain_sampler_native_test)
add_test(NAME sk_terrain_materials COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_sk_terrain_materials.py")
add_test(NAME terrain_shader_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/terrain_shader_native_audit.py" --probe "$<TARGET_FILE:terrain_sampler_native_test>")
set_tests_properties(terrain_shader_native PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180)

add_executable(camera_frame_native_test EXCLUDE_FROM_ALL tests/camera_frame_native_test.cpp)
target_compile_options(camera_frame_native_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks camera_frame_native_test)
add_test(NAME camera_frame_native COMMAND camera_frame_native_test "${EDF6_NATIVE_DLL}")
set_tests_properties(camera_frame_native PROPERTIES SKIP_RETURN_CODE 77)

# Read-only UI route proof and tiny software-renderer fixture. No game launch.
add_executable(picture_ui_test EXCLUDE_FROM_ALL tests/picture_ui_test.cpp)
target_include_directories(picture_ui_test PRIVATE src)
target_compile_options(picture_ui_test PRIVATE /W4 /WX /utf-8 /permissive-)
target_link_libraries(picture_ui_test PRIVATE d3d11 d3dcompiler)
add_dependencies(offline_checks picture_ui_test)
add_test(NAME picture_ui_logic COMMAND picture_ui_test --logic)
add_test(NAME picture_ui COMMAND picture_ui_test)
add_test(NAME picture_ui_sigs COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_SOURCE_DIR}/tests/picture_ui_native_audit.py" "${EDF6_NATIVE_DLL}")
add_test(NAME picture_ui_replay COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_SOURCE_DIR}/tests/picture_ui_native_audit.py"
    "${EDF6_NATIVE_DLL}" --replay "$<TARGET_FILE:picture_ui_test>")
set_tests_properties(picture_ui picture_ui_sigs picture_ui_replay PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 45)

add_test(NAME edf41_npc_visual_contract COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/edf41_npc_visual_contract_test.py")
add_test(NAME edf41_object_camera_contract COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/edf41_object_camera_contract_test.py")
add_test(NAME edf41_npc_climb COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/edf41_npc_climb_test.py")
add_test(NAME edf41_npc_gesture COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/edf41_npc_gesture_test.py")
add_test(NAME npc_climb_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/npc_climb_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(npc_climb_native PROPERTIES SKIP_RETURN_CODE 77)
add_executable(room_home_runtime_test EXCLUDE_FROM_ALL tests/room_home_runtime_test.cpp)
target_include_directories(room_home_runtime_test PRIVATE src common third_party/EDFModLoader)
target_link_libraries(room_home_runtime_test PRIVATE edf6common user32)
target_compile_options(room_home_runtime_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(room_home_runtime_test PRIVATE /OPT:REF)
add_dependencies(offline_checks room_home_runtime_test)
add_test(NAME room_home_runtime COMMAND room_home_runtime_test)

add_executable(room_pack_runtime_test EXCLUDE_FROM_ALL tests/room_pack_runtime_test.cpp)
target_include_directories(room_pack_runtime_test PRIVATE src common third_party/EDFModLoader)
target_link_libraries(room_pack_runtime_test PRIVATE edf6common user32)
target_compile_options(room_pack_runtime_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(room_pack_runtime_test PRIVATE /OPT:REF)
add_dependencies(offline_checks room_pack_runtime_test)
add_test(NAME room_pack_runtime COMMAND room_pack_runtime_test)
add_test(NAME room_pack_runtime_partial COMMAND room_pack_runtime_test partial)
add_test(NAME room_pack_runtime_hosting COMMAND room_pack_runtime_test hosting)
# The room's own member list and kick (src/room_native.cpp) over a room laid out as the game's.
add_executable(room_native_test EXCLUDE_FROM_ALL tests/room_native_test.cpp)
target_include_directories(room_native_test PRIVATE src common third_party/EDFModLoader)
target_link_libraries(room_native_test PRIVATE edf6common user32)
target_compile_options(room_native_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(room_native_test PRIVATE /OPT:REF)
add_dependencies(offline_checks room_native_test)
add_test(NAME room_native COMMAND room_native_test)
# The text boxes' input method (src/ime_window.h) on a window that is never shown.
add_executable(ime_window_test EXCLUDE_FROM_ALL tests/ime_window_test.cpp)
target_link_libraries(ime_window_test PRIVATE user32)
target_compile_options(ime_window_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks ime_window_test)
add_test(NAME ime_window COMMAND ime_window_test)

add_executable(npc_action_look_test EXCLUDE_FROM_ALL tests/npc_action_look_test.cpp $<TARGET_OBJECTS:test_ground_navigation>)
target_include_directories(npc_action_look_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(npc_action_look_test PRIVATE edf6common user32)
target_compile_options(npc_action_look_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(npc_action_look_test PRIVATE /OPT:REF)
add_dependencies(offline_checks npc_action_look_test)
add_test(NAME npc_action_look COMMAND npc_action_look_test)
add_test(NAME npc_action_look_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/npc_action_look_native.py")

add_test(NAME tracked_collision COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_tracked_collision.py")
# X-Morph: Defense's units (docs/notes/xmorph-port.md): the Ogre / text readers and the rig rules always, a unit from the
# packs with the game installed (the developer machine), built on the V603 with Root.cpk too.
add_test(NAME xmorph COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_xmorph.py")
add_test(NAME xm_maps COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_xm_maps.py")
# tools/terrain_check.py (the converted maps' gate): synthetic meshes always, a stock city map / an X-Morph map when there.
add_test(NAME terrain_check COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_terrain_check.py")
# glTF + map.json -> a new map (tools/map_import.py, docs/notes/map-import.md): a glTF made in the test, the whole build with the game.
add_test(NAME map_import COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_map_import.py")
add_test(NAME nvmd COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_nvmd.py")
add_test(NAME navmesh_3d COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_navmesh_3d.py")
add_test(NAME city_overlay COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_city_overlay.py")
add_test(NAME mushroom_rig COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_mushroom_rig.py")
add_test(NAME mushroom_enemy COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_mushroom_enemy.py")
add_test(NAME tide_reef COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_tide_reef.py")
# Separate the five full stock-map builds. The synthetic cases run even on CI without a game.
set(DESTRUCT_DATA_SHARDS 5)
math(EXPR _destruct_last "${DESTRUCT_DATA_SHARDS} - 1")
foreach(_shard RANGE ${_destruct_last})
    add_test(NAME destruct_data_${_shard} COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_destruct_data.py"
             --shard ${_shard}/${DESTRUCT_DATA_SHARDS})
endforeach()
# With the game: real maps underlaid and built into DESTRUCT data, each dug placement matching exactly one height field
# as the runtime's FindField does and its cover measured on that field, each field under the lowest render ground and
# each FMB told by its chunks (AttachHook). One test per map (each 1..3 min).
foreach(_map nw_kousoubld01 ig_cave01 ig_crater601 ig_heigen507)
  add_test(NAME destruct_fields_${_map} COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_destruct_fields.py"
           DugFields.test_${_map})
endforeach()
# The ported maps' Havok 2014 / 2015 collision as Havok 2020 (pylib/hkp_legacy.py, docs/re/legacy-map-collision-re.md):
# the hull cut always, the conversion and its invariant check on real files with the game (both need scipy).
add_test(NAME hkp_legacy COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_hkp_legacy.py")
add_test(NAME level_list COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_level_list.py")
add_test(NAME edf41_online COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_edf41_online.py")
# The generated vehicles' mesh merge and LODs (pylib/model_lod.py, pylib/mesh_simplify.py) on synthetic meshes.
add_test(NAME model_lod COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_model_lod.py")
# The M163 / BMPT from their War Thunder model folders (pylib/wt_tracked.py): prep rules always, the assets with the game.
# Its kinds in WT_TRACKED_SHARDS parts run side by side (EDF6_TEST_SHARD; all in one run took ~11 min).
set(WT_TRACKED_SHARDS 8)
math(EXPR _wt_last "${WT_TRACKED_SHARDS} - 1")
foreach(_shard RANGE ${_wt_last})
  add_test(NAME wt_tracked_${_shard} COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_wt_tracked.py")
  set_tests_properties(wt_tracked_${_shard} PROPERTIES ENVIRONMENT "EDF6_TEST_SHARD=${_shard}/${WT_TRACKED_SHARDS}")
endforeach()
# The fixed emplacements (pylib/emplacement_model.py, src/emplacement.cpp): registry anywhere, assets with the game.
add_test(NAME emplacement COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_emplacement.py")
# The Havok tagfile graph and its writer (pylib/hkfile.py), the SHKT / SGO binding checks (pylib/shkt_check.py): the
# portable parts always, the stock files' round trips and mutations with the game.
add_test(NAME hkfile COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_hkfile.py")
add_test(NAME shkt_check COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_shkt_check.py")
add_test(NAME hkshape COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_hkshape.py")
add_test(NAME vehicle_check COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_vehicle_check.py")
add_test(NAME model_pieces COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_model_pieces.py")
add_executable(vulcan_rotor_runtime_test EXCLUDE_FROM_ALL tests/vulcan_rotor_runtime_test.cpp)
target_include_directories(vulcan_rotor_runtime_test PRIVATE src common third_party/EDFModLoader)
target_compile_options(vulcan_rotor_runtime_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks vulcan_rotor_runtime_test)
add_test(NAME vulcan_rotor_runtime COMMAND vulcan_rotor_runtime_test)
add_test(NAME vulcan_rotor_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/vulcan_rotor_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(vulcan_rotor_native PROPERTIES SKIP_RETURN_CODE 77)

# Production-source fixtures use function sections so unrelated game entry points
# are discarded; the exercised runtime paths still execute the real implementation.
# Extra arguments after the source go to the test's command (files it reads: by path, not __FILE__, tools/cc_launcher.cpp).
function(edf6_feedback_fixture target test_name source)
    add_executable(${target} EXCLUDE_FROM_ALL ${source})
    target_include_directories(${target} PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
    target_link_libraries(${target} PRIVATE edf6common user32)
    target_compile_options(${target} PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
    target_link_options(${target} PRIVATE /OPT:REF)
    add_dependencies(offline_checks ${target})
    add_test(NAME ${test_name} COMMAND ${target} ${ARGN})
endfunction()
edf6_feedback_fixture(sub_support_net_test sub_support_net tests/sub_support_net_test.cpp)
target_sources(sub_support_net_test PRIVATE src/sub_support_net.cpp)
edf6_feedback_fixture(sub_support_dispatch_test sub_support_dispatch tests/support_dispatch_entry.cpp)
target_sources(sub_support_dispatch_test PRIVATE $<TARGET_OBJECTS:support_dispatch_fixture>)
target_compile_definitions(sub_support_dispatch_test PRIVATE EDF6_DISPATCH_SCENARIO=RunSubSupportDispatch)
edf6_feedback_fixture(submarine_support_fixture submarine_support tests/submarine_support_fixture.cpp)
edf6_feedback_fixture(carrier_laser_team_fixture carrier_laser_team tests/carrier_laser_team_fixture.cpp)
edf6_feedback_fixture(pvp_inherit_support_test pvp_inherit_support tests/pvp_inherit_support_test.cpp)
edf6_feedback_fixture(pvp_native_inherit_test pvp_native_inherit tests/pvp_native_inherit_test.cpp)
edf6_feedback_fixture(support_drone_runtime_test support_drone_runtime tests/support_drone_runtime_test.cpp)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control_legacy.cpp)

add_test(NAME tracked_collision_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/tracked_collision_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(tracked_collision_native PROPERTIES SKIP_RETURN_CODE 77)
add_executable(enemy_control_net_input_test EXCLUDE_FROM_ALL tests/enemy_control_net_input_test.cpp)
target_include_directories(enemy_control_net_input_test PRIVATE src)
target_compile_options(enemy_control_net_input_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks enemy_control_net_input_test)
add_test(NAME enemy_control_net_input COMMAND enemy_control_net_input_test)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control_native_look.cpp)
edf6_feedback_fixture(enemy_control_runtime_test enemy_control_runtime tests/enemy_control_runtime_test.cpp)
target_sources(enemy_control_runtime_test PRIVATE src/enemy_control_logic.cpp)
edf6_feedback_fixture(enemy_control_catalog_test enemy_control_catalog tests/enemy_control_catalog_test.cpp)
edf6_feedback_fixture(enemy_control_native_fixture enemy_control_native_fixture tests/enemy_control_native_fixture.cpp)
edf6_feedback_fixture(enemy_control_native_look_test enemy_control_native_look tests/enemy_control_native_look_test.cpp)
edf6_feedback_fixture(enemy_control_net_fixture enemy_control_net_runtime tests/enemy_control_net_fixture.cpp)
edf6_feedback_fixture(enemy_control_legacy_robo_test enemy_control_legacy_robo tests/enemy_control_legacy_robo_test.cpp
    "${CMAKE_SOURCE_DIR}/edf41port/objects/OBJECT/UFOROBO401.SGO")
target_sources(enemy_control_legacy_robo_test PRIVATE src/enemy_control_logic.cpp)
add_test(NAME enemy_control_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_native_audit.py" "${EDF6_NATIVE_DLL}")
add_test(NAME enemy_control_native_look_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_native_look_audit.py" "${EDF6_NATIVE_DLL}")
add_test(NAME enemy_control_source_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_source_native_audit.py" --dll "${EDF6_NATIVE_DLL}")
add_test(NAME enemy_control_catalog_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_catalog_native_audit.py" --dll "${EDF6_NATIVE_DLL}" --game "${EDF6_GAME_DIR}")
set_tests_properties(enemy_control_native_audit enemy_control_native_look_audit enemy_control_source_native enemy_control_catalog_native PROPERTIES SKIP_RETURN_CODE 77)

target_sources(EDF6VehicleCrew PRIVATE src/carrier_drone_net.cpp src/support_source.cpp src/enemy_control_native_move.cpp src/enemy_control_native_net.cpp)
edf6_feedback_fixture(carrier_drone_net_test carrier_drone_net tests/carrier_drone_net_test.cpp)
target_sources(carrier_drone_net_test PRIVATE src/carrier_drone_net.cpp)
edf6_feedback_fixture(support_source_test support_source tests/support_source_test.cpp)
# The voxel buildings online (src/voxel_net.h): a host and its guests with the real core on a net that loses, doubles and
# reorders, and on the same room. Every case: ctest --test-dir build -R ^voxel_net_
edf6_feedback_fixture(voxel_net_test voxel_net_wire tests/voxel_net_test.cpp wire)
target_sources(voxel_net_test PRIVATE src/voxel_net.cpp ${EDF6_VOXEL_CORE} src/support_protocol.cpp)
foreach(_voxel_net_case state gap closed join run bus roles)
  add_test(NAME voxel_net_${_voxel_net_case} COMMAND voxel_net_test ${_voxel_net_case})
endforeach()
foreach(_voxel_net_seed 1 2 3 4)
  add_test(NAME voxel_net_loss_${_voxel_net_seed} COMMAND voxel_net_test loss ${_voxel_net_seed})
endforeach()
# The online channels on a room of machines in one process (tests/netbus_fixture.h: 1 host + 3 guests over a stand-in for
# EDF6Coop's extension transport; docs/notes/support-network.md 「离线多端测试总线」): every case `ctest --test-dir build -R ^netbus_`.
edf6_feedback_fixture(netbus_test netbus_bus tests/netbus_test.cpp bus)
target_sources(netbus_test PRIVATE src/sub_support_net.cpp src/carrier_drone_net.cpp src/qmark_protocol.cpp src/support_protocol.cpp)
foreach(_netbus_case fault late loss link overflow baseline list)
  add_test(NAME netbus_${_netbus_case} COMMAND netbus_test ${_netbus_case})
endforeach()
edf6_feedback_fixture(edf41dragon_control_fixture edf41dragon_control tests/edf41dragon_control_fixture.cpp)
edf6_feedback_fixture(edf41mother_control_fixture edf41mother_control tests/edf41mother_control_fixture.cpp)
edf6_feedback_fixture(edf41mother401_control_fixture edf41mother401_control tests/edf41mother_control_fixture.cpp)
target_compile_definitions(edf41mother401_control_fixture PRIVATE MOTHER401_FIXTURE)

edf6_feedback_fixture(carrier_support_dispatch_test carrier_support_dispatch tests/support_dispatch_entry.cpp)
target_sources(carrier_support_dispatch_test PRIVATE $<TARGET_OBJECTS:support_dispatch_fixture>)
target_compile_definitions(carrier_support_dispatch_test PRIVATE EDF6_DISPATCH_SCENARIO=RunCarrierSupportDispatch)

target_sources(EDF6VehicleCrew PRIVATE src/pvp_controlled.cpp)
edf6_feedback_fixture(enemy_control_native_move_test enemy_control_native_move tests/enemy_control_native_move_test.cpp)
edf6_feedback_fixture(enemy_control_native_look_extra_test enemy_control_native_look_extra tests/enemy_control_native_look_extra_test.cpp)
edf6_feedback_fixture(enemy_control_native_net_fixture enemy_control_native_net_fixture tests/enemy_control_native_net_fixture.cpp)
add_test(NAME enemy_control_native_net_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_native_net_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(enemy_control_native_net_audit PROPERTIES SKIP_RETURN_CODE 77)
edf6_feedback_fixture(enemy_control_pose_protocol_test enemy_control_pose_protocol tests/enemy_control_pose_protocol_test.cpp)

edf6_feedback_fixture(enemy_control_pose_codec_test enemy_control_pose_codec tests/enemy_control_pose_codec_test.cpp)
# Guest pose timeline for the fallback classes (net-9): src/enemy_control_pose_interp.h, pure.
edf6_feedback_fixture(enemy_control_pose_interp_test enemy_control_pose_interp tests/enemy_control_pose_interp_test.cpp)

edf6_feedback_fixture(edf41hector_control_fixture edf41hector_control tests/edf41hector_control_fixture.cpp)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control_deiroi.cpp src/enemy_control_humanoid.cpp src/enemy_control_native_look_extra.cpp src/enemy_control_native_pose.cpp src/enemy_control_weapon_aim.cpp)
target_sources(enemy_control_native_look_test PRIVATE src/enemy_control_native_look_extra.cpp)
edf6_feedback_fixture(enemy_control_deiroi_test enemy_control_deiroi tests/enemy_control_deiroi_test.cpp)
edf6_feedback_fixture(enemy_control_humanoid_test enemy_control_humanoid tests/enemy_control_humanoid_test.cpp)
add_test(NAME enemy_control_native_look_extra_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_native_look_extra_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(enemy_control_native_look_extra_audit PROPERTIES SKIP_RETURN_CODE 77)
edf6_feedback_fixture(enemy_hud_layout_test enemy_hud_layout tests/enemy_hud_layout_test.cpp)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control_radar.cpp src/enemy_control_target.cpp src/enemy_control_action_native.cpp src/enemy_control_pvp_native.cpp src/enemy_control_pvp_spawn_native.cpp src/pvp_controlled_spawn.cpp)
edf6_feedback_fixture(enemy_control_radar_native_fixture enemy_control_radar_native tests/enemy_control_radar_native_fixture.cpp)
add_test(NAME enemy_control_radar_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_radar_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(enemy_control_radar_audit PROPERTIES SKIP_RETURN_CODE 77)
edf6_feedback_fixture(enemy_control_action_protocol_test enemy_control_action_protocol tests/enemy_control_action_protocol_test.cpp)
edf6_feedback_fixture(enemy_control_action_native_test enemy_control_action_native tests/enemy_control_action_native_test.cpp)
add_test(NAME enemy_control_action_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_action_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(enemy_control_action_native_audit PROPERTIES SKIP_RETURN_CODE 77)
edf6_feedback_fixture(enemy_control_native_pose_test enemy_control_native_pose tests/enemy_control_native_pose_test.cpp)
add_test(NAME enemy_control_native_pose_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_native_pose_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(enemy_control_native_pose_audit PROPERTIES SKIP_RETURN_CODE 77)
edf6_feedback_fixture(pvp_controlled_fixture pvp_controlled tests/pvp_controlled_fixture.cpp)
edf6_feedback_fixture(enemy_control_pvp_tree_test enemy_control_pvp_tree tests/enemy_control_pvp_tree_test.cpp)
edf6_feedback_fixture(enemy_control_pvp_native_test enemy_control_pvp_native tests/enemy_control_pvp_native_test.cpp)

edf6_feedback_fixture(enemy_control_target_fixture enemy_control_target tests/enemy_control_target_fixture.cpp)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control_deiroi_net.cpp src/enemy_control_pvp_boss.cpp src/enemy_control_pvp_transport.cpp src/enemy_control_timeship.cpp src/enemy_control_timeship_pods.cpp src/enemy_control_walking_guns.cpp src/enemy_control_walking.cpp)
edf6_feedback_fixture(enemy_control_deiroi_net_test enemy_control_deiroi_net tests/enemy_control_deiroi_net_test.cpp)
edf6_feedback_fixture(enemy_control_deiroi_net_codec_test enemy_control_deiroi_net_codec tests/enemy_control_deiroi_net_codec_test.cpp)
edf6_feedback_fixture(enemy_control_pvp_boss_test enemy_control_pvp_boss tests/enemy_control_pvp_boss_test.cpp)
edf6_feedback_fixture(enemy_control_pvp_transport_test enemy_control_pvp_transport tests/enemy_control_pvp_transport_test.cpp)
edf6_feedback_fixture(enemy_control_timeship_test enemy_control_timeship tests/enemy_control_timeship_test.cpp)
edf6_feedback_fixture(enemy_control_timeship_pods_test enemy_control_timeship_pods tests/enemy_control_timeship_pods_test.cpp)
edf6_feedback_fixture(enemy_control_walking_test enemy_control_walking tests/enemy_control_walking_test.cpp)
edf6_feedback_fixture(enemy_control_walking_guns_test enemy_control_walking_guns tests/enemy_control_walking_guns_test.cpp)
edf6_feedback_fixture(enemy_control_weapon_aim_test enemy_control_weapon_aim tests/enemy_control_weapon_aim_test.cpp)
add_test(NAME enemy_control_deiroi_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_deiroi_native_audit.py" --dll "${EDF6_NATIVE_DLL}" --game "${EDF6_GAME_DIR}")
set_tests_properties(enemy_control_deiroi_native_audit PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME enemy_control_timeship_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_timeship_native_audit.py" --dll "${EDF6_NATIVE_DLL}" --game "${EDF6_GAME_DIR}")
set_tests_properties(enemy_control_timeship_native_audit PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME enemy_control_walking_guns_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_walking_guns_native_audit.py" --dll "${EDF6_NATIVE_DLL}" --game "${EDF6_GAME_DIR}")
set_tests_properties(enemy_control_walking_guns_native_audit PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME enemy_control_walking_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_walking_native_audit.py" --dll "${EDF6_NATIVE_DLL}" --game "${EDF6_GAME_DIR}")
set_tests_properties(enemy_control_walking_native_audit PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME enemy_control_deiroi_net_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_deiroi_net_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(enemy_control_deiroi_net_native_audit PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME enemy_control_native_move_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_native_move_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(enemy_control_native_move_audit PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME enemy_control_timeship_pods_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_timeship_pods_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(enemy_control_timeship_pods_audit PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME enemy_control_weapon_aim_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_weapon_aim_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(enemy_control_weapon_aim_native_audit PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME enemy_control_target_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_target_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(enemy_control_target_native_audit PROPERTIES SKIP_RETURN_CODE 77)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control_command_actions.cpp)
edf6_feedback_fixture(enemy_control_command_actions_test enemy_control_command_actions tests/enemy_control_command_actions_test.cpp)
add_test(NAME enemy_control_command_actions_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_command_actions_native_audit.py" --dll "${EDF6_NATIVE_DLL}" --game "${EDF6_GAME_DIR}")
set_tests_properties(enemy_control_command_actions_native_audit PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME enemy_control_command_boss_carrier_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_command_boss_carrier_native_audit.py" --dll "${EDF6_NATIVE_DLL}")
set_tests_properties(enemy_control_command_boss_carrier_native_audit PROPERTIES SKIP_RETURN_CODE 77)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control_pvp_berserker.cpp)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control_timeship_pods_net.cpp)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control_timeship_pods_script.cpp)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control_timeship_script.cpp)

# E516's part events by name (docs/re/greyboss-parts-re.md): the lookup over a synthetic parts map, the call sites
# offline; greyboss_parts_native checks them and the stock miss path on a real EDF.dll.
target_sources(EDF6VehicleCrew PRIVATE src/greyboss_parts.cpp)
edf6_feedback_fixture(greyboss_parts_test greyboss_parts tests/greyboss_parts_test.cpp)
add_test(NAME greyboss_parts_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/greyboss_parts_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(greyboss_parts_native PROPERTIES SKIP_RETURN_CODE 77)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control_walking_net.cpp)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control_gun_factory.cpp)

edf6_feedback_fixture(enemy_control_pvp_berserker_test enemy_control_pvp_berserker tests/enemy_control_pvp_berserker_test.cpp)

edf6_feedback_fixture(enemy_control_pvp_boss_core_test enemy_control_pvp_boss_core tests/enemy_control_pvp_boss_core_test.cpp)

edf6_feedback_fixture(pvp_controlled_spawn_native_test pvp_controlled_spawn_native tests/pvp_controlled_spawn_native_test.cpp)

edf6_feedback_fixture(enemy_control_timeship_pods_net_test enemy_control_timeship_pods_net tests/enemy_control_timeship_pods_net_test.cpp)

edf6_feedback_fixture(enemy_control_timeship_script_test enemy_control_timeship_script tests/enemy_control_timeship_script_test.cpp)

edf6_feedback_fixture(carrier_drone_transaction_test carrier_drone_transaction tests/carrier_drone_transaction_test.cpp)

edf6_feedback_fixture(enemy_control_pvp_transport_core_test enemy_control_pvp_transport_core tests/enemy_control_pvp_transport_test.cpp)
target_compile_definitions(enemy_control_pvp_transport_core_test PRIVATE EDF_TRANSPORT_REAL_CORE=1)

add_test(NAME enemy_control_pvp_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_pvp_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(enemy_control_pvp_native_audit PROPERTIES SKIP_RETURN_CODE 77)

add_test(NAME enemy_control_timeship_pods_net_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_timeship_pods_net_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(enemy_control_timeship_pods_net_audit PROPERTIES SKIP_RETURN_CODE 77)

edf6_feedback_fixture(enemy_control_gun_factory_test enemy_control_gun_factory tests/enemy_control_gun_factory_test.cpp)

add_test(NAME enemy_control_gun_factory_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_gun_factory_native_audit.py" --dll "${EDF6_NATIVE_DLL}")
set_tests_properties(enemy_control_gun_factory_native_audit PROPERTIES SKIP_RETURN_CODE 77)

target_sources(carrier_drone_transaction_test PRIVATE src/jet_carrier.cpp)

# The doll drones' dolls: which one (src/doll_logic.h) and the plugin's dolls' lines (src/doll_voice.cpp).
target_sources(EDF6VehicleCrew PRIVATE src/doll_voice.cpp)
add_executable(doll_logic_test tests/doll_logic_test.cpp)
target_compile_options(doll_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME doll_logic COMMAND doll_logic_test)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control_boss_gun_net.cpp)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control_merman_net.cpp)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control_monster_net.cpp)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control_projectile_native.cpp)

edf6_feedback_fixture(enemy_control_boss_gun_net_test enemy_control_boss_gun_net tests/enemy_control_boss_gun_net_test.cpp)

edf6_feedback_fixture(enemy_control_boss_gun_projectile_test enemy_control_boss_gun_projectile tests/enemy_control_boss_gun_projectile_test.cpp)

edf6_feedback_fixture(enemy_control_merman_net_test enemy_control_merman_net tests/enemy_control_merman_net_test.cpp)

edf6_feedback_fixture(enemy_control_monster_definition_test enemy_control_monster_definition tests/enemy_control_monster_definition_test.cpp)

edf6_feedback_fixture(enemy_control_monster_net_codec_test enemy_control_monster_net_codec tests/enemy_control_monster_net_codec_test.cpp)

edf6_feedback_fixture(enemy_control_monster_net_test enemy_control_monster_net tests/enemy_control_monster_net_test.cpp)

edf6_feedback_fixture(enemy_control_projectile_native_test enemy_control_projectile_native tests/enemy_control_projectile_native_test.cpp)

add_test(NAME enemy_control_boss_gun_net_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_boss_gun_net_native_audit.py" --dll "${EDF6_NATIVE_DLL}")
set_tests_properties(enemy_control_boss_gun_net_native_audit PROPERTIES SKIP_RETURN_CODE 77)

add_test(NAME enemy_control_merman_net_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_merman_net_native_audit.py" --dll "${EDF6_NATIVE_DLL}")
set_tests_properties(enemy_control_merman_net_native_audit PROPERTIES SKIP_RETURN_CODE 77)

add_test(NAME enemy_control_monster_net_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_monster_net_native_audit.py" --dll "${EDF6_NATIVE_DLL}" --game "${EDF6_GAME_DIR}")
set_tests_properties(enemy_control_monster_net_native_audit PROPERTIES SKIP_RETURN_CODE 77)

add_test(NAME enemy_control_projectile_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_projectile_native_audit.py" --dll "${EDF6_NATIVE_DLL}" --game "${EDF6_GAME_DIR}")
set_tests_properties(enemy_control_projectile_native_audit PROPERTIES SKIP_RETURN_CODE 77)

edf6_feedback_fixture(enemy_control_pvp_berserker_core_test enemy_control_pvp_berserker_core tests/enemy_control_pvp_berserker_core_test.cpp)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control_walking_parts.cpp)

edf6_feedback_fixture(enemy_control_walking_net_test enemy_control_walking_net tests/enemy_control_walking_net_test.cpp)

edf6_feedback_fixture(enemy_control_walking_parts_test enemy_control_walking_parts tests/enemy_control_walking_parts_test.cpp)

add_test(NAME enemy_control_walking_parts_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_walking_parts_native_audit.py" --dll "${EDF6_NATIVE_DLL}" --game "${EDF6_GAME_DIR}")
set_tests_properties(enemy_control_walking_parts_native_audit PROPERTIES SKIP_RETURN_CODE 77)

add_test(NAME online_gate_bridge_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" online_gate_bridge_guard)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control_deiroi_entity_aim.cpp)

edf6_feedback_fixture(enemy_control_deiroi_entity_aim_test enemy_control_deiroi_entity_aim tests/enemy_control_deiroi_entity_aim_test.cpp)

add_test(NAME enemy_control_deiroi_entity_aim_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_deiroi_entity_aim_native_audit.py" --dll "${EDF6_NATIVE_DLL}" --game "${EDF6_GAME_DIR}")
set_tests_properties(enemy_control_deiroi_entity_aim_native_audit PROPERTIES SKIP_RETURN_CODE 77)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control_capacity.cpp)

target_sources(EDF6VehicleCrew PRIVATE src/enemy_control_unit_guide.cpp)

target_sources(EDF6VehicleCrew PRIVATE src/pvp_controlled_ported_spawn.cpp)

target_sources(EDF6VehicleCrew PRIVATE src/pvp_controlled_npc.cpp)

edf6_feedback_fixture(enemy_control_capacity_test enemy_control_capacity tests/enemy_control_capacity_test.cpp)

edf6_feedback_fixture(enemy_control_unit_guide_test enemy_control_unit_guide tests/enemy_control_unit_guide_test.cpp)

add_test(NAME enemy_control_unit_guide_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_unit_guide_native_audit.py" --dll "${EDF6_NATIVE_DLL}" --game "${EDF6_GAME_DIR}")
set_tests_properties(enemy_control_unit_guide_native_audit PROPERTIES SKIP_RETURN_CODE 77)

add_test(NAME enemy_control_walking_net_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/enemy_control_walking_net_native_audit.py" --dll "${EDF6_NATIVE_DLL}" --game "${EDF6_GAME_DIR}")
set_tests_properties(enemy_control_walking_net_native_audit PROPERTIES SKIP_RETURN_CODE 77)

add_test(NAME enemy_control_ported_spawn_profiles COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_enemy_control_ported_spawn_profiles.py")

edf6_feedback_fixture(pvp_controlled_npc_test pvp_controlled_npc tests/pvp_controlled_npc_test.cpp)

edf6_feedback_fixture(pvp_controlled_ported_spawn_test pvp_controlled_ported_spawn tests/pvp_controlled_ported_spawn_test.cpp)

edf6_feedback_fixture(pvp_native_live_emitters_test pvp_native_live_emitters tests/pvp_native_live_emitters_test.cpp)

add_test(NAME pvp_controlled_npc_native_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/pvp_controlled_npc_native_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(pvp_controlled_npc_native_audit PROPERTIES SKIP_RETURN_CODE 77)

add_test(NAME pvp_native_live_emitters_audit COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/pvp_native_live_emitters_audit.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(pvp_native_live_emitters_audit PROPERTIES SKIP_RETURN_CODE 77)

# Source-derived producer payloads are regenerated by the real production fixtures.
# Every replay uses this build directory, so a clean checkout needs no tmp snapshot.
add_executable(enemy_control_provider_trace_test EXCLUDE_FROM_ALL tests/enemy_control_provider_trace_test.cpp)
target_include_directories(enemy_control_provider_trace_test PRIVATE src)
target_compile_options(enemy_control_provider_trace_test PRIVATE /W4 /WX /utf-8 /permissive- /Gy)
target_link_options(enemy_control_provider_trace_test PRIVATE /OPT:REF)
add_dependencies(offline_checks enemy_control_provider_trace_test)
add_dependencies(enemy_control_provider_trace_test enemy_control_boss_gun_projectile_test enemy_control_monster_net_test enemy_control_merman_net_test enemy_control_walking_net_test enemy_control_deiroi_net_test)
set(EDF6_PROVIDER_TRACES "${CMAKE_CURRENT_BINARY_DIR}/provider-traces")
file(MAKE_DIRECTORY "${EDF6_PROVIDER_TRACES}")
add_test(NAME enemy_control_export_boss COMMAND $<TARGET_FILE:enemy_control_boss_gun_projectile_test> --dump-trace "${EDF6_PROVIDER_TRACES}/boss.jsonl")
add_test(NAME enemy_control_export_monster COMMAND $<TARGET_FILE:enemy_control_monster_net_test> --dump-trace "${EDF6_PROVIDER_TRACES}/monster.jsonl")
add_test(NAME enemy_control_export_merman COMMAND $<TARGET_FILE:enemy_control_merman_net_test> --dump-trace "${EDF6_PROVIDER_TRACES}/merman.jsonl")
add_test(NAME enemy_control_export_walking COMMAND $<TARGET_FILE:enemy_control_walking_net_test> --dump-trace "${EDF6_PROVIDER_TRACES}/walking.jsonl" --trace-assets "${CMAKE_SOURCE_DIR}/tests/data/walking-net-trace-assets.tsv")
set(EDF6_PROVIDER_EXPORT_TESTS enemy_control_export_boss enemy_control_export_monster enemy_control_export_merman enemy_control_export_walking)
foreach(rate 30 60 144)
    add_test(NAME enemy_control_export_deiroi_${rate} COMMAND $<TARGET_FILE:enemy_control_deiroi_net_test> --dump-trace "${EDF6_PROVIDER_TRACES}/deiroi-${rate}.trace" ${rate} "${CMAKE_SOURCE_DIR}/tests/data/deiroi-xl-native-trace.json")
    list(APPEND EDF6_PROVIDER_EXPORT_TESTS enemy_control_export_deiroi_${rate})
endforeach()
set_tests_properties(${EDF6_PROVIDER_EXPORT_TESTS} PROPERTIES FIXTURES_SETUP ec_provider_sources)
add_test(NAME enemy_control_trace_pack COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/enemy_control_trace_pack.py"
    "${EDF6_PROVIDER_TRACES}/boss.jsonl" "${EDF6_PROVIDER_TRACES}/monster.jsonl" "${EDF6_PROVIDER_TRACES}/merman.jsonl" "${EDF6_PROVIDER_TRACES}/walking.jsonl"
    "${EDF6_PROVIDER_TRACES}/deiroi-30.trace" "${EDF6_PROVIDER_TRACES}/deiroi-60.trace" "${EDF6_PROVIDER_TRACES}/deiroi-144.trace" -o "${EDF6_PROVIDER_TRACES}/actual.dat")
set_tests_properties(enemy_control_trace_pack PROPERTIES FIXTURES_REQUIRED ec_provider_sources FIXTURES_SETUP ec_provider_packed)
foreach(rtt 250 600)
    foreach(background 0 32 64)
        add_test(NAME enemy_control_provider_trace_rtt${rtt}_bg${background} COMMAND $<TARGET_FILE:enemy_control_provider_trace_test> --rtt-ms ${rtt} --background-kib ${background} "${EDF6_PROVIDER_TRACES}/actual.dat")
        set_tests_properties(enemy_control_provider_trace_rtt${rtt}_bg${background} PROPERTIES FIXTURES_REQUIRED ec_provider_packed TIMEOUT 300)
    endforeach()
endforeach()

# The vehicles' guns heard (src/vehsound.cpp, the production source with the game's readers and voices replaced): a 403's
# rail gun reported once a shot (Debug's report_rail), its stock FireSe held and given back; no game needed.
add_executable(vehsound_gun_test EXCLUDE_FROM_ALL tests/vehsound_gun_test.cpp)
target_include_directories(vehsound_gun_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(vehsound_gun_test PRIVATE edf6common user32)
target_compile_options(vehsound_gun_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks vehsound_gun_test)
add_test(NAME vehsound_gun COMMAND vehsound_gun_test)

# The offline replay of the vehicles' sounds (docs/notes/trace-replay.md): a recording made in the game (src/trace_rec.cpp, ini
# TraceFile) played back through src/vehsound.cpp as built. vehsound_trace_fixture records a 403 made in memory through
# the same recorder, the replay plays it back in another process: the recorder and the replay checked with each other.
add_executable(vehsound_replay_test EXCLUDE_FROM_ALL tests/vehsound_replay_test.cpp)
target_include_directories(vehsound_replay_test PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(vehsound_replay_test PRIVATE edf6common user32)
target_compile_options(vehsound_replay_test PRIVATE /W4 /WX /utf-8 /permissive-)
target_compile_definitions(vehsound_replay_test PRIVATE "EDF6_TRACE_SOURCES=\"${EDF6_TRACE_SOURCES}\"")
add_dependencies(offline_checks vehsound_replay_test)
add_executable(vehsound_trace_fixture EXCLUDE_FROM_ALL tests/vehsound_trace_fixture.cpp)
target_include_directories(vehsound_trace_fixture PRIVATE src common third_party/EDFModLoader "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(vehsound_trace_fixture PRIVATE edf6common user32)
target_compile_options(vehsound_trace_fixture PRIVATE /W4 /WX /utf-8 /permissive-)
target_compile_definitions(vehsound_trace_fixture PRIVATE "EDF6_TRACE_SOURCES=\"${EDF6_TRACE_SOURCES}\"")
add_dependencies(vehsound_trace_fixture edf6_build_id)
add_dependencies(offline_checks vehsound_trace_fixture)
add_test(NAME vehsound_trace_record COMMAND vehsound_trace_fixture "${CMAKE_CURRENT_BINARY_DIR}/vehsound-fixture.trc")
set_tests_properties(vehsound_trace_record PROPERTIES FIXTURES_SETUP vehsound_trace)
add_test(NAME vehsound_trace_replay COMMAND vehsound_replay_test "${CMAKE_CURRENT_BINARY_DIR}/vehsound-fixture.trc"
    --at-least note.report_rail=5 --at-least once=10)
set_tests_properties(vehsound_trace_replay PROPERTIES FIXTURES_REQUIRED vehsound_trace)

# The BMPT's twin barrels in turn (src/twin_cadence.h; docs/feedback/feedback-2026-10-21-bmpt-fire.md): the pure cadence against a
# model of the native cooldown, and its EDF.dll fields (the shot's FireInterval -> cooldown, the update's countdown).
add_executable(twin_cadence_test EXCLUDE_FROM_ALL tests/twin_cadence_test.cpp)
target_include_directories(twin_cadence_test PRIVATE src)
target_compile_options(twin_cadence_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks twin_cadence_test)
add_test(NAME twin_cadence COMMAND twin_cadence_test)

# Handoff freshness by the scene step, not the wall clock (src/step_fresh.h; docs/notes/step-freshness.md).
add_executable(step_fresh_test EXCLUDE_FROM_ALL tests/step_fresh_test.cpp)
target_include_directories(step_fresh_test PRIVATE src)
target_compile_options(step_fresh_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks step_fresh_test)
add_test(NAME step_fresh COMMAND step_fresh_test)
add_test(NAME twin_cadence_native COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/twin_cadence_native.py" "${EDF6_NATIVE_DLL}")
set_tests_properties(twin_cadence_native PROPERTIES SKIP_RETURN_CODE 77)
# Each BMPT barrel's own recoil on its own shot (src/barrel_recoil.h), the production source with the game's readers replaced.
add_executable(barrel_recoil_test EXCLUDE_FROM_ALL tests/barrel_recoil_test.cpp)
target_include_directories(barrel_recoil_test PRIVATE src common third_party/EDFModLoader)
target_link_libraries(barrel_recoil_test PRIVATE edf6common user32)
target_compile_options(barrel_recoil_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks barrel_recoil_test)
add_test(NAME barrel_recoil COMMAND barrel_recoil_test)
# Isolated window inputs and reverse projection handoff; no runtime hooks.
add_executable(picture_draw_inputs_test EXCLUDE_FROM_ALL tests/picture_draw_inputs_test.cpp)
target_include_directories(picture_draw_inputs_test PRIVATE src)
target_compile_options(picture_draw_inputs_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks picture_draw_inputs_test)
add_test(NAME picture_draw_inputs COMMAND picture_draw_inputs_test)
# This checks regressions only. Existing reads and writes are explicit in tests/picture_reads_pending.tsv.
add_test(NAME picture_reads_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" picture_reads_guard)
# The firing shake of the player's picture by calibre (src/gun_shake.h, src/gun_shake.cpp), the game's readers replaced.
add_executable(gun_shake_test EXCLUDE_FROM_ALL tests/gun_shake_test.cpp)
target_include_directories(gun_shake_test PRIVATE src common third_party/EDFModLoader)
target_compile_options(gun_shake_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks gun_shake_test)
add_test(NAME gun_shake COMMAND gun_shake_test)
set_tests_properties(gun_shake PROPERTIES TIMEOUT 60)
# The aura trucks' pure rules (src/aura_logic.h): selection, one kind never stacked, the repair / ammo steps, the AFAU wire.
add_executable(aura_logic_test EXCLUDE_FROM_ALL tests/aura_logic_test.cpp)
target_compile_options(aura_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks aura_logic_test)
add_test(NAME aura_logic COMMAND aura_logic_test)
# NANWATCH's pure rules (src/nan_watch_logic.h): the first non-finite sample of a channel is reported once, the track table.
add_executable(nan_watch_test EXCLUDE_FROM_ALL tests/nan_watch_test.cpp)
target_include_directories(nan_watch_test PRIVATE src)
target_compile_options(nan_watch_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks nan_watch_test)
add_test(NAME nan_watch COMMAND nan_watch_test "${EDF6_NATIVE_DLL}")
# The Cling ground hits (src/cling_hit_logic.h): a hit with a non-finite point or normal is none; the collector slot and
# the stock layout it relies on, on the real EDF.dll.
add_executable(cling_hit_test EXCLUDE_FROM_ALL tests/cling_hit_test.cpp)
target_include_directories(cling_hit_test PRIVATE src)
target_compile_options(cling_hit_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks cling_hit_test)
add_test(NAME cling_hit COMMAND cling_hit_test "${EDF6_NATIVE_DLL}")
# The exhaust plume's physics (src/plume_logic.h, src/plume_material.h): the free jet, the impact, the materials, the throttles.
add_executable(plume_logic_test EXCLUDE_FROM_ALL tests/plume_logic_test.cpp)
target_compile_options(plume_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks plume_logic_test)
add_test(NAME plume_logic COMMAND plume_logic_test)
# The blast wave's physics (src/blast_physics_logic.h): Kinney-Graham, Friedlander, Rankine-Hugoniot, P-I, the push.
add_executable(blast_physics_logic_test EXCLUDE_FROM_ALL tests/blast_physics_logic_test.cpp)
target_compile_options(blast_physics_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks blast_physics_logic_test)
add_test(NAME blast_physics_logic COMMAND blast_physics_logic_test)
# The blast wave over the real ground (src/blast_propagation_logic.h): rays, Mach stems, echoes, diffraction.
add_executable(blast_propagation_logic_test EXCLUDE_FROM_ALL tests/blast_propagation_logic_test.cpp)
target_compile_options(blast_propagation_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks blast_propagation_logic_test)
add_test(NAME blast_propagation_logic COMMAND blast_propagation_logic_test)
# The blast's fragments (src/blast_fragments_logic.h): zone tables, Gurney, Mott, the moving round, v50, the draw.
add_executable(blast_fragments_logic_test EXCLUDE_FROM_ALL tests/blast_fragments_logic_test.cpp)
target_compile_options(blast_fragments_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks blast_fragments_logic_test)
add_test(NAME blast_fragments_logic COMMAND blast_fragments_logic_test)
# Ammunition ballistics, penetration, spalling, fuze modes and 'AMFZ' wire sync (src/ammo_logic.h, src/ammo_net.h).
add_executable(ammo_logic_test EXCLUDE_FROM_ALL tests/ammo_logic_test.cpp)
target_include_directories(ammo_logic_test PRIVATE src)
target_compile_options(ammo_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks ammo_logic_test)
add_test(NAME ammo_logic COMMAND ammo_logic_test)
# Pump-action tube shotgun shell-by-shell interruptible reload (src/pump_reload_logic.h).
add_executable(pump_reload_test EXCLUDE_FROM_ALL tests/pump_reload_test.cpp)
target_include_directories(pump_reload_test PRIVATE src)
target_compile_options(pump_reload_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks pump_reload_test)
add_test(NAME pump_reload COMMAND pump_reload_test)
# The explosion model's crater, ejecta, fireball, thermal and building parts (src/blast_effects_logic.h).
add_executable(blast_effects_logic_test EXCLUDE_FROM_ALL tests/blast_effects_logic_test.cpp)
target_include_directories(blast_effects_logic_test PRIVATE src)
target_compile_options(blast_effects_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks blast_effects_logic_test)
add_test(NAME blast_effects_logic COMMAND blast_effects_logic_test)
# The explosion's travel as shown and heard (src/blast_present_logic.h): the front, the ring, the shake, the muffling.
add_executable(blast_present_logic_test EXCLUDE_FROM_ALL tests/blast_present_logic_test.cpp)
target_compile_options(blast_present_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks blast_present_logic_test)
add_test(NAME blast_present_logic COMMAND blast_present_logic_test)
# The vehicle shields (src/vehicle_shield.cpp; the rules src/vehicle_shield_logic.h; docs/plans/feature-vehicle-shield.md).
add_executable(vehicle_shield_logic_test EXCLUDE_FROM_ALL tests/vehicle_shield_logic_test.cpp)
target_compile_options(vehicle_shield_logic_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks vehicle_shield_logic_test)
add_test(NAME vehicle_shield_logic COMMAND vehicle_shield_logic_test)
# The heli / jet mission phases (src/heli_logic.h, src/jet_logic.h; design-review-1126 step 8): transition tables, illegal
# transitions rejected, Derive() over every bool combination the old code made, old-vs-new random sequences.
foreach(t heli_phase_test jet_phase_test)
  add_executable(${t} EXCLUDE_FROM_ALL tests/${t}.cpp)
  target_compile_options(${t} PRIVATE /W4 /WX /utf-8 /permissive-)
  add_dependencies(offline_checks ${t})
endforeach()
add_test(NAME heli_phase COMMAND heli_phase_test)
add_test(NAME jet_phase COMMAND jet_phase_test)
# The aura trucks' registries (tools/make_aura_vehicles.py, calls, vcobjects, cockpits, ledger, installer, range) and,
# where the game is, their built models (each its marker under body).
add_test(NAME aura_vehicles_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/aura_vehicles_guard.py")

# Last, over every test above: one BLAS thread a test process. ctest runs -j N of them side by side and numpy's OpenBLAS
# otherwise starts a thread per core in each (busy-waiting between calls): N processes x every core oversubscribed.
# And the installer's messages in Chinese (pylib/i18n.py EDF6_LANG) whatever the machine's display language: CI's
# windows-latest is English, and the tests compare the Chinese words (tools/selftest.py installer_speaks_english: English).
# And one store of the game-derived builds for every test process (pylib/derivedcache.py EDF6_DERIVED_CACHE): each test
# built the same tracked vehicles from Root.cpk again (tools/selftest.py gives its workers the same folder).
# One folder for the whole machine, not one a build dir: every worktree's tests read the others' entries (the key holds
# the generator's sources and the inputs, so a hit is always this tree's own value; pylib/derivedcache.py shared_folder
# is the same path). -DEDF6_DERIVED_CACHE_DIR=... overrides.
if(DEFINED ENV{LOCALAPPDATA})
  set(_derived_default "$ENV{LOCALAPPDATA}/edf6-all-forces/derived-cache")
else()
  set(_derived_default "$ENV{HOME}/edf6-all-forces/derived-cache")
endif()
set(EDF6_DERIVED_CACHE_DIR "${_derived_default}" CACHE PATH "The tests' shared store of game-derived builds")
get_property(_all_tests DIRECTORY PROPERTY TESTS)
foreach(_test IN LISTS _all_tests)
  get_test_property(${_test} ENVIRONMENT _env)
  if(NOT _env)
    set(_env)
  endif()
  list(APPEND _env OPENBLAS_NUM_THREADS=1 OMP_NUM_THREADS=1 MKL_NUM_THREADS=1 EDF6_LANG=zh
       "EDF6_DERIVED_CACHE=${EDF6_DERIVED_CACHE_DIR}"
       # the installer's per-map memo (pylib/mapcache.py): the tests' installs keep theirs apart from the user's
       "EDF6_INSTALL_CACHE=${EDF6_DERIVED_CACHE_DIR}/../install-cache-tests")
  set_tests_properties(${_test} PROPERTIES ENVIRONMENT "${_env}")
endforeach()

# The firing modules' tests link HOLD FIRE's table as it is (src/unit_hold_fire.cpp; mapcmd.h UnitHoldsFire).
foreach(check IN ITEMS map_command_runtime_check map_command_identity_test heli_command_test heli_player_input_test
        support_infantry_route_test npc_core_check npc_gunners_online_test real_npc_crew_test npc_driver_payload_test
        npc_action_look_test command_native_dispatch_test)
    target_sources(${check} PRIVATE $<TARGET_OBJECTS:test_unit_hold_fire>)
endforeach()

# The Rune Blade's effects (src/runeblade_fx*.h): the run-time glue, and the looks' offline test.
target_sources(EDF6VehicleCrew PRIVATE src/runeblade_fx.cpp)
add_executable(runeblade_fx_test tests/runeblade_fx_test.cpp)
target_include_directories(runeblade_fx_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(runeblade_fx_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME runeblade_fx COMMAND runeblade_fx_test)
# Every rune disc's line in src/ within gpufx_shapes.h kRuneLineMost (the pattern still reads on a small circle).
add_test(NAME rune_line_guard COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/rune_line_guard.py")
# The RuneBlade's plugin-flown projectiles (src/runeblade_proj*.h): R3's homing bolts, M3's ring's looks and cuts, ZWRM v3 seek.
target_sources(EDF6VehicleCrew PRIVATE src/runeblade_proj.cpp)
add_executable(runeblade_proj_test tests/runeblade_proj_test.cpp)
target_include_directories(runeblade_proj_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(runeblade_proj_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME runeblade_proj COMMAND runeblade_proj_test)
# The doll drone's new dolls (tools/make_dolls.py, pylib/doll_model.py): the plugin's dolls and voices, the install's
# registration; with Root.cpk and the model pack, every doll built on the stock Ayame decoy and read back.
add_test(NAME make_dolls COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_make_dolls.py")

add_executable(mech_worm_test tests/mech_worm_test.cpp)
target_include_directories(mech_worm_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(mech_worm_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_test(NAME mech_worm COMMAND mech_worm_test)
add_dependencies(offline_checks mech_worm_test)

add_subdirectory(src/d3d_calls)
target_sources(EDF6VehicleCrew PRIVATE src/d3d_calls/record.cpp src/d3d_calls/record_format.cpp)
target_link_libraries(EDF6VehicleCrew PRIVATE edf6d3dcalls)
add_executable(d3d_calls_record_test EXCLUDE_FROM_ALL tests/d3d_calls_record_test.cpp src/d3d_calls/record_format.cpp)
target_link_libraries(d3d_calls_record_test PRIVATE advapi32)
add_executable(d3d_calls_test EXCLUDE_FROM_ALL tests/d3d_calls_test.cpp)
add_executable(d3d_calls_bench EXCLUDE_FROM_ALL tools/d3d_calls_bench.cpp)
foreach(target IN ITEMS d3d_calls_test d3d_calls_record_test d3d_calls_bench)
    target_include_directories(${target} PRIVATE src)
    target_link_libraries(${target} PRIVATE edf6d3dcalls_dyn d3d11 dxguid)
    target_compile_options(${target} PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
    # Function ranges must refer to the bodies, even in Debug builds.
    target_link_options(${target} PRIVATE /INCREMENTAL:NO)
endforeach()
add_dependencies(offline_checks d3d_calls_test d3d_calls_record_test)
add_test(NAME d3d_calls COMMAND d3d_calls_test)
add_test(NAME d3d_calls_record COMMAND d3d_calls_record_test)
set_tests_properties(d3d_calls d3d_calls_record PROPERTIES TIMEOUT 170)

# Feedback from inside the game (src/feedback.h, docs/manual/feedback.md): the box over the game's picture, the log pack
# (miniz's deflate only, third_party/miniz) and the upload on its own thread.
enable_language(C)
add_library(edf6miniz STATIC third_party/miniz/miniz.c)
target_include_directories(edf6miniz PUBLIC third_party/miniz)
target_compile_definitions(edf6miniz PUBLIC MINIZ_NO_ARCHIVE_APIS MINIZ_NO_STDIO MINIZ_NO_TIME MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
target_compile_options(edf6miniz PRIVATE /w)
target_sources(EDF6VehicleCrew PRIVATE src/feedback.cpp src/feedback_send.cpp src/feedback_zip.cpp)
target_link_libraries(EDF6VehicleCrew PRIVATE edf6miniz winhttp)
add_executable(feedback_core_test EXCLUDE_FROM_ALL tests/feedback_core_test.cpp src/feedback_zip.cpp)
add_executable(feedback_send_test EXCLUDE_FROM_ALL tests/feedback_send_test.cpp src/feedback_send.cpp src/feedback_zip.cpp)
add_executable(feedback_box_test EXCLUDE_FROM_ALL tests/feedback_box_test.cpp)
foreach(target IN ITEMS feedback_core_test feedback_send_test feedback_box_test)
    target_include_directories(${target} PRIVATE src common "${CMAKE_BINARY_DIR}/generated")
    target_compile_options(${target} PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
endforeach()
target_link_libraries(feedback_core_test PRIVATE edf6miniz)
target_link_libraries(feedback_send_test PRIVATE edf6miniz winhttp ws2_32 windowscodecs ole32 oleaut32 advapi32)
add_dependencies(feedback_send_test edf6_build_id)
add_dependencies(offline_checks feedback_core_test feedback_send_test feedback_box_test)
add_test(NAME feedback_core COMMAND feedback_core_test)
add_test(NAME feedback_send COMMAND feedback_send_test)
add_test(NAME feedback_box COMMAND feedback_box_test)
add_test(NAME feedback_installer COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_feedback_core.py")
set_tests_properties(feedback_installer PROPERTIES ENVIRONMENT
    "PYTHONIOENCODING=utf-8;EDF6_FEEDBACK_CORE_TEST=$<TARGET_FILE:feedback_core_test>")
add_test(NAME feedback_run COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/feedback_run_test.py")
set_tests_properties(feedback_core feedback_send feedback_box feedback_installer feedback_run PROPERTIES TIMEOUT 170)

# Every test's domains as its LABELS (ctest -L <domain>; tools/check.py runs only the ones a change selects):
# generated by tools/test_domains.py --write, checked by its --check in CI and in check.py.
# The production dispatch, command and AI modules also consult the campaign in a mission.
add_library(no_campaign_fixture OBJECT EXCLUDE_FROM_ALL tests/no_campaign_fixture.cpp)
target_compile_options(no_campaign_fixture PRIVATE /W4 /WX /utf-8 /permissive-)
target_include_directories(no_campaign_fixture PRIVATE src common)
foreach(fixture IN ITEMS support_dispatch_test support_infantry_route_test support_vehicle_route_test
    map_command_runtime_check map_command_identity_test heli_player_input_test heli_command_test npc_post_test
    npc_core_check npc_gunners_online_test real_npc_crew_test npc_driver_payload_test npc_action_look_test
    sub_support_dispatch_test carrier_support_dispatch_test)
  target_sources(${fixture} PRIVATE $<TARGET_OBJECTS:no_campaign_fixture>)
endforeach()

include("${CMAKE_SOURCE_DIR}/cmake/test_labels.cmake")
