// Real shadow binding and retirement, using owned buffers rather than EDF objects.
#include "picture_shadow.h"
#include "picture_shadow_logic.h"
#include "picture_modes.h"
#include "config.h"
#include "frame_pacing.h"
#include <array>
#include <cstdio>
#include <cstring>
#include <memory>

namespace {
using namespace crew::picture;
using namespace crew::picture::detail;
std::uint64_t fences=1,clockStep=0;
unsigned failures=0,checks=0,unknown=0,refusals=0,resets=0,compared=0,disposals=0;
bool counted=true;
Modes modes{true};crew::Config settings;
void Check(bool ok,const char* name) {
    ++checks;
    if(!ok){std::printf("FAIL %s\n",name);++failures;}
}
struct Control {
    const void* const* vtable;
    long strong,weak;
};
static_assert(offsetof(Control,strong)==8 && offsetof(Control,weak)==12);
void Destroy(void*) {++disposals;}
void DeleteThis(void*) {++disposals;}
const void* const functions[]={reinterpret_cast<void*>(&Destroy),reinterpret_cast<void*>(&DeleteThis)};
struct alignas(16) Owned {
    alignas(16) Byte camera[cameraLimit]{};
    alignas(16) Byte layers[cascade*cascades]{};
    Control control{functions,1,1};
};
using System=std::array<Byte,systemBytes>;
struct Fixture {
    alignas(16) System system{};
    alignas(16) Byte sentinel[0x50]{};
    Owned cameras[views];
    Control resource{functions,1,1};
    Byte* Base() noexcept {return system.data();}
    Byte* Slot(unsigned i) noexcept {return Frame::Slot(Base(),i);}
    void Setup(unsigned i,unsigned rva,bool current=true) noexcept;
};
} // namespace

namespace crew {
unsigned char* image=reinterpret_cast<unsigned char*>(0x180000000ull);
const Config& Cfg() noexcept {return settings;}
void Log(const char* format,...) noexcept {
    if(std::strstr(format,"view=unknown"))++unknown;
    if(std::strstr(format,"check record"))++compared;
}
bool RenderFencesPassed(std::uint64_t& n) noexcept {n=fences;return counted;}
namespace picture {
const Modes& Now() noexcept {return modes;}
void ResetWindow() noexcept {++resets;}
std::uint64_t WindowStep() noexcept {return clockStep;}
void Refuse(const char*) noexcept {++refusals;}
} // namespace picture
} // namespace crew

namespace {
void Fixture::Setup(unsigned i,unsigned rva,bool current) noexcept {
    auto* const c=cameras[i].camera;
    auto* const v=Slot(i);
    Set(c,0,reinterpret_cast<std::uintptr_t>(crew::image)+rva);
    Set(c,0x10,c);
    Set(c,0x18,&cameras[i].control);
    Set(c,0xC0,c);
    Set(c,0x178,cameras[i].layers);
    Set<std::uint64_t>(c,0x180,cascades);Set<std::uint64_t>(c,0x188,cascades);
    Set(c,0x208,sentinel);
    if(rva==ghost) {
        Set(c,0xB58,c+0xBF0);
        Set(c,0xBF8,c+0xB50);
        Set(c,0xC00,c);
    }
    if(current) {
        Set(v,8,c);Set(v,16,&cameras[i].control);
    }
    Set(v,0x34,4+i);
    for(auto at:targets)Set(v,at+0x18,&resource);
    Set(v,0x180,&resource);
}
void Basic() {
    auto d=std::make_unique<Fixture>();
    d->Setup(0,ghost);d->Setup(1,0x1768E68);
    Set(d->Base(),0xB28,d->sentinel);
    Set(d->Base(),0x2A0,d->Slot(1)+0x150);
    auto& first=d->cameras[0];
    const System saved=d->system;
    auto* const c=first.camera;
    counted=false;
    Check(!InstallShadow(),"require renderer fence");
    counted=true;
    Check(InstallShadow() && RefreshShadow(nullptr)==Shadow::kBroken,"null owner");
    Check(RefreshShadow(d->Base())==Shadow::kOk && RecordSystem()!=d->Base(),"fresh owner");
    Check(d->system==saved && !c[0x40] && !first.layers[0],"copies did not write any owner");
    auto* const s=static_cast<Byte*>(ShadowSystem());
    auto* const copy=static_cast<Byte*>(ShadowOf(c));
    Check(s && copy && copy!=c && CameraId(copy)==c,"alias is bidirectional");
    Check(CameraId(d.get())==d.get() && !ShadowOf(d.get()) && !ShadowOf(nullptr),"unregistered pointer");
    for(unsigned i=0;i<2;++i) {
        auto* const v=Frame::Slot(s,i);
        Check(Get<void*>(v,8)==ShadowOf(d->cameras[i].camera) && Get<void*>(v,16)==&d->cameras[i].control,
              "two independent aliases use their real control blocks");
        Check(Get<unsigned>(v,0x34)==4+i && d->cameras[i].control.strong==2,"slot and lifetime");
    }
    Check(d->resource.strong==17 && Get<void*>(s,0x2A0)==Frame::Slot(s,1)+0x150,"resources retained and local");
    Check(!Get<void*>(s,0xB10) && !Get<void*>(s,0xB20),"private empty vector");
    const auto* const tree=Get<Byte*>(s,0xB28);
    Check(tree!=d->sentinel && Get<Byte*>(tree,8)==tree && tree[0x19]==1,"private red-black tree nil node");
    Check(!Get<void*>(copy,0x208) && !Get<void*>(copy,0x210),"never borrow mutable UI list");
    Check(Get<Byte*>(copy,0x10)==copy && Get<Byte*>(copy,0xC0)==copy &&
          Get<Byte*>(copy,0xB58)==copy+0xBF0 && Get<Byte*>(copy,0xBF8)==copy+0xB50 &&
          Get<Byte*>(copy,0xC00)==copy,"self references");
    auto* const layers=Get<Byte*>(copy,0x178);
    Check(layers && layers!=first.layers,"independent shadow cascades");
    c[0x220]=54;c[0x24]=33;c[0xB04]=12;
    modes.camera=true;
    copy[0x220]=72;copy[0x24]=41;copy[0xB04]=13;
    CopyProjectionInputs(copy);
    Check(copy[0x220]==72 && copy[0x24]==41 && copy[0xB04]==13 && c[0x220]==54 &&
          c[0x24]==33 && c[0xB04]==12,"private projection cannot be overwritten from the step");
    modes.camera=false;
    CopyProjectionInputs(copy);
    Check(copy[0x220]==54 && copy[0x24]==33 && copy[0xB04]==12,"callback inputs copied");
    copy[0x40]=1;copy[0x70]=2;copy[0xF1]=3;copy[0x1A0]=4;copy[0x190]=5;copy[0x200]=6;
    layers[0]=23;layers[0x80]=45;layers[0x150+0x74]=9;layers[2*cascade-1]=34;
    Check(!c[0x70] && !c[0x190] && !first.layers[0] && !first.layers[0x80],"no early writeback");
    settings.debug=true;
    KeepShadow();
    Check(!ShadowSystem() && !refusals && compared==1,"clean proof");
    ++fences;
    std::uint64_t markerFence=0;
    Check(!KeepMarkerPins(first.camera,markerFence) && KeepMarkerPins(d->Base(),markerFence) &&
          markerFence==fences,"only the same system may extend the command lifetime");
    Check(c[0x40]==1 && c[0x70]==2 && c[0xF1]==3 && c[0x1A0]==4 && c[0x190]==5 && !c[0x200],
          "only projection outputs returned");
    Check(Get<Byte*>(c,0x178)==first.layers && Get<Byte*>(c,0xC0)==c && Get<Byte*>(c,0x208)==d->sentinel &&
          first.layers[0]==23 && first.layers[0x80]==45 && first.layers[0x150+0x74]==9 &&
          first.layers[2*cascade-1]==34,"layers returned without overwriting ownership");
    CollectShadow();
    Check(RefreshShadow(d->Base())==Shadow::kUnavailable && first.control.strong==2 &&
          d->resource.strong==17 && layers[0]==23 && !ShadowSystem(),"do not recycle an in-flight frame");
    ++fences;CollectShadow();
    Check(!KeepMarkerPins(d->Base(),markerFence),"a released camera cannot be borrowed again");
    Check(first.control.strong==1 && d->resource.strong==1,"all references retired once");
    c[0x70]=0;c[0x220]=6;
    Check(RefreshShadow(d->Base())==Shadow::kOk && copy[0x70]==2 && copy[0x220]==6,"retain presentation, refresh inputs");
    CopyProjectionInputs(copy);
    KeepShadow();++fences;
    Check(compared==1,"do not count repeated zero-step frames");
    c[0x70]=12;
    auto& changed=d->cameras[2].control;
    Set(d->Slot(0),16,&changed);
    Check(RefreshShadow(d->Base())==Shadow::kOk && copy[0x70]==12,"different control discards retained values");
    clockStep=60;CopyProjectionInputs(copy);
    KeepShadow();
    DropShadow();
    Check(changed.strong==2 && compared==2 && resets==1,"mission reset leaves in-flight references pinned");
    ++fences;CollectShadow();
    Check(changed.strong==1 && !disposals,"mission release after fence");
}
void Unavailable() {
    Fixture f;f.Setup(0,ghost);f.Setup(1,0x123);
    auto before=f.system;
    for(int n=0;n<2;++n)
        Check(RefreshShadow(f.Base())==Shadow::kUnknownCamera && !ShadowSystem() && !refusals &&
              f.system==before && f.resource.strong==1 && f.cameras[0].control.strong==1,
              "unknown class leaves original intact and revokes partial pins");
    Check(unknown==1,"unknown class logged once");
    f.Setup(1,trace);
    Set(f.Slot(1),8,f.cameras[0].camera);
    Check(RefreshShadow(f.Base())==Shadow::kUnavailable,"aliased native cameras keep original ordering");
    f.Setup(1,trace);
    auto* const second=f.cameras[1].camera;
    Set(second,0xC0,f.cameras[2].camera);
    Check(RefreshShadow(f.Base())==Shadow::kUnavailable,"foreign callback owner");
    Set(second,0xC0,second);
    Set<std::uint64_t>(second,0x188,1);
    Check(RefreshShadow(f.Base())==Shadow::kUnavailable,"short cascade array");
    Set<std::uint64_t>(second,0x188,2);
    f.cameras[1].control.strong=0;
    Check(RefreshShadow(f.Base())==Shadow::kUnavailable && f.cameras[0].control.strong==1 &&
          !f.cameras[1].control.strong,"expired view does not resurrect camera");
    f.cameras[1].control.strong=1;
    Set<std::uint64_t>(f.Base(),0xB30,1);
    Check(RefreshShadow(f.Base())==Shadow::kUnavailable,"a live tree must be cleared by its owner");
    Set<std::uint64_t>(f.Base(),0xB30,0);Set<std::uint64_t>(f.Base(),0xB20,1);
    Check(RefreshShadow(f.Base())==Shadow::kUnavailable,"a live vector must be cleared by its owner");
    Set<std::uint64_t>(f.Base(),0xB20,0);
    Check(RefreshShadow(f.Base())==Shadow::kOk,"can bind again");
    CopyProjectionInputs(ShadowOf(second));
    auto& item=f.cameras[0];
    item.control.strong=1;
    KeepShadow();++fences;CollectShadow();
    Check(!item.control.strong && !item.control.weak && disposals==2,"last owner releases both native counts");
    DropShadow();
}
void Lens() {
    Fixture f;f.Setup(0,ghost);f.Setup(3,trace,false);
    auto& lens=f.cameras[3];
    Check(RefreshShadow(f.Base())==Shadow::kOk,"main view ready");
    auto* l=BindLens(lens.camera,&lens.control);
    Check(l && l!=lens.camera && CameraId(l)==lens.camera && lens.control.strong==2,"lens alias");
    Check(!Get<void*>(f.Slot(3),8) && BindLens(lens.camera,&lens.control)==l,"one lens pin, real viewport stays clear");
    CopyProjectionInputs(l);
    static_cast<Byte*>(l)[0x24]=42;
    KeepShadow();++fences;CollectShadow();
    Check(!refusals && lens.control.strong==1 && !lens.camera[0x24],"scope FOV is deliberately different");
    Set<std::uint64_t>(lens.camera,0x188,1);
    Check(RefreshShadow(f.Base())==Shadow::kOk &&
          BindLens(lens.camera,&lens.control)==lens.camera && !ShadowOf(lens.camera),
          "unsupported late lens preserves original camera");
    KeepShadow();++fences;CollectShadow();
    Check(lens.control.strong==1 && f.resource.strong==1,"declined lens leaves no owner pinned");
    DropShadow();
    Check(RefreshShadow(f.Base())==Shadow::kOk,"start before cancellation");
    AbortShadow();
    Check(!ShadowSystem() && f.resource.strong==1 && f.cameras[0].control.strong==1,
          "revoked pre-submit window releases immediately");
    Check(RefreshShadow(f.Base())==Shadow::kOk,"re-enter after cancellation");
    auto* current=static_cast<Byte*>(ShadowOf(f.cameras[0].camera));
    CopyProjectionInputs(current);
    ++current[0x24];
    KeepShadow();++fences;CollectShadow();
    Check(refusals==1,"a changed projection input refuses the mode");
    DropShadow();
}
} // namespace
int main() {
    Basic();Unavailable();Lens();
    std::printf("picture shadow: %u checks, %u failures\n",checks,failures);
    return failures ? 1 : 0;
}
