#pragma once
#include <string_view>

namespace crew::d3dcalls {
// Only these ASCII basenames may be recorded. The upload list is checked by d3d_calls_record_test.
inline constexpr std::string_view kKnownModules[]={
    "edf6.exe","edf.dll","edf6vehiclecrew.dll","edf6autoturret.dll","edf6autopilot.dll","edf6landbattleship.dll",
    "edf6coop.dll","edfmodloader.dll","dinput8.dll","winmm.dll","kernel32.dll","kernelbase.dll","ntdll.dll","user32.dll",
    "gdi32.dll","gdi32full.dll","win32u.dll","ucrtbase.dll","combase.dll","d3d11.dll","dxgi.dll","d3d12.dll","d3d12core.dll",
    "d3d10warp.dll","d3d11on12.dll","d3dcompiler_47.dll","nvwgf2umx.dll","nvldumdx.dll","nvapi64.dll","nvd3dumx.dll",
    "atidxx64.dll","atiumd64.dll","amdxx64.dll","amdxc64.dll","amdihk64.dll","igd10iumd64.dll","igd12umd64.dll",
    "igdumdim64.dll","igc64.dll","steam_api64.dll","steamclient64.dll","gameoverlayrenderer64.dll",
};
}  // namespace crew::d3dcalls
