// The view distance's clip planes (view.cpp), kept apart so tools/view_clip_check.cpp runs them offline.
// The game draws with two passes (docs/re/view-distance-re.md): the near one from 0.1 m to FarClipZ (env+0x1A0, camera
// +0x2C; 1000 m in every mission) draws the nodes with mask bit25|bit27 (vehicles, soldiers, enemies, the near
// ground); the far one from DistantViewNearClipZ (+0x1A4 / +0x30; 500 m stock, no MAE sets it) to DistantViewFarClipZ
// (+0x1A8 / +0x34; 20000) draws only the far-render nodes (bit26): the far-only scenery, e.g. the horizon's mountain
// ring and far ground of every map (NW_HENDEN's ig_FarMt_Henden_Out rises from 1500 m out), the sky dome of the
// simulator missions (ev609_VirtualDome, a FarEventObject, radius 10 km).
// A longer view distance raises only the near pass's end (and the far pass's end, so it is never nearer than the
// near one's). The far pass's start stays where the mission put it: far-only scenery is drawn by nothing else, so a
// start pushed out to the new near end clips every far-only mesh nearer than it (2026-10-06, the user in the
// simulator mission on NW_HENDEN with ViewDistance 3000: the far pass started at 2500 m, the mountain ring's slopes
// nearer than that were cut away and its upper part hung in the sky as a band).
#pragma once
#include <cfloat>
#include <cmath>
#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace viewclip {

// One clip set in the game's order: the near pass's far clip, the far pass's start and end (env +0x1A0/+0x1A4/+0x1A8,
// camera +0x2C/+0x30/+0x34).
struct Clip { float farClip; float distantNear; float distantFar; };

// `c` with the near pass reaching `want` (never lowered); true when it changed. The far pass's start is never touched.
inline bool Raise(Clip& c,float want) noexcept {
    if(!(c.farClip>0.0f) || c.farClip>=want)return false;
    c.farClip=want;
    if(c.distantFar<want)c.distantFar=want;
    return true;
}

// True when the far pass draws a far-only node `d` metres down the view.
inline bool FarPassDraws(const Clip& c,float d) noexcept { return d>=c.distantNear && d<=c.distantFar; }

// Umbra Object::setObjectToCellMatrix firewall (viewdiag.cpp): 0x11B30C0 clamps only the 3x3 axes to 1e6 and lets
// NaN/Inf or huge translation centres straight into umbra_sandlot.dll, wrecking the spatial DB (far buildings, skyline
// and near geometry vanish for the rest of the mission). Reject any non-finite entry, oversized axis or out-of-world
// translation (row-major 4x4: rows 0..2 axes, row 3 [12..14] centre).
constexpr float kUmbraMaxAxis=1.0e5f;
constexpr float kUmbraMinCentre=1.0e5f;
inline bool UmbraMatrixBad(const float* m,float maxAxis=kUmbraMaxAxis,float maxCentre=kUmbraMinCentre) noexcept {
    if(!m)return true;
    const float limit=maxCentre>kUmbraMinCentre ? maxCentre : kUmbraMinCentre;
#if defined(_M_X64) || defined(__SSE2__)
    if(std::isfinite(maxAxis) && maxAxis>=0.0f && std::isfinite(limit) && limit>=0.0f) {
        const __m128 absMask=_mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
        const __m128 axisLim=_mm_set_ps(FLT_MAX,maxAxis,maxAxis,maxAxis);
        const __m128 ctrLim=_mm_set_ps(FLT_MAX,limit,limit,limit);
        const __m128 ok0=_mm_cmple_ps(_mm_and_ps(_mm_loadu_ps(m+0),absMask),axisLim);
        const __m128 ok1=_mm_cmple_ps(_mm_and_ps(_mm_loadu_ps(m+4),absMask),axisLim);
        const __m128 ok2=_mm_cmple_ps(_mm_and_ps(_mm_loadu_ps(m+8),absMask),axisLim);
        const __m128 ok3=_mm_cmple_ps(_mm_and_ps(_mm_loadu_ps(m+12),absMask),ctrLim);
        const __m128 allOk=_mm_and_ps(_mm_and_ps(ok0,ok1),_mm_and_ps(ok2,ok3));
        return _mm_movemask_ps(allOk)!=0xF;
    }
#endif
    for(int i=0;i<16;++i)if(!std::isfinite(m[i]))return true;
    constexpr int kAxisIdx[]={0,1,2,4,5,6,8,9,10};
    for(int i:kAxisIdx)if(std::fabs(m[i])>maxAxis)return true;
    for(int i=12;i<15;++i)if(std::fabs(m[i])>limit)return true;
    return false;
}

// MapRenderer::ModelRenderer::RenderObject culling (0x173460 -> 0x10A370 / 0x1711D0):
// Stock ViewDistance only raised FarClipZ while non-far buildings remained capped at ~1000 m (0x1735EE) or their
// explicit cull distance (0x173684), plus per-unit squared distance in 0x1711D0. Extend buildings and major structures
// (no explicit distance, or explicit distance >= kMajorStructureCull) to match ViewDistanceWanted(), while leaving
// small street props/foliage at their stock cull distance.
constexpr float kStockClipBase=1000.0f;
constexpr float kBuildingCullCap=30000.0f;
constexpr float kMajorStructureCull=250.0f;
inline float BuildingCullFar(float stockFar,float wantView,bool hasExplicitDist) noexcept {
    if(!(wantView>kStockClipBase) || !std::isfinite(stockFar) || stockFar<=0.0f)return stockFar;
    if(hasExplicitDist && stockFar<kMajorStructureCull)return stockFar;
    const float cap=wantView<kBuildingCullCap ? wantView : kBuildingCullCap;
    return stockFar<cap ? cap : stockFar;
}

inline float UnitCullSq(float stockSq,float newFar) noexcept {
    if(!(stockSq>0.0f) || !(newFar>0.0f) || !std::isfinite(stockSq) || !std::isfinite(newFar))return stockSq;
    const float wantSq=newFar*newFar;
    return wantSq>stockSq ? wantSq : stockSq;
}

// Trees an FMB grows (MapObject_Tree) draw through TreeRenderer_Billboard: past the .trb's last LOD (100-180 m) only a
// camera-facing card is left, and past the .trb's far distance (1000 m for a tree, 400 for a bush, 80 for a shrub)
// nothing at all; the MapTreeMgr block that holds them is cut at 1050 m besides (0x176E6C). With the ground drawn for
// kilometres the woods ended in a circle around the camera. The card is one instance of a shared draw, so keep it until
// it is about a pixel and a half high (1080 lines, 60 degrees: height / distance * 935).
constexpr float kTreeCardReach=600.0f;  // metres of distance per metre of card height
constexpr float kTreeBlockSlack=50.0f;  // the stock block's 1050 m over its trees' 1000 m
inline float TreeCullFar(float stockFar,float cardHeight,float wantView) noexcept {
    if(!(wantView>kStockClipBase) || !std::isfinite(stockFar) || !(stockFar>0.0f) ||
       !std::isfinite(cardHeight) || !(cardHeight>0.0f))return stockFar;
    float reach=cardHeight*kTreeCardReach;
    if(reach>wantView)reach=wantView;
    if(reach>kBuildingCullCap)reach=kBuildingCullCap;
    return reach>stockFar ? reach : stockFar;
}

// 0x11B28C0 scales distance checks by tan(fov/2)/tan(baseFov/2). Wide-angle cameras (e.g. mechs/Barga, fovScale > 1)
// inflate effective distance and prematurely cull distant buildings. Keep zoom-in (< 1) intact and clamp wide-angle
// (> 1) to 1.0 when extended view distance is enabled.
inline float FovCullScale(float fovScale,float wantView) noexcept {
    if(wantView>kStockClipBase && std::isfinite(fovScale) && fovScale>1.0f)return 1.0f;
    return fovScale;
}

}  // namespace viewclip
