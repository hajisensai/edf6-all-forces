#pragma once
#include "terrain_destruct_logic.h"
#include "building_voxel_motion.h"
#include <deque>
#include <map>
#include <unordered_map>

namespace buildingground {
using buildingmotion::Vec3;
struct Heights {float original,current;};

// Read the same three quantized Havok vertices used by contacts, on the native quad diagonal.
// Outside the field no height is known. Do not extrapolate edge samples onto an adjoining layer.
template<class Sample>
bool FieldHeights(const terraindig::Grid& g,float x,float z,Sample sample,Heights& out) {
    if(g.nx<2 || g.nz<2 || !(g.sx>0 && g.sz>0))return false;
    const float fx=(x-g.x0)/g.sx,fz=(z-g.z0)/g.sz;
    if(!(fx>=0 && fx<=g.nx-1 && fz>=0 && fz<=g.nz-1))return false;
    const int i=(std::min)(static_cast<int>(fx),g.nx-2),j=(std::min)(static_cast<int>(fz),g.nz-2);
    const float u=fx-i,v=fz-j;
    const auto a=sample(i,j),b=sample(i+1,j+1),c=u>=v ? sample(i+1,j) : sample(i,j+1);
    const float wa=1-(std::max)(u,v),wb=(std::min)(u,v),wc=std::fabs(u-v);
    out={wa*a.original+wb*b.original+wc*c.original,wa*a.current+wb*b.current+wc*c.current};
    return std::isfinite(out.original) && std::isfinite(out.current);
}

// A bearing voxel may start buried between the placement's grade and the bottom of the
// actual part. A roof above that interval and a separate floor below it never carry the seat.
inline int Support(float seat,float grade,Heights h,float layerTolerance) {
    if(h.original<seat-layerTolerance || h.original>(std::max)(grade,seat)+layerTolerance)return -1;
    return h.current >= (std::min)(h.original,seat)-terraindig::kVoxelHeight*0.5f ? 1 : 0;
}
// Immutable spatial layout is built while loading the DSTR. Only the host game thread
// updates tile cursors and support masks, including when hard ground is dug in several hits.
class Index {
    struct AnchorPoint { unsigned record,model,anchor;Vec3 world;float grade; };
    struct Tile {
        std::vector<AnchorPoint> anchors;
        std::vector<unsigned> terrain;
        size_t next=0;bool queued=false,repeat=false;
    };
    struct State { std::vector<std::uint8_t> current,before; };
    std::map<int,std::map<int,Tile>> tiles;
    std::deque<Tile*> work;
    std::unordered_map<unsigned,State> changes;
    std::deque<unsigned> pending;
    const terraindig::Destruct* data;
    static int Bin(float v) {return static_cast<int>(std::clamp(std::floor(v/12.f),-1000000.f,1000000.f));}
    template<class F> void Over(float x0,float z0,float x1,float z1,F fn) {
        const int lastX=Bin(x1),lastZ=Bin(z1);
        for(auto x=tiles.lower_bound(Bin(x0));x!=tiles.end() && x->first<=lastX;++x) {
            auto& zs=x->second;
            for(auto z=zs.lower_bound(Bin(z0));z!=zs.end() && z->first<=lastZ;++z)fn(z->second);
        }
    }
public:
    explicit Index(const terraindig::Destruct& d):data(&d) {
        for(const auto& place:d.buildings.placements) {
            if(std::fabs(place.rot[0])>0.01f || std::fabs(place.rot[2])>0.01f)continue;
            const auto& anchors=d.buildings.models[place.model].anchors;
            const Vec3 pos{place.pos[0],place.pos[1],place.pos[2]},yaw{0,place.rot[1]*0.01745329252f,0};
            for(unsigned k=0;k<anchors.size();++k) {
                const auto& q=anchors[k].spot;
                const auto world=pos+buildingmotion::Rotate({q[0],q[1],q[2]},yaw);
                if(buildingmotion::Finite(world))
                    tiles[Bin(world.x)][Bin(world.z)].anchors.push_back({place.record,place.model,k,world,place.pos[1]});
            }
        }
        for(unsigned i=0;i<d.instances.size();++i) {
            const auto& p=d.instances[i];
            Over(p.wlo[0],p.wlo[2],p.whi[0],p.whi[2],[i](Tile& t){t.terrain.push_back(i);});
        }
    }
    void Mark(float x0,float z0,float x1,float z1) {
        Over(x0,z0,x1,z1,[&](Tile& t) {
            if(t.queued) { if(t.next)t.repeat=true; }
            else {t.queued=true;work.push_back(&t);}
        });
    }
    const std::vector<unsigned>* Terrain(float x,float z) const {
        const auto col=tiles.find(Bin(x));if(col==tiles.end())return nullptr;
        const auto tile=col->second.find(Bin(z));return tile==col->second.end() ? nullptr : &tile->second.terrain;
    }
    // Unknown surfaces (no matching original ground) keep the prior decision. A bridge
    // or a second ground layer that still touches the anchor continues to carry it.
    template<class Query> bool Sample(Query query) {
        if(work.empty())return false;
        Tile& t=*work.front();
        const auto& a=t.anchors[t.next++];
        const int value=query(a.world,a.grade,t.terrain); // -1 unknown, 0 lost, 1 supported
        if(value>=0) {
            auto state=changes.find(a.record);
            if(state!=changes.end() || !value) {
                State& s=changes[a.record];
                if(s.current.empty())s.current.assign(data->buildings.models[a.model].anchors.size(),1);
                if(value!=s.current[a.anchor]) {
                    if(s.before.empty()){s.before=s.current;pending.push_back(a.record);}
                    s.current[a.anchor]=static_cast<std::uint8_t>(value);
                }
            }
        }
        if(t.next==t.anchors.size()) {
            work.pop_front();
            if(t.repeat)work.push_back(&t);
            t.queued=t.repeat;t.repeat=false;t.next=0;
        }
        return true;
    }
    // A streamed-out building keeps its most recent mask until the instance can accept it.
    template<class Apply> void Deliver(unsigned budget,Apply apply) {
        const size_t count=(std::min)(pending.size(),static_cast<size_t>(budget));
        for(size_t n=0;n<count;++n) {
            const unsigned id=pending.front();pending.pop_front();
            auto& s=changes.at(id);
            if(s.current==s.before || apply(id,s.before,s.current))s.before.clear();
            else pending.push_back(id);
        }
    }
    void Reset() {
        for(Tile* t:work){t->next=0;t->queued=t->repeat=false;}
        work.clear();changes.clear();pending.clear();
    }
};
}
