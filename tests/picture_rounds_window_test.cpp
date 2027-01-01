// Non-executable in-memory fixture: PE spans from the owner's copy are
// data only. A C++ observer stands in for the final native draw routine.
// Uses the same window, hooks, identity checks and retirement as the DLL.
#include "../src/picture_rounds.cpp"
#include <algorithm>
#include <cstdio>
#include <fcntl.h>
#include <io.h>

namespace {
using namespace crew;
using namespace crew::picture;
namespace feed=crew::snapshot::feed;
using Byte=unsigned char;
std::vector<Byte> memory(0x1800000);
alignas(16) Byte object[0x1350]{},control[16]{},otherCtrl[16]{},sys[0xD00]{};
alignas(16) Byte trail[8*0x30]{};
const Byte* list[]={object};
snapshot::SnapshotBuffer snapshots;
snapshot::FrameView view{};
picture::Modes modes{true,true,true,true};
picture::detail::Windows windows;
Config config{};
std::uint64_t fenceCount=1;
unsigned decisions=0,checks=0,failures=0,registered=0,callsMade=0;
BarrageDrawState observer{};
void* expectedObject=nullptr;
float expectedX=0.f;
unsigned originalIndex=0;
void Check(bool value,const char* description) {
    if(!value){std::printf("FAIL: %s\n",description);++failures;}
    ++checks;
}
template<class T> void Store(Byte* p,const T& x) {std::memcpy(p,&x,sizeof(x));}
template<class T> T Load(const Byte* p) {T x;std::memcpy(&x,p,sizeof(x));return x;}
void __fastcall Drawn(void* self,void* ctx,unsigned pass,const void* camera) {
    ++callsMade;
    Check(ctx==sys && pass==2 && camera==sys+16,"same arguments");
    auto* receiver=static_cast<Byte*>(self);
    if(expectedObject) {
        Check(self==expectedObject,"unmodified original receiver");
        return;
    }
    Check(receiver!=object+0xE90,"private receiver");
    if(receiver==object+0xE90)return;
    Check(Load<float>(receiver+0x1340-0xE90)==expectedX,"recorded head before simulation write");
    auto* ribbon=Load<Byte*>(receiver+0xF60+0x158-0xE90);
    Check(ribbon && ribbon!=trail,"private trail");
    if(!ribbon || ribbon==trail)return;
    Check(Load<float>(ribbon+7*0x30)==expectedX,"recorded newest vertex tracks the cap");
    // This is the legal native colour fade. It must not touch the game.
    std::memset(ribbon+7*0x30+16,0,16);
}
void Defer() {
    // Replace an entry only inside this test's synthetic image. Never
    // call any bytes read from the game.
    auto* const before=original[originalIndex];
    original[originalIndex]=reinterpret_cast<void*>(&Drawn);
    const auto was=callsMade;
    hooks[originalIndex](object+0xE90,sys,2,sys+16);
    Check(callsMade==was+1,"exactly one original submission");
    original[originalIndex]=before;
}
void Update(unsigned tick,bool fresh,float x) {
    if(fresh) {
        windows.Complete(1);
        snapshots.Release();
        snapshot::SnapshotHeader h{};
        h.tick=tick;h.qpc=tick*100;
        Check(snapshots.Begin() && snapshots.Publish(h),"step publication");
        view=snapshots.AcquireLast(tick,.5f);
    }
    Store(sys+0xCE0,tick);Store(object+0x1340,x);
    Store(trail+7*0x30,x);
    Check(windows.Run(),"window callback");
}
void Retire() {++fenceCount;RestoreRounds();}
bool Fixture() {
    if(_setmode(_fileno(stdin),_O_BINARY)==-1)return false;
    for(const auto& code:rounds::functions)
        if(std::fread(image+code.rva,1,code.length,stdin)!=code.length)return false;
    // The actual slots and RTTI are verified independently by the
    // paired PE audit before these addresses are rebased into this arena.
    for(std::size_t i=0;i<count;++i) {
        const auto& k=*approved[i];
        Store(image+k.type+24,image+k.record);
        Store(image+k.table+8,image+k.draw);
        if(k.type==rocket)originalIndex=unsigned(i);
    }
    Store(sys+0x428,list+0);Store(sys+0x438,std::uint64_t(1));
    Store(object,image+rocket);Store(object+0x28,object+0);Store(object+0x30,control+0);
    Store(object+0xE90,image+0x17A3990);
    Store(control+8,1u);Store(control+12,1u);
    Store(otherCtrl+8,1u);Store(otherCtrl+12,1u);
    Store(object+0xF60+0x140,std::uint64_t(8));Store(object+0xF60+0x158,trail+0);
    Store(object+0xF60+0x160,std::uint64_t(8));Store(object+0xF60+0x168,std::uint64_t(8));
    std::memset(trail,0x40,sizeof(trail));
    return true;
}
void Observe() {
    // Represent each of the five *existing* application callbacks by a
    // different data address so a swapped redirect cannot pass the check.
    observer={image+0xE000,image+0xD100,{
        {0x287C2C,0x112C860,image+0xC000},
        {0x287C4E,0x2F5940,image+0xC010},
        {0x287C64,0x2F5940,image+0xC020},
        {0x287DA9,0x1155810,image+0xC030},
        {0x2F5AA1,0x11544F0,image+0xC040}
    }};
    auto* slot=image+0x17A3990+8;
    observer.next=Load<void*>(slot);
    Store(slot,observer.head);
    unsigned n=0;
    for(const auto& link:observer.calls) {
        auto* stub=image+0x9000+16*n++;
        stub[0]=0x48;stub[1]=0xB8;stub[10]=0xFF;stub[11]=0xE0;
        Store(stub+2,link.hook);
        auto* at=image+link.site;
        Check(at[0]==0xE8 && at+5+Load<std::int32_t>(at+1)==image+link.stock,"verified probe call");
        Store(at+1,static_cast<std::int32_t>(stub-(at+5)));
    }
}
}
namespace edf {
bool Readable(const void* p,std::size_t n,bool) noexcept {return p && n && n<0x2000000;}
bool Matches(const unsigned char* a,std::size_t n,const unsigned char* b,std::size_t len) noexcept {
    return !std::memcmp(a+n,b,len);
}
bool ChainVtableSlots(const VtableHook* entries,std::size_t n,const char*) noexcept {
    for(std::size_t i=0;i<n;++i) {
        *entries[i].next=*entries[i].slot;
        *entries[i].slot=entries[i].hook;
    }
    registered+=unsigned(n);
    return true;
}
}
namespace crew {
unsigned char* image=memory.data();
const Config& Cfg() noexcept {return config;}
void Log(const char*,...) noexcept {}
bool RenderFencesPassed(std::uint64_t& n) noexcept {n=fenceCount;return true;}
BarrageDrawState BarrageDrawObserver() noexcept {return observer;}
namespace picture {
const Modes& Now() noexcept {return modes;}
void* RecordSystem() noexcept {return sys;}
std::uint32_t Epoch() noexcept {return ::windows.Epoch();}
std::uint64_t WindowStep() noexcept {return ::windows.Step();}
bool AtWindow(WindowFn callback) noexcept {return ::windows.Add(callback);}
unsigned PictureCameras(const PictureCamera** out) noexcept {
    static PictureCamera camera{};*out=&camera;return 1;
}
void Refuse(const char*) noexcept {++decisions;ResetRounds();::windows.Reset();}
}
namespace snapshot {
const unsigned char* CaptureSystem() noexcept {return sys;}
namespace feed {
const FrameView& View() noexcept {return view;}
}
}
}
int main() {
    config.debug=1;
    if(!Fixture())return 2;
    Check(!InstallRounds() && !registered,"no receiver changes when the experiment is off");
    config.enabled=true;config.pictureSplit=1;config.frameRateCap=170;
    config.snapshotProbe=1;Check(!InstallRounds() && !registered,"independent reader excludes hooks");
    config.snapshotProbe=0;
    image[0x287B70]^=1;
    Check(!InstallRounds() && !registered,"changed drawable rejected before installation");
    image[0x287B70]^=1;
    Check(InstallRounds() && registered==count && Owners(false),"original ownership");
    if(!installed)return 1;
    Observe();
    Check(Owners(false),"known five probe sites and chain");
    const auto previous=observer.next;
    observer.next=observer.head;Check(!Owners(false),"chain lost its predecessor");observer.next=previous;
    image[0x9012]^=1;Check(!Owners(false),"redirect changed after installation");image[0x9012]^=1;
    image[0x287C70]^=1;Check(!Owners(false),"modification between sites");image[0x287C70]^=1;

    expectedObject=object+0xE90;
    Update(1,true,5);Defer();
    Check(!RoundsPublished(Epoch()),"binding is not a publication");
    DrawRounds(1.f);expectedX=5.f;expectedObject=nullptr;Defer();Retire();
    Update(2,true,15);DrawRounds(.5f);
    Check(RoundsPublished(Epoch()) && !RoundsPublished(Epoch()-1),"only the published lease is visible");
    Store(object+0x1340,100.f);Store(trail+7*0x30,100.f);expectedX=10.f;
    Defer();
    Check(Load<float>(object+0x1340)==100.f && Load<float>(trail+7*0x30)==100.f &&
          trail[7*0x30+16]==0x40,"no writes to live data");
    Retire();
    Check(!RoundsPublished(Epoch()),"retirement ends the publication");
    Update(2,false,15);DrawRounds(.75f);expectedX=12.5f;Defer();
    config.smokeProbe=true;expectedObject=object+0xE90;Defer();config.smokeProbe=false;
    ResetRounds();Defer();Check(!RoundsPublished(Epoch()),"quarantined packet cannot authorize later passes");
    Check(Load<unsigned>(control+12)>1,"reset does not release a pending window");
    Retire();Check(Load<unsigned>(control+12)==1,"retired identity");
    Update(3,true,20);DrawRounds(1.f);expectedObject=nullptr;expectedX=20.f;Defer();Retire();
    Store(object+0x30,otherCtrl+0);
    Update(4,true,30);DrawRounds(.25f);expectedX=30;Defer();Retire();
    object[0x18]=4;
    Update(5,true,40);DrawRounds(.25f);expectedObject=object+0xE90;Defer();Retire();
    object[0x18]=0;
    Store(object,image+0x17A1C10);
    Update(6,true,50);DrawRounds(.5f);Defer();
    Check(!RoundsPublished(Epoch()) && store->unsupported==1 && !store->frame.Stats().seen,"unsupported class cannot earn a binding");
    Retire();
    Check(!decisions,"valid flight and exclusions");
    Store(object,image+rocket);
    Store(object+0xF60+0x168,std::uint64_t(4097));
    Update(7,true,55);DrawRounds(.5f);Defer();
    Check(!RoundsPublished(Epoch()) && !decisions,"oversize strip retains the original receiver only");
    Retire();Store(object+0xF60+0x168,std::uint64_t(8));
    Update(8,true,60);DrawRounds(.5f);
    RestoreRounds();Defer();Check(decisions==1 && Load<unsigned>(otherCtrl+12)>1,"missing fence holds packet");
    Retire();Check(Load<unsigned>(otherCtrl+12)==1,"delayed completion after reset");
    Update(9,true,70);
    image[0x9012]^=1;DrawRounds(.5f);Defer();
    Check(decisions==2 && !published.load(),"late foreign owner also rejected before publication");
    windows.Complete(1);Check(!windows.Run() && decisions==3,"late foreign owner revokes the window");
    Defer();ResetRounds();snapshots.Release();
    std::printf("picture_rounds_window: %u checks, %u callbacks, %u failures\n",checks,callsMade,failures);
    return failures ? 1 : 0;
}
