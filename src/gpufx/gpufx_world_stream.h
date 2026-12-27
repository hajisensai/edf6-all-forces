// Companions to the map's static, immutable mesh cache. One source per
// streaming pack, built on its existing open thread and owned by the pack.
// No native pointers escape the synchronous Open + Warm pair.
#pragma once
#include "gpufx_world_mesh.h"
#include <atomic>
#include <set>
#include <unordered_map>

namespace crew::gpufx::worldgeo {
struct StreamNames {
    std::set<std::wstring,std::less<>> expected;
    bool render=false;
    bool Want(const wchar_t* name) {
        wchar_t key[128]{};
        if(!NormalizeName(name,key))return false;
        expected.emplace(key);return true;
    }
};

// Keep the exact wall and collision aperture data. Ground skirts belong
// to no pressure zone, and are not storey geometry. Only the base slab's
// lowest plane may extend down to a verified separate skirt. All other
// bounds still have to pass the usual Fits test.
inline auto MeshEnvelope(const Shapes& shapes,const wchar_t* key,const PartFrame& transform,
                         const buildingdata::Part& expected) noexcept {
    auto p=expected;
    if(!shapes.skirts.empty() && std::fabs(p.lo[1])<=kTolerance &&
       std::fabs(transform.local.y)<=kTolerance && std::fabs(transform.attitude.w)>.99999f) {
        const auto it=shapes.skirts.find(key);
        if(it!=shapes.skirts.end())p.lo[1]=it->second;
    }
    return p;
}
inline float SkirtDepth(const wchar_t* key,const PhysicalModel& model) noexcept {
    const auto n=std::wcslen(key);
    if(n<4 || std::wcscmp(key+n-3,L"_s0"))return 0.f;
    float y=0.f;
    bool above=false;
    for(const auto& part:model) {
        float lo=1.e6f,hi=-1.e6f;
        for(const auto& v:part.vertices){lo=(std::min)(lo,v.y);hi=(std::max)(hi,v.y);}
        if(lo>=-kTolerance){above|=hi>kTolerance;continue;}
        if(lo< -40.f-kTolerance || std::fabs(hi)>kTolerance)return 0.f;
        y=(std::min)(y,lo);
    }
    return above ? y : 0.f;
}

class StreamCapture;
inline thread_local StreamCapture* streamedLoad=nullptr;
class StreamCapture {
    struct Draft {
        PhysicalModel pieces;
        std::size_t vertices=0,indices=0;
        bool bad=false;
    };
    // One bounded staging area per archive and one aggregate reservation
    // for all concurrent stream-loads and their retained snapshots.
    static constexpr std::size_t kWork=24u<<20,kAll=128u<<20;
    static inline std::atomic<std::size_t> booked{0};
    struct Storage {
        std::size_t bytes=0;
        Shapes shapes;
        ~Storage() {booked.fetch_sub(bytes,std::memory_order_relaxed);}
        bool Add(std::size_t n) noexcept {
            if(n>kWork-bytes)return false;
            if(booked.fetch_add(n,std::memory_order_relaxed)>kAll-n) {
                booked.fetch_sub(n,std::memory_order_relaxed);return false;
            }
            bytes+=n;return true;
        }
        void Drop(std::size_t n) noexcept {bytes-=n;booked.fetch_sub(n,std::memory_order_relaxed);}
    };
    std::shared_ptr<Storage> store_;
    const StreamNames* filter_;
    StreamCapture* prior_;
    std::unordered_map<const void*,Draft> staged_;
    std::size_t held_=0,meshes_=0;
    bool stopped_=false;
    struct Missing {const std::wstring* key=nullptr;const char* reason=nullptr;};
    Missing losses_[8]{};
    unsigned errors_=0;
    void Note(const wchar_t* key,const char* reason) noexcept {
        if(errors_>=8 || !filter_)return;
        const auto it=filter_->expected.find(key);
        if(it!=filter_->expected.end())losses_[errors_++]={&*it,reason};
    }
    void Reject(const void* res) noexcept {
        // If even one mesh is absent, never inspect a partial wall.
        if(!Reading() || !res)return;
        try {
            if(staged_.size()>=16384 && !staged_.count(res)){stopped_=true;return;}
            auto& item=staged_[res];item.bad=true;item.pieces.clear();
        } catch(...) {stopped_=true;}
    }
public:
    unsigned ignored=0,rejected=0;
    unsigned failedBuild=0,badHeader=0,badName=0,nullHolder=0,noDraft=0,dropped=0,unbound=0,ambiguous=0;
    void FailedBuild(const void* res) noexcept {++failedBuild;Reject(res);}
    void FailedHeader(const void* res) noexcept {++badHeader;Reject(res);}
    const char* MissingWhy(const std::wstring& key) const noexcept {
        for(unsigned i=0;i<errors_;++i)if(*losses_[i].key==key)return losses_[i].reason;
        return "unpaired";
    }
    explicit StreamCapture(const StreamNames* filter) noexcept : filter_(filter),prior_(streamedLoad) {
        streamedLoad=this; // also isolates a non-building pack from the static city capture
        if(filter_ && !filter_->expected.empty()) {
            try {store_=std::make_shared<Storage>();}
            catch(...){stopped_=true;}
        }
    }
    ~StreamCapture(){streamedLoad=prior_;}
    StreamCapture(const StreamCapture&)=delete;
    StreamCapture& operator=(const StreamCapture&)=delete;
    bool Reading() const noexcept {return store_ && !stopped_;}
    template<class Copy>
    void Mesh(const void* res,std::size_t nv,std::size_t ni,bool rigid,Copy copy) noexcept {
        if(!Reading() || !res)return;
        try {
            if(staged_.size()>=16384 && !staged_.count(res)){stopped_=true;++rejected;return;}
            auto& d=staged_[res];
            if(d.bad)return;
            const std::size_t payload=nv*sizeof(Vec3)+ni*sizeof(std::uint16_t)+2*sizeof(IndexedPiece);
            if(!rigid || !nv || ni<3 || nv>kResourceVertices-d.vertices || ni>kResourceIndices-d.indices ||
               ++meshes_>kStageMeshes || !store_->Add(payload)){d.bad=true;++rejected;return;}
            d.vertices+=nv;d.indices+=ni;
            IndexedPiece piece;
            if(!copy(piece) || piece.vertices.size()!=nv || piece.indices.size()!=ni){d.bad=true;++rejected;return;}
            d.pieces.push_back(std::move(piece));
        } catch(...) {stopped_=true;++rejected;}
    }
    void Gone(const void* res) noexcept {if(staged_.erase(res))++dropped;}
    void Hold(const void* res,const wchar_t* key) noexcept {
        if(!Reading() || !res || !key)return;
        try {
            auto it=staged_.find(res);
            if(it==staged_.end()){++noDraft;Note(key,"no_draft");return;}
            auto item=std::move(it->second);
            staged_.erase(it);
            if(!filter_->expected.count(key)){++ignored;return;}
            if(item.bad || item.pieces.empty()){Note(key,"incomplete");return;}
            auto& shapes=store_->shapes;
            if(shapes.physical.count(key)) {
                // Two owners in one pack: neither may define a through-hole.
                shapes.physical[key].clear();shapes.names.erase(key);shapes.skirts.erase(key);
                ++rejected;++ambiguous;Note(key,"ambiguous");return;
            }
            Surface skin;
            if(filter_->render) {
                for(const auto& p:item.pieces)
                    if(!skin.Add(p.vertices,p.indices.data(),p.indices.size(),p.strip)){++rejected;Note(key,"invalid");return;}
                skin.Finish();
            }
            const float depth=SkirtDepth(key,item.pieces);
            std::size_t extra=512+std::wcslen(key)*6;
            if(filter_->render)extra+=sizeof(Facet)*skin.faces.capacity();
            if(!store_->Add(extra)){++rejected;Note(key,"capacity");return;}
            held_+=extra+item.vertices*sizeof(Vec3)+item.indices*sizeof(std::uint16_t)+item.pieces.size()*2*sizeof(IndexedPiece);
            if(depth<0.f)shapes.skirts.emplace(key,depth);
            if(!skin.faces.empty())shapes.names.emplace(key,std::move(skin));
            shapes.physical.emplace(key,std::move(item.pieces));
        } catch(...) {stopped_=true;++rejected;}
    }
    std::shared_ptr<const Shapes> Finish() noexcept {
        if(!store_)return {};
        unbound=static_cast<unsigned>(staged_.size());
        staged_.clear();
        if(store_->bytes>held_)store_->Drop(store_->bytes-held_);
        stopped_=true;
        return std::shared_ptr<const Shapes>(store_,&store_->shapes);
    }
    std::size_t Retained() const noexcept {return held_;}
    static std::size_t Total() noexcept {return booked.load(std::memory_order_relaxed);}
};
} // namespace crew::gpufx::worldgeo
