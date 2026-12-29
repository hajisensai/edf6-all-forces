// Vehicle input owns the observation angles; the final camera only reads them.
// This precedes native input AND plugin flight/weapon controllers, so looking
// round cannot become a command to the turret or the mouse-flight aim.
#include "edf/input_source.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "heli.h"
#include "highcam.h"
#include "map.h"
#include "playerjet.h"
#include "sazabi.h"
#include "seats.h"
#include "turretcam_api.h"
#include "npcai.h"
#include "support_call.h"
#include "transport.h"
#include "vehicle_look.h"
#include "seat_switch_logic.h"
#include "fp_view.h"
#include "ride_motion.h"
#include "memory.h"
#include "vecmath.h"
#include <cmath>
#include <atomic>
#include <cstring>

namespace crew {
namespace {
constexpr std::size_t kHumanVehicle=0x1548,kStick=0x2D0,kPad=0x2B0,kButtons=0x2E8;
constexpr float kPi=3.14159265f,kYawLimit=150*kPi/180,kPitchLimit=80*kPi/180;
constexpr float kReturnSeconds=0.31f,kDone=0.001f;
struct Look {
    ObjRef vehicle,human;
    unsigned seat=0;
    ULONGLONG frame=~0ULL,seen=0,integrated=0;
    float yaw=0,pitch=0;
    bool held=false,keys=true,offered=false;
};
Look look{};
std::atomic<bool> cameraReady{false};
SRWLOCK lookLock=SRWLOCK_INIT;
Look ReadLook() noexcept {
    AcquireSRWLockShared(&lookLock);const Look copy=look;ReleaseSRWLockShared(&lookLock);return copy;
}

bool InputAllowed() noexcept {
    if(MapHoldsKeys() || GamePaused())return false;
    DWORD pid=0;GetWindowThreadProcessId(edf::ForegroundWindow(),&pid);
    return pid==GetCurrentProcessId();
}
bool Current(const Look& s,const void* v) noexcept {
    if(!cameraReady.load() || !Cfg().enabled || !s.offered || !s.vehicle.Is(v) || GameMs()-s.seen>250)return false;
    const auto vehicle=static_cast<const unsigned char*>(v);
    const auto human=static_cast<const unsigned char*>(s.human.obj);
    return human && s.human.Is(human) && !human[kDead] && !vehicle[kDead] &&
        !HumanOnFoot(human) && At<const void*>(human,kHumanVehicle)==v && s.seat<SeatCount(vehicle) &&
        At<const void*>(SeatAt(const_cast<unsigned char*>(vehicle),s.seat),kSeatRider)==human;
}
}  // namespace

// Sazabi already uses middle-click/R3 for its own lock. Rebinding free look to
// another key/button enables it there without consuming that existing action.
// On a pad the stock vehicle keeps the buttons its own input tests in that seat (StockPadReads): a Grape with a horn
// keeps L3 for it in the driver's seat (docs/feedback/feedback-2026-11-10-grape-l3.md), as the rotor craft keeps its descend.
bool VehicleLookOffered(const void* vehicle,unsigned seat,bool keys) noexcept {
    const Config& c=Cfg();
    const int binding=keys ? c.freeLookKey : c.freeLookButton;
    constexpr int kL3=0x40;   // a rotor craft's descend on a pad (playerjet_board.inc kButtonL3): no free look on it there
    return binding>0 && !(IsSazabi(vehicle) && (keys ? binding==c.sazabiLockKey : (binding&c.sazabiLockButton)!=0)) &&
           !(!keys && (binding&kL3)!=0 && PlayerRotorCraft(vehicle)) &&
           (keys || seatsw::PadActionFree(static_cast<unsigned>(binding),StockPadReads(vehicle,seat)));
}

namespace {
// `turretLook`: the seat the player holds there has the turret camera's own free look (TurretCamFreeLook): this one
// yields, takes no input and turns no camera (asked before lookLock: it reads the sight, whose Up asks VehicleLookActive).
unsigned char* Begin(unsigned char* v,float* saved,int turretLook) noexcept {
    if(!cameraReady.load() || !Cfg().enabled) {look=Look{};return nullptr;}
    const auto human=PlayerHuman();
    if(!human || human[kDead] || HumanOnFoot(human) || At<const void*>(human,kHumanVehicle)!=v || v[kDead])return nullptr;
    if(!InputAllowed() || HighCamOn(v) || TurretCamHighTransition(v)){look=Look{};return nullptr;}
    const unsigned n=SeatCount(v);
    for(unsigned i=0;i<n;++i) {
        auto seat=SeatAt(v,i);
        if(At<const void*>(seat,kSeatRider)!=human || !edf::IsPlayer(human))continue;
        if(!look.vehicle.Is(v) || !look.human.Is(human) || look.seat!=i)look=Look{};
        look.vehicle=ObjRef::Of(v);look.human=ObjRef::Of(human);look.seat=i;
        look.keys=At<unsigned char>(seat,kPad)==0;look.offered=VehicleLookOffered(v,i,look.keys) && turretLook!=static_cast<int>(i);look.seen=GameMs();
        if(!look.offered){look.yaw=look.pitch=0;look.held=false;return nullptr;}
        if(look.frame!=GameFrame()) {
            look.frame=GameFrame();
            const float elapsed=look.integrated && look.seen>=look.integrated ?
                static_cast<float>(look.seen-look.integrated)*.001f : 1.0f/60;
            look.integrated=look.seen;
            const Config& c=Cfg();
            const bool held=look.keys ? (edf::AsyncKey(c.freeLookKey)&0x8000)!=0 :
                (At<std::uint16_t>(seat,kButtons)&c.freeLookButton)!=0;
            const bool changed=held!=look.held;look.held=held;
            if(held) {
                const float x=At<float>(seat,kStick),y=At<float>(seat,kStick+4);
                const float rate=c.turretCamRate*kPi/180/60;
                if(std::isfinite(x+y)) {
                    look.yaw=vec::Clamp(look.yaw+x*rate,-kYawLimit,kYawLimit);
                    look.pitch=vec::Clamp(look.pitch-y*rate,-kPitchLimit,kPitchLimit);
                }
            } else {
                const float keep=ride_motion::Remaining(elapsed,kReturnSeconds);
                look.yaw*=keep;look.pitch*=keep;
                if(std::fabs(look.yaw)+std::fabs(look.pitch)<kDone)look.yaw=look.pitch=0;
            }
            if(changed && c.debug)Log("VEHICLELOOK v=%p seat %u held=%d yaw=%.2f pitch=%.2f",v,i,held,look.yaw,look.pitch);
        }
        if(!look.held && look.yaw==0 && look.pitch==0)return nullptr;
        std::memcpy(saved,seat+kStick,8);std::memset(seat+kStick,0,8);
        return seat;
    }
    return nullptr;
}
}  // namespace

VehicleLookInput::VehicleLookInput(unsigned char* vehicle) noexcept {
    int turretLook=-1;
    __try { if(TurretCamFreeLook(vehicle,0))turretLook=0; } __except(EXCEPTION_EXECUTE_HANDLER){}
    AcquireSRWLockExclusive(&lookLock);
    __try {
        seat_=Begin(vehicle,saved_,turretLook);
        if(seat_){vehicle_=vehicle;ctrl_=At<const void*>(vehicle,kSelfCtrl);}
    } __except(EXCEPTION_EXECUTE_HANDLER){look=Look{};seat_=nullptr;}
    ReleaseSRWLockExclusive(&lookLock);
}
VehicleLookInput::~VehicleLookInput() noexcept {
    __try {
        if(seat_ && At<const void*>(vehicle_,kSelfCtrl)==ctrl_)std::memcpy(seat_+kStick,saved_,8);
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}
void VehicleLookSetReady(bool ready) noexcept { cameraReady.store(ready); }
bool VehicleLookActive(const void* vehicle) noexcept {
    const Look s=ReadLook();
    __try { return Current(s,vehicle) && (s.held || s.yaw!=0 || s.pitch!=0); }
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool VehicleLookCamera(const unsigned char* human,float* matrix,bool orbit) noexcept {
    const Look s=ReadLook();
    __try {
        if(human!=s.human.obj || !Current(s,s.vehicle.obj) || (!s.held && s.yaw==0 && s.pitch==0) || !InputAllowed())return false;
        float pivot[3]={0,0,0};
        // Third person swings round the vehicle (its origin, kPosition), not round the eye behind it.
        if(orbit && !OrbitPivot(matrix,reinterpret_cast<const float*>(static_cast<const unsigned char*>(s.vehicle.obj)+kPosition),pivot))pivot[2]=0.0f;
        fpview::M4 base;std::memcpy(base.m,matrix,64);
        // Native camera rows point left, up, forward (firstperson.cpp). Local
        // negative yaw looks right; retain the seat's pitch/roll. About `pivot` in the camera's frame: the eye itself in
        // first person, the point ahead level with the vehicle in third person (the eye swings round it at its distance).
        const auto rotated=fpview::Mul(fpview::MotionMatrix(0,0,0,s.pitch,-s.yaw,0,pivot),base);
        if(!fpview::Finite(rotated))return false;
        std::memcpy(matrix,rotated.m,64);
        static ULONGLONG logAt=0;
        const ULONGLONG ms=GetTickCount64();
        if(Cfg().debug && s.held && ms-logAt>=500) {
            logAt=ms;
            const auto seat=SeatAt(static_cast<unsigned char*>(const_cast<void*>(s.vehicle.obj)),s.seat);
            const float axisYaw=At<float>(seat,kSeatAim+kAimAxes+kAxisAngle);
            const float axisPitch=At<float>(seat,kSeatAim+kAimAxes+kAxisStride+kAxisAngle);
            Log("VEHICLELOOK camera yaw=%.3f pitch=%.3f axes=(%.3f %.3f) forward=(%.3f %.3f %.3f) -> (%.3f %.3f %.3f)",
                s.yaw,s.pitch,axisYaw,axisPitch,base.m[8],base.m[9],base.m[10],rotated.m[8],rotated.m[9],rotated.m[10]);
        }
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool VehicleLookHint(bool* keys) noexcept {
    const Look s=ReadLook();
    __try { if(!Current(s,s.vehicle.obj))return false;*keys=s.keys;return true; }
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
}  // namespace crew
