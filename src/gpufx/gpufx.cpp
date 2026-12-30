#include "gpufx.h"
#include "gpufx_post12.h"
#include "gpufx_layer12.h"
#include "gpufx_ao12.h"
#include "../render_coverage.h"
#include "gpufx_lighting12.h"
#include "gpufx_compute12.h"
#include "gpufx_sky12.h"
#include "gpufx_leaf12.h"
#include "gpufx_plant12_game.h"
#include "gpufx_marks12.h"
#include "gpufx_retire12.h"
#include "gpufx_cluster12.h"
#include "gpufx_decal12.h"
#include "gpufx_fxaa12.h"
#include "../netprobe.h"
#include "gpufx_field12_game.h"
#include "gpufx_mesh12_game.h"
#include "gpufx_field_color12_batch.h"
#include "gpufx_ui12_game.h"
#include "../wind_runtime.h"
#include "../map_wind_runtime.h"
#include "atmosphere.h"
#include "gpufx_water.h"
#include "history_transition.h"
#include "../damagestats.h"
#include "weather_sync.h"
#include "gpufx_contacts.h"
#include "../continuous_laser.h"
#include "../continuous_laser_logic.h"
#include "gpufx_air.h"
#include "gpufx_foliage.h"
#include "gpufx_windsock.h"
#include "../combined_arms.h"
#include "gpufx_world_geometry.h"
#include "gpufx_batch.h"
#include "gpufx_efs.h"
#include "gpufx_efs_pool.h"
#include "gpufx_glow.h"
#include "gpufx_wake.h"
#include "gpufx_gpu.h"
#include "../mech_worm.h"
#include "gpufx_gpusim.h"
#include "gpufx_heat.h"
#include "gpufx_jetwash.h"
#include "gpufx_layers.h"
#include "gpufx_lights.h"
#include "gpufx_blastmodel.h"
#include "gpufx_shapes.h"
#include "../wing_energy.h"
#include "gpufx_shockring.h"
#include "gpufx_shot.h"
#include "gpufx_sim.h"
#include "gpufx_world.h"
#include "../firstperson.h"
#include "../hud.h"
#include "../gun_punch_weapon.h"
#include "../heli.h"
#include "../edf_layout.h"
#include "../config.h"
#include "../plugin_log.h"
#include "../lazy_rows.h"
#include "../scene.h"
#include "../sightzoom_api.h"
#include "../stores.h"
#include "../terrain_destruct.h"
#include "../infantryscope.h"
#include "../support_call.h"
#include "../memory.h"
#include "../origin_shift.h"
#include "../vhud.h"
#include "../view.h"
#include "../cannon_fx.h"
#include "edf/memory.h"
#include "edf/step_objects.h"
#include "edf/patch.h"
#include <d3d11.h>
#include "gpufx_efs_d3d.h"
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <future>
#include <vector>

namespace crew::gpufx {
namespace {
using Microsoft::WRL::ComPtr;

// ---- the stock ParticleRender's draw (docs/re/gpufx-re.md) ----
// Slot 1 of vtable 0x17A8F70: void Draw(obj, nativeCtx, pass, view); draws only passes 2 / 5 with obj+0x200 != 0.
constexpr unsigned kParticleDrawSlot=0x17A8F78,kParticleDraw=0x302420;
constexpr unsigned char kParticleDrawCode[]={0x48,0x89,0x5C,0x24,0x18,0x57,0x48,0x81,0xEC,0x90,0x00,0x00,0x00,0x48,0x8B,0xFA,
    0x48,0x8B,0xD9,0x41,0x83,0xF8,0x02,0x74,0x0A,0x41,0x83,0xF8,0x05,0x0F,0x85,0x96,0x01,0x00,0x00,0x48,0x83,0xB9,0x00,0x02,
    0x00,0x00,0x00};
// The particle core's fields (ParticleRender embeds its core at +0x70; the 0x3027B0 draw takes a bare core): blend
// +0x14 (0 opaque, 1 alpha, 2 additive, 3 custom), lit +0x110 (nonzero: the lit draw 0x1154F70; its set by the byte
// +0x120: 0 the effect 0xA40 with VS 0x196F5C0 / PS 0x196BA60, else 0xC08 with VS 0x19848A0 / PS 0x19839A0; the
// normal's weights +0x114 / +0x118 / +0x11C), frames +0x168,
// live +0x190, snapshot +0x1A8 / count +0x1B8, texture holder +0x1C0 (its +0x10, the core's +0x1D0, holds the bound SRV's
// holder: the SRV at that pointer's +0x10).
constexpr std::size_t kCoreInRender=0x70;
constexpr std::size_t kBlend=0x14,kLit=0x110,kLitWeights=0x114,kLitSet=0x120,kFrames=0x168,kLive=0x190,kSnapshot=0x1A8,kSnapshotCount=0x1B8,
    kTexture=0x1C0,kTextureB=0x1D0,kCoreSize=0x200,kRenderWorld=0x2B0;
constexpr std::size_t kEntry=0x40;   // a render snapshot entry: pos vec4, rgba, normal, rot +0x30, size +0x34, frame byte +0x38
// The embedded core's own draw: void Draw(core, nativeCtx, const float world[16]) (MuzzleSmoke01, SmokeCandle, flame,
// plasma, ClaySplash ...: 21 callers, several tail jumps, each filtering the pass itself). 19-byte prologue, no relative
// instruction: mov r11,rsp; mov [r11+18],rbx; mov [r11+20],rsi; push rdi; sub rsp,90.
constexpr unsigned kCoreDraw=0x3027B0;
constexpr unsigned char kCoreDrawCode[]={0x4C,0x8B,0xDC,0x49,0x89,0x5B,0x18,0x49,0x89,0x73,0x20,0x57,0x48,0x81,0xEC,0x90,0x00,
    0x00,0x00};
using CoreDrawFn=void(__fastcall*)(void*,void*,const float*);
CoreDrawFn coreDrawNext=nullptr;

// The renderer's light block (probe dump): *(EDF+0x20B2958) + 0xB00 .. 0xC40.
constexpr unsigned kRendererPtr=0x20B2958;
using DrawFn=void(__fastcall*)(void*,void*,int,const void*);

// ---- game thread ----
// Our particles live on the GPU (gpufx_gpusim.h SlotPool here, gpufx_compute.h there): 65536 slots. The effects
// (shots, blasts, collapses, jet wash) thin out past kEffectsBudget (LayerLod), so the world's clouds keep theirs.
constexpr int kEffectsBudget=49152;
// On the heap, made by the first tick: a static pool would grow the image's .data past the guard
// (tests/plugin_image_size_guard).
std::unique_ptr<SlotPool<kGpuParticles>> pool;
std::atomic<unsigned> poolDropped{0};   // the render thread's probe line reads this, never the pool
Rng testRng{0x6F5EED01u};
int deskFixed=-1,deskPuff=-1;
bool anchored=false;
float anchor[3]{},right[3]{},anchorFrom[3]{},ground=0.0f;   // anchorFrom: the player where the anchor was placed
ULONGLONG lastMs=0;
float spawnDebt=0.0f;
ULONGLONG ticked=~ULONGLONG(0);
std::vector<SpawnRecord> recordStaging;   // this tick's records (reserved for every slot: no allocation after)
Disturber airStaging[kMostDisturbers];
sock::Bank socks,publishedSocks;
// Body wakes are visual only. Reuse the immutable shapes across catch-up
// steps of a presentation frame. Shock waves and particle time still run
// on every step. No native pointers cross a frame in this cache.
Disturber bodyWakes[kMostDisturbers];
const void* wakeOwners[kMostDisturbers]{}; // identity only, never followed
SRWLOCK windLock=SRWLOCK_INIT;
AirReading deliveredAir{};
std::uint64_t wakePeriod=0;
int wakeCount=0;
float contactElapsed=0.f;
// The blasts' shock waves (gpufx_disturb.h MakeBlast), kept while their air lives.
constexpr int kMostBlastAir=32;
struct BlastAir { Disturber d;bool live; };
BlastAir blastAir[kMostBlastAir]{};
int blastAirNext=0;
// The blasts heard since the last GatherAir (QueueBlast, any thread; under eventLock).
BlastEvent airBlastQueue[kMostBlastAir];
int airBlastQueued=0;
// The heat haze's sources (GpuFxQueueHeatHaze, GpuFxQueueJetWash; any thread, under eventLock) and this tick's nearest.
heat::Table heatTable;
heat::Prim heatStaging[heat::kMostSources]{};
heat::Prim publishedHeat[heat::kMostSources]{};   // under publishLock
int publishedHeatCount=0;
// The sample guns' blast rings and hot puffs (gpufx_shot.h; Fire from SpawnLayers, under eventLock) and this tick's.
shot::Table shockTable;
shot::Prim shockStaging[shot::kMostPrims]{};
shot::Prim publishedShock[shot::kMostPrims]{};   // under publishLock
int publishedShockCount=0;

// The published frame: the game thread swaps a full vector in, the render thread copies it out.
SRWLOCK publishLock=SRWLOCK_INIT;
// The GPU particles' frame: the records not yet taken by the render thread (merged per slot), the descs, the clock,
// the wind, the slots in use and this tick's air.
std::unique_ptr<RecordBacklog> publishedRecords;
float publishedMoved[3]{};   // every move of the local origin, summed (SimFrame::moved)
std::vector<GpuDesc> publishedDescs;
unsigned publishedDescVersion=~0u;
heatfield::Sources publishedSources{};
float publishedEye[3]{};
float wetGround=0.f;
float publishedNow=0.0f,publishedWind[3]{};
int publishedHighWater=0,publishedLive=0;
std::vector<Disturber> publishedAir;
// The fill budget (gpufx_gpusim.h CapFromHistogram, on the GPU): ours covers at most this many pixels a view (about 6
// screens at 4K, 24 at 1080p); past it the biggest puffs are thinned to a stable subset drawn with its opacity raised.
constexpr float kFillPixels=50.0e6f;
// The rounds' halos (gpufx_glow.h), published with the smoke, drawn under their own fill budget (about one 4K screen).
std::vector<Instance> publishedGlow;
std::vector<std::uint32_t> publishedGlowIds;
constexpr float kGlowFillPixels=8.0e6f;
std::atomic<bool> optEnabled{false},optProbe{false},optLayers{false},optLights{false},optEfs{false},optTrails{false},optAir{false},optWorld{false},optHeat{false},optPunch{false};
std::atomic<int> optRayMode{0};
std::atomic<bool> optNativeCloud{false},optNativeScars{false},optNativeRayPack{false},optNativeAir{false};
float publishedWetness=0;
std::atomic<int> optTest{0};   // GpuFxTest: 1 the test cards, 2 the cards and the stress (the ultimate strike, three times)
bool layersInstalled=false;   // Install: the Explosion hook and its particles' branches (game thread reads after)
std::atomic<bool> optSenseHeat{false};
bool trailsInstalled=false;   // Install: the trail draws redirected and their slots hooked
std::atomic<int> optNative{0};   // 0 stock, 1 ours, 2 the screen split (stock left, ours right)
std::atomic<bool> optLitA{false};   // GpuFxLitA: the lit set 0xA40 taken over too (off: it stays stock, docs/re/gpufx-re.md)
std::atomic<bool> anchorReady{false};
float anchorShared[3]{};   // under publishLock

// ---- the flipbook (worker thread) ----
std::vector<std::uint8_t> flipPixels;
std::atomic<bool> flipReady{false};
DWORD WINAPI FlipbookThread(void*) {
    try {
        flipPixels.resize(static_cast<std::size_t>(kFlipSide)*kFlipSide*4);
        LARGE_INTEGER a,b,f;QueryPerformanceCounter(&a);
        GenerateSmokeFlipbook(flipPixels.data());
        QueryPerformanceCounter(&b);QueryPerformanceFrequency(&f);
        Log("GPUFX flipbook %dx%d (%d frames) made in %.0f ms, fnv %08X",kFlipSide,kFlipSide,kFlipFrames,
            static_cast<double>(b.QuadPart-a.QuadPart)*1000.0/static_cast<double>(f.QuadPart),Fnv(flipPixels.data(),flipPixels.size()));
        flipReady.store(true,std::memory_order_release);
    } catch(...) { Log("GPUFX flipbook: out of memory; our smoke stays off"); }
    return 0;
}

// ---- render thread ----
std::atomic<bool> installed{false},coverageOffline{false};
// Game-thread lifetime: the final mission tick must not re-arm a released scene.
bool sceneReleased=false;
Renderer renderer;
ComPtr<ID3D11DeviceContext> worldContext;
bool flipGiven=false;
const void* currentView=nullptr;
bool inWorld=false;
ComPtr<ID3D11Texture2D> observedDepth;
unsigned observedFormat=0;
ComPtr<ID3D11Texture2D> observedIds;    // the opaque pass's fifth target (g_viewXYZ_id, docs/voxel-render-re.md "The blast's mark")
unsigned observedIdsFormat=0;
// The GPU particles' frame as this thread has it: the records not yet applied (kept until a Draw ran them), the rest
// copied from the published frame each view.
std::unique_ptr<RecordBacklog> renderRecords;
std::vector<GpuDesc> renderDescs;
unsigned renderDescVersion=~0u;
std::vector<Disturber> renderAir;
SimFrame renderSim{};
float renderCloud[4]{};
float renderHaze[4]{},renderHazeColor[3]{};
heat::Prim renderHeat[heat::kMostSources]{};
int renderHeatCount=0;
shot::Prim renderShock[shot::kMostPrims]{};
int renderShockCount=0;
int renderLive=0;
bool simRefusedLogged=false;
std::vector<Instance> renderGlow;
std::vector<ShapePrim> renderShapes;   // the shapes (gpufx_shapes.h) published for this frame
std::vector<std::uint32_t> renderGlowIds;
std::vector<float> glowScratch;
unsigned lastTargetPixels=0;   // the last drawn view's viewport (the fill budget in screens)
// The stock cards taken over in this view: their instances and one batch per stock draw (in the stock order).
// The stock kinds (1..4) may draw up to 1 + Batch::kMore textures in one draw: an instance's slot in its `soft`.
struct NativeBatch {
    ComPtr<ID3D11ShaderResourceView> texture;
    Kind kind;int frames,grid,start,count,litSet;float litWeights[3];int geom=-1;
    ComPtr<ID3D11ShaderResourceView> more[Batch::kMore];int moreCount=0;
    int depthFunc=0;   // the trail kinds: the stock draw's compare (0 none, 1 LESS, 2 LESS_EQUAL); start / count in nativeTrail
};
std::vector<Instance> nativeInstances;
std::vector<TrailQuad> nativeTrail;   // the taken-over trail draws' quads (the trail kinds' records index these)
std::vector<NativeBatch> nativeBatches;
// The records coalesced (gpufx_batch.h): one draw per key in a run of additive records, the stock order kept elsewhere.
Coalescing<NativeBatch> coalescing;
Submission submission;
std::atomic<bool> optPackingStats{false};
std::vector<Instance> drawInstances;
std::vector<TrailQuad> drawTrail;
// One draw's state but for its textures.
bool SameLayout(const NativeBatch& a,const NativeBatch& b) noexcept {
    return a.kind==b.kind && a.geom==b.geom && a.frames==b.frames && a.grid==b.grid && a.depthFunc==b.depthFunc &&
           a.litSet==b.litSet && std::memcmp(a.litWeights,b.litWeights,sizeof(a.litWeights))==0;
}
bool SameBatch(const NativeBatch& a,const NativeBatch& b) noexcept {
    if(!SameLayout(a,b) || a.texture.Get()!=b.texture.Get() || a.moreCount!=b.moreCount)return false;
    for(int i=0;i<a.moreCount;++i)if(a.more[i].Get()!=b.more[i].Get())return false;
    return true;
}
bool StockKind(Kind k) noexcept { return k==Kind::nativeAlpha || k==Kind::nativeAdditive || k==Kind::nativeLitAlpha || k==Kind::nativeLitAdditive; }
// Additive colour with no depth write (ours draws them all depth-tested against a copy, never writing it): any order
// gives the same sum. The efs additive blend writes alpha ONE/ZERO (the last quad's alpha) as the stock's does; the
// stock's own order of those quads is the effect list's, and ours already draws them all after the stock's draws. The
// additive trails (no depth write either, the same blend) likewise.
bool OrderFree(const NativeBatch& b) noexcept {
    return b.kind==Kind::nativeAdditive || b.kind==Kind::nativeLitAdditive || b.kind==Kind::efsAdditive || b.kind==Kind::trailAdditive;
}
void ClearCollected() noexcept { nativeInstances.clear();nativeTrail.clear();nativeBatches.clear();coalescing.Reset(); }
// Room for one more draw (checked before a stock draw is copied).
bool DrawRoom() noexcept { return coalescing.draws<Renderer::kMaxBatches-1; }
std::vector<Batch> batches;
// Which pointer chain from the object resolves to the SRV the stock draw binds (probe: 1 obj+0x240 -> +0x10,
// 2 obj+0x230 -> +0x10 -> +0x10, 3 obj+0x230 -> +0x10); 0 until one stock draw showed it. The takeover waits for it.
std::atomic<int> textureChain{0};
// Probe counters.
struct Probe {
    ULONGLONG loggedAt=0;
    int nativeLogged=0;
    unsigned nativeCalls=0,nativeReplaced=0,nativeOutside=0,nativeRefused=0,byPass[8]{};
    unsigned coreCalls=0,coreReplaced=0,refusedLit=0,refusedBlend=0,refusedGrid=0,stateLogged=0;
    unsigned litReplaced=0,litSetB=0,litCaptures=0,litCaptureFailed=0;
    unsigned records=0,draws=0,views=0;   // per probe log: the stock draws' records and the draws they coalesced into
    unsigned kinds[16]{};                 // the records by kind
    unsigned tableJoins=0;                // stock draws joined to the last draw by its texture table
    unsigned breakKind=0,breakTexture=0,breakLayout=0,breakOther=0;   // why a record opened a new draw after the last
    bool litLogged=false;
    double cpuMs=0.0;unsigned cpuSamples=0;
    float jitterMin[2]{1e9f,1e9f},jitterMax[2]{-1e9f,-1e9f};
    bool lightLogged=false;
    float blendSeen[3][4]{};
};
Probe probe;
// One stock draw's record appended (or merged into the last record): false only when out of memory or of draws.
// A stock-kind record (one texture, its instances' slot 0) joins the last record, consecutive and of its layout, while
// that one's texture table has its texture or room for it: one draw in the stock order, whatever the textures.
bool AppendBatch(NativeBatch&& b) noexcept {
    if(!nativeBatches.empty()) {
        NativeBatch& last=nativeBatches.back();
        if(last.start+last.count==b.start && SameLayout(last,b)) {
            if(last.texture.Get()==b.texture.Get()){last.count+=b.count;return true;}
            if(StockKind(b.kind)) {
                int slot=0;
                for(int i=0;i<last.moreCount && !slot;++i)if(last.more[i].Get()==b.texture.Get())slot=i+1;
                if(!slot && last.moreCount<Batch::kMore){last.more[last.moreCount]=b.texture;slot=++last.moreCount;}
                if(slot) {
                    for(int i=0;i<b.count;++i)nativeInstances[static_cast<std::size_t>(b.start+i)].soft=static_cast<float>(slot);
                    last.count+=b.count;++probe.tableJoins;return true;
                }
            }
        }
    }
    const bool opens=coalescing.OpensDraw(nativeBatches,b,SameBatch,OrderFree);
    if(opens && !DrawRoom())return false;
    if(opens && !nativeBatches.empty()) {
        const NativeBatch& last=nativeBatches.back();
        if(last.kind!=b.kind)++probe.breakKind;
        else if(last.frames!=b.frames || last.grid!=b.grid || last.geom!=b.geom)++probe.breakLayout;
        else if(last.texture.Get()!=b.texture.Get())++probe.breakTexture;
        else ++probe.breakOther;
    }
    ++probe.kinds[static_cast<unsigned>(b.kind)&15u];
    try {
        nativeBatches.push_back(std::move(b));
        coalescing.Added(nativeBatches,SameBatch,OrderFree);
    } catch(...) { return false; }
    return true;
}
std::atomic<bool> probeReset{false};
std::atomic<std::uint64_t> publishedRayGeneration{1};

double NowMs() noexcept {
    static const double perTick=[]{LARGE_INTEGER f;QueryPerformanceFrequency(&f);return 1000.0/static_cast<double>(f.QuadPart);}();
    LARGE_INTEGER c;QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart)*perTick;
}

bool MainView(const void* view) noexcept {
    return view && Readable(view,0xA0) && At<int>(view,4)==0;   // query type 0: a camera's world (not distant, not shadow)
}

// The view's own matrices: row vectors, world -> view (+0x20) and view -> clip (+0x60).
void ReadMatrices(const void* view,ViewParams& v) noexcept {
    std::memcpy(v.view,static_cast<const unsigned char*>(view)+0x20,sizeof(v.view));
    std::memcpy(v.proj,static_cast<const unsigned char*>(view)+0x60,sizeof(v.proj));
}

// The scene's directional light from the renderer's light block (run 1 probe, a daytime test range):
// +B40 the light's travel direction (y -0.651, pointing down; +B90 holds its negation), +B50 its colour
// (0.81 0.80 0.80), +B60 the ambient (0.19 0.22 0.21). The renderer and the block are the stock ones,
// so a missing block means no world: the smoke keeps the header's defaults for that frame.
void ReadLight(ViewParams& v) noexcept {
    __try {
        const unsigned char* r=At<const unsigned char*>(image,kRendererPtr);
        if(!r || !Readable(r+0xB40,0x30))return;
        const float* d=reinterpret_cast<const float*>(r+0xB40);
        const float len=d[0]*d[0]+d[1]*d[1]+d[2]*d[2];
        if(!(len>0.5f && len<2.0f))return;
        for(int i=0;i<3;++i){v.sunWorld[i]=-d[i];v.sunColor[i]=d[4+i];v.ambient[i]=d[8+i];}
        v.exposure=1.0f;
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

void TransformPoint(const float p[3],const float m[16],float out[4]) noexcept {
    SnapshotTransform(m).Position(p,out);
}

// SEH-only readers (no C++ objects: __try needs none with destructors in the frame).
struct NativeView {
    int blend,lit,litSet,frames;
    float litWeights[3];
    std::uint64_t live,count;
    const unsigned char* snapshot;
    float world[16];
    void* chain[3];
};
inline bool FastUserPtr(const void* p,std::size_t n) noexcept {
    const auto a=reinterpret_cast<std::uintptr_t>(p);
    return a>=0x10000u && a<=0x00007FFFFFFF0000ull && n<=0x10000000u;
}
// `core`: a particle core (a ParticleRender's +0x70 or the 0x3027B0 draw's own); `world` its object -> world matrix.
// Discover all chains only before the stock binding is known, or for
// detailed diagnostics. Always read the current SRV, never retain it.
bool ReadNative(const unsigned char* obj,const float* world,NativeView& n,int chain=0) noexcept {
    __try {
        if(!FastUserPtr(obj,kCoreSize) || !FastUserPtr(world,sizeof(n.world)))return false;
        n.blend=At<int>(obj,kBlend);n.lit=At<unsigned char>(obj,kLit);n.frames=At<int>(obj,kFrames);
        n.litSet=At<unsigned char>(obj,kLitSet) ? 2 : 1;
        std::memcpy(n.litWeights,obj+kLitWeights,sizeof(n.litWeights));
        n.live=At<std::uint64_t>(obj,kLive);n.count=At<std::uint64_t>(obj,kSnapshotCount);
        n.snapshot=At<const unsigned char*>(obj,kSnapshot);
        std::memcpy(n.world,world,sizeof(n.world));
        n.chain[0]=n.chain[1]=n.chain[2]=nullptr;
        if(!n.live)return true;
        const unsigned char* b=!chain || chain==1 ? At<const unsigned char*>(obj,kTextureB) : nullptr;
        if(FastUserPtr(b,0x18))n.chain[0]=At<void*>(b,0x10);
        const unsigned char* t=chain==1 ? nullptr : At<const unsigned char*>(obj,kTexture);
        if(FastUserPtr(t,0x18)) {
            const unsigned char* mid=At<const unsigned char*>(t,0x10);
            n.chain[2]=const_cast<unsigned char*>(mid);
            if(chain!=3 && FastUserPtr(mid,0x28))n.chain[1]=At<void*>(mid,0x10);
        }
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// The snapshot entries into instances. The stock VS (0x1968790): the centre is the entry's position times the world
// matrix times the view, `size` the corner's view-space distance from it (the half diagonal, not scaled by the world
// matrix); the corners' turn: StockRotToOurs (gpufx_sim.h).
int CopySnapshot(const NativeView& n,Instance* out,int most) noexcept {
    __try {
        const int count=static_cast<int>(n.count<static_cast<std::uint64_t>(most) ? n.count : static_cast<std::uint64_t>(most));
        if(count<=0 || !FastUserPtr(n.snapshot,kEntry*static_cast<std::size_t>(count)))return 0;
        const SnapshotTransform transform(n.world);
        for(int i=0;i<count;++i) {
            const unsigned char* e=n.snapshot+kEntry*static_cast<std::size_t>(i);
            float p[4];
            transform.Position(reinterpret_cast<const float*>(e),p);
            Instance& o=out[i];
            o.pos[0]=p[0];o.pos[1]=p[1];o.pos[2]=p[2];
            std::memcpy(o.color,e+0x10,sizeof(o.color));
            o.rot=StockRotToOurs(At<float>(e,0x30));
            o.size=At<float>(e,0x34);
            o.frame=static_cast<float>(At<unsigned char>(e,0x38));
            // The stock PS has no soft fade (a hard cut where a card meets the ground): ours fades over half its size.
            o.soft=0.0f;o.emissive=0.0f;   // soft: the texture slot (AppendBatch); the VS fades over half the size
            if(n.lit && n.litSet==1) {
                // The set 0xA40's normal: the entry's +0x20 through the world matrix's rotation, normalised.
                const float* sn=reinterpret_cast<const float*>(e+0x20);
                float w[4];
                transform.Direction(sn,w);
                const float len=std::sqrt(w[0]*w[0]+w[1]*w[1]+w[2]*w[2]);
                o.emissive=PackSnapshotNormal(w,len);
            }
        }
        return count;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
void* Resolve(const NativeView& n,int chain) noexcept { return chain>=1 && chain<=3 ? n.chain[chain-1] : nullptr; }

void LogBoundState(ID3D11DeviceContext* context) noexcept {
    ComPtr<ID3D11BlendState> blend;FLOAT factor[4];UINT mask=0;
    context->OMGetBlendState(&blend,factor,&mask);
    if(blend) {
        D3D11_BLEND_DESC d{};blend->GetDesc(&d);const auto& r=d.RenderTarget[0];
        Log("GPUFX native   blend en=%d src=%d dst=%d op=%d srcA=%d dstA=%d opA=%d mask=%X a2c=%d",r.BlendEnable,r.SrcBlend,
            r.DestBlend,r.BlendOp,r.SrcBlendAlpha,r.DestBlendAlpha,r.BlendOpAlpha,r.RenderTargetWriteMask,d.AlphaToCoverageEnable);
    } else Log("GPUFX native   blend default");
    {
        ID3D11SamplerState* sm=nullptr;context->PSGetSamplers(0,1,&sm);D3D11_SAMPLER_DESC smd{};if(sm){sm->GetDesc(&smd);sm->Release();}
        ComPtr<ID3D11RasterizerState> rs;context->RSGetState(&rs);D3D11_RASTERIZER_DESC rd{};if(rs)rs->GetDesc(&rd);
        Log("GPUFX native   ps s0 filter %d addr %d %d (%s) | cull %d",static_cast<int>(smd.Filter),static_cast<int>(smd.AddressU),
            static_cast<int>(smd.AddressV),sm ? "bound" : "none",rs ? static_cast<int>(rd.CullMode) : -1);
    }
    ComPtr<ID3D11DepthStencilState> ds;UINT ref=0;
    context->OMGetDepthStencilState(&ds,&ref);
    if(ds){D3D11_DEPTH_STENCIL_DESC d{};ds->GetDesc(&d);Log("GPUFX native   depth en=%d write=%d func=%d stencil=%d",d.DepthEnable,d.DepthWriteMask,d.DepthFunc,d.StencilEnable);}
    else Log("GPUFX native   depth default (test on, write on, LESS)");
    ID3D11RenderTargetView* rtv[2]{};ComPtr<ID3D11DepthStencilView> dsv;
    context->OMGetRenderTargets(2,rtv,&dsv);
    for(int i=0;i<2;++i) {
        if(!rtv[i])continue;
        D3D11_RENDER_TARGET_VIEW_DESC d{};rtv[i]->GetDesc(&d);
        ComPtr<ID3D11Resource> res;rtv[i]->GetResource(&res);ComPtr<ID3D11Texture2D> t;
        D3D11_TEXTURE2D_DESC td{};if(SUCCEEDED(res.As(&t)))t->GetDesc(&td);
        Log("GPUFX native   rtv%d fmt=%d %ux%u samples=%u",i,d.Format,td.Width,td.Height,td.SampleDesc.Count);
        rtv[i]->Release();
    }
    if(dsv){D3D11_DEPTH_STENCIL_VIEW_DESC d{};dsv->GetDesc(&d);Log("GPUFX native   dsv fmt=%d flags=%u (read-only depth: %d)",d.Format,d.Flags,(d.Flags&D3D11_DSV_READ_ONLY_DEPTH)!=0);}
    else Log("GPUFX native   dsv none");
    ID3D11ShaderResourceView* srv[8]{};
    context->PSGetShaderResources(0,8,srv);
    for(int i=0;i<8;++i) {
        if(!srv[i])continue;
        D3D11_SHADER_RESOURCE_VIEW_DESC d{};srv[i]->GetDesc(&d);
        ComPtr<ID3D11Resource> res;srv[i]->GetResource(&res);ComPtr<ID3D11Texture2D> t;
        D3D11_TEXTURE2D_DESC td{};if(SUCCEEDED(res.As(&t)))t->GetDesc(&td);
        Log("GPUFX native   ps t%d=%p fmt=%d dim=%d %ux%u mips=%u bind=%X%s",i,static_cast<void*>(srv[i]),d.Format,d.ViewDimension,
            td.Width,td.Height,td.MipLevels,td.BindFlags,(td.BindFlags&D3D11_BIND_DEPTH_STENCIL) ? " (A DEPTH BUFFER: soft particles)" : "");
        srv[i]->Release();
    }
    ID3D11Buffer* cb[4]{};
    context->PSGetConstantBuffers(0,4,cb);
    for(int i=0;i<4;++i){if(!cb[i])continue;D3D11_BUFFER_DESC d{};cb[i]->GetDesc(&d);Log("GPUFX native   ps b%d %u bytes",i,d.ByteWidth);cb[i]->Release();}
    ID3D11ShaderResourceView* vsrv[4]{};
    context->VSGetShaderResources(0,4,vsrv);
    for(int i=0;i<4;++i){if(!vsrv[i])continue;Log("GPUFX native   vs t%d=%p",i,static_cast<void*>(vsrv[i]));vsrv[i]->Release();}
}

// The SRV the stock draw left bound at ps t0 (the stock draw sets its texture there: 0x115DB10).
void* BoundTexture(ID3D11DeviceContext* context) noexcept {
    ID3D11ShaderResourceView* srv=nullptr;
    context->PSGetShaderResources(0,1,&srv);
    if(srv)srv->Release();   // only compared, never used
    return srv;
}

// The stock particle VS's distance fade constants (xgl_system, VS b0 bytes 568 / 572: cb0[35].z/.w, 608 bytes): a
// GPU constant buffer the CPU never sees, so a 16-byte copy of cb0[35] goes into a ring of staging buffers at the first
// stock particle draw of a world and is read back without waiting a few frames later (WorldEnd). Render thread only.
struct FadeReader {
    static constexpr int kRing=3;
    ComPtr<ID3D11Buffer> ring[kRing];
    bool pending[kRing]{};
    int next=0;
    bool copiedThisWorld=false,known=false;
    float mul=0.0f,add=0.0f;
    unsigned bytes=0;
    void Copy(ID3D11DeviceContext* context) noexcept {
        if(copiedThisWorld || !context)return;
        copiedThisWorld=true;
        ComPtr<ID3D11Buffer> cb;
        context->VSGetConstantBuffers(0,1,&cb);
        if(!cb)return;
        D3D11_BUFFER_DESC d{};cb->GetDesc(&d);bytes=d.ByteWidth;
        if(d.ByteWidth<576 || pending[next])return;
        if(!ring[next]) {
            ComPtr<ID3D11Device> device;context->GetDevice(&device);
            D3D11_BUFFER_DESC sd{};sd.ByteWidth=16;sd.Usage=D3D11_USAGE_STAGING;sd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            if(!device || FAILED(device->CreateBuffer(&sd,nullptr,&ring[next])))return;
        }
        const D3D11_BOX box{560,0,0,576,1,1};
        context->CopySubresourceRegion(ring[next].Get(),0,0,0,0,cb.Get(),0,&box);
        pending[next]=true;next=(next+1)%kRing;
    }
    void Read(ID3D11DeviceContext* context) noexcept {
        for(int i=0;i<kRing;++i) {
            if(!pending[i])continue;
            D3D11_MAPPED_SUBRESOURCE m{};
            if(context->Map(ring[i].Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m)!=S_OK)continue;
            const float* f=static_cast<const float*>(m.pData);
            if(std::isfinite(f[2]) && std::isfinite(f[3])){mul=f[2];add=f[3];known=true;}
            context->Unmap(ring[i].Get(),0);
            pending[i]=false;
        }
    }
    void Reset() noexcept { for(auto& r:ring)r.Reset();for(bool& p:pending)p=false;known=false;mul=add=0.0f; }
};
FadeReader fade;

// The stock lighting a lit takeover draws with (Kind::nativeLit*): what the stock lit draw binds, taken after the first
// stock lit draw of each world view (that one stays stock). The set 0xA40 binds it to its PS (b0 system, b3 shadow,
// t1 shadow map, t2 point lights, t3..t5 cluster masks), the set 0xC08 to its VS (b0, b3, t0 .. t4). Render thread.
struct LitCapture {
    ComPtr<ID3D11Buffer> system,shadow;
    ComPtr<ID3D11ShaderResourceView> views[5];
    bool complete=false,tried=false;
    void Reset() noexcept { system.Reset();shadow.Reset();for(auto& v:views)v.Reset();complete=tried=false; }
    static bool BufferView(ID3D11ShaderResourceView* v) noexcept {
        if(!v)return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC d{};v->GetDesc(&d);
        return d.ViewDimension==D3D11_SRV_DIMENSION_BUFFER || d.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX;
    }
    static unsigned Bytes(ID3D11Buffer* b) noexcept { if(!b)return 0;D3D11_BUFFER_DESC d{};b->GetDesc(&d);return d.ByteWidth; }
    void Capture(ID3D11DeviceContext* context,int set) noexcept {
        tried=true;
        ID3D11Buffer* cb[4]{};ID3D11ShaderResourceView* srv[6]{};
        if(set==1){context->PSGetConstantBuffers(0,4,cb);context->PSGetShaderResources(1,5,srv);}
        else{context->VSGetConstantBuffers(0,4,cb);context->VSGetShaderResources(0,5,srv);}
        system.Attach(cb[0]);shadow.Attach(cb[3]);
        if(cb[1])cb[1]->Release();
        if(cb[2])cb[2]->Release();
        for(int i=0;i<5;++i)views[i].Attach(srv[i]);
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        if(views[0])views[0]->GetDesc(&sd);
        complete=Bytes(system.Get())>=608 && Bytes(shadow.Get())>=400 && views[0] && sd.ViewDimension==D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        for(int i=1;i<5;++i)complete=complete && BufferView(views[i].Get());
        if(complete)++probe.litCaptures;else ++probe.litCaptureFailed;
        if(!probe.litLogged && optProbe.load(std::memory_order_relaxed)) {
            probe.litLogged=true;
            Log("GPUFX lit capture (set %d): system %u bytes, shadow %u bytes, shadow map dim %d, lights %d %d %d %d -> %s",set,
                Bytes(system.Get()),Bytes(shadow.Get()),views[0] ? static_cast<int>(sd.ViewDimension) : -1,BufferView(views[1].Get()),
                BufferView(views[2].Get()),BufferView(views[3].Get()),BufferView(views[4].Get()),complete ? "complete" : "INCOMPLETE");
        }
        if(!complete){system.Reset();shadow.Reset();for(auto& v:views)v.Reset();}
    }
    StockLights Lights() const noexcept {
        StockLights l{};
        if(!complete)return l;
        l.system=system.Get();l.shadow=shadow.Get();l.shadowMap=views[0].Get();l.points=views[1].Get();
        for(int i=0;i<3;++i)l.masks[i]=views[2+i].Get();
        return l;
    }
};
LitCapture litCapture;

// GpuFxNative=2, the A/B picture in one frame: of a taken-over draw, the entries right of the screen's centre are ours,
// the left ones stay in the stock snapshot (moved to its front, its count cut) for the stock draw, then put back.
float splitView[16]{};
struct SplitRestore {
    unsigned char* snapshot=nullptr;
    std::uint64_t* countAt=nullptr;
    std::uint64_t count=0;
    std::vector<unsigned char> saved;
} split;
void RestoreSplit() noexcept {
    if(!split.snapshot)return;
    std::memcpy(split.snapshot,split.saved.data(),split.saved.size());
    *split.countAt=split.count;
    split.snapshot=nullptr;split.countAt=nullptr;
}
// `got` instances (from the snapshot's first entries) at nativeInstances[start]: ours keeps the right ones; the stock
// snapshot gets the left ones (and any past `got`) at its front. Returns whether the stock draw has nothing left.
bool Split(const unsigned char* core,const NativeView& n,std::size_t start,int got) noexcept {
    auto* snap=const_cast<unsigned char*>(n.snapshot);
    const std::size_t total=static_cast<std::size_t>(n.count);
    if(!Readable(snap,kEntry*total,true) || !Readable(core+kSnapshotCount,8,true)){nativeInstances.resize(start);return false;}
    try { split.saved.assign(snap,snap+kEntry*total); } catch(...) { nativeInstances.resize(start);return false; }
    int keep=0;std::size_t left=0;
    for(std::size_t i=0;i<total;++i) {
        bool ours=false;
        if(i<static_cast<std::size_t>(got)) {
            const Instance in=nativeInstances[start+i];
            float v[4];TransformPoint(in.pos,splitView,v);
            ours=v[0]>0.0f;
            if(ours)nativeInstances[start+static_cast<std::size_t>(keep++)]=in;
        }
        if(!ours){std::memcpy(snap+left*kEntry,split.saved.data()+i*kEntry,kEntry);++left;}
    }
    nativeInstances.resize(start+static_cast<std::size_t>(keep));
    if(left==0){split.saved.clear();return true;}
    split.snapshot=snap;split.countAt=reinterpret_cast<std::uint64_t*>(const_cast<unsigned char*>(core)+kSnapshotCount);split.count=n.count;
    *split.countAt=left;
    if(keep==0)RestoreSplit();
    return false;
}

// The probe's stock side (docs/re/gpufx-re.md "集 A 的开销"): once a probe log, one world view's stock particle and efs
// draws each wrapped in a timestamp pair and a pipeline statistics query, summed per bucket like Stats (1 unlit,
// 2 lit 0xC08, 3 lit 0xA40, 4 efs, 5 the efs trails: their quads) and logged next to ours: the same cards' GPU time and
// pixels, stock against ours.
struct StockProfile {
    static constexpr int kMost=1024,kBuckets=Stats::kBuckets;
    ComPtr<ID3D11Query> disjoint;
    std::vector<ComPtr<ID3D11Query>> begin,end,pipe;
    std::vector<unsigned char> bucket;
    std::vector<int> cards;
    int used=0,state=0;   // 0 idle, 1 wanted (the next world view records), 2 recording, 3 waiting for the GPU
    bool failed=false;
    // The last resolved view: per bucket the draws, the cards, the GPU ms and the PS invocations.
    int draws[kBuckets]{},cardsDone[kBuckets]{};double ms[kBuckets]{},pixels[kBuckets]{};bool have=false;
    bool Make(ID3D11DeviceContext* context) noexcept {
        if(coverage::Requested())return false;
        if(disjoint)return true;
        if(failed)return false;
        ComPtr<ID3D11Device> device;context->GetDevice(&device);
        try { begin.resize(kMost);end.resize(kMost);pipe.resize(kMost);bucket.resize(kMost);cards.resize(kMost); } catch(...) {failed=true;return false;}
        D3D11_QUERY_DESC q{};q.Query=D3D11_QUERY_TIMESTAMP_DISJOINT;
        bool ok=device && SUCCEEDED(device->CreateQuery(&q,&disjoint));
        for(int i=0;ok && i<kMost;++i) {
            const auto k=static_cast<std::size_t>(i);
            q.Query=D3D11_QUERY_TIMESTAMP;ok=SUCCEEDED(device->CreateQuery(&q,&begin[k])) && SUCCEEDED(device->CreateQuery(&q,&end[k]));
            q.Query=D3D11_QUERY_PIPELINE_STATISTICS;ok=ok && SUCCEEDED(device->CreateQuery(&q,&pipe[k]));
        }
        if(!ok){disjoint.Reset();failed=true;}
        return ok;
    }
    // Around one stock draw (render thread, inside the recorded world view): Before, the draw, After.
    int Before(ID3D11DeviceContext* context,int which,int count) noexcept {
        if(state!=2 || used>=kMost || !context)return -1;
        const auto k=static_cast<std::size_t>(used);
        bucket[k]=static_cast<unsigned char>(which);cards[k]=count;
        context->End(begin[k].Get());context->Begin(pipe[k].Get());
        return used++;
    }
    void After(ID3D11DeviceContext* context,int at) noexcept {
        if(at<0 || !context)return;
        const auto k=static_cast<std::size_t>(at);
        context->End(pipe[k].Get());context->End(end[k].Get());
    }
    void ViewBegins(ID3D11DeviceContext* context) noexcept {
        if(state==1 && context && Make(context)){used=0;context->Begin(disjoint.Get());state=2;}
    }
    void ViewEnds(ID3D11DeviceContext* context) noexcept {
        if(state==2 && context){context->End(disjoint.Get());state=3;}
        if(state!=3 || !context)return;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
        if(context->GetData(disjoint.Get(),&dj,sizeof(dj),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK)return;
        int d[kBuckets]{},c[kBuckets]{};double m[kBuckets]{},p[kBuckets]{};
        for(int i=0;i<used;++i) {
            const auto k=static_cast<std::size_t>(i);
            UINT64 a=0,b=0;D3D11_QUERY_DATA_PIPELINE_STATISTICS s{};
            if(context->GetData(begin[k].Get(),&a,sizeof(a),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK ||
               context->GetData(end[k].Get(),&b,sizeof(b),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK ||
               context->GetData(pipe[k].Get(),&s,sizeof(s),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK)return;
            const int w=bucket[k];
            ++d[w];c[w]+=cards[k];p[w]+=static_cast<double>(s.PSInvocations);
            if(b>=a && dj.Frequency)m[w]+=static_cast<double>(b-a)*1000.0/static_cast<double>(dj.Frequency);
        }
        state=0;
        if(dj.Disjoint)return;
        std::memcpy(draws,d,sizeof(d));std::memcpy(cardsDone,c,sizeof(c));std::memcpy(ms,m,sizeof(m));std::memcpy(pixels,p,sizeof(p));have=true;
    }
};
StockProfile stockProfile;

enum class Source { render, core };
// One stock particle draw: taken over (its snapshot copied into a batch, the stock draw skipped; true) or left to the
// stock draw (false). Both the ParticleRender slot and the embedded core's own draw come here.
bool TakeOver(const unsigned char* core,const float* world,void* native,Source source,const void* obj) noexcept {
    const bool wantProbe=optProbe.load(std::memory_order_relaxed);
    const int nativeMode=optNative.load(std::memory_order_relaxed);
    const bool wantNative=nativeMode!=0 && optEnabled.load(std::memory_order_relaxed);
    NativeView n{};
    const int chain=textureChain.load(std::memory_order_relaxed);
    const bool read=ReadNative(core,world,n,wantProbe ? 0 : chain);
    if(inWorld && !fade.copiedThisWorld && native && Readable(native,0x10))
        fade.Copy(At<ID3D11DeviceContext*>(native,8));
    // The takeover: our world's view, a card emitter (a lit one once this view's stock lighting is captured), blend
    // 1 / 2, a stock atlas grid, its texture's chain known.
    const int grid=read ? StockGrid(n.frames) : 0;
    if(wantNative && read && inWorld && chain && n.live && (n.lit==0 || (litCapture.complete && (n.litSet==2 || optLitA.load(std::memory_order_relaxed)))) && (n.blend==1 || n.blend==2) && n.count>0 && grid) {
        auto* srv=static_cast<ID3D11ShaderResourceView*>(Resolve(n,chain));
        const int room=Renderer::kMaxInstances-glow::kMostGlows-static_cast<int>(nativeInstances.size());
        if(srv && room>0 && DrawRoom()) {
            const std::size_t start=nativeInstances.size();
            // resize value-initializes every new instance. Doing that for
            // all remaining capacity on every emitter clears up to 3 MiB per
            // draw even when it contributes one card.
            const int take=SnapshotCount(n.count,room);
            nativeInstances.resize(start+static_cast<std::size_t>(take));
            const int got=CopySnapshot(n,nativeInstances.data()+start,take);
            nativeInstances.resize(start+static_cast<std::size_t>(got));
            bool all=true;
            if(got>0 && nativeMode==2)all=Split(core,n,start,got);
            const int kept=static_cast<int>(nativeInstances.size()-start);
            if(kept>0) {
                NativeBatch b{};b.texture=srv;
                b.kind=n.lit ? (n.blend==2 ? Kind::nativeLitAdditive : Kind::nativeLitAlpha) : n.blend==2 ? Kind::nativeAdditive : Kind::nativeAlpha;
                b.frames=grid*grid;b.grid=grid;b.start=static_cast<int>(start);b.count=kept;
                b.litSet=n.lit ? n.litSet : 0;std::memcpy(b.litWeights,n.litWeights,sizeof(b.litWeights));
                if(!AppendBatch(std::move(b))){nativeInstances.resize(start);++probe.nativeRefused;return false;}
                ++probe.nativeReplaced;if(source==Source::core)++probe.coreReplaced;
                if(n.lit){++probe.litReplaced;if(n.litSet==2)++probe.litSetB;}
            }
            if(got>0)return nativeMode==2 ? all : true;   // the stock draw skipped (split: it draws what is left)
        }
        ++probe.nativeRefused;
    } else if(wantNative && read && n.live && n.count>0) {
        if(!inWorld)++probe.nativeOutside;
        else if(n.lit)++probe.refusedLit;
        else if(n.blend!=1 && n.blend!=2)++probe.refusedBlend;
        else if(!grid)++probe.refusedGrid;
    }
    if(!wantProbe || probe.nativeLogged>=32 || !read || n.live==0)return false;
    ++probe.nativeLogged;
    Log("GPUFX native draw %s obj=%p vt=EDF+%llX (world view %p, in world %d) blend=%d lit=%d frames=%d live=%llu snap=%llu "
        "W.diag=%.3f %.3f %.3f T=%.1f %.1f %.1f cand=%p %p %p",source==Source::core ? "core" : "render",obj,
        static_cast<unsigned long long>(*static_cast<const unsigned char* const*>(obj)-image),currentView,inWorld,n.blend,n.lit,n.frames,
        static_cast<unsigned long long>(n.live),static_cast<unsigned long long>(n.count),n.world[0],n.world[5],n.world[10],n.world[12],
        n.world[13],n.world[14],n.chain[0],n.chain[1],n.chain[2]);
    if(n.count>0 && n.snapshot && Readable(n.snapshot,kEntry)) {
        const float* e=reinterpret_cast<const float*>(n.snapshot);
        Log("GPUFX native   entry0 pos=%.2f %.2f %.2f rgba=%.2f %.2f %.2f %.2f rot=%.2f size=%.3f frame=%u",e[0],e[1],e[2],e[4],e[5],e[6],e[7],
            e[12],e[13],static_cast<unsigned>(n.snapshot[0x38]));
    }
    return false;
}

// After a stock draw that was not taken over: which texture chain is the SRV it bound, and (probe) its state.
void AfterStock(const unsigned char* core,const float* world,void* native,bool logState) noexcept {
    const int known=textureChain.load(std::memory_order_relaxed);
    if(known && !logState && (!inWorld || litCapture.tried))return;
    ID3D11DeviceContext* context=native && Readable(native,0x10) ? At<ID3D11DeviceContext*>(native,8) : nullptr;
    if(!context)return;
    NativeView n{};
    if(!ReadNative(core,world,n,known) || n.live==0)return;
    if(n.lit && inWorld && !litCapture.tried)litCapture.Capture(context,n.litSet);
    void* bound=known ? nullptr : BoundTexture(context);
    if(bound) {
        for(int c=1;c<=3;++c) if(Resolve(n,c)==bound){textureChain.store(c,std::memory_order_relaxed);Log("GPUFX native texture chain %d (%s) is the bound SRV",c,
            c==1 ? "core+0x1D0 -> +0x10" : c==2 ? "core+0x1C0 -> +0x10 -> +0x10" : "core+0x1C0 -> +0x10");break;}
    }
    if(logState)LogBoundState(context);
}

// The stock draw about to run, for the probe's stock side (StockProfile): its bucket and cards; -1 when not recording.
int ProfileStockDraw(const unsigned char* core,const float* world,void* native) noexcept {
    if(stockProfile.state!=2 || !inWorld)return -1;
    ID3D11DeviceContext* context=native && Readable(native,0x10) ? At<ID3D11DeviceContext*>(native,8) : nullptr;
    NativeView n{};
    if(!context || !ReadNative(core,world,n) || n.live==0 || n.count==0)return -1;
    return stockProfile.Before(context,n.lit ? (n.litSet==2 ? 2 : 3) : 1,static_cast<int>(n.count));
}
void ProfileStockDone(void* native,int at) noexcept {
    if(at>=0)stockProfile.After(At<ID3D11DeviceContext*>(native,8),at);
}

void __fastcall ParticleDrawHook(void* obj,void* native,int pass,const void* view) {
    const auto stock=reinterpret_cast<DrawFn>(image+kParticleDraw);
    if(pass!=2 && pass!=5){stock(obj,native,pass,view);return;}
    ++probe.nativeCalls;++probe.byPass[pass&7];
    const auto* o=static_cast<const unsigned char*>(obj);
    const unsigned char* core=o+kCoreInRender;
    const float* world=reinterpret_cast<const float*>(o+kRenderWorld);
    if(view==currentView && TakeOver(core,world,native,Source::render,obj))return;
    const int profiled=view==currentView ? ProfileStockDraw(core,world,native) : -1;
    stock(obj,native,pass,view);
    ProfileStockDone(native,profiled);
    RestoreSplit();
    const bool logState=optProbe.load(std::memory_order_relaxed) && probe.stateLogged<24;
    if(logState)++probe.stateLogged;
    AfterStock(core,world,native,logState);
}

void __fastcall CoreDrawHook(void* core,void* native,const float* world) {
    ++probe.coreCalls;
    const auto* c=static_cast<const unsigned char*>(core);
    if(TakeOver(c,world,native,Source::core,core))return;
    const int profiled=ProfileStockDraw(c,world,native);
    coreDrawNext(core,native,world);
    ProfileStockDone(native,profiled);
    RestoreSplit();
    AfterStock(c,world,native,false);
}

bool InstallCoreDraw() noexcept {
    if(coreDrawNext)return true;
    if(!Matches(kCoreDraw,kCoreDrawCode,sizeof(kCoreDrawCode)))return false;
    unsigned char trampoline[sizeof(kCoreDrawCode)+14];
    std::memcpy(trampoline,kCoreDrawCode,sizeof(kCoreDrawCode));
    const unsigned char jump[6]={0xFF,0x25,0,0,0,0};
    std::memcpy(trampoline+sizeof(kCoreDrawCode),jump,6);
    const auto back=reinterpret_cast<std::uintptr_t>(image+kCoreDraw+sizeof(kCoreDrawCode));
    std::memcpy(trampoline+sizeof(kCoreDrawCode)+6,&back,8);
    void* const code=edf::AllocateNearCode(image+kCoreDraw,trampoline,sizeof(trampoline));
    if(!code)return false;
    unsigned char patch[sizeof(kCoreDrawCode)];std::memset(patch,0x90,sizeof(patch));
    std::memcpy(patch,jump,6);
    const auto hook=reinterpret_cast<std::uintptr_t>(&CoreDrawHook);
    std::memcpy(patch+6,&hook,8);
    coreDrawNext=reinterpret_cast<CoreDrawFn>(code);
    if(edf::PatchCode(image+kCoreDraw,kCoreDrawCode,patch,sizeof(patch)))return true;
    coreDrawNext=nullptr;VirtualFree(code,0,MEM_RELEASE);
    return false;
}

// ---- the efs renderer's Texture<quad> (docs/re/gpufx-re.md "efs", gpufx_efs.h) ----
// Texture<quad>::Draw(self, ctx, world 4x4, desc) 0x10DD1F0, reached only through a vtable slot (EDF+1A09DC0 holds it):
// one DrawIndexedInstanced of the material's quad (6 indices), `count` instances, from a shader set chosen by soft
// (desc+0x10) and lighting (desc+0x20). Only the plain set (VS 0x2130 / PS 0x1D0: neither) is taken over.
constexpr unsigned kEfsQuadSlot=0x1A09DC0,kEfsQuadDraw=0x10DD1F0;
constexpr unsigned char kEfsQuadCode[]={0x48,0x8B,0xC4,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8D,
    0xA8,0x68,0xFE,0xFF,0xFF};
constexpr unsigned kEfsCamera=0x2139A90;   // billboards: *(+8) + 0x10, the camera's rows (FUN_112CDD0 reads them)
using EfsDrawFn=void(__fastcall*)(void*,void*,const float*,const unsigned char*);
EfsDrawFn efsDrawNext=nullptr;
// The draw's description: material, billboard byte, soft, zbias, nearest distance, lighting, the record index list
// (ushorts in uint4 units; null: the records in order), the 0x30-byte records, their count, the 0x40-byte composites,
// the texture object.
constexpr std::size_t kEfsBillboard=0x08,kEfsSoft=0x10,kEfsZBias=0x14,kEfsNear=0x18,kEfsLit=0x20,kEfsIndex=0x28,
    kEfsIndexUnits=0x30,kEfsRecords=0x38,kEfsCount=0x40,kEfsComposites=0x48,kEfsTexture=0x50,kEfsDesc=0x58;
constexpr std::size_t kEfsMatMesh=0x20,kEfsMeshIndices=0x28,kEfsMatFetch=0x28;
// The draw context: the D3D context, the blend it applies (enable, then Src, Dst, Op, SrcA, DstA, OpA as D3D11 enums)
// and its depth (write mask, compare).
constexpr std::size_t kCtxDevice=0x08,kCtxBlendOn=0x84,kCtxBlend=0x88,kCtxDepthWrite=0x19C,kCtxDepthFunc=0x1A0;
constexpr int kEfsBlends[3][6]={{5,6,1,2,1,1},{5,2,1,2,1,1},{5,2,3,2,1,1}};   // table 0x10FAEE0: alpha, add, subtract

// The material's quad as a stock draw bound it (fetch t0, the index buffer), copied back once per material: its
// four corners into strip order (EfsStripFetch). Draws of a material not yet read stay stock. Render thread.
struct EfsGeom {
    const void* mesh=nullptr;const void* fetch=nullptr;
    int state=0;   // 0 unread, 1 copies pending, 2 known, -1 not a plain quad (stays stock)
    ComPtr<ID3D11Buffer> fetchCopy,indexCopy;
    int fetchCount=0;bool wide=false;
    float strip[16]{};
};
std::vector<EfsGeom> efsGeoms;
ComPtr<ID3D11Buffer> efsSystem;   // xgl_system as the stock efs draw binds it (VS / PS b0)
int efsTextureChain=0;            // 1 T+0x10, 2 T+0x08, 3 T+0x10 -> +0x10: the SRV the stock draw binds at ps t0
struct EfsProbe {
    unsigned calls=0,replaced=0,quads=0,outside=0,refusedRead=0,refusedLit=0,refusedSoft=0,refusedBlend=0,refusedDepth=0,
        refusedGeom=0,refusedTexture=0,refusedRoom=0,systemChanged=0,textureMismatch=0,splitStock=0;
    int blendsLogged=0,drawsLogged=0,stateLogged=0;
    void* shaders[8][2]{};
};
EfsProbe efsProbe;

const void* EfsSrv(const unsigned char* t,int chain) noexcept {
    if(!Readable(t,0x18))return nullptr;
    if(chain==1)return At<const void*>(t,0x10);
    if(chain==2)return At<const void*>(t,0x08);
    if(chain==3){const auto* p=At<const unsigned char*>(t,0x10);return Readable(p,0x18) ? At<const void*>(p,0x10) : nullptr;}
    return nullptr;
}

// Which efs blend (0 alpha, 1 add, 2 subtract) the context applies; -1 none of them.
int EfsBlend(const unsigned char* ctx) noexcept {
    if(!At<unsigned char>(ctx,kCtxBlendOn))return -1;
    int b[6];std::memcpy(b,ctx+kCtxBlend,sizeof(b));
    for(int m=0;m<3;++m)if(std::memcmp(b,kEfsBlends[m],sizeof(b))==0)return m;
    return -1;
}

// 0 untested (ALWAYS), 1 LESS, 2 LESS_EQUAL; -1 a depth write or another compare.
int EfsDepth(const unsigned char* ctx) noexcept {
    if(At<int>(ctx,kCtxDepthWrite)!=0)return -1;
    const int f=At<int>(ctx,kCtxDepthFunc);
    return f==D3D11_COMPARISON_ALWAYS ? 0 : f==D3D11_COMPARISON_LESS ? 1 : f==D3D11_COMPARISON_LESS_EQUAL ? 2 : -1;
}

// Keyed by the material's fetch (the quad's four corners, one object in EDF.dll's image shared by every efs quad
// material seen): the meshes are per effect instance (a new one each spawn) and all hold the indices 0 1 2 3 1 2
// (GPUFX efs quad logs, docs/re/gpufx-re.md), so the mesh would only split one quad into ever more entries.
EfsGeom* FindGeom(const void* mesh,const void* fetch,bool add) noexcept {
    for(auto& g:efsGeoms)if(g.fetch==fetch)return &g;
    if(!add || efsGeoms.size()>=32)return nullptr;
    try { efsGeoms.emplace_back(); } catch(...) { return nullptr; }
    EfsGeom& g=efsGeoms.back();g.mesh=mesh;g.fetch=fetch;
    return &g;
}

// Probe only: the efs system constants' fog / glow rows (Sys[34..37]) read back now (a stall; a few times a run).
int efsSysDumps=0;
void EfsDumpSystem(ID3D11DeviceContext* c,ID3D11Buffer* b,const char* tag) noexcept {
    if(!c || !b || efsSysDumps>=8)return;
    ++efsSysDumps;
    ComPtr<ID3D11Device> d;c->GetDevice(&d);
    D3D11_BUFFER_DESC bd{};b->GetDesc(&bd);
    D3D11_BUFFER_DESC sd{};sd.ByteWidth=bd.ByteWidth;sd.Usage=D3D11_USAGE_STAGING;sd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Buffer> st;
    if(!d || FAILED(d->CreateBuffer(&sd,nullptr,&st)))return;
    c->CopyResource(st.Get(),b);
    D3D11_MAPPED_SUBRESOURCE m{};
    if(FAILED(c->Map(st.Get(),0,D3D11_MAP_READ,0,&m)))return;
    const auto* f=static_cast<const float*>(m.pData);
    Log("GPUFX efs sys %s: S4w..6w %.1f %.1f %.1f S34 %.4g %.4g %.4g %.4g S35 %.4g %.4g %.4g %.4g S36 %.4g %.4g %.4g %.4g S37 %.4g %.4g %.4g %.4g",tag,
        f[19],f[23],f[27],f[136],f[137],f[138],f[139],f[140],f[141],f[142],f[143],f[144],f[145],f[146],f[147],f[148],f[149],f[150],f[151]);
    c->Unmap(st.Get(),0);
}

// After a stock efs draw: copy its quad's fetch and first six indices into staging buffers (read in WorldEnd).
void EfsCopyGeometry(ID3D11DeviceContext* c,EfsGeom& g) noexcept {
    g.state=-1;
    ComPtr<ID3D11ShaderResourceView> fv;c->VSGetShaderResources(0,1,&fv);
    ComPtr<ID3D11Buffer> ib;DXGI_FORMAT fmt=DXGI_FORMAT_UNKNOWN;UINT off=0;c->IAGetIndexBuffer(&ib,&fmt,&off);
    if(!fv || !ib || (fmt!=DXGI_FORMAT_R16_UINT && fmt!=DXGI_FORMAT_R32_UINT)) {
        Log("GPUFX efs quad: fetch %p index %p format %d; stays stock",static_cast<void*>(fv.Get()),static_cast<void*>(ib.Get()),
            static_cast<int>(fmt));
        return;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC vd{};fv->GetDesc(&vd);
    UINT first=0;
    if(vd.ViewDimension==D3D11_SRV_DIMENSION_BUFFER)first=vd.Buffer.FirstElement;
    else if(vd.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX)first=vd.BufferEx.FirstElement;
    else return;
    ComPtr<ID3D11Resource> res;fv->GetResource(&res);ComPtr<ID3D11Buffer> fb;
    if(FAILED(res.As(&fb)))return;
    D3D11_BUFFER_DESC fd{};fb->GetDesc(&fd);
    const bool structured=(fd.MiscFlags&D3D11_RESOURCE_MISC_BUFFER_STRUCTURED)!=0;
    if(structured ? fd.StructureByteStride!=16 : vd.Format!=DXGI_FORMAT_R32G32B32A32_FLOAT)return;
    const UINT begin=first*16u;
    if(begin>=fd.ByteWidth)return;
    const UINT bytes=(std::min)(fd.ByteWidth-begin,256u)&~15u;
    D3D11_BUFFER_DESC id{};ib->GetDesc(&id);
    const UINT isize=fmt==DXGI_FORMAT_R32_UINT ? 4u : 2u;
    if(bytes<64 || off+6u*isize>id.ByteWidth)return;
    ComPtr<ID3D11Device> device;c->GetDevice(&device);
    D3D11_BUFFER_DESC sf{};sf.ByteWidth=bytes;sf.Usage=D3D11_USAGE_STAGING;sf.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    if(structured){sf.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;sf.StructureByteStride=16;}
    D3D11_BUFFER_DESC si{};si.ByteWidth=32;si.Usage=D3D11_USAGE_STAGING;si.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    if(!device || FAILED(device->CreateBuffer(&sf,nullptr,&g.fetchCopy)) || FAILED(device->CreateBuffer(&si,nullptr,&g.indexCopy))) {
        g.fetchCopy.Reset();g.indexCopy.Reset();return;
    }
    const D3D11_BOX fbox{begin,0,0,begin+bytes,1,1},ibox{off,0,0,off+6u*isize,1,1};
    c->CopySubresourceRegion(g.fetchCopy.Get(),0,0,0,0,fb.Get(),0,&fbox);
    c->CopySubresourceRegion(g.indexCopy.Get(),0,0,0,0,ib.Get(),0,&ibox);
    g.fetchCount=static_cast<int>(bytes/16u);g.wide=isize==4u;g.state=1;
}

// WorldEnd: the copies that are ready, into strip order.
void EfsReadGeometry(ID3D11DeviceContext* c) noexcept {
    for(auto& g:efsGeoms) {
        if(g.state!=1)continue;
        D3D11_MAPPED_SUBRESOURCE fm{},im{};
        if(c->Map(g.fetchCopy.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&fm)!=S_OK)continue;
        if(c->Map(g.indexCopy.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&im)!=S_OK){c->Unmap(g.fetchCopy.Get(),0);continue;}
        std::uint32_t idx[6];
        for(int i=0;i<6;++i)
            idx[i]=g.wide ? static_cast<const std::uint32_t*>(im.pData)[i] : static_cast<const std::uint16_t*>(im.pData)[i];
        const int n=(std::min)(g.fetchCount,16);
        float fetch[16][4]{};
        std::memcpy(fetch,fm.pData,sizeof(float)*4*static_cast<std::size_t>(n));
        c->Unmap(g.indexCopy.Get(),0);c->Unmap(g.fetchCopy.Get(),0);
        g.fetchCopy.Reset();g.indexCopy.Reset();
        const bool ok=EfsStripFetch(fetch,n,idx,g.strip);
        g.state=ok ? 2 : -1;
        const float* f=fetch[idx[0]<16u ? idx[0] : 0u];
        Log("GPUFX efs quad mesh %p fetch %p: indices %u %u %u %u %u %u, fetch[%u] %.3f %.3f uv %.3f %.3f -> %s",g.mesh,g.fetch,idx[0],
            idx[1],idx[2],idx[3],idx[4],idx[5],idx[0],f[0],f[1],f[2],f[3],ok ? "a plain quad: taken over" : "NOT a plain quad: stays stock");
    }
}

// After a stock efs draw (not taken over): its system constants, texture chain and quad.
void EfsAfterStock(ID3D11DeviceContext* c,const unsigned char* desc) noexcept {
    ComPtr<ID3D11Buffer> cb;c->VSGetConstantBuffers(0,1,&cb);
    if(cb && cb.Get()!=efsSystem.Get() && LitCapture::Bytes(cb.Get())>=608) {
        if(efsSystem)++efsProbe.systemChanged;
        else Log("GPUFX efs system constants %p (%u bytes)",static_cast<void*>(cb.Get()),LitCapture::Bytes(cb.Get()));
        efsSystem=cb;
    }
    if(!Readable(desc,kEfsDesc))return;
    if(!efsTextureChain) {
        const auto* t=At<const unsigned char*>(desc,kEfsTexture);
        if(const void* bound=t ? BoundTexture(c) : nullptr) {
            for(int k=1;k<=3;++k) {
                if(EfsSrv(t,k)!=bound)continue;
                efsTextureChain=k;
                Log("GPUFX efs texture chain %d (%s) is the bound SRV",k,k==1 ? "T+0x10" : k==2 ? "T+0x08" : "T+0x10 -> +0x10");
                break;
            }
        }
    }
    if(optProbe.load(std::memory_order_relaxed) && efsSysDumps<4 && efsProbe.calls>2)EfsDumpSystem(c,cb.Get(),"at a stock draw");
    if(efsTextureChain) {
        const void* bound=BoundTexture(c);
        const void* ours=EfsSrv(At<const unsigned char*>(desc,kEfsTexture),efsTextureChain);
        if(bound!=ours)++efsProbe.textureMismatch;
    }
    if(optProbe.load(std::memory_order_relaxed)) {
        ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;c->VSGetShader(&vs,nullptr,nullptr);c->PSGetShader(&ps,nullptr,nullptr);
        int slot=-1;
        for(int k=0;k<8;++k){if(efsProbe.shaders[k][0]==vs.Get() && efsProbe.shaders[k][1]==ps.Get()){slot=k;break;}if(!efsProbe.shaders[k][0] && !efsProbe.shaders[k][1]){slot=-2-k;break;}}
        if(slot<=-2) {
            const int k=-2-slot;efsProbe.shaders[k][0]=vs.Get();efsProbe.shaders[k][1]=ps.Get();
            char line[1024];int at=std::snprintf(line,sizeof(line),"GPUFX efs stock state #%d vs %p ps %p |",k,static_cast<void*>(vs.Get()),
                static_cast<void*>(ps.Get()));
            ID3D11ShaderResourceView* srvs[4]{};c->PSGetShaderResources(0,4,srvs);
            for(int i=0;i<4;++i) {
                D3D11_SHADER_RESOURCE_VIEW_DESC sd{};int w=0,h=0;
                if(srvs[i]){srvs[i]->GetDesc(&sd);ComPtr<ID3D11Resource> res;srvs[i]->GetResource(&res);ComPtr<ID3D11Texture2D> tx;
                    if(res && SUCCEEDED(res.As(&tx))){D3D11_TEXTURE2D_DESC td{};tx->GetDesc(&td);w=static_cast<int>(td.Width);h=static_cast<int>(td.Height);}srvs[i]->Release();}
                if(at>0 && at<static_cast<int>(sizeof(line)))at+=std::snprintf(line+at,sizeof(line)-static_cast<std::size_t>(at)," t%d fmt %d %dx%d dim %d",i,
                    static_cast<int>(sd.Format),w,h,static_cast<int>(sd.ViewDimension));
            }
            ID3D11SamplerState* sm=nullptr;c->PSGetSamplers(0,1,&sm);D3D11_SAMPLER_DESC smd{};if(sm){sm->GetDesc(&smd);sm->Release();}
            ComPtr<ID3D11RasterizerState> rs;c->RSGetState(&rs);D3D11_RASTERIZER_DESC rd{};if(rs)rs->GetDesc(&rd);
            ComPtr<ID3D11BlendState> bs;float bf[4];UINT mask=0;c->OMGetBlendState(&bs,bf,&mask);D3D11_BLEND_DESC bd{};if(bs)bs->GetDesc(&bd);
            const auto& r0=bd.RenderTarget[0];
            if(at>0 && at<static_cast<int>(sizeof(line)))std::snprintf(line+at,sizeof(line)-static_cast<std::size_t>(at),
                " | s0 filter %d addr %d %d | cull %d | blend on %d %d %d alpha %d %d op %d %d wm %d",static_cast<int>(smd.Filter),static_cast<int>(smd.AddressU),
                static_cast<int>(smd.AddressV),static_cast<int>(rd.CullMode),r0.BlendEnable,static_cast<int>(r0.SrcBlend),static_cast<int>(r0.DestBlend),
                static_cast<int>(r0.SrcBlendAlpha),static_cast<int>(r0.DestBlendAlpha),static_cast<int>(r0.BlendOp),static_cast<int>(r0.BlendOpAlpha),
                r0.RenderTargetWriteMask);
            Log("%s",line);
            const auto* tt=At<const unsigned char*>(desc,kEfsTexture);
            Log("GPUFX efs    T %p chain1 %p chain2 %p chain3 %p bound %p",static_cast<const void*>(tt),EfsSrv(tt,1),EfsSrv(tt,2),EfsSrv(tt,3),BoundTexture(c));
        }
    }
    const auto* mat=At<const unsigned char*>(desc,0);
    if(!Readable(mat,kEfsMatFetch+8))return;
    EfsGeom* g=FindGeom(At<const void*>(mat,kEfsMatMesh),At<const void*>(mat,kEfsMatFetch),true);
    if(g && g->state==0)EfsCopyGeometry(c,*g);
}

// One stock efs quad draw into a batch of instance pairs (true: drawn by ours).
bool EfsTakeOver(const unsigned char* ctx,const float* world,const unsigned char* desc) noexcept {
    if(!inWorld){++efsProbe.outside;return false;}
    if(!Readable(desc,kEfsDesc) || !Readable(ctx,kCtxDepthFunc+4) || !Readable(world,64)){++efsProbe.refusedRead;return false;}
    if(At<const void*>(desc,kEfsLit)){++efsProbe.refusedLit;return false;}
    if(std::fabs(At<float>(desc,kEfsSoft))>0.0f){++efsProbe.refusedSoft;return false;}
    const int blend=EfsBlend(ctx),depth=EfsDepth(ctx);
    if(blend<0 || depth<0) {
        if(blend<0)++efsProbe.refusedBlend;else ++efsProbe.refusedDepth;
        if(optProbe.load(std::memory_order_relaxed) && efsProbe.blendsLogged<8) {
            ++efsProbe.blendsLogged;
            int b[6];std::memcpy(b,ctx+kCtxBlend,sizeof(b));
            Log("GPUFX efs refused: blend on=%u %d %d %d %d %d %d depth write=%d func=%d",At<unsigned char>(ctx,kCtxBlendOn),b[0],b[1],b[2],
                b[3],b[4],b[5],At<int>(ctx,kCtxDepthWrite),At<int>(ctx,kCtxDepthFunc));
        }
        return false;
    }
    const void* srv=efsTextureChain ? EfsSrv(At<const unsigned char*>(desc,kEfsTexture),efsTextureChain) : nullptr;
    if(!srv){++efsProbe.refusedTexture;return false;}
    const auto* mat=At<const unsigned char*>(desc,0);
    const auto* mesh=Readable(mat,kEfsMatFetch+8) ? At<const unsigned char*>(mat,kEfsMatMesh) : nullptr;
    const EfsGeom* g=mesh && Readable(mesh,kEfsMeshIndices+4) && At<unsigned>(mesh,kEfsMeshIndices)==6u ?
        FindGeom(mesh,At<const void*>(mat,kEfsMatFetch),false) : nullptr;
    if(!g || g->state!=2 || !efsSystem){++efsProbe.refusedGeom;return false;}
    const long long count=At<long long>(desc,kEfsCount);
    if(count<=0)return true;   // nothing to draw
    const int room=(Renderer::kMaxInstances-glow::kMostGlows-static_cast<int>(nativeInstances.size()))/2;
    if(count>room || !DrawRoom()){++efsProbe.refusedRoom;return false;}
    const auto* records=At<const EfsRecord*>(desc,kEfsRecords);
    const auto* comps=At<const EfsComposite*>(desc,kEfsComposites);
    const auto* index=At<const std::uint16_t*>(desc,kEfsIndex);
    const long long indexed=index ? At<long long>(desc,kEfsIndexUnits)*8 : count;
    const auto n=static_cast<std::size_t>(count);
    if(!Readable(records,sizeof(EfsRecord)*n) || !Readable(comps,sizeof(EfsComposite)*n) ||
       (index && (indexed<count || !Readable(index,sizeof(std::uint16_t)*n)))){++efsProbe.refusedRead;return false;}
    const float* camera=nullptr;
    if(At<unsigned char>(desc,kEfsBillboard)) {
        const auto* cam=Readable(image+kEfsCamera+8,8) ? At<const unsigned char*>(image+kEfsCamera,8) : nullptr;
        if(!cam || !Readable(cam+0x10,64)){++efsProbe.refusedRead;return false;}
        camera=reinterpret_cast<const float*>(cam+0x10);
    }
    float basis[9];EfsBasis(world,camera,basis);
    const float zbias=At<float>(desc,kEfsZBias),nearest=At<float>(desc,kEfsNear);
    const std::size_t start=nativeInstances.size();
    try { nativeInstances.resize(start+2u*n); } catch(...) { nativeInstances.resize(start);return false; }
    Instance* out=nativeInstances.data()+start;
    int quads=0;
    for(std::size_t i=0;i<n;++i) {
        const std::size_t r=index ? index[i] : i;
        if(r>=n)continue;   // past the stock buffers' end
        EfsQuad(records[r],comps[r],world,basis,zbias,nearest,depth,out+2*quads);   // depth: 1 LESS, 2 LESS_EQUAL
        ++quads;
    }
    nativeInstances.resize(start+2u*static_cast<std::size_t>(quads));
    // GpuFxNative=2, the split: a draw with a quad left of the view's centre stays stock whole (a stock efs draw is
    // one quad: the split is per quad in practice).
    if(optNative.load(std::memory_order_relaxed)==2) {
        for(int q=0;q<quads;++q) {
            float v[4];TransformPoint(out[2*q].pos,splitView,v);
            if(!(v[0]>0.0f)){nativeInstances.resize(start);++efsProbe.splitStock;return false;}
        }
    }
    ++efsProbe.replaced;efsProbe.quads+=static_cast<unsigned>(quads);
    if(optProbe.load(std::memory_order_relaxed) && efsProbe.drawsLogged<16 && quads>0) {
        ++efsProbe.drawsLogged;
        ID3D11DeviceContext* dc=At<ID3D11DeviceContext*>(ctx,kCtxDevice);
        ComPtr<ID3D11RenderTargetView> rtv;ComPtr<ID3D11DepthStencilView> dsv;
        if(dc)dc->OMGetRenderTargets(1,&rtv,&dsv);
        D3D11_TEXTURE2D_DESC td{};
        if(rtv){ComPtr<ID3D11Resource> res;rtv->GetResource(&res);ComPtr<ID3D11Texture2D> tex;if(SUCCEEDED(res.As(&tex)))tex->GetDesc(&td);}
        D3D11_VIEWPORT vpt{};UINT nv=1;if(dc)dc->RSGetViewports(&nv,&vpt);
        const std::size_t r0=index ? index[0] : 0;
        const EfsRecord& r=records[r0];const EfsComposite& cp=comps[r0];
        Log("GPUFX efs draw blend=%d depth=%d n=%lld bb=%u zbias=%.3f near=%.3f rt %ux%u fmt=%d vp %.0fx%.0f dsv=%d | rec T %.2f %.2f %.2f S %.3f %.3f Q %.3f %.3f %.3f %.3f | "
            "xrot %.3f pos %.3f %.3f %.3f %.3f tc %.3f %.3f %.3f %.3f col %.3f %.3f %.3f %.3f | world T %.2f %.2f %.2f",blend,depth,count,
            At<unsigned char>(desc,kEfsBillboard),zbias,nearest,td.Width,td.Height,static_cast<int>(td.Format),vpt.Width,vpt.Height,dsv ? 1 : 0,
            r.translate[0],r.translate[1],r.translate[2],r.scale[0],r.scale[1],r.quat[0],r.quat[1],r.quat[2],r.quat[3],cp.xrot,cp.position[0],
            cp.position[1],cp.position[2],cp.position[3],cp.texcoord[0],cp.texcoord[1],cp.texcoord[2],cp.texcoord[3],cp.color[0],cp.color[1],
            cp.color[2],cp.color[3],world[12],world[13],world[14]);
    }
    if(quads==0)return true;
    const Kind kind=blend==0 ? Kind::efsAlpha : blend==1 ? Kind::efsAdditive : Kind::efsSubtract;
    const int geom=static_cast<int>(g-efsGeoms.data());
    NativeBatch b{};
    b.texture=static_cast<ID3D11ShaderResourceView*>(const_cast<void*>(srv));
    b.kind=kind;b.frames=1;b.grid=1;b.start=static_cast<int>(start);b.count=2*quads;b.litSet=0;b.geom=geom;
    if(!AppendBatch(std::move(b))){nativeInstances.resize(start);return false;}
    return true;
}

#include "gpufx_efs_pool.inc"

void __fastcall EfsQuadHook(void* self,void* ctx,const float* world,const unsigned char* desc) {
    ++efsProbe.calls;
    const int mode=optNative.load(std::memory_order_relaxed);
    const bool want=optEfs.load(std::memory_order_relaxed) && optEnabled.load(std::memory_order_relaxed) && (mode==1 || mode==2);
    const auto* c=static_cast<const unsigned char*>(ctx);
    const bool taken=want && EfsTakeOver(c,world,desc);
    if(taken)return;
    ID3D11DeviceContext* dc=Readable(c,kCtxDevice+8) ? At<ID3D11DeviceContext*>(c,kCtxDevice) : nullptr;
    const int count=Readable(desc+kEfsCount,8) ? static_cast<int>(At<std::uint64_t>(desc,kEfsCount)) : 0;
    const int profiled=inWorld && dc && count>0 ? stockProfile.Before(dc,4,count) : -1;
    { nativepool::Scope active(0,dc);efsDrawNext(self,ctx,world,desc); }
    if(profiled>=0)stockProfile.After(dc,profiled);
    if(inWorld && dc && want)EfsAfterStock(dc,desc);
}

bool InstallEfs() noexcept {
    void** slot=reinterpret_cast<void**>(image+kEfsQuadSlot);
    if(!Matches(kEfsQuadDraw,kEfsQuadCode,sizeof(kEfsQuadCode)) || *slot!=image+kEfsQuadDraw)return false;
    efsDrawNext=reinterpret_cast<EfsDrawFn>(image+kEfsQuadDraw);
    if(PatchVtableSlot(slot,image+kEfsQuadDraw,reinterpret_cast<void*>(&EfsQuadHook)))return true;
    efsDrawNext=nullptr;
    return false;
}

// ---- the efs renderer's trails (docs/re/gpufx-re.md "trails", gpufx_trail.h) ----
// The RenderInfo kinds ExtLine, LocusExtendLine and EmittingExtendLine update and draw in their vtable slot 3 (one
// call a trail and frame): the points into a vector, then one stock draw call (ExtLine 0x10C2240, Locus 0x10C1E20:
// renderer, ctx, the trail's transform, the points, their count, the material byte (0 the plain trail material
// renderer+0xCA0), a float and a lighting pointer read only with a nonzero byte). Ours redirects those three draw calls
// (the draws' other callers stay stock) and copies the points into quads (gpufx_trail.h) drawn at the world's end with
// the stock trail shaders themselves (Renderer::PrepareTrails), many trails a draw. The slot 3 hooks only say which
// trail is drawing: its texture object.
constexpr unsigned kTrailExtSlot=0x1A3A2F8,kTrailExtUpdate=0x10F0FE0,kTrailExtSite=0x10F12B3;
constexpr unsigned kTrailLocusSlot=0x1A3A3F8,kTrailLocusUpdate=0x10F1690,kTrailLocusSite=0x10F19B7;
constexpr unsigned kTrailEmitSlot=0x1A3A478,kTrailEmitUpdate=0x10F0FB0,kTrailEmitSite=0x10EED9D;   // via 0x10EEAA0
constexpr unsigned kTrailExtDraw=0x10C2240,kTrailLocusDraw=0x10C1E20;
// Prologues up to their first relative instruction.
constexpr unsigned char kTrailExtUpdateCode[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x18,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,
    0x56,0x41,0x57,0x48,0x8D,0x68,0xA8};
constexpr unsigned char kTrailLocusUpdateCode[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x18,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,
    0x56,0x41,0x57,0x48,0x8D,0x68,0xA1};
constexpr unsigned char kTrailEmitUpdateCode[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x4D,0x8B,0x00,0x48,0x8B,0xD9};
constexpr unsigned char kTrailExtDrawCode[]={0x40,0x55,0x56,0x57,0x41,0x55,0xB8,0x48,0xAE,0x01,0x00};
constexpr unsigned char kTrailLocusDrawCode[]={0x40,0x53,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0xB8,0x58,
    0xD0,0x00,0x00};
// The texture object of each kind (the SRV through trailTextureChain, as EfsSrv).
constexpr std::size_t kTrailExtTexture=0x140,kTrailLocusTexture=0x150,kTrailEmitTexture=0x158;
// The renderer's shader mode (*(renderer+8)+0xFF8): 1 its shader index 0, 2 / 3 index 2, else index 1 (the forward
// set): only the forward one is taken over (its VS 0x198B4C0 / PS 0x1989E20, ":EFS_DUTIL:g_effect_ext_line"), its
// g_color (PS b2) the constant at 0x1765B90.
constexpr std::size_t kRendererState=0x08,kRendererMode=0xFF8;
constexpr unsigned kTrailVs=0x198B4C0,kTrailVsBytes=0x10F4,kTrailPs=0x1989E20,kTrailPsBytes=0x4C4,kTrailColor=0x1765B90;
using TrailUpdateFn=void(__fastcall*)(void*,void*,void*);   // ExtLine / Locus take (self, ctx), Emitting (self, ctx, p3)
using TrailDrawFn=void(__fastcall*)(void*,void*,const float*,const TrailPoint*,unsigned,unsigned char,float,const void*);
TrailDrawFn trailExtNext=nullptr,trailLocusNext=nullptr;
enum TrailWhich { kTrailExt=0,kTrailLocus=1,kTrailEmit=2 };
// The slot 3 call drawing now (render thread): its texture object, null outside the three.
const unsigned char* trailTexture=nullptr;
ComPtr<ID3D11Buffer> trailSystem;            // the stock trail draw's VS b0 (xgl_system, at least 576 bytes)
ComPtr<ID3D11SamplerState> trailSampler;     // its PS s0
ComPtr<ID3D11RasterizerState> trailRaster;   // its rasterizer state (null: the D3D default)
bool trailCaptured=false;                    // the three above taken from a stock forward draw
int trailTextureChain=0;                     // 1 T+0x10, 2 T+0x08, 3 T+0x10 -> +0x10 (EfsSrv)
bool trailWanted=false;                      // a trail draw met with the takeover on: WorldEnd prepares the pipeline
int trailPrepared=0;                         // 0 not tried, 1 ready, -1 refused (logged once; trails stay stock)
struct TrailProbe {
    unsigned calls[3]{},replaced=0,quads=0,outside=0,refusedFlag=0,refusedMode=0,refusedRead=0,refusedBlend=0,refusedDepth=0,
        refusedTexture=0,refusedSystem=0,refusedPipeline=0,refusedRoom=0,splitStock=0,systemChanged=0,textureMismatch=0;
    int blendsLogged=0,stateLogged=0;
};
TrailProbe trailProbe;

// The renderer's shader mode is the forward one.
int TrailShaderMode(const unsigned char* r) noexcept {
    if(!Readable(r,kRendererState+8))return -1;
    const auto* st=At<const unsigned char*>(r,kRendererState);
    return Readable(st+kRendererMode,4) ? At<int>(st,kRendererMode) : -1;
}
bool TrailForward(int mode) noexcept { return mode>=0 && (mode<1 || mode>3); }

// One DXBC blob of `bytes` in the image (its magic and its own total size).
bool DxbcAt(const unsigned char* p,std::size_t bytes) noexcept {
    return Readable(p,bytes) && std::memcmp(p,"DXBC",4)==0 && At<std::uint32_t>(p,24)==bytes;
}

// After a stock forward trail draw: its system constants, sampler, rasterizer and the texture chain.
void TrailAfterStock(ID3D11DeviceContext* c,const unsigned char* texture) noexcept {
    ComPtr<ID3D11Buffer> cb;c->VSGetConstantBuffers(0,1,&cb);
    if(cb && cb.Get()!=trailSystem.Get() && LitCapture::Bytes(cb.Get())>=576) {
        if(trailSystem)++trailProbe.systemChanged;
        else Log("GPUFX trail system constants %p (%u bytes)",static_cast<void*>(cb.Get()),LitCapture::Bytes(cb.Get()));
        trailSystem=cb;
    }
    ComPtr<ID3D11SamplerState> sm;c->PSGetSamplers(0,1,&sm);
    ComPtr<ID3D11RasterizerState> rs;c->RSGetState(&rs);
    if(sm.Get()!=trailSampler.Get() || rs.Get()!=trailRaster.Get() || !trailCaptured) {
        if(trailCaptured && trailProbe.stateLogged<4) {
            ++trailProbe.stateLogged;
            Log("GPUFX trail state changed: sampler %p -> %p, rasterizer %p -> %p",static_cast<void*>(trailSampler.Get()),
                static_cast<void*>(sm.Get()),static_cast<void*>(trailRaster.Get()),static_cast<void*>(rs.Get()));
        }
        trailSampler=sm;trailRaster=rs;trailCaptured=true;
    }
    const void* bound=texture ? BoundTexture(c) : nullptr;
    if(!bound)return;
    if(!trailTextureChain) {
        for(int k=1;k<=3;++k) {
            if(EfsSrv(texture,k)!=bound)continue;
            trailTextureChain=k;
            Log("GPUFX trail texture chain %d (%s) is the bound SRV",k,k==1 ? "T+0x10" : k==2 ? "T+0x08" : "T+0x10 -> +0x10");
            break;
        }
    } else if(EfsSrv(texture,trailTextureChain)!=bound) {
        ++trailProbe.textureMismatch;
    }
}

// One stock trail draw into quads (true: drawn by ours, or nothing to draw).
bool TrailTakeOver(TrailWhich which,const unsigned char* r,const unsigned char* ctx,const float* m,const TrailPoint* p,
                   unsigned count,unsigned char flag) noexcept {
    if(!inWorld){++trailProbe.outside;return false;}
    if(flag!=0){++trailProbe.refusedFlag;return false;}
    if(!trailTexture || !Readable(ctx,kCtxDepthFunc+4)){++trailProbe.refusedRead;return false;}
    if(!TrailForward(TrailShaderMode(r))){++trailProbe.refusedMode;return false;}
    const int blend=EfsBlend(ctx),depth=EfsDepth(ctx);
    if(blend<0 || depth<0) {
        if(blend<0)++trailProbe.refusedBlend;else ++trailProbe.refusedDepth;
        if(optProbe.load(std::memory_order_relaxed) && trailProbe.blendsLogged<8) {
            ++trailProbe.blendsLogged;
            int b[6];std::memcpy(b,ctx+kCtxBlend,sizeof(b));
            Log("GPUFX trail refused: blend on=%u %d %d %d %d %d %d depth write=%d func=%d",At<unsigned char>(ctx,kCtxBlendOn),b[0],b[1],
                b[2],b[3],b[4],b[5],At<int>(ctx,kCtxDepthWrite),At<int>(ctx,kCtxDepthFunc));
        }
        return false;
    }
    if(trailPrepared!=1){trailWanted=true;++trailProbe.refusedPipeline;return false;}
    const void* srv=trailTextureChain ? EfsSrv(trailTexture,trailTextureChain) : nullptr;
    if(!srv){++trailProbe.refusedTexture;return false;}
    if(!trailSystem || !trailCaptured){++trailProbe.refusedSystem;return false;}
    const unsigned quads=which==kTrailExt ? count/2u : count>=2u ? count-1u : 0u;
    if(quads==0)return true;   // the stock draws nothing either
    if(!Readable(p,sizeof(TrailPoint)*static_cast<std::size_t>(count)) || !Readable(m,64)){++trailProbe.refusedRead;return false;}
    const std::size_t start=nativeTrail.size();
    if(start+quads>static_cast<std::size_t>(Renderer::kMaxTrailQuads) || !DrawRoom()){++trailProbe.refusedRoom;return false;}
    try { nativeTrail.resize(start+quads); } catch(...) { nativeTrail.resize(start);return false; }
    TrailQuad* out=nativeTrail.data()+start;
    if(which==kTrailExt)ExtLineQuads(p,count,m,out);else LocusQuads(p,count,m,out);
    // GpuFxNative=2, the split: a trail with a corner left of the view's centre stays stock whole.
    if(optNative.load(std::memory_order_relaxed)==2) {
        for(unsigned q=0;q<quads;++q)for(const TrailVertex& v:out[q].v) {
            float s[4];TransformPoint(v.pos,splitView,s);
            if(!(s[0]>0.0f)){nativeTrail.resize(start);++trailProbe.splitStock;return false;}
        }
    }
    NativeBatch b{};
    b.texture=static_cast<ID3D11ShaderResourceView*>(const_cast<void*>(srv));
    b.kind=blend==0 ? Kind::trailAlpha : blend==1 ? Kind::trailAdditive : Kind::trailSubtract;
    b.frames=1;b.grid=1;b.start=static_cast<int>(start);b.count=static_cast<int>(quads);b.litSet=0;b.depthFunc=depth;
    if(!AppendBatch(std::move(b))){nativeTrail.resize(start);return false;}
    ++trailProbe.replaced;trailProbe.quads+=quads;
    return true;
}

void TrailDraw(TrailWhich which,TrailDrawFn next,void* r,void* ctx,const float* m,const TrailPoint* p,unsigned count,
               unsigned char flag,float f,const void* lit) {
    ++trailProbe.calls[which];
    const int mode=optNative.load(std::memory_order_relaxed);
    const bool want=optTrails.load(std::memory_order_relaxed) && optEnabled.load(std::memory_order_relaxed) && (mode==1 || mode==2);
    const auto* c=static_cast<const unsigned char*>(ctx);
    if(want && TrailTakeOver(which,static_cast<const unsigned char*>(r),c,m,p,count,flag))return;
    ID3D11DeviceContext* dc=Readable(c,kCtxDevice+8) ? At<ID3D11DeviceContext*>(c,kCtxDevice) : nullptr;
    const unsigned quads=which==kTrailExt ? count/2u : count>=2u ? count-1u : 0u;
    const int profiled=inWorld && dc && quads>0 ? stockProfile.Before(dc,5,static_cast<int>(quads)) : -1;
    next(r,ctx,m,p,count,flag,f,lit);
    if(profiled>=0)stockProfile.After(dc,profiled);
    if(inWorld && dc && want && flag==0 && quads>0 && TrailForward(TrailShaderMode(static_cast<const unsigned char*>(r))))
        TrailAfterStock(dc,trailTexture);
}
void __fastcall TrailExtDrawHook(void* r,void* ctx,const float* m,const TrailPoint* p,unsigned count,unsigned char flag,float f,
                                 const void* lit) { TrailDraw(kTrailExt,trailExtNext,r,ctx,m,p,count,flag,f,lit); }
void __fastcall TrailLocusDrawHook(void* r,void* ctx,const float* m,const TrailPoint* p,unsigned count,unsigned char flag,float f,
                                   const void* lit) { TrailDraw(kTrailLocus,trailLocusNext,r,ctx,m,p,count,flag,f,lit); }
void __fastcall TrailEmitDrawHook(void* r,void* ctx,const float* m,const TrailPoint* p,unsigned count,unsigned char flag,float f,
                                  const void* lit) { TrailDraw(kTrailEmit,trailLocusNext,r,ctx,m,p,count,flag,f,lit); }

// The slot 3 hooks: the trail's texture object while its update draws.
template<unsigned kUpdate,std::size_t kTextureAt>
void __fastcall TrailUpdateHook(void* self,void* ctx,void* p3) {
    const unsigned char* was=trailTexture;
    trailTexture=Readable(self,kTextureAt+8) ? At<const unsigned char*>(self,kTextureAt) : nullptr;
    reinterpret_cast<TrailUpdateFn>(image+kUpdate)(self,ctx,p3);
    trailTexture=was;
}

bool InstallTrails() noexcept {
    struct Kind3 { unsigned slot,update;const unsigned char* code;std::size_t size;void* hook; };
    const Kind3 kinds[3]{{kTrailExtSlot,kTrailExtUpdate,kTrailExtUpdateCode,sizeof(kTrailExtUpdateCode),
                          reinterpret_cast<void*>(&TrailUpdateHook<kTrailExtUpdate,kTrailExtTexture>)},
                         {kTrailLocusSlot,kTrailLocusUpdate,kTrailLocusUpdateCode,sizeof(kTrailLocusUpdateCode),
                          reinterpret_cast<void*>(&TrailUpdateHook<kTrailLocusUpdate,kTrailLocusTexture>)},
                         {kTrailEmitSlot,kTrailEmitUpdate,kTrailEmitUpdateCode,sizeof(kTrailEmitUpdateCode),
                          reinterpret_cast<void*>(&TrailUpdateHook<kTrailEmitUpdate,kTrailEmitTexture>)}};
    for(const Kind3& k:kinds)
        if(!Matches(k.update,k.code,k.size) || *reinterpret_cast<void**>(image+k.slot)!=image+k.update)return false;
    if(!Matches(kTrailExtDraw,kTrailExtDrawCode,sizeof(kTrailExtDrawCode)) ||
       !Matches(kTrailLocusDraw,kTrailLocusDrawCode,sizeof(kTrailLocusDrawCode)))return false;
    // The draws' redirects first (a draw met before its slot hook stays stock: no texture object), then the slots.
    trailExtNext=reinterpret_cast<TrailDrawFn>(image+kTrailExtDraw);
    trailLocusNext=reinterpret_cast<TrailDrawFn>(image+kTrailLocusDraw);
    bool changed=false;
    const bool sites=RedirectCall(image+kTrailExtSite,image+kTrailExtDraw,reinterpret_cast<void*>(&TrailExtDrawHook),changed) &&
                     RedirectCall(image+kTrailLocusSite,image+kTrailLocusDraw,reinterpret_cast<void*>(&TrailLocusDrawHook),changed) &&
                     RedirectCall(image+kTrailEmitSite,image+kTrailLocusDraw,reinterpret_cast<void*>(&TrailEmitDrawHook),changed);
    if(!sites)return false;   // a redirect already made keeps working: its hook draws stock without a texture object
    bool slots=true;
    for(const Kind3& k:kinds)slots=PatchVtableSlot(reinterpret_cast<void**>(image+k.slot),image+k.update,k.hook) && slots;
    return slots;
}

void PublishOptions() noexcept {
    const Config& c=Cfg();
    optEnabled.store(c.enabled && c.gpuFx,std::memory_order_relaxed);
    optSenseHeat.store(c.enabled,std::memory_order_relaxed); // whole-map forcing is independent of picture settings
    optLayers.store(c.enabled && c.gpuFx && c.gpuFxLayers && layersInstalled,std::memory_order_relaxed);
    optLights.store(c.enabled && c.gpuFx && c.gpuFxLights,std::memory_order_relaxed);
    optNative.store(c.gpuFxNative,std::memory_order_relaxed);
    optLitA.store(c.gpuFxLitA,std::memory_order_relaxed);
    nativepool::enabled.store(c.enabled && c.gpuFx && c.gpuFxEfsPool,std::memory_order_relaxed);
    optEfs.store(c.enabled && c.gpuFx && c.gpuFxEfs && efsDrawNext,std::memory_order_relaxed);
    optTrails.store(c.enabled && c.gpuFx && c.gpuFxTrails && trailsInstalled,std::memory_order_relaxed);
    optPackingStats.store(c.perfProbe!=0,std::memory_order_relaxed);
    optProbe.store(c.gpuFxProbe,std::memory_order_relaxed);
    optAir.store(c.enabled && c.gpuFx && c.gpuFxAir,std::memory_order_relaxed);
    optNativeCloud.store(c.enabled && c.gpuFx && c.nativeCloud12 && !c.frameD3D12,std::memory_order_relaxed);
    optNativeAir.store(c.nativePost12 && c.nativePostShared12,std::memory_order_relaxed);
    optNativeRayPack.store(c.nativeRayPack12 && c.nativePost12 && c.nativePostShared12,std::memory_order_relaxed);
    optNativeScars.store(c.nativeScars12 && c.nativePost12 && c.nativeField12 && c.nativePostShared12,std::memory_order_relaxed);
    optRayMode.store(c.enabled && c.gpuFx ? c.gpuFxRayTracing : 0,std::memory_order_relaxed);
    optWorld.store(c.enabled && c.gpuFx && c.gpuFxWorld,std::memory_order_relaxed);
    optHeat.store(c.enabled && c.gpuFx && c.gpuFxHeatHaze,std::memory_order_relaxed);
    optPunch.store(c.enabled && c.gpuFx && c.gpuFxLayers && c.gunPunchFx && layersInstalled,std::memory_order_relaxed);
    optTest.store(c.gpuFxTest,std::memory_order_relaxed);
    shapes::SetEnabled(c.enabled && c.gpuFx);
}

// ---- the layered emitters (gpufx_layers.h) ----
// The events come from the game's own hooks (the shot entry 0x696FD0 through heli.cpp, EffectGenUtil::Explosion
// 0x2E5ED0 and Explosion_Big 0x2E7A30 here; each turns its own size unit back into the radius), queued under
// eventLock and spawned by TickNative. Both are this machine's: a remote player's round
// is replayed through 0x696FD0 (replay 1), a remote blast is this machine's own bullet's.
SRWLOCK eventLock=SRWLOCK_INIT;
constexpr std::size_t kQueueMost=256;
// A sensor-only event cannot spawn a second flash on a later option change.
template<class T> struct LayerInput { T event;bool heatOnly; };
LayerInput<ShotEvent> shotQueue[kQueueMost];std::size_t shotQueued=0,shotReserved=0;
unsigned shotEpoch=0;   // eventLock: a reservation never crosses a mission reset
LayerInput<BlastEvent> blastQueue[kQueueMost];std::size_t blastQueued=0;
constexpr std::size_t kRingQueueMost=64;
ShockRingEvent ringQueue[kRingQueueMost];std::size_t ringQueued=0;   // the explosion model's travelling rings (QueueShockRing)
contact::Queue strikeQueue{};
lights::Pool lightPool{},bouncePool{};
std::vector<lights::Packed> publishedBounce;
std::vector<lights::Packed> publishedLights;   // under publishLock
std::vector<lights::Packed> lightStaging,bounceStaging;      // game thread, swapped with the published list each tick
std::vector<lights::Packed> renderLights;      // render thread scratch (heap, zero .data)
bool lightsHooked=false;

// ---- Clustered point light injection (0x11E2589 -> 0x11B6250, then 0x112C860 -> 0x112E020) ----
// 0x11E2589 runs pass 1 (G-buffer & native point light submissions) right before 0x11E25B7 (0x112C910) clusters and
// uploads the light pool at EDF+0x2139A90 (cap 0x800 = 2048). Injecting right after 0x11B6250 on the main world
// view (view+4 == 0) illuminates G-buffer geometry, lit stock particles, our smoke and high-altitude cloud bases.
constexpr unsigned kWorldPass1Call=0x11E2589,kWorldPass1Fn=0x11B6250;
constexpr unsigned kDrsLightPush=0x112C860,kDrsLightPushImpl=0x112E020,kDeferredRenderSys=0x2139A90;
constexpr std::size_t kDrsImplOffset=0x8,kDrsLightCountOffset=0x950,kDrsLightCap=0x800;
const unsigned char kWorldPass1Sig[]={0xE8,0xC2,0x3C,0xFD,0xFF};
const unsigned char kDrsLightPushSig[]={0x48,0x8B,0x49,0x08,0xE9,0xB7,0x17,0x00,0x00};
const unsigned char kDrsLightPushImplSig[]={0x48,0x8B,0xC4,0x48,0x83,0xEC,0x68,0x48,0x81,0xB9,0x50,0x09,0x00,0x00,0x00,0x08};
using WorldPass1Fn=void(__fastcall*)(void*,void*,const void*);
using DrsLightPushFn=void(__fastcall*)(void*,void*,const float*,float,const float*,float,float);

void ObserveOpaque(ID3D11DeviceContext* context) noexcept;

// Every view passes here with the opaque pass's targets still bound, whatever was in it: a map alone draws no model's mesh.
void __fastcall WorldPass1Hook(void* sys,void* ctx,const void* view) noexcept {
    if(view && view==currentView && ctx)ObserveOpaque(At<ID3D11DeviceContext*>(ctx,8));
    reinterpret_cast<WorldPass1Fn>(image+kWorldPass1Fn)(sys,ctx,view);
    if(!optLights.load(std::memory_order_relaxed) || !view)return;
    __try {
        if(!Readable(view,8) || At<std::int32_t>(view,4)!=0)return;
        AcquireSRWLockShared(&publishLock);
        renderLights=publishedLights;
        ReleaseSRWLockShared(&publishLock);
        if(renderLights.empty())return;
        unsigned char* const drs=image+kDeferredRenderSys;
        if(!Readable(drs+kDrsImplOffset,8))return;
        const unsigned char* const impl=At<const unsigned char*>(drs,kDrsImplOffset);
        if(!impl || !Readable(impl+kDrsLightCountOffset,8))return;
        auto* const push=reinterpret_cast<DrsLightPushFn>(image+kDrsLightPush);
        for(const lights::Packed& l:renderLights) {
            if(At<std::uint64_t>(impl,kDrsLightCountOffset)>=kDrsLightCap)break;
            if(!(l.radius>lights::kMinRadius))continue;
            push(drs,ctx,l.pos,l.radius,l.color,l.wrap,l.falloff);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

bool InstallLights() noexcept {
    if(!Matches(kWorldPass1Call,kWorldPass1Sig,sizeof(kWorldPass1Sig)) ||
       !Matches(kDrsLightPush,kDrsLightPushSig,sizeof(kDrsLightPushSig)) ||
       !Matches(kDrsLightPushImpl,kDrsLightPushImplSig,sizeof(kDrsLightPushImplSig)))return false;
    bool changed=false;
    return RedirectCall(image+kWorldPass1Call,image+kWorldPass1Fn,reinterpret_cast<void*>(&WorldPass1Hook),changed);
}
Rng contactRng{0xA52EDC1u};
constexpr std::size_t kCollapseQueueMost=64;
CollapseQueue<kCollapseQueueMost> collapseQueue;   // a building's collapse stages (QueueCollapse)
LayerDescs layerDescs{};
Rng layerRng{0x5EED7A11u};
std::atomic<unsigned> layerShots{0},layerBlasts{0},layerParticles{0},layerQueueFull{0};
// A fast gun (an autocannon with a blast) makes a full shot's layers only every kShotRefire s; between, a thin one.
constexpr float kShotRefire=0.35f;
struct RecentShot { const void* source=nullptr;unsigned emitter=0;ULONGLONG ms=0; };
RecentShot recentShots[96]{};

// The jets on surfaces (GpuFxQueueJetWash): reports merged by place into impacts (under eventLock), each emitting while
// it is reported (TickNative, SpawnJetWashes).
constexpr int kMostImpacts=32;
constexpr ULONGLONG kImpactHoldMs=250;
struct JetImpact { JetWashEvent e{};JetWashDebt debt{};ULONGLONG ms=0;bool live=false; };
JetImpact impacts[kMostImpacts]{};
JetWashDescs jetDescs{};
Rng jetRng{0x7E7A5A11u};
std::atomic<unsigned> jetReports{0},jetParticles{0};

// Weapon fields (docs/re/gpufx-re.md, layers): the owner +0x120, the stock muzzle effect +0x480 (0x697F85 skips a null
// one), AmmoExplosion +0x8B0, the muzzle list +0x1D0 / count +0x1E0, stride 0xF0, an entry's forward +0x70 and
// position +0x80.
// AmmoSpeed +0x894 (m a frame) and AmmoDamage +0x89C (the SGO's, vehmix.h) size the shot (gpufx_layers.h ShotPower).
constexpr std::size_t kWeaponOwner=0x120,kWeaponMuzzleEffect=0x480,kWeaponBlast=0x8B0,kWeaponMuzzles=0x1D0,
    kWeaponMuzzleCount=0x1E0,kMuzzleStride=0xF0,kMuzzleForward=0x70,kMuzzlePosition=0x80,
    kWeaponDamage=0x89C,kWeaponInterval=0x36C;

// The vehicle this machine's player looks out of through its sight or in first person, as of this tick (game thread);
// RoundEvent, on whatever thread fires, only compares its owner with it.
std::atomic<const void*> aimedVehicle{nullptr};
shot::Descs shotDescs{};
constexpr std::size_t kHumanVehicle=kHumanVehicleCtrl-sizeof(void*);
const void* AimedVehicle() noexcept {
    __try {
        unsigned char* const human=PlayerHuman();
        if(!human || !Readable(human,kHumanVehicle+8))return nullptr;
        auto* const v=At<unsigned char*>(human,kHumanVehicle);
        if(!v || !KnownVehicle(v))return nullptr;
        if(SightZoomRaised(v) || SightZoomMounted(v))return v;
        for(unsigned i=0;i<SeatCount(v);++i) {
            const unsigned char* const seat=SeatAt(v,i);
            if(SeatRider(seat)==Rider::player && At<void*>(seat,kSeatRider)==human)return FirstPersonVehicleView(v,i) ? v : nullptr;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    return nullptr;
}

// The calibre of a vehicle's sample gun (gun_punch.h); 0 for any other weapon, and with the setting off.
float PunchCalibre(const unsigned char* weapon,float speed) noexcept {
    if(!optPunch.load(std::memory_order_relaxed))return 0.0f;
    std::size_t length=0;
    const wchar_t* const file=WeaponFile(weapon,&length);
    return file ? punch::CalibreOn(weapon,{file,length},speed) : 0.0f;
}
// The same factory names and game parameters as rounds.cpp and vehsound.cpp.
// Never replace a laser, flame or maser's native muzzle with a powder burst.
bool RoundEvent(const unsigned char* weapon,ShotEvent& e,bool& heatOnly) noexcept {
    RoundModel model{};
    if(!ReadRound(weapon,&model) || EnergyWeapon(model.style) || !model.label || !model.rtti)return false;
    const bool vehicle=KnownVehicle(At<const void*>(weapon,kWeaponOwner));
    if(vehicle) {
        e.hull=At<const void*>(weapon,kWeaponOwner);e.gun=weapon;
        e.control=At<const void*>(e.hull,edf::kSelfCtrl);
    }
    if(std::strcmp(model.label,"FLAME")==0) {
        e.flame=true;e.blast=kCannonBlast;return true;
    }
    const float burst=At<float>(weapon,kWeaponBlast),damage=At<float>(weapon,kWeaponDamage);
    if(!std::isfinite(burst) || !std::isfinite(damage) || damage<0.f || (model.lobbed && model.speed<0.4f))return false;
    const bool gun=std::strcmp(model.label,"GUN")==0;
    const bool shell=std::strcmp(model.label,"CANNON")==0 || model.lobbed;
    const bool motor=model.kind==RoundKind::rocket || model.kind==RoundKind::homing;
    // A sample gun is a gun whatever its round is called: the GDF-005's bursting shell is a "FLAK".
    const float calibre=vehicle ? PunchCalibre(weapon,model.speed) : 0.0f;
    // Identification of an anti-air barrel cannot depend on the optional
    // gun-punch flash profile. Leave its native effect exactly as it was.
    if(vehicle && !calibre && !std::strcmp(model.label,"FLAK") && optSenseHeat.load(std::memory_order_relaxed)) {
        heatOnly=true;e.vehicle=true;e.blast=kCannonBlast;
        e.rapid=At<std::int32_t>(weapon,kWeaponInterval)<=5;
        return true;
    }
    if(!(gun || shell || motor || calibre>0.0f))return false;
    e.rail=std::strcmp(model.rtti,".?AVFactory@SolidBullet01Rail@@")==0;
    e.vehicle=vehicle || e.rail;
    e.blast=ShotPower(burst,damage,model.speed,vehicle,e.launch);
    // The HUD also knows slow grenade rounds and fast missiles. Use their
    // actual category ahead of the speed heuristic.
    if(model.lobbed)e.launch=false;
    if(e.rail){e.launch=false;e.blast=(std::max)(e.blast,7.f);}
    if(motor){e.launch=true;e.blast=burst;}
    e.rapid=vehicle && !e.launch && !e.rail &&
        (At<std::int32_t>(weapon,kWeaponInterval)<=5 || (gun && e.blast<kCannonBlast));
    if(e.rapid)e.blast=std::clamp(e.blast,kCannonBlast,6.f);
    // A sample gun (gun_punch.h): its fire and bend by its calibre alone (gpufx_shot.h), a slow shell a gun's shot too.
    if(calibre>0.0f) {
        e.calibre=calibre;e.launch=false;e.blast=(std::max)(e.blast,kCannonBlast);
        e.cycle=static_cast<float>((std::max)(At<std::int32_t>(weapon,kWeaponInterval),0))/60.0f;
        e.aimed=aimedVehicle.load(std::memory_order_relaxed)==At<const void*>(weapon,kWeaponOwner);
    }
    return e.blast>=kCannonBlast;
}

// Consolidate only the long-lived layers. Never read through source; the
// queue and smoke budget contain no pointer to a live game object to follow.
void PushShotLocked(ShotEvent& e,const void* source,unsigned emitter,ULONGLONG now,bool heatOnly) noexcept {
    if(heatOnly){shotQueue[shotQueued++]={e,true};return;}
    RecentShot* slot=&recentShots[0];
    for(auto& r:recentShots) {
        if(r.source==source && r.emitter==emitter){slot=&r;break;}
        if(r.ms<slot->ms)slot=&r;
    }
    e.repeat=source && slot->source==source && slot->emitter==emitter &&
        now-slot->ms<static_cast<ULONGLONG>(kShotRefire*1000.0f);
    if(!e.repeat)*slot=RecentShot{source,emitter,now};
    shotQueue[shotQueued++]={e,false};
}

void QueueShot(ShotEvent& e,const void* source,unsigned emitter) noexcept {
    if(!PrepareShot(e))return;
    const ULONGLONG now=GameMs();
    AcquireSRWLockExclusive(&eventLock);
    if(shotQueued+shotReserved<kQueueMost)PushShotLocked(e,source,emitter,now,!optLayers.load(std::memory_order_relaxed));
    else layerQueueFull.fetch_add(1,std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&eventLock);
}

// Enemy units instantiate projectiles directly. The factory relay passes the
// accepted matrix and BulletCreateInfo; use only reviewed solid/shell classes
// (rounds.cpp kClasses, enemy_control_projectile_native.h kProjectileScalar32).
void EnemyShot(const float* matrix,const void* factory,const void* descriptor) noexcept {
    if(!optLayers.load(std::memory_order_relaxed) && !optSenseHeat.load(std::memory_order_relaxed))return;
    __try {
        if(!Readable(factory,8) || !Readable(matrix,64) || !Readable(descriptor,0xB4))return;
        const auto table=At<const unsigned char*>(factory,0);
        if(table==image+0x17A12F0) {
            ShotEvent flame{};flame.flame=true;flame.blast=kCannonBlast;
            std::memcpy(flame.pos,matrix+12,sizeof(flame.pos));std::memcpy(flame.dir,matrix+8,sizeof(flame.dir));
            QueueShot(flame,At<const void*>(descriptor,0x38),0);return;
        }
        const bool rail=table==image+0x17A3ED0;
        const bool solid=table==image+0x17A3E90;
        if(!solid && !rail && table!=image+0x17A4440 && table!=image+0x17A1688 && table!=image+0x17A16C8)return;
        const float speed=At<float>(descriptor,0x94),burst=At<float>(descriptor,0xB0);
        if(!std::isfinite(speed) || speed<0.4f || !std::isfinite(burst) || !(burst>=kCannonBlast || rail || solid))return;
        ShotEvent e{};
        e.vehicle=true;e.rail=rail;e.rapid=solid && burst<kCannonBlast;
        e.blast=rail ? (std::max)(burst,7.f) : (std::max)(burst,kCannonBlast);
        std::memcpy(e.pos,matrix+12,sizeof(e.pos));std::memcpy(e.dir,matrix+8,sizeof(e.dir));
        QueueShot(e,At<const void*>(descriptor,0x38),static_cast<unsigned>(table-image));
    } __except(EXCEPTION_EXECUTE_HANDLER) { Log("GPUFX enemy shot: unreadable emitter"); }
}


// EffectGenUtil::Explosion 0x2E5ED0: its head hook (the 15-byte prologue, no relative instructions). Stock fireball
// ParticleObjects are kept (and rendered on GPU via GpuFxNative when enabled), with their InitParam@ParticleObject
// lifetime (+0x38/+0x3C frames) clamped to ~4 s (240 frames) at the two creation sites 0x2E690F (ParticleObject ctor
// 0x301110) and 0x2E6F94 (ParticleObject spawn 0x844C0).
constexpr unsigned kExplosion=0x2E5ED0;
constexpr unsigned char kExplosionSig[]={0x48,0x8B,0xC4,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57};
constexpr unsigned kExplosionLoop=0x2E68BC,kExplosionExtra=0x2E6F75;
constexpr unsigned char kLoopJe[]={0x0F,0x84,0xB2,0x03,0x00,0x00};
constexpr unsigned char kExtraJe[]={0x0F,0x84,0x55,0x01,0x00,0x00};
constexpr unsigned kExplosionCtorSite=0x2E690F,kParticleCtor=0x301110;
constexpr unsigned kExplosionSpawnSite=0x2E6F94,kParticleSpawn=0x844C0;
constexpr int kStockFireballMaxFrames=240;   // ~4.0 s at 60 Hz
// EffectGenUtil::Explosion_Big 0x2E7A30 (egu, pos, dir, size, shake, flag): the same prologue; its smoke card
// 0x2E7A81 -> 0x2E4D90 is NOPed while GpuFxLayers is on (replaced by War Thunder smoke), while Blazing (0x2E7BD4 ->
// 0x2E0B70) fireballs stay stock (on GPU via GpuFxNative).
constexpr unsigned kExplosionBig=0x2E7A30,kBigSmoke=0x2E7A81,kBigPuffs=0x2E7BD4;
constexpr unsigned char kBigSmokeCall[]={0xE8,0x0A,0xD3,0xFF,0xFF},kBigPuffsCall[]={0xE8,0x97,0x8F,0xFF,0xFF};
constexpr unsigned char kNop5[]={0x90,0x90,0x90,0x90,0x90};
using ExplosionFn=void(__fastcall*)(void*,const float*,const float*,float,float,const float*,float);
using ExplosionBigFn=void(__fastcall*)(void*,const float*,const float*,float,float,unsigned char);
using ParticleCtorFn=void*(__fastcall*)(void*,unsigned char*);
using ParticleSpawnFn=void*(__fastcall*)(void*,void*,const void*,unsigned char*);
ExplosionFn explosionNext=nullptr;
ExplosionBigFn explosionBigNext=nullptr;

void ClampFireballParam(unsigned char* param) noexcept {
    if(!optLayers.load(std::memory_order_relaxed) || !param)return;
    __try {
        if(!Readable(param+0x38,8,true))return;
        auto* const lifeMin=reinterpret_cast<std::int32_t*>(param+0x38);
        auto* const lifeMax=reinterpret_cast<std::int32_t*>(param+0x3C);
        if(*lifeMin>kStockFireballMaxFrames)*lifeMin=kStockFireballMaxFrames;
        if(*lifeMax>kStockFireballMaxFrames)*lifeMax=kStockFireballMaxFrames;
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

void* __fastcall ExplosionParticleCtorHook(void* self,unsigned char* param) {
    ClampFireballParam(param);
    return reinterpret_cast<ParticleCtorFn>(image+kParticleCtor)(self,param);
}

void* __fastcall ExplosionParticleSpawnHook(void* mgr,void* out,const void* mat,unsigned char* param) {
    ClampFireballParam(param);
    return reinterpret_cast<ParticleSpawnFn>(image+kParticleSpawn)(mgr,out,mat,param);
}

void QueueBlast(const float* pos,float radius) noexcept {
    BlastEvent blast{};
    if(!(radius>0.0f) || !std::isfinite(radius))return;
    __try {
        if(!Readable(pos,sizeof(blast.pos)))return;
        std::memcpy(blast.pos,pos,sizeof(blast.pos));
    } __except(EXCEPTION_EXECUTE_HANDLER) { return; }
    if(!std::isfinite(blast.pos[0]) || !std::isfinite(blast.pos[1]) || !std::isfinite(blast.pos[2]))return;
    blast.radius=radius;
    // Native visual explosions also run for this peer's replay of remote shots and on non-diggable surfaces.
    // Only the extra particle layers depend on GpuFx; the native explosion continues through its trampoline.
    QueueGroundScorch(blast.pos,radius);
    // Its shock wave (GatherAir): with the air on, whether or not the layers draw the blast.
    if(optAir.load(std::memory_order_relaxed)) {
        AcquireSRWLockExclusive(&eventLock);
        if(airBlastQueued<kMostBlastAir)airBlastQueue[airBlastQueued++]=blast;
        ReleaseSRWLockExclusive(&eventLock);
    }
    const bool heatOnly=!optLayers.load(std::memory_order_relaxed);
    if(heatOnly && !optSenseHeat.load(std::memory_order_relaxed))return;
    AcquireSRWLockExclusive(&eventLock);
    if(blastQueued<kQueueMost)blastQueue[blastQueued++]={blast,heatOnly};
    else layerQueueFull.fetch_add(1,std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&eventLock);
}

void __fastcall ExplosionHook(void* egu,const float* pos,const float* dir,float size,float shake,const float* color,float light) {
    QueueBlast(pos,ExplosionRadius(size));      // size = radius / 5 (gpufx_layers.h)
    explosionNext(egu,pos,dir,size,shake,color,light);
}

void __fastcall ExplosionBigHook(void* egu,const float* pos,const float* dir,float size,float shake,unsigned char flag) {
    QueueBlast(pos,ExplosionBigRadius(size));   // size = radius / 70 (gpufx_layers.h)
    explosionBigNext(egu,pos,dir,size,shake,flag);
}

// A head hook over the 15-byte prologue kExplosionSig (no relative instructions in it): the trampoline runs those bytes
// and jumps back; nullptr when the bytes differ or the patch fails.
template<std::size_t N> void* HookPrefix(unsigned rva,const void* hook,const unsigned char (&signature)[N]) noexcept {
    static_assert(N>=14);
    if(!Matches(rva,signature,sizeof(signature)))return nullptr;
    unsigned char trampoline[sizeof(signature)+14];
    std::memcpy(trampoline,signature,sizeof(signature));
    const unsigned char jump[6]={0xFF,0x25,0,0,0,0};
    std::memcpy(trampoline+sizeof(signature),jump,6);
    const auto back=reinterpret_cast<std::uintptr_t>(image+rva+sizeof(signature));
    std::memcpy(trampoline+sizeof(signature)+6,&back,8);
    void* const code=edf::AllocateNearCode(image+rva,trampoline,sizeof(trampoline));
    if(!code)return nullptr;
    unsigned char patch[sizeof(signature)];std::memset(patch,0x90,sizeof(patch));
    std::memcpy(patch,jump,6);
    const auto target=reinterpret_cast<std::uintptr_t>(hook);
    std::memcpy(patch+6,&target,8);
    if(!edf::PatchCode(image+rva,signature,patch,sizeof(patch))) {
        VirtualFree(code,0,MEM_RELEASE);
        return nullptr;
    }
    return code;
}

void* HeadHook(unsigned rva,const void* hook) noexcept {
    return HookPrefix(rva,hook,kExplosionSig);
}


// Install the observers even when the replacement particle layers are disabled. Their stock-particle patches
// are applied separately by Tick. A mismatched Explosion_Big stays stock.
bool InstallBlastHooks() noexcept {
    if(!Matches(kExplosionLoop,kLoopJe,sizeof(kLoopJe)) || !Matches(kExplosionExtra,kExtraJe,sizeof(kExtraJe)))return false;
    void* const code=HeadHook(kExplosion,reinterpret_cast<const void*>(&ExplosionHook));
    if(!code)return false;
    explosionNext=reinterpret_cast<ExplosionFn>(code);
    bool changed=false;
    const bool clampCtor=edf::RedirectCall(image+kExplosionCtorSite,image+kParticleCtor,reinterpret_cast<void*>(&ExplosionParticleCtorHook),changed);
    const bool clampSpawn=edf::RedirectCall(image+kExplosionSpawnSite,image+kParticleSpawn,reinterpret_cast<void*>(&ExplosionParticleSpawnHook),changed);
    Log("GPUFX layers: Explosion hook EDF+%X (stock fireball clamped <=%d frames: ctor=%d spawn=%d)",kExplosion,kStockFireballMaxFrames,clampCtor,clampSpawn);
    if(Matches(kBigSmoke,kBigSmokeCall,sizeof(kBigSmokeCall)) && Matches(kBigPuffs,kBigPuffsCall,sizeof(kBigPuffsCall))) {
        if(void* const big=HeadHook(kExplosionBig,reinterpret_cast<const void*>(&ExplosionBigHook))) {
            explosionBigNext=reinterpret_cast<ExplosionBigFn>(big);
            Log("GPUFX layers: Explosion_Big hook EDF+%X",kExplosionBig);
        }
    }
    if(!explosionBigNext)Log("GPUFX layers: Explosion_Big EDF+%X not as expected; it stays stock",kExplosionBig);
    return true;
}

// Stock explosion fireballs stay on (clamped to ~4 s, rendered on GPU via GpuFxNative); only Explosion_Big's old smoke
// card is patched out while GpuFxLayers provides the 8-9 s War Thunder smoke.
bool layersPatched=false;
void ApplyLayerPatches(bool on) noexcept {
    if(!explosionNext || on==layersPatched)return;
    bool smoke=true;
    if(explosionBigNext) {
        smoke=on ? edf::PatchCode(image+kBigSmoke,kBigSmokeCall,kNop5,sizeof(kNop5)) : edf::PatchCode(image+kBigSmoke,kNop5,kBigSmokeCall,sizeof(kNop5));
    }
    layersPatched=on;
    Log("GPUFX layers %s: stock fireballs kept (<=%df), big smoke card %s (%d)",on ? "on" : "off",kStockFireballMaxFrames,on ? "off" : "back",smoke);
}

int WorldLive() noexcept;   // the world clouds' puffs (below): not counted against the effects' budget

// The camera's stand-in for the lod (the game thread has no camera): the player.
bool ListenerPosition(float* out) noexcept {
    const unsigned char* h=PlayerHuman();
    if(!h || !Readable(h,edf::kPosition+12))return false;
    std::memcpy(out,h+edf::kPosition,12);
    return true;
}

#include "atmosphere_runtime.inc"
#include "local_atmosphere.inc"

// Keep native scene queries off the event hooks. At most one short vertical
// contact query per burst, only on the game thread and only for close events.
// Distant, air and over-budget events still have their own smoke and shock wave.
int BlastSurface(const BlastEvent& e,float& y) noexcept {
    const float band=std::clamp(0.25f+e.radius*0.16f,0.3f,3.0f);
    const float x=e.pos[0],z=e.pos[2];
    float floorY=0.0f,seaY=0.0f;
    const bool floorHit=ScorchGroundAt(x,e.pos[1]+0.35f,z,e.pos[1]-band,&floorY);
    const bool water=(floorHit && waterGrid && waterGrid->PondAt(x,floorY,z,seaY)) || SeaAt(x,z,&seaY)==Sea::water;
    if(contact::Wet(e.pos[1],band,floorHit,floorY,water,seaY)) {
        y=seaY;
        const float at[]{x,seaY,z};
        if(waterGrid)waterGrid->Disturb(at,std::clamp(e.radius*0.17f,0.3f,1.0f));
        return kSurfWater;
    }
    if(!floorHit || !std::isfinite(floorY))return contact::kAir;
    y=floorY;
    return TerrainSurfaceAt(x,z,y);
}

int StrikeSurface(const contact::Strike& hit) noexcept {
    if(hit.armour)return kSurfMetal;
    // A vertical face is not the ground below it. Keep sparks aligned to the
    // recorded face, even on a wall high above the water.
    if(std::fabs(hit.normal[1])<0.45f)return kSurfConcrete;
    float seaY=0.0f;
    if(((waterGrid && waterGrid->PondAt(hit.pos[0],hit.pos[1],hit.pos[2],seaY)) ||
        SeaAt(hit.pos[0],hit.pos[2],&seaY)==Sea::water) && std::fabs(hit.pos[1]-seaY)<0.18f){
        if(waterGrid)waterGrid->Disturb(hit.pos,hit.heavy ? 0.55f : 0.2f);
        return kSurfWater;
    }
    return TerrainSurfaceAt(hit.pos[0],hit.pos[2],hit.pos[1]);
}

// The two local cameras may be nowhere near their riders. Use this
// step's snapshot only, independent of air simulation / cloud settings.
void DecorationCameras(decor::Cameras& out) noexcept {
    unsigned char* players[2]{};
    int n=LocalPlayers(players,2);
    if(!n && (players[0]=PlayerHuman())!=nullptr)n=1;
    for(int i=0;i<n;++i) {
        const auto* human=players[i];
        if(!Readable(human,edf::kPosition+12)){out.count=0;return;}
        const auto before=out.count;
        out.Add(reinterpret_cast<const float*>(human+edf::kPosition));
        if(out.count==before){out.count=0;return;}
        float eye[3]{},dir[3]{};
        if(CameraRayOf(human,eye,dir) || (n==1 && CameraRay(eye,dir)))out.Add(eye);
    }
}
decor::Stats decorations;
ULONGLONG decorLogged=0;

void SpawnLayers(bool draw,const decor::Views& views={}) noexcept {
    if(draw && !layerDescs.Ready())layerDescs=RegisterLayers(*pool);
    draw=draw && layerDescs.Ready();
    LayerInput<ShotEvent> shots[kQueueMost];LayerInput<BlastEvent> blasts[kQueueMost];CollapseEvent collapses[kCollapseQueueMost];
    AcquireSRWLockExclusive(&eventLock);
    std::size_t ns=shotQueued,nb=blastQueued;
    const contact::Queue strikes=strikeQueue;
    strikeQueue.count=0;
    std::memcpy(shots,shotQueue,ns*sizeof(*shots));std::memcpy(blasts,blastQueue,nb*sizeof(*blasts));
    shotQueued=blastQueued=0;
    const std::size_t nc=collapseQueue.Take(collapses);
    ShockRingEvent rings[kRingQueueMost];
    const std::size_t nr=ringQueued;
    std::memcpy(rings,ringQueue,nr*sizeof(ShockRingEvent));ringQueued=0;
    ReleaseSRWLockExclusive(&eventLock);
    if(ns==0 && nb==0 && nc==0 && nr==0 && !strikes.count)return;
    float eye[3]{};
    const bool haveEye=ListenerPosition(eye);
    auto lodAt=[&](const float* p){
        float d=0.0f;
        if(haveEye)d=std::sqrt(DistanceToEither(p,eye));
        return LayerLod(d,pool->Live()-WorldLive(),kEffectsBudget);
    };
    // A barrage (many blasts in one frame): past the first 24, each one thinner, so a frame never spawns more than
    // about a frame's worth of the budget.
    unsigned made=0;
    const auto closeToEye=[&](const float* p,float reach){
        return !haveEye || DistanceToEither(p,eye)<=reach*reach;
    };
    // Consume heat even when the renderer, a layer or the descriptor pool
    // is unavailable. Only visible events count against the visual budgets.
    std::size_t visible=0;
    for(std::size_t i=0;i<nb;++i) {
        const BlastEvent& blast=blasts[i].event;
        // Deposit the pressure/thermal impulse once, even outside all
        // camera budgets. The local grid still resolves the hot core.
        const float scale=std::clamp(blast.radius,1.f,75.f);
        windflow::runtime::Inject(blast.pos,scale,nullptr,0.f,(std::min)(18.f,scale*.8f),scale*.43f);
        if(closeToEye(blast.pos,500.f))
            heatfield::current.Add(blast.pos,std::clamp(blast.radius,1.f,30.f),1.f,3.f,nullptr,0,heatfield::Source::blast);
        if(draw && !blasts[i].heatOnly) {
            if(i!=visible)blasts[visible]=blasts[i];
            ++visible;
        }
    }
    nb=visible;visible=0;
    for(std::size_t i=0;i<ns;++i) {
        const ShotEvent& e=shots[i].event;
        heatfield::Radiation(e,closeToEye(e.pos,e.flame ? 160.f : 300.f));
        const float strength=e.flame ? 1.f : e.rapid ? .12f : .75f;
        windflow::runtime::Inject(e.pos,e.flame ? 3.f : 2.f,e.dir,2.5f*strength,3.f*strength);
        if(draw && !shots[i].heatOnly) {
            if(i!=visible)shots[visible]=shots[i];
            ++visible;
        }
    }
    ns=visible;
    if(!draw)return;
    if(!jetDescs.Ready())jetDescs=RegisterJetWash(*pool);
    const bool sample=(nb || strikes.count) && jetDescs.Ready() && MapRayReady();
    int blastBudget=12,hitBudget=12;
    for(std::size_t i=0;i<nb;++i) {
        const BlastEvent& blast=blasts[i].event;
        float lod=lodAt(blast.pos);
        if(i>=24)lod*=0.35f;
        float surfaceY=blast.pos[1];
        float film=0.f;
        int material=contact::kAir;
        if(sample && blastBudget && blast.radius>0.2f && closeToEye(blast.pos,650.0f)) {
            --blastBudget;
            material=BlastSurface(blast,surfaceY);
            film=water::SurfaceAt(blast.pos[0],surfaceY,blast.pos[2]).film;
            if(material!=contact::kAir && material!=kSurfWater && optLights.load(std::memory_order_relaxed)) {
                // Secondary diffuse emitter at the actual contact, separate from the native flash.
                const float albedo=material==kSurfSnow ? .78f : material==kSurfSand ? .55f :
                    contact::Hard(material) ? .36f : .22f;
                const float energy=albedo*(1.f-.52f*film)*std::clamp(blast.radius*.09f,.05f,1.f);
                const float colour[3]{energy,energy*(material==kSurfGrass ? .69f : .5f),
                    energy*(material==kSurfSnow ? .39f : .18f)};
                const float patch[3]{blast.pos[0],surfaceY+.22f,blast.pos[2]};
                bouncePool.Push(patch,std::clamp(blast.radius*1.65f,2.f,65.f),colour,.68f,lights::Curve::flash);
            }
            if(blast.radius>=3.0f && material!=kSurfWater && closeToEye(blast.pos,160.0f)) {
                const float up[3]{0.0f,1.0f,0.0f};
                const float size=BlastScale((std::min)(blast.radius,40.0f));
                GpuFxQueueHeatHaze(blast.pos,up,0.4f*size,0.85f*size,1050.0f);
            }
        }
        const auto grit=material!=contact::kAir && material!=kSurfWater && material!=kSurfSnow ?
            views.At(blast.pos,blast.radius,&decor::Stats::grit) : decor::Filter{};
        made+=static_cast<unsigned>(contact::Blast(*pool,layerDescs,jetDescs,layerRng,blast,lod,material,surfaceY,film,grit));
    }
    for(int i=0;jetDescs.Ready() && i<strikes.count;++i) {
        const contact::Strike& hit=strikes.hits[i];
        if(!closeToEye(hit.pos,hit.heavy ? 300.0f : 130.0f))continue;
        if(!hit.armour) {
            if(!sample || !hitBudget)continue;
            --hitBudget;
        }
        const float film=std::fabs(hit.normal[1])<.45f ? 0.f : water::SurfaceAt(hit.pos[0],hit.pos[1],hit.pos[2]).film;
        made+=static_cast<unsigned>(contact::Emit(*pool,layerDescs,jetDescs,contactRng,hit,lodAt(hit.pos),StrikeSurface(hit),film));
        if(hit.heavy && optLights.load(std::memory_order_relaxed)) {
            const float sparkCol[3]={2.4f,1.35f,0.55f};
            QueueLight(hit.pos,5.5f,sparkCol,0.055f,static_cast<int>(lights::Curve::flash));
        }
    }
    // Collapse stages: the queue's cap bounds a frame; past the first 16 each one thinner, like a barrage of blasts.
    for(std::size_t i=0;i<nc;++i) {
        if(localWeather && i<8)localWeather->Broken(collapses[i].pos);
        float lod=lodAt(collapses[i].pos);
        if(i>=16)lod*=0.5f;
        const auto& c=collapses[i];
        const float reach=.5f*(std::fabs(c.footprint[0])+std::fabs(c.footprint[1]));
        made+=static_cast<unsigned>(SpawnCollapse(*pool,layerDescs,layerRng,c,lod,views.At(c.pos,reach,&decor::Stats::chips)));
    }
    // A hull or aircraft origin is not the ground. Probe at the dust source
    // on the game thread, with a bounded number of short static-world queries.
    unsigned checks=0;
    for(std::size_t i=0;i<ns;++i) {
        ShotEvent& e=shots[i].event;
        if(e.flame) {
            // Keep the native stream and damage. Its first metres heat and push air.
            if(closeToEye(e.pos,160.f))
                GpuFxQueueHeatHaze(e.pos,e.dir,1.1f,5.f,1480.f);
            continue;
        }
        float lod=lodAt(e.pos);
        if(i>=24)lod*=0.35f;
        if(!e.repeat && (e.vehicle || e.launch) && checks<24 && lod>0.f) {
            ++checks;
            const float x=e.pos[0]+2.f*e.dir[0],z=e.pos[2]+2.f*e.dir[2];
            const float reach=e.calibre>0.f ? shot::DustReach(e.calibre) : DustReach(e);
            float floorY=0.f,sea=0.f,level=0.f;
            const bool floor=ScorchGroundAt(x,e.pos[1],z,e.pos[1]-reach,&floorY);
            const bool hasSea=SeaAt(x,z,&sea)==Sea::water;
            const auto local=water::SurfaceAt(x,floor ? floorY : e.pos[1],z);
            const bool soaked=water::LiquidAt(local,floor,floorY,e.pos[1],.1f,hasSea,sea,level);
            if(soaked && level>=e.pos[1]-reach) {
                const float energy=water::Unit(1.f-(e.pos[1]-level)/(std::max)(reach,.1f));
                const float impulse=energy*water::Unit(e.calibre>0 ? e.calibre/92.f : e.blast/9.f);
                const float at[]{x,level,z};
                water::Touch(at,impulse*.8f);
                made+=static_cast<unsigned>(contact::MuzzleSpray(*pool,jetDescs,jetRng,e,level,impulse,lod));
            } else if(floor && !(hasSea && sea>floorY)) {
                e.ground=floorY;
                const int mat=TerrainSurfaceAt(x,z,floorY);
                const float loose=mat==kSurfSand ? 1.35f : contact::Hard(mat) ? .16f : mat==kSurfGrass ? .4f : 1.f;
                e.dustYield=mat==kSurfWater ? 0.f : loose*water::DryDust(local.film);
                e.dustLife=DustLifetime(mat==kSurfSand,contact::Hard(mat),local.film);
                const float film=water::Response(local.film,false).water;
                const float gap=water::Unit(1.f-(e.pos[1]-floorY)/(std::max)(reach,.1f));
                if(film>0.f)made+=static_cast<unsigned>(contact::MuzzleSpray(*pool,jetDescs,jetRng,e,floorY,film*gap,lod));
            }
        }
        if(e.calibre>0.f) {
            if(!shotDescs.Ready())shotDescs=shot::Register(*pool);
            if(shotDescs.Ready())made+=static_cast<unsigned>(shot::Spawn(*pool,shotDescs,layerDescs,layerRng,e,lod));
            const float seen=e.aimed ? shot::kAimedSize : 1.0f;
            if(optHeat.load(std::memory_order_relaxed)) {
                const ULONGLONG now=GameMs();
                AcquireSRWLockExclusive(&eventLock);
                shockTable.Fire(e.pos,e.dir,e.calibre,seen,now);
                ReleaseSRWLockExclusive(&eventLock);
            }
            if(i<32 && lod>0.f && optLights.load(std::memory_order_relaxed)) {
                const float col[3]={3.8f*seen,1.8f*seen,0.62f*seen};
                QueueLight(e.pos,shot::LightRadius(e.calibre),col,shot::LightLife(e.calibre,e.cycle),static_cast<int>(lights::Curve::flash));
            }
            continue;
        }
        made+=static_cast<unsigned>(SpawnShot(*pool,layerDescs,layerRng,e,lod));
        if(i<32 && !e.launch && e.vehicle && lod>0.f) {
            const float size=ShotScale(e);
            GpuFxQueueHeatHaze(e.pos,e.dir,0.58f*size,3.8f*size,560.f+425.f*size);
            if(optLights.load(std::memory_order_relaxed)) {
                const float col[3]={e.rail ? 1.4f : 3.6f, e.rail ? 2.4f : 1.75f, e.rail ? 4.4f : 0.65f};
                const float rad=std::clamp(4.0f+4.2f*size,6.0f,28.0f);
                const float ttl=e.rapid ? 0.065f : 0.115f;
                const auto qx=static_cast<std::uint64_t>(static_cast<std::int64_t>(e.pos[0]*0.5f))&0xFFFFFull;
                const auto qz=static_cast<std::uint64_t>(static_cast<std::int64_t>(e.pos[2]*0.5f))&0xFFFFFull;
                const std::uint64_t tag=e.rapid ? (0x4D5A000000000000ull|(qx<<20)|qz) : 0ull;
                QueueLight(e.pos,rad,col,ttl,static_cast<int>(lights::Curve::flash),tag);
            }
        }
    }
    for(std::size_t i=0;i<nr;++i) {
        const auto& ring=rings[i];
        const auto s=water::SurfaceAt(ring.pos[0],ring.ground,ring.pos[2]);
        made+=static_cast<unsigned>(SpawnShockRing(*pool,layerDescs,layerRng,ring,lodAt(ring.pos),s.Wet() ? 0.f : water::DryDust(s.film)));
    }
    layerShots.fetch_add(static_cast<unsigned>(ns),std::memory_order_relaxed);
    layerBlasts.fetch_add(static_cast<unsigned>(nb),std::memory_order_relaxed);
    layerParticles.fetch_add(made,std::memory_order_relaxed);
}

// The explosion model's puffs (QueueModelPuff, blast_effects.cpp): a bounded queue under eventLock, spawned each tick.
constexpr std::size_t kModelPuffMost=256;
ModelPuffEvent modelPuffs[kModelPuffMost];std::size_t modelPuffCount=0;
void SpawnModelPuffs(const decor::Views& views) noexcept {
    if(!layerDescs.Ready())return;
    ModelPuffEvent taken[kModelPuffMost];
    AcquireSRWLockExclusive(&eventLock);
    const std::size_t n=modelPuffCount;
    std::memcpy(taken,modelPuffs,n*sizeof(ModelPuffEvent));
    modelPuffCount=0;
    ReleaseSRWLockExclusive(&eventLock);
    if(!n)return;
    float eye[3]{};
    const bool haveEye=ListenerPosition(eye);
    unsigned made=0;
    for(std::size_t i=0;i<n;++i) {
        ModelPuffEvent& e=taken[i];
        if(e.kind==ModelPuff::inflow) {
            const auto s=water::SurfaceAt(e.pos[0],e.pos[1],e.pos[2]);
            if(s.Wet())continue;
            e.size*=1.f-s.film;
        }
        if(e.kind==ModelPuff::fireball || e.kind==ModelPuff::flame) {
            const float r=std::clamp(e.spread+e.size,1.f,18.f);
            if(!haveEye || DistanceToEither(e.pos,eye)<(6.f*r+60.f)*(6.f*r+60.f))
                heatfield::current.Add(e.pos,r,.78f,1.35f,nullptr,0,heatfield::Source::flame);
        }
        float d=0.0f;
        if(haveEye){const float x=e.pos[0]-eye[0],y=e.pos[1]-eye[1],z=e.pos[2]-eye[2];d=std::sqrt(x*x+y*y+z*z);}
        const auto scales=e.ornament ? views.At(e.pos,2.f*e.spread,&decor::Stats::scales) : decor::Filter{};
        made+=static_cast<unsigned>(SpawnModelPuff(*pool,layerDescs,layerRng,e,LayerLod(d,pool->Live()-WorldLive(),kEffectsBudget),haveEye ? eye : nullptr,scales));
    }
    layerParticles.fetch_add(made,std::memory_order_relaxed);
}

void SpawnJetWashes(float dt,const decor::Views& views) noexcept {
    if(!jetDescs.Ready())jetDescs=RegisterJetWash(*pool);
    if(!jetDescs.Ready() || !(dt>0.0f))return;
    JetImpact now[kMostImpacts];
    const ULONGLONG ms=GameMs();
    AcquireSRWLockExclusive(&eventLock);
    for(JetImpact& i:impacts)if(i.live && ms-i.ms>kImpactHoldMs)i.live=false;
    std::memcpy(now,impacts,sizeof(now));
    ReleaseSRWLockExclusive(&eventLock);
    float eye[3]{};
    const bool haveEye=ListenerPosition(eye);
    unsigned made=0;
    for(int k=0;k<kMostImpacts;++k) {
        JetImpact& i=now[k];
        if(!i.live)continue;
        float d=0.0f;
        if(haveEye)d=std::sqrt(DistanceToEither(i.e.at,eye));
        const auto s=water::SurfaceAt(i.e.at[0],i.e.at[1],i.e.at[2]);
        if(i.e.normal[1]>.45f && s.Wet() && s.water>=i.e.at[1]-.015f) {
            i.e.surface=kSurfWater;
            i.e.at[1]=s.water;
        }
        if(i.e.surface==kSurfWater && d<24.f)water::Touch(i.e.at,.45f*i.e.strength);
        const float film=i.e.normal[1]>.45f ? s.film : 0.f;
        made+=static_cast<unsigned>(SpawnJetWash(*pool,jetDescs,jetRng,i.e,dt,LayerLod(d,pool->Live()-WorldLive(),kEffectsBudget),i.debt,film,&views));
    }
    // The debts back (the fractions carried to the next frame).
    AcquireSRWLockExclusive(&eventLock);
    for(int k=0;k<kMostImpacts;++k)if(impacts[k].live && now[k].live)impacts[k].debt=now[k].debt;
    ReleaseSRWLockExclusive(&eventLock);
    contactElapsed=(std::min)(.1f,contactElapsed+dt);
    if(!wakePeriod || wakePeriod!=stepobj::Period()) {
        made+=static_cast<unsigned>(air::SpawnContacts(*pool,jetDescs,jetRng,contactElapsed,
                                     LayerLod(0.0f,pool->Live()-WorldLive(),kEffectsBudget),views));
        contactElapsed=0.f;
    }
    jetParticles.fetch_add(made,std::memory_order_relaxed);
}

void RegisterDescs() noexcept {
    if(deskFixed>=0)return;
    Desc fixed{};
    fixed.lifeMin=fixed.lifeMax=1e9f;fixed.sizeMin=fixed.sizeMax=1.0f;fixed.drag=0.0f;fixed.buoyancy=0.0f;fixed.windFollow=0.0f;
    fixed.spin=0.0f;fixed.frameRate=6.0f;fixed.soft=2.0f;
    fixed.color0[0]=fixed.color0[1]=fixed.color0[2]=0.7f;fixed.color1[0]=fixed.color1[1]=fixed.color1[2]=0.7f;
    fixed.alpha=Curve::Constant(0.95f);
    deskFixed=pool->Register(fixed);
    Desc puff{};
    puff.lifeMin=6.0f;puff.lifeMax=9.0f;puff.sizeMin=1.2f;puff.sizeMax=2.0f;
    puff.size=Curve{};puff.size.Add(0.0f,1.0f);puff.size.Add(1.0f,3.5f);
    puff.alpha=Curve{};puff.alpha.Add(0.0f,0.0f);puff.alpha.Add(0.08f,0.8f);puff.alpha.Add(0.6f,0.45f);puff.alpha.Add(1.0f,0.0f);
    puff.colorMix=Curve{};puff.colorMix.Add(0.0f,0.0f);puff.colorMix.Add(1.0f,1.0f);
    puff.color0[0]=0.35f;puff.color0[1]=0.33f;puff.color0[2]=0.3f;puff.color1[0]=puff.color1[1]=puff.color1[2]=0.62f;
    puff.drag=0.7f;puff.buoyancy=0.8f;puff.spin=0.5f;puff.soft=2.0f;
    deskPuff=pool->Register(puff);
}

bool PlaceAnchor() noexcept {
    const unsigned char* h=PlayerHuman();
    if(!h || !Readable(h,edf::kPosition+12))return false;
    float pos[3],fwd[3];
    std::memcpy(pos,h+edf::kPosition,sizeof(pos));
    std::memcpy(fwd,h+edf::kMatrix+0x20,sizeof(fwd));
    fwd[1]=0.0f;
    const float len=std::sqrt(fwd[0]*fwd[0]+fwd[2]*fwd[2]);
    if(!(len>1e-3f))return false;
    fwd[0]/=len;fwd[2]/=len;
    for(int a=0;a<3;++a)anchor[a]=pos[a]+fwd[a]*25.0f;
    std::memcpy(anchorFrom,pos,sizeof(anchorFrom));
    ground=pos[1];anchor[1]=ground;
    right[0]=-fwd[2];right[1]=0.0f;right[2]=fwd[0];
    // Three still cards: one in the air (alignment, following the camera), one half under the ground (the soft cut,
    // occlusion by the terrain), one small at eye height off to the left (scale).
    const float zero[3]{};
    const float air[3]{anchor[0],ground+4.0f,anchor[2]};
    pool->Spawn(deskFixed,air,zero,testRng);
    const float half[3]{anchor[0]+right[0]*-6.0f,ground,anchor[2]+right[2]*-6.0f};
    pool->Spawn(deskFixed,half,zero,testRng);
    const float eye[3]{anchor[0]+right[0]*6.0f,ground+1.6f,anchor[2]+right[2]*6.0f};
    pool->Spawn(deskFixed,eye,zero,testRng);
    Log("GPUFX test anchor %.1f %.1f %.1f (player %.1f %.1f %.1f, forward %.2f %.2f)",anchor[0],anchor[1],anchor[2],pos[0],pos[1],pos[2],fwd[0],fwd[2]);
    return true;
}

// GpuFxTest=2: the ultimate strike (the map bar's last strike, airstrike.cpp SupportStrikeAt) 60 m past the test anchor,
// 4 s after it is placed and twice more 6 s apart: the stress picture for the frame rate (docs/re/gpufx-re.md).
int stressFired=0;
ULONGLONG stressAt=0;
void StressStrike(ULONGLONG now) noexcept {
    stressAt=now+6000;++stressFired;
    int strike=-1;
    for(int i=0;i<SupportStrikeCount();++i)if(SupportStrikeUltimate(i))strike=i;
    const float at[3]{anchor[0]+(anchor[0]-anchorFrom[0])*1.4f,ground,anchor[2]+(anchor[2]-anchorFrom[2])*1.4f};
    wchar_t note[128];
    const bool ok=strike>=0 && SupportStrikeAt(strike,at,note,_countof(note));
    Log("GPUFX stress: ultimate strike %d (catalog strike %d) at %.1f %.1f %.1f: %s",stressFired,strike,at[0],at[1],at[2],ok ? "started" : "refused");
}

// ---- the bench (GpuFxTest 3 the look, 4 the load; docs/re/gpufx-re.md "定点对照台") ----
// One launch compares the stock draw and ours on the same effects from the same place: the effects are made at fixed
// points ahead of the player on a fixed beat, and the renderer's switches (GpuFxNative / GpuFxLitA / GpuFxEfs /
// GpuFxLayers) go round a cycle of phases, each logged ("GPUFX bench phase"), so pictures taken through the run pair
// up by phase. The blasts are EffectGenUtil::Explosion (its stock smoke and fire cards, the set 0xA40 among them at a
// middle distance, and its point light); the flashes a weapon effect file's flash played at a point (the pickup
// effect's way, 0x590F10: no weapon, no owner); ours are the layers the same blasts queue.
constexpr unsigned kEffectGenUtil=0x20B2980;   // EffectGenUtil*: made with the mission's scene (0x7004F0), null outside
constexpr unsigned kEfsLoad=0x2ECEC0,kEfsSpawn=0x2EC5C0;
using EfsLoadFn=void(__fastcall*)(void*,const void*);
using EfsSpawnFn=void*(__fastcall*)(void*,void*,void*);
struct BenchPhase { const char* name;int native;bool litA,efs,layers,trails; };
constexpr BenchPhase kLookPhases[]={{"stock",0,false,false,false,false},{"takeover",1,true,true,false,true},
                                    {"takeover+layers",1,true,true,true,true}};
constexpr BenchPhase kLoadPhases[]={{"stock",0,false,false,false,false},{"takeover",1,true,true,false,true},
                                    {"takeover, 0xA40 stock",1,false,true,false,true},{"takeover, trails stock",1,true,true,false,false}};
// The strike bench (GpuFxTest 5): the ultimate strike every 16 s, the set 0xA40 stock and ours by turns each second
// (a strike's cards and lights come some 10-25 s after the call and outlive the next one: phases as long as a strike
// would give each a different part of it; by the second both draw the same fire, and the probe's frame every 5 s, an
// odd count of seconds apart, falls on each in turn: its bucket line says which).
constexpr BenchPhase kStrikePhases[]={{"strike, 0xA40 stock",1,false,true,false,true},{"strike, 0xA40 ours",1,true,true,false,true}};
constexpr ULONGLONG kLookPhaseMs=10000,kLoadPhaseMs=12000,kStrikePhaseMs=1000,kStrikeEveryMs=16000;
// An MSVC std::wstring as the efs loader reads it (const, never grown): the text out of line (capacity past the 7 of
// the small buffer).
struct GameWString { const wchar_t* text;unsigned char pad[8];std::uint64_t size,capacity; };
static_assert(sizeof(GameWString)==0x20);
struct EfsSource { const wchar_t* file;const wchar_t* esb; };
// The flashes (0, 1: efs quads) and the trails (2: ExtLine, the plant's smoke; 3: LocusExtendLine, the tank shell's
// trail; docs/re/gpufx-re.md "trails").
constexpr EfsSource kBenchEfs[]={{L"app:/weapon/effect/v601_tank_cannon.efarc",L"fire01.esb"},
                                 {L"app:/weapon/effect/pale_laser_rifle01.efarc",L"muzzle_flash01.esb"},
                                 {L"app:/object/ev601_plant.efarc",L"smoke.esb"},
                                 {L"app:/weapon/effect/v601_tank_cannon.efarc",L"bullet01.esb"}};
constexpr int kBenchSources=static_cast<int>(std::size(kBenchEfs));
struct Bench {
    bool started=false;ULONGLONG startMs=0;int phase=-1;
    ULONGLONG nextBlast=0,nextEfs=0,nextTrail=0,nextStrike=0;
    // The efs controllers (0x40 bytes each, zeroed: loaded flag, the resource, the instances' weak list, no owner),
    // one per source and mission; never freed (their instances may outlive the mission's Reset and their destructor
    // 0x2EC240 would end them under the efs renderer: a few hundred bytes a mission, bench only).
    unsigned char* efs[kBenchSources]{};bool efsReady[kBenchSources]{};bool efsTried=false;
    unsigned blasts=0,flashes=0,trails=0;
};
Bench bench;

bool CallEfsLoad(void* ctrl,const GameWString* name) noexcept {
    __try { reinterpret_cast<EfsLoadFn>(image+kEfsLoad)(ctrl,name);return true; }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool CallEfsSpawn(void* ctrl,void* out,void* params) noexcept {
    __try { reinterpret_cast<EfsSpawnFn>(image+kEfsSpawn)(ctrl,out,params);return true; }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool CallExplosion(void* egu,const float* pos,const float* dir,float size,const float* color) noexcept {
    __try { reinterpret_cast<ExplosionFn>(image+kExplosion)(egu,pos,dir,size,0.0f,color,1.0f);return true; }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void ReleaseWeak(void* cb) noexcept {
    __try {
        auto* c=static_cast<unsigned char*>(cb);
        if(InterlockedDecrement(reinterpret_cast<volatile LONG*>(c+0xC))==0) {
            using DeleteFn=void(__fastcall*)(void*);
            (*reinterpret_cast<DeleteFn* const*>(c))[1](c);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

void BenchLoadEfs() noexcept {
    bench.efsTried=true;
    for(int i=0;i<kBenchSources;++i) {
        auto* ctrl=static_cast<unsigned char*>(_aligned_malloc(0x40,16));
        bench.efs[i]=ctrl;bench.efsReady[i]=false;
        if(!ctrl)continue;
        std::memset(ctrl,0,0x40);
        GameWString name{};name.text=kBenchEfs[i].file;name.size=std::wcslen(kBenchEfs[i].file);name.capacity=name.size+8;
        const bool called=CallEfsLoad(ctrl,&name);
        bench.efsReady[i]=called && At<void*>(ctrl,0x10)!=nullptr;
        Log("GPUFX bench efs %ls (%ls): %s",kBenchEfs[i].file,kBenchEfs[i].esb,
            bench.efsReady[i] ? "loaded" : called ? "missing; this source stays off" : "load faulted; this source stays off");
    }
}

// One flash of source `i` at `at`, its +z along `fwd` (level), the weak reference given back at once (0x590F10).
void BenchFlash(int i,const float* at,const float* fwd) noexcept {
    if(!bench.efsReady[i])return;
    alignas(16) unsigned char p[0x100]{};
    float* m=reinterpret_cast<float*>(p);
    // Rows: right (up x forward), up, forward, position (w 1).
    m[0]=fwd[2];m[1]=0.0f;m[2]=-fwd[0];m[5]=1.0f;m[8]=fwd[0];m[9]=fwd[1];m[10]=fwd[2];m[12]=at[0];m[13]=at[1];m[14]=at[2];m[15]=1.0f;
    *reinterpret_cast<const wchar_t**>(p+0x80)=kBenchEfs[i].esb;
    *reinterpret_cast<float*>(p+0x88)=1.0f;
    for(int k=0;k<4;++k)reinterpret_cast<float*>(p+0x90)[k]=1.0f;
    *reinterpret_cast<int*>(p+0xA4)=1;*reinterpret_cast<std::uint16_t*>(p+0xA8)=1;*reinterpret_cast<int*>(p+0xAC)=-1;
    *reinterpret_cast<int*>(p+0xB0)=-1;*reinterpret_cast<int*>(p+0xBC)=-1;*reinterpret_cast<int*>(p+0xC0)=-1;
    alignas(16) void* out[2]{};
    if(!CallEfsSpawn(bench.efs[i],out,p)){bench.efsReady[i]=false;Log("GPUFX bench efs %d: spawn faulted; this source stays off",i);return;}
    ++(i>=2 ? bench.trails : bench.flashes);
    if(out[1])ReleaseWeak(out[1]);
}

const BenchPhase* BenchPhaseNow(int& index) noexcept {
    const int test=optTest.load(std::memory_order_relaxed);
    if(test<3 || !bench.started)return nullptr;
    const ULONGLONG now=GameMs();
    if(now<bench.startMs)return nullptr;
    const ULONGLONG span=test==3 ? kLookPhaseMs : test==4 ? kLoadPhaseMs : kStrikePhaseMs;
    const ULONGLONG count=test==3 ? std::size(kLookPhases) : test==4 ? std::size(kLoadPhases) : std::size(kStrikePhases);
    index=static_cast<int>(((now-bench.startMs)/span)%count);
    return test==3 ? &kLookPhases[index] : test==4 ? &kLoadPhases[index] : &kStrikePhases[index];
}

// Game thread, after PublishOptions: the phase's switches over the ini's.
void BenchOverride() noexcept {
    int index=0;
    const BenchPhase* ph=BenchPhaseNow(index);
    if(!ph)return;
    const bool on=optEnabled.load(std::memory_order_relaxed);
    optNative.store(ph->native,std::memory_order_relaxed);
    optLitA.store(ph->litA,std::memory_order_relaxed);
    optEfs.store(on && ph->efs && efsDrawNext,std::memory_order_relaxed);
    optLayers.store(on && ph->layers && layersInstalled,std::memory_order_relaxed);
    optTrails.store(on && ph->trails && trailsInstalled,std::memory_order_relaxed);
}

void BenchTick(ULONGLONG now) noexcept {
    if(!bench.started){bench.started=true;bench.startMs=now+3000;bench.phase=-1;bench.nextStrike=0;return;}
    if(now<bench.startMs)return;
    if(!bench.efsTried)BenchLoadEfs();
    int index=0;
    const BenchPhase* ph=BenchPhaseNow(index);
    if(!ph)return;
    const bool look=optTest.load(std::memory_order_relaxed)==3;
    if(optTest.load(std::memory_order_relaxed)==5) {
        if(now>=bench.nextStrike){bench.nextStrike=now+kStrikeEveryMs;StressStrike(now);}
        return;
    }
    if(index!=bench.phase) {
        bench.phase=index;
        // Each phase starts on the same beat: its blasts and flashes at the same offsets from its start.
        bench.nextBlast=bench.nextEfs=bench.nextTrail=now+500;
        Log("GPUFX bench phase %d (%s): native=%d litA=%d efs=%d layers=%d trails=%d; so far blasts %u, flashes %u, trails %u",index,ph->name,
            ph->native,ph->litA,ph->efs,ph->layers,ph->trails,bench.blasts,bench.flashes,bench.trails);
    }
    const float fx=anchor[0]-anchorFrom[0],fz=anchor[2]-anchorFrom[2];
    const float len=std::sqrt(fx*fx+fz*fz);
    if(!(len>1e-3f))return;
    const float f[3]{fx/len,0.0f,fz/len};
    if(now>=bench.nextBlast) {
        bench.nextBlast=now+(look ? 3000 : 2000);
        void* const egu=Readable(image+kEffectGenUtil,8) ? At<void*>(image+kEffectGenUtil,0) : nullptr;
        if(egu) {
            // The look: three middle-distance blasts (45 m and 60 m ahead: the set 0xA40's range) and one near (the
            // set 0xC08). The load: a 6 x 4 grid 50..110 m ahead, 16 m and 20 m apart (past each other's radius: the
            // stock makes no point light where seven blasts are already alive near).
            const float dir[4]{0.0f,1.0f,0.0f,0.0f};
            const float color[4]{1.0f,1.0f,1.0f,1.0f};
            auto blast=[&](float ahead,float side,float size){
                const float at[4]{anchorFrom[0]+f[0]*ahead+right[0]*side,ground,anchorFrom[2]+f[2]*ahead+right[2]*side,1.0f};
                if(CallExplosion(egu,at,dir,size,color))++bench.blasts;
            };
            if(look){blast(45.0f,-12.0f,0.6f);blast(45.0f,12.0f,0.6f);blast(60.0f,0.0f,0.8f);blast(20.0f,-8.0f,1.5f);}
            else for(int row=0;row<4;++row)for(int col=0;col<6;++col)blast(50.0f+20.0f*static_cast<float>(row),-40.0f+16.0f*static_cast<float>(col),0.6f);
        }
    }
    if(now>=bench.nextEfs) {
        bench.nextEfs=now+(look ? 700 : 250);
        // The flashes: 1.5 m up, 6 m either side of the anchor, the tank gun's facing right, the laser's left.
        const float a[3]{anchor[0]-right[0]*6.0f,ground+1.5f,anchor[2]-right[2]*6.0f};
        const float b[3]{anchor[0]+right[0]*6.0f,ground+1.5f,anchor[2]+right[2]*6.0f};
        const float toRight[3]{right[0],0.0f,right[2]},toLeft[3]{-right[0],0.0f,-right[2]};
        BenchFlash(0,a,toRight);BenchFlash(1,b,toLeft);
    }
    if(now>=bench.nextTrail) {
        bench.nextTrail=now+(look ? 1500 : 400);
        // The trails: the plant's smoke 10 m ahead 5 m left, the shell's trail 10 m ahead 5 m right (pointing ahead);
        // the load: a row of them 30..70 m ahead.
        const float toAhead[3]{f[0],0.0f,f[2]};
        auto trail=[&](int i,float ahead,float side){
            const float at[3]{anchor[0]+f[0]*ahead+right[0]*side,ground+0.5f,anchor[2]+f[2]*ahead+right[2]*side};
            BenchFlash(i,at,toAhead);
        };
        if(look){trail(2,10.0f,-5.0f);trail(3,10.0f,5.0f);}
        else for(int k=0;k<5;++k){trail(2,30.0f+10.0f*static_cast<float>(k),-8.0f);trail(3,30.0f+10.0f*static_cast<float>(k),8.0f);}
    }
}

// ---- the rounds that glow (gpufx_glow.h, docs/notes/round-glow.md) ----
// Every live round is on the bullet system's list (blastsound.cpp Flyby: *(EDF+0x20B32F0), the sentinel node at +8,
// each node {next, prev, core at +0x10}), the player's, the NPCs', the enemies' and a remote player's copies (replayed
// through the same 0x696FD0, from the same SGO) alike. The round's class: its vtable at core-0x140; its
// Ammo_CustomParameter: the core's copy at core+0xA58 (0x2307F0; the missiles' constructors read it there, 0x267AB6).
constexpr unsigned kBulletSystem=0x20B32F0;
constexpr std::size_t kSystemSentinel=8,kNodeCore=0x10,kBulletCore=0x140,kCoreCustom=0xA58,kCorePos=0xB80,kCoreVel=0xB90;
constexpr int kMostWalked=4096;
glow::Cache glowCache;
struct GlowHit { Instance card; std::uint32_t id; };
int vapourDesc=-1;
std::atomic<int> wakePuffs{0},wakeHeat{0};
std::vector<GlowHit> glowHits;
std::vector<Instance> glowStaging;
std::vector<std::uint32_t> glowStagingIds;
std::atomic<unsigned> glowSeen{0},glowKept{0};   // the last frame's glowing rounds and the halos made of them (probe)
std::atomic<unsigned> glowDead{0},glowUnlit{0};  // the last frame's declared rounds not drawn: dead (their trail fading), unlit

// A glowing round's position, velocity (m/s) and nose now; false: not readable or not finite.
bool GlowAt(const unsigned char* core,float* pos,float* vel,float* nose) noexcept {
    __try {
        std::memcpy(pos,core+kCorePos,12);std::memcpy(vel,core+kCoreVel,12);
        std::memcpy(nose,core+glow::kCoreNose,12);
    } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
    return std::isfinite(pos[0]+pos[1]+pos[2]);
}

// Collect halos and nearby lit wakes in one walk. Only declarations get a halo;
// stock rounds of the same two types have the same flame flag and can leave a wake.
int WalkGlows(GlowHit* hits,int most,ULONGLONG now,wake::Batch& wakes,const float* eye) noexcept {
    int n=0;
    unsigned dead=0,unlit=0;
    __try {
        const unsigned char* system=At<const unsigned char*>(image,kBulletSystem);
        if(!system)return 0;
        const unsigned char* const sentinel=At<const unsigned char*>(system,kSystemSentinel);
        if(!sentinel)return 0;
        int walked=0;
        for(const unsigned char* node=At<const unsigned char*>(sentinel,0);node && node!=sentinel && walked<kMostWalked;
            node=At<const unsigned char*>(node,0),++walked) {
            const unsigned char* core=At<const unsigned char*>(node,kNodeCore);
            if(!core)continue;
            const auto vt=static_cast<unsigned>(At<std::uintptr_t>(core-kBulletCore,0)-reinterpret_cast<std::uintptr_t>(image));
            const int free=glow::FirstFree(vt);
            if(free<0)continue;
            const unsigned char* key=core+kCoreCustom;
            const glow::Cache::Entry* e=glowCache.Find(key,now);
            if(!e) {
                double v[glow::kMostFields];int got=0;
                const int count=CustomTail(key,free,v,glow::kMostFields,&got);
                glow::Glow g{};
                const bool ok=glow::CanDeclare(count,free) && glow::Parse(v,got,&g);
                e=glowCache.Put(key,now,ok ? &g : nullptr);
            }
            if(!e->glows && !eye)continue;
            const std::uint32_t flags=At<std::uint32_t>(core,glow::kCoreFlags);
            if(!glow::Shines(flags,At<unsigned char>(core,static_cast<std::size_t>(glow::kCoreFlame)))) {
                if(e->glows)++(flags&glow::kDead ? dead : unlit);
                continue;
            }
            float pos[3],vel[3],nose[3];
            if(!GlowAt(core,pos,vel,nose))continue;
            const auto id=glow::IdOf(reinterpret_cast<std::uintptr_t>(core));
            const Instance card=glow::Make(e->glow,pos,vel,nose,1.0f);
            if(eye)wakes.Offer(id,eye,card,vel,nose);
            if(e->glows && n<most)hits[n++]={card,id};
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    glowDead.store(dead,std::memory_order_relaxed);
    glowUnlit.store(unlit,std::memory_order_relaxed);
    return n;
}

// Build directly in the game thread's half of the pair, in publication order.
void BuildGlows(ULONGLONG now,wake::Batch& wakes,const float* eye) {
    if(glowHits.size()!=static_cast<std::size_t>(kMostWalked))glowHits.resize(kMostWalked);
    glowStaging.clear();glowStagingIds.clear();
    const int hits=WalkGlows(glowHits.data(),kMostWalked,now,wakes,eye);
    const float share=glow::KeepShare(hits);
    const int most=(std::min)(hits,glow::kMostGlows);
    glowStaging.reserve(most);glowStagingIds.reserve(most);
    for(int i=0;i<hits && glowStaging.size()<glow::kMostGlows;++i) {
        const GlowHit& h=glowHits[static_cast<std::size_t>(i)];
        if(!glow::Kept(h.id,share))continue;
        glowStaging.push_back(h.card);
        Instance& card=glowStaging.back();
        if(share<1.0f)for(int c=0;c<3;++c)card.color[c]/=share;
        glowStagingIds.push_back(h.id);
    }
    glowSeen.store(static_cast<unsigned>(hits),std::memory_order_relaxed);
    glowKept.store(static_cast<unsigned>(glowStaging.size()),std::memory_order_relaxed);
}

// ---- the world's clouds (gpufx_world.h) ----
// The map's name: the .mac path the mission's map preload passes (the script's 0x1B89A0 and the bvm's 0x2259BD calls of
// the preload 0x7A3780, the sites terrain_destruct.cpp redirects first: chained over whatever they call by then, at the
// mission phase's install). Any thread may preload; the name is copied under mapLock and its serial bumped.
using PreloadFn=void(__fastcall*)(void*,const wchar_t*,std::int32_t,std::int32_t);
constexpr unsigned kMapScriptSite=0x1B89A0,kMapBvmSite=0x2259BD,kMapPreload=0x7A3780;
void* mapNext[2]{};
SRWLOCK mapLock=SRWLOCK_INIT;
char mapName[64]{};
std::atomic<unsigned> mapSerial{0};
void NoteMap(const wchar_t* path) noexcept {
    if(!path)return;
    std::size_t n=0;
    while(n<512 && path[n])++n;
    if(n<5 || n>=512)return;
    const wchar_t* e=path+n-4;
    if(e[0]!=L'.' || (e[1]|0x20)!=L'm' || (e[2]|0x20)!=L'a' || (e[3]|0x20)!=L'c')return;
    std::size_t from=n-4;
    while(from>0 && path[from-1]!=L'/' && path[from-1]!=L'\\' && path[from-1]!=L':')--from;
    char name[sizeof(mapName)]{};
    std::size_t k=0;
    for(std::size_t i=from;i<n-4 && k+1<sizeof(name);++i) {
        const wchar_t c=path[i];
        name[k++]=c>=L'a' && c<=L'z' ? static_cast<char>(c-L'a'+'A') : c<0x80 ? static_cast<char>(c) : '_';
    }
    AcquireSRWLockExclusive(&mapLock);
    std::memcpy(mapName,name,sizeof(mapName));
    ReleaseSRWLockExclusive(&mapLock);
    mapSerial.fetch_add(1,std::memory_order_acq_rel);
}
template<int K>
void __fastcall MapPreloadHook(void* manager,const wchar_t* path,std::int32_t group,std::int32_t arg) {
    NoteMap(path);
    reinterpret_cast<PreloadFn>(mapNext[K])(manager,path,group,arg);
}
// Points the call at `rva` to `hook` over whatever it calls now: the stock preload, or another's near thunk (common/
// memory.cpp AllocateNearThunk: mov rax,imm64; jmp rax) ending in it (bullet_expand_cull.cpp Chain's way).
bool ChainSite(unsigned rva,void* hook,void** next) noexcept {
    __try {
        unsigned char* const site=image+rva;
        if(!Readable(site,5) || site[0]!=0xE8)return false;
        std::int32_t rel=0;std::memcpy(&rel,site+1,sizeof(rel));
        unsigned char* const now=site+5+rel;
        const bool thunk=now!=image+kMapPreload && Readable(now,12) && now[0]==0x48 && now[1]==0xB8 && now[10]==0xFF && now[11]==0xE0;
        if(now!=image+kMapPreload && !thunk)return false;
        *next=now;
        bool changed=false;
        if(edf::RedirectCall(site,now,hook,changed,edf::Claim::kLayered) || changed)return changed;
        *next=nullptr;
        return false;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

using WorldStreamer=world::Streamer<SlotPool<kGpuParticles>>;
std::unique_ptr<WorldStreamer> worldStream;
WorldStreamer::Descs worldDescs;
bool worldOn=false;
unsigned worldMapSeen=~0u;
const world::Preset* worldPresetHere=&world::kGeneric;   // game thread
world::GroundLevel worldGround;                          // game thread: the haze's ground
world::SkyFrame skyMotion;  // game thread
wind::Vec mapAir{};  // computed once per simulation tick, shared by both players and the formation
world::CloudQuery publishedSkyQuery{}; // under publishLock with the same step's particles
float publishedCloud[4]{};
float publishedHaze[4]{},publishedHazeColor[3]{};       // under publishLock
int WorldLive() noexcept { return worldStream ? worldStream->Clouds()+worldStream->Fog() : 0; }

// The wind and clock still run with clouds disabled. A map change
// selects the new wind before the first particle or listener samples it.
void WeatherTick() noexcept {
    SkyClockSync::Tick(GameMs());
    const bool on=optEnabled.load(std::memory_order_relaxed) && optWorld.load(std::memory_order_relaxed);
    const unsigned serial=mapSerial.load(std::memory_order_acquire);
    if((!on || serial!=worldMapSeen) && worldOn) {
        if(worldStream && pool)worldStream->Clear(*pool);
        worldOn=false;
        AcquireSRWLockExclusive(&publishLock);
        publishedSkyQuery.visibleScale=0.f;
        for(float& h:publishedHaze)h=0.0f;
        publishedCloud[2]=0.f;
        ReleaseSRWLockExclusive(&publishLock);
    }
    if(serial!=worldMapSeen) {
        worldMapSeen=serial;
        char name[sizeof(mapName)];
        AcquireSRWLockShared(&mapLock);
        std::memcpy(name,mapName,sizeof(name));
        ReleaseSRWLockShared(&mapLock);
        name[sizeof(name)-1]=0;
        worldPresetHere=&world::PresetFor(name);
        AcquireSRWLockExclusive(&publishLock);
        publishedSkyQuery.preset=worldPresetHere;
        ReleaseSRWLockExclusive(&publishLock);
        worldGround.Reset();
        Log("GPUFX world map %s: preset %s (clouds %.2f at %.0f m, fog %.2f, mist %.2f, haze %.2f/km)",name[0] ? name : "(none)",
            worldPresetHere->map ? worldPresetHere->map : "generic",worldPresetHere->cloudCover,worldPresetHere->cloudBase,
            worldPresetHere->fog,worldPresetHere->mist,worldPresetHere->haze);
    }
    const auto flow=world::Breeze(*worldPresetHere,SkyClockSync::Seconds());
    mapAir={flow.x,0.f,flow.z};
    skyMotion.travel=world::Drift(*worldPresetHere,SkyClockSync::Seconds());
    skyMotion.billow=float(SkyClockSync::Seconds()*.32);
}

// Stream the cloud lattice in wind coordinates and the ground fog
// in stationary map coordinates.
void WorldTick(float dt) noexcept {
    if(!optWorld.load(std::memory_order_relaxed))return;
    if(!worldStream)worldStream=std::make_unique<WorldStreamer>();
    worldOn=true;
    if(worldDescs.cloud<0)worldDescs.cloud=pool->Register(world::CloudDesc());
    if(worldDescs.fog<0)worldDescs.fog=pool->Register(world::FogDesc());
    const Config& c=Cfg();
    world::Scales sc{};sc.cloud=c.gpuFxCloudDensity;sc.fog=c.gpuFxFogDensity;sc.haze=c.gpuFxHaze;
    const world::Preset& p=*worldPresetHere;
    auto groundAt=[](float x,float z,float& y) noexcept {
        if(!MapRayReady())return false;
        const float top[3]{x,3000.0f,z},bottom[3]{x,-1000.0f,z};
        float hit[3]{};
        if(!(MapGroundRay(top,bottom,hit)>=0.0f))return false;
        y=hit[1];
        return true;
    };
    float eye[3];
    const bool haveEye=ListenerPosition(eye);
    if(haveEye) {
        float x=0.0f,z=0.0f,y=0.0f;
        worldGround.Probe(eye,x,z);
        if(groundAt(x,z,y))worldGround.Add(y,dt);
    }
    // The haze waits for the map's ground (none drawn before its first sample).
    const float k=worldGround.set ? p.haze*sc.haze*0.001f : 0.0f;
    AcquireSRWLockExclusive(&publishLock);
    const bool volume=&p==&world::PresetFor("AF_STEELTIDE") && p.cloudThick>0.f;
    publishedSkyQuery.visibleScale=sc.cloud;
    publishedCloud[0]=p.cloudBase+skyMotion.shift[1];publishedCloud[1]=p.cloudThick;
    // Negative coverage selects the particle bank for the shadow only.
    publishedCloud[2]=(volume ? 1.f : -1.f)*p.cloudCover*sc.cloud;
    publishedCloud[3]=p.cloudFeature;
    if(volume)sc.cloud=0.f; // the GPU draws the layer, the gameplay query keeps its density
    publishedHaze[0]=k;publishedHaze[1]=1.0f/(std::max)(p.hazeHeight,1.0f);publishedHaze[2]=worldGround.y;
    publishedHaze[3]=k>0.0f ? 8000.0f : 0.0f;
    std::memcpy(publishedHazeColor,p.hazeColor,sizeof(publishedHazeColor));
    ReleaseSRWLockExclusive(&publishLock);
    if(haveEye)worldStream->Tick(*pool,worldDescs,p,sc,eye,groundAt,skyMotion);
}

// This tick's air (gpufx_disturb.h): the blasts' shock waves still alive, then the moving bodies nearest the player
// (gpufx_air.h), at most kMostDisturbers.
int GatherAir() noexcept {
    const float now=pool->Now();
    {
        // Each new blast's shock wave stirs the air round it (twice the fireball's reach, at most 60 m) from now on.
        BlastEvent heard[kMostBlastAir];
        AcquireSRWLockExclusive(&eventLock);
        const int count=airBlastQueued;
        std::memcpy(heard,airBlastQueue,sizeof(BlastEvent)*static_cast<std::size_t>(count));
        airBlastQueued=0;
        ReleaseSRWLockExclusive(&eventLock);
        for(int i=0;i<count;++i) {
            BlastAir& air=blastAir[blastAirNext];
            blastAirNext=(blastAirNext+1)%kMostBlastAir;
            air.d=MakeBlast(heard[i].pos,(std::min)(60.0f,2.0f*heard[i].radius),now);
            air.live=Usable(air.d);   // a blast reported at a position not finite: no air
        }
    }
    int n=0;
    for(BlastAir& b:blastAir) {
        if(!b.live)continue;
        if(now-b.d.b[0]>b.d.param){b.live=false;continue;}
        if(optAir.load(std::memory_order_relaxed))airStaging[n++]=b.d;
    }
    float eye[3];
    if(optAir.load(std::memory_order_relaxed) && ListenerPosition(eye)) {
        const auto period=stepobj::Period();
        if(!period || period!=wakePeriod) {
            const float* other=localWeather && localWeather->count==2 ? localWeather->nearField[1].pos : nullptr;
            wakeCount=air::Gather(eye,now,bodyWakes,kMostDisturbers,other,wakeOwners);
            wakePeriod=period;
        }
        const int bodies=(std::min)(wakeCount,kMostDisturbers-n);
        std::memcpy(airStaging+n,bodyWakes,sizeof(Disturber)*static_cast<std::size_t>(bodies));
        n+=bodies;
    } else {
        wakePeriod=0;wakeCount=0;
    }
    return n;
}

// The streaming world moved the local origin. The particles' places are on the GPU: the render thread moves them there
// before the next step (SimFrame::moved, ComputeSim::Simulate). Cells retain their
// map-space indices and handles. The query and shader translate with the slots.
OriginShiftHook originShift([](const float* off) noexcept {
    if(pool) {
        pool->MoveOrigin(off);
    }
    skyMotion.MoveOrigin(off);
    windflow::runtime::MoveOrigin(off);
    if(worldGround.set)worldGround.y+=off[1];
    if(anchored){AddOffset(anchor,off);AddOffset(anchorFrom,off);ground+=off[1];}
    for(BlastAir& b:blastAir)if(b.live){AddOffset(b.d.a,off);AddOffset(b.d.center,off);}   // a blast's b holds times
    wakePeriod=0;   // the bodies' air is gathered anew
    if(waterGrid)waterGrid->MoveOrigin(off);
    if(localWeather)localWeather->MoveOrigin(off);
    socks.MoveOrigin(off);
    foliage::MoveOrigin(off);
    AcquireSRWLockExclusive(&windLock);deliveredAir.MoveOrigin(off);ReleaseSRWLockExclusive(&windLock);
    {
        SequenceLock guard;
        if(sequence.locator || sequence.frame.age>=0)AddOffset(sequence.frame.origin,off);
    }
    AcquireSRWLockExclusive(&eventLock);
    for(std::size_t i=0;i<shotQueued;++i){AddOffset(shotQueue[i].event.pos,off);shotQueue[i].event.ground+=off[1];}
    for(std::size_t i=0;i<blastQueued;++i)AddOffset(blastQueue[i].event.pos,off);
    for(int i=0;i<airBlastQueued;++i)AddOffset(airBlastQueue[i].pos,off);
    for(std::size_t i=0;i<ringQueued;++i){AddOffset(ringQueue[i].pos,off);ringQueue[i].ground+=off[1];}
    for(int i=0;i<strikeQueue.count;++i)AddOffset(strikeQueue.hits[i].pos,off);
    for(std::size_t i=0;i<collapseQueue.count;++i){AddOffset(collapseQueue.ev[i].pos,off);collapseQueue.ev[i].ground+=off[1];}
    for(std::size_t i=0;i<modelPuffCount;++i)AddOffset(modelPuffs[i].pos,off);
    for(JetImpact& i:impacts)if(i.live)AddOffset(i.e.at,off);
    heatTable.MoveOrigin(off);
    shockTable.MoveOrigin(off);
    lightPool.MoveOrigin(off);bouncePool.MoveOrigin(off);
    ReleaseSRWLockExclusive(&eventLock);
    AcquireSRWLockExclusive(&publishLock);
    for(auto& light:publishedBounce)AddOffset(light.pos,off);
    publishedWeather.MoveOrigin(off);
    if(waterGrid)waterGrid->MoveTiles(publishedWater,off);
    publishedSocks.MoveOrigin(off);
    heatfield::current.Move(off);publishedSources.Move(off);AddOffset(publishedEye,off);
    if(publishedRecords)publishedRecords->MoveOrigin(off);
    AddOffset(publishedMoved,off);
    publishedSkyQuery.motion.MoveOrigin(off);
    publishedCloud[0]+=off[1];
    publishedHaze[2]+=off[1];
    if(anchorReady.load(std::memory_order_relaxed))AddOffset(anchorShared,off);
    ReleaseSRWLockExclusive(&publishLock);
});

// Exhaust and hot ground feed both the sensor and the optical shimmer.
// Keep the optics work out of the sensor-only path.
int SampleHeat(const float eye[3],ULONGLONG now,int* shockCount) noexcept {
    AcquireSRWLockExclusive(&eventLock);
    const int n=heatTable.Build(eye,now,heatStaging,heat::kMostSources);
    if(shockCount)*shockCount=shockTable.Build(eye,now,shockStaging,shot::kMostPrims);
    ReleaseSRWLockExclusive(&eventLock);
    for(int i=0;i<n && i<8;++i) {
        const auto& h=heatStaging[i];
        const float radius=std::clamp(h.a[3]*1.5f,1.f,8.f);
        heatfield::current.Add(h.a,radius,h.b[3],.32f,nullptr,0,heatfield::Source::jet);
        windflow::runtime::Inject(h.a,radius,nullptr,0.f,.65f*h.b[3]);
    }
    return n;
}

void TickNative(ULONGLONG now,float dt) noexcept {
    if(!pool){pool=std::make_unique<SlotPool<kGpuParticles>>();recordStaging.reserve(kGpuParticles);}
    if(optTest.load(std::memory_order_relaxed)) {
        RegisterDescs();
        if(anchored && optTest.load(std::memory_order_relaxed)==2 && stressFired<3 && now>=stressAt)StressStrike(now);
        if(anchored && optTest.load(std::memory_order_relaxed)>=3)BenchTick(now);
        if(!anchored && PlaceAnchor()) {
            anchored=true;stressAt=now+4000;
            AcquireSRWLockExclusive(&publishLock);
            std::memcpy(anchorShared,anchor,sizeof(anchor));
            ReleaseSRWLockExclusive(&publishLock);
            anchorReady.store(true,std::memory_order_release);
            // GpuFxTest 1 / 2: the shapes' gallery (gpufx_shapes.cpp SpawnGallery), 20 m past the anchor, on the ground.
            if(optTest.load(std::memory_order_relaxed)<=2) {
                const float at[3]{anchor[0]+(anchor[0]-anchorFrom[0])*0.8f,ground,anchor[2]+(anchor[2]-anchorFrom[2])*0.8f};
                shapes::SpawnGallery(at,right);
                Log("GPUFX test shapes gallery at %.1f %.1f %.1f: %d shapes",at[0],at[1],at[2],shapes::LiveCount());
            }
        }
        if(anchored && dt>0.0f) {
            // The puff column (8 m to the right of the air card): 12 puffs a second rising and widening.
            spawnDebt+=dt*12.0f;
            while(spawnDebt>=1.0f) {
                spawnDebt-=1.0f;
                const float at[3]{anchor[0]+right[0]*14.0f+testRng.Range(-0.6f,0.6f),ground+0.5f,anchor[2]+right[2]*14.0f+testRng.Range(-0.6f,0.6f)};
                const float vel[3]{testRng.Range(-1.0f,1.0f),testRng.Range(4.0f,7.0f),testRng.Range(-1.0f,1.0f)};
                pool->Spawn(deskPuff,at,vel,testRng);
            }
        }
    }
    const float rain=0.01f*WeatherSync::Rain();
    if(!waterGrid)waterGrid=std::make_unique<WetGrid>();
    waterGrid->rain=water::Unit(rain);
    waterGrid->stores.Step(dt,rain);
    wetGround=waterGrid->stores.film;
    const auto breeze=FlightWind();
    pool->SetWind(breeze.x,0.f,breeze.z);
    if(optAir.load(std::memory_order_relaxed) || optRayMode.load(std::memory_order_relaxed)) {
        if(!localWeather)localWeather=std::make_unique<LocalWeather>();
        if(dt>0)localWeather->Step(pool->Now(),optRayMode.load(std::memory_order_relaxed)!=0);
    } else localWeather.reset();
    aimedVehicle.store(optPunch.load(std::memory_order_relaxed) ? AimedVehicle() : nullptr,std::memory_order_relaxed);
    const bool drawLayers=optLayers.load(std::memory_order_relaxed);
    decor::Views views;
    const auto& options=Cfg();
    if(options.distantDecoration)views.gather=&DecorationCameras;
    if(options.debug && (options.perfCombat || options.gpuFxProbe || options.perfProbe))views.stats=&decorations;
    SpawnLayers(drawLayers,views);
    if(drawLayers)SpawnModelPuffs(views);
    SpawnJetWashes(dt,views);
    if(views.stats && now-decorLogged>=5000) {
        const auto& d=decorations;
        Log("GPUFX decor on=%u omitted/eligible grit=%u/%u chips=%u/%u spray=%u/%u scales=%u/%u",
            options.distantDecoration ? 1u : 0u,d.grit.skipped,d.grit.candidates,d.chips.skipped,d.chips.candidates,
            d.spray.skipped,d.spray.candidates,d.scales.skipped,d.scales.candidates);
        decorations={};decorLogged=now;
    }
    WorldTick(dt);
    if(dt>0.0f)pool->Advance(dt);
    TickAtmosphere(dt);
    shapes::Step(dt);   // also at dt 0: a shape spawned this frame is published (drawn) at its age 0
    const bool heatOn=optHeat.load(std::memory_order_relaxed),vapourOn=optLayers.load(std::memory_order_relaxed);
    float wakeEye[3]{};
    const bool haveListener=ListenerPosition(wakeEye);
    wake::Batch wakes{};
    BuildGlows(now,wakes,haveListener ? wakeEye : nullptr);
    const int made=vapourOn ? wakes.Emit(*pool,vapourDesc,dt,static_cast<std::uint32_t>(now)) : 0;
    wakePuffs.store(made,std::memory_order_relaxed);
    poolDropped.store(pool->Dropped(),std::memory_order_relaxed);
    recordStaging.clear();
    bool cleared=false;
    pool->TakeRecords(recordStaging,cleared);
    const int airCount=GatherAir();
    if(haveListener && optAir.load(std::memory_order_relaxed)) {
        foliage::Air nearby{};
        if(localWeather)nearby.ambient=&localWeather->ambient;
        AcquireSRWLockShared(&windLock);nearby.probe=deliveredAir;ReleaseSRWLockShared(&windLock);
        if(localWeather)for(unsigned i=0;i<localWeather->count;++i)nearby.mask[i]=&localWeather->nearField[i].mask;
        foliage::Step(pool->Now(),dt,pool->Wind(),wakeEye,
            localWeather && localWeather->count==2 ? localWeather->nearField[1].pos : nullptr,airStaging,airCount,nearby);
    }
    if(haveListener && SteelTideActive() && MapRayReady()) {
        socks.Tick(CombinedArmsTransitSeconds()>0,pool->Now(),dt,wakeEye,
            localWeather && localWeather->count==2 ? localWeather->nearField[1].pos : nullptr,
            [](disturb::F3 at,float& y) {
                const float top[]{at.x,at.y+40.f,at.z},bottom[]{at.x,at.y-40.f,at.z};
                float hit[3]{},normal[3]{};
                if(MapFixedRayNormal(top,bottom,hit,normal)<0.f || std::fabs(normal[1])<.76f)return false;
                y=hit[1];
                float waterY=0;
                return SeaAt(at.x,at.z,&waterY)!=Sea::water || waterY<y;
            },
            [](disturb::F3 at) {
                const float mast[]{at.x,at.y,at.z};
                return WindAt(mast,nullptr,nullptr);
            });
    } else socks={};
    int heatCount=0,written=0,shockCount=0;
    if(haveListener) {
        heatCount=SampleHeat(wakeEye,now,&shockCount);
        if(!heatOn)heatCount=shockCount=0;
        written=heatOn ? wakes.Append(heatStaging+heatCount,heat::kMostSources-heatCount) : 0;
        heatCount+=written;
    }
    wakeHeat.store(written,std::memory_order_relaxed);
    lightStaging.clear();
    bounceStaging.clear();
    bouncePool.Step(dt);
    if(optLights.load(std::memory_order_relaxed) && haveListener && bouncePool.Size())
        bouncePool.BuildSnapshot(wakeEye,250.f,4,bounceStaging);
    if(optLights.load(std::memory_order_relaxed)) {
        const float* camAt=haveListener ? wakeEye : (player.at ? player.pos : nullptr);
        AcquireSRWLockExclusive(&eventLock);
        lightPool.Step(dt);
        lightPool.BuildSnapshot(camAt,NearDrawDistance(),lights::kDefaultMaxOut,lightStaging);
        ReleaseSRWLockExclusive(&eventLock);
    }
    AcquireSRWLockExclusive(&publishLock);
    if(!publishedRecords)publishedRecords=std::make_unique<RecordBacklog>();
    publishedRecords->Add(recordStaging.data(),recordStaging.size(),cleared);
    if(publishedDescVersion!=pool->DescVersion()) {
        publishedDescs.assign(pool->GpuDescs(),pool->GpuDescs()+pool->DescCount());
        publishedDescVersion=pool->DescVersion();
    }
    publishedSources=optAir.load(std::memory_order_relaxed) ? heatfield::current : heatfield::Sources{};
    std::memcpy(publishedEye,wakeEye,sizeof(wakeEye));
    publishedWeather.Publish(localWeather.get());
    publishedSkyQuery.motion=skyMotion;
    publishedWetness=wetGround;
    publishedNow=pool->Now();std::memcpy(publishedWind,pool->Wind(),sizeof(publishedWind));
    publishedHighWater=pool->HighWater();publishedLive=pool->Live();
    publishedAir.assign(airStaging,airStaging+airCount);
    std::memcpy(publishedHeat,heatStaging,sizeof(heat::Prim)*static_cast<std::size_t>(heatCount));publishedHeatCount=heatCount;
    std::memcpy(publishedShock,shockStaging,sizeof(shot::Prim)*static_cast<std::size_t>(shockCount));publishedShockCount=shockCount;
    publishedGlow.swap(glowStaging);publishedGlowIds.swap(glowStagingIds);
    publishedLights.swap(lightStaging);publishedBounce.swap(bounceStaging);
    publishedSky=sky;
    publishedSky.shower=WeatherSync::Shower(sky.shower);
    publishedWater=waterGrid->tiles;
    publishedSocks=socks;
    ReleaseSRWLockExclusive(&publishLock);
}

// Our smoke's exposure from the scene: the colour target's median luminance before our draw (Stats::sceneLuma) over
// what a mid-grey (albedo 0.25) ground would show under the light block's own sun (at 0.6 of full) and ambient. The
// stock renderer's HDR scale is not ours to know; the ratio says how bright its lit ground came out, smoothed over
// about a second, clamped to a sane range.
float exposure=1.0f;
void Calibrate(const Stats& st,const ViewParams& vp) noexcept {
    if(!(st.sceneLuma>0.0f))return;
    auto y=[](const float c[3]){return 0.2126f*c[0]+0.7152f*c[1]+0.0722f*c[2];};
    const float ref=0.25f*(0.6f*y(vp.sunColor)+y(vp.ambient));
    if(!(ref>1e-4f))return;
    const float k=std::clamp(st.sceneLuma/ref,0.35f,2.5f);
    exposure+=(k-exposure)*0.03f;
}

void LogLight() noexcept {
    __try {
        const unsigned char* r=At<const unsigned char*>(image,kRendererPtr);
        if(!r || !Readable(r+0xB00,0x140))return;
        for(unsigned o=0xB00;o<0xC40;o+=0x40) {
            const float* f=reinterpret_cast<const float*>(r+o);
            Log("GPUFX light +%03X: %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f",o,
                f[0],f[1],f[2],f[3],f[4],f[5],f[6],f[7],f[8],f[9],f[10],f[11],f[12],f[13],f[14],f[15]);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

} // namespace

bool Install() noexcept {
    cannonfx::observer.store(&EnemyShot,std::memory_order_release);
    if(installed.load(std::memory_order_acquire))return true;
    PublishOptions();
    if(HANDLE t=CreateThread(nullptr,0,&FlipbookThread,nullptr,0,nullptr))CloseHandle(t);
    bool ok=false;
    __try {
        void** slot=reinterpret_cast<void**>(image+kParticleDrawSlot);
        if(Matches(kParticleDraw,kParticleDrawCode,sizeof(kParticleDrawCode)) && *slot==image+kParticleDraw)
            ok=PatchVtableSlot(slot,image+kParticleDraw,reinterpret_cast<void*>(&ParticleDrawHook));
        // Who else points at the stock draw (other vtables sharing it): logged, for the takeover's coverage.
        unsigned others=0;
        for(unsigned rva=0x1700000;rva<0x1A00000 && rva+8<=0x22CE000;rva+=8) {
            if(rva==kParticleDrawSlot)continue;
            if(Readable(image+rva,8) && *reinterpret_cast<void**>(image+rva)==image+kParticleDraw) {
                if(others<16)Log("GPUFX stock particle draw also at EDF+%X",rva);
                ++others;
            }
        }
        const bool core=InstallCoreDraw();
        if(Cfg().enabled && Cfg().nativePlant12)
            InstallNativePlant12(true);
        if(Cfg().enabled && Cfg().nativeMarks12 && Cfg().nativeDecal12)
            InstallNativeMarks12(true);
        if(Cfg().enabled)InstallNativeField12(Cfg().debug && Cfg().gpuFxProbe,Cfg().nativeField12,Cfg().nativeFieldShadow12,Cfg().nativePostShared12,Cfg().nativeFieldMulti12,Cfg().nativeFieldColor12,
            Cfg().nativeMesh12,Cfg().nativeInterface12,
            Cfg().nativePlant12 || (Cfg().nativeMarks12 && Cfg().nativeDecal12),Cfg().nativeHud12,Cfg().nativeTrails12,
            Cfg().nativeInstance12);
        if(Cfg().enabled && Cfg().nativePost12 && !InstallNativePost12(true,Cfg().nativePostShared12))
            Log("RENDER DX12 post disabled: native post entry or shader contract differs");
        if(Cfg().enabled && Cfg().nativeLayer12 && !InstallNativeLayer12(true))
            Log("RENDER DX12 layers disabled: alpha or history contract differs");
        if(Cfg().enabled && Cfg().nativeSky12 && !InstallNativeSky12(true))
            Log("RENDER DX12 sky unavailable: original binding or program mismatch");
        if(Cfg().enabled && Cfg().nativeAO12 && !InstallNativeAO12(true))
            Log("RENDER DX12 AO unavailable: original binding or program mismatch");
        if(Cfg().enabled && Cfg().nativeDecal12 && !InstallNativeDecal12(true))
            Log("RENDER DX12 decals unavailable: program or setup mismatch");
        if(Cfg().enabled && Cfg().nativeCluster12 && !InstallNativeCluster12(true))
            Log("RENDER DX12 light clusters unavailable: input bindings or program mismatch");
        if(Cfg().enabled && Cfg().nativeLighting12 && !InstallNativeLighting12(true))
            Log("RENDER DX12 lighting unavailable: dispatch or program mismatch");
        if(Cfg().enabled && Cfg().nativeFXAA12 && !InstallNativeFXAA12(true))
            Log("RENDER DX12 FXAA unavailable: draw or program mismatch");
        Log("GPUFX installed: stock particle draw slot=%d (%u other references), core draw EDF+%X=%d",ok,others,kCoreDraw,core);
        const Config& c=Cfg();
        if(c.enabled) {
            layersInstalled=InstallBlastHooks();
            if(!layersInstalled)Log("GPUFX Explosion EDF+%X not as expected; ground scorch and layered blast observers unavailable",kExplosion);
        }
        if(c.enabled && c.gpuFx) {
            InstallAtmosphere();
            const bool efs=InstallEfs();
            nativepool::InstallPool();
            if(Cfg().nativeLeaf12 && !InstallNativeLeaf12(true))
                Log("RENDER DX12 foliage unavailable: input bindings or builder changed");
            Log("GPUFX efs quad draw EDF+%X (slot EDF+%X): %s",kEfsQuadDraw,kEfsQuadSlot,efs ? "hooked" : "not as expected; stays stock");
            trailsInstalled=InstallTrails();
            Log("GPUFX efs trail draws EDF+%X / EDF+%X (sites EDF+%X EDF+%X EDF+%X): %s",kTrailExtDraw,kTrailLocusDraw,kTrailExtSite,
                kTrailLocusSite,kTrailEmitSite,trailsInstalled ? "hooked" : "not as expected; trails stay stock");
            lightsHooked=InstallLights();
            Log("GPUFX dynamic clustered point lights EDF+%X -> EDF+%X: %s",kWorldPass1Call,kDrsLightPush,
                lightsHooked ? "hooked" : "not as expected; lights stay stock, and no soot is drawn");
        }
        PublishOptions();
    } __except(EXCEPTION_EXECUTE_HANDLER) {Log("GPUFX profile fault; stock particles untouched");ok=false;}
    installed.store(true,std::memory_order_release);
    return ok;
}

void Tick() noexcept {
    const auto& sessionConfig=Cfg();
    const bool cpuTrace=sessionConfig.debug && coverage::Requested();
    const bool wantCompute=compute12::Requested(sessionConfig.debug,sessionConfig.nativeCompute12);
    const bool offline=!sceneReleased && sessionConfig.enabled && (sessionConfig.nativeLayer12 || sessionConfig.nativeAO12 ||
        sessionConfig.nativeLighting12 || sessionConfig.nativeFXAA12 || sessionConfig.nativeSky12 || sessionConfig.nativeCluster12 ||
        sessionConfig.nativeMesh12 || sessionConfig.nativeInstance12 || sessionConfig.nativeInterface12 || sessionConfig.nativeLeaf12 || sessionConfig.nativeDecal12 || cpuTrace ||
        wantCompute || sessionConfig.nativePlant12 || sessionConfig.nativeHud12 || sessionConfig.nativeTrails12 ||
        (sessionConfig.debug && sessionConfig.gpuFxProbe)) && ConfirmedOfflineSession();
    const bool debugSession=offline && cpuTrace;
    coverageOffline.store(debugSession,std::memory_order_release);
    coverage::Tick(debugSession);
    compute12::SetOffline(wantCompute && offline);
    const bool debugDraw=sessionConfig.debug && sessionConfig.gpuFxProbe;
    SetNativeMesh12Offline((sessionConfig.nativeMesh12 || sessionConfig.nativeInstance12 || debugDraw) && offline);
    ui12::SetOffline((sessionConfig.nativeInterface12 || sessionConfig.nativeHud12 || sessionConfig.nativeTrails12 || debugDraw) && offline);
    SetNativeSky12Offline(sessionConfig.nativeSky12 && offline);
    SetNativeLeaf12Offline(sessionConfig.nativeLeaf12 && sessionConfig.gpuFx && offline);
    SetNativePlant12Offline(sessionConfig.nativePlant12 && offline);
    SetNativeMarks12Offline(sessionConfig.nativeMarks12 && sessionConfig.nativeDecal12 && offline);
    SetNativeLayer12Offline(sessionConfig.nativeLayer12 && offline);
    SetNativeAO12Offline(sessionConfig.nativeAO12 && offline);
    SetNativeLighting12Offline(sessionConfig.nativeLighting12 && offline);
    SetNativeCluster12Offline(sessionConfig.nativeCluster12 && offline);
    SetNativeDecal12Offline(sessionConfig.nativeDecal12 && offline);
    SetNativeFXAA12Offline(sessionConfig.nativeFXAA12 && offline);
    const ULONGLONG frame=GameFrame();
    if(ticked==frame)return;
    ticked=frame;
    PublishOptions();
    BenchOverride();
    ApplyLayerPatches(optLayers.load(std::memory_order_relaxed));
    WeatherTick();
    const ULONGLONG now=GameMs();
    const float elapsed=lastMs && now>lastMs ? static_cast<float>(now-lastMs)*.001f : 0.f;
    lastMs=now;
    if(GamePaused())return;
    heatfield::Cool(elapsed);
    // Acquire all-map terrain and building data independently from the
    // visibility pass. Local observers only set priority for probe refresh.
    float anchorEye[3]{};
    const float* primary=ListenerPosition(anchorEye) ? anchorEye : nullptr;
    const auto* other=localWeather && localWeather->count==2 ? localWeather->nearField[1].pos : nullptr;
    const float precipitation=.01f*WeatherSync::Rain();
    windflow::runtime::Tick(now,mapAir,precipitation,primary,other);
    if(!optEnabled.load(std::memory_order_relaxed)) {
        SpawnLayers(false);
        float eye[3]{};
        if(optSenseHeat.load(std::memory_order_relaxed) && ListenerPosition(eye))SampleHeat(eye,now,nullptr);
        return;
    }
    try { TickNative(now,(std::min)(.1f,elapsed)); } catch(...) {}
}

water::Surface water::SurfaceAt(float x,float y,float z) noexcept {
    if(!waterGrid)return {};
    return waterGrid->Surface(x,y,z);
}
void water::Touch(const float* at,float strength) noexcept {
    if(waterGrid)waterGrid->Disturb(at,strength);
}

void RainSoundAt(const float* pos,float& uncoveredRain,float& drips) noexcept {
    uncoveredRain=.01f*WeatherSync::Rain();
    drips=0.f;
    if(!pos || !std::isfinite(pos[0]+pos[1]+pos[2])){uncoveredRain=0;return;}
    if(waterGrid && waterGrid->count && optEnabled.load(std::memory_order_relaxed)) {
        waterGrid->RainSound(pos,uncoveredRain,drips);
    } else if(uncoveredRain>0 && MapRayReady()) {
        // Sound-only fallback if the visual grid has not started.
        const float from[]{pos[0],pos[1]+.08f,pos[2]},to[]{pos[0],pos[1]+150.f,pos[2]};
        float hit[3]{};
        if(MapFixedRay(from,to,hit)>=0.f)uncoveredRain=0.f;
    }
}

// Authoritative motion may only use map weather. Camera-local heat grids,
// presentation timing and the listener's render settings cannot steer a plane.
wind::Vec FlightWind(const float* at) noexcept {
    if(!at)return mapAir;
    const auto v=windflow::runtime::At(at,mapAir,false).flow;
    return {v.x,v.y,v.z};
}

#include "wind_reading.inc"

bool ExplosionHooked() noexcept { return explosionNext!=nullptr; }
bool ExplosionBigHooked() noexcept { return explosionBigNext!=nullptr; }

void ShotBegin(unsigned char* weapon,unsigned muzzle,PendingShot& shot) noexcept {
    shot.heatOnly=!optLayers.load(std::memory_order_relaxed);
    if(shot.heatOnly && !optSenseHeat.load(std::memory_order_relaxed))return;
    __try {
        if(!Readable(weapon,kWeaponBlast+4) || !RoundEvent(weapon,shot.event,shot.heatOnly))return;
        const auto list=At<const unsigned char*>(weapon,kWeaponMuzzles);
        const auto count=At<std::uint64_t>(weapon,kWeaponMuzzleCount);
        if(!list || count==0 || count>64 || !Readable(list,count*kMuzzleStride))return;
        shot.emitter=static_cast<unsigned>(muzzle%count);
        const unsigned char* const m=list+shot.emitter*kMuzzleStride;
        ShotEvent& event=shot.event;
        std::memcpy(event.pos,m+kMuzzlePosition,sizeof(event.pos));
        std::memcpy(event.dir,m+kMuzzleForward,sizeof(event.dir));
        if(!PrepareShot(event))return;
        event.muzzle=shot.emitter;
        const bool replace=!shot.heatOnly && event.vehicle && !event.launch && !event.flame;
        if(replace && !Readable(weapon+kWeaponMuzzleEffect,sizeof(void*),true))return;
        AcquireSRWLockExclusive(&eventLock);
        if(shotQueued+shotReserved<kQueueMost) {
            ++shotReserved;shot.epoch=shotEpoch;shot.reserved=true;
        } else layerQueueFull.fetch_add(1,std::memory_order_relaxed);
        ReleaseSRWLockExclusive(&eventLock);
        if(shot.reserved && replace) {
            shot.effect=At<void*>(weapon,kWeaponMuzzleEffect);
            if(shot.effect)Put<void*>(weapon,kWeaponMuzzleEffect,nullptr);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        if(shot.reserved)ShotEnd(weapon,shot,false);
        shot=PendingShot{};
        Log("GPUFX muzzle preflight failed, keeping stock flash");
    }
}

void ShotEnd(unsigned char* weapon,const PendingShot& shot,bool completed) noexcept {
    if(!shot.reserved)return;
    __try {
        if(shot.effect)Put<void*>(weapon,kWeaponMuzzleEffect,shot.effect);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        Log("GPUFX failed to restore stock muzzle effect");
    }
    const ULONGLONG now=completed ? GameMs() : 0;
    ShotEvent event=shot.event;
    AcquireSRWLockExclusive(&eventLock);
    if(shot.epoch==shotEpoch) {
        --shotReserved;
        if(completed)PushShotLocked(event,weapon,shot.emitter,now,shot.heatOnly);
    }
    ReleaseSRWLockExclusive(&eventLock);
}

bool StrikeLayersEnabled() noexcept { return optLayers.load(std::memory_order_relaxed); }
void QueueStrike(const float* point,const float* normal,const float* velocity,bool armour,bool heavy,bool ricochet) noexcept {
    contact::Strike hit{};
    if(!StrikeLayersEnabled() || !contact::Capture(hit,point,normal,velocity,armour,heavy))return;
    AcquireSRWLockExclusive(&eventLock);
    hit.ricochet=ricochet;
    if(!strikeQueue.Add(hit))layerQueueFull.fetch_add(1,std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&eventLock);
}

void DirectCannon(const void* source,const float* from,const float* to,float size,bool rapid) noexcept {
    if((!optLayers.load(std::memory_order_relaxed) && !optSenseHeat.load(std::memory_order_relaxed)) ||
       !from || !to || !std::isfinite(size) || size<2.f || size>16.f)return;
    ShotEvent e{};
    for(int i=0;i<3;++i){e.pos[i]=from[i];e.dir[i]=to[i]-from[i];}
    e.vehicle=true;e.rapid=rapid;e.blast=size;
    QueueShot(e,source,static_cast<unsigned>(size));
}

void QueueModelPuff(const ModelPuffEvent& e) noexcept {
    if(!optLayers.load(std::memory_order_relaxed))return;
    AcquireSRWLockExclusive(&eventLock);
    const bool kept=modelPuffCount<kModelPuffMost;
    if(kept)modelPuffs[modelPuffCount++]=e;
    ReleaseSRWLockExclusive(&eventLock);
    if(!kept)layerQueueFull.fetch_add(1,std::memory_order_relaxed);
}

void QueueCollapse(const CollapseEvent& e) noexcept {
    if(!optLayers.load(std::memory_order_relaxed))return;
    if(!std::isfinite(e.pos[0]) || !std::isfinite(e.pos[1]) || !std::isfinite(e.pos[2]))return;
    AcquireSRWLockExclusive(&eventLock);
    const bool kept=collapseQueue.Push(e);
    ReleaseSRWLockExclusive(&eventLock);
    if(!kept)layerQueueFull.fetch_add(1,std::memory_order_relaxed);
}

void QueueShockRing(const ShockRingEvent& e) noexcept {
    if(!optLayers.load(std::memory_order_relaxed))return;
    if(!std::isfinite(e.pos[0]) || !std::isfinite(e.pos[1]) || !std::isfinite(e.pos[2]) || !std::isfinite(e.radius))return;
    AcquireSRWLockExclusive(&eventLock);
    const bool kept=ringQueued<kRingQueueMost;
    if(kept)ringQueue[ringQueued++]=e;
    ReleaseSRWLockExclusive(&eventLock);
    if(!kept)layerQueueFull.fetch_add(1,std::memory_order_relaxed);
}

bool InstallWorld() noexcept {
    windflow::runtime::Install();
    const bool script=ChainSite(kMapScriptSite,reinterpret_cast<void*>(&MapPreloadHook<0>),&mapNext[0]);
    const bool bvm=ChainSite(kMapBvmSite,reinterpret_cast<void*>(&MapPreloadHook<1>),&mapNext[1]);
    Log("GPUFX world: map name hooks script=%d bvm=%d",script,bvm);
    return script && bvm;
}

static bool CloudAt(const float pos[3],world::Query mode) noexcept {
    AcquireSRWLockShared(&publishLock);
    const auto snapshot=publishedSkyQuery;
    ReleaseSRWLockShared(&publishLock);
    return snapshot.Cover(pos,mode);
}
bool GpuFxCloudCover(const float pos[3]) noexcept {return CloudAt(pos,world::Query::support);}
bool GpuFxVisualCloudCover(const float pos[3]) noexcept {return CloudAt(pos,world::Query::visual);}

void GpuFxQueueJetWash(const float at[3],const float normal[3],const float flow[3],float radius,float strength,float tempK,
                       int surface) noexcept {
    const bool draw=optEnabled.load(std::memory_order_relaxed);
    if((!draw && !optSenseHeat.load(std::memory_order_relaxed)) || !at || !normal || !flow)return;
    JetWashEvent e{};
    for(int a=0;a<3;++a){e.at[a]=at[a];e.normal[a]=normal[a];e.flow[a]=flow[a];}
    for(int a=0;a<3;++a)if(!std::isfinite(e.at[a]) || !std::isfinite(e.normal[a]) || !std::isfinite(e.flow[a]))return;
    if(!(radius>0.0f) || !std::isfinite(radius) || !(strength>0.0f) || !std::isfinite(strength) || !std::isfinite(tempK))return;
    e.radius=radius;e.strength=strength;e.tempK=tempK;e.surface=surface>=0 && surface<kSurfaces ? surface : kSurfDirt;
    const ULONGLONG ms=GameMs();
    if(!draw) {
        GpuFxQueueHeatHaze(e.at,e.normal,e.radius*.8f,heat::SurfaceLength(e.radius),e.tempK);
        return;
    }
    jetReports.fetch_add(1,std::memory_order_relaxed);
    AcquireSRWLockExclusive(&eventLock);
    // The same impact: one of this surface within half its footprint (a sweeping jet moves its impact along).
    int at_=-1,oldest=0;
    for(int k=0;k<kMostImpacts;++k) {
        const JetImpact& i=impacts[k];
        if(i.live && i.e.surface==e.surface) {
            const float x=i.e.at[0]-e.at[0],y=i.e.at[1]-e.at[1],z=i.e.at[2]-e.at[2];
            const float r=(std::max)(1.0f,0.5f*(std::max)(i.e.radius,e.radius));
            if(x*x+y*y+z*z<r*r){at_=k;break;}
        }
        // Else a free one, else the longest unreported.
        const JetImpact& o=impacts[oldest];
        if(o.live && (!i.live || i.ms<o.ms))oldest=k;
    }
    JetImpact& slot=impacts[at_>=0 ? at_ : oldest];
    if(at_<0)slot.debt=JetWashDebt{};
    slot.e=e;slot.ms=ms;slot.live=true;
    // The heated surface shimmers (by its skin temperature: nothing below ~450 K).
    heatTable.Add(e.at,e.normal,e.radius*0.8f,heat::SurfaceLength(e.radius),e.tempK,ms);
    ReleaseSRWLockExclusive(&eventLock);
}

void GpuFxQueueHeatHaze(const float at[3],const float axis[3],float radius,float length,float tempK) noexcept {
    if(!at || !axis)return;
    const ULONGLONG ms=GameMs();
    AcquireSRWLockExclusive(&eventLock);
    heatTable.Add(at,axis,radius,length,tempK,ms);
    ReleaseSRWLockExclusive(&eventLock);
}

void RevokeScene() noexcept {
    // No COM or fence waits on the simulation thread. Render callbacks retire
    // idle resources after the last accepted work has completed.
    sceneReleased=true;
    coverageOffline.store(false,std::memory_order_release);
    coverage::Tick(false);
    compute12::SetOffline(false);
    SetNativeMesh12Offline(false);
    ui12::SetOffline(false);
    SetNativeSky12Offline(false);
    SetNativeLeaf12Offline(false);
    SetNativePlant12Offline(false);
    SetNativeMarks12Offline(false);
    SetNativeLayer12Offline(false);
    SetNativeAO12Offline(false);
    SetNativeLighting12Offline(false);
    SetNativeCluster12Offline(false);
    SetNativeDecal12Offline(false);
    SetNativeFXAA12Offline(false);
    RevokeCloudScene();
    ResetNativePost12();
}

void Reset() noexcept {
    RevokeScene();
    ResetNativeLayer12();
    ResetNativeAO12();
    ResetNativeSky12();
    ResetNativeLeaf12();
    ResetNativePlant12();
    ResetNativeMarks12();
    ResetNativeLighting12();
    ResetNativeCluster12();
    ResetNativeDecal12();
    ResetNativeFXAA12();
    fieldcolor::RequestReset();
    ui12::RequestReset();
    mesh12::RequestReset();
    nativepool::clearRequested.store(true,std::memory_order_release);
    AcquireSRWLockExclusive(&eventLock);
    ++shotEpoch;shotReserved=0;
    shotQueued=blastQueued=ringQueued=0;collapseQueue.count=0;strikeQueue.count=0;modelPuffCount=0;
    for(auto& r:recentShots)r=RecentShot{};
    for(JetImpact& i:impacts)i=JetImpact{};
    ReleaseSRWLockExclusive(&eventLock);
    if(pool)pool->Clear();
    if(worldStream)worldStream->Forget();   // the pool emptied them: the cells stream back in
    worldOn=false;worldMapSeen=~0u;worldGround.Reset();
    skyMotion={};mapAir={};SkyClockSync::Reset();windflow::runtime::Reset();
    for(BlastAir& b:blastAir)b.live=false;
    AcquireSRWLockExclusive(&eventLock);
    airBlastQueued=0;
    heatTable.Clear();
    shockTable.Clear();
    lightPool.Clear();bouncePool.Clear();
    ReleaseSRWLockExclusive(&eventLock);
    air::Reset();
    decorations={};decorLogged=0;
    foliage::Reset();
    socks={};
    AcquireSRWLockExclusive(&windLock);deliveredAir={};ReleaseSRWLockExclusive(&windLock);
    wakePeriod=0;wakeCount=0;contactElapsed=0.f;
    poolDropped.store(0,std::memory_order_relaxed);
    anchored=false;spawnDebt=0.0f;lastMs=0;ticked=~ULONGLONG(0);
    bench.started=false;bench.efsTried=false;for(bool& r:bench.efsReady)r=false;stressFired=0;
    anchorReady.store(false,std::memory_order_release);
    AcquireSRWLockExclusive(&publishLock);
    publishedAir.clear();
    heatfield::current={};heatfield::barrels={};publishedSources={};
    publishedHeatCount=publishedShockCount=0;
    publishedGlow.clear();publishedGlowIds.clear();
    publishedLights.clear();publishedBounce.clear();
    publishedWater.clear();publishedSky={};sky={};waterGrid.reset();
    localWeather.reset();publishedWeather={};
    publishedRayGeneration.fetch_add(1,std::memory_order_release);
    publishedSocks={};
    publishedWetness=wetGround=0.f;
    WeatherSync::Clear();WeatherSync::rain=0;WeatherSync::shower=0;
    publishedSkyQuery={};publishedCloud[2]=0.f;
    for(float& h:publishedHaze)h=0.f;
    meteorPublished=false;
    {SequenceLock guard;sequence={};}
    ReleaseSRWLockExclusive(&publishLock);
    glowCache.Clear();
    wakePuffs.store(0,std::memory_order_relaxed);wakeHeat.store(0,std::memory_order_relaxed);
    shapes::Clear();
    probeReset.store(true,std::memory_order_release);
    sceneReleased=false;
}

void QueueLight(const float pos[3],float radius,const float color[3],float ttl,int curve,
                std::uint64_t tag,float wrap,float falloff) noexcept {
    if(!optLights.load(std::memory_order_relaxed) || !lightsHooked)return;
    const auto c=curve>=0 && curve<=3 ? static_cast<lights::Curve>(curve) : lights::Curve::flash;
    AcquireSRWLockExclusive(&eventLock);
    lightPool.Push(pos,radius,color,ttl,c,tag,wrap,falloff);
    ReleaseSRWLockExclusive(&eventLock);
}

void WorldBegin(ID3D11DeviceContext* context,const void* view) noexcept {
    if(!installed.load(std::memory_order_acquire))return;
    retire12::Sweep(context);
    renderer.RetireCloudScene(context);
    if(retire12::Changed() && Cfg().debug) {
        retire12::Report(GetTickCount64(),[](const retire12::Summary& v) noexcept {
            Log("DX12 RETIRE channel=%s id=%u capacity=%zu created=%llu released=%llu deferred=%llu collected=%llu full=%llu failed=%llu",
                v.channel,v.id,v.capacity,v.created,v.released,v.deferred,v.collected,v.full,v.failed);
        });
    }
    BeginNativeField12View();
    // Discard captures before the first stock draw on the replacement device. In particular the first
    // trail must stay stock until its shaders and the new device's bindings have both been acquired.
    if(context && context!=worldContext.Get() && context->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE) {
        fieldcolor::RequestReset();
        ui12::RequestReset();
        mesh12::RequestReset();
        worldContext=context;
        renderer.Reset();
        ResetNativePost12();
        ResetNativeLayer12();
        ResetNativeAO12();
        ResetNativeSky12();
        ResetNativeLeaf12();
        ResetNativePlant12();
        ResetNativeMarks12();
        ResetNativeLighting12();
        ResetNativeCluster12();
        ResetNativeDecal12();
        ResetNativeFXAA12();
        fade=FadeReader{};
        stockProfile=StockProfile{};
        efsGeoms.clear();efsSystem.Reset();efsTextureChain=0;
        trailSystem.Reset();trailSampler.Reset();trailRaster.Reset();
        trailCaptured=false;trailPrepared=0;trailTextureChain=0;
        simRefusedLogged=false;
    }
    nativepool::Begin(context);
    currentView=view;inWorld=MainView(view);
    if(inWorld && context && context==worldContext.Get() && coverageOffline.load(std::memory_order_acquire))
        coverage::World(context,true);
    D3D11_VIEWPORT area{};
    UINT n=1;
    if(inWorld && context)context->RSGetViewports(&n,&area);
    const continuous::ViewKey key{context,view,area.TopLeftX,area.TopLeftY,area.Width,area.Height};
    if(inWorld && n==1)SelectNativeField12View(key);
    BeginContinuousLaserView(key,inWorld && n==1 && optEnabled.load(std::memory_order_relaxed));
    if(inWorld)std::memcpy(splitView,static_cast<const unsigned char*>(view)+0x20,sizeof(splitView));
    observedDepth.Reset();observedFormat=0;observedIds.Reset();observedIdsFormat=0;fade.copiedThisWorld=false;
    litCapture.Reset();
    ClearCollected();
    if(inWorld && optProbe.load(std::memory_order_relaxed) && !coverage::Requested())stockProfile.ViewBegins(context);
}

namespace {
void ObserveOpaque(ID3D11DeviceContext* context) noexcept {
    if(!inWorld || !context)return;
    ComPtr<ID3D11DepthStencilView> dsv;
    ID3D11RenderTargetView* drawnTo[5]{};
    context->OMGetRenderTargets(5,drawnTo,&dsv);
    if(drawnTo[4]) {
        D3D11_RENDER_TARGET_VIEW_DESC r{};drawnTo[4]->GetDesc(&r);
        ComPtr<ID3D11Resource> res;drawnTo[4]->GetResource(&res);
        if(r.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2D && r.Texture2D.MipSlice==0 && SUCCEEDED(res.As(&observedIds)))observedIdsFormat=static_cast<unsigned>(r.Format);
    }
    for(ID3D11RenderTargetView* const t:drawnTo)if(t)t->Release();
    if(!dsv)return;
    D3D11_DEPTH_STENCIL_VIEW_DESC d{};dsv->GetDesc(&d);
    if(d.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D || d.Texture2D.MipSlice!=0)return;
    ComPtr<ID3D11Resource> res;dsv->GetResource(&res);
    if(FAILED(res.As(&observedDepth))){observedDepth.Reset();return;}
    observedFormat=static_cast<unsigned>(d.Format);
}

struct PackStats { unsigned jobs=0,ready=0,views=0,direct=0;double wait=0; };
PackStats packs;
void PackNative() {
    // The records' payloads regrouped: instances, or a trail kind's quads.
    drawInstances.clear();drawInstances.reserve(nativeInstances.size());
    drawTrail.clear();drawTrail.reserve(nativeTrail.size());
    submission.Pack(nativeBatches,SameBatch,OrderFree,[&](const NativeBatch& r) {
        if(IsTrail(r.kind)) {
            const std::size_t at=drawTrail.size();
            drawTrail.insert(drawTrail.end(),nativeTrail.begin()+r.start,nativeTrail.begin()+r.start+r.count);
            return at;
        }
        const std::size_t at=drawInstances.size();
        drawInstances.insert(drawInstances.end(),nativeInstances.begin()+r.start,nativeInstances.begin()+r.start+r.count);
        return at;
    });
}
}

void WorldEnd(ID3D11DeviceContext* context,const void* view) noexcept {
    lighting12::EndShadowView();
    EndContinuousLaserView();
    // An early exit (including an exception during shape staging) revokes this
    // viewport's proof. Other particle batches can succeed without the beam.
    struct LaserReceipt {
        bool submitted=false,idle=false;
        ~LaserReceipt() { ContinuousLaserDrawResult(submitted,idle); }
    } laser;
    if(!installed.load(std::memory_order_acquire) || view!=currentView || !inWorld) {inWorld=false;return;}
    inWorld=false;
    if(!coverage::Requested())stockProfile.ViewEnds(context);
    if(probeReset.exchange(false,std::memory_order_acq_rel)){probe=Probe{};efsProbe=EfsProbe{};trailProbe=TrailProbe{};}
    // Poll old uploads even on a disabled view. A reset can also occur
    // between this early check and the locked publication handoff below.
    static thread_local std::uint64_t sceneGeneration=0;
    const auto announced=publishedRayGeneration.load(std::memory_order_acquire);
    renderer.RetireRayScene(sceneGeneration!=announced);
    sceneGeneration=announced;
    const bool enabled=optEnabled.load(std::memory_order_relaxed);
    const bool wantProbe=optProbe.load(std::memory_order_relaxed);
    if(!context){ClearCollected();return;}
    const double t0=NowMs();
    if(!flipGiven && flipReady.load(std::memory_order_acquire)){renderer.TakeFlipbook(flipPixels);flipGiven=true;}
    try {
        ViewParams vp{};
        ReadMatrices(view,vp);
        scars::Visible scarsHere;
        scars::InView(vp.view,vp.proj,scarsHere);
        vp.scars=&scarsHere;
        if(!enabled && scarsHere.empty() && !worm::Active()){ClearCollected();return;}
        // inWorld is already false: all native records for this view
        // are frozen. Overlap their packing with the snapshot handoff,
        // depth/lighting setup and glow selection on the immediate thread.
        // Destruction of an async future also joins on exception, before
        // the catch below clears the view's source vectors.
        const bool readyProbe=optPackingStats.load(std::memory_order_relaxed);
        std::future<void> preparation;
        // Captured runs already in submission order can upload directly
        // from their retained vectors. Only interleaved runs need packing.
        const bool direct=static_cast<std::size_t>(coalescing.draws)==nativeBatches.size();
        // Small jobs take less than a thread handoff. Only overlap
        // regrouping on large, interleaved views.
        if(enabled && !direct && (nativeBatches.size()>=512 || nativeInstances.size()+nativeTrail.size()>=8192)) {
            try { preparation=std::async(std::launch::async,PackNative); }
            catch(const std::system_error&) { /* no worker available; pack here at the join */ }
        }
        if(!renderRecords)renderRecords=std::make_unique<RecordBacklog>();
        AcquireSRWLockExclusive(&publishLock);
        // Our own records waited out a move of the origin here; the published ones moved with the game thread.
        const float moved[3]{publishedMoved[0]-renderSim.moved[0],publishedMoved[1]-renderSim.moved[1],publishedMoved[2]-renderSim.moved[2]};
        renderRecords->MoveOrigin(moved);
        std::memcpy(renderSim.moved,publishedMoved,sizeof(renderSim.moved));
        if(publishedRecords)renderRecords->Take(*publishedRecords);
        if(renderDescVersion!=publishedDescVersion){renderDescs.assign(publishedDescs.begin(),publishedDescs.end());renderDescVersion=publishedDescVersion;}
        const auto captured=publishedRayGeneration.load(std::memory_order_relaxed);
        vp.wetness=publishedWetness;
        vp.eyeIndex=At<unsigned>(view,0);
        vp.rayMode=enabled && vp.eyeIndex<2 ? optRayMode.load(std::memory_order_relaxed) : 0;
        vp.worldSnapshot=publishedWeather.count && vp.rayMode ?
            publishedWeather.mesh[vp.eyeIndex<publishedWeather.count ? vp.eyeIndex : 0u] : nullptr;
        const auto actors=publishedWeather.count && vp.rayMode ?
            publishedWeather.actors[vp.eyeIndex<publishedWeather.count ? vp.eyeIndex : 0u] : nullptr;
        if(vp.worldSnapshot) {
            vp.geometry=vp.worldSnapshot->data();
            vp.triangleCount=static_cast<unsigned>(vp.worldSnapshot->size());
        }
        if(actors){vp.actorSnapshot=actors;vp.actors=actors->data();vp.actorCount=static_cast<unsigned>(actors->size());}
        renderSim.fields=optAir.load(std::memory_order_relaxed) ? publishedWeather.count : 0u;
        renderSim.ambient=publishedWeather.ambient;
        for(unsigned i=0;i<2;++i)renderSim.walls[i]=i<renderSim.fields ? publishedWeather.field[i] : boundary::Mask{};
        for(const auto& light:publishedBounce) {
            if(vp.bounceCount>=4)break;
            auto& dst=vp.bounce[vp.bounceCount++];
            std::memcpy(dst,light.pos,12);dst[3]=light.radius;
            std::memcpy(dst+4,light.color,12);
        }
        const SkyFrame frame=publishedSky;renderWater=publishedWater;
        const auto indicators=publishedSocks;
        renderAir.assign(publishedAir.begin(),publishedAir.end());
        renderSim.sources=publishedSources;std::memcpy(renderSim.eye,publishedEye,sizeof(publishedEye));
        renderSim.now=publishedNow;std::memcpy(renderSim.wind,publishedWind,sizeof(renderSim.wind));
        renderSim.highWater=publishedHighWater;renderLive=publishedLive;
        std::memcpy(renderHeat,publishedHeat,sizeof(heat::Prim)*static_cast<std::size_t>(publishedHeatCount));
        renderHeatCount=publishedHeatCount;
        std::memcpy(renderShock,publishedShock,sizeof(shot::Prim)*static_cast<std::size_t>(publishedShockCount));
        renderShockCount=publishedShockCount;
        std::memcpy(renderCloud,publishedCloud,sizeof(renderCloud));
        const auto& publishedMotion=publishedSkyQuery.motion;
        renderSim.sky=publishedMotion.travel;
        vp.cloudMotion[0]=publishedMotion.shift[0]+renderSim.sky.x;
        vp.cloudMotion[1]=publishedMotion.shift[2]+renderSim.sky.z;
        vp.cloudMotion[2]=publishedMotion.shift[1];
        vp.cloudMotion[3]=publishedMotion.billow;
        std::memcpy(renderHaze,publishedHaze,sizeof(renderHaze));std::memcpy(renderHazeColor,publishedHazeColor,sizeof(renderHazeColor));
        renderGlow.assign(publishedGlow.begin(),publishedGlow.end());
        renderGlowIds.assign(publishedGlowIds.begin(),publishedGlowIds.end());
        float anchorNow[3];std::memcpy(anchorNow,anchorShared,sizeof(anchorNow));
        ReleaseSRWLockExclusive(&publishLock);
        if(captured!=sceneGeneration) {
            renderer.RetireRayScene(true);
            sceneGeneration=captured;
        }
        renderSim.descs=renderDescs.data();renderSim.descCount=static_cast<int>(renderDescs.size());renderSim.descVersion=renderDescVersion;
        renderSim.records=renderRecords->Records().data();renderSim.recordCount=static_cast<int>(renderRecords->Records().size());
        renderSim.clear=renderRecords->Clear();
        renderSim.disturbers=renderAir.data();renderSim.disturberCount=static_cast<int>(renderAir.size());
        // The depth: what is bound at the world's end, else the scene depth seen in this view's opaque pass.
        ComPtr<ID3D11DepthStencilView> dsv;
        context->OMGetRenderTargets(0,nullptr,&dsv);
        ComPtr<ID3D11Texture2D> depth;unsigned format=0;const char* source="none";
        if(dsv) {
            D3D11_DEPTH_STENCIL_VIEW_DESC d{};dsv->GetDesc(&d);ComPtr<ID3D11Resource> res;dsv->GetResource(&res);
            if(d.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2D && SUCCEEDED(res.As(&depth))){format=static_cast<unsigned>(d.Format);source="bound";}
        }
        if(!depth && observedDepth){depth=observedDepth;format=observedFormat;source="observed";}
        if(!enabled) {
            if(depth)renderer.Draw(context,depth.Get(),format,vp,nullptr,0,nullptr);
            ClearCollected();return;
        }
        ReadLight(vp);
        fade.Read(context);
        vp.fadeMul=fade.mul;vp.fadeAdd=fade.add;
        vp.exposure=exposure;
        vp.lights=litCapture.Lights();
        EfsReadGeometry(context);
        vp.efsSystem=efsSystem.Get();
        if(trailWanted && trailPrepared==0) {
            // The stock trail shaders out of the image (their DXBC headers checked), once: refused, trails stay stock.
            const unsigned char* tvs=image+kTrailVs;const unsigned char* tps=image+kTrailPs;
            const bool blobs=DxbcAt(tvs,kTrailVsBytes) && DxbcAt(tps,kTrailPsBytes) && Readable(image+kTrailColor,16);
            const bool made=blobs && renderer.PrepareTrails(context,tvs,kTrailVsBytes,tps,kTrailPsBytes,
                                                           reinterpret_cast<const float*>(image+kTrailColor));
            trailPrepared=made ? 1 : -1;
            Log("GPUFX trail shaders VS EDF+%X (%u bytes) PS EDF+%X (%u bytes): %s",kTrailVs,kTrailVsBytes,kTrailPs,kTrailPsBytes,
                made ? "ready, trails taken over" : blobs ? "refused by the device; trails stay stock" : "not as expected; trails stay stock");
        }
        vp.trailSystem=trailSystem.Get();vp.trailSampler=trailSampler.Get();vp.trailRaster=trailRaster.Get();
        if(optProbe.load(std::memory_order_relaxed) && efsSysDumps>=1 && efsSysDumps<8 && efsProbe.replaced>0)EfsDumpSystem(context,efsSystem.Get(),"at world end");
        batches.clear();
        // Ours: the GPU particles (simulated in the Draw: vp.sim), culled, thinned to the fill budget and sorted there.
        vp.sim=&renderSim;
        vp.heat=renderHeat;vp.heatCount=renderHeatCount;vp.shock=renderShock;vp.shockCount=renderShockCount;vp.clock=renderSim.now;
        std::memcpy(vp.cloud,renderCloud,sizeof(renderCloud));
        vp.nativeCloud=vp.eyeIndex<2 && optNativeCloud.load(std::memory_order_relaxed);
        vp.nativeAtmosphere=vp.nativeCloud && optNativeAir.load(std::memory_order_relaxed);
        vp.nativeRayPack=vp.nativeCloud && vp.rayMode>0 && optNativeRayPack.load(std::memory_order_relaxed);
        vp.nativeScars=vp.nativeCloud && optNativeScars.load(std::memory_order_relaxed);
        std::memcpy(vp.haze,renderHaze,sizeof(vp.haze));std::memcpy(vp.hazeColor,renderHazeColor,sizeof(vp.hazeColor));
        if(renderSim.highWater>0 && flipGiven) {
            Batch b{};b.gpu=true;
            b.fillBudget=kFillPixels/static_cast<float>(lastTargetPixels ? lastTargetPixels : 3840u*2160u);
            batches.push_back(b);
        }
        // The rounds' halos: their own fill budget, one additive batch (Kind::glow draws its own falloff; the renderer
        // still binds a texture: the flipbook, not sampled for it).
        if(!renderGlow.empty() && renderGlowIds.size()==renderGlow.size()) {
            const float screens=kGlowFillPixels/static_cast<float>(lastTargetPixels ? lastTargetPixels : 3840u*2160u);
            const Thinned t=ThinToBudget(renderGlow.data(),renderGlowIds.data(),static_cast<int>(renderGlow.size()),vp.view,vp.proj,
                                         vp.proj[11]<0.0f,screens,glowScratch);
            renderGlow.resize(static_cast<std::size_t>(t.count));
        }
        if(!renderGlow.empty() && flipGiven) {
            Batch b{};b.instances=renderGlow.data();b.count=static_cast<int>(renderGlow.size());
            b.kind=Kind::glow;b.gridX=b.gridY=b.frames=1;b.sorted=false;
            batches.push_back(b);
        }
        // Prepare shapes and beams in parallel with the stock batches; submit them last.
        shapes::Take(renderShapes);
        if(enabled)wingenergy::Append(renderShapes);
        renderShapes.insert(renderShapes.end(),renderWater.begin(),renderWater.end());
        if(enabled)indicators.Draw(vp.view,vp.proj,renderShapes);
        frame.Draw(vp.view,renderShapes);
        const auto beforeLasers=renderShapes.size();
        AppendContinuousLasers(view,renderShapes);
        // Join before resolving texture pointers or reading any packed span.
        if(preparation.valid()) {
            const double began=NowMs();
            if(readyProbe && preparation.wait_for(std::chrono::seconds(0))==std::future_status::ready)++packs.ready;
            preparation.get();
            if(readyProbe){++packs.jobs;packs.wait+=NowMs()-began;}
        } else if(!direct)PackNative();
        if(readyProbe && direct)++packs.direct;
        if(readyProbe && ++packs.views==300) {
            Log("PERF PACK views=%u async=%u ready=%u wait=%.3f ms direct=%u",packs.views,packs.jobs,packs.ready,packs.wait,packs.direct);
            packs={};
        }
        const std::size_t draws=direct ? nativeBatches.size() : submission.draws.size();
        probe.records+=static_cast<unsigned>(nativeBatches.size());probe.draws+=static_cast<unsigned>(draws);++probe.views;
        for(std::size_t index=0;index<draws;++index) {
            const auto span=direct ? DrawSpan{index,nativeBatches[index].start,nativeBatches[index].count} : submission.draws[index];
            const auto& nb=nativeBatches[span.key];
            Batch b{};b.texture=nb.texture.Get();b.kind=nb.kind;b.frames=nb.frames;
            b.gridX=b.gridY=nb.grid;b.frames=nb.frames;b.cornerScale=0.70710678f;b.uInset=0.0005f;b.sorted=false;
            if(IsTrail(nb.kind)){b.trail=(direct ? nativeTrail : drawTrail).data()+span.start;b.depthFunc=nb.depthFunc;}
            else b.instances=(direct ? nativeInstances : drawInstances).data()+span.start;
            b.count=span.count;
            b.litSet=nb.litSet;std::memcpy(b.litWeights,nb.litWeights,sizeof(b.litWeights));
            b.moreCount=nb.moreCount;
            for(int i=0;i<nb.moreCount;++i)b.more[i]=nb.more[i].Get();
            if(nb.geom>=0 && static_cast<std::size_t>(nb.geom)<efsGeoms.size())std::memcpy(b.efsFetch,efsGeoms[nb.geom].strip,sizeof(b.efsFetch));
            batches.push_back(b);
        }
        // Soot is on the scene's own surfaces: under every particle, the other shapes last.
        const auto soots=std::stable_partition(renderShapes.begin(),renderShapes.end(),[](const ShapePrim& s) { return s.type==static_cast<std::uint32_t>(ShapeType::soot); });
        const std::size_t sooty=static_cast<std::size_t>(soots-renderShapes.begin());
        if(sooty) {
            Batch b{};b.kind=Kind::shape;b.shapes=renderShapes.data();b.count=static_cast<int>(sooty);b.sorted=false;b.soot=true;
            batches.insert(batches.begin(),b);
            vp.ids=observedIds.Get();vp.idsFormat=observedIdsFormat;
        }
        if(sooty<renderShapes.size()) {
            Batch b{};b.kind=Kind::shape;b.shapes=renderShapes.data()+sooty;b.count=static_cast<int>(renderShapes.size()-sooty);b.sorted=true;
            batches.push_back(b);
        }
        Stats st{};
        bool drew=false;
        vp.profile=optProbe.load(std::memory_order_relaxed) && !coverage::Requested();
        if((worm::Active() || !batches.empty() || !scarsHere.empty() || vp.heatCount>0 || vp.shockCount>0 || vp.haze[3]>0.0f || vp.cloud[2]!=0.f || vp.bounceCount || vp.rayMode) && depth)
            drew=renderer.Draw(context,depth.Get(),format,vp,batches.data(),static_cast<int>(batches.size()),&st);
        if(vp.nativeAtmosphere && (st.atmosphereAttempted || st.ray12Packed)) {
            struct AirPasses {std::uint64_t requested=0,submitted=0,reused=0,forwarded=0,host=0;};
            static thread_local AirPasses meters[2];
            auto& meter=meters[vp.eyeIndex];
            meter.requested+=st.atmosphereAttempted;
            meter.submitted+=st.atmosphere12;meter.reused+=st.atmosphereHistory;
            meter.forwarded+=st.ray12Direct;
            meter.host+=st.atmosphereAttempted && !st.atmosphere12;
            if(meter.requested==1 || (st.atmosphere12 && meter.submitted==1) ||
               (st.atmosphereFailure && meter.host==1) || (st.atmosphereAttempted && !(meter.requested%300)))
                Log("GPUFX ATMOSPHERE12 view=%u calls=%llu native=%llu history=%llu directToRays=%llu fallback=%llu last=%s",
                    vp.eyeIndex,meter.requested,meter.submitted,meter.reused,meter.forwarded,meter.host,
                    st.atmosphereFailure?st.atmosphereFailure:st.atmosphere12?"active":"pending");
        }
        if(vp.nativeRayPack && (st.ray12Packed || st.ray12Failure)) {
            struct RayPackCounts {unsigned calls=0,drawn=0,failures=0;};
            static thread_local RayPackCounts packCounts[2];
            auto& packHistory=packCounts[vp.eyeIndex];
            ++packHistory.calls;
            if(st.ray12Packed)++packHistory.drawn;
            if(st.ray12Failure)++packHistory.failures;
            if(packHistory.calls==1 || packHistory.calls%600==0 || (st.ray12Failure && packHistory.failures==1))
                Log("GPUFX PACK12 view=%u calls=%u draws=%u failed=%u last=%s",vp.eyeIndex,packHistory.calls,
                    packHistory.drawn,packHistory.failures,st.ray12Failure ? st.ray12Failure : "active");
        }
        if(vp.nativeScars && (st.scars12Drawn || st.scars12Failure)) {
            struct GroundStats {unsigned calls=0,draws=0,failures=0;};
            static thread_local GroundStats terrainDecalStats[2];
            auto& stats=terrainDecalStats[vp.eyeIndex];
            ++stats.calls;
            stats.draws+=st.scars12Drawn;
            if(st.scars12Failure)++stats.failures;
            if(stats.calls==1 || stats.calls%300==0 || (st.scars12Failure && stats.failures==1))
                Log("GPUFX SCARS12 view=%u calls=%u draws=%u failed=%u last=%s",vp.eyeIndex,stats.calls,
                    stats.draws,stats.failures,st.scars12Failure ? st.scars12Failure : "active");
        }
        if(vp.nativeCloud && vp.cloud[2]>0.f) {
            struct CloudStats {unsigned draws=0,frames=0,failures=0;bool active=false;};
            static thread_local CloudStats counts[2];
            auto& q=counts[vp.eyeIndex];
            ++q.frames;
            q.draws+=st.cloud12Drawn ? 1u : 0u;
            q.failures+=st.cloud12Failure ? 1u : 0u;
            if(q.frames==600 || (!q.active && (st.cloud12Drawn || st.cloud12Failure)) ||
               (st.cloud12Failure && q.failures==1)) {
                Log("GPUFX CLOUD12 view=%u frames=%u raster=%u failed=%u last=%s",vp.eyeIndex,q.frames,q.draws,q.failures,
                    st.cloud12Failure ? st.cloud12Failure : st.cloud12Drawn ? "active" : "waiting");
                if(q.frames==600)q={};
                q.active=true;
            }
        }
        if(st.air.count && TryAcquireSRWLockExclusive(&windLock)) {
            deliveredAir=st.air;ReleaseSRWLockExclusive(&windLock);
        }
        if(vp.rayMode) {
            using Status=rays::Composition;
            struct Counts {
                unsigned frames=0,queue=0,done=0,age=0,rebuilds=0,peak=0,actorPeak=0,actorFrames=0;
                unsigned reasons[static_cast<unsigned>(Status::count)]{};
                std::uint64_t generation=0;
                float maxLag=0;
                bool reported=false;
            };
            static thread_local Counts counters[2];
            auto& m=counters[vp.eyeIndex];
            if(m.generation!=sceneGeneration){m={};m.generation=sceneGeneration;}
            m.frames++;m.queue+=st.rayQueued;m.done+=st.rayComposed;m.age+=st.rayAge;
            m.rebuilds+=st.rayRebuilt;m.peak=(std::max)(m.peak,vp.triangleCount);
            m.actorPeak=(std::max)(m.actorPeak,vp.actorCount);
            m.actorFrames+=(vp.actorCount && st.rayQueued) ? 1u : 0u;
            ++m.reasons[static_cast<unsigned>(st.rayStatus)];
            m.maxLag=(std::max)(m.maxLag,st.rayLag);
            if(m.frames==600 || (!m.reported && (st.rayFailure || st.rayComposed))) {
                Log("GPUFX DXR mode=%d view=%u frames=%u queued=%u composed=%u ageSum=%u extra=%u %s hr=%08lX worldBuilds=%u peakExtra=%u actorPeak=%u actorFrames=%u",
                    vp.rayMode,vp.eyeIndex,m.frames,m.queue,m.done,m.age,vp.triangleCount,
                    st.rayFailure ? st.rayFailure : st.rayComposed ? "active" : "fallback",st.rayError,m.rebuilds,m.peak,m.actorPeak,m.actorFrames);
                const auto reason=[&](Status code){return m.reasons[static_cast<unsigned>(code)];};
                Log("GPUFX DXR composition view=%u frames=%u unavailable=%u startup=%u busy=%u prepareFailed=%u noInput=%u rejected=%u noHistory=%u clockReversed=%u expired=%u originChanged=%u mapFailed=%u composed=%u maxLagMs=%.3f",
                    vp.eyeIndex,m.frames,reason(Status::unavailable),reason(Status::startup),reason(Status::busy),
                    reason(Status::prepareFailed),reason(Status::noInput),reason(Status::rejected),reason(Status::noHistory),
                    reason(Status::clockReversed),reason(Status::expired),reason(Status::originChanged),reason(Status::mapFailed),
                    reason(Status::composed),m.maxLag*1000.f);
                const auto& ac=st.actorCoverage;
                Log("GPUFX DXR bone totals view=%u requested=%llu submitted=%llu completed=%llu extra=%llu extraCompleted=%llu lost=%llu expanded=%llu limited=%llu peak=%u capacity=%u grows=%llu allocFailures=%llu extraUploadBytes=%llu",
                    vp.eyeIndex,ac.requested,ac.submitted,ac.completed,ac.extra,ac.extraCompleted,ac.lost,ac.expanded,ac.limited,ac.peak,ac.capacity,
                    ac.grownSlots,ac.allocationFailures,ac.extraUploadBytes);
                m={};m.generation=sceneGeneration;m.reported=true;
            }
        }
        laser.submitted=continuous::Submitted(drew,beforeLasers,renderShapes.size(),st.shapesDrawn);
        laser.idle=beforeLasers==renderShapes.size() && depth.Get()!=nullptr;
        if(sooty && drew)shapes::SootDrawn(st.sootMs,observedIds!=nullptr);
        if(drew){Calibrate(st,vp);lastTargetPixels=static_cast<unsigned>(st.viewport[2]*st.viewport[3]);}
        // Applied: gone; else kept (merged with the next frame's) for the next Draw that runs.
        if(st.simulated)renderRecords->Drop();
        if(st.simRefused && !simRefusedLogged) {
            simRefusedLogged=true;
            Log("GPUFX GPU particles off: %s (the device has no usable cs_5_0; our smoke, dust and clouds are not drawn)",st.simRefused);
        }
        ClearCollected();litCapture.Reset();
        const double ms=NowMs()-t0;
        probe.cpuMs+=ms;++probe.cpuSamples;
        for(int a=0;a<2;++a){const float j=vp.proj[8+a];probe.jitterMin[a]=(std::min)(probe.jitterMin[a],j);probe.jitterMax[a]=(std::max)(probe.jitterMax[a],j);}
        if(!wantProbe && !Cfg().perfCombat)return;
        if(wantProbe && !probe.lightLogged){probe.lightLogged=true;LogLight();}
        const ULONGLONG now=GetTickCount64();
        if(probe.loggedAt && now-probe.loggedAt<5000)return;
        probe.loggedAt=now;
        Log("GPUFX view=%p idx=%d rt %ux%u fmt=%u samples=%u vp=%.0f,%.0f %.0fx%.0f depth=%s fmt=%u reversed=%d negZ=%d drawn=%d batches=%d%s%s "
            "cpu=%.3f ms gpu=%.3f ms fill=%.1f screens",view,At<int>(view,0),st.width,st.height,st.colorFormat,st.samples,st.viewport[0],st.viewport[1],st.viewport[2],
            st.viewport[3],source,format,st.reversed,st.lookNegZ,st.drawn,st.batches,drew ? "" : " refused: ",drew ? "" : (st.refused ? st.refused : "nothing to draw"),
            probe.cpuSamples ? probe.cpuMs/probe.cpuSamples : 0.0,st.gpuMs,
            st.pixelsShaded>=0.0 && st.viewport[2]>0.0f ? st.pixelsShaded/(static_cast<double>(st.viewport[2])*st.viewport[3]) : -1.0);
        Log("GPUFX   upload: instances=%d capacity=%d",st.uploadInstances,st.uploadCapacity);
        Log("GPUFX   layers %s: shots %u blasts %u -> particles %u, queue full %u",optLayers.load(std::memory_order_relaxed) ? "on" : "off",
            layerShots.load(std::memory_order_relaxed),layerBlasts.load(std::memory_order_relaxed),
            layerParticles.load(std::memory_order_relaxed),layerQueueFull.load(std::memory_order_relaxed));
        if(!wantProbe) {
            probe.cpuMs=0.0;probe.cpuSamples=0;
            return;
        }
        Log("GPUFX   gpu by bucket (ms, instances): ours %.3f %d, stock %.3f %d, lit 0xC08 %.3f %d, lit 0xA40 %.3f %d, efs %.3f %d, trails %.3f %d",
            st.bucketMs[0],st.bucketDrawn[0],st.bucketMs[1],st.bucketDrawn[1],st.bucketMs[2],st.bucketDrawn[2],st.bucketMs[3],st.bucketDrawn[3],
            st.bucketMs[4],st.bucketDrawn[4],st.bucketMs[5],st.bucketDrawn[5]);
        Log("GPUFX   round glows: %u glowing rounds, %u halos published, %d drawn this view (the stock-kinds bucket); "
            "not drawn: %u dead (trail fading), %u unlit (coasting)",
            glowSeen.load(std::memory_order_relaxed),glowKept.load(std::memory_order_relaxed),static_cast<int>(renderGlow.size()),
            glowDead.load(std::memory_order_relaxed),glowUnlit.load(std::memory_order_relaxed));
        Log("GPUFX   flight wakes: %d heat capsules published, %d vapour puffs spawned",
            wakeHeat.load(std::memory_order_relaxed),wakePuffs.load(std::memory_order_relaxed));
        Log("GPUFX   shapes: %d live, %d primitives published, %d drawn this view (ours bucket), lens %s",shapes::LiveCount(),
            static_cast<int>(renderShapes.size()),st.shapesDrawn,st.sceneColor ? "bends the scene colour" : "approximated or none");
        {
            const double screen=st.viewport[2]>0.0f ? static_cast<double>(st.viewport[2])*st.viewport[3] : 3840.0*2160.0;
            Log("GPUFX   ours px by bucket (screens): ours %.2f, stock %.2f, lit 0xC08 %.2f, lit 0xA40 %.2f, efs %.2f, trails %.2f",
                st.bucketPixels[0]/screen,st.bucketPixels[1]/screen,st.bucketPixels[2]/screen,st.bucketPixels[3]/screen,st.bucketPixels[4]/screen,
                st.bucketPixels[5]/screen);
            const StockProfile& sp=stockProfile;
            if(sp.have)Log("GPUFX   stock draws by bucket (ms, draws, cards, px screens): unlit %.3f %d %d %.2f, lit 0xC08 %.3f %d %d %.2f, "
                "lit 0xA40 %.3f %d %d %.2f, efs %.3f %d %d %.2f, trails %.3f %d %d %.2f",sp.ms[1],sp.draws[1],sp.cardsDone[1],sp.pixels[1]/screen,
                sp.ms[2],sp.draws[2],sp.cardsDone[2],sp.pixels[2]/screen,sp.ms[3],sp.draws[3],sp.cardsDone[3],sp.pixels[3]/screen,sp.ms[4],sp.draws[4],
                sp.cardsDone[4],sp.pixels[4]/screen,sp.ms[5],sp.draws[5],sp.cardsDone[5],sp.pixels[5]/screen);
            if(stockProfile.state==0 && !coverage::Requested())stockProfile.state=1;
        }
        const float* P=vp.proj;const float* V=vp.view;
        Log("GPUFX   P=[%.4f %.4f %.4f %.4f | %.4f %.4f %.4f %.4f | %.4f %.4f %.6f %.4f | %.4f %.4f %.6f %.4f] jitter x %.6f..%.6f y %.6f..%.6f",
            P[0],P[1],P[2],P[3],P[4],P[5],P[6],P[7],P[8],P[9],P[10],P[11],P[12],P[13],P[14],P[15],
            probe.jitterMin[0],probe.jitterMax[0],probe.jitterMin[1],probe.jitterMax[1]);
        Log("GPUFX   V=[%.3f %.3f %.3f | %.3f %.3f %.3f | %.3f %.3f %.3f | T %.2f %.2f %.2f]",V[0],V[1],V[2],V[4],V[5],V[6],V[8],V[9],V[10],V[12],V[13],V[14]);
        if(anchorReady.load(std::memory_order_acquire) && st.viewport[2]>0.0f) {
            const float air[3]{anchorNow[0],anchorNow[1]+4.0f,anchorNow[2]};
            float v4[4],c4[4];TransformPoint(air,vp.view,v4);
            for(int c=0;c<4;++c)c4[c]=v4[0]*P[c]+v4[1]*P[4+c]+v4[2]*P[8+c]+v4[3]*P[12+c];
            if(c4[3]!=0.0f)Log("GPUFX   test air card -> view z=%.2f, pixel %.0f,%.0f (ndc %.3f %.3f %.4f)",v4[2],
                st.viewport[0]+(c4[0]/c4[3]*0.5f+0.5f)*st.viewport[2],st.viewport[1]+(0.5f-c4[1]/c4[3]*0.5f)*st.viewport[3],c4[0]/c4[3],c4[1]/c4[3],c4[2]/c4[3]);
        }
        Log("GPUFX   own live=%d/%d dropped=%u; stock draws=%u (pass2 %u, pass5 %u) core draws=%u taken over=%u (cores %u) refused=%u "
            "(lit %u blend %u grid %u) outside the world view=%u chain=%d",
            renderLive,kGpuParticles,poolDropped.load(std::memory_order_relaxed),probe.nativeCalls,probe.byPass[2],probe.byPass[5],
            probe.coreCalls,probe.nativeReplaced,probe.coreReplaced,probe.nativeRefused,probe.refusedLit,probe.refusedBlend,probe.refusedGrid,
            probe.nativeOutside,textureChain.load(std::memory_order_relaxed));
        Log("GPUFX   gpu particles: slots %d (live %d), clock %.2f s, air %d, fill budget %.1f screens, %s",st.gpuSlots,renderLive,
            static_cast<double>(renderSim.now),static_cast<int>(renderAir.size()),
            kFillPixels/static_cast<float>(lastTargetPixels ? lastTargetPixels : 1u),st.simRefused ? st.simRefused : "simulated on the GPU");
        Log("GPUFX   efs %s: quad draws %u taken over %u (quads %u) outside %u; refused read %u lit %u soft %u blend %u depth %u geom %u "
            "texture %u room %u, split stock %u; system changed %u, texture chain %d (differs from the bound %u), quads known %u",optEfs.load(std::memory_order_relaxed) ? "on" : "off",
            efsProbe.calls,efsProbe.replaced,efsProbe.quads,efsProbe.outside,efsProbe.refusedRead,efsProbe.refusedLit,efsProbe.refusedSoft,
            efsProbe.refusedBlend,efsProbe.refusedDepth,efsProbe.refusedGeom,efsProbe.refusedTexture,efsProbe.refusedRoom,efsProbe.splitStock,
            efsProbe.systemChanged,efsTextureChain,efsProbe.textureMismatch,static_cast<unsigned>(efsGeoms.size()));
        Log("GPUFX   trails %s (shaders %s): draws ext %u locus %u emitting %u, taken over %u (quads %u) outside %u; refused material %u "
            "mode %u read %u blend %u depth %u pipeline %u texture %u system %u room %u, split stock %u; system changed %u, texture chain %d "
            "(differs from the bound %u)",optTrails.load(std::memory_order_relaxed) ? "on" : "off",
            trailPrepared==1 ? "ready" : trailPrepared<0 ? "refused" : "not yet",trailProbe.calls[0],trailProbe.calls[1],trailProbe.calls[2],
            trailProbe.replaced,trailProbe.quads,trailProbe.outside,trailProbe.refusedFlag,trailProbe.refusedMode,trailProbe.refusedRead,
            trailProbe.refusedBlend,trailProbe.refusedDepth,trailProbe.refusedPipeline,trailProbe.refusedTexture,trailProbe.refusedSystem,
            trailProbe.refusedRoom,trailProbe.splitStock,trailProbe.systemChanged,trailTextureChain,trailProbe.textureMismatch);
        Log("GPUFX   lit taken over=%u (set 0xC08 %u); lighting captured in %u views, incomplete %u",probe.litReplaced,probe.litSetB,
            probe.litCaptures,probe.litCaptureFailed);
        Log("GPUFX   scene luma median %.3f max %.3f -> exposure %.3f; stock fade (b0 %u bytes, %s) mul %.6f add %.4f",st.sceneLuma,st.sceneLumaMax,
            exposure,fade.bytes,fade.known ? "read" : "not yet",fade.mul,fade.add);
        if(probe.views)Log("GPUFX   coalesced: %u stock draws taken in %u views -> %u draws (%.1f -> %.1f a view)",probe.records,probe.views,
            probe.draws,static_cast<double>(probe.records)/probe.views,static_cast<double>(probe.draws)/probe.views);
        if(probe.views)Log("GPUFX   records by kind %u %u %u %u %u %u %u %u | trails %u %u %u; a new draw after a different kind %u, layout %u, texture %u, other %u; joined by texture table %u",
            probe.kinds[0],probe.kinds[1],probe.kinds[2],probe.kinds[3],probe.kinds[4],probe.kinds[5],probe.kinds[6],probe.kinds[7],
            probe.kinds[8],probe.kinds[9],probe.kinds[10],
            probe.breakKind,probe.breakLayout,probe.breakTexture,probe.breakOther,probe.tableJoins);
        std::memset(probe.kinds,0,sizeof(probe.kinds));probe.breakKind=probe.breakTexture=probe.breakLayout=probe.breakOther=probe.tableJoins=0;
        probe.records=probe.draws=probe.views=0;
        probe.cpuMs=0.0;probe.cpuSamples=0;
        for(int a=0;a<2;++a){probe.jitterMin[a]=1e9f;probe.jitterMax[a]=-1e9f;}
    } catch(...) { ClearCollected(); }
}

} // namespace crew::gpufx
