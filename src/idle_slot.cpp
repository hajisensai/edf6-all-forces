#include "idle_slot.h"
#include "step_ab_wait.h"
#include "edf_layout.h"
#include "edf/memory.h"
#include "plugin_log.h"
#include <atomic>
#include <xmmintrin.h>

namespace crew::idleslot {
namespace {
constexpr unsigned kSleepCall=0xA0FC48,kSleep=0x9EAE60;
using SleepFn=DWORD(__fastcall*)(void*);
std::atomic<DWORD> owner{0};
Work work{};
unsigned next=0,count=0,csr=0;
bool installed=false,closed=false;

int Fault(unsigned i,EXCEPTION_POINTERS* info) noexcept {
    const auto* record=info->ExceptionRecord;
    Log("IDLESLOT FAULT item=%u code=%08lX at=%p",i,record->ExceptionCode,record->ExceptionAddress);
    return EXCEPTION_EXECUTE_HANDLER;
}
void Run(unsigned i) noexcept {
    const unsigned saved=_mm_getcsr();
    _mm_setcsr(csr);
    __try {
        work.item(i);
    } __except(Fault(i,GetExceptionInformation())) {
        closed=true;
        Close();
    }
    _mm_setcsr(saved);
}

// The queue lock is already released. A successful poll consumes the same signal as the original wait.
DWORD __fastcall Sleep(void* event) {
    const stepab::Blocked b;
    if(owner.load(std::memory_order_relaxed)==GetCurrentThreadId()) {
        while(next<count) {
            const DWORD got=WaitForSingleObject(*static_cast<HANDLE*>(event),0);
            if(got!=WAIT_TIMEOUT)return got;
            Run(next++);
        }
    }
    return reinterpret_cast<SleepFn>(image+kSleep)(event);
}

bool Matches(unsigned begin,unsigned end,std::uint64_t expected) noexcept {
    if(!edf::Readable(image+begin,end-begin))return false;
    std::uint64_t hash=0xCBF29CE484222325ull;
    for(unsigned i=begin;i<end;++i)hash=(hash^image[i])*0x100000001B3ull;
    return hash==expected;
}
}

bool Install() noexcept {
    bool changed=false;
    if(!Matches(kSleep,0x9EAE80,0xC5B1698DEC14B573ull) ||
       (image[kSleepCall]==0xE8 && image+kSleepCall+5+At<std::int32_t>(image,kSleepCall+1)==image+kSleep &&
        !Matches(0xA0FC30,0xA0FC58,0x0D3DBB0743C8AE08ull)) ||
       !edf::RedirectCall(image+kSleepCall,image+kSleep,reinterpret_cast<void*>(&Sleep),changed)) {
        Log("IDLESLOT REFUSED: physics sleep at 0x%X",kSleepCall);
        return false;
    }
    installed=true;
    return true;
}
bool Installed() noexcept {return installed;}
bool Set(const Work& w) noexcept {
    if(!installed || work.begin || !w.begin || !w.item)return false;
    work=w;
    return true;
}
void Open() noexcept {
    Close();
    if(!installed || !work.begin || closed)return;
    next=0;
    count=work.begin();
    csr=_mm_getcsr();
    if(count)owner.store(GetCurrentThreadId(),std::memory_order_relaxed);
}
void Close() noexcept {
    owner.store(0,std::memory_order_relaxed);
    count=0;
}
void Reset() noexcept {Close();}
}
