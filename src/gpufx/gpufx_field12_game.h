#pragma once
namespace crew {
// Observation and the optional same-frame field ZPass are independent.
bool InstallNativeField12(bool probe,bool enable=false,bool shadow=false,bool share=false) noexcept;
void BeginNativeField12View() noexcept;
}
