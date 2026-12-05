#include "terrain_grass.h"
#include <cstdio>

int main() {
    using namespace terraindig::grass;
    Index cards(5);
    cards.Add({{-2.f,0.f,-2.f},0});   // root in the crater
    cards.Add({{-2.f,5.f,-2.f},1});   // same xz, growing on the upper ground
    cards.Add({{-14.f,0.f,-2.f},2});  // same bin, outside the dig
    cards.Add({{1.f,0.f,-2.f},3});    // a second bin
    cards.Add({{0.f,0.f,NAN},4});
    Contacts first,second;
    int surfaceQueries=0;
    auto onFloor=[&](const float* p,Contact old) {return Recheck(old,true,[&] {++surfaceQueries;return p[1]==0.f;});};
    auto visit=[&](Contacts& contacts,float maxX,auto test) {
        auto cursor=cards.Begin(-3.f,-3.f,maxX,0.f);
        while(!cards.Update(contacts,cursor,1,test)){}
    };
    visit(first,2.f,onFloor);
    visit(first,2.f,onFloor);
    visit(second,-1.f,onFloor);
    if(surfaceQueries!=5 || cards.Suppressed(1) || cards.Suppressed(2) ||
       cards.Suppressed(4) || cards.Suppressed(5) || !cards.Suppressed(0) || !cards.Suppressed(3))return 1;
    cards.Clear(first);
    if(!cards.Suppressed(0) || cards.Suppressed(3))return 2;
    visit(second,-1.f,[&](const float*,Contact old){return Recheck(old,false,[&]{++surfaceQueries;return true;});});
    if(cards.Suppressed(0) || second.at(0)!=Contact::visible)return 3;
    visit(second,-1.f,onFloor);
    if(!cards.Suppressed(0) || cards.Suppressed(1) || surfaceQueries!=5)return 6;
    std::size_t cells=0,regions=0;
    Dirty dirty;
    for(int blast=0;blast<100;++blast)for(auto key:{terraindig::Key(0,0),terraindig::Key(1,0),terraindig::Key(8000,8000)})
        dirty.Add(key);
    Rect r{};
    while(dirty.Pop(r)){++regions;cells+=(r.i1-r.i0+1)*(r.j1-r.j0+1);}
    if(regions!=2 || cells!=3 || !dirty.Empty())return 4;
    dirty.Add(terraindig::Key(1,0));
    dirty.Replay();
    if(!dirty.Pop(r) || r.i0!=0 || r.i1!=1)return 7;
    dirty.Add(terraindig::Key(2,0));      // current scan has already passed the tile
    dirty.Add(terraindig::Key(8001,8000)); // this tile is still waiting in the replay
    if(!dirty.Pop(r) || r.i0!=8000 || r.i1!=8001 || !dirty.Pop(r) || r.i1!=2 || !dirty.Empty())return 8;
    const terraindig::Grid g{-1,-1,2,2,2,2};
    const terraindig::Depths depths={{terraindig::Key(0,0),{0,128}},{terraindig::Key(1,0),{4,0}},
                                    {terraindig::Key(1,1),{8,0}}};
    if(RootDepth(g,depths,-1,-1)!=0.f || RootDepth(g,depths,1,1)!=2.f ||
       RootDepth(g,depths,1,0)!=1.5f || RootDepth(g,depths,0,1)!=1.f ||
       RootDepth(g,depths,2,2)!=0.f)return 5;
    std::puts("Grass roots, overlapping placements, sparse resync and restore passed");
    return 0;
}
