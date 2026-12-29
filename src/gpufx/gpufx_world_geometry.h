// Additional off-camera geometry for the ray pass. Only the game thread
// reads placements. Each view owns the immutable triangles it publishes.
#pragma once
#include "gpufx_rays.h"
#include "../building_structure_data.h"
#include "../building_voxel_motion.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace crew::gpufx::worldgeo {
using Mesh=rays::Scene;
using Actors=rays::ActorBatch;
using buildingmotion::Vec3;
using buildingmotion::RigidMove;
using buildingmotion::Finite;
using buildingmotion::Dot;
using buildingmotion::Cross;

constexpr float kReach=650.f;     // include off-camera casters along the whole sun ray
constexpr float kActorReach=420.f; // nearby animation also contributes to reflections
constexpr unsigned kCandidates=64,kParts=768,kGround=2048;
constexpr unsigned kBoxTriangles=12;
// A single capped upload. Reserve source coverage before distributing
// the remaining triangle slots. Dense terrain keeps its full 4/8 m mesh;
// streets and quiet fields can spend spare slots on farther facades.
constexpr unsigned kBuildingFloor=kParts*kBoxTriangles;
constexpr unsigned kRootCeiling=kCandidates*2;
constexpr unsigned ExtraRoom(std::size_t used) noexcept {
    return used<rays::kMaxExtra ? rays::kMaxExtra-static_cast<unsigned>(used) : 0u;
}
constexpr unsigned NativeGroundBudget(std::size_t used) noexcept {
    const auto left=ExtraRoom(used);
    if(left<=kBuildingFloor)return 0;
    const auto room=left-kBuildingFloor;
    if(room<=kGround)return room;
    // Native terrain scans at most 8192 references per observation.
    return (std::min)(8192u,kGround+(room-kGround)/3);
}
constexpr unsigned PartBudget(std::size_t used) noexcept {
    return (std::min)(kParts*2,ExtraRoom(used)/kBoxTriangles);
}
constexpr unsigned CandidateBudget(std::size_t used) noexcept {
    return (std::min)(kRootCeiling,(PartBudget(used)+11)/12);
}

// Only immutable, copied model data crosses to the detail worker.
// The game thread owns the ticket. Invalidating an eye drops its only
// route to the finished mesh, without a wait on a building or the GPU.
struct DetailPlan;
struct DetailTicket {
    std::shared_ptr<const DetailPlan> plan;
    std::weak_ptr<const Mesh> input;
    std::shared_ptr<const Mesh> resolved;
    std::atomic<bool> ready{false};
    bool applied=false; // game thread only
    std::size_t baseCount=0;
    bool Promote(std::shared_ptr<const Mesh>& current) noexcept {
        if(applied || !ready.load(std::memory_order_acquire) || !resolved)return false;
        current=resolved;
        applied=true;
        return true;
    }
};
using Details=std::shared_ptr<DetailTicket>;
// Preserve the near-field measurements already in the caller's mesh.
// No native pointers retained, including on a partial collection.
void Append(const float* eye,const std::shared_ptr<Mesh>& base,Details& details) noexcept;
void AppendTerrain(Vec3 eye,Mesh& out,std::size_t limit);
void CollectActors(const float* eye,Actors& result);
void AppendStreamTerrain(Vec3 eye,Mesh& out);

inline Vec3 Point(const float* p) noexcept {return {p[0],p[1],p[2]};}
inline void Store(float* p,Vec3 v) noexcept {p[0]=v.x;p[1]=v.y;p[2]=v.z;}
inline float Distance2(Vec3 a,Vec3 b) noexcept {return Dot(a-b,a-b);}
inline float Gap(float a,float lo,float hi) noexcept {return a<lo ? lo-a : a>hi ? a-hi : 0.f;}
inline float Gap2(Vec3 p,Vec3 low,Vec3 high) noexcept {
    const Vec3 v={Gap(p.x,low.x,high.x),Gap(p.y,low.y,high.y),Gap(p.z,low.z,high.z)};
    return Dot(v,v);
}
inline bool LivePart(bool visualOnly,bool drawn,bool body) noexcept {
    return !visualOnly && drawn && body;
}

// MapMgr may retain the weak slot of a demolished building. Its later
// observation must not suppress a replacement at a different slot.
inline void ObserveSlot(std::unordered_map<unsigned,std::size_t>& slots,
                        unsigned id,std::size_t slot,bool intact) {
    if(intact){slots[id]=slot;return;}
    const auto it=slots.find(id);
    if(it!=slots.end() && it->second==slot)slots.erase(it);
}

// The previous position is carried by LocalWeather::Eye and shifts with
// the world. This token is an identity only; no retained pointer is read.
struct Focus {
    const void* human=nullptr;
    const void* owner=nullptr;
    bool Changed(const Focus& next,Vec3 was,Vec3 now) const noexcept {
        return !next.human || human!=next.human || owner!=next.owner || !Finite(was) ||
               !Finite(now) || Distance2(was,now)>16.f*16.f;
    }
};

// The candidate set is bounded even on a city map. Ties use record order
// so two unchanged snapshots cannot swap alternating distant buildings.
struct Candidates {
    struct Row {
        float d2;
        std::uint32_t record;
        bool operator<(const Row& other) const noexcept {
            return d2!=other.d2 ? d2<other.d2 : record<other.record;
        }
    };
    Row rows[kRootCeiling]{};
    unsigned count=0,offered=0;
    const unsigned limit;
    explicit Candidates(unsigned capacity=kCandidates) noexcept : limit((std::min)(capacity,kRootCeiling)) {}
    void Offer(std::uint32_t record,float d2) noexcept {
        if(!limit || !(d2>=0 && d2<=kReach*kReach))return;
        ++offered;
        const Row candidate{d2,record};
        if(count==limit) {
            if(!(candidate<rows[0]))return;
            std::pop_heap(rows,rows+count);--count;
        }
        rows[count++]=candidate;
        std::push_heap(rows,rows+count);
    }
    void Order() noexcept {std::sort_heap(rows,rows+count);}
};
void OfferStreamed(Vec3 eye,Candidates& nearby) noexcept;

struct Placement {
    Vec3 offset{};
    buildingmotion::Axes axes{};
    Vec3 World(Vec3 local) const noexcept {
        return offset+axes.x*local.x+axes.y*local.y+axes.z*local.z;
    }
};

// Triangles which collapse to a line have no normal. The same bounds
// checks also reject NaN transforms and out-of-range native indices.
inline bool Triangle(Mesh& out,Vec3 a,Vec3 b,Vec3 c,Vec3 colour) {
    if(out.size()>=rays::kMaxExtra || !Finite(a) || !Finite(b) || !Finite(c) || !Finite(colour))return false;
    const Vec3 n=Cross(b-a,c-a);
    if(!(Dot(n,n)>1.e-6f) || !Finite(n))return false;
    rays::Triangle tri{};
    Store(tri.a,a);Store(tri.b,b);Store(tri.c,c);Store(tri.albedo,colour);
    out.push_back(tri);return true;
}

// DSTR stores one model-space bound per structural part, including walls
// and individual floors. Keep sparse objects and rails clear instead of
// filling hollow bounds when the actual mesh is unavailable.
inline bool SolidPanel(const buildingdata::Part& p) noexcept {
    const Vec3 extent=Point(p.hi)-Point(p.lo);
    if(!Finite(extent) || !Finite(Point(p.centre)) || !(p.mass>0) || !std::isfinite(p.mass))return false;
    const float shortSide=(std::min)({extent.x,extent.y,extent.z});
    const float longSide=(std::max)({extent.x,extent.y,extent.z});
    if(shortSide<.025f || longSide>160.f)return false;
    const float volume=extent.x*extent.y*extent.z;
    const float area=volume/shortSide;
    if(!(area>=2.f) || area/longSide<.5f)return false;
    // The weight is the occupied voxel volume. A shell can span many
    // empty cells. In that case keep only its measured collision patches.
    return shortSide<=1.1f ? p.mass>=.24f*volume : p.mass>=.57f*volume;
}

inline bool AppendPart(const buildingdata::Part& p,const Placement& placement,
                       const RigidMove* motion,Vec3 eye,Mesh& out,std::size_t limit) {
    if(out.size()+kBoxTriangles>(std::min)(limit,std::size_t(rays::kMaxExtra)) || !SolidPanel(p))return false;
    const Vec3 lo=Point(p.lo),hi=Point(p.hi);
    Vec3 corners[8]{};
    for(unsigned i=0;i<8;++i) {
        const Vec3 local={i&1 ? hi.x : lo.x,i&2 ? hi.y : lo.y,i&4 ? hi.z : lo.z};
        Vec3 v=placement.World(local);
        if(motion)v=motion->Point(v);
        if(!Finite(v))return false;
        corners[i]=v;
    }
    // Never enclose the observer in a proxy; the nearby collision
    // survey has the actual interior, including holes.
    const Vec3 centre=(corners[0]+corners[7])*.5f;
    const float distance2=Distance2(eye,centre);
    if(!(distance2<=kReach*kReach))return false;
    bool inside=true;
    for(unsigned axis=1;axis<=4;axis*=2) {
        const Vec3 edge=corners[axis]-corners[0];
        if(std::fabs(Dot(eye-centre,edge))>.5f*Dot(edge,edge)+.02f)inside=false;
    }
    if(inside)return false;
    // A conservatively inset proxy limits artefacts where a ray starts
    // on the real visible surface and points away from the object.
    for(auto& v:corners)v=centre+(v-centre)*.988f;
    constexpr unsigned faces[6][4]={{0,4,6,2},{1,3,7,5},{0,1,5,4},{2,6,7,3},{0,2,3,1},{4,5,7,6}};
    const Vec3 colour{.29f,.286f,.27f};
    const auto begin=out.size();
    for(const auto& face:faces) {
        if(!Triangle(out,corners[face[0]],corners[face[1]],corners[face[2]],colour) ||
           !Triangle(out,corners[face[2]],corners[face[3]],corners[face[0]],colour)) {
            out.resize(begin);return false;
        }
    }
    return true;
}

// Re-evaluate both visibility and ownership for *this* observation.
// A part whose island is no longer available must not snap back to
// the transform it had before the collapse.
struct PartSurvey {
    unsigned matched=0,absent=0,visual=0,missingPose=0,exact=0,empty=0,proxy=0,noProxy=0;
    unsigned overflow=0,moving=0,deferred=0;
};
struct NoDeferred {
    bool operator()(unsigned) const noexcept {return false;}
};
template<class PoseOf,class Original,class Deferred=NoDeferred>
void AppendBuilding(Vec3 eye,const Placement& transform,const buildingdata::Model& model,std::size_t built,
        const std::vector<std::uint8_t>& present,const std::vector<std::uint8_t>& standing,PoseOf pose,
        Mesh& out,std::size_t limit,Original original,Deferred defer={},PartSurvey* survey=nullptr) {
    if(built>model.parts.size() || built>present.size() || built>standing.size())return;
    if(survey)survey->matched+=static_cast<unsigned>(built);
    for(unsigned k=0;k<built;++k) {
        if(!present[k]){if(survey)++survey->absent;continue;}
        if(model.VisualOnly(k)){if(survey)++survey->visual;continue;}
        if(out.size()+kBoxTriangles>limit) {
            // This building has already been bound. Keep the verified
            // standing suffix for the worker without looking up a new
            // actor or inventing a pose for an unsupported island.
            if(!survey)break;
            ++survey->overflow;
            if(!standing[k])++survey->moving;
            else if(defer(k))++survey->deferred;
            continue;
        }
        RigidMove move{};
        if(!standing[k] && !pose(k,move)){if(survey)++survey->missingPose;continue;}
        const auto* motion=standing[k] ? nullptr : &move;
        const auto before=out.size();
        if(original(k,motion)) {
            if(survey){if(out.size()>before)++survey->exact;else ++survey->empty;}
        } else if(AppendPart(model.parts[k],transform,motion,eye,out,limit)) {
            if(survey)++survey->proxy;
        } else if(survey)++survey->noProxy;
    }
}
template<class PoseOf>
void AppendBuilding(Vec3 eye,const Placement& transform,const buildingdata::Model& model,std::size_t built,
        const std::vector<std::uint8_t>& present,const std::vector<std::uint8_t>& standing,PoseOf pose,
        Mesh& out,std::size_t limit) {
    AppendBuilding(eye,transform,model,built,present,standing,pose,out,limit,
        [](unsigned,const RigidMove*){return false;});
}

template<class Transform>
inline bool GroundFace(Vec3 eye,const float* a,const float* b,const float* c,Transform transform,Vec3 colour,Mesh& out) {
    const Vec3 p=transform(a),q=transform(b),r=transform(c);
    if(!Finite(p) || !Finite(q) || !Finite(r))return false;
    const Vec3 lo{(std::min)({p.x,q.x,r.x}),(std::min)({p.y,q.y,r.y}),(std::min)({p.z,q.z,r.z})};
    const Vec3 hi{(std::max)({p.x,q.x,r.x}),(std::max)({p.y,q.y,r.y}),(std::max)({p.z,q.z,r.z})};
    if(Gap2(eye,lo,hi)>128.f*128.f)return false;
    return Triangle(out,p,q,r,colour);
}
}
