#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <d3d11_4.h>
#include <intrin.h>
#include <algorithm>
#include <cstring>
#include <new>
#include "edf/memory.h"
#include "table.h"
#include "thunks.h"

namespace crew::d3dcalls {
void* const* original[kIfaces]{};
Mode mode=Mode::off;
std::uintptr_t wrapperStart{},wrapperLength{};
std::atomic<std::uint16_t> frameSize[kWrapperSpan]{};

namespace {
constexpr unsigned deviceCounts[]={43,50,54,65,67,kDeviceSlots};
constexpr unsigned contextCounts[]={115,134,144,147,kContextSlots};
const GUID deviceIds[]={__uuidof(ID3D11Device1),__uuidof(ID3D11Device2),__uuidof(ID3D11Device3),
                        __uuidof(ID3D11Device4),__uuidof(ID3D11Device5)};
const GUID contextIds[]={__uuidof(ID3D11DeviceContext1),__uuidof(ID3D11DeviceContext2),
                         __uuidof(ID3D11DeviceContext3),__uuidof(ID3D11DeviceContext4)};

Row* rows{};
struct Owner {
    std::atomic<bool> taken;
    // The sampling stream continues across owners. Restarting it would time every short thread's first call.
    std::uint32_t random,remaining;
};
Owner owners[kThreads]{};
std::atomic<unsigned> usedTables{};
std::atomic<std::uint64_t> lostCalls[kIfaces][kMaxSlots]{};
std::atomic<std::uint64_t> frames{},vptrLost{},lostThreads{},lostRows{},unresolvedFrames{};
std::atomic<int> presentThread{-1};
int versions[kIfaces]{-1,-1};
std::uint64_t emptyTicks{};
void* objects[kIfaces]{};
const void* tables[kIfaces][kMaxSlots]{};
unsigned char* codePage{};

template<std::size_t N> int Version(IUnknown* object,const GUID (&ids)[N]) noexcept {
    for(int i=static_cast<int>(N);i>0;--i) {
        void* result=nullptr;
        if(SUCCEEDED(object->QueryInterface(ids[i-1],&result))) {
            const bool same=result==object;
            static_cast<IUnknown*>(result)->Release();
            return same ? i : -1;
        }
    }
    return 0;
}

void* const* ReadTable(void* object) noexcept {
    void* const* table;
    std::memcpy(&table,object,sizeof(table));
    return table;
}

void WriteTable(void* object,const void* table) noexcept {
    std::memcpy(object,&table,sizeof(table));
}

std::uint64_t MeasureEmpty() noexcept {
    std::uint64_t readings[1001];
    for(auto& value:readings) {
        const auto start=__rdtsc();
        value=__rdtsc()-start;
    }
    std::nth_element(readings,readings+500,readings+1001);
    return readings[500];
}

std::uint16_t FixedFrame(std::uintptr_t ret,std::uintptr_t rsp) noexcept {
    DWORD64 base{};
    auto* entry=RtlLookupFunctionEntry(ret,&base,nullptr);
    if(!entry) return kUnknownFrame;
    const auto* current=entry;
    for(unsigned depth=0;depth<8;++depth) {
        const auto* info=reinterpret_cast<const unsigned char*>(base+current->UnwindData);
        // A frame register allows the stack distance to change between calls at the same site.
        if(info[3]&15) return kUnknownFrame;
        if(!((info[0]>>3)&UNW_FLAG_CHAININFO)) break;
        if(depth==7) return kUnknownFrame;
        const unsigned alignedCodes=(info[2]+1u)&~1u;
        current=reinterpret_cast<const RUNTIME_FUNCTION*>(info+4+2*alignedCodes);
    }
    CONTEXT c{};
    c.Rip=ret;
    c.Rsp=rsp;
    PVOID handlerData{};
    DWORD64 establisher{};
    RtlVirtualUnwind(UNW_FLAG_NHANDLER,base,ret,entry,&c,&handlerData,&establisher,nullptr);
    const auto size=c.Rsp-8-rsp;
    if(!size || size>=kUnknownFrame || size%8) return kUnknownFrame;
    return static_cast<std::uint16_t>(size);
}

// Runs while the thread detaches from the module.
struct ReturnTable {
    ~ReturnTable() {
        auto& owner=owners[tls.number];
        owner.random=tls.random;
        owner.remaining=tls.remaining;
        tls.rows=nullptr;
        tls.exited=true;
        // The next owner must see every row and count written here.
        owner.taken.store(false,std::memory_order_release);
    }
};
}  // namespace

// Without a free table this runs on every call, so a thread recovers as soon as another one exits.
__declspec(noinline) void ClaimTable() noexcept {
    if(tls.exited) return;
    for(unsigned i=0;i<kThreads;++i) {
        auto& owner=owners[i];
        if(owner.taken.load(relaxed) || owner.taken.exchange(true,std::memory_order_acquire)) continue;
        auto used=usedTables.load(relaxed);
        while(used<=i && !usedTables.compare_exchange_weak(used,i+1,relaxed)) {}
        tls.number=i;
        tls.rows=rows+i*kRows;
        tls.random=owner.random ? owner.random : 0x9e3779b9u*(i+1);
        tls.remaining=owner.remaining ? owner.remaining : 1;
        thread_local ReturnTable atExit;
        return;
    }
    if(!tls.lost) lostThreads.fetch_add(1,relaxed);
    tls.lost=true;
}

__declspec(noinline) void RecordLoss(unsigned iface,unsigned slot,bool full) noexcept {
    lostCalls[iface][slot].fetch_add(1,relaxed);
    if(full) lostRows.fetch_add(1,relaxed);
}

__declspec(noinline) std::uint16_t ResolveFrame(std::uintptr_t ret,std::uintptr_t rsp) noexcept {
    auto& cached=frameSize[ret-wrapperStart];
    const auto size=FixedFrame(ret,rsp);
    if(size!=kUnknownFrame) cached.store(size,relaxed);
    // Two first callers can race, but an unresolved site should only count once.
    else if(cached.exchange(size,relaxed)==0) unresolvedFrames.fetch_add(1,relaxed);
    return size;
}

AttachResult Attach(ID3D11Device* device,ID3D11DeviceContext* context,const Options& options) noexcept {
    if(options.mode==Mode::off) return AttachResult::off;
    if(!device || !context) return AttachResult::nullArgument;
    const auto begin=reinterpret_cast<std::uintptr_t>(options.wrappersBegin);
    const auto end=reinterpret_cast<std::uintptr_t>(options.wrappersEnd);
    if((options.mode!=Mode::count && options.mode!=Mode::time) || (!begin && end) ||
       end<begin || end-begin>kWrapperSpan) return AttachResult::badOptions;
    if(mode!=Mode::off) return AttachResult::alreadyAttached;

    const int dv=Version(device,deviceIds);
    if(dv<0) return AttachResult::otherPointer;
    const int cv=Version(context,contextIds);
    if(cv<0) return AttachResult::otherPointer;
    if(!rows) {
        void* const memory=VirtualAlloc(nullptr,kThreads*kRows*sizeof(Row),MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
        if(!memory) return AttachResult::noMemory;
        // Thread table ownership outlives test attachments.
        rows=::new(memory) Row[kThreads*kRows]{};
    }
    void* const* const sources[]={ReadTable(device),ReadTable(context)};
    const unsigned counts[]={deviceCounts[dv],contextCounts[cv]};
    unsigned char jumps[kIfaces][kTailSlots][16]{};
    for(unsigned i=0;i<kIfaces;++i) {
        std::copy_n(ThunkTable(i),counts[i],tables[i]);
        std::fill(tables[i]+counts[i]+kTailSlots,tables[i]+kMaxSlots,nullptr);
        for(unsigned j=0;j<kTailSlots;++j) {
            // Unknown private signatures require an indirect jump preserving every argument.
            auto* stub=jumps[i][j];
            stub[0]=0x48;
            stub[1]=0xb8;
            std::memcpy(stub+2,&sources[i],8);
            stub[10]=0xff;
            stub[11]=0xa0;
            const unsigned displacement=(counts[i]+j)*8;
            std::memcpy(stub+12,&displacement,4);
        }
    }
    codePage=static_cast<unsigned char*>(edf::AllocateNearCode(
        reinterpret_cast<const void*>(&Attach),&jumps[0][0][0],sizeof(jumps)));
    if(!codePage) return AttachResult::noCodePage;
    for(unsigned i=0;i<kIfaces;++i) {
        for(unsigned j=0;j<kTailSlots;++j) tables[i][counts[i]+j]=codePage+16*(i*kTailSlots+j);
        original[i]=sources[i];
    }
    versions[kDevice]=dv;
    versions[kContext]=cv;
    objects[kDevice]=device;
    objects[kContext]=context;
    emptyTicks=options.mode==Mode::time ? MeasureEmpty() : 0;
    mode=options.mode;
    wrapperStart=begin;
    wrapperLength=end-begin;
    WriteTable(device,tables[kDevice]);
    WriteTable(context,tables[kContext]);
    return AttachResult::ok;
}

bool FramePresented() noexcept {
    if(mode==Mode::off) return false;
    frames.store(frames.load(relaxed)+1,relaxed);
    if(!tls.rows) ClaimTable();
    presentThread.store(tls.rows ? static_cast<int>(tls.number) : -1,relaxed);
    const bool deviceOk=ReadTable(objects[kDevice])==tables[kDevice];
    const bool contextOk=ReadTable(objects[kContext])==tables[kContext];
    if(deviceOk && contextOk) return true;
    vptrLost.store(vptrLost.load(relaxed)+1,relaxed);
    return false;
}

std::size_t Snapshot(Sample* out,std::size_t capacity) noexcept {
    if(!rows) return 0;
    const unsigned owned=usedTables.load(relaxed);
    std::size_t n=0;
    for(unsigned i=0;i<owned*kRows;++i) {
        const Row& r=rows[i];
        const auto id=r.id.load(std::memory_order_acquire);
        if(!id) continue;
        if(out && n<capacity) {
            out[n]={i/kRows,(id-1)/kMaxSlots,(id-1)%kMaxSlots,
                    reinterpret_cast<const void*>(r.site.load(relaxed)),
                    reinterpret_cast<const void*>(r.caller.load(relaxed)),
                    r.count.load(relaxed),r.samples.load(relaxed),r.ticks.load(relaxed),r.maxTicks.load(relaxed)};
        }
        ++n;
    }
    return n;
}

Health ReadHealth() noexcept {
    return {versions[kDevice],versions[kContext],presentThread.load(relaxed),frames.load(relaxed),
            vptrLost.load(relaxed),lostThreads.load(relaxed),lostRows.load(relaxed),unresolvedFrames.load(relaxed)};
}

std::uint64_t LostCalls(unsigned iface,unsigned slot) noexcept {
    return iface<kIfaces && slot<kMaxSlots ? lostCalls[iface][slot].load(relaxed) : 0;
}

std::uint64_t EmptyTicks() noexcept { return emptyTicks; }

void DetachForTest() noexcept {
    if(mode==Mode::off) return;
    for(unsigned i=0;i<kIfaces;++i) {
        WriteTable(objects[i],original[i]);
        objects[i]=nullptr;
        original[i]=nullptr;
        versions[i]=-1;
        for(auto& lost:lostCalls[i]) lost.store(0,relaxed);
    }
    VirtualFree(codePage,0,MEM_RELEASE);
    codePage=nullptr;
    for(unsigned i=0;i<kThreads*kRows;++i) {
        auto& r=rows[i];
        r.id.store(0,relaxed);
        r.site.store(0,relaxed);
        r.caller.store(0,relaxed);
        r.count.store(0,relaxed);
        r.samples.store(0,relaxed);
        r.ticks.store(0,relaxed);
        r.maxTicks.store(0,relaxed);
        r.spare.store(0,relaxed);
    }
    for(auto& size:frameSize) size.store(0,relaxed);
    frames.store(0,relaxed);
    presentThread.store(-1,relaxed);
    vptrLost.store(0,relaxed);
    lostThreads.store(0,relaxed);
    lostRows.store(0,relaxed);
    unresolvedFrames.store(0,relaxed);
    wrapperStart=wrapperLength=emptyTicks=0;
    mode=Mode::off;
}
}  // namespace crew::d3dcalls
