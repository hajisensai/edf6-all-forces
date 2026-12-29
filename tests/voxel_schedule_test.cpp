// The voxel buildings' frame, its sums (src/voxel_schedule.cpp): what hits become one event, when a step is shown, who is frozen.
#include "voxel_runtime.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

using namespace crew::voxel;

namespace {
int checks=0,failed=0;
#define CHECK(x) do { ++checks; if(!(x)) { ++failed; std::printf("line %d: %s\n",__LINE__,#x); } } while(0)

Carve Round(Int3 at,std::uint16_t damage,BodyId body=kStanding) {
    Carve c;c.kind=CarveKind::round;c.centre=at;c.reach[0]=4;c.damage=damage;c.body=body;return c;
}
Carve Blast(Int3 at,std::uint16_t reach,BodyId body=kStanding) {
    Carve c;c.kind=CarveKind::blast;c.centre=at;c.body=body;c.seed=reach;
    for(std::size_t m=1;m<kMaterials;++m)c.reach[m]=reach;
    return c;
}

void Hits() {
    std::vector<Carve> hits{Round({10,10,10},100),Round({100,100,100},50),Round({130,10,10},7),Round({-10,10,10},9)},now;
    Coalesce(hits,&now);
    CHECK(hits.empty());
    CHECK(now.size()==3 && now[0].damage==150 && now[1].damage==7 && now[2].damage==9);     // -10 is another cell than 10

    hits={Round({0,0,0},60000),Round({1,1,1},60000)};
    Coalesce(hits,&now);
    CHECK(now.size()==1 && now[0].damage==0xFFFF);

    hits={Blast({0,0,0},20),Blast({100,0,0},40),Blast({1000,0,0},10)};
    Coalesce(hits,&now);
    CHECK(now.size()==2 && now[0].centre==(Int3{100,0,0}) && now[0].reach[1]==40 && now[0].seed==40 && now[1].reach[1]==10);
    hits={Blast({0,0,0},40),Blast({100,0,0},20)};
    hits[1].reach[static_cast<std::size_t>(Material::curtain)]=90;           // each material keeps the farther of the two
    Coalesce(hits,&now);
    CHECK(now.size()==1 && now[0].reach[1]==90 && now[0].reach[2]==40);

    hits={Round({0,0,0},1),Round({0,0,0},1,3),Blast({0,0,0},4)};             // another body, another kind
    Coalesce(hits,&now);
    CHECK(now.size()==3);
}

void Many() {
    std::vector<Carve> hits,now;
    for(int i=0;i<20;++i)hits.push_back(Round({i*1000,0,0},static_cast<std::uint16_t>(i+1)));
    hits.push_back(Round({0,0,0},100));                                      // joins the first, however late it comes
    Coalesce(hits,&now);
    CHECK(now.size()==kMostCarves && hits.size()==12 && now[0].damage==101 && hits[0].damage==9);
    Coalesce(hits,&now);
    CHECK(now.size()==kMostCarves && hits.size()==4 && now[0].damage==9);
    Coalesce(hits,&now);
    CHECK(now.size()==4 && hits.empty());
    Coalesce(hits,&now);
    CHECK(now.empty());
}

// However many come while a building's shapes are made, none is lost and no more wait than there are places they fell on.
void Waiting() {
    std::vector<Carve> hits;
    std::uint64_t given=0;
    for(int i=0;i<200000;++i) {
        const auto d=static_cast<std::uint16_t>(1+i%3);
        given+=d;
        Await(hits,Round({(i%300)*kLeastCell+5,(i%7)*kLeastCell+5,-5},d));
    }
    std::uint64_t kept=0;
    for(const Carve& c:hits)kept+=c.damage;
    CHECK(kept==given);
    CHECK(hits.size()<=2*kThickHits);
    hits.clear();hits.shrink_to_fit();
    for(int i=0;i<30000;++i)Await(hits,Round({i*kLeastCell+5,5,5},1));      // all apart: all of them wait
    CHECK(hits.size()==30000 && hits[29999].centre.x==29999*kLeastCell+5);
    hits.clear();hits.shrink_to_fit();
    for(int i=0;i<30000;++i)Await(hits,Blast({i%2*100,0,i%5*4000},static_cast<std::uint16_t>(i==12345 ? 99 : 10)));
    CHECK(std::any_of(hits.begin(),hits.end(),[](const Carve& c) { return c.reach[1]==99; }) && hits.size()<=2*kThickHits);
}

void Settling() {
    Carve rest;rest.kind=CarveKind::settle;rest.body=2;
    std::vector<Carve> hits{Round({0,0,0},5,2),rest,Round({0,0,0},5,2)},now;
    Coalesce(hits,&now);
    CHECK(now.size()==3 && now[1].kind==CarveKind::settle);
    hits={rest,rest};
    Coalesce(hits,&now);
    CHECK(now.size()==2);
}

void Freezing() {
    CHECK(PickToFreeze({})==kMostTaken);
    CHECK(PickToFreeze({{200,0,20},{500,0,20},{900,1,20},{800,0,5},{100,0,99}})==1);
    CHECK(PickToFreeze({{59,0,20},{900,1,20},{800,0,5}})==kMostTaken);
    CHECK(PickToFreeze({{60,0,10}})==0);
}
void Agreeing() {
    using W=RoomWord;
    {   // Alone: as soon as this machine knows.
        Accord a;
        CHECK(a.Decide(Able::unknown,0,true,0)==W::waiting && a.Decide(Able::unknown,0,true,99)==W::waiting);
        CHECK(a.Decide(Able::yes,0,false,100)==W::on && a.Decide(Able::no,0,false,101)==W::on);        // once
        Accord b;
        CHECK(b.Decide(Able::no,0,false,0)==W::off && b.Who()==0 && b.Decide(Able::yes,0,false,1)==W::off);
    }
    {   // Everybody asked first; one that cannot: none does.
        Accord a;
        a.Said(2,true);
        CHECK(a.Decide(Able::yes,2,false,0)==W::waiting && a.Decide(Able::yes,2,false,1000)==W::waiting);
        a.Said(3,true);
        CHECK(a.Decide(Able::yes,2,true,1001)==W::on);
        a.Said(4,false);                        // came later: its own affair
        CHECK(a.Decide(Able::yes,3,true,1002)==W::on);
        Accord b;
        b.Said(2,true);b.Said(3,false);
        CHECK(b.Decide(Able::unknown,3,false,0)==W::off && b.Who()==3);
        b.Left(3);
        CHECK(b.Decide(Able::yes,1,false,1)==W::off);
    }
    {   // One that never answers holds the first hit for so long, and no longer.
        Accord a;
        CHECK(a.Decide(Able::yes,1,false,10)==W::waiting && a.Decide(Able::yes,1,true,500)==W::waiting);
        CHECK(a.Decide(Able::yes,1,true,500+kMostAsk-0.1)==W::waiting && a.Decide(Able::yes,1,false,500+kMostAsk)==W::on);
        Accord b;
        b.Said(2,true);b.Left(2);
        CHECK(b.Decide(Able::yes,1,false,0)==W::waiting && b.Decide(Able::yes,0,false,1)==W::on);
        Accord c;c.Keep();
        CHECK(c.Decide(Able::yes,5,false,0)==W::on);
        c.Reset();
        CHECK(c.Decide(Able::yes,5,false,0)==W::waiting);
    }
}
// The column farthest from what still stands, as by trying every pair; and in the time a frame has for it.
void Dug() {
    unsigned seed=7;
    const auto next=[&] { seed=seed*1103515245u+12345u;return seed>>16&0x7FFF; };
    double slow=0,quick=0;
    const auto ms=[] { return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    for(int n=0;n<60;++n) {
        const int wide=n<40 ? 1+static_cast<int>(next()%20) : 52,deep=n<40 ? 1+static_cast<int>(next()%20) : 48;
        const int x=n%2 ? 128 : 100,z=128;
        std::vector<std::uint8_t> kind(static_cast<std::size_t>(wide*deep));
        for(int r=0;r<deep;++r)for(int c=0;c<wide;++c)
            kind[static_cast<std::size_t>(r*wide+c)]=static_cast<std::uint8_t>(n<40 ? next()%3 : c+r<wide ? 1 : 2);
        if(n==3)for(auto& k:kind)k=2;
        std::size_t best=kind.size();double reach=-1;
        const double from=ms();
        for(int a=0;a<wide*deep;++a)if(kind[static_cast<std::size_t>(a)]==2) {
            double d=100.0*kUnit;
            for(int b=0;b<wide*deep;++b)if(kind[static_cast<std::size_t>(b)]==1)
                d=(std::min)(d,std::hypot(static_cast<double>((a%wide-b%wide)*x),static_cast<double>((a/wide-b/wide)*z)));
            if(d>reach){reach=d;best=static_cast<std::size_t>(a);}
        }
        const double mid=ms();
        double got=0;
        const std::size_t at=Deepest(kind,wide,deep,x,z,&got);
        if(n>=40){slow+=mid-from;quick+=ms()-mid;}
        if(best==kind.size()){CHECK(at==best);continue;}
        CHECK(at==best && std::abs(got-reach)<1e-6);
    }
    std::printf("dug: %.3f ms a building by every pair, %.3f\n",slow/20,quick/20);
    CHECK(quick<slow*0.25);
}
}  // namespace

int main() {
    Dug();
    Hits();Many();Waiting();Settling();Freezing();Agreeing();
    std::printf("%d checks, %d failed\n",checks,failed);
    return failed!=0 || checks==0 ? 1 : 0;
}
