// Offline unit tests for automatic underground fall recovery logic (src/underground_recover_logic.h).
#include "../src/underground_recover_logic.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

namespace {
int checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok) {
        std::fprintf(stderr,"FAIL: %s\n",what);
        std::exit(1);
    }
}
bool Near(float a,float b,float eps=1e-4f) { return std::fabs(a-b)<=eps; }

namespace ug=crew::underground;

ug::Sample BaseSample(const void* obj,std::uint64_t ms) {
    ug::Sample s{};
    s.object=obj;
    s.valid=true;
    s.ms=ms;
    s.insidePlayArea=true;
    s.hasPlayFloor=true;
    s.playFloorY=0.0f;
    return s;
}
}  // namespace

int main() {
    {
        ug::Sample s{};
        s.valid=true;s.hasSurfaceAbove=true;s.surfaceAboveY=259.1f;
        s.hasGroundBelow=true;s.groundClearance=80.f;
        Check(!ug::UnderTerrain(s,false),"flight under a high roof is not a fall");
        s.hasGroundBelow=false;
        Check(ug::UnderTerrain(s,false),"fixed floor overhead with void below");
        s.hasSurfaceAbove=false;
        Check(ug::UnderTerrain(s,true),"fall beyond upper ray is not a return");
        Check(!ug::UnderTerrain(s,false),"open sky alone is not proof");
        s.valid=false;
        Check(!ug::UnderTerrain(s,true),"unpublished block invalidates the diagnostic");
    }
    const int objA=1,objB=2;
    ug::State st{};

    // 1. Normal walking on flat ground records safePos and never triggers.
    {
        auto s=BaseSample(&objA,1000);
        s.pos[0]=10.0f;s.pos[1]=5.0f;s.pos[2]=-20.0f;
        s.grounded=true;s.hasGroundBelow=true;s.groundClearance=0.1f;
        const auto d=ug::Step(st,s,0.5f);
        Check(d.action==ug::Action::none,"normal flat ground never recovers");
        Check(st.hasSafe && Near(st.safePos[0],10.0f) && Near(st.safePos[1],5.0f) && Near(st.safePos[2],-20.0f),
              "normal flat ground records safePos");
    }

    // 2. Cave / tunnel: overhead rock ceiling + floor below (even high flight 35 m above cave floor) must NEVER trigger.
    for(std::uint64_t t=1100;t<=3500;t+=100) {
        auto s=BaseSample(&objA,t);
        s.pos[0]=15.0f;s.pos[1]=40.0f;s.pos[2]=-25.0f;
        s.grounded=false;
        s.hasGroundBelow=true;s.groundClearance=35.0f;
        s.hasSurfaceAbove=true;s.surfaceAboveY=60.0f;
        const auto d=ug::Step(st,s,0.5f);
        Check(d.action==ug::Action::none,"flying high inside a cave with floor below never false-triggers");
    }

    // 3. Walking under a bridge / overpass / indoors: floor below + overhead bridge surface must NEVER trigger.
    for(std::uint64_t t=3600;t<=5000;t+=100) {
        auto s=BaseSample(&objA,t);
        s.pos[0]=20.0f;s.pos[1]=2.0f;s.pos[2]=30.0f;
        s.grounded=true;
        s.hasGroundBelow=true;s.groundClearance=0.05f;
        s.hasSurfaceAbove=true;s.surfaceAboveY=18.0f;
        const auto d=ug::Step(st,s,0.5f);
        Check(d.action==ug::Action::none,"walking under a bridge never false-triggers");
        // Note: underTerrain is true when bridge is >2.5m overhead, so safePos stays at the open-air point rather than bridge ceiling.
        Check(Near(st.safePos[0],10.0f) && Near(st.safePos[1],5.0f),"bridge overhead does not pollute safePos");
    }

    // 4. Brief glitch under terrain (< kUnderConfirmMs) followed by normal ground does not trigger.
    {
        auto s=BaseSample(&objA,5100);
        s.pos[0]=10.0f;s.pos[1]=-5.0f;s.pos[2]=-20.0f;
        s.grounded=false;s.hasGroundBelow=false;
        s.hasSurfaceAbove=true;s.surfaceAboveY=5.0f;
        Check(ug::Step(st,s,0.5f).action==ug::Action::none,"initial underground sample starts confirmation timer");
        s.ms=5500; // 400 ms < 600 ms
        Check(ug::Step(st,s,0.5f).action==ug::Action::none,"400 ms under terrain does not yet recover");
        // Back on ground resets confirmation timer.
        s.ms=5600;s.pos[1]=5.0f;s.grounded=true;s.hasGroundBelow=true;s.groundClearance=0.0f;s.hasSurfaceAbove=false;
        Check(ug::Step(st,s,0.5f).action==ug::Action::none && st.underSince==0,"returning to ground clears confirmation timer");
    }

    // 5. Sustained underground fall with overhead surface inside PlayArea recovers directly onto surface + liftMargin.
    {
        auto s=BaseSample(&objA,6000);
        s.pos[0]=42.0f;s.pos[1]=-8.0f;s.pos[2]=11.0f;
        s.grounded=false;s.hasGroundBelow=false;
        s.hasSurfaceAbove=true;s.surfaceAboveY=12.0f;
        Check(ug::Step(st,s,0.5f).action==ug::Action::none,"first tick under terrain starts timer");
        s.ms=6500;s.pos[1]=-18.0f;
        Check(ug::Step(st,s,0.5f).action==ug::Action::none,"500 ms under terrain still waiting");
        s.ms=6600;s.pos[1]=-22.0f;
        const auto d=ug::Step(st,s,0.5f);
        Check(d.action==ug::Action::toSurface,"600 ms under terrain triggers surface recovery");
        Check(Near(d.target[0],42.0f) && Near(d.target[1],12.5f) && Near(d.target[2],11.0f),
              "surface recovery places actor at (x, surfaceAboveY + liftMargin, z)");
    }

    // 6. Cooldown suppresses immediate re-trigger even if still reporting underground.
    {
        auto s=BaseSample(&objA,7000);
        s.pos[0]=42.0f;s.pos[1]=-50.0f;s.pos[2]=11.0f;
        s.grounded=false;s.hasGroundBelow=false;
        s.hasSurfaceAbove=true;s.surfaceAboveY=12.0f;
        Check(ug::Step(st,s,0.5f).action==ug::Action::none,"within 2000 ms cooldown no recovery");
        s.ms=8500;
        Check(ug::Step(st,s,0.5f).action==ug::Action::none,"still inside cooldown at +1900 ms");
    }

    // 7. After cooldown, falling below PlayArea floor with no overhead surface falls back to safePos + liftMargin.
    {
        auto s=BaseSample(&objA,9000);
        s.pos[0]=999.0f;s.pos[1]=-55.0f;s.pos[2]=999.0f;
        s.grounded=false;s.hasGroundBelow=false;
        s.hasSurfaceAbove=false;s.insidePlayArea=false;
        Check(ug::Step(st,s,1.5f).action==ug::Action::none,"deep void below floor starts short confirmation timer");
        s.ms=9200;
        Check(ug::Step(st,s,1.5f).action==ug::Action::none,"200 ms below floor still waiting (< 250 ms)");
        s.ms=9250;s.pos[1]=-65.0f;
        const auto d=ug::Step(st,s,1.5f);
        Check(d.action==ug::Action::toSafePos,"250 ms below PlayArea floor with no overhead surface recovers to safePos");
        Check(Near(d.target[0],10.0f) && Near(d.target[1],6.5f) && Near(d.target[2],-20.0f),
              "safePos recovery adds vehicle liftMargin");
    }

    // 8. Underground outside PlayArea prefers safePos over out-of-bounds overhead surface.
    {
        auto s=BaseSample(&objA,12000);
        s.pos[0]=3000.0f;s.pos[1]=-10.0f;s.pos[2]=3000.0f;
        s.grounded=false;s.hasGroundBelow=false;
        s.hasSurfaceAbove=true;s.surfaceAboveY=5.0f;s.insidePlayArea=false;
        Check(ug::Step(st,s,0.5f).action==ug::Action::none,"OOB underground starts timer");
        s.ms=12600;
        const auto d=ug::Step(st,s,0.5f);
        Check(d.action==ug::Action::toSafePos && Near(d.target[0],10.0f),
              "outside PlayArea prefers in-bounds safePos over OOB overhead surface");
    }

    // 9. OriginShift shifts saved safePos identically.
    {
        const float off[3]={-100.0f,0.0f,250.0f};
        ug::ShiftOrigin(st,off);
        Check(Near(st.safePos[0],-90.0f) && Near(st.safePos[1],5.0f) && Near(st.safePos[2],230.0f),
              "OriginShift shifts safePos");
    }

    // 10. Switching to a different object resets state and falls back to overhead surface if no safePos yet.
    {
        auto s=BaseSample(&objB,15000);
        s.pos[0]=5.0f;s.pos[1]=-12.0f;s.pos[2]=6.0f;
        s.grounded=false;s.hasGroundBelow=false;
        s.hasSurfaceAbove=true;s.surfaceAboveY=2.0f;s.insidePlayArea=false;
        Check(ug::Step(st,s,0.5f).action==ug::Action::none && !st.hasSafe,"new object resets previous object's safePos");
        s.ms=15600;
        const auto d=ug::Step(st,s,0.5f);
        Check(d.action==ug::Action::toSurface && Near(d.target[1],2.5f),
              "without prior safePos, overhead surface is used even outside PlayArea");
    }

    // 11. Invalid/dead sample clears pending timer and never recovers.
    {
        auto s=BaseSample(&objB,20000);
        s.pos[0]=0.0f;s.pos[1]=-20.0f;s.pos[2]=0.0f;
        s.hasSurfaceAbove=true;s.surfaceAboveY=0.0f;
        ug::Step(st,s,0.5f);
        Check(st.underSince==20000,"timer armed");
        s.valid=false;s.ms=20700;
        Check(ug::Step(st,s,0.5f).action==ug::Action::none && st.underSince==0,"invalid/dead sample clears timer");
    }

    // 12. Reset clears all state.
    ug::Reset(st);
    Check(st.tracked==nullptr && !st.hasSafe && st.underSince==0 && st.lastRecoverMs==0,"Reset clears state");

    // Blast 1B on streamed terrain: no measured play floor, only the surface above the player.
    {
        auto s=BaseSample(&objA,21000);
        s.pos[0]=-252.5f;s.pos[1]=-24.0f;s.pos[2]=220.8f;
        s.hasPlayFloor=false;s.hasGroundBelow=false;
        s.hasSurfaceAbove=true;s.surfaceAboveY=-14.2f;
        Check(ug::Step(st,s,0.5f).action==ug::Action::none,"1B: start confirmation");
        s.ms+=500;
        Check(ug::Step(st,s,0.5f).action==ug::Action::none,"1B: still falling at 500 ms");
        s.ms+=100;
        const auto d=ug::Step(st,s,0.5f);
        Check(d.action==ug::Action::toSurface && Near(d.target[0],s.pos[0]) &&
              Near(d.target[1],-13.7f) && Near(d.target[2],s.pos[2]),"1B: lift to the streamed surface at 600 ms");

        ug::Reset(st);
        ug::Step(st,s,0.5f);
        Check(st.underSince==s.ms,"1B: timer armed before the block is unpublished");
        s.valid=false;
        for(unsigned elapsed:{0u,500u,600u,1200u}) {
            s.ms=21600+elapsed;
            Check(ug::Step(st,s,0.5f).action==ug::Action::none && st.underSince==0,
                  "1B: unpublished ground cancels confirmation and cannot trigger recovery");
        }
    }

    // The worm can pick up an already falling player or their vehicle. Time
    // under its control must not count toward a recovery on release.
    for(float lift:{0.5f,2.5f}) {
        ug::Reset(st);
        auto s=BaseSample(lift==0.5f?&objA:&objB,30000);
        s.grounded=s.hasGroundBelow=true;s.pos[1]=3.0f;
        ug::Step(st,s,lift);
        s.grounded=s.hasGroundBelow=false;s.pos[1]=-8.0f;
        s.hasSurfaceAbove=true;s.surfaceAboveY=2.0f;
        s.ms+=100;
        ug::Step(st,s,lift);
        s.ms+=500;
        Check(ug::Step(st,s,lift).action==ug::Action::none && st.underSince==30100,
              "a half-second fall is pending before intake");
        st.underSince=0; // UnderPlayer and UnderVehicle relinquish control.
        s.ms+=8000;
        Check(ug::Step(st,s,lift).action==ug::Action::none && st.underSince==s.ms &&
              st.hasSafe && Near(st.safePos[1],3.0f),"release starts a new fall with the original safe point");
        s.ms+=500;
        Check(ug::Step(st,s,lift).action==ug::Action::none,"no recovery at 500 ms after release");
        s.ms+=100;
        const auto d=ug::Step(st,s,lift);
        Check(d.action==ug::Action::toSurface && Near(d.target[1],s.surfaceAboveY+lift),
              "a real fall still recovers at 600 ms after release");
        s.ms+=100;
        Check(ug::Step(st,s,lift).action==ug::Action::none,"only one recovery after release");
    }

    std::printf("underground_recover_test: %d checks passed\n",checks);
    return 0;
}
