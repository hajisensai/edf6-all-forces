// Run the real selectors on an isolated x64 stand-in. The stock DLL is
// never loaded. Only the two supported instruction shapes are modelled.
#include "picture_record.cpp"
#include <cstdio>
#include <initializer_list>

namespace crew {
unsigned char* image=nullptr;
void Log(const char*,...) noexcept {}
}
namespace {
using namespace crew::picture;
using Byte=unsigned char;
unsigned checks=0,failures=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){++failures;std::printf("FAIL %s\n",what);}
}
struct Probe {
    const void* label;
    std::uint32_t collection,view,published;
};
static_assert(offsetof(Probe,collection)==8 && offsetof(Probe,view)==12 && offsetof(Probe,published)==16);
constexpr unsigned reserve=title+0x100;
void Fill(Byte* at,const Byte* bytes,unsigned n) {std::memcpy(at,bytes,n);}
void Jump(Byte* site,Byte* target) {
    Check(edf::BuildRedirect(site,5,target,edf::Branch::kJump,site),"stand-in span");
}
bool Build(Byte* base) {
    // Allocate the original frame size, then record which sides were
    // reached and the actual operands they saw. None of the observers
    // or their counters are part of a game binary.
    const Byte enter[]={0x48,0x81,0xEC,0xA8,4,0,0,0xC6,0x44,0x24,0x30,0};
    const Byte note[]={0x48,0x89,0x11,0xFF,0x41,8};
    const Byte draw[]={0x0F,0xB6,0x44,0x24,0x30,0x89,0x41,12,0xFF,0x41,16};
    const Byte leave[]={0x48,0x89,0xC8,0x48,0x81,0xC4,0xA8,4,0,0,0xC3};
    for(auto type:detail::cameraKinds)detail::Set(base,type.rva+0x50,base+projection);
    Fill(base+record,enter,sizeof(enter));Jump(base+record+sizeof(enter),base+first);
    Fill(base+first,firstCode,sizeof(firstCode));
    Fill(base+first+sizeof(firstCode),note,sizeof(note));
    Jump(base+first+sizeof(firstCode)+sizeof(note),base+second);
    Fill(base+second,secondCode,sizeof(secondCode));
    Fill(base+second+sizeof(secondCode),draw,sizeof(draw));
    Jump(base+second+sizeof(secondCode)+sizeof(draw),base+finish);
    Fill(base+finish,leave,sizeof(leave));
    DWORD old=0;
    return VirtualProtect(base+record,finish-record+sizeof(leave),PAGE_EXECUTE_READ,&old) &&
           FlushInstructionCache(GetCurrentProcess(),base+record,finish-record+sizeof(leave));
}
void Run(crew::renderrecord::Draw fn,bool a,bool b) {
    Probe p{};
    Check(fn(&p,123,456)==&p,"public return");
    Check(p.collection==unsigned(a) && p.label==(a ? crew::image+title : nullptr),"first arm and relocated data reference");
    Check(p.view==(b?3u:0u) && p.published==unsigned(b),"second arm and one publish");
}
}
int main() {
    auto* base=static_cast<Byte*>(VirtualAlloc(nullptr,reserve,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    if(!base || !Build(base))return 2;
    crew::image=base;
    const auto original=reinterpret_cast<crew::renderrecord::Draw>(base+record);
    Run(original,true,true);
    crew::renderrecord::Draw front=nullptr,back=nullptr;
    Check(!PrepareRecording(front,back) && !front && !back,"reject unknown outer frame");
    Check(!std::memcmp(base+first,firstCode,sizeof(firstCode)) &&
          !std::memcmp(base+second,secondCode,sizeof(secondCode)),"signature rejection writes nothing");
    Byte different[sizeof(secondCode)];
    Fill(different,secondCode,sizeof(different));different[4]=4;
    Check(edf::PatchCode(base+second,secondCode,different,sizeof(different)),"model a changed second site");
    Check(!InstallBoundaries(front,back) && !front && !back &&
          !std::memcmp(base+first,firstCode,sizeof(firstCode)) &&
          !std::memcmp(base+second,different,sizeof(different)),"roll back only the first site");
    Check(edf::PatchCode(base+second,different,secondCode,sizeof(different)),"restore stand-in");
    if(!InstallBoundaries(front,back) || !front || !back)return 3;
    Check(BoundariesValid(),"own adapters and common virtual projection");
    // A call from anywhere other than an adapter takes both original
    // paths. Repeat in a different order to expose a stale discriminator.
    Run(original,true,true);Run(front,true,false);Run(original,true,true);
    Run(back,false,true);Run(front,true,false);Run(back,false,true);Run(original,true,true);
    for(auto fn:{front,back}) {
        DWORD64 start=0;
        const auto* metadata=RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(fn)+10,&start,nullptr);
        Check(metadata && start==reinterpret_cast<DWORD64>(fn) && metadata->EndAddress==15,"registered stack unwind");
    }
    detail::Set(base,detail::ghost+0x50,base+projection+1);
    Check(!BoundariesValid(),"late camera replacement rejected");
    detail::Set(base,detail::ghost+0x50,base+projection);
    Check(BoundariesValid(),"all four common virtual projection slots");
    Check(edf::PatchCode(base+second,viewPatch,secondCode,sizeof(secondCode)) && !BoundariesValid(),
          "lost second boundary disables dual calls");
    Check(edf::PatchCode(base+second,secondCode,viewPatch,sizeof(viewPatch)) && BoundariesValid(),
          "restore test selector");
    Check(edf::PatchCode(base+first,entryPatch,firstCode,sizeof(firstCode)) && !BoundariesValid(),
          "lost first boundary disables dual calls");
    std::printf("recording boundary adapters: %u checks, %u failures\n",checks,failures);
    return failures ? 1 : 0;
}
