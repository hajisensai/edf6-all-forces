// Spatial index of original world-space grass roots. The game thread updates only the cards
// in the changed grid rectangles. Visible-card submission on the render thread reads one bit.
#pragma once
#include "terrain_destruct_logic.h"
#include <atomic>
#include <deque>
#include <map>

namespace terraindig::grass {
struct Card { float position[3]; std::uint32_t id; };
// Geometry and original card roots are immutable for this placement/renderer pair.
// Keep both positive and negative ground matches across successive digs.
enum class Contact : std::uint8_t { unknown, otherLayer, visible, hidden };
using Contacts=std::unordered_map<std::uint32_t,Contact>;
template<class Ground>
Contact Recheck(Contact old,bool dug,Ground onGround) {
    if(old==Contact::otherLayer)return old;
    if(!dug)return old==Contact::hidden ? Contact::visible : old;
    return old==Contact::unknown && !onGround() ? Contact::otherLayer : Contact::hidden;
}

// A room snapshot can change two far-apart cells in the same message. Coalesce
// nearby cells, keeping the work independent of the distance between craters.
struct Rect { int i0,j0,i1,j1; };
class Dirty {
    struct Tile {Rect bounds; bool queued=false;};
    std::unordered_map<std::uint32_t,std::size_t> indices;
    std::vector<Tile> tiles;
    std::deque<std::size_t> queue;
    std::size_t replayAt=0,replayEnd=0;
public:
    void Add(std::uint32_t key) {
        const int i=key&0xffff,j=key>>16;
        const auto entry=indices.try_emplace(Key(i/8,j/8),tiles.size());
        const auto id=entry.first->second;
        if(entry.second)tiles.push_back({{i,j,i,j},false});
        auto& tile=tiles[id];
        auto& r=tile.bounds;
        r.i0=std::min(r.i0,i);r.j0=std::min(r.j0,j);
        r.i1=std::max(r.i1,i);r.j1=std::max(r.j1,j);
        if(!tile.queued && !(replayAt<=id && id<replayEnd)) {queue.push_back(id);tile.queued=true;}
    }
    bool Empty() const { return replayAt==replayEnd && queue.empty(); }
    void Replay() {queue.clear();replayAt=0;replayEnd=tiles.size();}
    void Clear() {queue.clear();indices.clear();tiles.clear();replayAt=replayEnd=0;}
    bool Pop(Rect& r) {
        if(Empty())return false;
        std::size_t id;
        if(replayAt<replayEnd)id=replayAt++;
        else {id=queue.front();queue.pop_front();}
        tiles[id].queued=false;
        r=tiles[id].bounds;
        return true;
    }
};

class Index {
    static float Bin(float v) { return std::floor(v/16.f); }
    using Columns=std::map<float,std::vector<Card>>;
    using Rows=std::map<float,Columns>;
    Rows rows;
    const std::size_t count;
    std::vector<std::atomic<std::uint64_t>> hiddenBits; // read by the render thread
    std::unordered_map<std::uint32_t,std::uint32_t> extraOwners; // only overlapping placements

    void SetHidden(std::uint32_t id,bool hide) {
        auto& word=hiddenBits[id/64];
        const std::uint64_t mask=std::uint64_t{1}<<(id%64);
        if(hide) {
            if(word.fetch_or(mask,std::memory_order_relaxed)&mask)++extraOwners[id];
        } else {
            const auto it=extraOwners.find(id);
            if(it==extraOwners.end())word.fetch_and(~mask,std::memory_order_relaxed);
            else if(--it->second==0)extraOwners.erase(it);
        }
    }
public:
    explicit Index(std::size_t n):count(n),hiddenBits((n+63)/64) {
        for(auto& word:hiddenBits)word.store(0,std::memory_order_relaxed);
    }
    void Add(const Card& c) {
        if(c.id<count && std::isfinite(c.position[0]) && std::isfinite(c.position[1]) && std::isfinite(c.position[2]))
            rows[Bin(c.position[2])][Bin(c.position[0])].push_back(c);
    }
    bool Suppressed(std::uint32_t id) const {
        return id<count && (hiddenBits[id/64].load(std::memory_order_relaxed)&(std::uint64_t{1}<<(id%64)))!=0;
    }
    struct Cursor {
        float x0,z0,x1,z1;
        Rows::const_iterator row;
        Columns::const_iterator col;
        std::size_t card=0;
    };
    // Cursors belong to a completed index and are discarded before replacing it.
    Cursor Begin(float x0,float z0,float x1,float z1) const {
        Cursor v{x0,z0,x1,z1,rows.lower_bound(Bin(z0)),{},0};
        if(v.row!=rows.end())v.col=v.row->second.lower_bound(Bin(x0));
        return v;
    }
    template<class Test>
    bool Update(Contacts& contacts,Cursor& v,std::size_t limit,Test test) {
        while(v.row!=rows.end() && v.row->first<=Bin(v.z1)) {
            while(v.col!=v.row->second.end() && v.col->first<=Bin(v.x1)) {
                const auto& cards=v.col->second;
                while(v.card<cards.size()) {
                    if(!limit)return false;
                    --limit;
                    const Card& c=cards[v.card++];
                    if(c.position[0]<v.x0 || c.position[0]>v.x1 || c.position[2]<v.z0 || c.position[2]>v.z1)continue;
                    const auto found=contacts.find(c.id);
                    const Contact old=found==contacts.end() ? Contact::unknown : found->second;
                    if(old==Contact::otherLayer)continue;
                    const Contact next=test(c.position,old);
                    if(next==old)continue;
                    if(found==contacts.end())contacts.emplace(c.id,next);
                    else found->second=next;
                    if((old==Contact::hidden)!=(next==Contact::hidden))SetHidden(c.id,next==Contact::hidden);
                }
                ++v.col;v.card=0;
            }
            ++v.row;
            if(v.row!=rows.end())v.col=v.row->second.lower_bound(Bin(v.x0));
        }
        return true;
    }
    void Clear(Contacts& contacts) {
        for(const auto& entry:contacts)if(entry.second==Contact::hidden)SetHidden(entry.first,false);
        contacts.clear();
    }
};

// Both native draw and physics triangulate a cell along (0,0) -> (1,1).
inline float RootDepth(const Grid& g,const Depths& depths,float x,float z) {
    if(g.nx<2 || g.nz<2 || !(g.sx>0.f && g.sz>0.f))return 0;
    const float fx=(x-g.x0)/g.sx,fz=(z-g.z0)/g.sz;
    if(!(fx>=0.f && fx<=static_cast<float>(g.nx-1) && fz>=0.f && fz<=static_cast<float>(g.nz-1)))return 0;
    const int i=std::min(static_cast<int>(fx),g.nx-2),j=std::min(static_cast<int>(fz),g.nz-2);
    const float u=fx-static_cast<float>(i),v=fz-static_cast<float>(j);
    return (1.f-std::max(u,v))*DepthOf(depths,i,j)+std::min(u,v)*DepthOf(depths,i+1,j+1)+
           (u>=v ? (u-v)*DepthOf(depths,i+1,j) : (v-u)*DepthOf(depths,i,j+1));
}
} // namespace terraindig::grass
