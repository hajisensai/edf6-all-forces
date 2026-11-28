// src/runeblade_beacon_logic.h over barrage_plan.h's kind ether: the Ether Barrage Beacon's pillars frame by frame.
#include "runeblade_beacon_logic.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
int checks=0;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok) { std::printf("FAIL: %s\n",why); std::exit(1); }
}
}  // namespace

int main() {
    using namespace crew;
    using namespace crew::runeblade::beacon;
    barrage::Setup s;
    s.target[0]=100.0f;s.target[1]=20.0f;s.target[2]=-50.0f;
    s.heading[0]=0.6f;s.heading[1]=0.0f;s.heading[2]=0.8f;
    s.seed=barrage::Seed(s.target,s.heading,static_cast<int>(barrage::Kind::ether));
    barrage::Round r[barrage::kMaxRounds];
    const int n=barrage::Plan(barrage::Kind::ether,s,[](float,float,float){return 20.0f;},r,barrage::kMaxRounds);
    Check(n==barrage::kEtherPillars,"a row of kEtherPillars pillars");
    Check(std::fabs(r[0].to[0]-100.0f)<0.01f && std::fabs(r[0].to[2]+50.0f)<0.01f,"the first on the beacon");
    for(int i=1;i<n;++i) {
        const float dx=r[i].to[0]-r[i-1].to[0],dz=r[i].to[2]-r[i-1].to[2];
        Check(std::fabs(dx-0.6f*barrage::kEtherStep)<0.01f && std::fabs(dz-0.8f*barrage::kEtherStep)<0.01f,
              "each a step further along the heading");
        Check(Impact(r[i])-Impact(r[i-1])==barrage::kEtherGap,"each a gap after the last");
        Check(r[i].launch>=r[i-1].launch,"planned in launch order");
    }
    Check(Impact(r[0])==barrage::kEtherDelay && Impact(r[0])-kAimLead>=0,"the first strikes after the delay, aimed after the call");

    // One pillar through its phases.
    const barrage::Round& p=r[3];
    const int hit=Impact(p);
    Check(PillarAt(p,0).phase==Phase::wait && PillarAt(p,hit-kAimLead-1).phase==Phase::wait,"waits first");
    const Pillar aim=PillarAt(p,hit-kAimLead);
    Check(aim.phase==Phase::aim && aim.head[1]==p.to[1] && std::fabs(aim.top[1]-(p.to[1]+kSky))<0.01f,
          "aims from its spot into the sky");
    Check(PillarAt(p,p.launch-1).phase==Phase::aim,"aims until its round leaves");
    float last=1e9f;
    bool down=true,straight=true;
    for(int f=p.launch;f<hit;++f) {
        const Pillar q=PillarAt(p,f);
        if(q.phase!=Phase::fall)down=false;
        if(!(q.head[1]<last))down=false;
        if(q.head[1]>q.top[1] || q.head[1]<p.to[1]-0.01f)down=false;
        if(std::fabs(q.head[0]-p.to[0])>0.01f || std::fabs(q.head[2]-p.to[2])>0.01f)straight=false;
        last=q.head[1];
    }
    Check(down,"falls: its head comes down from under the top to its spot");
    Check(straight,"falls straight down over its spot");
    Check(std::fabs(PillarAt(p,p.launch).head[1]-(p.to[1]+barrage::kEtherDrop))<0.01f,"its head starts where its round leaves");
    const Pillar burn=PillarAt(p,hit);
    Check(burn.phase==Phase::burn && burn.head[1]==p.to[1],"burns from its spot at its strike");
    Check(PillarAt(p,hit+kBurn-1).phase==Phase::burn && PillarAt(p,hit+kBurn).phase==Phase::done,"burns kBurn frames");
    Check(ShowEnd(r,n)==Impact(r[n-1])+kBurn,"the show ends with the last pillar's burn");
    Check(kInner<kCircle && kCircle>0.0f,"the inner circle within the outer");
    std::printf("runeblade_beacon: %d checks passed\n",checks);
    return 0;
}
