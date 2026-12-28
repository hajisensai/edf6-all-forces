// No D3D device required. The scene census never treats a different
// stream, a different draw call or different resource layout as a match.
#include "gpufx/gpufx_instance12_logic.h"
#include "gpufx/gpufx_mesh12_session.h"
#include <cstdio>
#include <limits>

namespace {
using namespace crew::instance12;
unsigned tests=0;
#define CHECK(x) do {++tests;if(!(x)){std::printf("failure at %u: %s\n",__LINE__,#x);return false;}}while(0)
bool Test() {
    CHECK(Window(7)==0 && Window(8)==8 && Window(8+kSteps-1)==8 && !Window(8+kSteps));
    CHECK(Window(120)==120 && Window(600)==600 && Window(1800)==1800 && Window(3600)==3600);
    unsigned sampled=0;
    for(unsigned i=0;i<12000;++i)sampled+=Window(i)!=0;
    CHECK(sampled==kSteps*5);
    CHECK(Eligible(kCached,3,4,0,0,0,4,true) && Eligible(kMaterial,3,4,0,0,0,4,true));
    CHECK(!Eligible(kCached,3,4,0,0,0,3,true) && !Eligible(kMaterial,3,4,0,0,0,4,false));
    CHECK(!Eligible(kCached,0,1,0,0,0,1,true) && !Eligible(kMaterial,3,0,0,0,0,0,true));
    CHECK(!Eligible(kCached,3,1,1,0,0,1,true) && !Eligible(kMaterial,3,1,0,-1,0,1,true));
    CHECK(!Eligible(0x10FF559,3,1,0,0,0,1,true) && !Eligible(kMaterial,3,1,0,0,1,1,true));
    Count many{};
    many.Add(200000,500000);
    CHECK(many.indices==100000000000ull && many.instances==500000 && many.calls==1);
    Census c;
    Sample s{kMaterial,1,0};
    s.vs={7204,0x2C0CB801};
    s.ps={5428,0x19A63CCE};
    s.layout={8,14};s.stride[0]=36;s.stride[1]=16;s.indexFormat=57;s.targets=127;s.depth=40;
    bool first=false;
    c.Start();
    auto* row=c.Add(s,1,90,10,first);
    CHECK(row && first && c.used==1 && row->groups==1 && row->count.calls==1);
    c.Add(s,1,3,1,first);
    CHECK(!first && row->longest==2 && row->count.indices==903);
    c.Add(s,2,6,2,first);
    CHECK(!first && row->groups==2 && row->longest==2 && row->count.peak==10);
    auto separate=[&](auto change) {
        auto a=s;change(a);
        auto* next=c.Add(a,2,6,1,first);
        return first && next && next!=row && next->count.calls==1;
    };
    CHECK(separate([](Sample& a){a.origin=kCached;}));
    CHECK(separate([](Sample& a){a.pass=3;}));
    CHECK(separate([](Sample& a){a.flags=1;}));
    CHECK(separate([](Sample& a){a.vs.stamp^=1;}));
    CHECK(separate([](Sample& a){a.ps.bytes+=1;}));
    CHECK(separate([](Sample& a){a.layout.stamp^=2;}));
    CHECK(separate([](Sample& a){a.stride[0]=16;}));
    CHECK(separate([](Sample& a){a.stride[1]=8;}));
    CHECK(separate([](Sample& a){a.indexFormat=42;}));
    CHECK(separate([](Sample& a){a.targets=0;}));
    CHECK(separate([](Sample& a){a.depth=0;}));
    CHECK(separate([](Sample& a){a.slice=2;}));
    c.Start();
    CHECK(!c.used && !c.total.calls && !c.groups);
    for(unsigned i=0;i<kMaxRows;++i) {
        s.layout.stamp=i;
        CHECK(c.Add(s,1,3,2,first) && first);
    }
    s.layout.stamp=kMaxRows;
    CHECK(!c.Add(s,2,3,2,first) && !first && c.overflow==1);
    CHECK(c.used==kMaxRows && c.total.calls==kMaxRows+1 && c.total.indices==(kMaxRows+1)*6);
    s.layout.stamp=0;
    CHECK(c.Add(s,2,6,3,first) && !first && c.rows[0].count.calls==2);
    crew::geometry12::Session availability;
    std::uint64_t ticket=0;
    availability.RequireOffline();
    CHECK(!availability.Current(ticket));
    availability.Set(true);
    CHECK(availability.Refresh(ticket) && availability.Current(ticket));
    availability.Set(false);availability.Set(true);
    CHECK(!availability.Current(ticket));
    return true;
}
}
int main() {
    if(!Test())return 1;
    std::printf("instance12 admission and census: %u checks passed\n",tests);
    return 0;
}
