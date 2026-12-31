// scene_draw/measure_logic.h against counts worked out by hand and by a plain recount.
#include "scene_draw/measure_logic.h"
#include "scene_draw/measure.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <utility>
using namespace crew::scenedraw;
namespace {
int checks=0,failures=0;
#define CHECK(x) do{++checks;if(!(x)){++failures;std::printf("FAIL %d: %s\n",__LINE__,#x);}}while(0)
DrawNote N(unsigned pass,std::uint64_t exact,std::uint64_t loose,std::uint32_t segment,bool model=true) {
    DrawNote n;n.pass=static_cast<std::uint8_t>(pass);n.exact=n.noPointers=exact;n.loose=loose;n.segment=segment;n.model=model;return n;
}
void Boundaries() {
    std::vector<DrawNote> work;
    SceneStats late;
    const DrawNote distant[]={N(Bucket(1,true),1,1,0),N(Bucket(2,true),1,1,0)};
    late.Add(distant,std::size(distant),work);
    CHECK(late.pass[5].draws==2 && !late.pass[1].draws && !late.pass[2].draws);
    CHECK(Bucket(1,false)==1 && Bucket(2,false)==2);

    // Flush bypasses the tally entirely, so exercise the wiring as well as the command predicate.
    std::ifstream file(std::filesystem::path(__FILE__).parent_path().parent_path()/"src/frame_pacing.cpp");
    const std::string code((std::istreambuf_iterator<char>(file)),{});
    const auto command=code.find("void WorldCommand("),flush=code.find("void WorldFlush("),end=code.find("bool InstallWorldFlush(");
    CHECK(command<flush && flush<end && end!=std::string::npos);
    CHECK(code.find("scenedraw::NoteBarrier(command)",command)<flush);
    CHECK(code.find("NoteBarrier",flush)>=end);
    Tally t;tally=&t;
    DrawNote depth[]={N(0,1,1,0),N(0,1,1,0),N(0,1,1,0)};
    NoteBarrier(4);depth[1].segment=t.segment;
    CHECK(t.segment==0);
    NoteBarrier(5);depth[2].segment=t.segment;
    CHECK(t.segment==1);
    SceneStats opaque;opaque.Add(depth,std::size(depth),work);
    CHECK(opaque.pass[0].segment.batches==2 && opaque.pass[0].segment.draws[1]==2);
    CHECK(opaque.pass[0].segmentLoose.batches==2);

    DrawNote glass[]={N(2,1,1,0),N(2,1,1,0),N(2,1,1,0)};
    t.Submitted(0,1);glass[1].order=t.order;
    t.Submitted(2,2);glass[2].order=t.order;
    SceneStats transparent;transparent.Add(glass,std::size(glass),work);
    CHECK(transparent.pass[2].run.batches==2 && transparent.pass[2].view.batches==1);
    CHECK(transparent.pass[2].Selected(2).batches==2 && transparent.pass[2].noPointers.batches==2);
    CHECK(transparent.pass[2].run.draws[1]==2 && glass[1].order==0);
    CHECK(t.Draw(1,true,&t)==0);
    NoteBuffer(&t);NoteBuffer(&work);NoteBuffer(&t);
    CHECK(t.Draw(1,true,&t)==2);
    NoteBuffer(&t);NoteBarrier(5);NoteBuffer(&t);
    CHECK(t.Draw(1,true,&t)==0);
    NoteBuffer(&t);
    CHECK(t.Draw(3,true,&t)==0);
    NoteBuffer(&t);
    CHECK(t.Draw(3,false,nullptr)==0 && t.Draw(3,true,&t)==1);
    tally=nullptr;
}
void Totals() {
    DrawNote notes[]={N(0,1,1,0),N(0,2,1,0),N(0,1,1,1),N(0,1,1,1),
                      N(1,2,1,1),N(1,2,1,1),N(1,2,1,2),N(1,2,1,2),N(1,2,1,2),
                      N(3,7,1,2),N(3,7,1,3),N(2,1,1,3),N(5,1,1,3),N(1,1,1,3,false)};
    notes[1].noPointers=1;
    std::vector<DrawNote> work;
    SceneStats s;s.Add(notes,std::size(notes),work);
    const auto total=s.Total();
    CHECK(s.pass[0].noPointers.batches==2 && s.pass[0].segment.batches==3);
    CHECK(total.draws==11 && total.exact==6 && total.loose==5);
    CHECK(total.Average(total.exact)==11.0/6 && total.Average(total.loose)==11.0/5);
    CHECK(Combined{}.Average(0)==0);
}
void PoseRepeats() {
    PoseHistory h;
    using Match=PoseHistory::Match;
    h.Begin(20,true);CHECK(h.See(7)==Match::fresh);CHECK(h.See(7)==Match::viewOnly);
    h.Begin(20,false);CHECK(h.See(7)==Match::sameFrame);CHECK(h.See(8)==Match::fresh);
    h.Begin(21,false);CHECK(h.See(7)==Match::lastFrame);CHECK(h.See(7)==Match::viewOnly);
    h.Begin(21,false);CHECK(h.See(7)==Match::sameFrame);CHECK(h.See(8)==Match::lastFrame);
    h.Begin(22,false);CHECK(h.See(8)==Match::lastFrame);
    h.Begin(23,false);CHECK(h.See(7)==Match::fresh);
    h.Begin(25,false);CHECK(h.See(7)==Match::fresh);
    h.Begin(26,true);CHECK(h.See(7)==Match::fresh);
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
            std::map<std::pair<std::uint32_t,std::uint64_t>,unsigned> seg,segLoose;
            std::uint64_t draws=0,outside=0;
            for(const auto& d:notes)if(d.pass==p) {
                if(!d.model){++outside;continue;}
                ++draws;++view[d.exact];++loose[d.loose];++seg[{d.segment,d.exact}];
                ++segLoose[{d.segment,d.loose}];
            }
            const auto& q=s.pass[p];
            const auto sum=[](const Merge& m){std::uint64_t t=0;for(auto v:m.draws)t+=v;return t;};
            CHECK(q.draws==draws && q.outside==outside);
            CHECK(q.view.batches==view.size() && q.loose.batches==loose.size() && q.segment.batches==seg.size());
            CHECK(q.segmentLoose.batches==segLoose.size() && sum(q.segmentLoose)==draws);
            CHECK(q.noPointers.batches==q.Selected(p).batches && sum(q.noPointers)==draws);
            CHECK(sum(q.run)==draws && sum(q.view)==draws && sum(q.loose)==draws && sum(q.segment)==draws);
            CHECK(q.loose.batches<=q.view.batches && q.view.batches<=q.segment.batches && q.segment.batches<=q.run.batches);
        }
    }
}
}  // namespace
int main() {
    ByHand();Sizes();Hash();Random();Boundaries();Totals();PoseRepeats();
    std::printf("checks=%d failures=%d\n",checks,failures);
    return failures ? 1 : 0;
}
