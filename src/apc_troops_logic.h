// The X-Morph APC's troops (apc_troops.cpp, docs/plans/feature-apc-troops.md): which vehicle carries them, where they get off.
// Pure: no game state, tests/apc_troops_logic_test.cpp drives it.
#pragma once
#include <cmath>
#include <cstddef>
#include <cwchar>

namespace crew::apc_troops {
// The APC's SGO file name (pylib/xm_units.py ground/medium_apc; src/calls.inc: the call's container makes this file).
inline constexpr wchar_t kApcSgo[]=L"EDF6VC_XM_MEDIUM_APC.SGO";
inline constexpr unsigned kSquad=4;            // the original game's rear-door squad: a leader and three
inline constexpr float kHalfLength=5.45f;      // models/xm_medium_apc: 10.9 m long
inline constexpr float kDoorGap=2.0f;          // m behind its rear (or beside it) the file stands
inline constexpr float kSpacing=1.5f;          // m between two soldiers of the file
inline constexpr float kHalfWidth=2.0f;        // m from its centre line to its side
inline constexpr float kMarch=6.0f;            // m they walk out from where they got off (then they hold there)
inline constexpr float kRise=2.0f;             // m their floor may differ from the hull's origin (its wheels on a slope)
inline constexpr unsigned kExits=3;            // the rear door; else its left side, its right side

// Whether a container's SGO path (any of "app:/object/X.SGO", "X.sgo", a back-slashed path) names the APC.
inline bool IsApcSgo(const wchar_t* path) noexcept {
    if(!path)return false;
    const wchar_t* name=path;
    for(const wchar_t* c=path;*c;++c)if(*c==L'/' || *c==L'\\' || *c==L':')name=c+1;
    std::size_t i=0;
    for(;kApcSgo[i];++i) {
        wchar_t a=name[i];
        if(a>=L'a' && a<=L'z')a=static_cast<wchar_t>(a-L'a'+L'A');
        if(a!=kApcSgo[i])return false;
    }
    return name[i]==0;
}

struct Exit {
    float at[kSquad][3];   // each soldier's spot (its y the hull's: snapped to the ground by the caller)
    float heading[3];      // the way they face and walk (level, unit)
    float target[3];       // where they walk to
};
// The squad's spots at exit `which` (0 rear, 1 left, 2 right) of a hull at `pos` facing `forward` (its matrix row 2; only
// its level part counts). False: no level heading (a hull on its nose) or no such exit.
inline bool ExitAt(const float* pos,const float* forward,unsigned which,Exit* out) noexcept {
    if(!pos || !forward || !out || which>=kExits)return false;
    const float length=std::hypot(forward[0],forward[2]);
    if(!std::isfinite(length) || length<0.001f)return false;
    const float fx=forward[0]/length,fz=forward[2]/length;
    // Its right (Matrix in support_dispatch.cpp: row 0 = (h.z, 0, -h.x)).
    const float rx=fz,rz=-fx;
    float dx,dz,distance;
    if(which==0){dx=-fx;dz=-fz;distance=kHalfLength+kDoorGap;}
    else if(which==1){dx=-rx;dz=-rz;distance=kHalfWidth+kDoorGap;}
    else {dx=rx;dz=rz;distance=kHalfWidth+kDoorGap;}
    // The file across the way out: (dz, -dx) is its own right.
    const float ax=dz,az=-dx;
    for(unsigned i=0;i<kSquad;++i) {
        const float across=(static_cast<float>(i)-(kSquad-1)*0.5f)*kSpacing;
        out->at[i][0]=pos[0]+dx*distance+ax*across;
        out->at[i][1]=pos[1];
        out->at[i][2]=pos[2]+dz*distance+az*across;
    }
    out->heading[0]=dx;out->heading[1]=0.0f;out->heading[2]=dz;
    out->target[0]=pos[0]+dx*(distance+kMarch);out->target[1]=pos[1];out->target[2]=pos[2]+dz*(distance+kMarch);
    return true;
}
}  // namespace crew::apc_troops
