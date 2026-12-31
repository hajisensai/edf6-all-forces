#include "sim_lod_logic.h"
#include <cstdio>
#include <cstring>
#include <limits>
#include <random>
using namespace crew::simlod;
namespace {
unsigned checks=0,failures=0;
void Check(bool ok,int line){
    ++checks;
    if(!ok && ++failures<=10)std::printf("FAIL line %d\n",line);
}
#define CHECK(x) Check((x),__LINE__)
StepArg Tick(unsigned i){return {.016f,0,1,i};}
void Timing(){
    Cadence c;
    for(unsigned i=0;i<10000;++i)CHECK(c.Next(Tick(i),1,0).act==Act::stock);
    for(unsigned n:{2u,3u})for(unsigned phase=0;phase<n;++phase){
        c.Start(0);
        unsigned next=0;
        for(unsigned i=0;i<10000;++i){
            const auto a=c.Next(Tick(i),n,phase);
            CHECK(a.act==(next==i?Act::full:Act::skip));
            if(a.act==Act::full){CHECK(a.span==(i?n:phase+1));next=i+a.span;}
        }
    }
    std::mt19937 rng(1231);
    unsigned step=0xffffff00u,last=step,promoted=0,promised=1;
    c.Start(step);
    for(int left=200000;left>0;){
        int count=1+static_cast<int>(rng()%3);
        if(count>left)count=left;
        left-=count;
        for(int rem=count-1;rem>=0;--rem,++step){
            StepArg arg{.016f,rem,count,step};
            const auto choice=c.Next(arg,1+rng()%3,step);
            const auto act=choice.act;
            CHECK(step-last<=3);
            if(act==Act::promote)++promoted;
            if(!ArgFor(arg,act).remaining){
                CHECK(promised==1 || step-last<=promised);
                if(act==Act::promote)CHECK(choice.span==static_cast<unsigned>(rem));
                last=step;
                promised=choice.span;
            }
            CHECK(ArgFor(arg,act).remaining==(act==Act::skip?1:act==Act::promote?0:rem));
        }
    }
    CHECK(promoted>0);
    for(unsigned n:{2u,3u}){
        c.Start(0);
        CHECK(c.Next(Tick(0),n,n-1).span==n);
        if(n==3)CHECK(c.Next(Tick(1),n,0).act==Act::skip);
        CHECK(c.Next({.016f,2,3,n-1},n,0).act==Act::stock);
        const auto due=c.Next({.016f,1,3,n},n,0);
        CHECK(due.act==Act::promote && due.span==1);
        CHECK(c.Next({.016f,0,3,n+1},n,0).act==Act::stock && c.span==1);
    }
    c.Start(0);
    for(unsigned i=0;i<3000;++i){
        StepArg arg{.016f,2-static_cast<int>(i%3),3,i};
        auto a=c.Next(arg,3,0);
        auto copy=ArgFor(arg,a.act);
        CHECK(a.act==Act::stock && !std::memcmp(&copy,&arg,sizeof(arg)));
    }
    Cadence rows[300]{};
    for(unsigned i=1;i<=30;++i){
        unsigned full=0;
        for(unsigned j=0;j<300;++j)full+=rows[j].Next(Tick(i),3,j).act==Act::full;
        if(i>=4)CHECK(full>=90 && full<=110);
    }
    for(unsigned j=0;j<3;++j){
        c.Start(0);c.Next(Tick(0),3,j);
        CHECK(c.Next(Tick(1),1,j).act==Act::stock && !c.reduced);
    }
    c.Start(0);c.Next(Tick(0),9,2);
    for(auto a:{StepArg{0,0,0,1},StepArg{0,-1,2,1},StepArg{0,2,2,1}})
        CHECK(c.Next(a,1,0).act==Act::stock && c.span==3 && !c.last);
    CHECK(c.Next(Tick(99),3,0).act==Act::full);
}
void Geometry(){
    View v;
    float cam[16]{};
    CHECK(!v.Set(nullptr,1,0)); CHECK(!v.Set(cam,1,0));
    cam[10]=1;
    CHECK(!v.Set(cam,.5f,0));CHECK(!v.Set(cam,3,0));
    CHECK(v.Set(cam,1.2f,0xffffffffu) && v.Fresh(2) && !v.Fresh(3));
    auto range=[&](float x,bool reduced=false,float z=0.f){
        float p[]={x,0,z};return RangeOf(Kind::soldier,p,v,reduced);
    };
    CHECK(range(249).period==1);CHECK(range(251).period==1);CHECK(range(271).period==2);
    CHECK(range(251,true).period==2);CHECK(range(401,true).period==3);
    CHECK(range(0,true,500).centre);CHECK(range(0,true,-500).centre);
    v.hasPlayer=true;
    v.playerPosition[0]=500;
    CHECK(range(505,true).period==1);
    CHECK(range(500,true,350).period==2 && !range(500,true,350).centre);
    v.hasPlayer=false;
    CHECK(range(std::numeric_limits<float>::quiet_NaN()).period==1);
    CHECK(v.Set(cam,.7f,2) && v.scale>1.49f && v.scale<1.50f);
    CHECK(range(249*v.scale,true).period==1);CHECK(range(251*v.scale,true).period==2);
    Hold h;
    h.Start(0xfffffff0u); h.Extend(0xfffffff0u,32);
    CHECK(h.Active(0xffffffffu));h.Extend(0,12);
    CHECK(h.Active(15) && !h.Active(16));h.Extend(15,12);
    CHECK(h.Active(26) && !h.Active(27));
}
void Proxy(unsigned n,bool corrected){
    Cadence c;
    double x=0,v=0,prev=0;
    for(unsigned i=0;i<(corrected?3000u:200u);++i){
        const double target=.2*i+std::sin(.1*i);
        auto a=c.Next(Tick(i),n,n-1);
        if(a.act==Act::full){
            if(corrected)CHECK(std::abs(target-x)<=std::abs(target-prev)+1e-4);
            else if(std::abs(target-x)>100){CHECK(i<200);return;}
            v=(target-x)/(corrected?a.span:1);
            prev=target;
        }
        x+=v;
    }
    CHECK(corrected);
}
}
int main(){
    Timing(); Geometry(); Proxy(2,true); Proxy(3,true); Proxy(3,false);
    std::printf("sim_lod checks=%u failures=%u\n",checks,failures);
    return failures?1:0;
}
