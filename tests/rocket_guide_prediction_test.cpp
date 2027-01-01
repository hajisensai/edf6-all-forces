// Compare the read-only rocket predictor against the production missile.cpp Guide, followed by the separately
// tested native MissileBullet01 motor/core step. No game process. Covers inherited velocity, ignition and burnout.
#include "../src/rounds.h"
#define EDF6_TEST_AIRCRAFT_CLASS
#include "../src/missile.cpp"
#include "aircraft_dispatch_fixture.h"
#include <cstdio>
#include <initializer_list>
namespace crew {
unsigned char* image=nullptr;
namespace {Config config{};ULONGLONG tick=1;}
const Config& Cfg() noexcept{return config;}
ULONGLONG GameFrame() noexcept{return tick;}
ULONGLONG GameMs() noexcept{return tick*16+3600000;}
void Log(const char*,...) noexcept{}
void BarrageMissileTerminal(const unsigned char*,std::size_t,bool) noexcept{}
bool TvSteer(unsigned char*) noexcept{return false;}
void TvAfter(unsigned char*) noexcept{}
void ResetTv() noexcept{}
unsigned char wing[0x1700]{};
const float wingBox[6]={-4,-1,-6,4,2,6};
bool BodyWorldBox(const void* body,float* box) noexcept{
    if(body!=wingBox)return false;
    std::memcpy(box,wingBox,sizeof wingBox);return true;
}
int VehicleClassOf(const void* v) noexcept{return v==wing ? 1 : -1;}
bool IsHelicopter(const void*) noexcept{return false;}
}
static_assert(crew::kDrop==crew::rounds::kRailDrop,"missile.cpp's rail drop is the predictor's");

int main(){
    using namespace crew;
    image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x1800000,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    if(!image)return 2;
    config.debug=false;
    {
        unsigned char round[0x1500]{},ctrl[16]{};
        Put<int>(ctrl,8,1);Put<const void*>(round,kOwner,wing);Put<const void*>(round,kOwnerCtrl,ctrl);
        Put<const void*>(wing,kHeliBody,wingBox);
        const float nearWing[3]={5,0,0},clear[3]={100,0,0};
        const float* at[2]={clear,nearWing};
        for(int i=0;i<3;++i) {
            Put<const void*>(wing,0,i ? static_cast<const void*>(image+kVt506) : aircraft::fixtureTable);
            Put<float>(wing,0x162C,i==1 ? 7201.f : 7202.f);
            int bodies=0;
            at[1]=nearWing;
            if(!LauncherInReach(round,at,2.f,&bodies) || bodies!=1)return 1;
            at[1]=clear;
            if(LauncherInReach(round,at,2.f,&bodies) || bodies!=1)return 1;
        }
    }
    const float sea=rounds::CoastSpeed(10.f,.1f,0.f);
    if(sea!=10.f*(1.f-.004f)-.1f || rounds::CoastSpeed(.9f,.2f,0.f)!=1.f)return 1;
    SetWorldDatum(4650.f);
    const float high=rounds::CoastSpeed(10.f,.1f,350.f);
    if(!(high>sea) || rounds::CoastSpeed(10.f,.1f,95350.f)!=10.f-.1f)return 1;
    SetWorldDatum(0.f);
    if(high!=rounds::CoastSpeed(10.f,.1f,5000.f))return 1;
    int samples=0;float worst=0;
    for(float datum:{0.f,-420.f,4550.f,11000.f,100000.f})for(int ignite:{0,12})for(float burn:{0.0f,66.0f,180.0f})for(float inherited:{0.0f,3.0f,-1.0f}) {
        SetWorldDatum(datum);
        unsigned char bullet[0x1500]{};
        Put<const void*>(bullet,0,image+kVtable);Put<int>(bullet,kHomingDelay,kNoStockHoming);Put<int>(bullet,kHomingFrames,kPluginMark);
        Put<int>(bullet,kIgnition,ignite);Put<float>(bullet,kGuidance,burn);Put<float>(bullet,kGuidance+4,1);Put<float>(bullet,kGuidance+8,2);
        Put<float>(bullet,kAccel,650.0f/3600.0f);
        rounds::Motor native{};native.own[2]=0.6f;native.inh[0]=inherited;native.inh[1]=-0.1f;
        native.accel=650.0f/3600.0f;native.top=740.0f/60.0f;native.ignite=ignite;native.keepInh=0.97f;native.keepOwn=1;
        native.drop[1]=-14.7f/3600.0f;
        rounds::PluginMotor predicted{native,burn};float actualPos[3]={0,80,0},predictedPos[3]={0,80,0};
        for(int age=0;age<600;++age) {
            ++tick;Put<int>(bullet,kAge,age);Put<int>(bullet,kFlown,age);
            std::memcpy(bullet+kOwn,native.own,12);std::memcpy(bullet+kInherited,native.inh,12);
            std::memcpy(bullet+kPos,actualPos,12);
            Guide(bullet); // the actual production pre-update, not another copy of its coast formula
            std::memcpy(native.own,bullet+kOwn,12);std::memcpy(native.inh,bullet+kInherited,12);
            rounds::Step(native,actualPos);rounds::Step(predicted,predictedPos);
            for(int k=0;k<3;++k) {
                const float error=std::fabs(actualPos[k]-predictedPos[k]);worst=std::fmax(worst,error);
                if(error>0.002f){std::printf("FAIL ignition %d burn %.0f inherited %.1f frame %d error %.6f\n",ignite,burn,inherited,age,error);return 1;}
            }
            ++samples;
        }
    }
    SetWorldDatum(0.f);
    std::printf("rocket_guide_prediction_test: %d Guide/native steps matched; worst position difference %.6f m\n",samples,worst);
    VirtualFree(image,0,MEM_RELEASE);
}
