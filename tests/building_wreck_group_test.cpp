// What of a building that comes down meets what, by the game's own collision filter: the group rule (0xD93700,
// src/collision_group_logic.h) and the layer table EDF.dll builds (src/edf41_hitlayer.h). The six storey sample of the big
// world run (2026-12-22): hit at the foot, its storeys were thrown up to 50 m, each pushed out of the wreck of the one below.
#include "../src/building_voxel_motion.h"
#include "../src/building_wreck_group_logic.h"
#include "../src/edf41_hitlayer.h"
#include <cstdint>
#include <cstdio>
#include <vector>

namespace {
using namespace crew;
int failures=0;
void Check(bool ok,const char* what) {
    if(!ok){std::printf("FAIL %s\n",what);++failures;}
}
constexpr std::uint32_t Info(std::uint32_t layer,std::uint32_t group=0) { return collisiongroup::Compose(layer,group,0,0); }
bool Meet(std::uint32_t a,std::uint32_t b) {
    const auto v=collisiongroup::ByGroup(a,b);
    if(v!=collisiongroup::Verdict::layers)return v==collisiongroup::Verdict::contact;
    return edf41layer::Sees(edf41layer::kEdf6Table.row,edf41layer::LayerOf(a),edf41layer::LayerOf(b));
}
constexpr std::uint32_t kPiece=24;   // 0x1060B0
constexpr std::uint32_t kPlacedLayers[]={15,16,17};

// The native and the plugin around it: a filter with its counter, a model built from a queued request.
struct World {
    int filter=0;
    std::uint32_t counter=100;
    wreckgroup::Wrecks wrecks;
    std::uint32_t New() { return ++counter&0xFFFFu; }
    std::uint32_t Of(std::uint32_t record) { return wrecks.Of(&filter,record,[&]{return New();}); }
    // The CrashModel of a request (`init`): its pieces' filter info.
    std::uint32_t Build(const void* init) {
        const std::uint32_t ours=wrecks.Take(init);
        return wreckgroup::PieceInfo(wrecks,Info(kPiece,ours ? ours : New()));
    }
    std::uint32_t Loose(std::uint32_t record,std::uint32_t placed) {
        const auto joined=collisiongroup::FamilyInfo(placed,Of(record));
        return joined ? joined : placed;
    }
};

void StoreyIntoWreck() {
    using namespace buildingmotion;
    // A 3 m storey let go falls 0.35 s before it breaks: by then it is deep in the place of the storey under it.
    Body b=Detach({0,4.5f,0},{12,1.5f,11},{},0,7,{0,0,0});
    for(int i=0;i<21;++i) {
        int budget=2;
        Step(b,1.f/60,budget,[](const Query&,Contact&){return false;});
    }
    const float sunk=3.f-(BoxCentre(b).y-Extent(b.half,b.angles).y);
    Check(sunk>0.5f,"a falling storey breaks well inside the wreck of the one below: contact there is a push");
}

void Collapse() {
    World w;
    constexpr int kStoreys=6;
    int inits[kStoreys]{};
    std::vector<std::uint32_t> falling,pieces;
    for(int k=0;k<kStoreys;++k) {
        falling.push_back(w.Loose(325,Info(kPlacedLayers[k%3])));
        w.wrecks.Queue(&inits[k],w.Of(325));
    }
    for(int k=kStoreys-1;k>=0;--k)pieces.push_back(w.Build(&inits[k]));   // built late, in any order
    bool pieceMeetsPiece=false,partMeetsPiece=false;
    for(auto a:pieces) {
        for(auto b:pieces)pieceMeetsPiece=pieceMeetsPiece || Meet(a,b) || Meet(b,a);
        for(auto b:falling)partMeetsPiece=partMeetsPiece || Meet(a,b) || Meet(b,a);
    }
    Check(!pieceMeetsPiece,"the wrecks of one building's storeys do not push each other");
    Check(!partMeetsPiece,"a falling storey does not push the wreck it falls into");
    // Pieces 0x13A520 linked (1, 1) and 0x137360 cut loose again (1, 2) stay out of the other storeys' too.
    const auto group=collisiongroup::Group(pieces[0]);
    for(std::uint32_t dont:{1u,2u}) {
        const auto native=collisiongroup::Compose(kPiece,group,1,dont);
        Check(!Meet(pieces[0],native) && !Meet(native,falling[0]),"nor the pieces the native links and cuts loose");
    }
    // Two storeys' pieces the native both cut loose would meet each other; ours are kept the family whatever it asks.
    const auto loose=collisiongroup::Compose(kPiece,group,1,2);
    Check(Meet(loose,loose),"as the native regroups them two storeys' pieces meet");
    const auto kept=wreckgroup::Regrouped(w.wrecks,pieces[0],loose);
    Check(!Meet(kept,kept) && !Meet(kept,falling[0]) && kept==pieces[0],"a building's pieces cut loose stay out of each other");
    const auto foreign=collisiongroup::Compose(kPiece,group+500,1,1);
    Check(wreckgroup::Regrouped(w.wrecks,foreign,loose)==loose,"a stock model's are regrouped as stock");
    // Everything else as stock: the ground and what still stands, another building's wreck.
    int other=0;
    w.wrecks.Queue(&other,w.Of(326));
    const auto neighbour=w.Build(&other);
    for(auto layer:kPlacedLayers) {
        Check(Meet(pieces[0],Info(layer)) && Meet(Info(layer),pieces[0]),"a piece lands on the ground and on standing parts");
        Check(Meet(w.Loose(325,Info(layer)),neighbour),"a falling part meets another building's wreck");
    }
    Check(Meet(pieces[0],neighbour) && Meet(neighbour,pieces[1]),"two buildings' wrecks meet");
    for(auto a:falling)Check(edf41layer::Sees(edf41layer::kEdf6Table.row,7,edf41layer::LayerOf(a)),"a falling part keeps its layer");
    Check(wreckgroup::PlacedInfo(w.wrecks,falling[0])==Info(15),"put back as placed: its layer, no group");
}

void Bookkeeping() {
    World w;
    int a=0,b=0;
    const auto first=w.Of(1);
    Check(first && w.Of(1)==first && w.Of(2)!=first,"one group a building");
    // The native's own models (not a building of ours) keep a group each, untouched.
    const auto stock=w.Build(&a);
    Check(collisiongroup::Group(stock)!=first && stock==Info(kPiece,collisiongroup::Group(stock)),"a stock model as stock");
    Check(wreckgroup::PlacedInfo(w.wrecks,stock)==stock,"another system's body is not put back");
    // An init's address used again for a stock request does not bring the last one's group.
    w.wrecks.Queue(&a,first);w.wrecks.Queue(&a,0);
    Check(w.wrecks.Take(&a)==0,"a reused init is anew");
    w.wrecks.Queue(&b,first);
    Check(w.wrecks.Take(&b)==first && w.wrecks.Take(&b)==0,"taken once");
    // The record is another building's: a new group; the wreck still falling keeps its rule.
    w.wrecks.Queue(&b,first);
    w.wrecks.Gone(1);
    Check(w.Of(1)!=first && w.wrecks.Owns(first) && w.Build(&b)==collisiongroup::Compose(kPiece,first,1,1),
          "a record used again is another building");
    // The counter's 16 bits run over: 0 is no group.
    w.counter=0xFFFFu;
    Check(w.Of(9)==1,"0 is never a group");
    // Another world's filter: its own numbers.
    int next=0;
    Check(w.wrecks.Of(&next,1,[]{return 5u;})==5 && !w.wrecks.Owns(first),"another filter, other groups");
    Check(w.wrecks.Of(nullptr,1,[]{return 5u;})==0,"no world, no group");
}
}  // namespace

int main() {
    StoreyIntoWreck();
    Collapse();
    Bookkeeping();
    if(failures){std::printf("%d failure(s)\n",failures);return 1;}
    std::printf("building_wreck_group: ok\n");
    return 0;
}
