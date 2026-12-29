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
#include "heli.h"
#include "map.h"
#include "render_record.h"
#include "ride_native.h"
#include "stores.h"
#include "edf/weapon.h"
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
    for(auto& w:written) {
        if(!w.camera)continue;
        __try {
            if(!std::memcmp(w.camera+kCamWorld,w.shown,sizeof(w.shown)))std::memcpy(w.camera+kCamWorld,w.before,sizeof(w.before));
        } __except(EXCEPTION_EXECUTE_HANDLER) {}
        w.camera=nullptr;
    }
}
}  // namespace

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
    renderrecord::Set(renderrecord::Slot::kGunShake,&Started);
    renderrecord::SetProject(renderrecord::Slot::kGunShake,&Shake);
    renderrecord::SetAfter(renderrecord::Slot::kGunShake,&Finished);
    installed=true;
    Log("GUNSHAKE the player's vehicle's guns shake its picture by calibre (GunShake=%.2f)",Cfg().gunShake);
    return true;
}
}  // namespace crew
