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
    NoShieldBucket negatives;
    int keys[6]{};
    Check(!negatives.Has(nullptr,nullptr),"no negative hit on an empty key");
    negatives.Remember(keys,keys+1);
    negatives.Remember(keys+2,keys+3);
    Check(negatives.Has(keys,keys+1) && negatives.Has(keys+2,keys+3),"colliding vehicles share a bucket");
    Check(!negatives.Has(keys,keys+3) && !negatives.Has(keys+2,keys+1),"address reuse rechecks the body");
    negatives.Remember(keys+4,keys+5);
    Check(!negatives.Has(keys,keys+1) && negatives.Has(keys+2,keys+3),"only a negative result was forgotten");
    negatives={};
    Check(!negatives.Has(keys+4,keys+5),"reset forgets the last mission");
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
    // The Tortuga's dome: only the Tortuga's rows carry one, a pool shared by everyone inside.
    const int tort=RowOf(L"EDF6VC_XM_MEDIUM_SHIELD_GENERATOR.SGO");
    Check(kSpecs[tort].domeRadius==32.0f && kSpecs[tort].domePool>0.0f && kSpecs[RowOf(L"EDF6TR_XM_MEDIUM_SHIELD_GENERATOR_MISSION.SGO")].domePool==kSpecs[tort].domePool,
          "the Tortuga's two bodies carry the dome");
    Check(kSpecs[tank].domeRadius==0.0f && kSpecs[tank].domePool==0.0f,"the advanced tank has no dome");
    const float pool=kSpecs[tort].domePool;
    Dome d;
    Check(Near(DomeLeft(d,pool),pool),"full at first");
    Check(Near(DomeAbsorb(d,pool,-1000.0f),0.0f) && Near(DomeLeft(d,pool),pool-1000.0f),"a hit the pool takes whole");
    Check(DomeAbsorb(d,pool,50.0f)==50.0f && DomeAbsorb(d,pool,0.0f)==0.0f && Near(DomeLeft(d,pool),pool-1000.0f),"a repair or a zero passes");
    Check(std::isnan(DomeAbsorb(d,pool,std::numeric_limits<float>::quiet_NaN())),"a NaN passes untouched");
    // A peer's total comes off the same pool; only growth counts, a repeated or older message changes nothing.
    Check(DomeHear(d,9,2000.0f,pool) && Near(DomeLeft(d,pool),pool-3000.0f),"a peer's total");
    Check(DomeHear(d,9,2000.0f,pool) && DomeHear(d,9,1500.0f,pool) && Near(DomeLeft(d,pool),pool-3000.0f),"repeated / older: unchanged");
    Check(DomeHear(d,9,2500.0f,pool) && Near(DomeLeft(d,pool),pool-3500.0f),"a bigger total replaces the smaller");
    Check(!DomeHear(d,0,1.0f,pool) && !DomeHear(d,9,-1.0f,pool) && !DomeHear(d,9,std::numeric_limits<float>::infinity(),pool) &&
          !DomeHear(d,9,pool*100.0f,pool),"no sender, negative, infinite, past any pool: refused");
    // The breaking hit passes its rest to the hull; broken, everything passes and nothing returns.
    Check(Near(DomeAbsorb(d,pool,-(pool-3500.0f+700.0f)),-700.0f) && Near(DomeLeft(d,pool),0.0f),"the breaking hit: the rest to the hull");
    Check(Near(DomeAbsorb(d,pool,-10.0f),-10.0f) && Near(DomeLeft(d,pool),0.0f),"broken: the hull takes it all");
    // Two machines hitting at once overdraw by their hits at most, and both end at zero.
    Dome a,c;
    DomeAbsorb(a,pool,-(pool-100.0f));DomeAbsorb(c,pool,-(pool-100.0f));   // each saw only its own
    Check(DomeHear(a,2,c.own,pool) && DomeHear(c,1,a.own,pool) && DomeLeft(a,pool)==0.0f && DomeLeft(c,pool)==0.0f,"both settle at zero");
    // Peers are bounded.
    Dome many;
    bool all=true;
    for(int i=0;i<kDomePeers;++i)all=all && DomeHear(many,static_cast<std::uint64_t>(i+1),1.0f,pool);
    Check(all && !DomeHear(many,1000,1.0f,pool) && DomeHear(many,3,2.0f,pool),"eight senders, a ninth refused, a known one still counts");
    // What the HUD shows of it (aura.cpp Publish / hud.cpp AuraHud).
    Check(DomePercent(pool,pool)==100 && DomePercent(pool*2.0f,pool)==100 && DomePercent(pool*0.5f,pool)==50,"whole, half");
    Check(DomePercent(0.0f,pool)==0 && DomePercent(-1.0f,pool)==0 && DomePercent(1.0f,0.0f)==0,"gone or no pool: 0");
    Check(DomePercent(pool*0.001f,pool)==1 && DomePercent(pool*0.9999f,pool)==99,"a sliver shows 1, almost whole 99");
    // Who it covers.
    const float at[3]={0,0,0},in[3]={20,5,20},out[3]={30,0,30};
    Check(DomeCovers(at,32.0f,in) && !DomeCovers(at,32.0f,out) && !DomeCovers(at,0.0f,in) && !DomeCovers(nullptr,32.0f,in),"inside the radius");
    // Its wire block and pace.
    DomeWire dw;
    dw.head.sender=7;dw.head.sequence=1;dw.taken=100.0f;
    DomeWire dg;
    Check(DomeValid(dw,pool) && DomeDecode(&dw,sizeof(dw),pool,dg) && dg.taken==100.0f && !DomeDecode(&dw,sizeof(dw)-1,pool,dg),"dome decoded");
    DomeWire db=dw;db.taken=-1.0f;Check(!DomeValid(db,pool),"negative total");
    db=dw;db.taken=pool*100.0f;Check(!DomeValid(db,pool),"total past any pool");
    db=dw;db.tail=1;Check(!DomeValid(db,pool),"dome tail");
    db=dw;db.head.magic=kMagic;Check(!DomeValid(db,pool),"dome another kind");
    db=dw;db.head.version=kDomeVersion+1;Check(!DomeValid(db,pool),"dome another version");
    Dome pace;
    Check(!DomeSendDue(pace,0),"nothing taken: nothing sent");
    pace.own=10.0f;
    Check(DomeSendDue(pace,0),"the first");
    pace.everSent=true;pace.sentTotal=10.0f;pace.sentAt=1000;
    Check(!DomeSendDue(pace,1000+kHeartbeatMs-1) && DomeSendDue(pace,1000+kHeartbeatMs),"unchanged: the heartbeat");
    pace.own=20.0f;
    Check(!DomeSendDue(pace,1000+kSendMinMs-1) && DomeSendDue(pace,1000+kSendMinMs),"changed: at most every kSendMinMs");
    std::printf("vehicle_shield_logic: %d checks ok\n",checks);
    return 0;
}
