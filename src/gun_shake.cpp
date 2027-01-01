// The guns' shake in the game (gun_shake.h): each local player's own state, struck by the rounds of the vehicle it rides,
// written into its camera at the render recording's projection and taken out as the recording returns. Game thread.
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "layout.h"
#include "memory.h"
#include "firstperson.h"
#include "frame_rate_view.h"
#include "gun_punch_weapon.h"
#include "gun_shake.h"
#include "fp_view.h"
#include "heli.h"
#include "map.h"
#include "render_record.h"
#include "ride_native.h"
#include "stores.h"
#include "edf/weapon.h"
#include <atomic>
#include <cstring>

namespace crew {
namespace {
// CharacterGhostCamera (docs/re/camera-re.md): its target's SoldierBase cast, its vertical field, its world matrix.
constexpr unsigned kGhostCameraVt=0x1768C10;
constexpr std::size_t kCamTarget=0x360,kCamFov=0x24,kCamWorld=0x220;
constexpr int kPlayers=4;
struct Player { const void* human=nullptr;gunshake::State shake{}; };
struct Written { unsigned char* camera=nullptr;float before[16]{},shown[16]{}; };
Player players[kPlayers]{};
Written written[kPlayers]{};
bool installed=false,recording=false;

// One publication after all projections and before the native UI command.
// The render consumer never follows a player pointer. A snapshot marker
// has a different address but the same player key and viewport number.
struct Recoil {
    const void* player=nullptr;
    unsigned view=0;
    fpview::M4 inverse{};
};
struct Projections { Recoil row[kPlayers]{};unsigned count=0; };
SRWLOCK marksLock=SRWLOCK_INIT;
Projections displayViews;
std::atomic<bool> hasKick{false};
void PublishViews(const Projections& next) noexcept {
    if(!next.count && !hasKick.load(std::memory_order_relaxed))return;
    AcquireSRWLockExclusive(&marksLock);
    displayViews=next;
    hasKick.store(next.count!=0,std::memory_order_release);
    ReleaseSRWLockExclusive(&marksLock);
}
bool SelectView(const void* rider,unsigned view,fpview::M4& inverse) noexcept {
    if(!rider || view>=kPlayers)return false;
    AcquireSRWLockShared(&marksLock);
    unsigned matches=0;
    for(unsigned i=0;i<displayViews.count;++i) {
        const auto& r=displayViews.row[i];
        if(r.view==view && r.player==rider){inverse=r.inverse;++matches;}
    }
    ReleaseSRWLockShared(&marksLock);
    return matches==1;
}

// Both native paths use row vectors. Replace the view term in W^-1 * P
// with the one from the actual draw, preserving this viewport's complete
// projection (including the stock basis conversion and its clip planes).
bool ForMarks(const void* camera,std::size_t matrix,const float* aim,float* display) noexcept {
    if(!hasKick.load(std::memory_order_acquire) || !camera || !aim || !display || aim==display)return false;
    __try {
        const auto* c=static_cast<const unsigned char*>(camera);
        if(At<const unsigned char*>(c,0)!=image+kGhostCameraVt)return false;
        fpview::M4 inverse{},world{},vp{};
        if(!SelectView(At<const void*>(c,kCamTarget),At<unsigned>(c,0x60),inverse))return false;
        std::memcpy(world.m,c+matrix,sizeof world.m);
        std::memcpy(vp.m,aim,sizeof vp.m);
        const auto shown=fpview::Mul(fpview::Mul(inverse,world),vp);
        if(!fpview::Finite(shown))return false;
        std::memcpy(display,shown.m,sizeof shown.m);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

// 0xF6300 takes the world point, the marker projection and viewport
// context by address. Its fifth argument is a clipping flag, the sixth
// a float margin. It only uses the matrix for this call.
constexpr unsigned kMarkPoint=0xF6300,kMarkCalls[]={0xF6D69,0xFA2CF,0xFA558,0xFAC23};
using MarkFn=unsigned(__fastcall*)(void*,const void*,const float*,const void*,unsigned char,float);
std::atomic<bool> marksReady{false};
unsigned __fastcall ProjectMark(void* out,const void* point,const float* vp,const void* context,
                                unsigned char clip,float margin) {
    alignas(16) float corrected[16];
    const auto* args=static_cast<const unsigned char*>(context);
    // All four sites pass camera+0x460 as context and +0x490 as VP.
    if(marksReady.load(std::memory_order_acquire) && args && reinterpret_cast<const void*>(vp)==args+0x30 &&
       ForMarks(args-0x460,0xB00,vp,corrected))vp=corrected;
    return reinterpret_cast<MarkFn>(image+kMarkPoint)(out,point,vp,context,clip,margin);
}
bool InstallMarkers() noexcept {
    __try {
        for(const unsigned site:kMarkCalls) {
            unsigned char call[5]={0xE8};
            const auto delta=static_cast<std::int32_t>(kMarkPoint)-static_cast<std::int32_t>(site+5);
            std::memcpy(call+1,&delta,4);
            if(!edf::Matches(image,site,call,sizeof call))return false;
        }
        for(const unsigned site:kMarkCalls) {
            bool changed=false;
            if(!edf::RedirectCall(image+site,image+kMarkPoint,reinterpret_cast<void*>(&ProjectMark),changed) ||
               !changed)return false;
        }
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

Player* PlayerOf(const void* human,bool make) noexcept {
    for(auto& p:players)if(p.human==human)return &p;
    if(!make)return nullptr;
    unsigned char* live[kPlayers]{};
    const int n=LocalPlayers(live,kPlayers);
    for(auto& p:players) {
        bool used=false;
        for(int i=0;i<n;++i)used=used || p.human==live[i];
        if(!used){p=Player{};p.human=human;return &p;}
    }
    return nullptr;
}
bool Carries(const unsigned char* vehicle,const unsigned char* weapon) noexcept {
    if(!Readable(vehicle,kHolderCount+8))return false;
    const auto holders=At<const unsigned char*>(vehicle,kHolders);
    const auto count=At<std::uint64_t>(vehicle,kHolderCount);
    if(!holders || count>64 || !Readable(holders,count*kHolderStride))return false;
    for(std::uint64_t i=0;i<count;++i)if(At<const unsigned char*>(holders+i*kHolderStride,kHolderWeapon)==weapon)return true;
    return false;
}

void Started() noexcept { recording=installed && Cfg().enabled && Cfg().gunShake>0.0f; }

void Shake(void* camera,const int*,bool) noexcept {
    if(!recording || !camera || MapOwnsView())return;
    __try {
        auto* const c=static_cast<unsigned char*>(camera);
        if(At<const unsigned char*>(c,0)!=image+kGhostCameraVt)return;
        const void* const human=At<const void*>(c,kCamTarget);
        Player* const p=human ? PlayerOf(human,false) : nullptr;
        if(!p || !p->shake.live)return;
        Written* w=nullptr;
        for(auto& x:written) {
            if(x.camera==c)return;   // this recording projected it already: moved once
            if(!x.camera && !w)w=&x;
        }
        if(!w)return;
        // The picture stands FrameRateAlpha of a step past the step before the last one.
        gunshake::Advance(p->shake,(static_cast<double>(GameFrame())-1.0+FrameRateAlpha())/60.0);
        const float gain=Cfg().gunShake*gunshake::SightGain(At<float>(c,kCamFov));
        if(!p->shake.live || !(gain>0.0f))return;
        std::memcpy(w->before,c+kCamWorld,sizeof(w->before));
        if(!gunshake::Apply(w->before,gunshake::Now(p->shake),gain,w->shown))return;
        std::memcpy(c+kCamWorld,w->shown,sizeof(w->shown));
        w->camera=c;
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

void Finished() noexcept {
    recording=false;
    Projections next;
    for(auto& w:written) {
        if(!w.camera)continue;
        __try {
            if(!std::memcmp(w.camera+kCamWorld,w.shown,sizeof(w.shown))) {
                std::memcpy(w.camera+kCamWorld,w.before,sizeof(w.before));
                fpview::M4 shown;
                std::memcpy(shown.m,w.shown,sizeof shown.m);
                auto& row=next.row[next.count];
                row.player=At<const void*>(w.camera,kCamTarget);
                row.view=At<unsigned>(w.camera,0x60);
                if(row.player && row.view<kPlayers && fpview::InverseAffine(shown,&row.inverse) &&
                   fpview::Finite(row.inverse))++next.count;
            }
        } __except(EXCEPTION_EXECUTE_HANDLER) {}
        w.camera=nullptr;
    }
    PublishViews(next);
}
}  // namespace

bool GunShakeWorldView(const void* camera,const float* aim,float* display) noexcept {
    // 80415F rebuilds the follower VP from camera +220, unlike the
    // separate world marker list whose slot 3 cached +B00.
    return ForMarks(camera,kCamWorld,aim,display);
}

void GunShakeShot(const unsigned char* weapon) noexcept {
    if(!installed || !weapon || !Cfg().enabled || !(Cfg().gunShake>0.0f))return;
    __try {
        std::size_t length=0;
        const wchar_t* const file=WeaponFile(weapon,&length);
        if(!file)return;
        const float mm=punch::CalibreOn(weapon,{file,length},At<float>(weapon,kWeaponSpeed));
        if(!(mm>0.0f))return;
        unsigned char* humans[kPlayers]{};
        const int n=LocalPlayers(humans,kPlayers);
        const double now=static_cast<double>(GameFrame())/60.0;
        for(int i=0;i<n;++i) {
            const unsigned char* const human=humans[i];
            if(!Readable(human,ride_native::kHumanRidingCtrl+8))continue;
            // Any seat: the vehicle the player rides, its own guns in full, a friend's big gun beside it a little (FriendGain).
            // On foot nothing (docs/plans/feature-gun-punch.md).
            const auto vehicle=At<const unsigned char*>(human,ride_native::kHumanRiding);
            if(!vehicle)continue;
            float gain=1.0f;
            if(!Carries(vehicle,weapon)) {
                const float* const a=reinterpret_cast<const float*>(human+kPosition);
                const float* const b=reinterpret_cast<const float*>(weapon+edf::kWeaponMatrix)+12;
                const float d[3]={a[0]-b[0],a[1]-b[1],a[2]-b[2]};
                gain=gunshake::FriendGain(mm,std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]));
            }
            if(!(gain>0.0f))continue;
            if(Player* const p=PlayerOf(human,true))gunshake::Hit(p->shake,mm,gain,now);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

void ResetGunShake() noexcept {
    for(auto& p:players)p=Player{};
    PublishViews({});
}

bool InstallGunShake() noexcept {
    if(installed)return true;
    if(!InstallShotEntry()) {
        Log("GUNSHAKE the shot entry (0x696FD0) is not hooked: no firing shake");
        return false;
    }
    if(!renderrecord::Install()) {
        Log("GUNSHAKE the render recording is not hooked: no firing shake");
        return false;
    }
    marksReady=InstallMarkers();
    if(!marksReady)Log("GUNSHAKE world marker calls changed; native markers left alone");
    renderrecord::Set(renderrecord::Slot::kGunShake,&Started);
    renderrecord::SetProject(renderrecord::Slot::kGunShake,&Shake);
    renderrecord::SetAfter(renderrecord::Slot::kGunShake,&Finished);
    installed=true;
    Log("GUNSHAKE the player's vehicle's guns shake its picture by calibre (GunShake=%.2f)",Cfg().gunShake);
    return true;
}
}  // namespace crew
