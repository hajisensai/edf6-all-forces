// Game-thread handoff between local routing and the outdoor block planner.
// Authored levels, caves and the navigation fixtures need no streaming runtime.
// The ready query answers residency only; it does not replace a floor, water,
// clearance or hull check.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace crew::streamnav {
constexpr double kTile=1024.;
constexpr unsigned kMaxNeeded=24;
constexpr std::uint64_t kKeepMs=1300;
struct MapFrame {
    std::uint32_t run=0;
    std::int32_t blockX=0,blockZ=0;  // origin in whole blocks
};
struct Access {
    bool (*ready)(const float*,bool*) noexcept=nullptr;
    bool (*native)(const float*) noexcept=nullptr;
    MapFrame (*frame)() noexcept=nullptr;
    bool (*active)() noexcept=nullptr;
    bool (*openGround)(double,double,double&,double&) noexcept=nullptr;
};
inline Access access{};

struct Need {
    std::int32_t column=0,row=0; // absolute block, never a float local position
    std::uint64_t touched=0;
};
struct Requests {
    std::uint32_t run=0;
    unsigned count=0;
    Need needs[kMaxNeeded]{};
    void Begin(std::uint32_t scene) noexcept {
        if(scene!=run){count=0;run=scene;}
    }
    void Add(MapFrame current,int localColumn,int localRow,std::uint64_t ms) noexcept {
        Begin(current.run);
        Need n{current.blockX+localColumn,current.blockZ+localRow,ms};
        unsigned oldest=0;
        for(unsigned i=0;i<count;++i) {
            auto& entry=needs[i];
            if(entry.column==n.column && entry.row==n.row){entry.touched=ms;return;}
            if(entry.touched<needs[oldest].touched)oldest=i;
        }
        // Keep a bounded working set even if a large swarm has dispersed.
        if(count<kMaxNeeded)needs[count++]=n;
        else if(needs[oldest].touched!=ms)needs[oldest]=n;
    }
    template<class Emit> void Drain(std::uint32_t scene,std::uint64_t ms,Emit emit) {
        Begin(scene);
        unsigned kept=0;
        for(unsigned i=0;i<count;++i) {
            const auto n=needs[i];
            if(ms<n.touched || ms-n.touched>=kKeepMs)continue;
            needs[kept++]=n;
            emit(n.column,n.row);
        }
        count=kept;
    }
};
inline Requests requests{};

inline bool Valid(const float* p) noexcept {
    return p && std::isfinite(p[1]) && std::fabs(p[0])<1.e7f && std::fabs(p[2])<1.e7f;
}
inline int Index(double metres) noexcept {
    return static_cast<int>(std::floor(metres/kTile));
}
// Only a positive answer for a whole block can be reused. An irregular
// native floor can be ready while its adjacent outer terrain is not.
// This cache lives on the stack for one game-thread query and expires
// before any streaming pass can recycle its slots. Collisions are misses.
struct Resident {
    unsigned used=0;
    int columns[4],rows[4];
    static unsigned Slot(int x,int z) noexcept {
        return (static_cast<unsigned>(x)&1u)|((static_cast<unsigned>(z)&1u)<<1);
    }
    bool Has(int x,int z) const noexcept {
        const auto slot=Slot(x,z);
        return (used&(1u<<slot)) && columns[slot]==x && rows[slot]==z;
    }
    void Remember(int x,int z) noexcept {
        const auto slot=Slot(x,z);
        columns[slot]=x;rows[slot]=z;used|=1u<<slot;
    }
};
inline bool Ready(const float* p,std::uint64_t ms,Resident* available=nullptr) noexcept {
    if(!access.ready || !Valid(p))return true;
    const auto x=Index(p[0]),z=Index(p[2]);
    if(available && available->Has(x,z))return true;
    bool whole=false;
    if(access.ready(p,available ? &whole : nullptr)) {
        if(whole && available)available->Remember(x,z);
        return true;
    }
    requests.Add(access.frame(),x,z,ms);
    return false;
}
inline bool Native(const float* p) noexcept {
    return !access.native || !Valid(p) || access.native(p);
}
// A footprint may overlap up to four blocks. Include a support radius on
// both sides, so a track or a wing isn't tested against an unloaded neighbour.
inline bool Landing(const float* p,float margin,std::uint64_t ms) noexcept {
    if(!access.ready || !Valid(p))return true;
    bool ready=Ready(p,ms);
    if(!(margin>0.f))return ready;
    margin=(std::min)(margin,static_cast<float>(kTile*.49));
    if(Index(p[0]-margin)==Index(p[0]+margin) && Index(p[2]-margin)==Index(p[2]+margin))return ready;
    for(float x:{-margin,margin})for(float z:{-margin,margin}) {
        const float point[3]={p[0]+x,p[1],p[2]+z};
        if(!Ready(point,ms))ready=false;
    }
    return ready;
}
// Crossing a corner diagonally can touch two more cells than the endpoint
// tests see, even for a small human. A single route edge is at most 24 m
// long, and therefore cannot skip a whole block.
inline bool Segment(const float* a,const float* b,float radius,std::uint64_t ms,Resident& available) noexcept {
    if(!access.ready || !Valid(a) || !Valid(b))return true;
    const float x0=(std::min)(a[0],b[0])-radius,x1=(std::max)(a[0],b[0])+radius;
    const float z0=(std::min)(a[2],b[2])-radius,z1=(std::max)(a[2],b[2])+radius;
    bool ready=Ready(a,ms,&available);
    if(!Ready(b,ms,&available))ready=false;
    if(Index(x0)!=Index(x1) || Index(z0)!=Index(z1)) {
        for(float x:{x0,x1})for(float z:{z0,z1}) {
            const float corner[3]={x,a[1],z};
            if(!Ready(corner,ms,&available))ready=false;
        }
    }
    return ready;
}
// Fetch just the next corridor rather than pinning all blocks up to a
// moving goal. The planner also sees the feet of all living units.
inline void Scout(const float* from,const float* to,float reach,std::uint64_t ms,bool exiting=false) noexcept {
    if(!access.ready || !Valid(from) || !Valid(to))return;
    const float dx=to[0]-from[0],dz=to[2]-from[2],d2=dx*dx+dz*dz;
    if(d2<1.f)return;
    const float t=d2>reach*reach ? reach/std::sqrt(d2) : 1.f;
    const float ahead[3]={from[0]+dx*t,from[1],from[2]+dz*t};
    if(exiting || Index(ahead[0])!=Index(from[0]) || Index(ahead[2])!=Index(from[2]))Landing(ahead,16.f,ms);
}
inline bool Admission(const float* entry,const float* to,std::uint64_t ms) noexcept {
    if(!access.ready)return true;
    const bool first=Landing(entry,16.f,ms);
    const bool finalGround=Landing(to,16.f,ms);
    Scout(entry,to,256.f,ms);
    return first && finalGround;
}
// The same deterministic solid outlines as a script group use before
// its block has been made resident. Only apply this once per ground
// candidate. The dispatcher still checks the live site and the route.
template<class Area>
inline bool ClearEntry(float* entry,const float* target,const Area& area,float inset,float minimum) noexcept {
    if(!access.openGround || !access.active || !access.active() || !Valid(entry) || !Valid(target))return true;
    const auto gridOrigin=access.frame();
    const double sx=gridOrigin.blockX*kTile,sz=gridOrigin.blockZ*kTile;
    double wx=0.,wz=0.;
    if(!access.openGround(entry[0]+sx,entry[2]+sz,wx,wz))return true;
    const float x=static_cast<float>(wx-sx),z=static_cast<float>(wz-sz);
    if(!(area.ground && x>=area.lo[0]+inset && x<=area.hi[0]-inset && z>=area.lo[1]+inset &&
         z<=area.hi[1]-inset && std::hypot(x-target[0],z-target[2])>=minimum-.5f))return false;
    entry[0]=x;entry[2]=z;
    return true;
}

// Use a baked path through the original streets on the way out. A native
// path to a target outside its graph can end at a partial path or forever
// request another search. Stop giving the agent a goal when near the edge
// and continue with the existing collision-tested rolling grid.
inline bool BakedGoal(const float* pos,const float* to,float stop,float* edge) noexcept {
    if(!Native(pos))return false;
    if(Native(to)){for(int k=0;k<3;++k)edge[k]=to[k];return true;}
    const float dx=to[0]-pos[0],dz=to[2]-pos[2],length=std::hypot(dx,dz);
    const float transfer=(std::max)(56.f,stop+12.f);
    if(!(length>transfer) || !std::isfinite(length))return false;
    float low=0.f,high=1.f;
    for(int i=0;i<17 && (high-low)*length>.5f;++i) {
        const float t=.5f*(low+high);
        const float p[3]={pos[0]+t*dx,pos[1],pos[2]+t*dz};
        if(Native(p))low=t;else high=t;
    }
    if(low*length<=transfer)return false;
    const float t=low-6.f/length;
    edge[0]=pos[0]+t*dx;edge[1]=pos[1];edge[2]=pos[2]+t*dz;
    return Native(edge);
}

// World positions, not local floating origins. A native enemy has no
// GroundNavigate call. Ask for its possible next cells when it comes up
// to an edge, including diagonal neighbours at a corner. No actor reads,
// additional rays or game objects on a worker.
template<class Emit>
inline void Neighbours(double x,double z,Emit emit) noexcept {
    if(!(std::fabs(x)<1.e9 && std::fabs(z)<1.e9))return;
    constexpr double look=64.;
    const int col=Index(x),row=Index(z);
    const double withinX=x-col*kTile,withinZ=z-row*kTile;
    const int dx=withinX<look ? -1 : withinX>kTile-look ? 1 : 0;
    const int dz=withinZ<look ? -1 : withinZ>kTile-look ? 1 : 0;
    if(dx)emit(col+dx,row);
    if(dz)emit(col,row+dz);
    if(dx && dz)emit(col+dx,row+dz);
}
} // namespace crew::streamnav
