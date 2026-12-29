// The CPU-side part of the DXR building mesh. Retain only whole faces
// of the source model. Dropping a small face can miss a thin shadow,
// but it cannot bridge an opening in a frame, window or doorway.
#pragma once
#include "gpufx_world_geometry.h"
#include <functional>
#include <cwchar>
#include <map>
#include <memory>
#include <string>

namespace crew::gpufx::worldgeo {
struct Facet {
    Vec3 a,b,c;
    float weight;
    bool operator<(const Facet& other) const noexcept {return weight>other.weight;}
};
constexpr std::size_t kMeshFaces=96,kResources=3072;
constexpr std::size_t kMaxVertices=1500000,kMaxIndices=4500000;
// The whole map must not spend its building budget on a handful of
// multi-mesh ground resources, which already have a terrain path.
constexpr std::size_t kResourceVertices=65535,kResourceIndices=196608;
// MapResource builds *all* MDBs before warming its named model cache.
// Stage only CPU positions + 16-bit indices (64 MiB of payload at most)
// during load. Only the later named models spend the geometry budget.
constexpr std::size_t kStageVertices=4u<<20,kStageIndices=8u<<20,kStageMeshes=24576;
// An archive can start with hundreds of high-poly scenery assets. If
// capture is spending the whole budget faster than one city of ~1000
// models, keep only small resources until the average has recovered.
constexpr std::size_t kBurstVertices=262144,kPerHolder=1536,kSmallVertices=2048;
inline bool LargeBurst(std::size_t holders,std::size_t vertices,std::size_t indices,
                       std::size_t modelVertices,std::size_t modelIndices) noexcept {
    const auto allowance=kBurstVertices+(std::min)(holders,kResources)*kPerHolder;
    return (vertices>allowance || indices>allowance*3) &&
           (modelVertices>kSmallVertices || modelIndices>kSmallVertices*3);
}
constexpr float kMinWeight=.04f; // (2*area)^2, i.e. 0.1 square metres
constexpr float kTolerance=.07f; // DSTR samples are quantised to 1/16 m

struct Bounds {
    Vec3 low{},high{};
    bool set=false;
    void Add(Vec3 v) noexcept {
        if(!set){low=high=v;set=true;return;}
        low={(std::min)(low.x,v.x),(std::min)(low.y,v.y),(std::min)(low.z,v.z)};
        high={(std::max)(high.x,v.x),(std::max)(high.y,v.y),(std::max)(high.z,v.z)};
    }
};

// The load-time selector and the deferred full-resolution pass must use
// identical strip parity, restart and list semantics. A callback may stop
// after its quota. A malformed index never gets dereferenced.
template<class Visit>
bool WalkFaces(const std::vector<Vec3>& vertices,const std::uint16_t* indices,std::size_t n,bool strip,
               Visit visit,std::size_t* steps=nullptr) {
    if(!indices || n<3 || (!strip && n%3!=0))return false;
    std::size_t start=0;
    for(std::size_t i=2;i<n;i+=strip ? 1 : 3) {
        if(steps) {if(!*steps)return true;--*steps;}
        unsigned a=indices[i-2],b=indices[i-1],c=indices[i];
        if(strip && (a==0xffffu || b==0xffffu || c==0xffffu)) {
            start=c==0xffffu ? i+1 : b==0xffffu ? i : i-1;continue;
        }
        if(a>=vertices.size() || b>=vertices.size() || c>=vertices.size())return false;
        if(a==b || a==c || b==c)continue;
        if(strip && (i-start)%2!=0)std::swap(a,b);
        const auto x=vertices[a],y=vertices[b],z=vertices[c];
        if(!Finite(x) || !Finite(y) || !Finite(z))return false;
        if(!visit(x,y,z))return true;
    }
    return true;
}

// A fine-only MDB may have no face above the normal area threshold.
// Retain at most the cost of the old solid-panel fallback on the load
// stack. Do not change ranking or storage of any normal model.
struct FineFaces {
    std::array<Facet,kBoxTriangles> ranked;
    unsigned count=0;
    void Offer(const Facet& f) noexcept {
        if(!(f.weight>1.e-6f && f.weight<kMinWeight))return;
        if(count==ranked.size()) {
            if(f.weight<=ranked.front().weight)return;
            std::pop_heap(ranked.begin(),ranked.end());--count;
        }
        ranked[count++]=f;
        std::push_heap(ranked.begin(),ranked.begin()+count);
    }
};
struct Surface {
    Bounds bounds;
    std::vector<Facet> faces;
    std::uint32_t sourceFaces=0;
    bool invalid=false;
    void Offer(const Facet& f) {
        if(!(f.weight>=kMinWeight) || !std::isfinite(f.weight))return;
        if(faces.size()==kMeshFaces) {
            if(f.weight<=faces.front().weight)return;
            std::pop_heap(faces.begin(),faces.end());faces.pop_back();
        }
        faces.push_back(f);std::push_heap(faces.begin(),faces.end());
    }
    void Include(const Surface& other) {
        invalid=invalid || other.invalid;
        if(!other.bounds.set)return;
        bounds.Add(other.bounds.low);bounds.Add(other.bounds.high);
        for(const auto& face:other.faces)Offer(face);
    }
    void Finish(const FineFaces* fine=nullptr) {
        if(fine && fine->count && faces.empty() && !invalid && sourceFaces)
            faces.assign(fine->ranked.begin(),fine->ranked.begin()+fine->count);
        std::sort_heap(faces.begin(),faces.end());
    }
    bool FineOnly() const noexcept {return !faces.empty() && faces.front().weight<kMinWeight;}
    // Both triangles and strips with restart markers. The tracked bounds
    // include even subthreshold faces so validation is independent of LOD.
    bool Add(const std::vector<Vec3>& vertices,const std::uint16_t* indices,std::size_t n,bool strip,
             FineFaces* fine=nullptr) {
        return WalkFaces(vertices,indices,n,strip,[&](Vec3 x,Vec3 y,Vec3 z) {
            bounds.Add(x);bounds.Add(y);bounds.Add(z);
            const Vec3 normal=Cross(y-x,z-x);
            const auto weight=Dot(normal,normal);
            if(weight>1.e-6f && std::isfinite(weight))++sourceFaces;
            if(fine && faces.empty() && weight<kMinWeight)fine->Offer({x,y,z,weight});
            Offer({x,y,z,weight});
            return true;
        });
    }
};

struct PartFrame {
    Vec3 local{};
    buildingmotion::Quaternion attitude{};
    bool Normalize() noexcept {
        auto& q=attitude;
        const float square=q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w;
        if(!(square>1.e-10f) || !std::isfinite(square) || !Finite(local))return false;
        const float inv=1.f/std::sqrt(square);
        q.x*=inv;q.y*=inv;q.z*=inv;q.w*=inv;
        return true;
    }
    Vec3 Place(Vec3 v) const noexcept {return buildingmotion::Turn(attitude,v)+local;}
};
inline bool Fits(const Bounds& bounds,const PartFrame& part,const buildingdata::Part& expected) noexcept {
    if(!bounds.set)return false;
    const Vec3 lo=bounds.low,hi=bounds.high;
    Bounds placed;
    for(unsigned j=0;j<8;++j) {
        const auto p=part.Place({j&1 ? hi.x : lo.x,j&2 ? hi.y : lo.y,j&4 ? hi.z : lo.z});
        if(!Finite(p))return false;
        placed.Add(p);
    }
    const auto close=[](Vec3 d){return std::fabs(d.x)<=kTolerance && std::fabs(d.y)<=kTolerance && std::fabs(d.z)<=kTolerance;};
    return close(placed.low-Point(expected.lo)) && close(placed.high-Point(expected.hi));
}
inline bool Matches(const Surface& model,const PartFrame& part,const buildingdata::Part& expected) noexcept {
    return !model.invalid && !model.faces.empty() && Fits(model.bounds,part,expected);
}

inline bool ExactPart(const Surface& model,const PartFrame& part,const buildingdata::Part& expected,
                      const Placement& transform,const RigidMove* motion,Vec3 eye,Mesh& out,std::size_t limit) {
    if(!Matches(model,part,expected))return false;
    const auto project=[&](Vec3 p) {
        const Vec3 world=transform.World(part.Place(p));
        return motion ? motion->Point(world) : world;
    };
    auto centre=transform.World(Point(expected.centre));
    if(motion)centre=motion->Point(centre);
    const float distance=Distance2(eye,centre);
    if(!(distance<=kReach*kReach))return true;
    const auto budget=distance<100.f*100.f ? kMeshFaces : distance<220.f*220.f ? 48u : 24u;
    const auto end=(std::min)({limit,out.size()+budget,std::size_t(rays::kMaxExtra)});
    for(const auto& face:model.faces) {
        if(out.size()>=end)break;
        Triangle(out,project(face.a),project(face.b),project(face.c),{.29f,.286f,.27f});
    }
    return true;
}
// Preserve the original indexed positions for physical wall tests.
// A missing face in the reduced ray mesh must never become an air inlet.
struct IndexedPiece {
    std::vector<Vec3> vertices;
    std::vector<std::uint16_t> indices;
    bool strip=false;
};
using PhysicalModel=std::vector<IndexedPiece>;
// The synchronous loader may spend its time slice copying positions.
// Recover only from its validated, immutable physical copies. The extra
// index never replaces a named model or changes collision/air geometry.
struct DeferredSurfaces {
    std::atomic<bool> started{false},ready{false},retired{false};
    std::size_t roomVertices=0,roomIndices=0,roomPieces=0;
    std::size_t vertices=0,indices=0,pieces=0,rejected=0,limited=0;
    std::map<std::wstring,Surface,std::less<>> names;
    bool Available() const noexcept {
        return ready.load(std::memory_order_acquire) && !retired.load(std::memory_order_acquire);
    }
};
struct Shapes {
    std::map<std::wstring,Surface,std::less<>> names;
    std::map<std::wstring,PhysicalModel,std::less<>> physical;
    std::uint64_t stamp=0;
    // Generated buildings have an additional separate ground skirt mesh
    // below their lowest DSTR slab. Keep the structural model unchanged.
    std::map<std::wstring,float,std::less<>> skirts;
    std::shared_ptr<DeferredSurfaces> late;
    bool HasLate() const noexcept {return late && late->Available();}
    const Surface* Resolve(const wchar_t* key,bool allowLate=true) const noexcept {
        if(!key || !*key)return nullptr;
        const auto direct=names.find(key);
        if(direct!=names.end())return &direct->second;
        if(!allowLate || !HasLate())return nullptr;
        const auto it=late->names.find(key);
        return it==late->names.end() ? nullptr : &it->second;
    }
};
inline void DecodeDeferred(const Shapes& source) noexcept {
    if(!source.late)return;
    auto& dst=*source.late;
    if(dst.ready.load(std::memory_order_acquire) || dst.retired.load(std::memory_order_acquire))return;
    try {
        struct Pending {
            const std::wstring* key;
            const PhysicalModel* model;
            std::size_t nv,ni;
        };
        std::vector<Pending> pending;
        for(const auto& entry:source.physical) {
            if(entry.second.empty() || source.names.count(entry.first))continue;
            std::size_t nv=0,ni=0;
            for(const auto& p:entry.second){nv+=p.vertices.size();ni+=p.indices.size();}
            pending.push_back({&entry.first,&entry.second,nv,ni});
        }
        // Prioritize small resources so a single archive burst cannot
        // consume the model allowance for an entire city.
        std::stable_sort(pending.begin(),pending.end(),[](const Pending& a,const Pending& b) {
            return a.nv*6+a.ni<b.nv*6+b.ni;
        });
        for(const auto& item:pending) {
            if(dst.retired.load(std::memory_order_acquire))return;
            if(item.nv>dst.roomVertices-dst.vertices || item.ni>dst.roomIndices-dst.indices ||
               item.model->size()>dst.roomPieces-dst.pieces || source.names.size()+dst.names.size()>=kResources) {
                ++dst.limited;continue;
            }
            dst.vertices+=item.nv;dst.indices+=item.ni;dst.pieces+=item.model->size();
            FineFaces fine;
            Surface model;
            for(const auto& part:*item.model)
                if(!model.Add(part.vertices,part.indices.data(),part.indices.size(),part.strip,&fine)) {
                    model.invalid=true;break;
                }
            model.Finish(&fine);
            if(model.invalid || model.faces.empty()){++dst.rejected;continue;}
            dst.names.emplace(*item.key,std::move(model));
        }
    } catch(...) {++dst.rejected;}
    // No partially built map is visible. A late completion can touch
    // only the old archive, never the new mission's name index.
    dst.ready.store(true,std::memory_order_release);
}
// Only read the already validated segment. Keeping the unfinished prefix
// in key lets the next page start exactly where the previous one ended.
inline bool NameSegment(const wchar_t* source,wchar_t (&key)[128],unsigned first,unsigned end) noexcept {
    unsigned n=first;
    for(;n<end && source[n];++n) {
        const auto c=source[n];
        key[n]=(c>=L'A' && c<=L'Z') ? static_cast<wchar_t>(c+32) : c;
    }
    if(n==end)return false;
    key[n]=0;
    if(n>4 && !std::memcmp(key+n-4,L".mdb",4*sizeof(wchar_t)))key[n-4]=0;
    return n!=0;
}
inline bool NormalizeName(const wchar_t* source,wchar_t (&key)[128]) noexcept {
    return source && NameSegment(source,key,0,128);
}
// The page size used by edf::Readable on Windows x64. A name shorter
// than 128 code units never needs a permission on the page after its NUL.
template<class Read>
inline bool ReadName(const wchar_t* source,wchar_t (&key)[128],Read read) noexcept {
    constexpr std::size_t page=4096;
    static_assert(sizeof(key)<page && page%sizeof(wchar_t)==0);
    const auto at=reinterpret_cast<std::uintptr_t>(source);
    if(!source || at%alignof(wchar_t))return false;
    const auto room=page-(at&(page-1));
    if(room>=sizeof(key))return read(source,sizeof(key)) && NameSegment(source,key,0,128);
    if(!read(source,room))return false;
    const auto split=static_cast<unsigned>(room/sizeof(wchar_t));
    if(NameSegment(source,key,0,split))return true;
    if(!key[0])return false; // empty name
    return read(source+split,sizeof(key)-room) && NameSegment(source,key,split,128);
}
// Immutable load-time cache. An unavailable model, a missing map or an
// ownership mismatch leaves only the conservative DSTR representation.
std::shared_ptr<const Shapes> BuildingMeshes(std::uint64_t stamp) noexcept;
bool ListName(const wchar_t* source,wchar_t (&key)[128]) noexcept;
}

#include "gpufx_world_stream.h"
