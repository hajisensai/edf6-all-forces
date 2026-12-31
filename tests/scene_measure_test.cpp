// scene_draw/measure_logic.h against counts worked out by hand and by a plain recount.
#include "scene_draw/measure_logic.h"
#include <cstdio>
#include <map>
#include <random>
#include <utility>
using namespace crew::scenedraw;
namespace {
int checks=0,failures=0;
#define CHECK(x) do{++checks;if(!(x)){++failures;std::printf("FAIL %d: %s\n",__LINE__,#x);}}while(0)
DrawNote N(unsigned pass,std::uint64_t exact,std::uint64_t loose,std::uint32_t segment,bool model=true) {
    DrawNote n;n.pass=static_cast<std::uint8_t>(pass);n.exact=exact;n.loose=loose;n.segment=segment;n.model=model;return n;
}
void ByHand() {
    std::vector<DrawNote> work;
    const DrawNote notes[]={N(1,7,1,0),N(1,7,1,0),N(1,8,1,0),N(1,7,1,0),N(1,9,2,0,false),N(1,7,1,0),N(0,7,1,0),N(0,7,1,1),N(0,7,1,1)};
    SceneStats s;s.Add(notes,std::size(notes),work);
    const auto& a=s.pass[1];
    CHECK(a.views==1);CHECK(a.draws==5);CHECK(a.outside==1);
    CHECK(a.run.batches==4);CHECK(a.run.draws[0]==3);CHECK(a.run.draws[1]==2);
    CHECK(a.view.batches==2);CHECK(a.view.draws[2]==4);CHECK(a.view.draws[0]==1);
    CHECK(a.loose.batches==1);CHECK(a.loose.draws[3]==5);
    const auto& b=s.pass[0];
    CHECK(b.run.batches==2);CHECK(b.segment.batches==2);CHECK(b.view.batches==1);CHECK(b.view.draws[2]==3);
    CHECK(s.pass[2].views==0 && s.pass[2].draws==0 && s.pass[2].view.batches==0);
    CHECK(PerBatch(a.draws,a.view)==2.5);CHECK(Batched(a.draws,a.view)==80.0);CHECK(Batched(0,Merge{})==0.0);
}
void Sizes() {
    const unsigned at[][2]={{1,0},{2,1},{3,2},{4,2},{5,3},{8,3},{9,4},{16,4},{17,5},{5000,5}};
    for(const auto& x:at)CHECK(SizeBucket(x[0])==x[1]);
}
void Hash() {
    const unsigned char a[]={1,2,3,4,5,6,7,8,9},b[]={1,2,3,4,5,6,7,8,10};
    CHECK(MixBytes(kHashSeed,a,9)!=MixBytes(kHashSeed,b,9));CHECK(MixBytes(kHashSeed,a,8)==MixBytes(kHashSeed,b,8));
    CHECK(Mix(Mix(kHashSeed,1),2)!=Mix(Mix(kHashSeed,2),1));
}
void Random() {
    std::mt19937 rng(20261231);
    std::vector<DrawNote> work,notes;
    for(int round=0;round<200;++round) {
        notes.clear();
        std::uint32_t segment=0;
        const auto n=rng()%600;
        for(unsigned i=0;i<n;++i) {
            if(rng()%40==0)++segment;
            const auto k=rng()%20;
            notes.push_back(N(rng()%kPasses,k,k/3,segment,rng()%8!=0));
        }
        SceneStats s;s.Add(notes.data(),notes.size(),work);
        for(unsigned p=0;p<kPasses;++p) {
            std::map<std::uint64_t,unsigned> view,loose;
            std::map<std::pair<std::uint32_t,std::uint64_t>,unsigned> seg;
            std::uint64_t draws=0,outside=0;
            for(const auto& d:notes)if(d.pass==p) {
                if(!d.model){++outside;continue;}
                ++draws;++view[d.exact];++loose[d.loose];++seg[{d.segment,d.exact}];
            }
            const auto& q=s.pass[p];
            const auto sum=[](const Merge& m){std::uint64_t t=0;for(auto v:m.draws)t+=v;return t;};
            CHECK(q.draws==draws && q.outside==outside);
            CHECK(q.view.batches==view.size() && q.loose.batches==loose.size() && q.segment.batches==seg.size());
            CHECK(sum(q.run)==draws && sum(q.view)==draws && sum(q.loose)==draws && sum(q.segment)==draws);
            CHECK(q.loose.batches<=q.view.batches && q.view.batches<=q.segment.batches && q.segment.batches<=q.run.batches);
        }
    }
}
}  // namespace
int main() {
    ByHand();Sizes();Hash();Random();
    std::printf("checks=%d failures=%d\n",checks,failures);
    return failures ? 1 : 0;
}
