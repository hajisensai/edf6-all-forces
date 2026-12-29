// One game-thread terrain survey and its origin-independent room snapshot.
#include "../src/wind_ground_logic.h"
#include "../src/wind_ground_stream.h"
#include <cmath>
#include <cstdio>
#include <limits>

using namespace crew::windground;
namespace {
int checks=0,failures=0;
void Check(bool ok,int line) {
    ++checks;
    if(!ok){std::printf("FAIL line %d\n",line);++failures;}
}
#define CHECK(e) Check((e),__LINE__)
struct Elevations final : crew::streamworld::Terrain {
    double At(double x,double z) const noexcept override {return 573.25+x/100.-z/50.;}
};

void Coverage() {
    Survey survey;
    const Domain range{-1920.f,-1536.f,3840.f,3072.f,96,96,false};
    unsigned queries=0;
    auto read=[&](double x,double z,Cell& p) {
        ++queries;
        p.y=static_cast<float>(x+2*z);p.roughness=.6f;
        return Result::found;
    };
    auto more=[](){return false;};
    auto busy=[](double,double,Cell&){return Result::busy;};
    CHECK(!survey.Advance(range,busy,more)); // loading, not a permanent gap
    const auto first=survey.Advance(range,read,more);
    CHECK(first && first->cells.size()==96*96 && queries==48);
    const auto revision=first->revision;
    const auto early=first->cells[0].y;
    for(const auto& c:first->cells)CHECK(c.known); // coarse level spans entire domain
    std::shared_ptr<const Map> map;
    unsigned slices=0;
    while(!survey.Complete() && ++slices<500) {
        queries=0;map=survey.Advance(range,read,more);
        CHECK(queries>0 && queries<=48);
    }
    CHECK(survey.Complete() && map && map->revision>revision);
    for(unsigned z=0;z<96;++z)for(unsigned x=0;x<96;++x) {
        const Cell& c=map->cells[z*96+x];
        CHECK(c.known && c.roughness==.6f && c.y==(-1900.f+40.f*x)+2*(-1520.f+32.f*z));
    }
    CHECK(first->revision==revision && first->cells[0].y==early);
    queries=0;
    for(int i=0;i<100;++i)CHECK(survey.Advance(range,read,more)==map);
    CHECK(queries==300); // bounded refresh reuses unchanged immutable snapshots
    auto other=range;other.minX+=32;
    CHECK(!survey.Advance(other,busy,more)); // changed bounds cannot serve stale heights
    queries=0;const auto changed=survey.Advance(other,read,[](){return true;});
    CHECK(queries==1 && changed && changed->revision>map->revision);
    other.streamed=true;
    CHECK(!survey.Advance(other,busy,more));
    other.nx=0;CHECK(!survey.Advance(other,read,more));
    other.nx=97;CHECK(!survey.Advance(other,read,more));
    other.nx=16;other.sizeX=NAN;CHECK(!survey.Advance(other,read,more));
    survey.Clear();CHECK(!survey.Complete() && !survey.Advance(range,busy,more));
}
void Missing() {
    Survey s;
    Domain d{-1,-2,19,23,19,23,false};
    auto sample=[](double x,double z,Cell& p) {
        if(x>.1 && x<1.)return Result::missing;
        p.y=z>20 ? NAN : float(10*x+z);
        p.roughness=x<0 ? -1.f : 2.f;
        return Result::found;
    };
    std::shared_ptr<const Map> m;
    for(int i=0;i<60 && !s.Complete();++i)m=s.Advance(d,sample,[](){return false;});
    CHECK(s.Complete() && m && m->nx==19 && m->nz==23);
    for(unsigned z=0;z<d.nz;++z)for(unsigned x=0;x<d.nx;++x) {
        const auto& c=m->cells[z*19+x];
        if(x==1 || z==22)CHECK(!c.known);
        else CHECK(c.known && c.y==10*(x-.5f)+z-1.5f && c.roughness==(x>0 ? 1.f : 0.f));
    }
}
void RetainedSnapshots() {
    Survey survey;
    const Domain d{0,0,10,10,1,1,false};
    auto news=[&](float height){
        return survey.Advance(d,[&](double,double,Cell& p) {
            p.y=height;return Result::found;
        },[](){return false;});
    };
    auto a=news(1.f);
    const auto held=news(2.f);
    std::weak_ptr<const Map> old=a;
    CHECK(!old.expired() && held->cells[0].y==2.f);
    a.reset();
    CHECK(old.expired());
    for(int i=3;i<20;++i) {
        auto latest=news(static_cast<float>(i));
        CHECK(!old.lock() && held->cells[0].y==2.f && latest->cells[0].y==i);
    }
    survey.Clear();CHECK(held->cells[0].y==2.f);
}
void Origins() {
    using namespace crew;
    Cell value{};
    auto pending=[](float,float,float&,int&){return Result::busy;};
    auto absent=[](float,float,float&,int&){return Result::missing;};
    for(float shift:{-2048.f,0.f,3072.f}) {
        const float moved[]={shift,15.f,-shift};
        unsigned rays=0;
        auto ray=[&](float x,float z,float& y,int& material){
            ++rays;CHECK(x==16+shift && z==-23-shift);
            y=98;material=plume::kGrass;return Result::found;
        };
        CHECK(LocalSample(16,-23,moved,value,pending,ray)==Result::busy && !rays);
        CHECK(LocalSample(16,-23,moved,value,absent,ray)==Result::found && rays==1);
        CHECK(value.y==83 && value.roughness==Roughness(plume::kGrass));
        auto grid=[](float,float,float& y,int& kind){y=100;kind=plume::kPaving;return Result::found;};
        CHECK(LocalSample(16,-23,moved,value,grid,ray)==Result::found && rays==1 && value.y==85);
    }
    CHECK(Roughness(plume::kWater)<Roughness(plume::kPaving) && Roughness(plume::kGrass)>Roughness(plume::kSand));
}
void Stream() {
    namespace sw=crew::streamworld;
    namespace sf=sw::surface;
    sw::Edits ground;
    Cell c{};
    CHECK(StreamCell(ground,nullptr,sw::kRangeOriginY,-301,155,c)==Result::found);
    CHECK(std::fabs(c.y-.8f)<1.e-4f && c.known);
    CHECK(StreamCell(ground,nullptr,0,65000,-64000,c)==Result::found);
    CHECK(c.y==static_cast<float>(sw::Ground(65000,-64000)) && c.roughness>=0 && c.roughness<=1);
    CHECK(StreamCell(ground,nullptr,0,NAN,40,c)==Result::missing);
    CHECK(StreamCell(ground,nullptr,INFINITY,0,0,c)==Result::missing);
    auto site=std::make_shared<Elevations>();
    auto cover=std::make_shared<sf::Surface>();
    cover->blocks.resize(sf::kNearBlocks*sf::kNearBlocks);
    const unsigned idx=(-sf::kNearFirst)*sf::kNearBlocks-sf::kNearFirst;
    auto& tile=cover->blocks[idx];
    tile.cls.assign(sf::kNodes*sf::kNodes,sf::kTree);
    tile.depth.assign(sf::kNodes*sf::kNodes,0);
    ground.SetBase(std::make_shared<sf::SurfaceTerrain>(site,cover));
    CHECK(StreamCell(ground,cover.get(),570,16,8,c)==Result::found);
    CHECK(c.y==3.25f && c.roughness==CoverDrag(sf::kTree));
    tile.cls.assign(sf::kNodes*sf::kNodes,sf::kWater);
    tile.depth.assign(sf::kNodes*sf::kNodes,100);
    CHECK(StreamCell(ground,cover.get(),570,16,8,c)==Result::found);
    CHECK(std::fabs(c.y-3.10f)<1.e-4f && c.roughness==CoverDrag(sf::kWater));
    // The elevation grid extends beyond the colour map. Its edge texel
    // cannot describe both a distant inlet and an inland hillside.
    CHECK(StreamCell(ground,cover.get(),570,-60000,0,c)==Result::found);
    CHECK(c.roughness==CoverDrag(sf::kWater));
    CHECK(StreamCell(ground,cover.get(),570,60000,0,c)==Result::found);
    CHECK(c.roughness==CoverDrag(sf::kGrass));
}
} // namespace
int main() {
    Coverage();Missing();RetainedSnapshots();Origins();Stream();
    std::printf("wind_ground %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
