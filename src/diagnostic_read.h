#pragma once
#include <Windows.h>
#include <cstdint>

namespace crew {
// Diagnostic probes must neither populate Readable's page cache nor charge the
// gameplay counters. Never touch a guard page, even under SEH.
inline bool DiagnosticReadable(const void* p,std::size_t bytes) noexcept {
    auto at=reinterpret_cast<std::uintptr_t>(p);
    if(!at || bytes>UINTPTR_MAX-at)return false;
    const auto end=at+bytes;
    while(at<end) {
        MEMORY_BASIC_INFORMATION region{};
        if(!VirtualQuery(reinterpret_cast<const void*>(at),&region,sizeof region) ||
           region.State!=MEM_COMMIT || (region.Protect&(PAGE_GUARD|PAGE_NOACCESS)) ||
           !(region.Protect&(PAGE_READONLY|PAGE_READWRITE|PAGE_WRITECOPY|
                             PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY)))return false;
        const auto next=reinterpret_cast<std::uintptr_t>(region.BaseAddress)+region.RegionSize;
        if(next<=at)return false;
        at=next;
    }
    return true;
}
}  // namespace crew
