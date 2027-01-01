// Same-adapter DX11 / DX12 bridge. Public calls are render-thread only.
// The cold worker owns only an adapter and private D3D12 resources.
#pragma once
#include <atomic>
#include "gpufx_rays_observation.h"
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>
struct ID3D11DeviceContext;
struct ID3D11RenderTargetView;
struct ID3D11ShaderResourceView;
struct ID3D12Resource;
struct ID3D12Fence;

namespace crew::gpufx::rays {
// The CRT destroys the global renderer under the loader lock on both process
// exit and forced DLL unload. Keep this inline for the non-DXR plugin builds.
inline std::atomic<bool> moduleDetaching{false};
inline void BeginDetach() noexcept {moduleDetaching.store(true,std::memory_order_release);}

// Device references outside Renderer (including the stock capture rings) must
// never enter a driver from CRT teardown under the loader lock. Only static
// owners use this storage. Their contents still reset normally on the render
// thread on device changes, and ordinary destruction runs outside detach.
template<class T> union RenderStorage {
    T value;
    RenderStorage() : value{} {}
    RenderStorage(const RenderStorage&)=delete;
    RenderStorage& operator=(const RenderStorage&)=delete;
    ~RenderStorage() noexcept {
        if(!moduleDetaching.load(std::memory_order_acquire))value.~T();
    }
};

constexpr unsigned kWidth=640,kHeight=360,kCellsX=160,kCellsY=90;
constexpr unsigned kVisibleTriangles=2*kCellsX*kCellsY,kMaxExtra=32768;
struct Triangle {
    float a[3],b[3],c[3];
    float albedo[3]; // linear diffuse reflectance of offscreen geometry
};
static_assert(sizeof(Triangle)==48);
struct StaticLayer;
// Keep the original triangle span consumable by the survey and terrain
// generators. A snapshot may also own immutable object-space BLAS pages.
struct Scene final:std::vector<Triangle> {
    using std::vector<Triangle>::vector;
    std::shared_ptr<const StaticLayer> layer;
    OwnerMask suppressed; // provisional handoff: owners omitted by the new survey
    // Different terrain snapshots may share exactly the same model
    // pages. Fence completion belongs to the publication, not the pages.
    struct Receipt {
        mutable std::atomic<unsigned> count{0};
        Receipt()=default;
        Receipt(const Receipt&) noexcept {}
        Receipt& operator=(const Receipt&) noexcept {count.store(0,std::memory_order_relaxed);return *this;}
    } confirmed,extendedConfirmed,extendedSlots,extendedBytes,extendedStatus;
    Receipt bankCount,treeEntries,placedExtra,invalidExtra,pageWrites,submissions;
};
using Snapshot=std::shared_ptr<const Scene>;
// Local-space oriented bounds from the active skeleton. One immutable
// unit BLAS supports every bone and every frame. Neither native handles
// nor game addresses cross to the render thread.
// Preserve the entire original ranking. At most one extra instance is
// needed for each otherwise absent root. Only actual instances are built.
constexpr unsigned kRankedInstances=1024,kSupplementSlots=96;
constexpr unsigned kBaseInstances=kRankedInstances+kSupplementSlots;
constexpr unsigned kMaxInstances=8192; // one possible instance per inspected bone
struct Actor {
    float axis[3][3]{};             // three half axes in local world space
    float centre[3]{};
    unsigned material=0;
};
struct ActorBatch final:std::vector<Actor> {
    using std::vector<Actor>::vector;
    unsigned priority=0,requested=0;
    Scene::Receipt confirmed;
};
using ActorSnapshot=std::shared_ptr<const ActorBatch>;
struct ActorCoverage {
    std::uint64_t requested=0,submitted=0,completed=0,extra=0,extraCompleted=0,lost=0;
    std::uint64_t expanded=0,limited=0,grownSlots=0,allocationFailures=0,extraUploadBytes=0;
    unsigned peak=0,capacity=0;
};
inline void InstanceTransform(const Actor& actor,const float* view,float (&rows)[3][4]) noexcept {
    for(unsigned row=0;row<3;++row)for(unsigned col=0;col<4;++col) {
        const float* a=col==3 ? actor.centre : actor.axis[col];
        rows[row][col]=a[0]*view[row]+a[1]*view[row+4]+a[2]*view[row+8]+(col==3 ? view[row+12] : 0.f);
    }
}
struct Camera {
    float projection[4]{}; // p11, p22, p31, p32 (including jitter)
    float light[4]{};      // direction towards sun in view space and strength
    float up[4]{};         // world up in view space, sign of forward Z
    float environment[4]{}; // linear sky, wetness
    float view[16]{};      // row vectors; additional triangles are in local world space
    float flash[4][8]{};   // blast energy (position in view space)
    unsigned additional=0,bounces=0,width=kWidth,height=kHeight;
    // CPU-only history metadata beyond the 272-byte shader payload.
    float originDelta[3]{},time=0;
};
static_assert(sizeof(Camera)==288);
// One terminal reason per attempted view. Preserve the exact temporal
// cutoff, capture ordering and bitwise floating-origin compatibility.
enum class Composition : unsigned {
    unavailable,startup,busy,prepareFailed,noInput,rejected,noHistory,clockReversed,
    expired,originChanged,mapFailed,composed,count
};
inline Composition ReviewHistory(bool queued,const Camera* history,const Camera& camera) noexcept {
    if(!queued)return Composition::rejected;
    if(!history)return Composition::noHistory;
    if(!(history->time<=camera.time))return Composition::clockReversed;
    if(!(camera.time-history->time<.18f))return Composition::expired;
    if(std::memcmp(camera.originDelta,history->originDelta,sizeof(camera.originDelta)))return Composition::originChanged;
    return Composition::composed;
}
struct PageInfo {
    unsigned planned=0,active=0,instances=0,triangles=0,built=0,unique=0;
    std::uint64_t allocated=0;
    unsigned addedPages=0,addedInstances=0,addedTriangles=0,addedBuilds=0,extraBytes=0;
};
struct StartupInfo {
    const char* stage="idle";
    unsigned started=0,retired=0,cancelled=0,compiled=0,reused=0;
};
class Bridge {
public:
    Bridge() noexcept;
    ~Bridge() noexcept;
    Bridge(const Bridge&)=delete;
    Bridge& operator=(const Bridge&)=delete;
    // Prepare returns the RTV for the packed linear scene (rgb, positive
    // camera depth; 0 at clear depth). Unbind it before Trace. First use
    // starts a background build. While pending, returns null without
    // blocking, Failure() is null and Error() is S_FALSE.
    ID3D11RenderTargetView* Prepare(ID3D11DeviceContext* context) noexcept;
    // The exact input resource for the current successful Prepare. Borrowed
    // until Trace, a new Prepare, or Reset. Does not poll or advance a slot.
    ID3D12Resource* PreparedTarget() const noexcept;
    StartupInfo Startup() const noexcept;
    PageInfo Pages() const noexcept;
    ActorCoverage Coverage() const noexcept;
    bool SharesPipelines(const Bridge& other) const noexcept;
    void CancelStartup() noexcept;
    void RetireScene(bool changed) noexcept;
    // GPU synchronization only. A busy command ring skips this frame.
    bool Trace(const Camera& camera,const Triangle* triangles,bool asynchronous=false,
               const Actor* actors=nullptr,unsigned count=0,const Snapshot& snapshot={},
               const ActorSnapshot& actorSnapshot={}) noexcept;
    // The latest completed result in async mode. Reproject it using this
    // exact camera; never reuse the current camera's depth convention.
    const Camera* History() const noexcept;
    unsigned Age() const noexcept;
    bool WorldRebuilt() const noexcept;
    ID3D11ShaderResourceView* Result() const noexcept;
    ID3D11ShaderResourceView* Input() const noexcept;
    const char* Failure() const noexcept;
    long Error() const noexcept;
    void Reset() noexcept;
#ifdef EDF6_RAYS_TEST
    // After the first real submission drains, substitute a CPU-controlled
    // completion fence and device-removal indication for lifetime tests.
    bool InjectRetirement(ID3D12Fence** control,bool unsignalled,const bool* removed) noexcept;
#endif
private:
    struct Impl;
    struct Pending;
    std::unique_ptr<Impl> state_;
    std::unique_ptr<Pending> pending_;
};
}
