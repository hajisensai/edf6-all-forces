// src/vehicle_shield_logic.h offline: the table's lookup, a hit spending the shield before the hull, a repair passing
// through, the comeback after the quiet delay, the wire block's checks and the send pacing.
#include "../src/vehicle_shield_logic.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace {
int checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL: %s\n",what);std::exit(1);}
}
bool Near(float a,float b) { return std::fabs(a-b)<1e-3f; }
int RowOf(const wchar_t* s) { return crew::vshield::SpecOf(s,std::wcslen(s)); }
}  // namespace

int main() {
    using namespace crew::vshield;
    // The table: the called and the test range's bodies, any case; anything else none.
    Check(kSpecCount>=2,"rows generated");
    const int tank=RowOf(L"EDF6VC_XM_MEDIUM_TANK_ADVANCED.SGO");
    Check(tank>=0 && RowOf(L"edf6vc_xm_medium_tank_advanced.sgo")==tank,"the advanced tank, any case");
    Check(RowOf(L"EDF6TR_XM_MEDIUM_TANK_ADVANCED_MISSION.SGO")>=0,"its test range body");
    Check(RowOf(L"EDF6VC_XM_MEDIUM_SHIELD_GENERATOR.SGO")>=0,"the Tortuga");
    Check(RowOf(L"EDF6VC_XM_MEDIUM_TANK_ADVANCED.SG")<0 && RowOf(L"EDF6VC_XM_MEDIUM_TANK_ADVANCED.SGOX")<0,"a prefix or a longer name is not it");
    Check(RowOf(L"EDF6VC_XM_MEDIUM_TANK_REGULAR.SGO")<0 && RowOf(L"V_501BLACKER.SGO")<0,"an unshielded vehicle");
    Check(SpecOf(nullptr,3)<0 && SpecOf(L"X",0)<0,"nothing");
    for(int i=0;i<kSpecCount;++i)Check(kSpecs[i].shield>0.0f && kSpecs[i].regen>=0.0f,"a row's numbers");

    const crew::vshield::Spec s{L"T.SGO",1000.0f,5000,200.0f};
    // A hit spends the shield first.
    State st=Full(s);
    Check(Near(Absorb(st,-300.0f,1000),0.0f) && Near(st.shield,700.0f) && st.hit && st.hitMs==1000,"a hit the shield takes whole");
    // The hit that breaks it passes the rest to the hull.
    Check(Near(Absorb(st,-900.0f,1100),-200.0f) && Near(st.shield,0.0f),"the breaking hit: the rest to the hull");
    Check(Near(Absorb(st,-50.0f,1200),-50.0f) && st.hitMs==1200,"broken: the hull takes it all, the quiet restarts");
    // A repair, zero and NaN pass through, and do not count as a hit.
    State r=Full(s);r.shield=10.0f;
    Check(Near(Absorb(r,250.0f,5),250.0f) && Near(r.shield,10.0f) && !r.hit,"a repair untouched");
    Check(Absorb(r,0.0f,5)==0.0f && !r.hit,"zero untouched");
    Check(std::isnan(Absorb(r,std::numeric_limits<float>::quiet_NaN(),5)) && !r.hit,"NaN untouched");
    // The comeback: nothing inside the delay, then regen a second, only the part after the delay.
    Regen(st,s,1200+4999,100);
    Check(Near(st.shield,0.0f),"inside the delay: none");
    Regen(st,s,1200+5100,200);
    Check(Near(st.shield,20.0f),"the delay ran out 100 ms into the step: 100 ms of regen");
    Regen(st,s,1200+6100,1000);
    Check(Near(st.shield,220.0f),"a second: regen");
    Regen(st,s,1200+20000,60000);
    Check(Near(st.shield,1000.0f),"never past full");
    State fresh{};
    Regen(fresh,s,10,500);
    Check(Near(fresh.shield,100.0f),"never hit: comes back at once");
    const crew::vshield::Spec none{L"N.SGO",500.0f,0,0.0f};
    State z{};Regen(z,none,10,1000);
    Check(z.shield==0.0f,"no regen: none");
    // The quiet over the wire and back.
    State q{};q.hit=true;q.hitMs=4000;
    Check(QuietMs(q,6500)==2500 && QuietMs(State{},6500)==0xFFFFFFFFu,"the quiet");
    const State back=FromWire(300.0f,2500,10000);
    Check(back.hit && back.hitMs==7500 && Near(back.shield,300.0f),"a count's hit time on the receiver's clock");
    Check(!FromWire(1.0f,0xFFFFFFFFu,10).hit,"never hit stays never hit");
    Check(FromWire(1.0f,5000,1000).hitMs==0,"a quiet longer than the clock");

    // The wire block.
    Wire w;
    w.head.sender=7;w.head.sequence=1;w.head.controller=-1;w.spec=tank;w.shield=100.0f;w.quietMs=0;
    Check(Valid(w),"a count");
    Wire got;
    Check(Decode(&w,sizeof(w),got) && got.shield==100.0f && got.spec==tank,"decoded");
    Check(!Decode(&w,sizeof(w)-1,got),"a short block");
    Wire b=w;b.shield=kSpecs[tank].shield+1.0f;Check(!Valid(b),"past full");
    b=w;b.shield=-1.0f;Check(!Valid(b),"negative");
    b=w;b.shield=std::numeric_limits<float>::infinity();Check(!Valid(b),"infinite");
    b=w;b.spec=kSpecCount;Check(!Valid(b),"no such row");
    b=w;b.spec=-1;Check(!Valid(b),"no row");
    b=w;b.tail=1;Check(!Valid(b),"the tail");
    b=w;b.head.version=kVersion+1;Check(!Valid(b),"another version");
    b=w;b.head.magic=0x52555453u;Check(!Valid(b),"another kind");
    b=w;b.head.sequence=0;Check(!Valid(b),"sequence 0");
    // The send pacing.
    Check(SendDue(5.0f,5.0f,false,0,0),"the first");
    Check(!SendDue(5.0f,5.0f,true,1000+kHeartbeatMs-1,1000),"unchanged: wait for the heartbeat");
    Check(SendDue(5.0f,5.0f,true,1000+kHeartbeatMs,1000),"the heartbeat");
    Check(!SendDue(4.0f,5.0f,true,1000+kSendMinMs-1,1000) && SendDue(4.0f,5.0f,true,1000+kSendMinMs,1000),"changed: at most every kSendMinMs");
    Check(SendDue(4.0f,5.0f,true,10,1000),"the clock went back");
    std::printf("vehicle_shield_logic: %d checks ok\n",checks);
    return 0;
}
