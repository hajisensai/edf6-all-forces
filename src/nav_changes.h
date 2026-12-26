#pragma once
// The baked Havok graph is immutable while its world jobs run. Keep the physical
// edits as a sparse, world-keyed XZ overlay. Cells carry the last collision
// commit, never a guessed height: the grid walker samples the actual floor near
// the walker's Y (bridges/caves may share a cell). No physics calls under this lock.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

namespace crew::navchanges {
namespace detail {
constexpr float kCell=4.f;
constexpr int kSide=16;
struct Tile {
    std::uint64_t cells[kSide*kSide]{};
    std::uint64_t newest=0;
};
struct Overlay {
    std::shared_mutex lock;
    std::unordered_map<std::uint64_t,Tile> tiles;
    std::atomic<std::uint64_t> latest{1};
    std::uint64_t base=1,frame=1;
    int tileOffset[2]{};  // local tile + offset = persistent mission tile
    std::atomic<bool> any{false};
    bool all=false;
};
inline Overlay& Data() noexcept { static Overlay state; return state; }
inline int Cell(float p) noexcept { return static_cast<int>(std::floor(p/kCell)); }
inline int Block(int c) noexcept { return c>=0 ? c/kSide : -1-((-1-c)/kSide); }
inline std::uint64_t Key(int x,int z) noexcept {
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x))<<32)|static_cast<std::uint32_t>(z);
}
struct Bounds {
    int x0=0,z0=0,x1=0,z1=0;
    bool Set(float ax,float az,float bx,float bz) noexcept {
        if(!(std::fabs(ax)<=1.e7f && std::fabs(az)<=1.e7f && std::fabs(bx)<=1.e7f && std::fabs(bz)<=1.e7f))return false;
        x0=Cell((std::min)(ax,bx));x1=Cell((std::max)(ax,bx));
        z0=Cell((std::min)(az,bz));z1=Cell((std::max)(az,bz));
        return static_cast<std::int64_t>(Block(x1)-Block(x0)+1)*(Block(z1)-Block(z0)+1)<=16384;
    }
    template<class Fn> void Visit(const Overlay& d,Fn fn) const {
        for(int tz=Block(z0);tz<=Block(z1);++tz)for(int tx=Block(x0);tx<=Block(x1);++tx) {
            const int x=tx*kSide,z=tz*kSide;
            fn(Key(tx+d.tileOffset[0],tz+d.tileOffset[1]),(std::max)(0,x0-x),(std::max)(0,z0-z),
               (std::min)(kSide-1,x1-x),(std::min)(kSide-1,z1-z));
        }
    }
};
} // namespace detail

// The baked graph itself: ground opened in it (0xEC160, a building fell) or another graph in its place. Not a crater's or rubble's:
// the graph does not know of those. An agent whose search failed on it may find a way now (npc_navmesh_logic.h SearchAgain).
inline std::atomic<std::uint64_t> graph{1};
inline std::uint64_t Graph() noexcept { return graph.load(std::memory_order_acquire); }
inline void GraphChanged() noexcept { graph.fetch_add(1,std::memory_order_acq_rel); }

inline bool Any() noexcept { return detail::Data().any.load(std::memory_order_acquire); }
inline std::uint64_t Latest() noexcept { return detail::Data().latest.load(std::memory_order_acquire); }

inline void Reset() noexcept {
    auto& d=detail::Data();
    std::unique_lock<std::shared_mutex> guard(d.lock);
    d.tiles.clear();d.all=false;
    d.base=d.frame=Latest()+1;
    d.tileOffset[0]=d.tileOffset[1]=0;
    d.latest.store(d.base,std::memory_order_release);
    d.any.store(false,std::memory_order_release);
}
// Moving the origin invalidates every search using old local coordinates.
// It must not mark every piece of real terrain as permanently damaged.
// Use integral tile offsets after local float-to-cell conversion, preserving
// negative cell boundaries even hundreds of kilometres from the start.
inline void MoveOrigin(const float* off) noexcept {
    if(!off || (!off[0] && !off[1] && !off[2]))return;
    using namespace detail;
    auto& d=Data();
    std::unique_lock<std::shared_mutex> guard(d.lock);
    constexpr double side=kSide*kCell;
    const double tx=d.tileOffset[0]-double(off[0])/side;
    const double tz=d.tileOffset[1]-double(off[2])/side;
    if(off[1]!=0 || !(std::fabs(tx)<1.e9/side && std::fabs(tz)<1.e9/side) ||
       std::floor(tx)!=tx || std::floor(tz)!=tz) {
        d.all=true;  // unsupported translation, recheck until the next run
    } else {
        d.tileOffset[0]=static_cast<int>(tx);
        d.tileOffset[1]=static_cast<int>(tz);
    }
    d.frame=Latest()+1;
    d.any.store(d.all || !d.tiles.empty() || d.tileOffset[0] || d.tileOffset[1],std::memory_order_release);
    d.latest.store(d.frame,std::memory_order_release);
    GraphChanged();
}
inline void Changed(float minX,float minZ,float maxX,float maxZ) noexcept {
    using namespace detail;
    auto& d=Data();
    std::unique_lock<std::shared_mutex> guard(d.lock);
    const auto version=Latest()+1;
    Bounds b;
    if(!b.Set(minX,minZ,maxX,maxZ))d.all=true;
    if(!d.all)try {
        b.Visit(d,[&](std::uint64_t key,int x0,int z0,int x1,int z1) {
            auto& t=d.tiles[key];
            t.newest=version;
            for(int z=z0;z<=z1;++z)for(int x=x0;x<=x1;++x)t.cells[z*kSide+x]=version;
        });
    } catch(const std::bad_alloc&) {
        // Allocation pressure cannot leave a stale path marked safe.
        d.all=true;
    }
    d.any.store(true,std::memory_order_release);
    d.latest.store(version,std::memory_order_release);
}
namespace detail {
inline std::uint64_t Read(const Overlay& d,float x0,float z0,float x1,float z1) noexcept {
    Bounds b;
    if(d.all || !b.Set(x0,z0,x1,z1))return Latest();
    std::uint64_t version=d.base;
    b.Visit(d,[&](std::uint64_t key,int ax,int az,int bx,int bz) {
        const auto it=d.tiles.find(key);
        if(it==d.tiles.end() || it->second.newest<=version)return;
        const Tile& t=it->second;
        if(ax==0 && az==0 && bx==kSide-1 && bz==kSide-1){version=t.newest;return;}
        for(int z=az;z<=bz;++z)for(int x=ax;x<=bx;++x)version=(std::max)(version,t.cells[z*kSide+x]);
    });
    return version;
}
} // namespace detail
inline std::uint64_t Version(float x0,float z0,float x1,float z1) noexcept {
    auto& d=detail::Data();
    std::shared_lock<std::shared_mutex> guard(d.lock);
    return (std::max)(d.frame,detail::Read(d,x0,z0,x1,z1));
}
inline bool Affected(float x,float z,float endX,float endZ,float radius) noexcept {
    if(!Any())return false;
    auto& d=detail::Data();
    std::shared_lock<std::shared_mutex> guard(d.lock);
    if(d.tileOffset[0] || d.tileOffset[1])return true;  // the immutable navmesh is at the original origin
    // Short overlapping rectangles follow the corridor rather than marking every
    // route in the diagonal's enclosing rectangle. Long/invalid legs are rechecked.
    const float dx=endX-x,dz=endZ-z;
    const float span=(std::max)(std::fabs(dx),std::fabs(dz));
    if(!(span<=4096.f && radius>=0.f))return true;
    const int n=(std::max)(1,static_cast<int>(std::ceil(span/detail::kCell)));
    float ax=x,az=z;
    for(int i=1;i<=n;++i) {
        const float u=static_cast<float>(i)/static_cast<float>(n);
        const float bx=x+u*dx,bz=z+u*dz;
        if(detail::Read(d,(std::min)(ax,bx)-radius,(std::min)(az,bz)-radius,
                          (std::max)(ax,bx)+radius,(std::max)(az,bz)+radius)>d.base)return true;
        ax=bx;az=bz;
    }
    return false;
}
} // namespace crew::navchanges
