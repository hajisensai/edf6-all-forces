// The support units' arrival and departure as they are seen (support_arrival.h; the pure part support_arrival_logic.h).
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
//  - The paradrop. The hull is a plain stock vehicle made in the air (support_spawn.cpp); each frame the machine that runs
//    it writes its chassis body's linear and angular velocity (Havok SetLinearVelocity 0x11B18F0 / SetAngularVelocity
//    0x11B1760 on vehicle+0x1698, as zw_hover.cpp does the hover hull's): its sink from DropStep, its drift held, its
//    attitude turned upright. The stock pre-update (CarBase 0x673A40, docs/re/sidecar-re.md §4) reads the body's velocity
//    back, lets slot 0x1B0 shape it (no input: nothing asked) and writes it again, so the plugin's velocity carries
//    through its step; Havok adds one step of gravity, put right the next frame (M: TankBase's update not read; the first
//    drop logs the commanded against the measured sink once the mains are out). Its seats' crew sit inside from the start
//    (support_dispatch.cpp: NpcSeatCrewNow), its route not posted until it has landed (ArrivalSettled).
//    The canopies (EDF6VC_CHUTE_HEAVY.SGO, FarEventObjects: drawn, no collision) are every machine's own, made over the hull's
//    roof as the mains open (kMainOpen) and moved there each frame; cut at the touchdown they settle onto the ground over
//    kCutMs and are freed. The retro (booster.cpp NozzleFlames: four nozzles under the hull, pointing down) burns its last
//    kRetroHeight metres (B's booster entry adds the ground's dust and scorch under it).
//  - The drill transport boring out / in. Its body stands at its place, held still (velocity 0) and unhurt (+0x380 bit 0 no
//    HP loss, 0x80 no target) while its draw is moved (render_offset.h, firstperson.cpp's draw hook: every pass, the
//    shadow's too) from under the ground up along its nose; the ground at its place melted open (terrain_destruct
//    TerrainMeltAt) and its dust and chips thrown (gpufx QueueCollapse impact), its drill turning (drill.cpp DrillSpinFor).
#include "support_arrival.h"
#include "support_arrival_logic.h"
#include "render_offset.h"
#include "body506.h"
#include "booster.h"
#include "drill.h"
#include "edf_layout.h"
#include "far_object.h"
#include "gpufx/gpufx.h"
#include "gpufx/gpufx_layers.h"
#include "ground_snap.h"
#include "heli.h"
#include "memory.h"
#include "mod_file.h"
#include "objref.h"
#include "origin_shift.h"
#include "online_authority.h"
#include "net_object_resolve.h"
#include "plugin_net.h"
#include "wire.h"
#include "playarea.h"
#include "plugin_log.h"
#include "scene.h"
#include "support_entry.h"
#include "view.h"
#include "world.h"
#include "gpufx/gpufx.h"
#include "terrain_destruct.h"
#include <cmath>
#include <cstring>

namespace crew {
int FaultLog(const char* where,const EXCEPTION_POINTERS* e) noexcept;   // jet.cpp

namespace {
using objref::Alive;
constexpr std::size_t kChassisBody=0x1698,kModel=0xE40,kFlags=0x380;
constexpr std::uint32_t kNoHpLoss=1u,kNotTarget=0x80u;
constexpr unsigned kGetLinVel=0x11B1300,kSetLinVel=0x11B18F0,kSetAngVel=0x11B1760;
// The calls checked once (zw_hover.cpp's prints: SetAngularVelocity's body; GetLinearVelocity's prologue, body506.cpp's).
const unsigned char kSetAngSig[]={0x48,0x8B,0x81,0x00,0x01,0x00,0x00,0x4C,0x8B,0xC2,0x8B,0x91,0xF0,0x00,0x00,0x00,0x45,0x33,0xC9,
                                  0x4C,0x8B,0x50,0x58,0x49,0x8B,0x42,0x18,0x49,0x8D,0x4A,0x18,0x48,0xFF,0xA0,0xB0,0x00,0x00};
using GetVecFn=const float*(*)(void*);
using SetVecFn=std::uintptr_t(*)(void*,const float*);
// EDF6VC_CHUTE_HEAVY.SGO (pylib/chute_model.py HEAVY): its origin the hull's roof, the canopy's rim kHeavyChuteRimUp over it.
constexpr const wchar_t* kHeavyChuteSgo=L"app:/object/edf6vc_chute_heavy.sgo";
constexpr const wchar_t* kHeavyChuteFile=L"EDF6VC_CHUTE_HEAVY.SGO";
constexpr float kHeavyChuteRimUp=14.0f;   // pylib/chute_model.py HEAVY_RIM_Y (tools/selftest.py heavy_chute_wired_through)
// The mission's preload (support_spawn.cpp's: PreloadFn 0x7A3780 on the manager at image+0x20B29A8).
constexpr unsigned kPreload=0x7A3780;
constexpr std::size_t kPreloadMgr=0x20B29A8;
bool heavyChutePreloaded=false;
// The retro's four nozzles: in from the hull's corners by kRetroInset of its half sizes, kRetroUp over its base; their
// flames kRetroSize (length, width m); burnt down for kRetroOutMs after the touchdown.
constexpr float kRetroInset=0.7f,kRetroUp=0.4f;
constexpr float kRetroSize[2]={5.0f,1.8f};
constexpr ULONGLONG kRetroOutMs=800;
// m the drill transport's tail stands behind its origin (pylib/drill_model.py: its back 3.6 m behind): the pivot it tips on.
constexpr float kDrillBack=3.6f;
// The ground opened where it comes out: radius and depth (m), its hull's half width and more.
constexpr float kHoleRadius=5.5f,kHoleDepth=4.0f;
// The rows: every hull in an arrival at once (a deployment's ground hulls and the Vehicler's resupplies seldom pass a
// dozen). Full: a row only finishing (a landed hull's canopies settling, a sunk hull waiting for its delete) is ended
// early; none such, the new arrival is refused (logged): a drop then fails its spawn on the machine that runs the hull
// (support_dispatch.cpp BoardGround / zw_vehicle_dispatch.cpp ApplyDeliver roll it back), never a hull let fall unheld
// nor another's row overwritten with its canopies, its draw offset and its protection flags left behind.
constexpr int kRowsMost=48;
// A drop stopped short (its body's sink under -0.2 m/s while -1 m/s or more was commanded) counts as down only after
// kStallMs of it and with a corner of its footprint within kStallReach m of the ground (a roof's edge the centre ray
// missed); stopped higher (an asleep body) it is driven on, logged once.
constexpr ULONGLONG kStallMs=400;
constexpr float kStallReach=1.5f;

enum class Kind : std::uint8_t { none, drop, emerge, sink };
struct Canopy { ObjRef obj; float lean[3]; float tilt; };
struct Row {
    Kind kind=Kind::none;
    ObjRef hull{};
    ULONGLONG start=0,last=0,landedAt=0,cutAt=0;
    arrival::DropState drop{};
    float landing[3]{},halfWidth=0,halfLength=0,height=0;
    Canopy canopy[3]{};
    int canopies=0;
    bool cut=false,measured=false,sunk=false,flagged=false,offset=false,broke=false,stallTold=false,faulted=false;
    std::uint32_t flagsBefore=0;
    float cutRoof[3]{},cutFwd[3]{};
    float commanded=0.0f;
    ULONGLONG stallSince=0;
};
Row rows[kRowsMost]{};
// The room's origin moved: where each drop lands and where its canopies were cut move with it.
OriginShiftHook originShift([](const float* off) noexcept {
    for(Row& r:rows)if(r.kind!=Kind::none) {
        if(r.kind==Kind::drop)AddOffset(r.landing,off);
        if(r.cut)AddOffset(r.cutRoof,off);
    }
});
bool velocityOk=false,velocityChecked=false,offsetTold=false;

bool VelocityOk() noexcept {
    if(!velocityChecked) {
        velocityChecked=true;
        velocityOk=Matches(kSetAngVel,kSetAngSig,sizeof(kSetAngSig));
        if(!velocityOk)Log("ARRIVAL: Havok's SetAngularVelocity 0x%X does not match: a paradropped hull is let fall unheld",kSetAngVel);
    }
    return velocityOk;
}
Row* RowOf(const void* hull) noexcept {
    for(auto& r:rows)if(r.kind!=Kind::none && r.hull.Is(hull))return &r;
    return nullptr;
}
void EndRow(Row& r,const char* why) noexcept;
// Its row (an earlier one of the same hull ended first: every undo of it done), a free one, or one only finishing ended
// early; nullptr when every row holds a hull mid-arrival (logged: the caller refuses the arrival).
Row* NewRow(unsigned char* hull,Kind kind) noexcept {
    Row* r=RowOf(hull);
    if(r)EndRow(*r,"begun again");
    else for(auto& s:rows)if(s.kind==Kind::none){r=&s;break;}
    if(!r)for(auto& s:rows)
        if((s.kind==Kind::drop && s.drop.phase==arrival::DropPhase::landed) || (s.kind==Kind::sink && s.sunk)) {
            EndRow(s,"ended early: every arrival row taken");r=&s;break;
        }
    if(!r) {
        Log("ARRIVAL hull %p: every one of %d arrival rows holds a hull mid-arrival: this arrival refused",static_cast<void*>(hull),kRowsMost);
        return nullptr;
    }
    *r=Row{};
    r->kind=kind;r->hull=ObjRef::Of(hull);r->start=r->last=GameMs();
    return r;
}
void Normalize(float* v) noexcept {
    const float l=std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]);
    if(l>1e-6f){v[0]/=l;v[1]/=l;v[2]/=l;}
}
void Cross(const float* a,const float* b,float* out) noexcept {
    out[0]=a[1]*b[2]-a[2]*b[1];out[1]=a[2]*b[0]-a[0]*b[2];out[2]=a[0]*b[1]-a[1]*b[0];
}
// A matrix (rows right, up, ahead, origin; the game's: right = up x ahead) with `up` and `ahead` (made square to up) at `at`.
void Frame(const float* up,const float* ahead,const float* at,float* m) noexcept {
    float u[3]={up[0],up[1],up[2]};Normalize(u);
    float f[3]={ahead[0],ahead[1],ahead[2]};
    const float d=f[0]*u[0]+f[1]*u[1]+f[2]*u[2];
    for(int i=0;i<3;++i)f[i]-=u[i]*d;
    Normalize(f);
    float r[3];Cross(u,f,r);Normalize(r);
    const float rows4[4][3]={{r[0],r[1],r[2]},{u[0],u[1],u[2]},{f[0],f[1],f[2]},{at[0],at[1],at[2]}};
    for(int i=0;i<4;++i){m[i*4]=rows4[i][0];m[i*4+1]=rows4[i][1];m[i*4+2]=rows4[i][2];m[i*4+3]=i==3 ? 1.0f : 0.0f;}
}
// The hull's level heading (its matrix's ahead row, flattened); (0, 0, 1) on its end.
void Heading(const unsigned char* v,float* f) noexcept {
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    f[0]=m[8];f[1]=0.0f;f[2]=m[10];
    const float l=std::sqrt(f[0]*f[0]+f[2]*f[2]);
    if(l>1e-3f){f[0]/=l;f[2]/=l;}else{f[0]=0.0f;f[2]=1.0f;}
}
void* Body(unsigned char* v) noexcept {
    void* const body=Readable(v+kChassisBody,8) ? At<void*>(v,kChassisBody) : nullptr;
    return body && Readable(body,0x100) ? body : nullptr;
}
// The machine that runs `v` gives its body this velocity and spin (world, m/s and rad/s). A fault in Havok's calls is
// logged (FaultLog: its code and place) and marks the row faulted: ArrivalTick ends it (its hull let go to the physics).
void Drive(Row& r,unsigned char* v,const float* lin,const float* spin) noexcept {
    if(r.faulted || !VelocityOk() || !OnlineRunsHere(v))return;
    void* const body=Body(v);
    if(!body)return;
    __try {
        alignas(16) float l[4]={lin[0],lin[1],lin[2],0.0f},a[4]={spin[0],spin[1],spin[2],0.0f};
        reinterpret_cast<SetVecFn>(image+kSetLinVel)(body,l);
        reinterpret_cast<SetVecFn>(image+kSetAngVel)(body,a);
    } __except(FaultLog("ARRIVAL set velocity",GetExceptionInformation())){r.faulted=true;}
}
bool ReadVelocity(Row& r,unsigned char* v,float* out) noexcept {
    if(r.faulted)return false;
    void* const body=Body(v);
    if(!body)return false;
    __try {
        const float* now=reinterpret_cast<GetVecFn>(image+kGetLinVel)(body);
        if(!now || !Readable(now,12))return false;
        out[0]=now[0];out[1]=now[1];out[2]=now[2];
        return std::isfinite(out[0]+out[1]+out[2]);
    } __except(FaultLog("ARRIVAL read velocity",GetExceptionInformation())){r.faulted=true;return false;}
}
void Protect(Row& r,unsigned char* v,bool on) noexcept {
    if(!Readable(v+kFlags,4,true))return;
    auto& f=*reinterpret_cast<std::uint32_t*>(v+kFlags);
    if(on && !r.flagged){r.flagsBefore=f&(kNoHpLoss|kNotTarget);f|=kNoHpLoss|kNotTarget;r.flagged=true;}
    else if(!on && r.flagged){f=(f&~(kNoHpLoss|kNotTarget))|r.flagsBefore;r.flagged=false;}
}

// ---- The canopies ----
void FreeCanopies(Row& r) noexcept {
    for(auto& c:r.canopy)if(c.obj)farobj::Drop(c.obj);
    r.canopies=0;
}
// Canopy `c`'s matrix over `roof` (the hull's roof centre), leaning out by its tilt toward its lean (world), the canopy's
// front along `ahead`; `down` m lower and `extra` rad more lean once cut.
void CanopyMatrix(const Canopy& c,const float* roof,const float* ahead,float down,float extra,float* m) noexcept {
    const float t=c.tilt+extra,s=std::sin(t),k=std::cos(t);
    const float up[3]={c.lean[0]*s,k,c.lean[2]*s};
    const float at[3]={roof[0],roof[1]-down,roof[2]};
    Frame(up,ahead,at,m);
}
void Roof(const Row& r,const unsigned char* v,float* roof) noexcept {
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    for(int i=0;i<3;++i)roof[i]=m[12+i]+m[4+i]*r.height;
}
void OpenCanopies(Row& r,const unsigned char* v) noexcept {
    if(!SupportHeavyChuteReady())return;
    float roof[3],ahead[3];Roof(r,v,roof);Heading(v,ahead);
    float right[3];const float up[3]={0,1,0};Cross(up,ahead,right);
    r.canopies=arrival::ChuteCount(r.halfWidth,r.halfLength);
    int made=0;
    for(int i=0;i<r.canopies;++i) {
        Canopy& c=r.canopy[i];
        float x,z;arrival::ChuteLean(i,r.canopies,&c.tilt,&x,&z);
        for(int k=0;k<3;++k)c.lean[k]=right[k]*x+ahead[k]*z;
        float m[16];CanopyMatrix(c,roof,ahead,0.0f,0.0f,m);
        farobj::Made why=farobj::Made::none;
        c.obj=farobj::Make(kHeavyChuteSgo,m,&why);
        if(c.obj)++made;
        else Log("ARRIVAL hull %p: canopy %d not made (%s)",static_cast<const void*>(v),i,farobj::MadeText(why));
    }
    Log("ARRIVAL hull %p: %d of %d canopies open %.0f m over the ground",static_cast<const void*>(v),made,r.canopies,arrival::kMainOpen);
}
void MoveCanopies(Row& r,const unsigned char* v) noexcept {
    float roof[3],ahead[3];Roof(r,v,roof);Heading(v,ahead);
    for(int i=0;i<r.canopies;++i) {
        Canopy& c=r.canopy[i];
        if(!c.obj || !farobj::Live(c.obj))continue;
        float m[16];CanopyMatrix(c,roof,ahead,0.0f,0.0f,m);
        farobj::Move(c.obj,m);
    }
}
// Cut at the touchdown: each canopy settles from where it was onto the ground (CutCanopy) and is freed after kCutMs.
void SettleCanopies(Row& r,ULONGLONG ms) noexcept {
    const float s=static_cast<float>(ms-r.cutAt)/static_cast<float>(arrival::kCutMs);
    float down,extra;arrival::CutCanopy(s,kHeavyChuteRimUp,&down,&extra);
    for(int i=0;i<r.canopies;++i) {
        Canopy& c=r.canopy[i];
        if(!c.obj || !farobj::Live(c.obj))continue;
        float m[16];CanopyMatrix(c,r.cutRoof,r.cutFwd,down,extra,m);
        farobj::Move(c.obj,m);
    }
    if(s>=1.0f)FreeCanopies(r);
}

// ---- The retro ----
void Retro(const Row& r,const unsigned char* v,float level,ULONGLONG ms) noexcept {
    const float* hm=reinterpret_cast<const float*>(v+kMatrix);
    float m[4][16];float size[4][2];float levels[4];
    const float down[3]={0,-1,0};
    float right[3]={hm[0],hm[1],hm[2]};Normalize(right);
    for(int i=0;i<4;++i) {
        const float sx=(i&1) ? 1.0f : -1.0f,sz=(i&2) ? 1.0f : -1.0f;
        float at[3];
        for(int k=0;k<3;++k)at[k]=hm[12+k]+hm[k]*sx*r.halfWidth*kRetroInset+hm[8+k]*sz*r.halfLength*kRetroInset+hm[4+k]*kRetroUp;
        // A nozzle's +z its flame's way (down); its rows: x the hull's right, y = z x x (the game's frame).
        float y[3];Cross(down,right,y);Normalize(y);
        const float rows4[4][3]={{right[0],right[1],right[2]},{y[0],y[1],y[2]},{down[0],down[1],down[2]},{at[0],at[1],at[2]}};
        for(int j=0;j<4;++j){m[i][j*4]=rows4[j][0];m[i][j*4+1]=rows4[j][1];m[i][j*4+2]=rows4[j][2];m[i][j*4+3]=j==3 ? 1.0f : 0.0f;}
        size[i][0]=kRetroSize[0];size[i][1]=kRetroSize[1];levels[i]=level;
    }
    NozzleFlames(v,m,4,size,levels,ms);
}

// The least ground clearance under its footprint's four corners (its half width and length along its own axes, from its
// origin); kNoGround*: none seen.
float FootprintClearance(const Row& r,const unsigned char* v) noexcept {
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    float least=1e9f;
    for(int i=0;i<4;++i) {
        const float sx=(i&1) ? r.halfWidth : -r.halfWidth,sz=(i&2) ? r.halfLength : -r.halfLength;
        const float at[3]={m[12]+m[0]*sx+m[8]*sz,m[13]+m[1]*sx+m[9]*sz,m[14]+m[2]*sx+m[10]*sz};
        const float clear=GroundClearance(at);
        if(clear>kNoGround*0.5f && clear<least)least=clear;
    }
    return least;
}

// ---- The rows ----
void EndRow(Row& r,const char* why) noexcept {
    unsigned char* const v=objref::Exists(r.hull) ? const_cast<unsigned char*>(static_cast<const unsigned char*>(r.hull.obj)) : nullptr;
    if(v)Protect(r,v,false);
    if(r.offset){renderoffset::Clear(r.hull.obj);r.offset=false;}
    FreeCanopies(r);
    if(why)Log("ARRIVAL hull %p: %s",r.hull.obj,why);
    r=Row{};
}
void DropFrame(Row& r,unsigned char* v,ULONGLONG ms,float dt) noexcept {
    const float* pos=reinterpret_cast<const float*>(v+kPosition);
    if(r.drop.phase!=arrival::DropPhase::landed) {
        const float clear=GroundClearance(pos);
        const float agl=clear<=kNoGround*0.5f ? NAN : clear;
        const auto before=r.drop.phase;
        const float vy=arrival::DropStep(r.drop,agl,dt);
        float vel[3]{};
        const bool read=ReadVelocity(r,v,vel);
        // Down is the ground's clearance (DropStep: kLanded). Its body stopped while sinking was commanded is down too
        // only when it stays stopped kStallMs with a footprint corner on something (a roof's edge the centre ray did
        // not see); stopped higher it is not let go (an asleep body or one held by the world: driven on, logged once).
        // (The machine that drives it only: a guest's copy is moved by the native sync, its body's velocity not the fall's.)
        const bool stalled=read && OnlineRunsHere(v) && r.commanded< -1.0f && vel[1]> -0.2f && r.drop.phase!=arrival::DropPhase::drogue;
        if(!stalled)r.stallSince=0;
        else if(!r.stallSince)r.stallSince=ms;
        else if(ms-r.stallSince>=kStallMs) {
            const float corner=FootprintClearance(r,v);
            if(corner<=kStallReach) {
                Log("ARRIVAL hull %p: stopped %.1f m over a footprint corner (%.0f m by its centre ray): down",static_cast<void*>(v),corner,agl);
                r.drop=arrival::DropState{arrival::DropPhase::landed,0.0f};
            } else if(!r.stallTold) {
                r.stallTold=true;
                Log("ARRIVAL hull %p: its body stopped %.0f m up (commanded %.1f m/s, has %.1f m/s): driven on",static_cast<void*>(v),
                    agl,r.commanded,vel[1]);
            }
        }
        if(!r.measured && r.drop.phase==arrival::DropPhase::main && read && r.drop.vy>= -arrival::kMainSink-0.01f) {
            r.measured=true;
            Log("ARRIVAL hull %p: under the mains %.0f m up: commanded %.1f m/s, its body has %.1f m/s (drift %.1f m/s)",
                static_cast<void*>(v),agl,r.commanded,vel[1],std::sqrt(vel[0]*vel[0]+vel[2]*vel[2]));
        }
        if(before==arrival::DropPhase::drogue && arrival::MainsOut(r.drop))OpenCanopies(r,v);
        if(r.drop.phase!=arrival::DropPhase::landed) {
            // Toward the landing point, at most the drift: it comes down where it was planned.
            float vx=(r.landing[0]-pos[0])*0.2f,vz=(r.landing[2]-pos[2])*0.2f;
            arrival::HoldDrift(vx,vz);
            const float* m=reinterpret_cast<const float*>(v+kMatrix);
            float up[3]={m[4],m[5],m[6]};Normalize(up);
            float spin[3];arrival::Upright(up,0.0f,spin);
            const float lin[3]={vx,vy,vz};
            Drive(r,v,lin,spin);
            r.commanded=vy;
        }
        if(arrival::MainsOut(r.drop))MoveCanopies(r,v);
        if(r.drop.phase==arrival::DropPhase::retro)Retro(r,v,arrival::RetroLevel(r.drop),ms);
        if(r.drop.phase==arrival::DropPhase::landed) {
            r.landedAt=ms;r.cut=true;r.cutAt=ms;
            Roof(r,v,r.cutRoof);Heading(v,r.cutFwd);
            const float still[3]{};Drive(r,v,still,still);
            // Its dust as it settles (gpufx: an impact of its mass at its touchdown speed).
            gpufx::CollapseEvent e{};
            std::memcpy(e.pos,pos,sizeof e.pos);e.ground=pos[1];e.kind=gpufx::CollapseKind::impact;
            e.mass=20000.0f;e.footprint[0]=2.0f*r.halfWidth;e.footprint[1]=2.0f*r.halfLength;e.speed=arrival::kTouchSpeed;
            const float* hm=reinterpret_cast<const float*>(v+kMatrix);
            e.yaw=std::atan2(hm[8],hm[10]);
            gpufx::QueueCollapse(e);
            Log("ARRIVAL hull %p: down after %.1f s, %.1f m from its landing point",static_cast<void*>(v),
                static_cast<float>(ms-r.start)*0.001f,support::FlatDistance(pos,r.landing));
        }
        if(r.drop.phase!=arrival::DropPhase::landed && ms-r.start>arrival::kDropMostMs) {
            Log("ARRIVAL hull %p: not down in %llu s (%.0f m up): let go to the game's physics",static_cast<void*>(v),
                static_cast<unsigned long long>(arrival::kDropMostMs/1000),agl);
            r.drop=arrival::DropState{arrival::DropPhase::landed,0.0f};
            r.landedAt=ms;r.cut=true;r.cutAt=ms;Roof(r,v,r.cutRoof);Heading(v,r.cutFwd);
        }
        return;
    }
    if(ms-r.landedAt<=kRetroOutMs)Retro(r,v,0.0f,ms);
    if(r.cut)SettleCanopies(r,ms);
    if(!r.canopies && ms-r.landedAt>kRetroOutMs)EndRow(r,nullptr);
}
void OffsetFrame(Row& r,unsigned char* v,const arrival::Offset& o) noexcept {
    float move[16];
    arrival::OffsetMatrix(reinterpret_cast<const float*>(v+kMatrix),o,kDrillBack,move);
    if(renderoffset::Set(v,move))r.offset=true;
    else if(!offsetTold){offsetTold=true;Log("ARRIVAL: the model draw hook is not in (first person off?): the drill transport is not drawn boring");}
}
void BreakGround(Row& r,unsigned char* v) noexcept {
    if(r.broke)return;
    r.broke=true;
    const float* pos=reinterpret_cast<const float*>(v+kPosition);
    float ahead[3];Heading(v,ahead);
    // The hole where its nose comes through (a little ahead of its origin) and its dust and chips.
    const float at[3]={pos[0]+ahead[0]*2.0f,pos[1],pos[2]+ahead[2]*2.0f};
    ArrivalBreakGround(at,kHoleRadius,kHoleDepth);
    gpufx::CollapseEvent e{};
    std::memcpy(e.pos,at,sizeof e.pos);e.ground=pos[1];e.kind=gpufx::CollapseKind::crack;
    e.mass=30000.0f;e.footprint[0]=2.0f*kHoleRadius;e.footprint[1]=2.0f*kHoleRadius;e.speed=6.0f;
    e.yaw=std::atan2(ahead[0],ahead[2]);
    gpufx::QueueCollapse(e);
}
void BoreFrame(Row& r,unsigned char* v,ULONGLONG ms) noexcept {
    const ULONGLONG t=ms-r.start;
    const float still[3]{};
    Drive(r,v,still,still);
    Protect(r,v,true);
    DrillSpinFor(v,ms+500);
    if(r.kind==Kind::emerge) {
        BreakGround(r,v);
        OffsetFrame(r,v,arrival::EmergeOffset(t));
        if(t>=arrival::kEmergeMs)EndRow(r,"bored out of the ground");
        return;
    }
    if(!r.broke && t>=arrival::kSinkMs/4)BreakGround(r,v);
    OffsetFrame(r,v,arrival::SinkOffset(t));
    if(t>=arrival::kSinkMs)r.sunk=true;
}
}  // namespace

namespace {
// ARRV: support_arrival_logic.h arrival_net (its wire and its sender check).
unsigned netLogs=0;
arrival_net::Told told;   // the host's sinking hulls, sent again to a peer whose session is new (ArrivalJoined)
void SendSink(const unsigned char* hull) noexcept {
    unsigned char ref[32]{};
    if(!EncodeNetRef(static_cast<const void*>(hull),ref) || !netref::IsNative(ref)) {
        if(netLogs++<16)Log("ARRIVAL NET hull %p: no NetId: its sink not told to the guests",static_cast<const void*>(hull));
        return;
    }
    unsigned char bytes[arrival_net::kSinkWire]{};
    if(!arrival_net::EncodeSink(ref,bytes,sizeof bytes))return;
    told.Keep(ref,bytes,sizeof bytes,GameMs(),arrival::kSinkMs);
    plugin_net::Broadcast(bytes,sizeof bytes);
}
// A peer's session anew (it lost what was in flight, or came late): the hulls still boring down, told again.
void ArrivalJoined(std::uint32_t peer) noexcept {
    if(!plugin_net::Host())return;
    told.ResendTo(peer,GameMs(),&plugin_net::Send);
}
bool ReceiveArrival(std::uint32_t peer,const char*,const void* bytes,std::size_t size,std::uint64_t) noexcept {
    unsigned char ref[32]{};
    const auto heard=arrival_net::DecodeSink(peer,plugin_net::Host(),plugin_net::HostPeer(),bytes,size,ref);
    if(heard==arrival_net::Heard::notHost) {
        if(netLogs++<16)Log("ARRIVAL NET peer %u: a message not from this machine's host: dropped",peer);
        return true;
    }
    if(heard!=arrival_net::Heard::sink) {
        if(netLogs++<16)Log("ARRIVAL NET peer %u: a message that does not read (%zu bytes): dropped",peer,size);
        return true;
    }
    NetResolved found{};
    if(!ResolveNetRef(ref,NetLife::live,&found) || !found.found) {
        if(netLogs++<16)Log("ARRIVAL NET a sink for a hull not found here: dropped (its delete comes anyway)");
        return true;
    }
    ArrivalSinkBegin(const_cast<unsigned char*>(static_cast<const unsigned char*>(found.obj.obj)));
    return true;
}
void ResetArrivalNet() noexcept { netLogs=0;told.Reset(); }
}  // namespace

plugin_net::Channel ArrivalNetChannel() noexcept {
    plugin_net::Channel c{};
    c.local=true;c.name="arrival";c.magic=arrival_net::kMagic;c.version=arrival_net::kVersion;
    c.minSize=c.maxSize=arrival_net::kSinkWire;
    c.receive=&ReceiveArrival;c.reset=&ResetArrivalNet;c.joined=&ArrivalJoined;
    return c;
}
bool SupportHeavyChuteReady() noexcept { return heavyChutePreloaded; }
void PreloadHeavyChute(bool wanted) noexcept {
    heavyChutePreloaded=false;
    if(!wanted)return;
    if(!ModFileIn(L"OBJECT",kHeavyChuteFile)) {
        Log("ARRIVAL: Mods/OBJECT/%ls not installed: no ground vehicle is paradropped this mission (reinstall)",kHeavyChuteFile);
        return;
    }
    __try {
        const auto mgr=At<void*>(image,kPreloadMgr);
        if(!mgr)return;
        reinterpret_cast<void(*)(void*,const wchar_t*,std::int32_t,std::int32_t)>(image+kPreload)(mgr,kHeavyChuteSgo,2,-1);
        heavyChutePreloaded=true;
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("ARRIVAL: the heavy canopy's preload faulted: no paradrop this mission");}
}
bool ArrivalCloudAt(const float* pos) noexcept {
    if(!pos)return false;
    return gpufx::GpuFxCloudCover(pos);
}
void ArrivalBreakGround(const float* centre,float radius,float depth) noexcept {
    if(!centre)return;
    TerrainMeltAt(centre,radius,depth);
}

bool ArrivalDropBegin(unsigned char* hull,float halfWidth,float halfLength,float height,const float* landing) noexcept {
    if(!hull || !landing)return false;
    Row* r=NewRow(hull,Kind::drop);
    // A remote copy is moved by the native sync: without its row only its canopies are not drawn.
    if(!r)return !OnlineRunsHere(hull);
    r->halfWidth=halfWidth;r->halfLength=halfLength;r->height=height;
    std::memcpy(r->landing,landing,sizeof r->landing);
    const float* pos=reinterpret_cast<const float*>(hull+kPosition);
    Log("ARRIVAL hull %p: paradropped from %.0f m over (%.0f,%.0f,%.0f), %d canopies%s",static_cast<void*>(hull),pos[1]-landing[1],
        landing[0],landing[1],landing[2],arrival::ChuteCount(halfWidth,halfLength),OnlineRunsHere(hull) ? "" : " (a remote copy: its canopies only)");
    return true;
}
void ArrivalEmergeBegin(unsigned char* hull) noexcept {
    if(!hull)return;
    Row* r=NewRow(hull,Kind::emerge);
    if(!r)return;   // drawn where it stands at once (logged)
    OffsetFrame(*r,hull,arrival::EmergeOffset(0));   // drawn under the ground from its first frame
    Log("ARRIVAL hull %p: boring out of the ground",static_cast<void*>(hull));
}
bool ArrivalSinkBegin(unsigned char* hull) noexcept {
    if(!hull)return false;
    if(ArrivalSinking(hull))return true;
    if(!NewRow(hull,Kind::sink))return false;
    Log("ARRIVAL hull %p: boring down into the ground",static_cast<void*>(hull));
    // The host's withdrawal decides it (support_dispatch.cpp WithdrawGround): every guest is told to draw it too, and a
    // guest whose session is new while it bores down is told again (ArrivalJoined).
    if(plugin_net::Host())SendSink(hull);
    return true;
}
bool ArrivalSinking(const void* hull) noexcept { const Row* r=RowOf(hull);return r && r->kind==Kind::sink; }
bool ArrivalSunk(const void* hull) noexcept { const Row* r=RowOf(hull);return r && r->kind==Kind::sink && r->sunk; }
void ArrivalForget(const void* hull) noexcept {
    // Every undo in one place (EndRow): its protection flags given back while it still exists, its draw offset cleared,
    // its canopies freed.
    if(Row* r=RowOf(hull))EndRow(*r,nullptr);
}
bool ArrivalSettled(const void* hull) noexcept {
    const Row* r=RowOf(hull);
    if(!r)return true;
    if(r->kind==Kind::drop)return r->drop.phase==arrival::DropPhase::landed;
    return r->kind!=Kind::emerge;
}

float ArrivalAircraftGoneAt(const float* pos,const float* viewer) noexcept {
    float ux=pos[0]-viewer[0],uz=pos[2]-viewer[2];
    const float l=std::sqrt(ux*ux+uz*uz);
    if(l>1.0f){ux/=l;uz/=l;}else{ux=0.0f;uz=1.0f;}
    return arrival::GoneDistance(NearDrawDistance(),arrival::SquareRoom(ArrivalHalf(),viewer[0],viewer[2],ux,uz));
}
bool ArrivalAircraftGone(const float* pos,const float* viewer,bool late) noexcept {
    if(!pos || !viewer)return true;
    const float dx=pos[0]-viewer[0],dz=pos[2]-viewer[2],gone=std::sqrt(dx*dx+dz*dz);
    if(late)return true;
    if(gone>=ArrivalAircraftGoneAt(pos,viewer))return true;
    return gone>=arrival::kCloudGoneLeast && ArrivalCloudAt(pos);
}
bool ArrivalSkyClear(const float* at) noexcept {
    // Its highest drop inside the Havok world: the broadphase is a cube of HavokHalf() a side from the origin, vertical too
    // (0x11AD395: cinfo+0x90 / +0xA0 = -/+(3000, 3000, 3000), or BigWorld's 10000; docs/re/map-edge-re.md §3); a body past it
    // is no longer simulated. Never so on the stock maps (their ground well under 2 km); a map that high is not dropped onto.
    if(at[1]+arrival::kDropHighest>HavokTop()-kArrivalRoom)return false;
    const float from[3]={at[0],at[1]+2.0f,at[2]},to[3]={at[0],at[1]+3000.0f,at[2]};
    float hit[3];return MapRay(from,to,hit)<0.0f;
}
bool ArrivalOutOfSight(const float* at,float height) noexcept {
    const unsigned char* me=PlayerHuman();
    if(!me || !Readable(me+kPosition,12))return true;
    const float* p=reinterpret_cast<const float*>(me+kPosition);
    const float eye[3]={p[0],p[1]+1.7f,p[2]};
    const float dx=at[0]-eye[0],dy=at[1]-eye[1],dz=at[2]-eye[2];
    if(std::sqrt(dx*dx+dy*dy+dz*dz)>NearDrawDistance())return true;
    // Its base, middle and top: any one seen, it is in sight.
    for(int k=0;k<3;++k) {
        const float to[3]={at[0],at[1]+0.4f+height*0.45f*static_cast<float>(k),at[2]};
        float hit[3];
        if(MapRay(eye,to,hit)<0.0f)return false;
    }
    return true;
}
bool ArrivalWithdrawPoint(const float* from,float* out) noexcept {
    const unsigned char* me=PlayerHuman();
    float away[3]={0,0,1};
    if(me && Readable(me+kPosition,12)) {
        const float* p=reinterpret_cast<const float*>(me+kPosition);
        away[0]=from[0]-p[0];away[2]=from[2]-p[2];
        const float l=std::sqrt(away[0]*away[0]+away[2]*away[2]);
        if(l>1.0f){away[0]/=l;away[2]/=l;}else{away[0]=0.0f;away[2]=1.0f;}
    }
    const PlayArea area=MapPlayArea();
    // Straight away from the player first, then 30 / 60 deg either side; the farther first; one out of sight preferred.
    constexpr float kOut[]={500.0f,300.0f,150.0f};
    constexpr float kTurn[]={0.0f,0.52f,-0.52f,1.05f,-1.05f};
    bool found=false;
    for(int pass=0;pass<2 && !found;++pass)
        for(float turn:kTurn) {
            const float c=std::cos(turn),s=std::sin(turn);
            const float ux=away[0]*c-away[2]*s,uz=away[0]*s+away[2]*c;
            for(float d:kOut) {
                float at[3]={from[0]+ux*d,from[1],from[2]+uz*d};
                if(area.ground && (at[0]<area.lo[0] || at[0]>area.hi[0] || at[2]<area.lo[1] || at[2]>area.hi[1]))continue;
                if(!groundsnap::Find(at[0],at[2],from[1],groundsnap::kStandHeight,1.0f,&MapGroundNear,&SeaAt,&MapRay,&at[1]))continue;
                if(pass==0 && !ArrivalOutOfSight(at,3.0f))continue;
                std::memcpy(out,at,sizeof at);found=true;break;
            }
            if(found)break;
        }
    return found;
}

void ArrivalTick() noexcept {
    const ULONGLONG ms=GameMs();
    for(auto& r:rows) {
        if(r.kind==Kind::none)continue;
        unsigned char* const v=objref::Exists(r.hull) ? const_cast<unsigned char*>(static_cast<const unsigned char*>(r.hull.obj)) : nullptr;
        if(!v || v[kDead]) {
            // Gone (deleted, destroyed): its offset dropped (EndRow) before the model's address can be another's.
            EndRow(r,v ? "destroyed" : nullptr);
            continue;
        }
        const float dt=GameStep(ms-r.last);
        r.last=ms;
        bool faulted=false;
        __try {
            if(r.kind==Kind::drop)DropFrame(r,v,ms,dt);
            else BoreFrame(r,v,ms);
        } __except(FaultLog("ARRIVAL frame",GetExceptionInformation())){faulted=true;}
        // A fault in its frame or in Havok's calls (logged with its code by FaultLog): its row ended, every undo done
        // (its hull let go to the game's physics, drawn where it is, its protection given back).
        if((faulted || r.faulted) && r.kind!=Kind::none)EndRow(r,"faulted: let go");
    }
}
void ResetArrivals() noexcept {
    for(auto& r:rows){FreeCanopies(r);r=Row{};}
    renderoffset::ClearAll();
}
}  // namespace crew
