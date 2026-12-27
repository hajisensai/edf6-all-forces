// Private materials for the streamed FMEX slots of maps with native terrain.
// Preload only. No graphics-device state changes and no per-draw work.
#pragma once
namespace crew::mappacks {struct Ref;}
namespace crew::streamatlas {
bool Install() noexcept;
void SceneOver() noexcept;
// InstallMapPacks already owns these calls. The other 38 lookups never
// enter the array path. Non-private names use mappacks::Find as usual.
constexpr bool IsArraySite(unsigned rva) noexcept {return rva==0x152A6F || rva==0x152A9F;}
mappacks::Ref* ResolveArray(void* cache,mappacks::Ref* out,const wchar_t* name,const wchar_t* type,bool flag) noexcept;
}
