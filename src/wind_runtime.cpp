#include "wind_runtime.h"
#include "wind_canopy.h"
#include "netprobe.h"
#include "aircraft_class.h"
#include <atomic>
#include "config.h"
#include "edf_layout.h"
#include "firstperson.h"
#include "heli.h"
#include "jet.h"
#include "playerjet.h"
#include "plugin_body.h"
#include "jetaudio.h"
#include "map.h"
#include "memory.h"
#include "origin_shift.h"
#include "plugin_log.h"
#include "scene.h"
#include "sightzoom_api.h"
#include "sound.h"
#include "vhud.h"
#include "edf/input_source.h"
#include <cstring>

namespace crew {
namespace {
struct Motion {
    const void* owner=nullptr;
    const void* control=nullptr;
    const void* rider=nullptr;
    const void* riderControl=nullptr;
    unsigned seat=0;
    float last[3]{};
    wind::Vec velocity{};
    ULONGLONG frame=0;
    std::uint32_t history=0;
    wind::Canopy canopy{};
    bool sampled=false,bindingReported=false;
};
Motion listenerMotion[wind::kEars]{};
std::uint32_t generation=0,nextHistory=0;
ULONGLONG lastReport=0;
bool streamActive=false,tracking=false;
OriginShiftHook moveWind([](const float* off) noexcept {
    for(auto& m:listenerMotion)if(m.owner)AddOffset(m.last,off);
});

// Read velocity from the actual body, not the orbiting third-person camera.
// A seat change, teleport, or lost control block starts a new history.
wind::Vec Follow(Motion& m,const unsigned char* owner,const unsigned char* rider,unsigned seat,const float* at) noexcept {
    const auto now=GameFrame();
    const auto ctrl=At<const void*>(owner,kSelfCtrl);
    const auto riderCtrl=At<const void*>(rider,kSelfCtrl);
    if(m.owner!=owner || m.control!=ctrl || m.rider!=rider || m.riderControl!=riderCtrl || m.seat!=seat) {
        m={};m.owner=owner;m.control=ctrl;m.rider=rider;m.riderControl=riderCtrl;
        m.seat=seat;m.history=++nextHistory;
    } else if(!m.frame || now<m.frame || now-m.frame>12) {
        m.velocity={};m.history=++nextHistory;
    } else if(now!=m.frame) {
        const float delta=float(now-m.frame);
        const auto v=(wind::Vector(at)-wind::Vector(m.last))*(60.f/delta);
        if(wind::Continuous(v))m.velocity=m.velocity+(v-m.velocity)*wind::Unit(.42f*delta);
        else {m.velocity={};m.history=++nextHistory;}
    }
    m.frame=now;std::memcpy(m.last,at,sizeof(m.last));
    return m.velocity;
}
std::atomic<edf::AsyncKeyFn> canopyProbe{nullptr};
template<class Fn> bool SuppliedBy(HMODULE module,Fn fn) noexcept {
    HMODULE actual=nullptr;
    LPCWSTR address=nullptr;
    static_assert(sizeof(address)==sizeof(fn));
    std::memcpy(&address,&fn,sizeof(address));
    return module && fn && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,address,&actual) && actual==module;
}
bool VentPressed(int key) noexcept {
    if(key<=0 || key>255)return false;
    DWORD pid=0;GetWindowThreadProcessId(edf::ForegroundWindow(),&pid);
    return pid==GetCurrentProcessId() && (edf::AsyncKey(key)&0x8000)!=0;
}
enum class SeatAir { cabin,open,remote };
SeatAir Exposure(const RideView& view,const float* eye) noexcept {
    // vc_gaze controls aim. Both the open_rider kit and an external
    // remote_display camera follow the bore. The latter puts a sensor
    // screen on this seat, and the rider stays inside the vehicle.
    CockpitScreens screens{};
    VehicleScreens(view.vehicle,view.seat,eye,&screens);
    for(int k=0;k<screens.n;++k)
        if(screens.s[k].kind==ScreenKind::sensor)return SeatAir::remote;
    if(view.gaze)return SeatAir::open;
    // The legacy gun_station has no gaze marker. Its only screen is
    // the 160 x 110 mm ammunition readout on the open gun shield.
    if(screens.n==1 && screens.s[0].kind==ScreenKind::weapons &&
       std::fabs(screens.s[0].w-.160f)<.0005f && std::fabs(screens.s[0].h-.110f)<.0005f)
        return SeatAir::open;
    return SeatAir::cabin;
}
bool HearOne(unsigned char* human,const float* cam,unsigned i,wind::Cue& out,bool report) noexcept {
    if(!human || !Readable(human,kHumanVehicleCtrl+8) || human[kDead])return false;
    unsigned char* vehicle=nullptr;
    unsigned seat=0;
    if(!HumanOnFoot(human)) {
        auto* v=At<unsigned char*>(human,kHumanVehicleCtrl-8);
        auto* control=At<const void*>(human,kHumanVehicleCtrl);
        if(!v || !control || !Readable(v,kSeatCount+8) || At<const void*>(v,kSelfCtrl)!=control ||
           !KnownVehicle(v) || v[kDead])return false;
        for(unsigned k=0;k<SeatCount(v);++k) {
            auto* station=SeatAt(v,k);
            if(SeatRider(station)==Rider::player && At<const void*>(station,kSeatRider)==human) {
                vehicle=v;seat=k;break;
            }
        }
        if(!vehicle)return false;
    }
    const auto* body=vehicle ? vehicle : human;
    const auto* pos=reinterpret_cast<const float*>(body+kPosition);
    if(!std::isfinite(pos[0]+pos[1]+pos[2]))return false;
    auto& m=listenerMotion[i];
    wind::Listener listener;
    listener.velocity=Follow(m,body,human,seat,pos);
    listener.altitude=atmo::Altitude(pos[1]);
    listener.volume=Cfg().windVolume;
    listener.right={-cam[4],-cam[8],-cam[12]};listener.front={cam[6],cam[10],cam[14]};
    const float width=listener.right.Speed(),depth=listener.front.Speed();
    if(!(width>.1f && depth>.1f && width<4.f && depth<4.f))return false;
    listener.right=listener.right*(1.f/width);listener.front=listener.front*(1.f/depth);
    float at[3]{pos[0],pos[1]+1.45f,pos[2]};
    bool aircraft=false,cockpit=false;
    if(vehicle) {
        // Dedicated player wings have their own factory. Legacy bodies
        // and boardable NPC jets share the same air stream.
        const PluginBody kind=BodyOf(vehicle);
        aircraft=kind==PluginBody::playerJet || kind==PluginBody::jet;
        listener.aircraft=aircraft && Cfg().jetSound && Cfg().jetSoundWind &&
                          Cfg().jetSoundVolume>0 && Cfg().jetSoundAirVolume>0;
        // The mounted sight cue belongs to PlayerHuman (sightzoom.cpp
        // Current). A passenger sharing this hull can still look outside.
        cockpit=FirstPersonVehicleView(vehicle,seat) || (SightZoomMounted(vehicle) && human==PlayerHuman());
        const auto source=canopyProbe.load(std::memory_order_acquire);
        const bool armed=source && source==edf::asyncKeySource.load(std::memory_order_acquire) &&
            Cfg().debug && Cfg().gpuFxProbe && !std::strcmp(Cfg().testBoardVehicle,aircraft::kVehicleClass);
        const bool pilot=armed && i==0 && seat==0 && human==PlayerHuman() && kind==PluginBody::playerJet &&
                         aircraft::PlayerMark(BodyMark(vehicle));
        const bool offline=pilot && cockpit && ConfirmedOfflineSession();
        const int key=wind::CanopyKey(Cfg().windCanopyKey,armed,offline,pilot,cockpit);
        if(offline && !m.bindingReported) {
            Log("WIND canopy binding saved=0x%X selected=0x%X v=%p seat=%u mark=%.0f",Cfg().windCanopyKey,key,vehicle,seat,BodyMark(vehicle));
            m.bindingReported=true;
        }
        if(m.canopy.Update(i==0 && VentPressed(key),[]() noexcept {return !MapHoldsKeys() && !GamePaused();}))
            Log("WIND acoustic canopy %s v=%p seat=%u cockpit=%d key=0x%X probe=%d",
                m.canopy.open ? "open" : "closed",vehicle,seat,int(cockpit),key,int(offline));
        if(cockpit) {
            RideView view{};float eye[3]{};
            const bool marked=VehicleEye(human,eye,&view) && view.vehicle==vehicle && view.seat==int(seat);
            const auto seatAir=marked ? Exposure(view,eye) : SeatAir::cabin;
            // Sample a covered remote operator at the hull. The gun camera
            // may be several metres away, in its own muzzle blast or wake.
            if(marked && seatAir!=SeatAir::remote && std::isfinite(eye[0]+eye[1]+eye[2]))std::memcpy(at,eye,sizeof(eye));
            const char* name=VehicleClassName(vehicle);
            const bool open=seatAir==SeatAir::open || (seatAir!=SeatAir::remote && name &&
                (std::strstr(name,"Bike") || std::strstr(name,"Sidecar")));
            listener.openness=open || m.canopy.open ? 1.f : (std::max)(Cfg().windCanopy,(kind==PluginBody::none && IsHelicopter(vehicle)) || (aircraft && PlayerRotorCraft(vehicle)) ? .14f : 0.f);
        }
    }
    auto field=gpufx::WindAt(at,human,vehicle);
    out=wind::Resolve(listener,field);
    if(aircraft) {
        wind::flight[i]={vehicle,out,m.control};
        if(!Cfg().jetSoundWind)out.gust=out.edge=out.wake=0.f;
    }
    if(report)Log("WIND listener=%u air=%.2f,%.2f,%.2f gpu=%d excess=%.1f velocity=%.1f rel=%.2f rho=%.3f q=%.1f "
        "side=%.2f front=%.2f open=%.2f aircraft=%d blast=%.2f wake=%.2f fire=%.2f roof=%.2f rain=%.2f window=%.3f cockpit=%d vent=%d seat=%u vehicle=%p",
        i,field.air.x,field.air.y,field.air.z,int(field.sampled),field.excess,listener.velocity.Speed(),out.speed,
        out.rho,out.q,out.side,out.front,listener.openness,int(aircraft),out.pressure,out.wake,out.heat,field.roof,out.rain,field.opening,
        int(cockpit),int(m.canopy.open),seat,vehicle);
    return true;
}
void Collect(wind::Frame& f) noexcept {
    if(!SoundListening() || !image)return;
    // Verified by InstallJetSound. Entry +4 is the first row of the
    // inverse camera, +X left. A split viewport has its own row.
    const auto* ss=At<const unsigned char*>(image,0x20B2948);
    if(!Readable(ss,0x70))return;
    const auto* list=At<const float*>(ss,0x58);
    const auto count=At<std::uint64_t>(ss,0x68);
    if(!count || !Readable(list,(std::min)(count,std::uint64_t{2})*80))return;
    unsigned char* humans[2]{};
    int n=LocalPlayers(humans,2);
    if(!n && (humans[0]=PlayerHuman()))n=1;
    const bool report=Cfg().gpuFxProbe && GameMs()-lastReport>1000;
    for(unsigned i=0;i<unsigned(n) && i<count;++i) {
        if(HearOne(humans[i],list+20*i,i,f.ears[f.listeners],report)) {
            listenerMotion[i].sampled=true;
            f.history[f.listeners++]=listenerMotion[i].history;
        }
    }
    if(report)lastReport=GameMs();
}
} // namespace
// OfflineRunV1 is a pre-launch fact: HQ consumes its pending mission
// row. Capture it only during V2 input handoff. Recheck live offline
// status on the game thread before selecting a key. Never seed a save.
void WindInputSourceChanged() noexcept {
    canopyProbe.store(nullptr,std::memory_order_release);
    wchar_t requested[4]{};
    if(GetEnvironmentVariableW(L"EDF6_TEST_CANOPY_KEY",requested,4)!=3 ||
       requested[0]!=L'2' || requested[1]!=L'1' || requested[2]!=L'9')return;
    const auto driver=GetModuleHandleW(L"EDF6Autopilot.dll");
    const auto key=edf::asyncKeySource.load(std::memory_order_acquire);
    const bool virtualInput=SuppliedBy(driver,key) &&
        SuppliedBy(driver,edf::foregroundSource.load(std::memory_order_acquire)) && SuppliedBy(driver,edf::PadSource());
    const auto address=driver ? GetProcAddress(driver,"EDF6Autopilot_OfflineRunV1") : nullptr;
    bool(__cdecl* offlineLaunch)() noexcept=nullptr;
    static_assert(sizeof(offlineLaunch)==sizeof(address));
    std::memcpy(&offlineLaunch,&address,sizeof(offlineLaunch));
    const bool offline=virtualInput && offlineLaunch && offlineLaunch();
    if(offline)canopyProbe.store(key,std::memory_order_release);
    Log("WIND canopy probe virtual=%d offlineLaunch=%d",int(virtualInput),int(offline));
}
void ResetWind() noexcept {
    for(auto& m:listenerMotion)m={};
    for(auto& jet:wind::flight)jet={};
    ++generation;lastReport=0;
    if(streamActive)audio::SubmitWind({});
    streamActive=tracking=false;
}
void WindTick() noexcept {
    // A disabled procedural bed can still be tracking the two legacy jet
    // loops. Invalidate those readings even when no PCM voice was open.
    for(auto& jet:wind::flight)jet={};
    if(!Cfg().enabled || (!Cfg().windSound && !Cfg().jetSoundWind)) {
        if(tracking)ResetWind();
        return;
    }
    if(GamePaused()) {
        // Preserve the pilot's acoustic canopy choice across the pause.
        if(streamActive){audio::SubmitWind({});streamActive=false;++generation;}
        for(auto& m:listenerMotion){m.frame=0;m.canopy.held=true;}
        return;
    }
    tracking=true;
    wind::Frame f{};
    f.generation=generation;
    for(auto& m:listenerMotion)m.sampled=false;
    __try {Collect(f);}
    __except(EXCEPTION_EXECUTE_HANDLER){ResetWind();return;}
    for(auto& m:listenerMotion)if(!m.sampled)m={};
    if(!Cfg().windSound || Cfg().windVolume<=0.f)f.listeners=0;
    if(f.listeners || streamActive)audio::SubmitWind(f);
    if(streamActive && !f.listeners)++generation;
    streamActive=f.listeners!=0;
}
} // namespace crew
