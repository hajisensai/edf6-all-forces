// Optional CNG SHA-256 for immutable resource content. Every caller
// keeps the native load path available if this export is unavailable.
#pragma once
#include <Windows.h>
#include <bcrypt.h>
#include <cstring>

namespace crew::content {
using HashFn=decltype(&BCryptHash);
inline HashFn ResolveHash() noexcept {
    const auto lib=LoadLibraryExW(L"bcrypt.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!lib)return nullptr;
    const auto proc=GetProcAddress(lib,"BCryptHash");
    HashFn fn=nullptr;
    static_assert(sizeof(fn)==sizeof(proc));
    std::memcpy(&fn,&proc,sizeof(fn));
    if(!fn)FreeLibrary(lib);
    return fn; // system DLL stays available for all loading workers
}
inline HashFn LoadHash() noexcept {
    static const HashFn fn=ResolveHash();
    return fn;
}
} // namespace crew::content
