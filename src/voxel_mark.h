// The mark a blast leaves on a voxel building. The stock's is one picture (Decal_ExplosionMarks: near black all over, with a height
// map that makes it stand out) laid over whatever lies within the blast: over the hole, the rooms behind it and the ground
// (docs/voxel-render-re.md "The blast's mark"). Where such a building is near it is not made; soot takes its place: a darkening
// round the blast's middle that fades outwards, and hairline cracks in the wall that was hit (gpufx_shapes.h Soot). This machine's alone, as the
// stock's is.
#pragma once
#include "voxel_collision.h"
#include "voxel_origin.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace crew::voxel {

// Where the buildings are, for the marks: each a box in its own frame.
struct MarkBox { std::uint64_t building=0;Pose pose{};float low[3]{},high[3]{}; };
inline MarkBox MarkBoxOf(std::uint64_t building,const Pose& pose,const Origin::Box& where) noexcept {
    MarkBox b;b.building=building;b.pose=pose;
    for(int a=0;a<3;++a){b.low[a]=where.low[a];b.high[a]=where.high[a];}
    return b;
}
// Metres from the building's box to a point; 0 inside.
inline float MarkGap(const MarkBox& b,const float at[3]) noexcept {
    const float* const q=b.pose.rotation;
    const float v[3]={at[0]-b.pose.position[0],at[1]-b.pose.position[1],at[2]-b.pose.position[2]},n[3]={-q[0],-q[1],-q[2]};
    const float t[3]={2*(n[1]*v[2]-n[2]*v[1]),2*(n[2]*v[0]-n[0]*v[2]),2*(n[0]*v[1]-n[1]*v[0])};
    const float p[3]={v[0]+q[3]*t[0]+n[1]*t[2]-n[2]*t[1],v[1]+q[3]*t[1]+n[2]*t[0]-n[0]*t[2],v[2]+q[3]*t[2]+n[0]*t[1]-n[1]*t[0]};
    float sum=0;
    for(int a=0;a<3;++a){const float d=(std::max)({b.low[a]-p[a],p[a]-b.high[a],0.0f});sum+=d*d;}
    return std::sqrt(sum);
}
// The stock's picture is a square of twice `size`, turned at random: its corner reaches this far.
constexpr float kMarkCorner=1.4143f;
constexpr float kLeastSoot=0.5f;                        // m: a smaller one is not worth a draw
constexpr std::size_t kMostSoots=8;                     // each may cover the screen when the camera is in it

// The wall a blast's way says it met: its unit normal. False: a floor, a roof, the ground, or no way at all: soot alone there.
inline bool WallOf(const float way[3],float out[3]) noexcept {
    const float l=std::sqrt(way[0]*way[0]+way[1]*way[1]+way[2]*way[2]);
    if(!(l>1e-4f) || !std::isfinite(l) || std::fabs(way[1])>0.5f*l)return false;
    for(int a=0;a<3;++a)out[a]=way[a]/l;
    return true;
}

// The soots alive: which go when one comes.
struct SootAt { std::uint32_t handle=0;float at[3]{};float radius=0; };
// Taken out of `all`: those the new one covers, and the oldest when there is no room.
inline std::vector<SootAt> MakeRoom(std::vector<SootAt>& all,const float at[3],float radius) {
    std::vector<SootAt> go;
    for(std::size_t i=0;i<all.size();) {
        const float d[3]={all[i].at[0]-at[0],all[i].at[1]-at[1],all[i].at[2]-at[2]};
        const float way=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
        if(way<radius*0.5f && all[i].radius<=radius*1.25f){go.push_back(all[i]);all.erase(all.begin()+static_cast<std::ptrdiff_t>(i));}
        else ++i;
    }
    while(all.size()>=kMostSoots){go.push_back(all.front());all.erase(all.begin());}
    return go;
}

// The views the soot was in, and those of them with no target of the objects' ids, where it is not drawn (gpufx_shapes.h SootSeen). One here
// and there is a frame of a view being made or let go; a tenth of all is no soot for whoever plays.
struct SootSight {
    std::uint32_t views=0,blind=0;
    bool told=false;
    bool Tell(std::uint32_t more,std::uint32_t without) noexcept {     // true: now, once
        views+=more;blind+=without;
        if(told || blind<120 || blind<views/10)return false;
        return told=true;
    }
};

// All five calls that make a mark, or none. Install time.
bool InstallMarks() noexcept;
// Game thread; the marks themselves come on any. on: this machine's buildings break by voxels, or may yet.
void MarksOn(bool on) noexcept;
void MarkBoxIn(const MarkBox& box);
void MarkIn(std::uint64_t building,const Pose& pose,const Origin::Box& where);
void MarkOut(std::uint64_t building) noexcept;
void MarkShift(const float offset[3]) noexcept;
void MarkClear() noexcept;
// Since the last call: the graphics card's worst time of the soot in a view (ms, -1: none was drawn).
float MarkGpuMs() noexcept;
// The soot drawn or not, till the mission ends; it ages all the same.
void MarkShown(bool on) noexcept;

}  // namespace crew::voxel
