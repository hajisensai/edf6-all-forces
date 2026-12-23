// Persistent scorch on surfaces without a dig mesh. The native map queries are done by the caller.
// Cost is bounded by ground area, not firing time: 128 tiles, 64 occupied cells per tile at most,
// four indexed triangles per cell. Saturation doubles the bin size and combines neighbours;
// isolated marks retain their measured corners even after rebinning. A merged cell approximates
// the union of marks by its bounding rectangle, so old detail can become coarser under pressure.
#pragma once
#include "terrain_scars.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

namespace crew::scorch {
struct TileKey {
    int x,z,level;
    int y=0; // elevation band (a road surface and the bridge above it can both be burnt)
    bool operator<(const TileKey& b) const noexcept {
        return std::tie(level,x,z,y)<std::tie(b.level,b.x,b.z,b.y);
    }
};

class Field {
public:
    static constexpr std::size_t kMaxTiles=128;
    // Both calls enumerate the same points in row-major order, independent of intervening stamps.
    template<class Visit> static void SamplePoints(const float center[3],float radius,Visit visit) {
        const Grid g=Plan(center,radius);
        for(int z=0;z<g.nz;++z)
            for(int x=0;x<g.nx;++x)visit(g.x+x*g.step,g.z+z*g.step);
    }
    template<class Ground> void Stamp(const float center[3],float radius,Ground ground) {
        const Grid g=Plan(center,radius);
        if(!g.nx)return;
        struct Sample { float y=0,ink=0; bool ok=false; };
        std::array<Sample,81> points{};
        const auto strength=[&](float x,float y,float z) {
            const float dx=(x-center[0])/radius,dy=(y-center[1])/radius,dz=(z-center[2])/radius;
            return 0.32f*std::max(0.f,1.f-dx*dx-dy*dy-dz*dz);
        };
        for(int j=0;j<g.nz;++j)for(int i=0;i<g.nx;++i) {
            const float x=g.x+i*g.step,z=g.z+j*g.step;
            Sample& p=points[j*g.nx+i];
            p.ok=ground(x,z,&p.y) && std::isfinite(p.y) && std::fabs(p.y)<=1000000.f;
            if(p.ok)p.ink=strength(x,p.y,z);
        }
        std::vector<Cell> stamps;
        for(int j=0;j<g.nz-1;++j)for(int i=0;i<g.nx-1;++i) {
            Cell c{};
            c.x0=g.x+i*g.step;c.x1=g.x+(i+1)*g.step;
            c.z0=g.z+j*g.step;c.z1=g.z+(j+1)*g.step;
            bool supported=true;
            for(int k=0;k<4;++k) {
                const auto& p=points[(j+k/2)*g.nx+i+k%2];
                if(!p.ok){supported=false;break;}
                c.h[k]=p.y;c.ink[k]=p.ink;
            }
            if(!supported)continue;
            const auto range=std::minmax_element(c.h.begin(),c.h.end());
            if(*range.second-*range.first>2.f*g.step+0.25f)continue; // split levels at a bank/bridge edge
            c.mid=strength(c.X(),c.At(c.h,c.X(),c.Z()),c.Z());
            if(c.Peak()>0.f)stamps.push_back(c);
        }
        if(stamps.empty())return; // failed probes and air bursts leave the previous resolution intact
        while(TileDemand(stamps)>kMaxTiles)Promote();
        for(const auto& c:stamps)Insert(c);
    }
    bool PopDirty(TileKey& key,std::shared_ptr<const scars::Patch>& patch) {
        if(!removed_.empty()) {
            key=*removed_.begin();removed_.erase(removed_.begin());patch.reset();return true;
        }
        if(dirty_.empty())return false;
        key=*dirty_.begin();dirty_.erase(dirty_.begin());
        auto p=std::make_shared<scars::Patch>();
        for(const auto& c:tiles_.at(key))if(c.Peak()>0.f)c.Emit(*p);
        patch=std::move(p);published_.insert(key);
        return true;
    }
    void Clear() {
        removed_.merge(published_);
        published_.clear();dirty_.clear();tiles_.clear();level_=0;
    }
    // The room's origin moved (origin_shift.h): every cell binned again where it is now, all of them to publish again.
    void MoveOrigin(const float* off) {
        removed_.merge(published_);
        published_.clear();dirty_.clear();
        decltype(tiles_) old;
        old.swap(tiles_);
        for(const auto& tile:old)for(Cell c:tile.second)if(c.Peak()>0.f) {
            c.x0+=off[0];c.x1+=off[0];c.z0+=off[2];c.z1+=off[2];
            for(float& y:c.h)y+=off[1];
            Insert(c);
        }
        while(tiles_.size()>kMaxTiles)Promote();
    }
    std::size_t TileCount() const noexcept { return tiles_.size(); }
    int Level() const noexcept { return level_; }

private:
    struct Grid { float x=0,z=0,step=0; int nx=0,nz=0; };
    static Grid Plan(const float c[3],float r) noexcept {
        // EDF maps use metres, centred near the origin. Bound index conversions and reject corrupt hits.
        if(!c || !std::isfinite(c[0]) || !std::isfinite(c[1]) || !std::isfinite(c[2]) ||
           std::fabs(c[0])>1000000.f || std::fabs(c[2])>1000000.f || !(r>=0.0625f && r<=1000000.f))return {};
        if(r<1.f)return {c[0]-r,c[2]-r,r,3,3};
        float step=1.f;
        while(r>3.5f*step)step*=2.f;
        const float x=std::floor((c[0]-r)/step),z=std::floor((c[2]-r)/step);
        const int nx=1+static_cast<int>(std::ceil((c[0]+r)/step)-x);
        const int nz=1+static_cast<int>(std::ceil((c[2]+r)/step)-z);
        return {x*step,z*step,step,nx,nz}; // at most 9 x 9
    }
    struct Cell {
        float x0=0,x1=0,z0=0,z1=0,mid=0;
        std::array<float,4> h{},ink{};
        float X() const noexcept { return (x0+x1)*0.5f; }
        float Z() const noexcept { return (z0+z1)*0.5f; }
        float Peak() const noexcept { return std::max(mid,*std::max_element(ink.begin(),ink.end())); }
        float At(const std::array<float,4>& a,float x,float z) const noexcept {
            const float u=std::clamp((x-x0)/(x1-x0),0.f,1.f),v=std::clamp((z-z0)/(z1-z0),0.f,1.f);
            return (1.f-v)*(a[0]+u*(a[1]-a[0]))+v*(a[2]+u*(a[3]-a[2]));
        }
        float Distance2(float x,float z) const noexcept {
            const float dx=x-std::clamp(x,x0,x1),dz=z-std::clamp(z,z0,z1);
            return dx*dx+dz*dz;
        }
        bool Accumulate(const Cell& b) noexcept {
            if(!(Peak()>0.f)){*this=b;return true;}
            if(x0==b.x0 && x1==b.x1 && z0==b.z0 && z1==b.z1) {
                const auto old=ink;const float oldMid=mid;
                for(int k=0;k<4;++k)ink[k]=std::max(ink[k],b.ink[k]);
                mid=std::max(mid,b.mid);
                const bool changed=old!=ink || oldMid!=mid || h!=b.h;
                h=b.h;return changed;
            }
            Cell merged{};
            merged.x0=std::min(x0,b.x0);merged.x1=std::max(x1,b.x1);
            merged.z0=std::min(z0,b.z0);merged.z1=std::max(z1,b.z1);
            merged.mid=std::max(Peak(),b.Peak());
            for(int k=0;k<4;++k) {
                const float x=k%2 ? merged.x1 : merged.x0,z=k/2 ? merged.z1 : merged.z0;
                const float da=Distance2(x,z),db=b.Distance2(x,z);
                const Cell& near=da<=db ? *this : b;
                merged.h[k]=near.At(near.h,x,z);
                merged.ink[k]=std::max(da==0.f ? At(ink,x,z) : 0.f,db==0.f ? b.At(b.ink,x,z) : 0.f);
            }
            const bool changed=merged.x0!=x0 || merged.x1!=x1 || merged.z0!=z0 || merged.z1!=z1 ||
                               merged.mid!=mid || merged.h!=h || merged.ink!=ink;
            *this=merged;return changed;
        }
        void Emit(scars::Patch& p) const {
            const auto n=static_cast<scars::Patch::Index>(p.vertices.size());
            for(int k=0;k<4;++k)p.Add({{k%2 ? x1 : x0,h[k],k/2 ? z1 : z0},-ink[k]});
            p.Add({{X(),At(h,X(),Z()),Z()},-mid});
            for(const unsigned i:{0u,4u,1u,1u,4u,3u,3u,4u,2u,2u,4u,0u})p.indices.push_back(n+i);
        }
    };
    struct Address { TileKey tile; unsigned slot; };
    Address Locate(const Cell& c) const noexcept {
        const float size=std::ldexp(1.f,level_);
        const int x=static_cast<int>(std::floor(c.X()/size)),z=static_cast<int>(std::floor(c.Z()/size));
        // Floor division at negative coordinates, with slot indices in [0,8).
        const int tx=x>=0 ? x/8 : (x-7)/8,tz=z>=0 ? z/8 : (z-7)/8;
        // Preserve separate floors longer than horizontal detail. In a volume saturated in all
        // three axes, the vertical bands must eventually coarsen as well to retain the fixed bound.
        const float thickness=std::ldexp(2.f,level_/2);
        const int y=static_cast<int>(std::floor(c.At(c.h,c.X(),c.Z())/thickness));
        return {{tx,tz,level_,y},static_cast<unsigned>((z-tz*8)*8+x-tx*8)};
    }
    std::size_t TileDemand(const std::vector<Cell>& added) const {
        std::set<TileKey> fresh;
        for(const auto& c:added) {
            const auto key=Locate(c).tile;
            if(!tiles_.count(key))fresh.insert(key);
        }
        return tiles_.size()+fresh.size();
    }
    void Insert(const Cell& c) {
        const auto a=Locate(c);
        if(tiles_[a.tile][a.slot].Accumulate(c))dirty_.insert(a.tile);
    }
    void Promote() {
        removed_.merge(published_);
        published_.clear();dirty_.clear();
        decltype(tiles_) old;
        old.swap(tiles_);++level_;
        for(const auto& tile:old)for(const Cell& c:tile.second)if(c.Peak()>0.f)Insert(c);
    }
    int level_=0;
    std::map<TileKey,std::array<Cell,64>> tiles_;
    std::set<TileKey> dirty_,published_,removed_;
};
} // namespace crew::scorch
