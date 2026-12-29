// Optional offline transfer of a temporary list of body IDs, solely at
// the stock command's synchronous materialization. The job queued later
// owns its native pointer array; it must never retain these input IDs.
namespace islandload {
using Id=std::uint32_t;
constexpr unsigned kLoad=0x11AA620,kRay=0x2318B6,kSphere=0x231817;
constexpr Fingerprint kStorage{kLoad,0x11AA747,0xEC6986C0684E2931ull};
struct Scope {
    unsigned char* core;
    unsigned char* command;
    unsigned step;
    bool sphere,called=false;
};
thread_local Scope* active=nullptr;
template<unsigned target>
std::uint64_t Build(unsigned char* core,unsigned char* command) {
    Scope scope{core,command,stepNo.load(std::memory_order_relaxed),target==kBuild};
    struct Restore {Scope* old;~Restore(){active=old;}} restore{active};
    active=&scope;
    return reinterpret_cast<BuildFn>(image+target)(core,command);
}
template<bool sphere>
std::uintptr_t __fastcall Load(unsigned char* command,const unsigned char* owner,const Id* ids,unsigned n) {
    using Fill=std::uintptr_t(__fastcall*)(unsigned char*,const unsigned char*,const Id*,unsigned);
    const auto original=reinterpret_cast<Fill>(image+kLoad);
    const auto* subscriber=islandprobe::observer.load(std::memory_order_acquire);
    auto* scope=active;
    if(!subscriber || !scope || scope->called || scope->command!=command || scope->sphere!=sphere ||
       !n || n>4096 || !ids)return original(command,owner,ids,n);
    scope->called=true;
    Id local[32];
    std::unique_ptr<Id[]> spill;
    if(n>std::size(local)) {
        spill.reset(new(std::nothrow) Id[n]);
        if(!spill)return original(command,owner,ids,n);
    }
    auto* const next=spill ? spill.get() : local;
    const islandprobe::Emission record{scope->core,command,owner,ids,n,scope->step,sphere};
    const auto decision=subscriber->route(record,next);
    const bool clear=!sphere && decision==islandprobe::kVerifiedEmpty;
    if(!clear && (!decision || decision>n))return original(command,owner,ids,n);
    const auto selected=clear ? 0u : decision;
    // No catch-and-retry: the builder's own allocation, order and
    // exception behaviour must occur only once. Validate while local
    // storage is still live; the job cannot start until Build returns.
    const auto result=original(command,owner,next,selected);
    subscriber->loaded(record,next,selected);
    return result;
}

bool Requested() noexcept {
    wchar_t mode[16]{};
    return GetEnvironmentVariableW(L"EDF6_SW_ISLANDS",mode,16)==8 && std::wcscmp(mode,L"dispatch")==0;
}
struct Site {
    unsigned address=0;
    unsigned char before[5]{},after[5]{};
    const void* target=nullptr;
    bool Owned() const noexcept {
        const auto* p=image+address;
        if(!target || !edf::Readable(p,5) || p[0]!=0xE8 || before[0]!=0xE8 ||
           std::memcmp(p,after,5) || std::int64_t(address)+5+Rd<std::int32_t>(before,1)!=kLoad)return false;
        const auto* jump=p+5+Rd<std::int32_t>(p,1);
        if(jump==target)return true;
        return edf::Readable(jump,12) && jump[0]==0x48 && jump[1]==0xB8 && jump[10]==0xFF && jump[11]==0xE0 &&
               Rd<const void*>(jump,2)==target;
    }
};
Site sites[2];
bool Verify(unsigned first,unsigned& address,unsigned char* original) noexcept {
    if((first!=kBuild && first!=kRayBuild) || !original || !sites[0].Owned() || !sites[1].Owned())return false;
    const auto& site=sites[first==kBuild ? 1 : 0];
    address=site.address;
    std::memcpy(original,site.before,5);
    return true;
}
constexpr islandprobe::Dispatch link{&Verify};
} // namespace islandload
