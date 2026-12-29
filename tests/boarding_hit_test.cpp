// Execute the production damage hook against synthetic game memory; no EDF.dll or running game is needed.
#include "../src/boarding.cpp"
#include <cstdio>
#include <cstdlib>

namespace crew {
unsigned char* image=nullptr;
Config config{};
const Config& Cfg() noexcept { return config; }
void Log(const char*,...) noexcept {}
ULONGLONG GameMs() noexcept { return 3600000; }
unsigned char* PlayerHuman() noexcept { return nullptr; }
int VehicleClassOf(const void* object) noexcept { return At<std::uintptr_t>(object,0)==1 ? 0 : -1; }
bool testJet=false,testSub=false,testFlightSupported=false;
bool IsJet(const void*) noexcept { return testJet; }
float AmmoDirectDamageScale(const unsigned char*,const void*) noexcept { return 1.0f; }
bool PlayerJetBoardingSupported(const void*) noexcept { return testFlightSupported; }
bool IsSub(const void*) noexcept { return testSub; }
bool IsSoldierClass(const void*) noexcept {return true;}
bool HumanOnFoot(const unsigned char*) noexcept { return true; }
unsigned char* BoneRecord506(const unsigned char*,const wchar_t*) noexcept { return nullptr; }
const char* VehicleClassName(const void*) noexcept { return nullptr; }
void PrepareRideWarp(unsigned char*,const float*) noexcept {}
bool BoardButtonBlocked(const unsigned char*) noexcept { return false; }
bool BoardButtonReady() noexcept { return false; }
const void* pressedVehicle[4]{};
void PressBoardButtonBumping(unsigned char* h) noexcept {
    const auto slot=At<int>(h,enemy_control::kHumanLocalPad);
    if(slot>=0 && slot<4)pressedVehicle[slot]=BoardingOnly();
}
bool SeatPoint(const unsigned char*,unsigned,float* out,float*) noexcept {
    out[0]=out[1]=out[2]=0;return true;
}
void SetObjectTeam(unsigned char* v,std::int32_t team) noexcept {Put<int>(v,kTeam,team);}
}

namespace {
int damageCalls=0,checks=0;
void* damageSeen=nullptr;
const void* targetSeen=nullptr;
void* infoSeen=nullptr;
void __fastcall StockDamage(void* damage,const void* target,void* info) {
    ++damageCalls;damageSeen=damage;targetSeen=target;infoSeen=info;
}
void Check(bool condition,const char* description) {
    ++checks;
    if(!condition){std::fprintf(stderr,"FAIL: %s\n",description);std::exit(1);}
}
}

int main() {
    using namespace crew;
    alignas(16) unsigned char human[0x1600]{},otherHuman[0x1600]{},core[0xC00]{},vehicle[0x700]{},other[0x700]{};
    float contact[4]={20,0,0,1};
    Put<std::uintptr_t>(vehicle,0,1);Put<std::uintptr_t>(other,0,1);
    Put<const void*>(vehicle,kSelfCtrl,vehicle);Put<const void*>(other,kSelfCtrl,other);
    Put<std::int32_t>(vehicle,kTeam,kTeamFriend);Put<std::int32_t>(other,kTeam,kTeamVehicle);
    Put<const void*>(core,kBulletOwner,human);Put<std::uint32_t>(core,kColorAlpha,kTagBits);
    Put<const float*>(core,kHitRecords,contact);
    const void* target[2]={vehicle,vehicle};
    void* const damage=core+kDamageBlock;
    void* const info=core+0x730;
    ready=true;config.debug=false;shooter.store(human);nextHitDamage=&StockDamage;

    // A candidate by itself has no path into this hook (the source integration guard checks AddBodyHook too).
    Check(ask.vehicle==nullptr,"no hit: no boarding request");
    HitDamageHook(damage,target,info);
    Check(damageCalls==0 && ask.vehicle==vehicle,"real friendly hit requests boarding and suppresses damage");
    Check(ask.dist2==400,"pending hit is ranked by actual contact");

    // The second vehicle's centre is closer, but its actual contact is farther: keep the first real contact.
    Put<float>(vehicle,kPosition,100);Put<float>(other,kPosition,1);
    target[0]=other;contact[0]=30;HitDamageHook(damage,target,info);
    Check(ask.vehicle==vehicle,"a closer vehicle centre must not replace the nearer actual contact");
    contact[0]=10;HitDamageHook(damage,target,info);
    Check(ask.vehicle==other && ask.dist2==100,"nearer real contact replaces the pending hit");

    ResetBoarding();shooter.store(human);target[0]=vehicle;
    Put<std::int32_t>(vehicle,kTeam,1);HitDamageHook(damage,target,info);
    Check(damageCalls==1 && !ask.vehicle,"enemy hit keeps stock damage");
    Check(damageSeen==damage && targetSeen==target && infoSeen==info,"all three native arguments forwarded unchanged");
    Put<std::int32_t>(vehicle,kTeam,kTeamFriend);
    Put<const void*>(core,kBulletOwner,otherHuman);HitDamageHook(damage,target,info);
    Check(damageCalls==2 && !ask.vehicle,"another player's bullet keeps stock damage");
    Put<const void*>(core,kBulletOwner,human);Put<std::uint32_t>(core,kColorAlpha,0x3F800000u);
    HitDamageHook(damage,target,info);
    Check(damageCalls==3 && !ask.vehicle,"ordinary bullet keeps stock damage");
    Put<std::uint32_t>(core,kColorAlpha,kTagBits);config.boardingGun=false;
    HitDamageHook(damage,target,info);
    Check(damageCalls==4 && !ask.vehicle,"disabled boarding keeps stock damage");
    config.boardingGun=true;ready=false;HitDamageHook(damage,target,info);
    Check(damageCalls==5 && !ask.vehicle,"failed installation keeps stock damage");
    ready=true;target[0]=human;HitDamageHook(damage,target,info);
    Check(damageCalls==6 && !ask.vehicle,"friendly non-vehicle keeps stock damage");
    target[0]=vehicle;Put<const float*>(core,kHitRecords,nullptr);HitDamageHook(damage,target,info);
    Check(damageCalls==7 && !ask.vehicle,"missing hit record keeps stock damage");
    Put<const float*>(core,kHitRecords,contact);config.enabled=false;HitDamageHook(damage,target,info);
    Check(damageCalls==8 && !ask.vehicle,"disabled plugin keeps stock damage");
    config.enabled=true;
    for(std::uint32_t tag=kTagBits;tag<=kTagBits+3u;++tag) {
        ResetBoarding();shooter.store(human);Put<std::uint32_t>(core,kColorAlpha,tag);
        HitDamageHook(damage,target,info);
        Check(ask.vehicle==vehicle,"each class's reserved tag requests boarding");
    }
    ResetBoarding();shooter.store(human);Put<std::uint32_t>(core,kColorAlpha,kTagBits+4u);
    HitDamageHook(damage,target,info);
    Check(!ask.vehicle,"the next unused color tag remains an ordinary round");
    alignas(16) unsigned char seat[kSeatStride]{};
    alignas(16) unsigned char blocks[4][16]{};
    for(auto& block:blocks){Put<int>(block,8,1);Put<int>(block,12,1);}
    Put<void*>(vehicle,kSelfCtrl,blocks[0]);Put<void*>(other,kSelfCtrl,blocks[1]);
    Put<void*>(human,kSelfCtrl,blocks[2]);Put<void*>(otherHuman,kSelfCtrl,blocks[3]);
    Put<void*>(human,kHumanPad,human);Put<void*>(otherHuman,kHumanPad,otherHuman);
    Put<int>(otherHuman,enemy_control::kHumanLocalPad,1);
    human[kHumanPlayer]=otherHuman[kHumanPlayer]=1;
    auto& boarding=requests[0];
    Put<const void*>(vehicle,kSeats,seat);Put<std::uint64_t>(vehicle,kSeatCount,1);
    Put<std::int32_t>(vehicle,kTeam,kTeamVehicle);
    testJet=true;testFlightSupported=true;
    StartBoarding(human,vehicle,GameMs());
    Check(boarding.ref.obj==vehicle,"boarding gun accepts a supported NPC aircraft after a real hit");
    ResetBoarding();testFlightSupported=false;
    StartBoarding(human,vehicle,GameMs());
    Check(!boarding.ref,"aircraft without player flight controls remains refused");
    testFlightSupported=true;testSub=true;
    StartBoarding(human,vehicle,GameMs());
    Check(!boarding.ref,"submarine carrier without player controls remains refused");
    testSub=false;Put<std::int32_t>(vehicle,kTeam,1);
    StartBoarding(human,vehicle,GameMs());
    Check(!boarding.ref,"enemy aircraft remains refused even with player flight controls");
    ready=config.enabled=config.playerJet=config.playerJetCatch=true;
    Put<const void*>(other,kSeats,seat);Put<std::uint64_t>(other,kSeatCount,1);
    Put<int>(vehicle,kTeam,kTeamFriend);Put<int>(other,kTeam,kTeamFriend);
    {
        LocalRider first,second;
        Check(first.Bind(ObjRef::Of(human)) && second.Bind(ObjRef::Of(otherHuman)),"both local pilots bind");
        Check(BoardingRequestFor(vehicle,first) && !BoardingRequestFor(vehicle,second),
              "another parachute cannot take over the same rescue aircraft");
        Check(BoardingRequestFor(other,second),"second pilot has a separate boarding request");
        BoardingTick();
        Check(pressedVehicle[0]==vehicle && pressedVehicle[1]==other && !BoardingOnly(),
              "same tick presses each pilot's own seat without the main camera player");
        CancelBoardingFor(first,ObjRef::Of(other));
        Check(BoardingUnderwayFor(first) && BoardingUnderwayFor(second),"mismatched airframe cannot cancel a rescue");
        CancelBoardingFor(first,ObjRef::Of(vehicle));
        Check(!BoardingUnderwayFor(first) && BoardingUnderwayFor(second) && At<int>(vehicle,kTeam)==kTeamFriend,
              "one rescue cancelled and its team restored, second continues");
        pressedVehicle[1]=nullptr;Put<void*>(otherHuman,kHumanPad,human);
        BoardingTick();
        Check(!pressedVehicle[1] && !BoardingUnderwayFor(second) && At<int>(other,kTeam)==kTeamFriend,
              "rebound controller cancels pending presses and returns the team");
        Put<void*>(otherHuman,kHumanPad,otherHuman);
        Check(BoardingRequestFor(other,second),"new rescue before disabling");
        config.playerJet=false;BoardingTick();
        Check(!pressedVehicle[1] && !BoardingUnderwayFor(second) && At<int>(other,kTeam)==kTeamFriend,
              "disabling player flight cancels capture before another press");
        ResetBoarding();
    }
    for(auto& block:blocks)Check(At<int>(block,12)==1,"all boarding weak references released");
    std::printf("boarding hit: %d checks passed\n",checks);
    return 0;
}
