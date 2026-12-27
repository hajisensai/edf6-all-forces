#include "streamworld_spare.h"
#include "streamworld_update.h"
#include "streamworld_fringe.h"
#include <memory>
#include <cstdio>
#include <map>
namespace crew::streamworld::site {struct Earth {static unsigned Failures(){return 0;}};}
namespace crew {
namespace sw=streamworld;
using ULONGLONG=std::uint64_t;
struct Land final:sw::Terrain {
    double At(double x,double) const noexcept override {return x< -50000. ? 3850. : 70.;}
    double BlockLift(const sw::BlockKey& k) const noexcept override {return k.x< -49 ? 3261.75 : k.x<0 ? 723.125 : 0.;}
};
std::shared_ptr<const sw::fringe::Landscape> landscape;
auto edits=std::make_shared<sw::Edits>();
sw::Origin origin;
ULONGLONG nowMs=1;
ULONGLONG GameMs(){return nowMs;}
sw::Window CurrentWindow(){return {origin,261220.,100.};}
std::vector<sw::BlockKey> standing;
unsigned inCount=0,outCount=0,owner=0,failures=0,refits=0,rebuilds=0;
void Check(bool ok,const char* condition){
    if(!ok){std::printf("FAIL %s\n",condition);++failures;}
}
void StreamWorldPropsBlockIn(int,int,double,double,double){++inCount;}
void StreamWorldPropsBlockOut(int,int){++outCount;}
void Log(const char*,...){}
void Flush(){}
bool Readable(const void* p,std::size_t,bool){return p!=nullptr;}
unsigned char* Holder(){return reinterpret_cast<unsigned char*>(&owner);}
constexpr int kWriteIface=0,kBodyPos=0,kUpdateRegion=1,kRebuildBody=2;
void UpdateRegion(void*,int,int,int,int){++refits;}
void Rebuild(void*,std::uint32_t,int){++rebuilds;}
using UpdateRegionFn=decltype(&UpdateRegion);using RebuildFn=decltype(&Rebuild);
struct Ops {
    void* operator+(int tag)const {return tag==kUpdateRegion ? reinterpret_cast<void*>(&UpdateRegion) : reinterpret_cast<void*>(&Rebuild);}
} image;
namespace reservefloor {
namespace hf=sw::spare;
struct Tile {
    sw::BlockKey key{};
    hf::Binding binding{};
    struct {void* ptr=nullptr;void* ctrl=nullptr;} body;
    float elevation=-1500.f;
    int encoding=0;
    std::uint16_t centre=0;
};
struct Raw {
    float pos[3]{};
    hf::Binding back{};
    std::vector<std::uint16_t> q;
    bool added=false;
};
unsigned serial=0;
std::map<std::uint32_t,Raw> bodies;
bool Create(Tile& t,sw::BlockKey k,int encoding) {
    const auto id=0xBB000000u+(++serial);
    auto& raw=bodies[id];
    t.key=k;t.encoding=encoding;
    t.elevation=static_cast<float>(sw::kBodyY+edits->BlockLift(k)+double(encoding)*sw::kHeightScale);
    hf::Grid(*edits,k,origin.y,raw.q);
    if(!hf::Recode(raw.q,encoding))return false;
    raw.back={Holder(),&raw,raw.q.data(),id,17,12,0};
    t.binding=raw.back;t.body={&raw,&raw};return true;
}
bool Valid(const Tile& t,bool added=true){
    const auto it=bodies.find(t.binding.id);
    return it!=bodies.end() && t.binding.Matches(it->second.back) && (it->second.added || !added);
}
bool Release(Tile& t){
    if(!t.body.ctrl)return true;
    if(!Valid(t,false))return false;
    bodies.erase(t.binding.id);t.body={};return true;
}
const unsigned char* HkBody(const unsigned char*,unsigned id){return reinterpret_cast<const unsigned char*>(&bodies.at(id));}
void MoveBody(unsigned char* p,unsigned char*,unsigned id,const float* at) {
    auto& raw=bodies.at(id);
    Check(p==reinterpret_cast<unsigned char*>(&raw),"movement kept the handle");
    std::memcpy(raw.pos,at,sizeof raw.pos);
}
}
#include "streamworld_pressure.inc"
int Run(){
    namespace rf=reservefloor;
    edits->SetBase(std::make_shared<Land>());
    for(int i=0;i<160;++i) {
        const sw::BlockKey key{-80+i,10};
        standing.push_back(key);
        Check(rf::Ensure(key) && !rf::Supported(key),"pending terrain is not live until native add");
    }
    Check(rf::bodies.size()==160 && inCount==160,"all spill cells accepted independently");
    for(auto& pair:rf::bodies)pair.second.added=true;
    nowMs+=2500;
    rf::Sweep(false,true);
    Check(rf::bodies.size()==160 && rf::Supported({0,10}),"occupied floors cannot expire");
    const sw::BlockKey key{0,10};
    const std::vector<sw::Focus> views={{0.,-40000.,1536.,sw::kPlayer}};
    Check(rf::WaitForMesh(key,views),"a verified remote floor can hand off on the worker");
    Check(!rf::WaitForMesh({0,20},views),"unresident ground may never wait");
    Check(!rf::WaitForMesh(key,{}) && !rf::WaitForMesh(key,{{0.,10600.,500.,sw::kPlayer}}) &&
          !rf::WaitForMesh(key,{{0.,10000.,500.,sw::kCamera}}),"both the player and a remote camera need immediate geometry");
    nowMs+=251;
    Check(!rf::WaitForMesh(key,views),"bounded synchronous fallback after worker failure");
    std::vector<sw::Focus> focus={{-62000.,10400.,0.,sw::kFooting},{100.,10400.,0.,sw::kFooting},
                                  {64000.,10400.,0.,sw::kFooting}};
    rf::Prioritize(focus,{{62,10}},{});
    Check(focus[0].priority==sw::kLive && focus[2].priority<sw::kFooting,
          "new player access wins a tie with old remote support");
    const auto result=sw::Plan(focus,std::vector<sw::Slot>(1),{},sw::PlanParams{1,0.});
    Check(result.ops.size()==1 && result.ops[0].to==sw::BlockKey{62,10},"a player gets the last free primary tile");
    const sw::Event e{1,0,128.,10368.,16.,3.};
    Check(edits->Apply(e),"event accepted");
    rf::Mark(&e);rf::Sweep(false,false);
    Check(refits==1 && rebuilds==1,"one changed heightfield, one collision update");
    rf::Mark(&e);rf::Sweep(false,false);
    Check(refits==1 && rebuilds==1,"identical replay cannot invalidate twice");
    Check(rf::ReachesFloor(e.x,67.,e.z,3.),"contact sees the edited floor");
    rf::residents.at({0,10}).active=false;
    Check(rf::ReachesFloor(1.,70.,10368.,6.),"active translated neighbour supports a blast from a cold block");
    Check(!rf::ReachesFloor(1.,70.-723.125,10368.,6.),"spare cannot inherit the absent block's vertical origin");
    rf::residents.at({0,10}).active=true;
    Check(rf::ReachesFloor(-71000.,3850.,10368.,6.),"spare at high elevation tests its own submitted body position");
    origin.x=145408.;origin.z=-8192.;
    Check(rf::Rebase(),"rebase all resident cells");
    Check(rf::ReachesFloor(-71000.,3850.,10368.,6.),"world-space blast stays on the mountain after shifting");
    for(const auto& pair:rf::residents) {
        const auto& t=pair.second.tile;
        const auto& raw=rf::bodies.at(t.binding.id);
        Check(raw.pos[0]+origin.x==sw::BlockOriginX(t.key) && raw.pos[2]+origin.z==sw::BlockOriginZ(t.key),
              "physical position follows active origin");
    }
    auto& test=rf::residents.at({0,10}).tile;
    const auto original=test.binding;
    test.binding.id^=0x01000000u;
    rf::Promote(test.key);
    Check(rf::bodies.size()==160,"no release against a reused slot");
    test.binding=original;
    rf::Promote({0,10});
    Check(rf::bodies.size()==159 && !rf::Supported({0,10}),"native owner handback without duplicate physical floor");
    standing.clear();nowMs+=2000;
    rf::Sweep(false,false);
    Check(rf::bodies.size()==159,"an incomplete actor scan cannot free any resident");
    rf::Sweep(false,true);
    Check(rf::bodies.empty() && rf::residents.empty(),"all released after an empty confirmed scan");
    Check(rf::Ensure({0,10},4096),"returning to an old cell recreates it");
    const auto& body=rf::bodies.begin()->second;
    Check(body.q[32*sw::kSamples+32]+4096==sw::QuantizeNear(67.),"reloaded translated floor contains the crater");
    rf::bodies.begin()->second.added=true;
    rf::Sweep(false,false);
    Check(rf::ReachesFloor(e.x,67.,e.z,3.),"re-encoded terrain retains the old physical elevation");
    std::vector<std::uint16_t> lowland={2011,2075,2268};
    int step=4096;
    Check(sw::spare::ChooseFrame(lowland,step) && step== -4096 && lowland.front()==6107 && lowland.back()==6364,
          "lowland chooses the sign that keeps every height in range");
    std::vector<std::uint16_t> broad={1,65534};step=4096;
    Check(!sw::spare::ChooseFrame(broad,step) && broad.front()==1 && broad.back()==65534,
          "neither representation fits, so the original data remains untouched");
    auto copy=body.q;
    Check(!sw::spare::Recode(copy,65536) && copy==body.q,"out-of-range recoding cannot clip any sample");
    rf::Sweep(true,true);
    Check(rf::bodies.empty() && rf::residents.empty() && inCount==outCount+1,"exact releases including a promotion");
    std::printf("pressure 160 extra physical tiles, refit, stale generation, promotion, origin, reload: %u failures\n",failures);
    return failures ? 1 : 0;
}
}
int main(){return crew::Run();}
