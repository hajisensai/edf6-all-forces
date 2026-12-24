// src/layer_check_logic.h: the layers' rays against EDF.dll's table, and a group's body against rays in and out of its group.
#include "../src/layer_check_logic.h"
#include "../src/streamworld_outer_logic.h"
#include "../src/bigworld_logic.h"
#include <cstdio>
#include <initializer_list>

int main() {
    using namespace crew;
    using namespace crew::layercheck;
    int bad=0;
    const auto check=[&](bool ok,const char* what) { if(!ok){std::printf("FAIL %s\n",what);++bad;} };
    const auto& table=edf41layer::kEdf6Table.row;
    // A house's wall (layer 15) 3 m away, the ground (17) 9 m: what a world with the filter gives.
    const auto world=[&](Hit (&h)[kLayers]) {
        for(int l=0;l<kLayers;++l)h[l]=edf41layer::Sees(table,l,15) ? Hit{3.0f,15} : edf41layer::Sees(table,l,17) ? Hit{9.0f,17} : Hit{};
    };
    Hit h[kLayers];
    world(h);
    check(Wrong(table,15,3.0f,h)==0,"as the table says");
    // The seventh run, 2026-12-23: all 32 layers met the wall.
    for(Hit& x:h)x={3.0f,15};
    std::uint32_t passes=0;
    for(int l=0;l<kLayers;++l)passes|=edf41layer::Sees(table,l,15) ? 0u : 1u<<l;
    check(Wrong(table,15,3.0f,h)==passes && (passes>>17&1u) && (passes>>4&1u) && !(passes>>22&1u) && !(passes&1u),"no filter: each layer that does not meet a house");
    world(h);h[22]={9.0f,17};
    check(Wrong(table,15,3.0f,h)==1u<<22,"the map's ray past the wall");
    world(h);h[22]={2.0f,20};
    check(Wrong(table,15,3.0f,h)==0,"a tree before the wall, which that layer meets");
    h[2]={2.0f,20};
    check(Wrong(table,15,3.0f,h)==1u<<2,"...and one it does not");
    world(h);h[22]={3.0f,-1};
    check(Wrong(table,15,3.0f,h)==1u<<22,"a hit on nothing known");
    // Where MapGroundNear puts a soldier on foot (streamworld_props.cpp RoomFor): the map ray (22) meets just the map layers its walking
    // body (layer 1, HumanBase's ctor 0x56A5C0) stands on, the ground (17: craters and bridges too) and a house (15) among them, and no unit's body.
    for(int l=1;l<kLayers;++l)
        check(!edf41layer::Sees(table,edf41layer::kEdf6MapRay,l) || (l>=15 && l<27 && edf41layer::Sees(table,1,l)),"the map ray's floor holds a soldier and is no unit");
    check(edf41layer::Sees(table,edf41layer::kEdf6MapRay,17) && edf41layer::Sees(table,edf41layer::kEdf6MapRay,15) && edf41layer::Sees(table,edf41layer::kEdf6MapRay,20),
          "the ground, houses and small props are floors");
    using namespace collisiongroup;
    for(const std::uint32_t info:{Compose(6,7,0,0),Compose(24,0xFFFF,1,1),Compose(24,3,1,2),Compose(6,12,31,0)}) {
        Rays r;
        const bool ok=RaysAt(table,info,r);
        const int layer=static_cast<int>(Layer(info));
        check(ok && ByGroup(r.other,info)==Verdict::layers && Group(r.other)!=0 && edf41layer::Sees(table,static_cast<int>(Layer(r.other)),layer),"another group: by the layers, met");
        check(ByGroup(r.own,info)==Verdict::apart && ByGroup(info,r.own)==Verdict::apart && Layer(r.own)==Layer(r.other),"its own: apart, either way asked");
        check(ByGroup(r.forced,info)==Verdict::contact && ByGroup(info,r.forced)==Verdict::contact &&
              !edf41layer::Sees(table,static_cast<int>(Layer(r.forced)),layer),"its own, touching, on a layer that does not meet it");
    }
    Rays r;
    check(!RaysAt(table,Compose(15,0,0,0),r) && !RaysAt(table,Compose(0,4,0,0),r),"no group, or the layer that meets all");
    // The far corners' bodies: well inside the box, and by the table one box lands on the slab, the other passes it, and neither meets the other.
    for(const bigworld::Map m:{bigworld::Map::kStream,bigworld::Map::kPlace,bigworld::Map::kStock}) {
        const float half=bigworld::BoxFor(m,0.0f).half,at=outerprobe::At(half);
        check(half-at>=outerprobe::kEdge && half-at<=outerprobe::kEdge+outerprobe::kGrid && at>0.0f,"a corner inside its box, near its edge");
        check(outerprobe::kY<bigworld::BoxFor(m,0.0f).top || m==bigworld::Map::kStock,"and under its top");
    }
    const auto lay=[](std::uint32_t info){return static_cast<int>(Layer(info));};
    const std::uint32_t lands=outerprobe::LandingInfo(9),falls=outerprobe::PassingInfo(),slab=outerprobe::SlabInfo();
    check(ByGroup(lands,slab)==Verdict::layers && edf41layer::Sees(table,lay(lands),lay(slab)),"the one box lands");
    check(!edf41layer::Sees(table,lay(falls),lay(slab)) && !edf41layer::Sees(table,lay(falls),lay(lands)),"the other passes slab and box");
    check(RaysAt(table,lands,r) && ByGroup(r.own,lands)==Verdict::apart && ByGroup(r.forced,lands)==Verdict::contact,"the group's rays at the landed box");
    std::printf("layer_check: %s\n",bad ? "failed" : "ok");
    return bad ? 1 : 0;
}
