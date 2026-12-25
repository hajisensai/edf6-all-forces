// The mission load: the shader caches' key fix and the LOADTIME lines (docs/re/loadtime-re.md).
//
// The fix (ShaderCacheKeyFix=1, default): the renderer's vertex / pixel shader and input layout caches (renderer
// 0x2136FF0, entries at +0x2A20 / +0x2A40 / +0x2A60) never find most of what they made before: their keys carry stack garbage
// (0x1117AA0 / 0x1117AD0 leave dwords unwritten) and the layout's hash takes each mesh's own copy of the semantic names'
// pointers. Each miss makes a new D3D object and appends it to a vector searched front to back and never emptied, so
// every mission makes its shaders and layouts again, and each lookup walks all the copies the launch made before: the
// loads get slower one after the other. The four call sites of the two key builders are redirected to the plugin's,
// which zero the key and hash the names' text; from the application's init on (before the device exists), so every key
// in the caches is one of the plugin's. Local rendering only: nothing goes on the network.
//
// The probe (LoadTimeProbe=1, default): one LOADTIME line a stage of each mission load, from the scene's release
// (the script's FreeResourceGroup(2), mission.cpp ReleaseGroupHook) or, with none since the last load (the first
// mission, a RETRY), the player preload, to the first frame the player's soldier steps (the module tick):
//   LOADTIME mission=<row> n=<load of this launch> ms=<total> from=release|preload
//   LOADTIME stage <name> ms=   (release -> preload, the preload with the plugin's own, -> the first frame)
//   LOADTIME stage worker ext=<EXT> n= ms=   (the resource workers' loads by file kind, each its own time)
//   LOADTIME stage worker-total n= ms= wall=
//   LOADTIME slow <ms> <path>   (the five slowest)
//   LOADTIME process cpu_ms= io_read_mb= private_mb= handles=
//   LOADTIME caches vs= vs_dup= ps= ps_dup= il= il_dup= sampler= resmap= inflight= banks= bankcache= loaders= rmpa= keyfix=
//   LOADTIME first10s frames= worst= over50= over100=   (the frames of the mission's first 10 s)
// tools/perf_report.py --loadtime tabulates them.
#pragma once

namespace crew::loadtime {
// IP::kBeforeAppInit: worker tracking for NPC weapon loads, optional timing and the shader key fix. Logs one HOOK line.
bool Install() noexcept;
// mission.cpp: the scene group released (ReleaseGroupHook, group 2), the player preload entered (both preload hooks,
// before the game's own), the plugin's mission start done (the end of MissionStart). Game thread.
void SceneReleased() noexcept;
void PreloadEntered() noexcept;
void PluginPhasesDone() noexcept;
// The module tick (once a frame in a mission): the first one ends the load and logs it; the next 10 s are watched.
void Frame() noexcept;
}  // namespace crew::loadtime
