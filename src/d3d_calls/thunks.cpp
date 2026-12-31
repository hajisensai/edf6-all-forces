#define CINTERFACE
#define D3D11_NO_HELPERS
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <d3d11_4.h>
#include <intrin.h>
#include <type_traits>
#include "table.h"
#include "thunks.h"

namespace crew::d3dcalls {
namespace {
#define CHECK_DEVICE(s,name) static_assert(offsetof(ID3D11Device5Vtbl,name)==s*8);
#define CHECK_CONTEXT(s,name) static_assert(offsetof(ID3D11DeviceContext4Vtbl,name)==s*8);
EDF6_D3D_DEVICE_METHODS(CHECK_DEVICE)
EDF6_D3D_CONTEXT_METHODS(CHECK_CONTEXT)
#undef CHECK_DEVICE
#undef CHECK_CONTEXT
static_assert(sizeof(ID3D11Device5Vtbl)==kDeviceSlots*8);
static_assert(sizeof(ID3D11DeviceContext4Vtbl)==kContextSlots*8);

template<unsigned I,unsigned S,bool Slow,class F> struct Thunk;
template<unsigned I,unsigned S,bool Slow,class R,class This,class... A>
struct Thunk<I,S,Slow,R(STDMETHODCALLTYPE*)(This*,A...)> {
    using Fn=R(STDMETHODCALLTYPE*)(This*,A...);
    static R STDMETHODCALLTYPE Call(This* self,A... args) {
        Row* const row=Enter(I,S,_AddressOfReturnAddress());
        // The runtime rewrites individual slots in place, even between consecutive draws.
        const Fn next=reinterpret_cast<Fn>(original[I][S]);
        if(!row || !TakeSample<Slow>()) return next(self,args...);
        const std::uint64_t start=__rdtsc();
        if constexpr(std::is_void_v<R>) {
            next(self,args...);
            AddSample(row,__rdtsc()-start);
        } else {
            const R result=next(self,args...);
            AddSample(row,__rdtsc()-start);
            return result;
        }
    }
};

#define DEVICE_CALL(s,name) reinterpret_cast<const void*>(&Thunk<kDevice,s,IsSlow(#name),decltype(ID3D11Device5Vtbl::name)>::Call),
#define CONTEXT_CALL(s,name) reinterpret_cast<const void*>(&Thunk<kContext,s,IsSlow(#name),decltype(ID3D11DeviceContext4Vtbl::name)>::Call),
const void* const deviceTable[]={EDF6_D3D_DEVICE_METHODS(DEVICE_CALL)};
const void* const contextTable[]={EDF6_D3D_CONTEXT_METHODS(CONTEXT_CALL)};
#undef DEVICE_CALL
#undef CONTEXT_CALL
#define NAME(s,name) #name,
constexpr const char* deviceNames[]={EDF6_D3D_DEVICE_METHODS(NAME)};
constexpr const char* contextNames[]={EDF6_D3D_CONTEXT_METHODS(NAME)};
#undef NAME
}  // namespace

const void* const* ThunkTable(unsigned iface) noexcept {
    return iface==kDevice ? deviceTable : iface==kContext ? contextTable : nullptr;
}

const char* MethodName(unsigned iface,unsigned slot) noexcept {
    if(iface==kDevice && slot<kDeviceSlots) return deviceNames[slot];
    if(iface==kContext && slot<kContextSlots) return contextNames[slot];
    return "?";
}
}  // namespace crew::d3dcalls
