#pragma once
namespace crew {
// Observation and the optional same-frame field ZPass are independent.
bool InstallNativeField12(bool probe,bool enable=false,bool shadow=false,bool share=false,bool multi=false,bool colour=false) noexcept;
void BeginNativeField12View() noexcept;
}
