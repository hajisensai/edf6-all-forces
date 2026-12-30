// GPU particle effects (src/gpufx): the Direct3D 11 half. Render thread only.
// Draws particle batches into the world's HDR colour target at the world's end (thermal.cpp EndHook, before the post
// stage), soft against a private copy of the scene depth. The whole native pipeline is swapped out and back with a
// D3D11.1 context state (SwapDeviceContextState), so no native binding, shader constant or state object changes.
#pragma once
#include "gpufx_heat.h"
#include "gpufx_rays.h"
#include "../wind_runtime.h"
#include "gpufx_shot.h"
#include "gpufx_shapes.h"
#include "gpufx_sim.h"
#include "gpufx_trail.h"
#include "../terrain_scars.h"
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

struct ID3D11Buffer;
struct ID3D11DeviceContext;
struct ID3D11RasterizerState;
struct ID3D11SamplerState;
struct ID3D11ShaderResourceView;
struct ID3D11Texture2D;

namespace crew::gpufx {

struct SimFrame;   // gpufx_compute.h

// How a batch's texels and colours become light. Ours (smoke) is premultiplied (ONE, INV_SRC_ALPHA, the target's alpha
// untouched), so lit smoke and glow sort and draw together. The stock kinds keep the stock blend's effect exactly,
// the target's alpha included (docs/re/gpufx-re.md, forward PS 0x19670A0): blend 1 SRC_ALPHA/INV_SRC_ALPHA with alpha
// ONE/ZERO (drawn premultiplied, the same result), blend 2 ONE/ONE on colour and alpha.
enum class Kind : std::uint32_t {
    smoke=0,          // the procedural flipbook: rg normal, b thickness, a density; lit by sun + ambient
    nativeAlpha=1,    // a stock texture with blend 1: rgb = texel * particle colour, a = sat(texel.a * colour.a) * fade
    nativeAdditive=2, // a stock texture with blend 2: the same rgb and a, added
    // The stock lit particle sets (docs/re/gpufx-re.md, PS 0x196BA60 / VS 0x19848A0): the same rgb and a, the rgb times
    // the stock light sum (four directional lights, the first shadowed, the ambient, the clustered point lights).
    nativeLitAlpha=3,
    nativeLitAdditive=4,
    // The efs renderer's Texture<quad> (docs/re/gpufx-re.md "efs", gpufx_efs.h): two instances a quad (EfsQuad), the
    // stock fog / glow / distance alpha from the system constants (ViewParams::efsSystem), its blends 0 / 1 / 2.
    efsAlpha=5,
    efsAdditive=6,
    efsSubtract=7,
    // The efs RenderInfo trails (docs/re/gpufx-re.md "trails", gpufx_trail.h): quads drawn by the stock trail shaders
    // themselves (Renderer::PrepareTrails), the efs blends 0 / 1 / 2, the stock draw's own depth compare.
    trailAlpha=8,
    trailAdditive=9,
    trailSubtract=10,
    // A round's halo (gpufx_glow.h): no texel, a smooth radial falloff (1 - r^2)^2 times colour x alpha, added
    // (ONE/ONE, the target's alpha untouched), softened against the scene depth over `soft`; the card is pulled half
    // its size towards the camera so the round's own model does not cut it.
    glow=11,
    // The procedural shapes (gpufx_shapes.h): `count` ShapePrims from `shapes` (no instances, no texture), their own
    // VS / PS (ShapeVs / ShapePs), premultiplied (ONE, INV_SRC_ALPHA, the target's alpha untouched: the glowing
    // kinds add, the dark ones cover), soft against the scene in their PS (no hardware depth test). `sorted`: back to
    // front by each primitive's position, stable (a dark core's parts share one and keep their order).
    shape=12
};
constexpr bool IsEfs(Kind k) noexcept { return k==Kind::efsAlpha || k==Kind::efsAdditive || k==Kind::efsSubtract; }
constexpr bool IsTrail(Kind k) noexcept { return k==Kind::trailAlpha || k==Kind::trailAdditive || k==Kind::trailSubtract; }

// The stock lighting a lit batch needs, borrowed from a stock lit draw of this view (gpufx.cpp LitCapture): the
// system constants (xgl_system, 608 bytes), the shadow constants (xgl_additional_light_setting, 400 bytes), the
// shadow map array, the point lights (64-byte records) and the three cluster masks (x, y, depth; 260-byte records).
struct StockLights {
    ID3D11Buffer* system=nullptr;
    ID3D11Buffer* shadow=nullptr;
    ID3D11ShaderResourceView* shadowMap=nullptr;
    ID3D11ShaderResourceView* points=nullptr;
    ID3D11ShaderResourceView* masks[3]{};
    bool Complete() const noexcept { return system && shadow && shadowMap && points && masks[0] && masks[1] && masks[2]; }
};

struct Batch {
    ID3D11ShaderResourceView* texture=nullptr;   // null: the procedural smoke flipbook
    // The stock kinds: the draw's further textures (an instance's slot 1..7 in its `soft`, 0 is `texture`).
    static constexpr int kMore=7;
    ID3D11ShaderResourceView* more[kMore]{};
    int moreCount=0;
    Kind kind=Kind::smoke;
    int gridX=kFlipGrid,gridY=kFlipGrid,frames=kFlipFrames;
    // Corner distance multiplier: 1 = the quad's half width is the instance size (ours); the stock VS places each
    // corner at `size` from the centre (half width size/sqrt 2): 0.7071.
    float cornerScale=1.0f;
    float uInset=0.0f;  // the stock atlas trims 0.0005 off each side of a tile's u range (its VS adds it to frc(u))
    bool sorted=true;   // back to front by this view's depth before the upload
    // The lit kinds: 1 the stock set 0xA40 (the instance's normal, packed into `emissive`: PackNormal), 2 the set 0xC08
    // (an up normal, texels under 0.001 alpha clipped); the normal's weights (core +0x114 normal, +0x118 the corner's
    // direction, +0x11C towards the camera).
    int litSet=0;
    float litWeights[3]{};
    float efsFetch[16]{};   // the efs kinds: the stock quad's four fetch entries (corner xy, uv zw) in strip order
    const Instance* instances=nullptr;
    // The trail kinds: `count` quads from `trail` (no instances), tested against the scene depth by the stock draw's
    // compare (0 none, 1 LESS, 2 LESS_EQUAL; no depth write).
    const TrailQuad* trail=nullptr;
    int depthFunc=0;
    const ShapePrim* shapes=nullptr;   // Kind::shape
    int count=0;
    bool soot=false;                   // Kind::shape, soot alone: timed by itself in every Draw (Stats::sootMs)
    // Kind::smoke only: the GPU particles (gpufx_compute.h) instead of `instances`: culled, thinned to `fillBudget`
    // screens and sorted back to front on the GPU, drawn indirect (`count` ignored).
    bool gpu=false;
    float fillBudget=0.0f;
};

struct ViewParams {
    const scars::Visible* scars=nullptr;
    float view[16];    // world -> view, row vectors (Commander view+0x20)
    float proj[16];    // view -> clip, row vectors (Commander view+0x60)
    float sunWorld[3]{0.35f,0.8f,0.45f};   // towards the sun (normalised by the renderer)
    float sunColor[3]{1.6f,1.5f,1.35f};
    float ambient[3]{0.55f,0.6f,0.7f};
    float exposure=1.0f;   // multiplies lit smoke: the scene's measured light scale (Stats::sceneLuma, gpufx.cpp)
    // The stock particle VS's distance fade (xgl_system cb0[35].z/.w): alpha *= sat(1 - (distance * mul + add)).
    float fadeMul=0.0f,fadeAdd=0.0f;
    StockLights lights;   // lit batches are skipped unless complete
    ID3D11Buffer* efsSystem=nullptr;   // xgl_system as an efs draw bound it (608 bytes); efs batches skipped without
    // The trail kinds: the stock trail draw's own xgl_system (its VS b0), sampler (PS s0) and rasterizer state, bound
    // as they were (null: the D3D default, as for the stock draw); trail batches skipped without the system.
    ID3D11Buffer* trailSystem=nullptr;
    ID3D11SamplerState* trailSampler=nullptr;
    ID3D11RasterizerState* trailRaster=nullptr;
    bool profile=false;   // the probe: a timestamp around every batch, summed per bucket (Stats::bucketMs)
    // The GPU particles' frame (gpufx_compute.h): its records applied and its slots stepped to its clock before any
    // batch (once per clock: a second view of the same frame only applies records it has not seen). Stats::simulated
    // says it was wholly applied; when not (the Draw refused, or an upload of the frame's refused: ComputeSim::Simulate
    // false), the caller keeps the records for the next Draw.
    const SimFrame* sim=nullptr;
    // The aerial perspective (gpufx_world.h Preset): x extinction at the height z (1/m), y 1 / scale height, w the
    // distance the sky counts as (0: none drawn); hazeColor the scattered light's tint. Also fades our own particles.
    // Up to four diffuse secondary emitters on blast contact patches.
    float bounce[4][8]{}; // world pos/radius and reflected radiance/pad
    unsigned bounceCount=0;
    int rayMode=0; // 0 DX11, 1 asynchronous, 2 same-frame diagnostic
    unsigned eyeIndex=0;
    float wetness=0.f;
    rays::Snapshot worldSnapshot; // immutable production data, unowned fixtures still byte-compared
    const rays::Triangle* geometry=nullptr;
    unsigned triangleCount=0;
    const rays::Actor* actors=nullptr;
    unsigned actorCount=0;
    rays::ActorSnapshot actorSnapshot;
    bool nativeAtmosphere=false; // composite HDR directly after packing the current DXR view
    bool nativeCloud=false; // opt in to a same-frame native D3D12 cloud pass
    bool nativeScars=false; // piggyback visible terrain marks on that same submission
    bool nativeRayPack=false; // pack the already prepared DXR slot on that queue too
    float cloud[4]{}; // layer base, depth, coverage, feature size
    float cloudMotion[4]{}; // translated x/z, origin y, vertical billow phase in metres
    float haze[4]{};
    float hazeColor[3]{};
    // The heat haze (gpufx_heat.h Table::Build): its capsules (nearest first, at most heat::kMostSources), drawn last
    // (the scene's colour copied once more): the nearest kMostHeat this view sees (heat::Visible).
    const heat::Prim* heat=nullptr;
    int heatCount=0;
    // The guns' blast rings and hot puffs (gpufx_shot.h Table::Build, nearest first), drawn after the heat haze: the
    // nearest shot::kMostSeen this view sees.
    const shot::Prim* shock=nullptr;
    int shockCount=0;
    // The fifth target of the opaque pass (view position in xyz, the object's id in w) and its view's format: soot lies on what the
    // stock's marks lie on, the map's own (id 1), never on people or vehicles. Null: no soot is drawn.
    ID3D11Texture2D* ids=nullptr;
    unsigned idsFormat=0;
    float clock=0.0f;   // seconds, the haze's noise
};

// A unit normal into a float's bits (10 bits a component, below the NaN patterns) and back (the HLSL decodes it).
inline float PackNormal(const float n[3]) noexcept {
    std::uint32_t u=0;
    for(int i=0;i<3;++i) {
        float v=n[i]<-1.0f ? -1.0f : n[i]>1.0f ? 1.0f : n[i];
        u|=static_cast<std::uint32_t>((v*0.5f+0.5f)*1023.0f+0.5f)<<(10*i);
    }
    float f;static_assert(sizeof(f)==sizeof(u));
    std::memcpy(&f,&u,sizeof(f));
    return f;
}

// Lit particle snapshots pass the three rotated components and one
// unused homogeneous lane. Preserve the original normalisation epsilon,
// divide and 10-bit rounding for each component.
inline float PackSnapshotNormal(const float (&w)[4],float len) noexcept {
#if defined(_M_X64) || defined(__SSE2__)
    if(len<std::numeric_limits<float>::infinity()) {
        auto d=_mm_and_ps(_mm_loadu_ps(w),_mm_castsi128_ps(_mm_set_epi32(0,-1,-1,-1)));
        if(len>1e-6f)d=_mm_div_ps(d,_mm_set1_ps(len));
        d=_mm_min_ps(_mm_set1_ps(1.f),_mm_max_ps(_mm_set1_ps(-1.f),d));
        const auto half=_mm_set1_ps(.5f);
        d=_mm_add_ps(_mm_mul_ps(d,half),half);
        const auto bits=_mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(d,_mm_set1_ps(1023.f)),half));
        const auto x=static_cast<std::uint32_t>(_mm_cvtsi128_si32(bits));
        const auto y=static_cast<std::uint32_t>(_mm_cvtsi128_si32(_mm_srli_si128(bits,4)));
        const auto z=static_cast<std::uint32_t>(_mm_cvtsi128_si32(_mm_srli_si128(bits,8)));
        const auto packed=x|(y<<10)|(z<<20);
        float out;std::memcpy(&out,&packed,sizeof(out));return out;
    }
#endif
    float v[3]{w[0],w[1],w[2]};
    if(len>1e-6f)for(float& component:v)component/=len;
    return PackNormal(v);
}

struct Stats {
    // The surface met (for the probe log): bound colour target and the depth used.
    unsigned width=0,height=0,colorFormat=0,depthFormat=0,samples=0;
    float viewport[4]{};   // the bound viewport (x, y, width, height): split screen draws into its own rectangle
    int drawn=0,batches=0;
    float gpuMs=-1.0f;     // the last resolved GPU time of a Draw (timestamp queries, a few frames late; -1: none yet)
    double pixelsShaded=-1.0;   // the same Draw's pixel shader invocations (pipeline statistics; -1: none yet)
    // ViewParams::profile: the last resolved per-bucket GPU time and this Draw's instances per bucket (0 ours, 1 the
    // stock unlit kinds, 2 the stock lit set 0xC08 (lit per vertex), 3 the stock lit set 0xA40 (per pixel), 4 efs,
    // 5 the efs trails (counted in quads)).
    static constexpr int kBuckets=6;
    float bucketMs[kBuckets]{-1.0f,-1.0f,-1.0f,-1.0f,-1.0f,-1.0f};
    int bucketDrawn[kBuckets]{};
    double bucketPixels[kBuckets]{-1.0,-1.0,-1.0,-1.0,-1.0,-1.0};   // the same frame's PS invocations per bucket
    // The scene's luminance before our draw (the median of five 16x16 blocks of the colour target, read back a few
    // frames late without a stall; -1: none yet) and the brightest block's.
    float sceneLuma=-1.0f,sceneLumaMax=-1.0f;
    bool rayQueued=false,rayComposed=false,rayRebuilt=false;
    bool cloud12Drawn=false;
    const char* cloud12Failure=nullptr; // DX11 used for this view when non-null
    unsigned scars12Drawn=0;
    const char* scars12Failure=nullptr;
    bool atmosphereAttempted=false,atmosphere12=false,atmosphereHistory=false;
    bool ray12Direct=false;
    const char* atmosphereFailure=nullptr;
    bool ray12Packed=false;
    const char* ray12Failure=nullptr;
    unsigned rayAge=0;
    rays::Composition rayStatus=rays::Composition::unavailable;
    float rayLag=0;
    rays::ActorCoverage actorCoverage{};
    const char* rayFailure=nullptr;
    long rayError=0;
    int shapesDrawn=0;
    float sootMs=-1.0f;     // the last resolved GPU time of a Draw's soot (Batch::soot; -1: none yet)
    int heatDrawn=0;        // heat haze capsules drawn (0: none, or the colour target not copyable)      // Kind::shape primitives this Draw (timed in bucket 0, ours)
    int shockDrawn=0;       // the guns' rings and puffs drawn
    bool sceneColor=false;  // a dark lens bent the scene's own colour (false: drawn with the approximation)
    bool reversed=false,lookNegZ=true;
    const char* refused=nullptr;   // why nothing was drawn (null when drawn)
    // The GPU particles: ViewParams::sim applied; the slots in use; why there are none (no cs_5_0: logged once, our
    // particles stay off; no CPU fallback).
    AirReading air{};
    bool simulated=false;
    int gpuSlots=0;
    int uploadInstances=0,uploadCapacity=0;  // CPU cards and the size of the discarded buffer, in instances
    const char* simRefused=nullptr;
};

// Called on scene release. Only publishes an epoch; no graphics calls here.
void RevokeCloudScene() noexcept;
class Renderer final {
public:
    Renderer() noexcept;
    enum class TimingMode {normal,disabled};
    explicit Renderer(TimingMode mode) noexcept;
    ~Renderer() noexcept;
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;

    // The smoke flipbook's pixels (kFlipSide^2 RGBA8, GenerateSmokeFlipbook); copied into a texture with mips on the
    // next Draw. Until given, smoke batches are skipped.
    void SetFlipbook(const std::uint8_t* rgba) noexcept;
    void TakeFlipbook(std::vector<std::uint8_t>& pixels) noexcept;

    // Call with the world's colour target bound as the only RTV and the view's viewport set (thermal.cpp EndHook). `depth`: the scene depth texture
    // this view rendered with and its DSV format (D16/D24S8/D32/D32S8); same size as the colour target, one sample.
    // False (nothing drawn, nothing changed) on any unsupported surface; stats->refused says why.
    bool Draw(ID3D11DeviceContext* context,ID3D11Texture2D* depth,unsigned depthViewFormat,const ViewParams& view,
              const Batch* batches,int count,Stats* stats) noexcept;

    // Retire a mission without stalling either eye or losing the device.
    void RetireRayScene(bool changed) noexcept;
    void RetireCloudScene(ID3D11DeviceContext* context) noexcept;
    // Release every device resource on a device change.
    void Reset() noexcept;

    // The trail kinds' pipeline from the stock trail shaders' bytecode (the forward VS / PS of
    // ":EFS_DUTIL:g_effect_ext_line", read from EDF.dll's image) and the stock g_color (xgl_user_param, its PS b2).
    // Call on the render thread with the immediate context Draw gets; false (nothing made): trail batches are never
    // drawn (the bytecode refused, or a device failure). TrailsReady: made (until Reset).
    bool PrepareTrails(ID3D11DeviceContext* context,const void* vs,std::size_t vsBytes,const void* ps,std::size_t psBytes,
                       const float color[4]) noexcept;
    bool TrailsReady() const noexcept;
    // Borrow the exact input paired with this eye's completed DXR result.
    // A probe may copy it externally. The renderer never reads it back.
    ID3D11ShaderResourceView* RayInput(unsigned eye) const noexcept;

    static constexpr int kMaxInstances=65536;   // the taken-over stock cards and the round glows of one view (ours: on the GPU)
    static constexpr int kMaxBatches=1024;
    static constexpr int kMaxTrailQuads=16384;  // the taken-over trail quads of one view (16-bit indices: 4 vertices each)
    // The shapes have no cap: their buffer grows (doubling from this) to fit every primitive of a view.
    static constexpr int kFirstShapes=1024;

private:
    struct Impl;
    const char* EnsureContext(ID3D11DeviceContext* context) noexcept;
    std::unique_ptr<Impl> impl_;
    bool allowQueries_=true;
    // Device-independent, including after a successful upload or a failed device initialization.
    std::vector<std::uint8_t> flipPixels_;
};

}  // namespace crew::gpufx
