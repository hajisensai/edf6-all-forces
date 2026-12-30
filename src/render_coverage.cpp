#include "render_coverage.h"
#if defined(EDF_RENDER_COVERAGE) && EDF_RENDER_COVERAGE
#include "render_coverage_logic.h"
#include "edf_layout.h"
#include "edf/memory.h"
#include "plugin_log.h"
#include <d3d11.h>
#include <cstdio>
#include <cstring>
#include <utility>

namespace crew::coverage {
namespace {
using namespace logic;
using Byte=unsigned char;
struct Patch {
    Byte saved[7]{},replacement[7]{};
    void* leaf[42]{};
};
struct Hooks {
    Patch sites[kSiteCount]{};
    Byte* page=nullptr;
    Byte* base=nullptr;
    U64 owned=0,installed=0,changed=0,failed=0;
};
Hooks hooks;
std::atomic<U64> owners{};
std::atomic<unsigned> lateOwners{};
SRWLOCK gate=SRWLOCK_INIT;
struct Lock {
    Lock() noexcept {AcquireSRWLockExclusive(&gate);}
    ~Lock() noexcept {ReleaseSRWLockExclusive(&gate);}
};
enum class Phase {Cold,Ready,Active,Done};
std::atomic<Phase> phase{Phase::Cold};
std::atomic<U64> otherThread{},otherTransfers{};
std::atomic<unsigned> foreignWorld{},foreignPresent{};
thread_local bool rendering=false;
// A single render writer owns the accumulator. Losing offline eligibility
// can stop the session from another thread, but never reads/reset its rows.
Interval current;
unsigned requested=0;
unsigned delayMs=0;
Warmup warmup;
unsigned reported=0;
bool permitted=false;

void Raw(unsigned index,ID3D11DeviceContext* context,bool recognized=true) noexcept {
    if(!Enabled())return;
    if(!rendering){otherThread.fetch_add(1,std::memory_order_relaxed);return;}
    current.Raw(kSites[index],context,recognized);
}
// Typed relays make exactly the original call on its original receiver.
// No COM method is invoked for inspection or for recording the counter.
template<unsigned I> void STDMETHODCALLTYPE Plain(ID3D11DeviceContext* c,UINT n,UINT first) {
    Raw(I,c);c->Draw(n,first);
}
template<unsigned I> void STDMETHODCALLTYPE Indexed(ID3D11DeviceContext* c,UINT n,UINT first,INT base) {
    Raw(I,c);c->DrawIndexed(n,first,base);
}
template<unsigned I> void STDMETHODCALLTYPE Instances(ID3D11DeviceContext* c,UINT n,UINT instances,
                                                      UINT first,INT base,UINT start) {
    Raw(I,c);c->DrawIndexedInstanced(n,instances,first,base,start);
}
template<unsigned I> void STDMETHODCALLTYPE Compute(ID3D11DeviceContext* c,UINT x,UINT y,UINT z) {
    Raw(I,c);c->Dispatch(x,y,z);
}
// At 0x113D569 R9 already holds the exact ExecuteCommandList method.
// Keep that binding, including across the accounting call. Never inspect
// or enumerate the list, which may itself contain arbitrary work.
using ExecuteFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11CommandList*,BOOL);
template<unsigned I> void STDMETHODCALLTYPE Execute(ID3D11DeviceContext* c,ID3D11CommandList* list,
                                                    BOOL restore,ExecuteFn original) {
    Raw(I,c,list && !restore);
    original(c,list,restore);
}
template<unsigned I> void* Relay() noexcept {
    constexpr auto op=kSites[I].op;
    if constexpr(op==Op::Draw)return reinterpret_cast<void*>(&Plain<I>);
    else if constexpr(op==Op::DrawIndexed)return reinterpret_cast<void*>(&Indexed<I>);
    else if constexpr(op==Op::DrawIndexedInstanced)return reinterpret_cast<void*>(&Instances<I>);
    else if constexpr(op==Op::Dispatch)return reinterpret_cast<void*>(&Compute<I>);
    else {static_assert(op==Op::CommandList);return reinterpret_cast<void*>(&Execute<I>);}
}
template<unsigned... I> void Relays(void** table,std::integer_sequence<unsigned,I...>) noexcept {
    ((table[I]=Relay<I>()),...);
}

// All instructions here are private, process-local forwarding leaves.
// Normal calls replay the argument move covered by the five-byte branch.
// The four short tail forms select a private one-use table in RAX before
// the *original* epilogue. Neither the context, nor any object's real
// table, nor instructions outside the verified EDF image are changed.
constexpr unsigned kStride=24;
static_assert(kStride*kSiteCount<=4096 && sizeof(void*)==8);
bool Leaf(Byte* out,Patch& patch,const Site& site,void* fn) noexcept {
    if(!fn)return false;
    unsigned n=0;
    bool tail=false;
    auto add=[&](Byte a){out[n++]=a;};
    switch(site.shape) {
        case Shape::Direct:case Shape::TableAX:break;
        case Shape::ListR9:
            // Replay the final load of the command list into RDX.
            // R9 carries the caller's method as Execute's 4th argument.
            add(0x48);add(0x8B);add(0x10);break;
        case Shape::ArgBX:add(0x8B);add(0xD3);break;
        case Shape::ArgR12:add(0x41);add(0x8B);add(0xD4);break;
        case Shape::ArgPlus6:add(0x41);add(0x8D);add(0x51);add(6);break;
        case Shape::TailR13:tail=true;add(0x41);add(0x8B);add(0xD5);break;
        case Shape::TailBP:tail=true;add(0x8B);add(0xD5);break;
        case Shape::TailStack:
            // The return address shifts the saved EDX by eight bytes.
            tail=true;add(0x8B);add(0x54);add(0x24);add(0x28);break;
    }
    if(tail) {
        const unsigned slot=site.op==Op::Draw ? 13 : site.op==Op::Dispatch ? 41 : 12;
        patch.leaf[slot]=fn;
        fn=patch.leaf;
    }
    add(0x48);add(0xB8);std::memcpy(out+n,&fn,sizeof(fn));n+=sizeof(fn);
    if(tail)add(0xC3);
    else {add(0xFF);add(0xE0);}
    return n<=kStride;
}

bool FreeSite(const Site& site) noexcept {
    for(unsigned j=0;j<site.length;++j)if(edf::CodeOwner(image+site.patch+j))return false;
    return true;
}
bool ListProducerMatches() noexcept {
    // 0x175B38 finishes each deferred context, then 0x175B68 submits
    // that same list on the host. Refuse just this tap if either edge
    // or the actual FinishCommandList binding is no longer present.
    return edf::Readable(image+0x175B30,61) && Signature(image+0x175B30,61)==0xFE69852Cu &&
           edf::Readable(image+0x113D5ED,21) && Signature(image+0x113D5ED,21)==0x44D4C99Du;
}
bool Prepare() noexcept {
    // image is the plugin's identified Steam image. Reject a different
    // PE even if one isolated API sequence happens to match.
    if(!image || !edf::Readable(image,4096))return false;
    const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    if(dos->e_magic!=IMAGE_DOS_SIGNATURE || dos->e_lfanew<0 ||
       std::size_t(dos->e_lfanew)>4096-sizeof(IMAGE_NT_HEADERS64))return false;
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+dos->e_lfanew);
    if(nt->Signature!=IMAGE_NT_SIGNATURE || nt->FileHeader.Machine!=IMAGE_FILE_MACHINE_AMD64 ||
       nt->FileHeader.TimeDateStamp!=0x678CCB46 || nt->OptionalHeader.SizeOfImage!=36495360)return false;
    hooks.base=image;
    hooks.owned=owners.load(std::memory_order_acquire);
    Byte code[kStride*kSiteCount]{};
    void* methods[kSiteCount]{};
    Relays(methods,std::make_integer_sequence<unsigned,kSiteCount>{});
    // Inspect every signature before any adjacent site is redirected.
    U64 eligible=0;
    for(unsigned i=0;i<kSiteCount;++i) {
        const auto& site=kSites[i];
        if(hooks.owned&Bit(i))continue;
        if((site.shape==Shape::ListR9 && !ListProducerMatches()) ||
           !FreeSite(site) || !edf::Readable(image+site.guard,site.extent) ||
           Signature(image+site.guard,site.extent)!=site.signature) {
            hooks.changed|=Bit(i);
            continue;
        }
        auto& patch=hooks.sites[i];
        std::memcpy(patch.saved,image+site.patch,site.length);
        if(!Leaf(code+i*kStride,patch,site,methods[i])){hooks.failed|=Bit(i);continue;}
        eligible|=Bit(i);
    }
    if(!eligible)return true;
    hooks.page=static_cast<Byte*>(edf::AllocateNearCode(image+kSites[0].patch,code,sizeof(code)));
    if(!hooks.page){hooks.failed|=eligible;return true;}
    for(unsigned i=0;i<kSiteCount;++i)if(eligible&Bit(i)) {
        const auto& site=kSites[i];
        auto& patch=hooks.sites[i];
        auto* p=image+site.patch;
        const auto pad=site.length-5;
        // Right-align the call so the caller's original return address
        // still denotes the next instruction, including on 6/7-byte forms.
        std::memset(patch.replacement,0x90,pad);
        if(FreeSite(site) &&
           edf::BuildRedirect(p+pad,5,hooks.page+i*kStride,edf::Branch::kCall,patch.replacement+pad) &&
           edf::PatchCode(p,patch.saved,patch.replacement,site.length))hooks.installed|=Bit(i);
        else hooks.failed|=Bit(i);
    }
    return true;
}

void FrameLog(unsigned index,const Frame<>& frame,U64 foreign,U64 foreignHost) noexcept {
    char text[780]{};
    std::size_t pos=0;
    unsigned part=0,rows=0;
    auto send=[&]() {
        if(!pos)return;
        text[pos]=0;
        Log("RCOV ops frame=%u part=%u data=%s",index,++part,text);
        pos=0;
    };
    frame.Each([&](const Row& row) {
        if(pos+52>=sizeof(text))send();
        const int n=std::snprintf(text+pos,sizeof(text)-pos,"%X.%u.%u.%llu,",
                                 row.source,unsigned(row.path),unsigned(row.op),row.count);
        if(n>0 && std::size_t(n)<sizeof(text)-pos)pos+=std::size_t(n);
        ++rows;
    });
    send();
    unsigned credits=0,packets=0;
    auto sendCredits=[&]() {
        if(!pos)return;
        text[pos]=0;
        Log("RCOV published frame=%u part=%u data=%s",index,++packets,text);
        pos=0;
    };
    for(unsigned i=0;i<frame.used;++i) {
        const auto& row=frame.rows[i];
        if(!row.issued)continue;
        if(pos+64>=sizeof(text))sendCredits();
        const int n=std::snprintf(text+pos,sizeof(text)-pos,"%X.%u.%llu.%llu,",
                                 row.source,unsigned(row.op),row.inputs,row.issued);
        if(n>0 && std::size_t(n)<sizeof(text)-pos)pos+=std::size_t(n);
        ++credits;
    }
    sendCredits();
    unsigned hostRows=0,hostParts=0;
    auto sendHost=[&]() {
        if(!pos)return;
        text[pos]=0;
        Log("RCOV host11 frame=%u part=%u data=%s",index,++hostParts,text);
        pos=0;
    };
    if(frame.transfers)for(unsigned i=0;i<kHostStages;++i)for(unsigned j=0;j<kHostOps;++j) {
        if(!frame.host[i][j])continue;
        if(pos+32>=sizeof(text))sendHost();
        const int n=std::snprintf(text+pos,sizeof(text)-pos,"%u.%u.%llu,",i,j,frame.host[i][j]);
        if(n>0 && std::size_t(n)<sizeof(text)-pos)pos+=std::size_t(n);
        ++hostRows;
    }
    sendHost();
    Log("RCOV frame id=%u worlds=%u calls=%llu rows=%u parts=%u untrusted=%llu other=%llu spill=%llu conflict=%llu "
        "credits=%u creditParts=%u badCredit=%llu transfers=%llu hostRows=%u hostParts=%u failedSync=%llu otherHost=%llu",
        index,frame.worlds,frame.calls,rows,part,frame.untrusted,foreign,frame.overflow,frame.conflict,credits,packets,
        frame.badCredit,frame.transfers,hostRows,hostParts,frame.failedSync,frame.otherHost+foreignHost);
    reported=index;
}
void End(const char* why) noexcept {
    const auto previous=phase.exchange(Phase::Done,std::memory_order_acq_rel);
    detail::listening.store(false,std::memory_order_release);
    permitted=false;
    if(previous==Phase::Active) {
        Log("RCOV end frames=%u goal=%u reason=%s losses=%u menu=%u otherWorld=%u otherPresent=%u lateOwners=%u",
            reported,requested,why,current.losses,current.menu,foreignWorld.load(),foreignPresent.load(),lateOwners.load());
    }
}
} // namespace

void Owner(unsigned rva) noexcept {
    Lock lock;
    const auto index=logic::Find(rva);
    if(index==logic::kSiteCount || phase.load()!=Phase::Cold) {
        lateOwners.fetch_add(1,std::memory_order_relaxed);
        return;
    }
    owners.fetch_or(logic::Bit(index),std::memory_order_release);
}
bool Install(bool debugRequested) noexcept {
    Lock lock;
    if(!debugRequested || phase.load()!=Phase::Cold)return false;
    wchar_t text[8]{};
    const auto n=GetEnvironmentVariableW(L"EDF6_RENDER_COVERAGE",text,8);
    requested=logic::FrameGoal(text,n);
    if(!requested)return false;
    const auto ms=GetEnvironmentVariableW(L"EDF6_RENDER_COVERAGE_DELAY_MS",text,8);
    delayMs=!ms && GetLastError()==ERROR_ENVVAR_NOT_FOUND ? 0 : logic::Delay(text,ms);
    if(delayMs==logic::kInvalidDelay || !Prepare())return false;
    // Timers skipped at GPU creation must remain disabled after a
    // one-shot trace ends, including on the next mission in this process.
    detail::configured.store(true,std::memory_order_release);
    phase.store(Phase::Ready,std::memory_order_release);
    return true;
}
void Tick(bool offline) noexcept {
    if(phase.load(std::memory_order_acquire)==Phase::Cold || phase.load()==Phase::Done)return;
    Lock lock;
    permitted=offline;
    if(!offline) {
        warmup.Reset();
        if(phase.load()==Phase::Active)End("offline_exit");
    }
}
void Stop() noexcept {
    Lock lock;
    End("stopped");
}

namespace detail {
void MarkWorld(const void* context,bool offline) noexcept {
    const auto state=phase.load(std::memory_order_acquire);
    if(state==Phase::Cold || state==Phase::Done)return;
    Lock lock;
    if(!offline) {
        permitted=false;
        warmup.Reset();
        if(phase.load()==Phase::Active)End("offline_exit");
        return;
    }
    if(phase.load()==Phase::Ready) {
        if(!permitted || !context)return;
        if(delayMs && !warmup.Ready(GetTickCount64(),delayMs))return;
        rendering=true;
        phase.store(Phase::Active,std::memory_order_release);
        Log("RCOV begin version=5 goal=%u sites=%u tap=%llX owner=%llX changed=%llX failed=%llX thread=%lu delayMs=%u waitedMs=%llu",
            requested,logic::kSiteCount,hooks.installed,hooks.owned,hooks.changed,hooks.failed,
            GetCurrentThreadId(),delayMs,warmup.elapsed);
        listening.store(true,std::memory_order_release);
    }
    if(phase.load()!=Phase::Active)return;
    if(!rendering){foreignWorld.fetch_add(1,std::memory_order_relaxed);return;}
    current.Mark(context);
}
void Record(unsigned source,Op op,Path path,unsigned count) noexcept {
    if(!rendering){otherThread.fetch_add(count,std::memory_order_relaxed);return;}
    current.Resolved(hooks.installed,source,op,path,count);
}
void Publication(unsigned source,Op op,unsigned inputs,unsigned issued) noexcept {
    if(rendering && current.armed)current.frame.Credit(source,op,inputs,issued);
}
void HostTransfer(const void* receiver,HostStage stage,HostOp op,bool failed) noexcept {
    if(!rendering){otherTransfers.fetch_add(1,std::memory_order_relaxed);return;}
    current.Host(receiver,stage,op,failed);
}
void Boundary(const void* chain,bool success) noexcept {
    Lock lock;
    if(phase.load()!=Phase::Active || !permitted)return;
    if(!rendering){foreignPresent.fetch_add(1,std::memory_order_relaxed);return;}
    const auto outside=otherThread.exchange(0,std::memory_order_relaxed);
    const auto outsideHost=otherTransfers.exchange(0,std::memory_order_relaxed);
    current.End(chain,success,[&](unsigned index,const Frame<>& frame){FrameLog(index,frame,outside,outsideHost);});
    if(reported==requested)End("complete");
}
} // namespace detail

bool RestoreStopped() noexcept {
    Lock lock;
    if(phase.load()!=Phase::Done || !hooks.base || hooks.base!=image)return false;
    for(unsigned i=0;i<logic::kSiteCount;++i)if(hooks.installed&logic::Bit(i)) {
        const auto& site=logic::kSites[i];
        auto& patch=hooks.sites[i];
        auto* address=hooks.base+site.patch;
        if(edf::Readable(address,site.length) && !std::memcmp(address,patch.replacement,site.length) &&
           edf::PatchCode(address,patch.replacement,patch.saved,site.length))hooks.installed&=~logic::Bit(i);
    }
    if(hooks.installed)return false;
    if(hooks.page) {
        if(!VirtualFree(hooks.page,0,MEM_RELEASE))return false;
        hooks.page=nullptr;
    }
    return true;
}
} // namespace crew::coverage
#endif
