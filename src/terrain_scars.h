// One immutable patch per rebuilt ground mesh. A repaint replaces the previous patch, including its
// GPU buffer. No timed decal objects and no history of individual blasts are needed.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

namespace crew::scars {
struct Vertex { float xyz[3],depth; };
// One streamed triangle list for moving clods. Normal scar patches retain
// their immutable index and vertex buffers.
constexpr float kEarth=20000.f,kSlab=20002.f;
constexpr unsigned kMovingVertices=32768;
struct Buffer;
struct Patch {
    using Index=std::uint32_t;
    std::vector<Vertex> vertices; // world space; vertices shared across adjacent scar triangles
    std::vector<Index> indices;
    std::array<float,3> lo,hi;
    bool moving=false;
    mutable std::shared_ptr<Buffer> gpu; // accessed only by the render thread
    Patch() {
        lo.fill(std::numeric_limits<float>::max());
        hi.fill(std::numeric_limits<float>::lowest());
    }
    void Add(const Vertex& v) {
        vertices.push_back(v);
        for(int i=0;i<3;++i){lo[i]=std::min(lo[i],v.xyz[i]);hi[i]=std::max(hi[i],v.xyz[i]);}
    }
};
using Visible=std::vector<std::shared_ptr<const Patch>>;

// World-space clipping planes from the current view * projection, including off-centre views and reversed Z.
struct Frustum {
    float planes[6][4]{};
    Frustum(const float* view,const float* proj) noexcept {
        for(int row=0;row<4;++row) {
            float c[4]{};
            for(int col=0;col<4;++col)
                for(int k=0;k<4;++k)c[col]+=view[row*4+k]*proj[k*4+col];
            planes[0][row]=c[3]+c[0];planes[1][row]=c[3]-c[0];
            planes[2][row]=c[3]+c[1];planes[3][row]=c[3]-c[1];
            planes[4][row]=c[2];planes[5][row]=c[3]-c[2];
        }
    }
    bool Contains(const Patch& p) const noexcept {
        for(const auto& plane:planes) {
            float furthest=plane[3];
            for(int k=0;k<3;++k)furthest+=plane[k]*(plane[k]>=0.f ? p.hi[k] : p.lo[k]);
            if(furthest<0.f)return false;
        }
        return true;
    }
};
void InView(const float* view,const float* proj,Visible& out);
} // namespace crew::scars
namespace crew { void VisibleAntDebris(const scars::Frustum& view,scars::Visible& out); }
