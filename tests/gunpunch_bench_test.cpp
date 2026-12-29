// Offline check of the gun-punch bench's pure half (src/gunpunch_bench_logic.h): its command line, the picture schedule at
// 60 frames a second and under it, the side camera on the right of any barrel and farther off the bigger the gun, the
// picture's box and its averaging, the rounds counted off the magazine.
#include "gun_punch.h"
#include "gunpunch_bench_logic.h"
#include <cstdio>
#include <vector>

using namespace crew::punchbench;
static int failures=0;
#define CHECK(c) do { if(!(c)) { std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++failures; } } while(0)

static void Commands() {
    Command c;
    CHECK(Parse("shot row=EDF6TR_BMPT_MISSION tag=off",&c) && c.verb==Verb::shot);
    CHECK(!std::strcmp(c.row,"EDF6TR_BMPT_MISSION") && !std::strcmp(c.tag,"off") && c.frames==180);
    CHECK(Parse("  burst tag=on  frames=240 row=V505_TANK_MISSION ",&c) && c.verb==Verb::burst && c.frames==240);
    CHECK(Parse("foot tag=on",&c) && c.verb==Verb::foot && !c.row[0]);
    CHECK(Parse("clear",&c) && c.verb==Verb::clear);
    CHECK(Parse("finish",&c) && c.verb==Verb::finish);
    CHECK(!Parse("",&c));CHECK(!Parse(nullptr,&c));CHECK(!Parse("shots row=A tag=b",&c));
    CHECK(!Parse("shot tag=off",&c));CHECK(!Parse("shot row=A",&c));CHECK(!Parse("foot",&c));
    CHECK(!Parse("shot row=A tag=..\\x",&c));CHECK(!Parse("shot row= tag=on",&c));
    CHECK(!Parse("burst row=A tag=on frames=5",&c));CHECK(!Parse("burst row=A tag=on frames=99999",&c));
    CHECK(!Parse("shot row=A tag=on side=3",&c));
    CHECK(!Parse("shot row=A tag=abcdefghijklmnopqrstuvwxyz",&c));
}
static void Schedule() {
    CHECK(MissedOffset(0,Due(0,0),0)==0);
    CHECK(MissedOffset(0,Due(0,1),1)==0);
    CHECK(MissedOffset(2,Due(2,4),4)==3);
    CHECK(MissedOffset(3,Due(3,5),5)==4);
    CHECK(MissedOffset(11,Due(11,61),61)==60);
    CHECK(MissedOffset(12,Due(12,92),92)==90);
    CHECK(MissedOffset(kAfterCount,-1,99)==0);
    for(int i=0;i<kAfterCount;++i)CHECK(!MissedOffset(i,Due(i,kAfter[i]),kAfter[i]));
    for(const int step:{1,2,3}) {
        int next=0,taken=0,last=0;
        for(int f=0;f<=kLast+step;f+=step) {
            const int i=Due(next,f);
            if(i<0)continue;
            CHECK(i>=next && kAfter[i]<=f && f-kAfter[i]<step);
            CHECK(f>last || taken==0);
            last=f;next=i+1;++taken;
        }
        CHECK(next==kAfterCount);
        if(step==1)CHECK(taken==kAfterCount);
    }
    for(const int want:{1,2,3,5,8,15,30,90}) {
        bool has=false;
        for(const int a:kAfter)has=has || a==want;
        CHECK(has);
    }
    CHECK(Due(0,0)==-1);CHECK(Due(kAfterCount,1000)==-1);
}
static void Side() {
    const float at[3]={10,3,-5};
    for(const auto& d:{std::vector<float>{0,0,1},{1,0,0},{0.5f,0.7f,-0.5f},{-0.6f,-0.1f,0.8f}}) {
        float eye[3],look[3];
        CHECK(SideView(at,d.data(),35.0f,eye,look));
        const float vx=look[0]-eye[0],vz=look[2]-eye[2];
        CHECK(std::fabs(vx*d[0]+vz*d[2])<1e-3f);                 // square to the barrel
        CHECK(d[2]*(eye[0]-look[0])-d[0]*(eye[2]-look[2])>0);     // on its right
        CHECK(std::fabs(std::sqrt(vx*vx+vz*vz)-Distance(35.0f))<1e-3f);
        CHECK((look[0]-at[0])*d[0]+(look[2]-at[2])*d[2]>0);      // looks ahead of the muzzle
    }
    float eye[3],look[3];const float up[3]={0,1,0};
    CHECK(!SideView(at,up,35.0f,eye,look));
    // By the bore, continuous: the samples in order, no two the same.
    const float flak=Distance(crew::punch::CalibreOf(L"EDF6VC_GDF005_L_100.SGO",18.0f));
    const float bmpt=Distance(crew::punch::CalibreOf(L"EDF6VC_BMPT_AP_200.SGO",18.0f));
    const float tank=Distance(crew::punch::CalibreOf(L"V_505TANK_CANNON01.SGO",3.0f));
    CHECK(bmpt<flak && flak<tank);
    CHECK(Distance(50.01f)-Distance(50.0f)<0.01f);
}
static void Pictures() {
    for(const auto& s:{std::pair<unsigned,unsigned>{3840,2160},{2560,1440},{1920,1080},{1280,720},{640,360}}) {
        const Box b=Crop(s.first,s.second);
        CHECK(b.w>0 && b.w<=kWide && b.h>0);
        CHECK(b.x+b.w*b.step<=s.first && b.y+b.h*b.step<=s.second);
        CHECK(b.w*b.step+b.step>s.first*3u/5u);
    }
    CHECK(Crop(0,0).w==0);
    const Box b{0,0,2,1,2};
    unsigned char src[2*20]={},out[8]={};       // 4 x 2 pixels, a 20-byte stride
    for(int i=0;i<4;++i){src[(i%2)*4+(i/2)*20]=static_cast<unsigned char>(10*i);src[2*4+(i%2)*4+(i/2)*20+2]=200;}
    Shrink(src,20,b,out);
    CHECK(out[0]==15 && out[1]==0 && out[3]==0xFF && out[6]==200 && out[4]==0);
}
static void Rounds() {
    int a=0,b=0;Ammo m;
    CHECK(!Left(m,&a,10));CHECK(!Left(m,&a,10));CHECK(Left(m,&a,9));CHECK(!Left(m,&a,200));
    CHECK(!Left(m,&b,5));CHECK(Left(m,&b,3));
}
int main() {
    Commands();Schedule();Side();Pictures();Rounds();
    std::printf(failures ? "%d FAILED\n" : "gunpunch bench: all ok\n",failures);
    return failures ? 1 : 0;
}
