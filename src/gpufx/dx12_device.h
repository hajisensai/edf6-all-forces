#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11_4.h>
#include <d3d12.h>
#include <d3d11on12.h>
#include <wrl/client.h>
#include <cstring>

namespace crew::dx12 {
template<class Fn> Fn Entry(HMODULE module,const char* name) noexcept {
    const FARPROC address=module ? GetProcAddress(module,name) : nullptr;
    Fn fn=nullptr;
    static_assert(sizeof(fn)==sizeof(address));
    std::memcpy(&fn,&address,sizeof(fn));
    return fn;
}
}
