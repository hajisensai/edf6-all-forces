#include "picture_record.h"
#include "picture_shadow_logic.h"
#include "edf_layout.h"
#include "edf/memory.h"
#include "edf/patch.h"
#include "plugin_log.h"
#include <cstring>

namespace crew::picture {
namespace {
// The register saves in the verified prologue and its local frame put
// the return address at [rsp+0x4A8] at BOTH boundaries. Compare to the
// return PC of a private call adapter, not to a thread id. This works
// even if the engine recursively enters a different recording. Never
// copy the large native body: its front includes a cold block after the
// first projection and its scopes have unwind entries on the original.
constexpr unsigned record=0x11978D0,first=0x1197914,second=0x1197A3A;
constexpr unsigned title=0x1AE23C0,submit=0x1198894,finish=0x11988A0;
constexpr unsigned char firstCode[]={0x48,0x8D,0x15,0xA5,0xAA,0x94,0};
constexpr unsigned char secondCode[]={0xC6,0x44,0x24,0x30,3};
static_assert(first+sizeof(firstCode)+0x94AAA5==title);
bool Hash(const unsigned char* p,unsigned n,unsigned expected) noexcept {
    unsigned h=2166136261u;
    for(unsigned i=0;i<n;++i)h=(h^p[i])*16777619u;
    return h==expected;
}
constexpr unsigned projection=0x118DD30;
bool ProjectionSlots(const unsigned char* base) noexcept {
    // These four dynamic types share one projection method. An external
    // override could read class-specific state absent from a lightweight
    // rendering camera. Reject before the first draw, including late hooks.
    for(auto kind:detail::cameraKinds)
        if(detail::Get<const unsigned char*>(base,kind.rva+0x50)!=base+projection)return false;
    return true;
}
unsigned char entryPatch[sizeof(firstCode)]{},viewPatch[sizeof(secondCode)]{};
bool installedHere=false;
bool RecordBoundaries(const unsigned char* base) noexcept {
    return base && Hash(base+record,first-record,0x4EFCB1B2) &&
           edf::Matches(base,first,firstCode,sizeof(firstCode)) &&
           edf::Matches(base,second,secondCode,sizeof(secondCode)) &&
           Hash(base+second,32,0x43250D6D) && Hash(base+submit,7,0xF99CF920) &&
           Hash(base+finish,48,0x2E9F4170) && ProjectionSlots(base);
}

struct Adapter {
    static constexpr unsigned entry=48,callee=16,skip=24,resume=32,argument=40;
    static constexpr unsigned unwind=84,table=92;
    // 0: invoke the original using the native calling convention. Only
    // the return PC at +10 selects the shortcut in this page's branch.
    // 48: r11 is dead here. Both continuations define their flags.
    unsigned char page[104]={
        0x48,0x83,0xEC,0x28,0xFF,0x15,6,0,0,0,0x48,0x83,0xC4,0x28,0xC3,0x90,
        0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,
        0x4C,0x8D,0x1D,0xD3,0xFF,0xFF,0xFF, // r11 = page + 10
        0x4C,0x39,0x9C,0x24,0xA8,4,0,0,0x75,6,
        0xFF,0x25,0xD1,0xFF,0xFF,0xFF,      // skip: page + 24
        0x48,0x8B,0x15,0xDA,0xFF,0xFF,0xFF, // original RDX: page + 40
        0xFF,0x25,0xCC,0xFF,0xFF,0xFF,      // resume: page + 32
        1,4,1,0,4,0x42,0,0                  // UWOP_ALLOC_SMALL 0x28
    };
    unsigned char* code=nullptr;
    void Pointer(unsigned at,const void* p) noexcept {std::memcpy(page+at,&p,sizeof(p));}
    bool Prepare(unsigned char* base,bool collect) noexcept {
        static_assert(sizeof(void*)==8 && sizeof(RUNTIME_FUNCTION)+table==sizeof(page));
        Pointer(callee,base+record);
        // The front already submits once at 1197A17. Its completion
        // must not submit the view batch or call the lens hook a second
        // time. Finish at the real cookie check, after the tail submit.
        Pointer(skip,base+(collect ? finish : second));
        Pointer(resume,base+(collect ? second+sizeof(secondCode) : first+sizeof(firstCode)));
        Pointer(argument,base+title);
        if(collect) {
            std::memcpy(page+71,secondCode,sizeof(secondCode));
            page[76]=page[77]=0x90;
        }
        const RUNTIME_FUNCTION metadata{0,15,unwind};
        std::memcpy(page+table,&metadata,sizeof(metadata));
        code=static_cast<unsigned char*>(edf::AllocateNearCode(base+(collect?second:first),page,sizeof(page)));
        if(!code)return false;
        if(RtlAddFunctionTable(reinterpret_cast<PRUNTIME_FUNCTION>(code+table),1,reinterpret_cast<DWORD64>(code)))
            return true;
        VirtualFree(code,0,MEM_RELEASE);
        code=nullptr;return false;
    }
    void Discard() noexcept {
        if(code && RtlDeleteFunctionTable(reinterpret_cast<PRUNTIME_FUNCTION>(code+table)))
            VirtualFree(code,0,MEM_RELEASE);
        code=nullptr;
    }
};
bool InstallBoundaries(renderrecord::Draw& front,renderrecord::Draw& back) noexcept {
    Adapter collect,draw;
    unsigned char a[sizeof(firstCode)]{},b[sizeof(secondCode)]{};
    if(!collect.Prepare(image,true) || !draw.Prepare(image,false) ||
       !edf::BuildRedirect(image+first,sizeof(a),draw.code+Adapter::entry,edf::Branch::kJump,a) ||
       !edf::BuildRedirect(image+second,sizeof(b),collect.code+Adapter::entry,edf::Branch::kJump,b) ||
       !edf::PatchCode(image+first,firstCode,a,sizeof(a))) {
        collect.Discard();draw.Discard();return false;
    }
    if(!edf::PatchCode(image+second,secondCode,b,sizeof(b))) {
        // Keep the branch target alive if another owner raced restoration.
        // Its adapter is never published so it can only take the stock arm.
        if(edf::PatchCode(image+first,a,firstCode,sizeof(a)))draw.Discard();
        else Log("PICTURE first recording boundary changed during rollback");
        collect.Discard();return false;
    }
    std::memcpy(entryPatch,a,sizeof(a));
    std::memcpy(viewPatch,b,sizeof(b));
    installedHere=true;
    front=reinterpret_cast<renderrecord::Draw>(collect.code);
    back=reinterpret_cast<renderrecord::Draw>(draw.code);
    return true;
}
} // namespace

bool BoundariesValid() noexcept {
    return installedHere && edf::Matches(image,first,entryPatch,sizeof(entryPatch)) &&
           edf::Matches(image,second,viewPatch,sizeof(viewPatch)) && ProjectionSlots(image);
}

bool PrepareRecording(renderrecord::Draw& front,renderrecord::Draw& back) noexcept {
    front=back=nullptr;
    return RecordBoundaries(image) && InstallBoundaries(front,back);
}
} // namespace crew::picture
