// Part shapes remain the authorities for damage. The flight body gets a small
// conservative cover in model space, partitioned only at construction time.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace crew::airframe {
using Point=std::array<float,3>;
struct Box { Point low,high; };
constexpr std::size_t kMaxBoxes=16;
constexpr float kMaxSpan=60.f,kMinSide=.02f,kMaxDrift=.03f;

inline bool Valid(const Box& box) noexcept {
    for(unsigned i=0;i<3;++i)
        if(!std::isfinite(box.low[i]) || !std::isfinite(box.high[i]) || box.high[i]<box.low[i])return false;
    return true;
}

inline bool Fits(const Box& bounds) noexcept {
    // Large decks and hulls must keep all their contour detail.
    return Valid(bounds) && bounds.high[0]-bounds.low[0]<=kMaxSpan && bounds.high[2]-bounds.low[2]<=kMaxSpan;
}

inline bool WithinBounds(const Box& fine,const Box& coarse) noexcept {
    if(!Valid(fine) || !Valid(coarse))return false;
    for(unsigned i=0;i<3;++i)
        if(std::abs(fine.low[i]-coarse.low[i])>kMaxDrift || std::abs(fine.high[i]-coarse.high[i])>kMaxDrift)return false;
    return true;
}

struct Identity {
    const void* shape;
    std::int32_t children;
    Box bounds;
    bool Same(const Identity& other) const noexcept {
        return shape==other.shape && children==other.children &&
               bounds.low==other.bounds.low && bounds.high==other.bounds.high;
    }
};

inline double Volume(const Box& b) noexcept {
    double v=1;
    for(unsigned i=0;i<3;++i)v*=static_cast<double>(b.high[i])-b.low[i];
    return v;
}

namespace detail {
inline void Extend(Box& bounds,const Box& next) noexcept {
    for(unsigned i=0;i<3;++i) {
        bounds.low[i]=(std::min)(bounds.low[i],next.low[i]);
        bounds.high[i]=(std::max)(bounds.high[i],next.high[i]);
    }
}

struct Section {
    std::size_t begin,end,cut;
    unsigned axis;
    double gain;
    Box bounds;
};

inline void Order(std::vector<Box>& parts,std::size_t begin,std::size_t end,unsigned axis) {
    std::sort(parts.begin()+begin,parts.begin()+end,[axis](const Box& a,const Box& b) {
        const auto x=static_cast<double>(a.low[axis])+a.high[axis];
        const auto y=static_cast<double>(b.low[axis])+b.high[axis];
        // Mirrored parts and cells in the same row often have identical
        // centres. Equal keys must correspond to interchangeable boxes.
        if(x!=y)return x<y;
        if(a.low!=b.low)return a.low<b.low;
        return a.high<b.high;
    });
}

// Search each axis with a prefix and a suffix. Only a chosen section ever
// changes, so the other sections retain their best cuts across iterations.
inline Section Plan(std::vector<Box>& parts,std::size_t begin,std::size_t end,std::vector<double>& suffix) {
    Section result{begin,end,begin,0,0.,parts[begin]};
    for(std::size_t i=begin+1;i<end;++i)Extend(result.bounds,parts[i]);
    const double parent=Volume(result.bounds);
    if(end==begin+1 || !parent)return result;
    for(unsigned axis=0;axis<3;++axis) {
        Order(parts,begin,end,axis);
        Box right=parts[end-1];
        for(std::size_t i=end-1;i>begin;--i) {
            Extend(right,parts[i]);
            suffix[i]=Volume(right);
        }
        Box left=parts[begin];
        for(std::size_t i=begin+1;i<end;++i) {
            const auto saved=parent-(Volume(left)+suffix[i]);
            if(saved>result.gain) {
                result.gain=saved;
                result.cut=i;
                result.axis=axis;
            }
            Extend(left,parts[i]);
        }
    }
    return result;
}
} // namespace detail

// Empty means the caller should keep the flight body's existing shape.
inline std::vector<Box> Cover(std::vector<Box> parts) {
    if(parts.size()<=kMaxBoxes)return {};
    Box bounds=parts.front();
    for(auto& box:parts) {
        if(!Valid(box))return {};
        for(float& x:box.low)if(x==0)x=0;
        for(float& x:box.high)if(x==0)x=0;
        detail::Extend(bounds,box);
        if(!Fits(bounds))return {};
    }
    std::vector<double> suffix(parts.size());
    std::array<detail::Section,kMaxBoxes> sections{};
    sections[0]=detail::Plan(parts,0,parts.size(),suffix);
    std::size_t count=1;
    while(count<sections.size()) {
        std::size_t pick=0;
        for(std::size_t i=1;i<count;++i)if(sections[i].gain>sections[pick].gain)pick=i;
        const auto picked=sections[pick];
        if(picked.gain<=0)break;
        detail::Order(parts,picked.begin,picked.end,picked.axis);
        sections[pick]=detail::Plan(parts,picked.begin,picked.cut,suffix);
        sections[count++]=detail::Plan(parts,picked.cut,picked.end,suffix);
    }
    std::vector<Box> result;
    result.reserve(count);
    for(std::size_t i=0;i<count;++i) {
        Box b=sections[i].bounds;
        for(unsigned a=0;a<3;++a) {
            const float side=b.high[a]-b.low[a];
            if(!std::isfinite(side))return {};
            if(side<kMinSide) {
                const float centre=b.low[a]+side*.5f;
                b.low[a]=(std::min)(b.low[a],centre-.5f*kMinSide);
                b.high[a]=(std::max)(b.high[a],centre+.5f*kMinSide);
                if(b.high[a]-b.low[a]<kMinSide-1e-4f)return {};
            }
        }
        result.push_back(b);
    }
    return result;
}
} // namespace crew::airframe
