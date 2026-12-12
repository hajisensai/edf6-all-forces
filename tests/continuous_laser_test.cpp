#include "../src/continuous_laser_logic.h"
#include <cstdio>
#include <cstdlib>
#include <limits>
using namespace crew::continuous;

namespace {
void Check(bool ok,const char* why) {
    if(!ok) { std::fprintf(stderr,"%s\n",why);std::exit(1); }
}
}
int main() {
    static Tracks tracks{};
    Pulse p{};
    p.source.owner=11;p.source.control=12;p.source.weapon=21;p.source.family=1;
    p.object=100;p.control=101;p.at=30;
    p.axis[2]=1;p.size=.25f;p.life=15;p.speed=20;p.rgb[0]=2;
    tracks.Add(p);
    Check(!Current(tracks.streams[0],30) && !tracks.Hidden(100,101,30),"single shot stays stock");
    p.object=200;p.control=201;p.pos[0]=2;
    tracks.Add(p);
    Check(!Current(tracks.streams[0],30),"same-step siblings never imply automatic fire");
    const auto prior=tracks.revision;
    p.at=32;p.object=300;p.control=301;p.pos[0]=.25f;p.axis[2]=.8f;p.axis[0]=.6f;
    tracks.Add(p);
    Check(Current(tracks.streams[0],32) && !Current(tracks.streams[1],32),"nearest moving stream");
    Check(!tracks.Hidden(100,101,32,prior) && !tracks.Hidden(300,301,32,prior),"no suppression before publication");
    Check(tracks.Hidden(100,101,32) && tracks.Hidden(300,301,32),"no detached old or new segment");
    Check(!tracks.Hidden(100,999,32),"different lifetime at same address");
    Check(!tracks.Hidden(200,201,32),"another ray untouched");
    const Clip c=Extent(tracks.streams[0].last);
    Check(std::fabs(c.end[0]-180.25f)<.01f && std::fabs(c.end[2]-240.f)<.01f,"latest transform and game range");
    Check(Current(tracks.streams[0],33) && !Current(tracks.streams[0],35),"bridges cadence then cuts");
    Check(tracks.Hidden(100,101,35) && !tracks.Hidden(100,101,99),"no residual tail after release");
    Pulse q=p;q.at=33;q.source.muzzle=1;Check(Match(p,q)<0,"separate muzzles");
    q=p;q.at=33;q.source.control=77;Check(Match(p,q)<0,"recycled owner");
    q=p;q.at=33;q.source.family=4;Check(Match(p,q)<0,"different render class");
    q=p;q.at=42;Check(Match(p,q)<0,"separate bursts");
    q=p;q.speed=std::numeric_limits<float>::quiet_NaN();Check(!Valid(q),"non-finite speed");
    q=p;q.at=33;q.size=0;tracks.Add(q);Check(!tracks.Hidden(q.object,q.control,33),"recycled telegraph");
    q=p;q.source.weapon=0;q.source.port=0;q.at=33;
    p.source.weapon=0;
    Check(Match(p,q)>=0,"owner-only enemy or script shot");
    ViewProof proof{};
    ViewKey left{&proof,&tracks,0,0,640,720};
    ViewKey right=left;right.x=640;
    Check(!Submitted(true,4,6,0) && !Submitted(true,4,6,4),"missing or partial shape batch");
    Check(!Submitted(false,4,6,6) && !Submitted(true,4,4,4),"failed renderer or no laser submitted");
    Check(!proof.Begin(left),"first viewport unproven");
    proof.End(Submitted(true,4,6,6),false);
    Check(!proof.Begin(right),"shared native camera does not cross split-screen rectangles");
    proof.End(false,false);
    Check(proof.Begin(left),"complete shape batch enabled this viewport");
    proof.End(false,true);
    Check(proof.Begin(left),"retired tails stay hidden on idle frames");
    proof.End(false,false);
    Check(!proof.Begin(left),"failed upload or early exit revoked suppression");
    proof.End(true,false);
    Check(proof.Begin(left) && !proof.Begin(left),"abandoned frame lost proof");
    return 0;
}
