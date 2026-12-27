#pragma once
namespace crew {
// Observation and the optional same-frame field ZPass are independent.
bool InstallNativeField12(bool probe,bool enable=false) noexcept;
void BeginNativeField12View() noexcept;
}
