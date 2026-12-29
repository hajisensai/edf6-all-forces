// Exactly one owner writes the stock gun call. A second, known plugin
// may supply an unclaimed-only handler without rewriting the first call.
// Discover the two exports at installation, never on the shot path.
#pragma once
#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <cstring>

namespace edf::gunlink {
constexpr unsigned kSite=0x6CFE2A,kNative=0x6D05C0;
using Try=bool(__cdecl*)(void*,const float*,std::uint64_t*);
using Accept=bool(__cdecl*)(const void*,const void*,const void*,bool) noexcept;
struct Peer {const wchar_t* module;const char* accept;const char* attempt;};
inline constexpr Peer kCrew{L"EDF6VehicleCrew.dll","EDF6VehicleCrew_AcceptGunV1","EDF6VehicleCrew_TryGunV1"};
inline constexpr Peer kFleet{L"EDF6LandBattleship.dll","EDF6LandBattleship_AcceptGunV1","EDF6LandBattleship_TryGunV1"};

inline bool InModule(HMODULE owner,const void* address) noexcept {
    MEMORY_BASIC_INFORMATION page{};
    return owner && address && VirtualQuery(address,&page,sizeof(page))==sizeof(page) &&
           page.State==MEM_COMMIT && page.Type==MEM_IMAGE && page.AllocationBase==owner &&
           !(page.Protect&PAGE_GUARD) &&
           (page.Protect&(PAGE_EXECUTE|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY));
}
inline const unsigned char* Jump(const unsigned char* site) noexcept {
    std::int32_t rel=0;
    std::memcpy(&rel,site+1,4);
    return reinterpret_cast<const unsigned char*>(reinterpret_cast<std::intptr_t>(site)+5+rel);
}
inline void* Entry(const unsigned char* code) noexcept {
    MEMORY_BASIC_INFORMATION page{};
    if(!code || VirtualQuery(code,&page,sizeof(page))!=sizeof(page) || page.State!=MEM_COMMIT ||
       page.Type!=MEM_PRIVATE || page.BaseAddress!=code || page.AllocationBase!=code ||
       page.Protect!=PAGE_EXECUTE_READ || page.RegionSize<12 ||
       code[0]!=0x48 || code[1]!=0xB8 || code[10]!=0xFF || code[11]!=0xE0)return nullptr;
    void* target=nullptr;
    std::memcpy(&target,code+2,sizeof(target));
    return target;
}

struct Owner {
    const unsigned char* site=nullptr;
    const unsigned char* thunk=nullptr;
    const void* target=nullptr;
    std::atomic<Try> second{nullptr};

    // Called once by the plugin that installed the original E8 redirect.
    void Record(const unsigned char* base,const void* function) noexcept {
        site=base+kSite;
        thunk=Jump(site);
        target=function;
    }
    bool Admit(const Peer& peer,const void* at,const void* stub,const void* callback,bool attach) noexcept {
        if(!site || site!=at || thunk!=stub || target!=callback || *site!=0xE8 ||
           Jump(site)!=thunk || Entry(thunk)!=target)return false;
        const auto module=GetModuleHandleW(peer.module);
        if(!module)return false;
        auto* const symbol=reinterpret_cast<void*>(GetProcAddress(module,peer.attempt));
        if(!InModule(module,symbol))return false;
        if(!attach)return true;
        const auto fn=reinterpret_cast<Try>(symbol);
        Try previous=nullptr;
        return second.compare_exchange_strong(previous,fn,std::memory_order_release,std::memory_order_relaxed) ||
               previous==fn;
    }
    bool Handled(void* holder,const float* matrix,std::uint64_t* seed) const {
        const auto next=second.load(std::memory_order_acquire);
        return next && next(holder,matrix,seed);
    }
};
static_assert(std::atomic<Try>::is_always_lock_free);

// Both the installed entry and its acceptance check must belong to the
// expected DLL. Neither a generic stub nor an export from another module
// grants permission to join this call.
inline bool Join(const unsigned char* base,const Peer& first,bool attach,void*& entry) noexcept {
    const auto* const site=base+kSite;
    if(*site!=0xE8)return false;
    const auto module=GetModuleHandleW(first.module);
    if(!module)return false;
    const auto* const thunk=Jump(site);
    void* const target=Entry(thunk);
    auto* const verifier=reinterpret_cast<void*>(GetProcAddress(module,first.accept));
    if(!InModule(module,target) || !InModule(module,verifier))return false;
    if(!reinterpret_cast<Accept>(verifier)(site,thunk,target,attach))return false;
    entry=target;
    return true;
}
}  // namespace edf::gunlink
