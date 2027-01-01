#define NOMINMAX
#include "airframe_shape.h"
#include "airframe_shape_logic.h"
#include "config.h"
#include "edf_layout.h"
#include "memory.h"
#include "netprobe.h"
#include "plugin_log.h"
#include "terrain_destruct_logic.h"
#include "voxel_havok_shape.h"

#include <cstring>
#include <utility>

namespace crew::airframe {
namespace {
namespace hk=terraindig::hk;
namespace havok=voxel::havok;
using Byte=unsigned char;
using Measure=void(__fastcall*)(const void*,const void*,float*);
constexpr std::size_t kTable=0x20F1930; // type dispatch as in body_box.cpp
constexpr std::size_t kCacheLimit=64;
constexpr int kMaxCells=48*64; // largest generated grid in pylib/aircraft_collision.py

bool ready=false;
struct Entry {
    Identity source;
    void* result; // one owned reference or a recorded decision to keep the original
};
std::vector<Entry> cache;
bool reportedFull=false;
// Constructors are infrequent. A reset must not release an entry between
// its identity check and the caller acquiring its own reference.
SRWLOCK lifetime=SRWLOCK_INIT;
struct Guard {
    Guard() noexcept {AcquireSRWLockExclusive(&lifetime);}
    ~Guard() {ReleaseSRWLockExclusive(&lifetime);}
    Guard(const Guard&)=delete;
    Guard& operator=(const Guard&)=delete;
};

bool MeasureBox(const Byte* table,const Byte* shape,const hk::Pose& pose,Box& box) noexcept {
    if(!shape || pose.scaled || !Readable(shape,hk::kShapeDispatch+1))return false;
    const auto slot=static_cast<std::size_t>(shape[hk::kShapeType])*0x100+0x18;
    if(!Readable(table+slot,sizeof(Measure)))return false;
    const auto measure=At<Measure>(table,slot);
    if(!measure)return false;
    alignas(16) float matrix[16]{},extents[8]{};
    std::memcpy(matrix,pose.r,sizeof(pose.r));
    std::memcpy(matrix+12,pose.t,sizeof(pose.t));
    matrix[15]=1.f;
    for(float v:matrix)if(!std::isfinite(v))return false;
    measure(shape,matrix,extents);
    for(unsigned i=0;i<3;++i) {
        box.low[i]=extents[i];
        box.high[i]=extents[i+4];
    }
    return Valid(box);
}

struct Source {
    Identity key;
    const Byte* instances;
    const Byte* table;
};

// The dispatch table is populated after the plugin starts. Borrow it
// only while inspecting this constructor's live ragdoll.
bool CanRead(const void* address,std::size_t count) noexcept {
    return Readable(address,count);
}

bool Inspect(const Byte* shape,Source& source) noexcept {
    __try {
        source.table=At<const Byte*>(image,kTable);
        source.key.shape=shape;
        unsigned bits=0;
        return source.table && hk::Instances(shape,CanRead,&source.instances,&source.key.children,&bits) &&
               source.key.children<=kMaxCells && MeasureBox(source.table,shape,{},source.key.bounds);
    } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
}

// Plugin-generated compounds have a single level. Invalid or partial
// trees must never silently remove collision areas from the cover.
bool ReadCells(const Source& source,Box* cells) noexcept {
    __try {
        for(int i=0;i<source.key.children;++i) {
            const auto* instance=source.instances+static_cast<std::size_t>(i)*hk::kInstanceSize;
            const auto flags=hk::Rd<std::uint16_t>(instance,hk::kInstanceFlags);
            if(!(flags&hk::kInstanceEnabled) || (flags&(hk::kInstanceScaled|hk::kInstanceFree)))return false;
            const auto* part=hk::Child(instance);
            if(!part || !Readable(part,hk::kShapeDispatch+1) || part[hk::kShapeType]>=hk::kTypeCompound ||
               part[hk::kShapeDispatch]==hk::kDispatchComposite)return false;
            if(!MeasureBox(source.table,part,hk::Compose({},instance),cells[i]))return false;
        }
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
}

void* Build(const Source& source) {
    const auto& id=source.key;
    if(id.children<=static_cast<int>(kMaxBoxes) || !Fits(id.bounds))return nullptr;
    std::vector<Box> parts(static_cast<std::size_t>(id.children));
    if(!ReadCells(source,parts.data())) {
        Log("AIRFRAME coarse refused: unsupported compound %p",id.shape);
        return nullptr;
    }
    double before=0,after=0;
    for(auto& b:parts)before+=Volume(b);
    auto cover=Cover(std::move(parts));
    if(cover.empty())return nullptr;
    std::vector<voxel::Block> blocks(cover.size());
    for(std::size_t i=0;i<cover.size();++i) {
        const auto& b=cover[i];
        after+=Volume(b);
        for(unsigned a=0;a<3;++a) {
            blocks[i].low[a]=b.low[a];
            blocks[i].high[a]=b.high[a];
        }
    }
    static havok::Shapes shapes;
    const char* reason=nullptr;
    void* result=shapes.Make(blocks,&reason);
    if(!result) {
        Log("AIRFRAME coarse refused: %s",reason?reason:"native shape allocation");
        return nullptr;
    }
    Source created{};
    if(!Inspect(static_cast<const Byte*>(result),created) || created.key.children!=static_cast<int>(cover.size()) ||
       !WithinBounds(id.bounds,created.key.bounds)) {
        havok::Release(result);
        Log("AIRFRAME coarse refused: rebuilt bounds or part count");
        return nullptr;
    }
    const Box& b=id.bounds;
    Log("AIRFRAME coarse shape=%p boxes=%d->%zu span=%.1f,%.1f,%.1f volume=%.2fx",id.shape,id.children,cover.size(),
        b.high[0]-b.low[0],b.high[1]-b.low[1],b.high[2]-b.low[2],before>0 ? after/before : 0.);
    return result;
}

void* Retain(void* shape) noexcept {
    if(shape)havok::AddRef(shape);
    return shape;
}
} // namespace

bool Install() noexcept {
    ready=havok::ShapesMatch();
    return ready;
}

void* CoarseFor(void* fine) noexcept {
    if(!ready || !fine)return nullptr;
    const auto& cfg=Cfg();
    if(!cfg.airframeCoarseShape || !cfg.enabled || !ConfirmedOfflineSession())return nullptr;
    Guard lock;
    Source source{};
    if(!Inspect(static_cast<const Byte*>(fine),source))return nullptr;
    for(const auto& entry:cache)if(entry.source.Same(source.key))return Retain(entry.result);
    if(cache.size()>=kCacheLimit) {
        if(!reportedFull)Log("AIRFRAME coarse refused: shape cache full");
        reportedFull=true;
        return nullptr;
    }
    try {
        // Never own a borrowed stock pointer. Allocate the cache entry
        // before creating the native compound, so no push can leak it.
        cache.push_back({source.key,nullptr});
        cache.back().result=Build(source);
        return Retain(cache.back().result);
    } catch(...) {
        Log("AIRFRAME coarse refused: scratch allocation");
        return nullptr;
    }
}

static void DropCache() noexcept {
    for(const auto& entry:cache)havok::Release(entry.result);
    cache.clear();
    reportedFull=false;
}

void Reset() noexcept {
    Guard lock;
    DropCache();
}

void SceneOver() noexcept {
    Guard lock;
    DropCache();
    std::vector<Entry>().swap(cache);
}
} // namespace crew::airframe
