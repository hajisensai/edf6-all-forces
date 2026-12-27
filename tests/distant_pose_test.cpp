// Exercise the shipping registry with synthetic, held soldier identities.
// No native patches, game or GPU required. --bench includes selection,
// lookup, per-pass verification, interpolation and exact fallback.
#define EDF6_TEST_DISTANT_POSE 1
#include "distant_pose.h"
#include "native_bone_range.h"
#include "edf_layout.h"
#include "distant_pose_runtime.inc"
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
#include <vector>

namespace crew {
namespace {
Config config;
unsigned hints=1;
const unsigned char* soldiers[512]{};
unsigned crowd=0;
unsigned char players[2]{};
bool zoom=false,paused=false,thermalView=false,capturingHeat=false;
SceneStep tick{players,0,42};
}
unsigned char* image=nullptr;
const Config& Cfg() noexcept {return config;}
void Log(const char*,...) noexcept {}
const wchar_t* WeaponFile(const unsigned char* o,std::size_t* length) noexcept {
    const auto name=At<const wchar_t*>(o,8);
    *length=name ? std::wcslen(name) : 0;
    return name;
}
int LocalPlayers(unsigned char** out,int most) noexcept {
    if(most<2)return 0;
    out[0]=players;out[1]=players+1;
    return static_cast<int>(hints);
}
bool InfantryScopeNow(InfantryScopeCue*) noexcept {return zoom;}
bool GamePaused() noexcept {return paused;}
SceneStep SceneStepNow() noexcept {return tick;}
namespace thermal {
Status GetStatus(const void* h) noexcept {
    Status status{};
    if(thermalView && h==players+1)status.requested=Mode::whiteHot;
    return status;
}
bool WantsCapture() noexcept {return capturingHeat;}
}
namespace perfcensus {
unsigned CollectTeamObjects(int team,const unsigned char** out,unsigned most) noexcept {
    unsigned n=0;
    for(unsigned i=0;i<crowd && n<most;++i)if(At<int>(soldiers[i],kTeam)==team)out[n++]=soldiers[i];
    return n;
}
}
}

namespace {
using namespace crew;
using namespace crew::distant;
int checks=0;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok){std::printf("FAIL: %s\n",why);std::exit(1);}
}
struct Actor {
    alignas(16) unsigned char human[0x1B00]{};
    alignas(16) unsigned char ctrl[16]{};
    std::vector<unsigned char> records;
    std::vector<float> pose;
    int count;
    std::size_t base=0x900;
    unsigned char* Inst() noexcept {return human+base;}
    void Creature(unsigned table,const wchar_t* name) noexcept {
        std::memcpy(human+0x6D0,Inst(),0x40);base=0x6D0;
        Put<void*>(human,0,image+table);
        Put<const wchar_t*>(human,8,name);
        Put<int>(human,kTeam,1);
        Put<float>(human,0xEB0,1.5f);
    }
    explicit Actor(int n,float distance):records(n*native_bones::kStride),pose(n*16),count(n) {
        Put<void*>(human,0,image+0x17CDF28);
        Put<void*>(human,kSelf,human);Put<void*>(human,kSelfCtrl,ctrl);
        Put<int>(ctrl,8,1);Put<int>(ctrl,12,1);
        Put<int>(human,kTeam,kTeamFriend);Put<float>(human,kHp,200.f);
        human[0x711]=2;
        Put<void*>(Inst(),0,human+100);
        Put<void*>(Inst(),0x10,records.data());
        Put<std::uint64_t>(Inst(),0x20,n);
        Put<float*>(Inst(),0x30,pose.data());
        Put<float>(human,kPosition,distance);
        for(int i=0;i<n;++i) {
            auto* const record=records.data()+i*native_bones::kStride;
            for(int j=0;j<16;j+=5) {
                Put<float>(record,0x30+j*sizeof(float),1.f);
                pose[16*i+j]=1.f;
            }
            pose[16*i+12]=distance;
        }
    }
    void Raw(float* out) const noexcept {native_bones::PaletteAvx(records.data(),pose.data(),out,count);}
    static void __fastcall UploadCheck(unsigned char* buffer,void* dst,const float* data) {
        const auto n=At<int>(buffer-0x48,0x20);
        std::memcpy(dst,data,static_cast<std::size_t>(n)*48);
    }
    bool Visual(float* out) noexcept {return Submit(Inst(),records.data(),pose.data(),count,out,&UploadCheck);}
    static void __fastcall Reenter(unsigned char*,void* ctx,const float* data) {
        float nested[48*12]{};
        auto* actor=static_cast<Actor*>(ctx);
        std::array<float,kUploadBones*12> all;
        std::memcpy(all.data(),data,sizeof(all));
        Check(!actor->Visual(nested) && !std::memcmp(all.data(),data,sizeof(all)),
              "nested upload preserves all 1,024 borrowed rows");
        Check(std::all_of(all.begin()+actor->count*12,all.end(),[](float x){return x==0.f;}),
              "the native upload can read to its declared end");
    }
};

void VerifyKernels() {
    {
        Storage input{};
        Staging transfer;
        std::fill_n(input.shown,kMaxBones*12,2.f);
        for(int n:{kMaxBones,16,100,32,kMaxBones,31}) {
            const auto* staged=transfer.Prepare(input,n);
            Check(staged && !std::memcmp(staged,input.shown,std::size_t(n)*48),"all display bytes staged");
            Check(std::all_of(staged+n*12,staged+kUploadBones*12,[](float v){return v==0;}),
                  "shorter actor clears previous upload tail");
        }
        Check(!transfer.Prepare(input,kMaxBones+1) && !transfer.Prepare(input,0),"reject invalid staging length");
        constexpr auto saved=std::size_t(kRows)*(kUploadBones-kMaxBones)*48-sizeof(Staging);
        static_assert(saved>19u*1024u*1024u);
        std::printf("pose staging: %zu bytes reserved per registry avoided\n",saved);
    }
    std::array<float,kMaxBones*12+1> first{},last{},out{};
    const float a[16]={},b[16]={0,0,0,0,0,0,0,0,0,0,0,0,.5f,-1.f,2.f,1.f};
    const float live[16]={0,0,0,0,0,0,0,0,0,0,0,0,3.f,-2.f,1.f,1.f};
    for(int count:{16,17,47,48,127,128,191,192}) {
        const int n=count*12;
        for(int i=1;i<=n;++i)first[i]=(i%77)*.125f;
        last=first;
        bool identical=false;
        Check(Clip::Smooth(first.data()+1,last.data()+1,count,identical) && identical,"identical endpoints");
        last[n]+=.125f;
        Check(Clip::Smooth(first.data()+1,last.data()+1,count,identical) && !identical,"odd or even end detected");
        for(int i=1;i<=n;++i)last[i]=first[i]+(i%3-1)*.125f;
        for(float ratio:{0.f,.125f,.5f,.875f,1.f}) {
            Clip::DrawRows(first.data()+1,last.data()+1,out.data()+1,a,b,live,count,ratio);
            bool correct=true;
            for(int i=1;i<=n;++i) {
                const int row=(i-1)%12/4;
                const float translation=i%4 ? 0.f : live[12+row]-ratio*b[12+row];
                if(out[i]!=(first[i]+(last[i]-first[i])*ratio)+translation)correct=false;
            }
            Check(correct,"packed AVX interpolation equals scalar, including tail");
        }
        last[n]=std::numeric_limits<float>::quiet_NaN();
        Check(!Clip::Smooth(first.data()+1,last.data()+1,count,identical),"nonfinite tail excluded");
        last[n]=first[n]-3.5f;
        Check(!Clip::Smooth(first.data()+1,last.data()+1,count,identical),"large translation reset");
    }
}
void Verify() {
    VerifyKernels();
    Eyes eyes{};
    float camera[16]{};camera[10]=1.f;
    Check(!eyes.Add(camera,.25f),"zoom is protected");
    camera[12]=std::numeric_limits<float>::infinity();
    Check(!eyes.Add(camera,.79f) && !eyes.count,"broken observer refused");
    camera[12]=0.f;
    Check(eyes.Add(camera,.785f),"ordinary observer");
    Actor a(48,240.f);
    crowd=1;soldiers[0]=a.human;
    const auto* root=a.pose.data();
    Check(eyes.Period(root)==2,"second tick distance band");
    Actor farActor(48,430.f);
    Check(eyes.Period(farActor.pose.data())==3,"third tick distance band");
    auto second=eyes;camera[12]=220;
    Check(second.Add(camera,.785f) && !second.Period(root),"near player 2 protects the pose");
    camera[12]=0;
    Check(Stamp{0,.5f}.Elapsed({UINT_MAX,.125f})==1.375f,"wrap at the simulation clock boundary");
    config.enabled=config.distantPose=true;
    Register();
    std::array<float,48*12> out{},raw{};
    const auto draw=[&](const Eyes& views,float alpha=0.f) {
        Begin(views,alpha);const bool used=a.Visual(out.data());End();return used;
    };
    Check(!draw(second),"closest split-screen observer prevents admission");
    ++tick.count;
    Check(draw(eyes),"admitted for far observer");
    a.Raw(raw.data());
    Check(out==raw,"first pose is exact");
    Check(!a.Visual(out.data()),"nothing retained outside the frame");
    a.pose[16+13]=.5f;
    ++tick.count;
    Check(draw(eyes),"between samples");
    a.pose[16+13]=1.f;
    ++tick.count;
    Check(draw(eyes),"second endpoint");
    ++tick.count;
    for(int i=0;i<a.count;++i)a.pose[i*16+12]+=.25f;
    const auto before=a.pose;
    Begin(eyes,.0f);
    Check(a.Visual(out.data()),"intermediate frame");
    Check(out[12+7]==.5f && out[3]==240.25f,"joint interpolated, root follows the live pose");
    Check(a.pose==before,"draw pose is read only");
    const auto stored=out;
    Check(a.Visual(out.data()) && stored==out,"identical repeat pass");
    Check(Submit(a.Inst(),a.records.data(),a.pose.data(),a.count,&a,&Actor::Reenter),"outer upload succeeds");
    a.pose[16+13]=1.75f;
    a.Raw(raw.data());
    Check(!a.Visual(out.data()),"private per-pass pose takes native fallback");
    capturingHeat=true;Check(!a.Visual(out.data()),"a thermal capture never sees the cached palette");capturingHeat=false;
    End();
    ++tick.count;
    Check(draw(eyes),"new pair after temporary pose");
    ++tick.count;Put<float>(a.human,kHp,170.f);a.pose[16+13]=1.f;a.Raw(raw.data());
    Check(!draw(eyes),"damage immediately restores the live palette");
    ++tick.count;Check(!draw(eyes),"reaction following damage stays live");
    for(int i=0;i<58;++i){++tick.count;draw(eyes);}
    ++tick.count;Check(draw(eyes) && raw==out,"damage recovery invalidates visual history");
    ++tick.count;Put<int>(a.human,0x1420,35);a.pose[16+13]=.5f;a.Raw(raw.data());
    Check(draw(eyes) && out==raw,"animation track change");
    ++tick.count;a.pose[12]+=25.f;a.Raw(raw.data());Check(draw(eyes) && out==raw,"teleport");
    ++tick.count;a.pose[0]=-1.f;a.Raw(raw.data());Check(draw(eyes) && out==raw,"root turn");
    tick.count+=6;a.pose[16+13]=.25f;a.Raw(raw.data());Check(draw(eyes) && out==raw,"catchup resets history");
    for(std::size_t p:{kHumanPlayer,kDead,std::size_t(0xD70),std::size_t(0x1180),std::size_t(0x1A28),kHumanVehicleCtrl}) {
        ++tick.count;a.human[p]=1;Check(!draw(eyes),"player, dead, firing, ragdoll, action or rider excluded");a.human[p]=0;
    }
    ++tick.count;Put<int>(a.human,kTeam,1);Check(!draw(eyes),"enemy excluded");Put<int>(a.human,kTeam,2);
    ++tick.count;Put<void*>(a.human,0,image+0x17DB238);Check(!draw(eyes),"vehicle excluded");Put<void*>(a.human,0,image+0x17CDF28);
    ++tick.count;hints=2;Check(!draw(eyes),"unseen camera not assumed far");
    second=eyes;Check(second.Add(camera,.785f),"far second camera");
    thermalView=true;Check(!draw(second),"second thermal user gets originals");thermalView=false;
    Check(draw(second),"both viewers far");hints=1;
    paused=true;Check(!draw(eyes),"pause");paused=false;
    zoom=true;Check(!draw(eyes),"optical scope");zoom=false;
    config.distantPose=false;Check(!draw(eyes),"config switch");config.distantPose=true;
    ++tick.count;Check(draw(eyes),"resumed");
    Begin(eyes,.5f);
    auto other=a.pose;
    Check(!Submit(a.Inst(),a.records.data(),other.data(),a.count,out.data(),&Actor::UploadCheck),"foreign pose source");
    End();
    Reset();
    Check(At<int>(a.ctrl,12)==1 && !a.Visual(out.data()),"scene reset / rebase drops owner and samples");
    a.pose[12]=240.f;a.pose[0]=1.f;a.Raw(raw.data());
    ++tick.count;
    Check(draw(eyes) && out==raw,"fresh exact after rebase");
    ++tick.count;Put<void*>(a.Inst(),0,a.human+160);a.pose[16+13]=.625f;a.Raw(raw.data());
    Check(draw(eyes) && out==raw,"replaced skeleton definition invalidates both endpoints");
    ++tick.count;Put<int>(a.ctrl,8,0);
    Check(!draw(eyes),"expired ownership never reused");
    crowd=0;
    for(int i=0;i<8;++i){++tick.count;draw(eyes);}
    Check(At<int>(a.ctrl,12)==1,"roster and palette release disappeared owner");
    Put<int>(a.ctrl,8,1);
    Reset();crowd=0;
    Actor swarm(48,350.f);
    swarm.Creature(0x17ABA40,L"DRAGONSMALL401.sgo");
    soldiers[0]=swarm.human;crowd=1;
    const auto drawSmall=[&](const Eyes& views) {
        ++tick.count;Begin(views,0.f);const bool used=swarm.Visual(out.data());End();return used;
    };
    Check(drawSmall(eyes),"confirmed small resource admitted");
    swarm.pose[16+13]=.5f;
    Check(drawSmall(eyes),"small swarm member second key");
    swarm.pose[16+13]=1.f;
    Check(drawSmall(eyes) && out[12+7]==.25f,"true between-frame interpolation");
    Reset();swarm.pose[16+13]=0.f;
    const auto render=[&](float alpha) {
        Begin(eyes,alpha);const bool used=swarm.Visual(out.data());End();return used;
    };
    ++tick.count;Check(render(1.f) && render(.4f),"ticked render and unticked render in the same tick");
    ++tick.count;swarm.pose[16+13]=1.f;
    Check(render(1.f) && out[12+7]==0.f,"game render-alpha sentinel handled at the next tick");
    Check(render(.4f) && out[12+7]==.2f && render(.8f) && out[12+7]==.4f,"strictly progressive fractional renders");
    ++tick.count;swarm.pose[16+13]=2.f;
    Check(render(1.f) && out[12+7]==.5f && render(.25f) && out[12+7]==.625f,"smooth across the simulated frame boundary");
    tick.count+=2;swarm.pose[16+13]=2.5f;
    Check(render(1.f) && out[12+7]==2.5f,"slow rendering shows the latest live key");
    tick.count+=3;swarm.pose[16+13]=3.f;
    Check(render(1.f) && out[12+7]==3.f,"three-tick catchup never delays the displayed pose");
    swarm.human[0xFF2]=1;
    Check(!drawSmall(eyes),"insect attack command");
    swarm.human[0xFF2]=0;
    Check(!drawSmall(eyes),"insect attack follows through with exact pose");
    Reset();
    Put<float>(swarm.human,0xEB0,6.f);Check(!drawSmall(eyes),"large creature protected");
    Put<float>(swarm.human,0xEB0,2.f);
    Put<const wchar_t*>(swarm.human,8,L"DRAGONBIG401.sgo");
    Reset();Check(!drawSmall(eyes),"boss resource sharing the vtable excluded");
    Put<const wchar_t*>(swarm.human,8,L"DRAGONSMALL401.sgo");
    Reset();Eyes focus{};camera[8]=1;camera[10]=0;
    Check(focus.Add(camera,.785f) && !drawSmall(focus),"reticle protects a distant small target");
    Reset();
    for(auto type:{0x17BB798u,0x17BE120u,0x17BCEE0u}) {
        Put<void*>(swarm.human,0,image+type);
        Put<const wchar_t*>(swarm.human,8,type==0x17BB798u ? L"E650_giantant02B.sgo" :
                           (type==0x17BE120u ? L"E651_SPIDER01_LIGHT.sgo" : L"GIANTBEE01CHARGE.sgo"));
        Check(drawSmall(eyes),"ordinary swarms use confirmed resource and matching class");
        Put<void*>(swarm.human,0,image+0x17BC648);
        Check(!drawSmall(eyes),"elite, clone and controlled body excluded immediately");
        Reset();
    }
    crowd=0;
    std::printf("distant pose: %d checks passed\n",checks);
}

struct UploadProbe {
    volatile float checksum=0;
    int at=0;
    static __declspec(noinline) void __fastcall Copy(unsigned char*,void* ctx,const float* source) {
        auto* probe=static_cast<UploadProbe*>(ctx);
        probe->checksum+=source[probe->at];
    }
};

void Benchmark(int n,int passes,int eligibleStride) {
    constexpr int actors=128,frames=180;
    std::vector<std::unique_ptr<Actor>> units;
    for(int j=0;j<actors;++j) {
        units.emplace_back(std::make_unique<Actor>(n,220.f+float(j)*3.f));
        soldiers[j]=units.back()->human;
        if(eligibleStride && j%eligibleStride)Put<float>(units.back()->human,kPosition,20.f);
    }
    crowd=actors;float camera[16]{};camera[10]=1.f;Eyes eyes{};eyes.Add(camera,.785f);
    UploadProbe probe;
    auto bench=[&](bool enable) {
        std::array<float,kMaxBones*12> output;
        Reset();
        double elapsed=0;
        for(int f=0;f<frames;++f) {
            // Synthetic moving joint and 180 FPS presentation over 60 Hz
            // simulation. Mutations are outside both measured regions.
            if(eligibleStride && f%3==0)for(auto& actor:units)actor->pose[16+13]=static_cast<float>(f/3)*.025f;
            const auto begin=std::chrono::steady_clock::now();
            if(enable)Begin(eyes,f%3 ? (f%3)/3.f : 1.f);
            for(int pass=0;pass<passes;++pass)for(auto& actor:units) {
                probe.at=(f+pass)%n*12+3;
                if(!enable || !Submit(actor->Inst(),actor->records.data(),actor->pose.data(),n,&probe,&UploadProbe::Copy)) {
                    actor->Raw(output.data());
                    UploadProbe::Copy(actor->Inst()+0x48,&probe,output.data());
                }
            }
            if(enable)End();
            elapsed+=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count();
            if(f%3==2)++tick.count;
        }
        return elapsed/frames;
    };
    std::array<double,7> base{},sampled{};
    bench(false);bench(true);
    for(int i=0;i<7;++i) {
        if(i%2){sampled[i]=bench(true);base[i]=bench(false);}
        else {base[i]=bench(false);sampled[i]=bench(true);}
    }
    std::sort(base.begin(),base.end());std::sort(sampled.begin(),sampled.end());
    std::printf("%s %d actors x %d bones x %d passes: %.2f -> %.2f us per frame, %.1f%% saved (sum %.0f)\n",
        !eligibleStride ? "static" : (eligibleStride==1 ? "moving" : "1-in-8 moving"),actors,n,passes,base[3],sampled[3],100.*(1.-sampled[3]/base[3]),static_cast<double>(probe.checksum));
    Reset();crowd=0;
}
}
int main(int argc,char** argv) {
    int cpu[4]{};__cpuid(cpu,1);
    if((cpu[2]&((1<<27)|(1<<28)))!=((1<<27)|(1<<28)) || (_xgetbv(0)&6)!=6)return 77;
    auto base=std::make_unique<unsigned char[]>(0x1800000);
    crew::image=base.get();Verify();
    if(argc==2 && std::strcmp(argv[1],"--bench")==0)for(int stride:{0,1,8})
        for(int n:{48,128})for(int p:{1,2,4})Benchmark(n,p,stride);
}
