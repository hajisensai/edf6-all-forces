// Sparse, mission-coordinate buckets for short-range consumers:
// room geometry, jets and the opening survey. The exterior pressure grid
// can span 131 km; its cells are too large to select a single street.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace crew::windflow {
class LocalIndex {
    // One-based link. Zero is the end of a chain or an unoccupied key.
    struct Bucket {int x,z;unsigned first;};
    std::vector<Bucket> buckets_;
    std::vector<unsigned> next_;
    static constexpr double side=32.;
    static int Cell(double v) noexcept {return static_cast<int>(std::floor(v/side));}
    std::size_t Find(int x,int z) const noexcept {
        const auto mask=buckets_.size()-1;
        auto pos=std::size_t(unsigned(x)*0x8da6b343u ^ unsigned(z)*0xcb1ab31fu)&mask;
        while(buckets_[pos].first && (buckets_[pos].x!=x || buckets_[pos].z!=z))pos=(pos+1)&mask;
        return pos;
    }
public:
    template<class Point>
    void Build(std::size_t count,Point point) {
        buckets_.clear();next_.clear();
        if(count<64 || count>(std::numeric_limits<unsigned>::max)()/4)return;
        std::size_t n=128;
        while(n<2*count)n*=2;
        buckets_.resize(n);next_.resize(count);
        // Reverse insertion gives ascending ordinals in every chain.
        for(std::size_t i=count;i--;) {
            const auto* p=point(i);
            if(!p || !(std::abs(p[0])<1.e9f && std::abs(p[2])<1.e9f)) {
                buckets_.clear();next_.clear();return;
            }
            const int x=Cell(p[0]),z=Cell(p[2]);
            auto& slot=buckets_[Find(x,z)];
            next_[i]=slot.first;
            slot={x,z,static_cast<unsigned>(i+1)};
        }
    }
    template<class Accept>
    bool Visit(std::size_t count,float x,float z,float distance,Accept accept) const noexcept {
        if(buckets_.empty() || next_.size()!=count || !(distance>=0 && distance<=110.f) ||
           !(std::abs(x)<1.e9f && std::abs(z)<1.e9f))return false;
        const int x0=Cell(double(x)-distance),x1=Cell(double(x)+distance);
        const int z0=Cell(double(z)-distance),z1=Cell(double(z)+distance);
        // At most eight cells per axis. Merge only occupied chains so
        // ties keep the exact pre-index ordering, including after rebase.
        std::array<unsigned,64> cursors;
        unsigned n=0;
        for(int j=z0;j<=z1;++j)for(int i=x0;i<=x1;++i) {
            const auto first=buckets_[Find(i,j)].first;
            if(first)cursors[n++]=first;
        }
        while(n) {
            unsigned best=0;
            for(unsigned k=1;k<n;++k)if(cursors[k]<cursors[best])best=k;
            const auto index=cursors[best]-1;
            accept(index);
            cursors[best]=next_[index];
            if(!cursors[best])cursors[best]=cursors[--n];
        }
        return true;
    }
};

// A shared broad phase for emitters entering buildings and listeners
// entering rooms. The caller resolves the exact rotated box and height,
// preferring the smallest containing volume and then the first ordinal.
class FootprintIndex {
    LocalIndex blocks_;
    std::vector<std::size_t> local_,wide_;
    float reach_=0;
public:
    struct Bounds {float ax,az,x0,x1,z0,z1;};
    template<class Box>
    void Build(std::size_t count,Box box) {
        blocks_={};local_.clear();wide_.clear();reach_=0;
        if(count<64)return;
        std::vector<std::array<float,3>> centers;
        centers.reserve(count);local_.reserve(count);
        for(std::size_t i=0;i<count;++i) {
            const auto e=box(i);
            const float x=.5f*(e.x0+e.x1),z=.5f*(e.z0+e.z1);
            const float hx=.5f*(e.x1-e.x0),hz=.5f*(e.z1-e.z0);
            const float u=e.ax*x-e.az*z,v=e.az*x+e.ax*z;
            const float a=std::abs(e.ax),c=std::abs(e.az);
            const float radius=(std::max)(a*hx+c*hz,c*hx+a*hz);
            // A single large hall must not enlarge the search for the
            // rest of the district. Allow for both coordinate transforms.
            if(!(radius<=54.f && std::abs(u)<4.e6f && std::abs(v)<4.e6f)) {
                wide_.push_back(i);continue;
            }
            reach_=(std::max)(reach_,radius+2.f);
            centers.push_back({u,0,v});local_.push_back(i);
        }
        blocks_.Build(local_.size(),[&](std::size_t i){return centers[i].data();});
    }
    template<class Accept>
    void Visit(std::size_t count,float x,float z,Accept accept,float padding=0.f) const noexcept {
        if(count==local_.size()+wide_.size() &&
           blocks_.Visit(local_.size(),x,z,reach_+padding,[&](unsigned i){accept(local_[i]);})) {
            for(auto i:wide_)accept(i);
        } else for(std::size_t i=0;i<count;++i)accept(i);
    }
};
} // namespace crew::windflow
