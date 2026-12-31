#include "../src/crowd_pose.cpp"
#include <array>
#include <cstdarg>
#include <cstdlib>
#include <random>
#include <vector>

namespace crew {
unsigned char* image=nullptr;
Config settings=[]{Config c{};c.crowdPose=true;return c;}();   // shipped off
bool installedMT=true;
unsigned flushes=0;
char lastLog[2048]{};
const Config& Cfg() noexcept {return settings;}
void Log(const char* format,...) noexcept {
    va_list args;
    va_start(args,format);
    std::vsnprintf(lastLog,sizeof lastLog,format,args);
    va_end(args);
}
bool ObjectUpdateWorkersReady() noexcept {return installedMT;}
void FlushObjectUpdates() noexcept {++flushes;}
}

namespace crew::crowdpose {
namespace {
using namespace native_bones;
unsigned checks=0;
void Check(bool ok,int line) {
    ++checks;
    if(!ok){std::printf("failed line %d: %s\n",line,lastLog);std::exit(1);}
}
#define CHECK(x) Check((x),__LINE__)
constexpr unsigned ants=500,bones=27;
struct alignas(16) Ant {
    unsigned char raw[0x1060]{};
    unsigned char records[bones*kStride]{};
    unsigned char* Model(){return raw+kModel;}
    float* Matrix(){return reinterpret_cast<float*>(raw+kTransform);}
    void Bind(){Put<unsigned char*>(Model(),0x10,records);}
};
struct Scene {
    unsigned char system[0x460]{};
    void* items[ants]{};
    std::vector<Ant> initial,expected,actual;

    Scene():initial(ants) {
        std::mt19937 rng(4242);
        std::uniform_real_distribution<float> number(-1.0f,1.0f);
        for(auto& a:initial) {
            Put<unsigned char*>(a.raw,0,image+kAntTable);
            Put<std::uint64_t>(a.Model(),0x20,bones);
            Put<int>(a.records,0x14,1);
            Put<int>(a.records,0x20,-1);
            for(unsigned i=0;i<16;++i)a.Matrix()[i]=number(rng);
            for(unsigned i=0;i<bones;++i) {
                auto* bone=a.records+i*kStride;
                bone[kOwnedLocally]=i%5 ? 1 : 0;
                Put<int>(bone,kParent,i ? std::uniform_int_distribution<int>(0,static_cast<int>(i)-1)(rng) : -1);
                for(unsigned j=0;j<64;j+=4) {
                    Put<float>(bone,kLocal+j,number(rng));
                    Put<float>(bone,kWorld+j,number(rng));
                }
            }
        }
        // Take the reference while the original tail jump still targets the native kernel.
        expected=initial;
        for(auto& a:expected) {
            a.Bind();
            reinterpret_cast<BuildFn>(image+kBuild)(a.Model(),a.Matrix());
        }
        Put<void**>(system,0x448,items);
        Put<std::uint64_t>(system,0x458,ants);
        Rewind();
    }
    void Rewind() {
        actual=initial;
        for(unsigned i=0;i<ants;++i) {
            actual[i].Bind();
            items[i]=actual[i].raw;
        }
    }
    void Compare(unsigned i) {
        const auto& a=actual[i];
        auto& ref=expected[i];
        Put<const unsigned char*>(ref.Model(),0x10,a.records);
        CHECK(!std::memcmp(a.raw,ref.raw,sizeof a.raw));
        CHECK(!std::memcmp(a.records,ref.records,sizeof a.records));
    }
};

void Filters(Ant a) {
    unsigned char parts[256*0xC0]{};
    const auto table=image+kAntTable;
    CHECK(Plain(a.raw,table));
    CHECK(!Plain(nullptr,table));
    CHECK(!Plain(a.raw,table+1));
    for(unsigned offset:{0x38u+7,0x18u,kDeath,kContainer+0xF0+7}) {
        a.raw[offset]=4;
        CHECK(!Plain(a.raw,table));
        a.raw[offset]=0;
    }
    Put<std::uint64_t>(a.raw,kContainer+0x88,256);
    CHECK(!Plain(a.raw,table));
    Put<unsigned char*>(a.raw,kContainer+0x78,parts);
    CHECK(Plain(a.raw,table));
    Put<int>(parts,255*0xC0+0x9C,4);
    CHECK(!Plain(a.raw,table));
    Put<int>(parts,255*0xC0+0x9C,1);
    Put<std::uint64_t>(a.raw,kContainer+0x88,257);
    CHECK(!Plain(a.raw,table));

    void* entries[70]{};
    unsigned pos=0;
    entries[0]=entries[1]=entries[65]=entries[66]=parts;
    State marks[400];
    std::fill_n(marks,400,State::ready);
    CHECK(Seek(nullptr,nullptr,0,pos,parts)==-1 && !pos);
    CHECK(Seek(entries,marks,70,pos,parts)==0 && pos==1);
    CHECK(Seek(entries,marks,70,pos,parts)==1 && pos==2);
    CHECK(Seek(entries,marks,70,pos,parts)==65 && pos==66);
    CHECK(Seek(entries,marks,70,pos,parts)==66 && pos==67);
    pos=2;
    entries[65]=nullptr;
    CHECK(Seek(entries,marks,70,pos,parts)==-1 && pos==2);
    // 300 objects of the map before the ants, 100 more between two of them.
    void* world[400]{};
    int crowd[3];
    std::fill_n(marks,400,State::stock);
    const unsigned at[]={300,301,399};
    for(int k=0;k<3;++k){world[at[k]]=&crowd[k];marks[at[k]]=State::ready;}
    pos=0;
    CHECK(Seek(world,marks,400,pos,parts)==-1 && pos==300);
    for(int k=0;k<3;++k)CHECK(Seek(world,marks,400,pos,&crowd[k])==static_cast<int>(at[k]) && pos==at[k]+1);
    CHECK(Seek(world,marks,400,pos,&crowd[2])==-1 && pos==400);
}

void Reject(Ant& a) {
    const auto before=a;
    CHECK(!BuildWorldFrom(a.Model(),a.Matrix()));
    CHECK(!std::memcmp(&a,&before,sizeof a));
}

void Signatures() {
    const unsigned calls[]={kStepCall,kPhysicsCall,kBuildCall};
    unsigned char saved[3][5];
    for(unsigned i=0;i<3;++i)std::memcpy(saved[i],image+calls[i],5);
    installedMT=false;
    CHECK(!Install());
    installedMT=true;
    auto damage=[&](unsigned rva) {
        auto* p=image+rva;
        const unsigned char before=*p,after=before^1;
        CHECK(edf::PatchCode(p,&before,&after,1));
        CHECK(!Install());
        CHECK(*p==after);
        for(unsigned i=0;i<3;++i)for(unsigned j=0;j<5;++j)
            CHECK(image[calls[i]+j]==(calls[i]+j==rva ? after : saved[i][j]));
        CHECK(edf::PatchCode(p,&after,&before,1));
    };
    for(const auto& s:signatures)for(unsigned j=0;j<s.size;++j)damage(s.rva+j);
    for(unsigned j=0;j<8;++j)damage(kAntTable+0x168+j);
    // target_grid.cpp takes the slot-5 call before this module installs (module_table.h: kBeforeAppInit, then kFeatures).
    constexpr unsigned char stockSlot[]={0xFF,0x50,0x28,0x80,0x4F,0x18,0x08},gridSlot[]={0xE8,1,2,3,4,0x90,0x90};
    CHECK(edf::PatchCode(image+0x119940D,stockSlot,gridSlot,sizeof gridSlot));
    CHECK(Install());
    CHECK(edf::PatchCode(image+0x119940D,gridSlot,stockSlot,sizeof gridSlot));
    for(unsigned i=0;i<3;++i)CHECK(std::memcmp(saved[i],image+calls[i],5)!=0);
}

void Sweep(Scene& scene) {
    auto& a=scene.actual[0];
    Reject(a);
    CHECK(InstallNativeBoneUpdate()==3);
    for(unsigned i=0;i<ants;++i) {
        auto& ant=scene.actual[i];
        CHECK(BuildWorldFrom(ant.Model(),ant.Matrix()));
        scene.Compare(i);
    }
    Ant bad=scene.initial[0];
    Reject(bad);
    bad.Bind();
    Put<std::uint64_t>(bad.Model(),0x20,0x80000000ull);
    Reject(bad);
    Put<std::uint64_t>(bad.Model(),0x20,bones);
    Put<int>(bad.records,0x20,bones+1);
    Reject(bad);
    Put<int>(bad.records,0x14,5);
    Put<int>(bad.records,0x20,4);
    Reject(bad);
    Signatures();
    for(int limit:{1,2,4,8}) {
        workers::SetLimit(limit);
        scene.Rewind();
        Prepare(scene.system,{});
        CHECK(active && !failed);
        for(unsigned i=0;i<ants;++i) {
            CHECK(states[i]==State::ready);
            scene.Compare(i);
        }
    }
}

void Consume(Scene& scene) {
    // The last ant is made a ragdoll by an earlier one of the same loop: its prepared pose must not be used.
    static unsigned char ragdoll[0xC0]{};
    Put<int>(ragdoll,0x9C,4);
    for(unsigned i=0;i<ants;++i) {
        auto& a=scene.actual[i];
        if(i==0)a.raw[kTransform]^=1;
        if(i==1)a.raw[kDeath]=1;
        if(i==ants-1) {
            Put<unsigned char*>(a.raw,kContainer+0x78,ragdoll);
            Put<std::uint64_t>(a.raw,kContainer+0x88,1);
        }
        if(i==257) a.records[kStride+kWorld]^=1;
        a.Model()[0xB0]=0;
        PhysicsPose(a.raw+kContainer);
        CHECK(ready==(i==1 || i==ants-1 ? nullptr : a.raw));
        BuildPose(a.Model(),a.Matrix());
        CHECK(a.Model()[0xB0]==(i<2 || i==257 || i==ants-1));
        CHECK(!std::memcmp(a.records+kWorld,a.Matrix(),64));
    }
    CHECK(totals.used==497 && totals.late==2 && totals.moved==1 && totals.stock==3);
    CHECK(totals.probed==1 && totals.stale==1);
    scene.Compare(257);
    // Outside the object loop the list may be freed: nothing of it is read.
    Prepare(scene.system,{});
    CHECK(active);
    EndWindow();
    list=reinterpret_cast<void* const*>(std::uintptr_t{1});
    count=ants;
    const auto before=totals;
    PhysicsPose(scene.actual[0].raw+kContainer);
    CHECK(!ready && !active);
    BuildPose(scene.actual[0].Model(),scene.actual[0].Matrix());
    CHECK(!std::memcmp(&before,&totals,sizeof before));
    EndWindow();
    CHECK(!list && !count);
    settings.crowdPose=false;
    Prepare(scene.system,{});
    CHECK(!active);
    settings.crowdPose=true;
    Prepare(scene.system,{0,1,2,1});
    CHECK(!active);
    // Off segment, then this item's own; steps 60..239 and 300..479 count (step_ab_logic.h).
    stepab::meter.scale={1,1};
    settings.stepAb=1|2;   // enlist is not installed here: left out
    stepab::Begin(10,ants);
    Prepare(scene.system,{});
    CHECK(!active && !stepab::On(stepab::Item::crowdPose));
    stepab::End();
    stepab::Begin(70,ants);
    Prepare(scene.system,{});
    auto& ant=scene.actual[0];
    PhysicsPose(ant.raw+kContainer);
    BuildPose(ant.Model(),ant.Matrix());
    stepab::Mark(stepab::Window::physics);
    stepab::End();
    stepab::Begin(250,ants);
    CHECK(std::strstr(lastLog,"STEPAB seg=0 on=off steps=1 objects=500 ")!=nullptr);
    CHECK(std::strstr(lastLog,"pose used=0 stock=1")!=nullptr);
    Prepare(scene.system,{});
    CHECK(active);
    stepab::End();
    stepab::Reset();
    CHECK(!active && !tracking && !ready);
    settings.stepAb=0;
}

void Faulted(Scene& scene) {
    scene.Rewind();
    auto* page=VirtualAlloc(nullptr,4096,MEM_COMMIT|MEM_RESERVE,PAGE_NOACCESS);
    CHECK(page!=nullptr);
    Put<void*>(scene.actual[32].Model(),0x10,page);
    Prepare(scene.system,{});
    CHECK(failed && !active && totals.faults==1);
    CHECK(std::strstr(lastLog,"CROWDPOSE FAULT 0xC0000005 at 32")!=nullptr);
    for(unsigned i=0;i<ants;++i) {
        if(i>=32 && i<32+kGrain)CHECK(states[i]==State::stock);
        else {
            CHECK(states[i]==State::ready);
            scene.Compare(i);
        }
    }
    scene.actual[32].Bind();
    CHECK(VirtualFree(page,0,MEM_RELEASE));
    const auto prior=flushes;
    stepab::Reset();
    Prepare(scene.system,{});
    CHECK(!active && failed && flushes==prior);
}
}

int Run(const char* path) {
    if(!path || !*path || GetFileAttributesA(path)==INVALID_FILE_ATTRIBUTES)return 77;
    image=reinterpret_cast<unsigned char*>(LoadLibraryExA(path,nullptr,DONT_RESOLVE_DLL_REFERENCES));
    CHECK(image!=nullptr);
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
    CHECK(nt->FileHeader.TimeDateStamp==0x678CCB46);
    Scene scene;
    Filters(scene.actual[0]);
    Sweep(scene);
    Consume(scene);
    Faulted(scene);
    workers::Shutdown();
    std::printf("crowd_pose: %u assertions, 500 native references, limits 1/2/4/8\n",checks);
    return 0;
}
}
int main(int argc,char** argv) {
    return crew::crowdpose::Run(argc>1 ? argv[1] : nullptr);
}
