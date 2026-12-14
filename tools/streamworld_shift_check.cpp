// The origin shift probe's pure part (src/streamworld_shift_logic.h): the autopilot's request, the round trip's
// offsets, the samples' schedule and the height threshold.
//   cmake --build build --target streamworld_shift_check && build\streamworld_shift_check.exe
#include "streamworld_shift_logic.h"
#include <cstdio>

namespace {
int failures=0,checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){++failures;std::printf("FAIL %s\n",what);}
}
}  // namespace

int main() {
    using namespace swshift;
    const char* why="";
    Request r;
    Check(ParseRequest("mode=ABC d=2000 n=6",r,&why),"the full request parses");
    Check(r.modeCount==3 && r.modes[0]==Mode::kPingpong && r.modes[1]==Mode::kRecentre && r.modes[2]==Mode::kRebuild,"modes in order");
    Check(r.d==2000.0f && r.n==6 && r.waitMs==10000,"d, n, the default wait");
    Check(ParseRequest("  n=5   mode=b wait=3 d=-750.5 ",r,&why),"any order, lower case, a negative d");
    Check(r.modeCount==1 && r.modes[0]==Mode::kRecentre && r.n==6 && r.waitMs==3000 && r.d==-750.5f,"n odd rounded up to even");
    Request keep;
    keep.d=123.0f;
    Check(!ParseRequest("d=2000",keep,&why) && keep.d==123.0f,"no mode: refused, the request untouched");
    Check(!ParseRequest("mode=AA",r,&why),"a mode twice");
    Check(!ParseRequest("mode=D",r,&why),"an unknown mode");
    Check(!ParseRequest("mode=A d=0.5",r,&why),"d under a metre");
    Check(!ParseRequest("mode=A d=1e9",r,&why),"d too far");
    Check(!ParseRequest("mode=A d=nan",r,&why),"d not a number");
    Check(!ParseRequest("mode=A n=0",r,&why) && !ParseRequest("mode=A n=201",r,&why),"n out of range");
    Check(!ParseRequest("mode=A n=3x",r,&why),"n not whole");
    Check(!ParseRequest("mode=A x=1",r,&why),"an unknown key");
    Check(!ParseRequest("mode=A d",r,&why),"a token without a value");
    Check(!ParseRequest("mode=A d=",r,&why),"an empty value");
    Check(!ParseRequest(nullptr,r,&why),"no text");

    float off[4];
    Offset(2000.0f,0,off);
    Check(off[0]==2000.0f && off[1]==0.0f && off[2]==2000.0f && off[3]==0.0f,"shift 0 is +d along x and z, w 0");
    Offset(2000.0f,1,off);
    Check(off[0]==-2000.0f && off[2]==-2000.0f,"shift 1 comes back");
    float net=0.0f;
    for(int k=0;k<6;++k){Offset(2000.0f,k,off);net+=off[0];}
    Check(net==0.0f,"an even count ends where it began");

    Check(DueAfter(Tag::kPost0,0,0,10000)==Tag::kCount,"post1 not in the shift's own tick");
    Check(DueAfter(Tag::kPost0,1,16,10000)==Tag::kPost1,"post1 the next tick");
    Check(DueAfter(Tag::kPost1,30,999,10000)==Tag::kCount && DueAfter(Tag::kPost1,60,1000,10000)==Tag::kPost60,"post60 a second on");
    Check(DueAfter(Tag::kPost60,500,9999,10000)==Tag::kCount && DueAfter(Tag::kPost60,600,10000,10000)==Tag::kPost600,"post600 at the wait's end");
    Check(DueAfter(Tag::kPost600,1,99999,10000)==Tag::kCount && DueAfter(Tag::kPre,1,99999,10000)==Tag::kCount,"nothing after post600 or pre");

    Check(RestoresBounds(Mode::kRecentre) && RestoresBounds(Mode::kRebuild) && !RestoresBounds(Mode::kPingpong),"B and C write the bounds back");
    Check(RebuildsCaches(Mode::kRebuild) && !RebuildsCaches(Mode::kRecentre),"C alone rebuilds");
    // The tank's body in the first live run (max at +0x60.., min z +0x6C, min x / y +0x70 / +0x74).
    const float raw[6]={-226.98f,3.26f,226.83f,222.5f,-234.63f,1.70f};
    float lo[3],hi[3];
    AabbOf(raw,lo,hi);
    Check(lo[0]==-234.63f && lo[1]==1.70f && lo[2]==222.5f && hi[0]==-226.98f && hi[1]==3.26f && hi[2]==226.83f,"the AABB's layout");
    const float b3[3]={-3000.0f,-3000.0f,-3000.0f},B3[3]={3000.0f,3000.0f,3000.0f};
    const float m1[3]={2000.0f,-3000.0f,2000.0f},M1[3]={8000.0f,3000.0f,8000.0f};
    Check(Inside(lo,hi,b3,B3) && !Inside(lo,hi,m1,M1),"inside the stock world, outside a world moved +5000 without the tank");
    const float edge[3]={-234.63f,1.70f,222.5f};
    Check(Inside(lo,hi,edge,B3),"touching the bounds is inside");
    const float nanHi[3]={NAN,3.0f,3.0f};
    Check(!Inside(lo,nanHi,b3,B3),"a NaN AABB is out");
    Check(HeightOk(1.20f,1.24f) && !HeightOk(1.20f,1.26f) && !HeightOk(1.2f,NAN),"the height threshold is 5 cm");

    std::printf("streamworld_shift_check: %d checks, %d failed\n",checks,failures);
    return failures ? 1 : 0;
}
