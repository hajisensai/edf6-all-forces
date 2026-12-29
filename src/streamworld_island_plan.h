// A directory for one publication of the native broadphase. A physical
// island is a complete copy of the seven *layer descriptions*, not a
// second Havok world. No native pointers or replacement bodies are kept.
// The input includes the complete swept boxes and all linked shapes.
#pragma once
#include "streamworld_origin.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <numeric>
#include <utility>
#include <vector>

namespace crew::streamworld::islands {
using Id=std::uint32_t;
constexpr unsigned kLayers=7,kLimit=32/kLayers; // 0x16049EA, 32-bit layer mask
constexpr double kHalf=bigworld::BattleHalf(bigworld::kBattleMax);
constexpr double kReach=kHalf-kShiftRoom;
static_assert(kLimit==4 && kReach<262144.);
struct Frame {
    std::uint64_t scene=0,step=0;
    std::uint32_t world=0;
    bool operator==(const Frame& b) const noexcept {return scene==b.scene && step==b.step && world==b.world;}
};
struct Body {
    Id id=kNoBodyId;
    // One-based labels within this frame. Motion zero is static.
    // A shared owner or motion must move as one unit across a gap.
    unsigned owner=0,motion=0,layer=kLayers;
    Extent bounds;
};
struct Entry {Id id;unsigned island,layer;};
struct Area {
    Extent bounds;
    double x=0.,z=0.;
    unsigned size=0;
};
struct Directory {
    Frame frame{};
    std::array<Area,kLimit> areas{};
    std::vector<Entry> entries; // by slot, but all queries check the generation
    unsigned count=0,moved=0,retained=0;
    const Entry* Find(Frame at,Id id) const noexcept {
        if(!count || !(frame==at))return nullptr;
        const auto row=std::lower_bound(entries.begin(),entries.end(),id,[](const Entry& a,Id b) {
            return (a.id&0xFFFFFFu)<(b&0xFFFFFFu);
        });
        return row!=entries.end() && row->id==id ? &*row : nullptr;
    }
    // Reject any unregistered ID or changed flag classification before
    // handing the batch to the stock add/refresh path.
    bool Rows(Frame at,const Id* ids,const unsigned char* stock,unsigned n,unsigned char* output) const noexcept {
        if(!ids || !stock || !n || !output)return false;
        for(unsigned i=0;i<n;++i) {
            const auto* row=Find(at,ids[i]);
            if(!row || row->layer!=stock[i] || row->island>=kLimit || row->layer>=kLayers)return false;
        }
        for(unsigned i=0;i<n;++i)
            output[i]=static_cast<unsigned char>(Find(at,ids[i])->island*kLayers+stock[i]);
        return true;
    }
};
inline bool Mask(unsigned row,Id native,Id& selected) noexcept {
    if(row>=kLimit*kLayers || (native>>kLayers))return false;
    selected=native<<((row/kLayers)*kLayers);
    return true;
}
enum class Status {Ready,Invalid,Duplicate,NoRoom,JoinedTooWide,NoMemory};
namespace detail {
struct Node {unsigned link=0;Extent space;};
struct Group {Extent space;std::vector<unsigned> roots;};
inline unsigned Root(std::vector<Node>& nodes,unsigned i) noexcept {
    while(nodes[i].link!=i) {
        nodes[i].link=nodes[nodes[i].link].link;
        i=nodes[i].link;
    }
    return i;
}
inline bool Valid(const Extent& box) noexcept {
    if(!box.any)return false;
    for(unsigned a=0;a<2;++a)
        if(!(box.lo[a]<=box.hi[a] && box.lo[a]>-1.e9 && box.hi[a]<1.e9))return false;
    return true;
}
inline bool Anchor(const Extent& box,double& x,double& z) noexcept {
    double p[2]{};
    for(unsigned a=0;a<2;++a) {
        const auto centre=.5*(box.lo[a]+box.hi[a]);
        p[a]=std::round(centre/kShiftStep)*kShiftStep;
        if(box.Side(a,p[a])>kReach)return false;
    }
    x=p[0];z=p[1];
    return true;
}
struct Cut {unsigned axis=0;double plane=0.,gap=0.;bool urgent=false;};
// Sort the swept intervals on both axes. Allow a split only through a
// completely empty strip with the native clearance on *both* sides.
// Folding two sparse regions together must not suppress local contacts.
inline Cut Best(Group& group,const std::vector<Node>& nodes) {
    Cut best;
    for(unsigned a=0;a<2;++a) {
        const auto& b=group.space;
        if(b.hi[a]-b.lo[a]<=2.*kShiftFrom)continue;
        const bool urgent=b.Side(a,std::round(.5*(b.lo[a]+b.hi[a])/kShiftStep)*kShiftStep)>kReach;
        std::sort(group.roots.begin(),group.roots.end(),[&](unsigned i,unsigned j){
            return nodes[i].space.lo[a]<nodes[j].space.lo[a];
        });
        double end=b.lo[a];
        for(const auto i:group.roots) {
            const auto& r=nodes[i].space;
            const double gap=r.lo[a]-end;
            if(gap>2.*kShiftRoom && (urgent!=best.urgent ? urgent : gap>best.gap))
                best={a,.5*(end+r.lo[a]),gap,urgent};
            end=(std::max)(end,r.hi[a]);
        }
    }
    return best;
}
} // namespace detail

inline Status Build(Frame at,const std::vector<Body>& input,const Directory& prior,Directory& result) noexcept {
    // Build separately, then swap at the caller's actual publication
    // barrier. A failed build must never label part of a native batch.
    if(&prior==&result)return Status::Invalid;
    result={};
    if(!at.scene || !at.step || at.world>1 || input.empty() || input.size()>=0xFFFFFFu)return Status::Invalid;
    const auto n=static_cast<unsigned>(input.size());
    const bool reuse=prior.count && prior.frame.scene==at.scene && prior.frame.world==at.world;
    if(reuse && at.step<=prior.frame.step)return Status::Invalid;
    try {
        std::vector<unsigned> order(n);
        std::iota(order.begin(),order.end(),0u);
        std::vector<detail::Node> nodes(n);
        for(unsigned i=0;i<n;++i) {
            if((input[i].id&0xFFFFFFu)==0xFFFFFFu || input[i].layer>=kLayers ||
               !detail::Valid(input[i].bounds))return Status::Invalid;
            nodes[i].link=i;
        }
        const auto join=[&](auto key) {
            std::sort(order.begin(),order.end(),[&](unsigned i,unsigned j){return key(input[i])<key(input[j]);});
            for(unsigned i=1;i<n;++i) {
                const unsigned u=order[i-1],v=order[i];
                if(!key(input[u]) || key(input[u])!=key(input[v]))continue;
                const unsigned a=detail::Root(nodes,u),b=detail::Root(nodes,v);
                if(a!=b)nodes[b].link=a;
            }
        };
        join([](const Body& b){return b.owner;});
        join([](const Body& b){return b.motion;});
        const auto slot=[&](unsigned i){return input[i].id&0xFFFFFFu;};
        std::sort(order.begin(),order.end(),[&](unsigned i,unsigned j){return slot(i)<slot(j);});
        for(unsigned i=0;i<n;++i) {
            if(i && slot(order[i-1])==slot(order[i]))return Status::Duplicate;
            nodes[detail::Root(nodes,i)].space.Include(input[i].bounds);
        }
        std::array<detail::Group,kLimit> groups;
        unsigned count=1;
        for(unsigned i=0;i<n;++i)if(nodes[i].link==i) {
            groups[0].roots.push_back(i);
            groups[0].space.Include(nodes[i].space);
        }
        while(count<kLimit) {
            detail::Cut cut;
            unsigned chosen=0;
            for(unsigned g=0;g<count;++g) {
                const auto next=detail::Best(groups[g],nodes);
                if(next.urgent!=cut.urgent ? next.urgent : next.gap>cut.gap){cut=next;chosen=g;}
            }
            if(cut.gap==0.)break;
            auto& left=groups[chosen];
            auto& right=groups[count++];
            auto original=std::move(left.roots);
            left={};
            for(unsigned i:original) {
                const auto& r=nodes[i].space;
                auto& side=r.hi[cut.axis]<cut.plane ? left : right;
                side.roots.push_back(i);
                side.space.Include(r);
            }
            if(left.roots.empty() || right.roots.empty())return Status::Invalid;
        }

        // At most 4! labelings. Preserve as many existing body/row
        // memberships as possible, including the survivor of a merge.
        std::vector<unsigned> bins(n);
        for(unsigned g=0;g<count;++g)for(unsigned root:groups[g].roots)bins[root]=g;
        unsigned same[kLimit][kLimit]{},known=0;
        Directory next;
        next.entries.reserve(n);
        for(unsigned i:order) {
            const auto& body=input[i];
            const auto g=bins[detail::Root(nodes,i)];
            next.entries.push_back({body.id,g,body.layer});
            if(reuse)if(const auto* old=prior.Find(prior.frame,body.id)) {
                if(old->island>=kLimit)return Status::Invalid;
                ++known;
                ++same[g][old->island];
            }
        }
        std::array<unsigned,kLimit> assign{};
        std::iota(assign.begin(),assign.end(),0u);
        auto best=assign;
        unsigned kept=0;
        do {
            unsigned match=0;
            for(unsigned g=0;g<count;++g)match+=same[g][assign[g]];
            if(match>kept){best=assign;kept=match;}
        } while(std::next_permutation(assign.begin(),assign.end()));
        for(auto& row:next.entries) {
            row.island=best[row.island];
            ++next.areas[row.island].size;
        }
        for(unsigned g=0;g<count;++g) {
            const unsigned zone=best[g];
            auto& area=next.areas[zone];
            area.bounds=groups[g].space;
            if(!detail::Anchor(area.bounds,area.x,area.z))
                return count==kLimit ? Status::NoRoom : Status::JoinedTooWide;
            if(reuse && prior.areas[zone].size) {
                const auto& old=prior.areas[zone];
                if(area.bounds.Reach(old.x,old.z)<=kShiftFrom){area.x=old.x;area.z=old.z;}
            }
        }
        next.count=count;next.frame=at;next.retained=kept;next.moved=known-kept;
        result=std::move(next);
        return Status::Ready;
    } catch(...){return Status::NoMemory;}
}
} // namespace crew::streamworld::islands
