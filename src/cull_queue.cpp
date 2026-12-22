#include "cull_queue.h"
#include "edf_layout.h"
#include "memory.h"
#include "plugin_log.h"
#include "edf/patch.h"

namespace crew::cullqueue {
namespace {
constexpr std::size_t kMapMgr=0x20B2990,kMgrQueue=0x1E8;
constexpr unsigned kOpen=0x10AA90,kRun=0x10AAD0,kClear=0x10AB70;
const unsigned char kOpenHead[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0xDA,0x48,0x8B,0xF9};
const unsigned char kRunHead[]={0x40,0x53,0x48,0x83,0xEC,0x40,0x48,0x8B,0xD9,0x48,0x8B,0xD1,0x48,0x8D,0x4C,0x24,0x20};
const unsigned char kClearHead[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0x48,0x8B,0xD1,0x48,0x8D,0x4C,0x24,0x30};
using OpenFn=void*(__fastcall*)(void* ctx,void* buffer,void* lock);
void* nextOpen=nullptr;
bool installed=false;
thread_local Queue* mine=nullptr;

void* __fastcall OpenHook(void* ctx,void* buffer,void* lock) {
    Queue* const q=mine;
    if(q) {
        unsigned char* const mgr=At<unsigned char*>(image,kMapMgr);
        if(mgr && lock==mgr+kMgrQueue){buffer=q->Buffer();lock=q;}
    }
    return reinterpret_cast<OpenFn>(nextOpen)(ctx,buffer,lock);
}
}  // namespace

bool Install() noexcept {
    if(installed)return true;
    installed=edf::Matches(image,kRun,kRunHead,sizeof kRunHead) && edf::Matches(image,kClear,kClearHead,sizeof kClearHead) &&
              edf::DetourEntry(image+kOpen,kOpenHead,sizeof kOpenHead,reinterpret_cast<void*>(&OpenHook),&nextOpen);
    if(!installed)Log("CULLQUEUE refused: EDF.dll's culling queue (0x10AA90) is not what this was written for");
    return installed;
}
bool Installed() noexcept { return installed; }

Take::Take(Queue& q) noexcept { mine=&q; }
Take::~Take() { mine=nullptr; }

void Run(Queue& q) noexcept {
    if(q.Empty())return;
    reinterpret_cast<void(__fastcall*)(void*)>(image+kRun)(&q);
    Drop(q);
}
void Drop(Queue& q) noexcept { if(!q.Empty())reinterpret_cast<void(__fastcall*)(void*)>(image+kClear)(&q); }
}  // namespace crew::cullqueue
