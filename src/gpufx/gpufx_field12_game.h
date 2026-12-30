#pragma once
namespace crew {
namespace continuous { struct ViewKey; }
// Observation and the optional same-frame field ZPass are independent.
bool InstallNativeField12(bool probe,bool enable=false,bool shadow=false,bool share=false,bool multi=false,bool colour=false,
                          bool meshes=false,bool interface12=false,bool materials=false,bool hud12=false,
                          bool trails12=false,bool instances=false) noexcept;
void SetNativeMesh12Offline(bool offline) noexcept;
void BeginNativeField12View() noexcept;
void SelectNativeField12View(const continuous::ViewKey& key) noexcept;
}
