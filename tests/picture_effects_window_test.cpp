// The real recording callback, full-takeover gate, position adjustment and
// retirement. Input spans from the owner's PE are read as non-executable
// data. No mod loader, native call, vtable hook, window or game process.
#include "../src/picture_effects.cpp"
#include <cstdio>
#include <cstdarg>
#include <fcntl.h>
#include <io.h>

namespace {
using namespace crew;
using namespace crew::picture;
using particle_ring::Emitter;
using particle_ring::Entry;
using particle_ring::Snapshot;
using gpufx::Instance;
using Cards=std::array<Instance,4>;

int checks=0,failures=0;
void Check(bool pass,const char* why) {
    ++checks;if(!pass){++failures;std::printf("FAIL %s\n",why);}
}
std::vector<unsigned char> bytes(0x1800000);
alignas(16) unsigned char systemData[0xD00]{},control[16]{},other[16]{};
struct Actor {
    unsigned char header[0x1A0]{};
    Emitter emitter{};
    float matrix[16]{};
} actor;
static_assert(offsetof(Actor,emitter)==coreAt && offsetof(Actor,matrix)==worldAt);
Emitter& source=actor.emitter;
Entry entries[4]{};
Snapshot original[4]{},second[4]{};
const void* objects[]{&actor};
Config config{};
Modes modes{true,true,true,true};
picture::detail::Windows windows;
PictureCamera camera{};
std::uint64_t fences=0;
std::uint32_t approved=0;
bool owns=true;
unsigned reads=0,withdrawals=0;
snapshot::Snapshot pinned[2]{};
snapshot::FrameView view{};
unsigned tick=0;

template<class T> void Store(void* dest,std::size_t offset,T value) {
    std::memcpy(static_cast<unsigned char*>(dest)+offset,&value,sizeof(value));
}
bool Init() {
    if(_setmode(_fileno(stdin),_O_BINARY)==-1)return false;
    for(const auto& c:signatures)
        if(std::fread(image+c.start,1,c.length,stdin)!=c.length)return false;
    Store(image,type+24,image+0x3025F0);
    Store(systemData,0x428,objects+0);
    Store(systemData,0x438,std::uint64_t(1));
    Store(&actor,0,image+type);Store(&actor,receiver,image+renderTable);
    Store(&actor,edf::kSelf,&actor);Store(&actor,edf::kSelfCtrl,control+0);
    for(auto p:{control,other}){Store(p,8,1);Store(p,12,1);}
    for(unsigned i=0;i<4;++i) {
        actor.matrix[i*5]=1.f;
        auto& p=entries[i];
        p.remaining=100;p.velocity[0]=float(i+1);p.velocity[1]=2.f;
        p.draw.position[0]=10.f*float(i);
        p.draw.position[3]=p.draw.size=1.f;
    }
    actor.matrix[12]=100.f;
    source.entries=entries;source.out=original;
    source.count=source.capacity=source.room=4;source.first=3;source.frames=2;source.drag=1.f;
    return true;
}
// The mock feed owns both objects and fills their headers before lending
// them to a window. It never competes with the production snapshot reader.
void Record(bool step,float phase,bool rounds=true) {
    if(step) {
        ++tick;windows.Complete(1);
        Store(systemData,0xCE0,tick);
    }
    particle_ring::Prepare(source);
    view={};
    auto& now=const_cast<snapshot::SnapshotHeader&>(pinned[1].Header());
    auto& prior=const_cast<snapshot::SnapshotHeader&>(pinned[0].Header());
    now.tick=tick;prior.tick=tick?tick-1:0u;
    view={tick>1?&pinned[0]:nullptr,&pinned[1],phase,tick>1?1u:0u,false};
    Check(windows.Run(),"window opened");
    approved=rounds?windows.Epoch():0;
    ProjectParticles(phase);
}
Cards Input() {
    Cards cards{};
    const gpufx::SnapshotTransform transform(actor.matrix);
    for(unsigned i=0;i<4;++i) {
        float at[4];transform.Position(source.out[i].position,at);
        std::memcpy(cards[i].pos,at,sizeof(cards[i].pos));
        cards[i].size=1.2f;cards[i].soft=3.f;cards[i].rot=.6f;
        cards[i].color[0]=.4f;cards[i].emissive=-4.f;
    }
    return cards;
}
void Transfer(Cards& out,int mode=1,bool standalone=true,int count=4) {
    ApplyParticleWindow(mode,standalone,&source,source.out,source.count,source.written,actor.matrix,out.data(),count);
}
void Original(int mode=1,bool standalone=true,int count=4) {
    const auto originalCards=Input();
    auto out=originalCards;
    Transfer(out,mode,standalone,count);
    Check(!std::memcmp(out.data(),originalCards.data(),sizeof(out)),"refused route remains byte identical");
}
void Expected(float phase,unsigned frozen=UINT32_MAX) {
    auto expected=Input(),out=expected;
    for(unsigned i=0;i<4;++i) {
        const auto& live=entries[(source.first+i)%4];
        if(i!=frozen)for(unsigned k=0;k<3;++k)expected[i].pos[k]-=live.velocity[k]*(1.f-phase);
    }
    auto before=actor;
    Snapshot a[4];std::memcpy(a,source.out,sizeof(a));
    Transfer(out);
    Check(!std::memcmp(expected.data(),out.data(),sizeof(out)),"only private xyz changed in source order");
    Check(!std::memcmp(&before,&actor,sizeof(before)) && !std::memcmp(a,source.out,sizeof(a)),"no native write");
}
void EndFrame() {++fences;FinishParticles();approved=0;}
} // namespace

namespace edf {
bool Readable(const void* p,std::size_t n,bool) noexcept {return p && n>0;}
}
namespace stepobj {const void* ControlOf(const void*) noexcept {return nullptr;}}
namespace crew {
unsigned char* image=bytes.data();
const Config& Cfg() noexcept {return config;}
void Log(const char* text,...) noexcept {
    if(std::strstr(text,"particleSubset partial=1 refused="))++withdrawals;
}
bool RenderFencesPassed(std::uint64_t& n) noexcept {n=fences;return true;}
namespace gpufx {bool OwnsParticleDraw() noexcept {return owns;}}
namespace snapshot {
const unsigned char* CaptureSystem() noexcept {return systemData;}
namespace feed {
const FrameView& View() noexcept {++reads;return view;}
}
}
namespace picture {
const Modes& Now() noexcept {return modes;}
void* RecordSystem() noexcept {return systemData;}
std::uint32_t Epoch() noexcept {return ::windows.Epoch();}
std::uint64_t WindowStep() noexcept {return ::windows.Step();}
bool AtWindow(WindowFn fn) noexcept {return ::windows.Add(fn);}
unsigned PictureCameras(const PictureCamera** out) noexcept {*out=&::camera;return 1;}
bool RoundsPublished(std::uint32_t epoch) noexcept {return epoch && epoch==approved && epoch==Epoch();}
}
}

int main() {
    if(!Init())return 2;
    config.enabled=true;config.debug=1;config.gpuFx=true;config.gpuFxNative=1;
    InstallParticleWindow();
    image[signatures[0].start]^=1;
    Check(!Layout(),"changed layout must be refused");
    image[signatures[0].start]^=1;
    Check(Layout(),"supported actor layout");
    SelectParticleWindow(false);
    Record(true,.25f);Original();EndFrame();
    Check(!reads,"no collection when disabled");
    for(int mode:{0,2}) {
        config.gpuFxNative=mode;SelectParticleWindow(true);
        Record(true,.5f);Original(mode);EndFrame();
        Check(!reads,"non-takeover and split modes do not collect");
    }
    config.gpuFxNative=1;
    SelectParticleWindow(true);
    Record(true,.25f);Original();EndFrame();  // first binding, no private baseline
    particle_ring::Update(source);
    Record(true,.25f);
    Check(reads==2 && published.load()==Epoch(),"one shared feed observation per recording");
    Original(0);Original(2);Original(1,false);Original(1,true,3);
    auto bad=Input();bad.back().pos[1]=37.f;
    const auto before=bad;Transfer(bad);
    Check(!std::memcmp(&bad,&before,sizeof(bad)),"last row mismatch refuses entire batch");
    const auto good=Input();
    auto different=good;
    auto unchanged=[&]() {return !std::memcmp(&different,&good,sizeof(good));};
    ApplyParticleWindow(1,true,&source,second,4,4,actor.matrix,different.data(),4);
    Check(unchanged(),"same core with a new snapshot address");
    ApplyParticleWindow(1,true,&source,source.out,3,4,actor.matrix,different.data(),4);
    Check(unchanged(),"live count changed");
    actor.matrix[12]+=1.f;
    ApplyParticleWindow(1,true,&source,source.out,4,4,actor.matrix,different.data(),4);
    Check(unchanged(),"object matrix changed");
    actor.matrix[12]-=1.f;
    Expected(.25f);
    approved=0;Original();EndFrame();

    source.out=second;  // the recording can move without advancing the simulation
    Record(false,.75f);Expected(.75f);EndFrame();
    Record(false,1.f);Original();EndFrame();
    Record(true,.5f);Original();EndFrame();  // skipped by ParticleThrottle
    particle_ring::Update(source);
    entries[0].remaining=100; // a replacement at the same ring slot is a birth, not an old particle
    Record(true,.5f);Expected(.5f,1);EndFrame();

    particle_ring::Update(source);
    Store(&actor,edf::kSelfCtrl,other+0);
    Record(true,.5f);Original();EndFrame();
    Check(At<unsigned>(control,12)==1 && At<unsigned>(other,12)==2,"old identity released and new identity held");
    particle_ring::Update(source);
    ::camera.cut=true;
    Record(true,.25f);Original();EndFrame();
    ::camera.cut=false;
    particle_ring::Update(source);
    ::camera.foreign=true;
    Record(true,.25f);Original();EndFrame();
    ::camera.foreign=false;
    particle_ring::Update(source);
    Record(true,.25f,false);Original();EndFrame();
    particle_ring::Update(source);
    Record(true,.25f);Original();EndFrame();  // no reuse across a rejected round window
    particle_ring::Update(source);
    Record(true,.25f);Expected(.25f);
    ResetParticles();Original();EndFrame();
    Check(At<unsigned>(other,12)==1,"pending storage retired after the fence");
    particle_ring::Update(source);Record(true,.5f);Original();EndFrame();
    particle_ring::Update(source);Record(true,.5f);Expected(.5f);
    FinishParticles();  // no fence
    Check(withdrawals==1 && !published.load(),"failed handoff withdraws publication");
    Original();EndFrame();
    Check(At<unsigned>(other,12)==1,"no leaked weak control");
    std::printf("particle subset window: %d/%d checks passed\n",checks-failures,checks);
    return failures?1:0;
}
