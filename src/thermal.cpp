#include "thermal.h"
#include "gpufx/gpufx.h"
#include "gpufx/gpufx_mesh12_game.h"
#include "thermal_gpu.h"
#include "thermal_models.h"
#include "step_fresh.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "scene_object.h"
#include "origin_shift.h"
#include "layout.h"
#include "edf/weapon.h"
#include "heli.h"
#include "map.h"
#include "sightzoom_api.h"
#include "vhud.h"
#include "npcai.h"
#include "support_call.h"
#include "transport.h"
#include "memory.h"
#include "sight_contacts.h"
#include "firstperson.h"
#include "infantryscope.h"
#include "stores.h"
#include "edf/input_source.h"
#include "enemy_control_pad.h"
#include "seat_switch_logic.h"
#include "native_pad.h"
#include "voxel_render.h"
#include "voxel_runtime.h"
#include <d3d11.h>
#include <atomic>
#include <cstring>
#include <iterator>

namespace crew::thermal {
namespace {
constexpr unsigned kViewBeginCall=0x11E223D,kViewBegin=0x11B6340;
constexpr unsigned kViewEndCall=0x11E3AE2,kViewEnd=0x11B63A0;
constexpr unsigned kSubmitCall=0x11E255C,kSubmit=0x11E1630;
constexpr unsigned char kBeginGuard[]={0x4D,0x8D,0x85,0xE0,0,0,0,0x49,0x8B,0x55,0x10,0x48,0x8B,0x0D,0xAB,0x0D,0xED,0,0xE8,0xFE,0x40,0xFD,0xFF};
constexpr unsigned char kEndGuard[]={0x4D,0x8B,0xC6,0x49,0x8B,0x55,0x10,0x48,0x8B,0x0D,0x06,0xF5,0xEC,0,0xE8,0xB9,0x28,0xFD,0xFF};
constexpr unsigned char kSubmitGuard[]={0x41,0xB8,1,0,0,0,0x48,0x8B,0x13,0x49,0x8B,0xCD,0xE8,0xCF,0xF0,0xFF,0xFF};
constexpr unsigned char kStageCode[]={0x48,0x89,0x5C,0x24,8,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0x59,0x30};
using StageFn=void(__fastcall*)(void*,void*,const void*);
using SubmitFn=void(__fastcall*)(void*,void*,int);
using DrawFn=void(__fastcall*)(void*,void*,int,void*);
constexpr int kModels=2048;
// The view stage takes a snapshot published within stepfresh::kEveryStep steps (TickPlayer runs once a step;
// step_fresh.h). The pause menu keeps the last view (no step runs); a new mission: NewMission.
struct Snapshot {
    stepfresh::Step at=0;
    bool enabled=false,eligible=false,inSight=false;
    bool night=false;          // night vision drawn on this player's world views (on foot, switched on, not the map's view)
    float nightGain=6.0f;      // ini InfantryNightVisionGain
    // The UI can request thermal before the simulation finishes walking
    // the scene. Only consume the snapshot made for that exact request.
    Mode sampledMode=Mode::optical;
    unsigned count=0;
    const void* model[kModels]{};
    unsigned char band[kModels]{};
    heatfield::Sources sources{};
    // Open addressing keeps both collection and native submit bounded.
    unsigned short index[kModels*2]{};
    unsigned Slot(const void* m) const noexcept {
        unsigned h=static_cast<unsigned>((reinterpret_cast<std::uintptr_t>(m)>>4)*2654435761u)>>(32-12);
        while(index[h] && model[index[h]-1]!=m)h=(h+1)%(2*kModels);
        return h;
    }
    void Add(const void* m,unsigned char temperature) noexcept {
        if(!m)return;
        auto& id=index[Slot(m)];
        if(!id){if(count==kModels)return;model[count++]=m;id=static_cast<unsigned short>(count);}
        band[id-1]=temperature;
    }
};
// Each local player's own thermal sight (split screen: two players, each their seat, request and image; the second
// player had none while one global state read only PlayerHuman() and the first camera slot's view). Slots are kept by
// the player's object (seatswitch.cpp RiderFor's way): a player not seen for kForgetMs gives theirs up.
constexpr int kPlayers=2;
constexpr ULONGLONG kForgetMs=2000;
struct Player {
    ObjRef human;ULONGLONG seen=0;
    Snapshot published{};
    std::atomic<bool> eligible{false},inSight{false};
    std::atomic<Mode> requested{Mode::optical},effective{Mode::optical};
    std::atomic<Reason> reason{Reason::optical};
    std::atomic<unsigned> modelCount{0};
    std::atomic<ULONGLONG> rejectedAt{0};
    std::atomic<bool> pad{false};
    // Night vision: switched on (kept through a vehicle ride), usable now (on foot), drawn on the last world view.
    std::atomic<bool> night{false},nightEligible{false},nightShown{false};
    ObjRef owner{};unsigned ownerSeat=0;bool keyHeld=true,padHeld=true,seatConsumed=true;
};
Player players[kPlayers];
SRWLOCK snapshotLock=SRWLOCK_INIT;
std::atomic<bool> installed{false};
std::atomic<bool> nightLogged{false};   // the night vision's surface refusal logged (once a mission)
// A key edge on a seat with no thermal equipment: the HUD says so for kRejectMs instead of ignoring the press silently.
constexpr ULONGLONG kRejectMs=2500;
ULONGLONG ticked=~ULONGLONG(0);
struct RenderFrame {
    Renderer gpu;
    Snapshot shot;
    const void* view=nullptr;
    Player* player=nullptr;
    std::uint64_t serial=0;
    Mode mode=Mode::optical;
    unsigned band=0,captured=0;
    bool active=false,target=false,failed=false;
    bool night=false;   // this view gets night vision at its end
    // One render frame of views: the players whose view began in it, and whether any of them drew thermal. A player's
    // view beginning again starts the next frame (split screen: both viewports share this one renderer).
    unsigned seen=0;
    bool used=false;
};
thread_local RenderFrame frame;

void Clear(Player& p) noexcept {
    AcquireSRWLockExclusive(&snapshotLock);p.published=Snapshot{};ReleaseSRWLockExclusive(&snapshotLock);
    p.eligible.store(false,std::memory_order_release);p.inSight.store(false,std::memory_order_release);
    p.modelCount.store(0,std::memory_order_release);p.requested.store(Mode::optical,std::memory_order_release);
    p.effective.store(Mode::optical,std::memory_order_release);p.reason.store(Reason::optical,std::memory_order_release);
    p.rejectedAt.store(0,std::memory_order_release);p.pad.store(false,std::memory_order_release);
    p.night.store(false,std::memory_order_release);p.nightEligible.store(false,std::memory_order_release);
    p.nightShown.store(false,std::memory_order_release);
    p.owner={};p.keyHeld=p.padHeld=p.seatConsumed=true;
}
// Game thread: the player's slot (a free or forgotten one taken for a player not seen before), null when both are held.
Player* PlayerFor(unsigned char* human,ULONGLONG now) noexcept {
    Player* slot=nullptr;
    for(auto& p:players) {
        if(p.human.Is(human)){p.seen=now;return &p;}
        if(!slot && (!p.human || p.human.obj==human || now-p.seen>kForgetMs))slot=&p;
    }
    if(slot){Clear(*slot);slot->human=ObjRef::Of(human);slot->seen=now;}
    return slot;
}
// Any thread: the slot of `human` (its identity only, never read through), null when it has none.
Player* Find(const void* human) noexcept {
    if(!human)return nullptr;
    for(auto& p:players)if(p.human.obj==human)return &p;
    return nullptr;
}
void Publish(Player& p,const Snapshot& value) noexcept {
    AcquireSRWLockExclusive(&snapshotLock);p.published=value;ReleaseSRWLockExclusive(&snapshotLock);
    p.eligible.store(value.eligible,std::memory_order_release);
    p.inSight.store(value.inSight,std::memory_order_release);
    p.modelCount.store(value.count,std::memory_order_release);
}
Snapshot ReadSnapshot(const Player& p) noexcept {
    AcquireSRWLockShared(&snapshotLock);const Snapshot value=p.published;ReleaseSRWLockShared(&snapshotLock);return value;
}
bool MainView(const void* view) noexcept {
    // Native Commander copies these two values from the original camera slot into its frame block.
    return view && At<unsigned>(view,0)==0 && At<unsigned>(view,4)==0;
}
// Render thread: whose world view `view` is. The local player whose camera submitted it (firstperson.cpp
// LocalViewPlayer: split screen's second viewport is its second player's); without that match (the camera step not
// chained, or a frame no camera has submitted yet) the first camera slot's view is the first player's, as before.
// The scope lens's own view (InfantryScope=2, viewport 3) is its soldier's: night vision is in the lens as round it.
Player* ViewPlayer(const void* view) noexcept {
    if(Player* p=Find(LocalViewPlayer(view)))return p;
    if(Player* p=Find(InfantryScopeLensOwner(view)))return p;
    return MainView(view) ? Find(PlayerHuman()) : nullptr;
}
ID3D11DeviceContext* Context(void* native) noexcept {return native ? At<ID3D11DeviceContext*>(native,8) : nullptr;}
void Failed(ID3D11DeviceContext* context,const char* operation) noexcept {
    frame.failed=true;
    if(frame.player) {
        if(frame.player->reason.load()!=Reason::unsupportedSurface) {
            Log("THERMAL surface refused after %u captured draws, %u models op=%s stage=%s",frame.captured,frame.shot.count,operation,frame.gpu.FailureStage());
            if(context && Cfg().debug) {
                ID3D11RenderTargetView* targets[8]{};
                ID3D11DepthStencilView* depth=nullptr;
                context->OMGetRenderTargets(8,targets,&depth);
                D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
                if(depth){depth->GetDesc(&dd);depth->Release();}
                D3D11_VIEWPORT vp{};UINT count=1;context->RSGetViewports(&count,&vp);
                Log("THERMAL final viewport %.0f,%.0f %.0fx%.0f depth=%u dim=%u",vp.TopLeftX,vp.TopLeftY,vp.Width,vp.Height,
                    static_cast<unsigned>(dd.Format),static_cast<unsigned>(dd.ViewDimension));
                for(unsigned i=0;i<8;++i)if(targets[i]) {
                    D3D11_RENDER_TARGET_VIEW_DESC d{};targets[i]->GetDesc(&d);
                    ID3D11Resource* res=nullptr;targets[i]->GetResource(&res);targets[i]->Release();
                    ID3D11Texture2D* tex=nullptr;D3D11_TEXTURE2D_DESC desc{};
                    if(res) {
                        if(SUCCEEDED(res->QueryInterface(IID_PPV_ARGS(&tex)))){tex->GetDesc(&desc);tex->Release();}
                        res->Release();
                    }
                    Log("THERMAL final RTV%u fmt=%u dim=%u %ux%u samples=%u",i,static_cast<unsigned>(d.Format),
                        static_cast<unsigned>(d.ViewDimension),desc.Width,desc.Height,desc.SampleDesc.Count);
                }
            }
        }
        frame.player->effective.store(Mode::optical,std::memory_order_release);
        frame.player->reason.store(Reason::unsupportedSurface,std::memory_order_release);
    }
}
// A world view begins (after the native stage): whose it is, and whether it gets thermal or night vision at its end.
void ViewBegin(void* native,const void* view) noexcept {
    if(!installed.load(std::memory_order_acquire))return;
    Player* const p=ViewPlayer(view);
    if(!p)return;
    frame.active=false;frame.target=false;frame.failed=false;frame.night=false;frame.view=view;frame.player=p;
    // An optical view keeps the compiled shaders and states (rebuilding them is 8 shader compiles; in split screen with
    // one player in thermal it was every frame). Everything goes once a whole frame drew no thermal, so nothing (nor
    // the device they reference) outlives the thermal sight by more than a frame.
    const unsigned bit=1u<<static_cast<unsigned>(p-players);
    if(frame.seen&bit) {
        if(!frame.used)frame.gpu.Reset();
        frame.seen=0;frame.used=false;
    }
    frame.seen|=bit;
    frame.shot=ReadSnapshot(*p);frame.mode=p->requested.load(std::memory_order_acquire);
    // A soldier's night vision: no capture in this view, only the world's end (ThermalEnd) amplifies what it drew.
    if(frame.shot.enabled && frame.shot.night && stepfresh::Fresh(frame.shot.at)) {
        frame.gpu.Invalidate();frame.night=true;frame.used=true;return;
    }
    if(!frame.shot.night)p->nightShown.store(false,std::memory_order_release);
    if(frame.mode==Mode::optical || frame.shot.sampledMode!=frame.mode || !frame.shot.enabled || !frame.shot.eligible || !frame.shot.inSight ||
       !stepfresh::Fresh(frame.shot.at)) {frame.gpu.Invalidate();return;}
    frame.captured=0;
    frame.active=frame.gpu.BeginView(Context(native),++frame.serial);
    if(frame.active)frame.used=true;
    else Failed(Context(native),"begin");
}
void __fastcall BeginHook(void* manager,void* native,const void* view) {
    reinterpret_cast<StageFn>(image+kViewBegin)(manager,native,view);
    gpufx::WorldBegin(Context(native),view);
    voxel::RunBuilds(Context(native),voxel::kBuildBudgetMs);   // the damaged buildings' surfaces, before the passes (voxel_render.h)
    ViewBegin(native,view);
}
void NightEnd(void* native,Player& p) noexcept {
    frame.night=false;
    NightLook look{};look.gain=frame.shot.nightGain;look.seed=static_cast<float>(++frame.serial%4096u);
    if(frame.gpu.NightVision(Context(native),look)){p.nightShown.store(true,std::memory_order_release);return;}
    p.nightShown.store(false,std::memory_order_release);
    if(!nightLogged.exchange(true,std::memory_order_acq_rel))
        Log("NIGHTVISION this world view's surface is not one it draws on (or the device refused): the view stays as drawn");
}
void ThermalEnd(void* native,const void* view) noexcept {
    if(frame.night && frame.view==view && frame.player){NightEnd(native,*frame.player);return;}
    if(!frame.active || frame.view!=view || !frame.player)return;
    Player& p=*frame.player;
    const Mode now=p.requested.load(std::memory_order_acquire);
    if(!frame.failed && now==frame.mode) {
        HeatView heat{};
        if(frame.shot.sources.count) {
            std::memcpy(heat.view,static_cast<const unsigned char*>(view)+0x20,sizeof(heat.view));
            std::memcpy(heat.proj,static_cast<const unsigned char*>(view)+0x60,sizeof(heat.proj));
            heat.sources=frame.shot.sources;
        }
        if(frame.gpu.Composite(Context(native),frame.mode==Mode::blackHot ? Polarity::blackHot : Polarity::whiteHot,&heat)) {
            if(p.effective.load()!=frame.mode) {
                unsigned own=0;
                for(unsigned i=0;i<heat.sources.count;++i)
                    if(heat.sources.spots[i].kind==heatfield::Source::ownBarrel)++own;
                Log("THERMAL active mode=%u models=%u draws=%u heat=%u ownBarrel=%u",static_cast<unsigned>(frame.mode),
                    frame.shot.count,frame.captured,heat.sources.count,own);
            }
            p.effective.store(frame.mode,std::memory_order_release);p.reason.store(Reason::active,std::memory_order_release);
        } else Failed(Context(native),"composite");
    }
    frame.active=false;frame.target=false;
}
// The world's end: the thermal composite (a vehicle's sight), then a soldier's scope lens (infantryscope.h
// InfantryScopeWorldEnd, on foot: the two never share a view; the lens would magnify the thermal picture if they did).
void __fastcall EndHook(void* manager,void* native,const void* view) {
    reinterpret_cast<StageFn>(image+kViewEnd)(manager,native,view);
    gpufx::WorldEnd(Context(native),view);   // the scene's particles, before the thermal picture and the lens take it
    ThermalEnd(native,view);
    if(installed.load(std::memory_order_acquire))InfantryScopeWorldEnd(Context(native),view);
}
void __fastcall SubmitHook(void* system,void* object,int pass) {
    const unsigned id=frame.active && !frame.failed && pass==1 && static_cast<unsigned char*>(system)+0xE0==frame.view
        ? frame.shot.index[frame.shot.Slot(object)] : 0u;
    mesh12::BeforeOpaque(system,object,pass,id!=0);
    if(!id) {
        reinterpret_cast<SubmitFn>(image+kSubmit)(system,object,pass);return;
    }
    // Native Submit would enqueue this model in its batch. Submit this one object through its ordinary draw slot
    // instead, so only its meshes carry the target scope. No batch pointer, owner, pose or object lifetime changes.
    const bool previous=frame.target;frame.target=true;
    const unsigned old=frame.band;frame.band=frame.shot.band[id-1];
    const auto table=At<void* const*>(object,0);
    reinterpret_cast<DrawFn>(table[1])(object,At<void*>(system,0x10),pass,static_cast<unsigned char*>(system)+0xE0);
    frame.target=previous;frame.band=old;
}
void Gather(void* context,const void* object,const float*) noexcept {
    auto& shot=*static_cast<Snapshot*>(context);
    const void* models[128]{};
    const std::size_t count=EnemyModels(object,models,std::size(models));
    for(std::size_t k=0;k<count;++k)shot.Add(models[k],2);
}
// Same live update list and deletion guard as frame_rate_objects.cpp.
// Track native control-block identity as well as address, never hold objects alive.
struct Body {
    const void* object=nullptr;
    const void* control=nullptr;
    ULONGLONG last=0;
    float pos[3]{},warmth=0;
};
Body bodies[4096]{};
OriginShiftHook shiftBodies([](const float* off) noexcept {
    for(auto& body:bodies)if(body.object)AddOffset(body.pos,off);
    AcquireSRWLockExclusive(&snapshotLock);
    for(auto& local:players)local.published.sources.Move(off);
    ReleaseSRWLockExclusive(&snapshotLock);
});
void HotBarrels(Snapshot& shot,const unsigned char* vehicle,const void* control,bool local=false) noexcept {
    for(const auto& b:heatfield::barrels.entries) {
        if(!b.weapon || b.owner!=vehicle || b.control!=control)continue;
        for(unsigned i=0;i<SeatCount(vehicle);++i) {
            const auto* seat=SeatAt(const_cast<unsigned char*>(vehicle),i);
            const auto holders=At<const unsigned char* const*>(seat,kSeatWeapons);
            const auto count=At<std::uint64_t>(seat,kSeatWeaponCount);
            if(!count || count>16 || !Readable(holders,count*sizeof(void*)))continue;
            for(std::uint64_t j=0;j<count;++j) {
                if(!Readable(holders[j],kHolderWeapon+8))continue;
                const auto* w=At<const unsigned char*>(holders[j],kHolderWeapon);
                if(w!=b.weapon || !Readable(w,0x1e8))continue;
                const auto* m=edf::MuzzleAt(w,b.muzzle);
                float pos[3]{},axis[3]{};
                if(!m || !edf::MuzzleFrame(w,m,pos,axis))continue;
                float tip[3]{};
                for(int k=0;k<3;++k)tip[k]=pos[k]-.45f*axis[k];
                shot.sources.Add(tip,1.15f,b.power,5.f,nullptr,0.f,local ? heatfield::Source::ownBarrel : heatfield::Source::barrel);
            }
        }
    }
}
void SampleBody(Snapshot& shot,const unsigned char* obj,const void* human,const void* vehicle,ULONGLONG now) noexcept {
    if(!obj || obj==human || obj==vehicle || (obj[scene::kObjFlags]&scene::kObjDeleted))return;
    const Signature signature=SignatureLive(obj);
    if(signature==Signature::unknown || signature==Signature::inert)return;
    const void* models[128]{};
    const auto n=EnemyModelsLive(obj,models,std::size(models));
    if(!n)return;
    const auto ctrl=At<const void*>(obj,kSelfCtrl);
    if(signature==Signature::machinery && EnemyFamilyLive(obj)==Family::kVehicle)HotBarrels(shot,obj,ctrl);
    const auto* pos=reinterpret_cast<const float*>(obj+kPosition);
    if(!std::isfinite(pos[0]+pos[1]+pos[2]))return;
    const bool dead=obj[kDead]!=0, machine=signature==Signature::machinery;
    unsigned slot=static_cast<unsigned>((reinterpret_cast<std::uintptr_t>(obj)>>4)*2654435761u)>>20;
    for(unsigned i=0;i<8;++i) {
        const auto& old=bodies[slot];
        if(!old.object || old.object==obj || now-old.last>5000)break;
        slot=(slot+1)%4096;
    }
    auto& b=bodies[slot];
    const float base=machine ? .32f : signature==Signature::insect ? .42f :
        signature==Signature::armour ? .49f : .66f;
    if(b.object!=obj || b.control!=ctrl || now-b.last>10000) {
        b={obj,ctrl,now,{},dead ? 0.12f : base};
    } else if(now!=b.last) {
        const float dt=static_cast<float>(now-b.last)*.001f;
        const float x=pos[0]-b.pos[0],y=pos[1]-b.pos[1],z=pos[2]-b.pos[2];
        const float speed=std::sqrt(x*x+y*y+z*z)/dt;
        const float exertion=speed<150.f ? (std::min)(1.f,speed/(machine ? 12.f : 6.f)) : 0.f;
        const float target=dead ? 0.f : base+exertion*(machine ? 0.58f : 0.16f);
        b.warmth+=(target-b.warmth)*(1.f-std::exp(-dt/(target>b.warmth ? 1.5f : 6.f)));
    }
    b.last=now;std::memcpy(b.pos,pos,sizeof(b.pos));
    const unsigned char band=b.warmth>0.8f ? 3 : b.warmth>0.52f ? 2 : b.warmth>0.22f ? 1 : 0;
    for(std::size_t j=0;j<n;++j)shot.Add(models[j],band);
}
void GatherWorld(Snapshot& shot,const void* human,const void* vehicle) noexcept {
    shot.sources=heatfield::current;
    // Keep the observer's hull out of the target mask. Its own cannon
    // still radiates from the current muzzle bone, even if the scene list
    // is missing or the local hull is not among the other tracked bodies.
    if(vehicle) {
        __try {HotBarrels(shot,static_cast<const unsigned char*>(vehicle),At<const void*>(vehicle,kSelfCtrl),true);}
        __except(EXCEPTION_EXECUTE_HANDLER) {}
    }
    const auto* sys=static_cast<const unsigned char*>(scene::ObjectManager());
    if(!sys || !Readable(sys,0x460))return;
    const auto list=At<const unsigned char* const*>(sys,0x448);
    const auto count=At<std::uint64_t>(sys,0x458);
    if(!list || count>65536 || !Readable(list,count*sizeof(*list)))return;
    const auto now=GameMs();
    for(std::uint64_t i=0;i<count;++i) {
        __try {SampleBody(shot,list[i],human,vehicle,now);}
        __except(EXCEPTION_EXECUTE_HANDLER) {}
    }
}
bool Seat(unsigned char* human,unsigned char** vehicle,unsigned* index) noexcept {
    if(!Readable(human,kHumanVehicleCtrl+8) || human[kDead] || HumanOnFoot(human))return false;
    const auto ctrl=At<const unsigned char*>(human,kHumanVehicleCtrl);
    auto v=At<unsigned char*>(human,kHumanVehicleCtrl-8);
    if(!Readable(ctrl,12) || At<int>(ctrl,8)<=0 || !Readable(v,kSeatCount+8) || At<const void*>(v,kSelfCtrl)!=ctrl ||
       v[kDead] || !KnownVehicle(v))return false;
    for(unsigned i=0;i<SeatCount(v);++i) {
        const auto seat=SeatAt(v,i);
        if(SeatRider(seat)==Rider::player && At<const void*>(seat,kSeatRider)==human){*vehicle=v;*index=i;return true;}
    }
    return false;
}
// The seat's toggle held: on a keyboard seat the configured key, in this game's foreground window; on a pad seat the
// configured chord of the seat's buttons (ini VehicleThermalButton, seat_switch_logic.h ChordHeld: the same button
// word PayloadReadout.switchButton's LB is read from). Each its own held state (a press is its own edge).
struct Toggle { bool key=false,pad=false; };
Toggle Down(unsigned char* vehicle,unsigned seat,unsigned toggleKey) noexcept {
    const unsigned char* const s=SeatAt(vehicle,seat);
    // Sample both releases: the game can switch the seat's active device
    // multiple times during one hold. Only its owning device starts a gesture.
    Toggle t{};
    DWORD process=0;GetWindowThreadProcessId(edf::ForegroundWindow(),&process);
    t.key=toggleKey && toggleKey<=0xFF && process==GetCurrentProcessId() && (edf::AsyncKey(static_cast<int>(toggleKey))&0x8000)!=0;
    t.pad=seatsw::ChordHeld(At<std::uint16_t>(s,edf::kSeatButtons),static_cast<unsigned>(Cfg().thermalButton));
    return t;
}
// On foot: the keyboard key in this game's foreground window and the first XInput pad's chord (ini
// InfantryNightVisionButton, XInput button bits: map.cpp MapPadButtons), both this machine's first local player's
// (enemy_control_pad.h FirstLocalPad: the soldier bound to local pad 0); a split screen's other player has neither.
bool FirstLocal(const unsigned char* human) noexcept {
    return Readable(human+enemy_control::kHumanLocalPad,4) &&
           enemy_control::FirstLocalPad(At<int>(human,enemy_control::kHumanLocalPad));
}
// FirstLocal's soldier: the key and the chord down now.
Toggle FootDown(const unsigned char* human,unsigned toggleKey) noexcept {
    Toggle t{};
    if(!FirstLocal(human))return t;
    DWORD process=0;GetWindowThreadProcessId(edf::ForegroundWindow(),&process);
    t.key=toggleKey && toggleKey<=0xFF && process==GetCurrentProcessId() && (edf::AsyncKey(static_cast<int>(toggleKey))&0x8000)!=0;
    std::uint16_t buttons=0;
    t.pad=MapPadButtons(&buttons) && seatsw::ChordHeld(buttons,static_cast<unsigned>(Cfg().nightVisionButton));
    return t;
}
// The toggle's press this frame (its key's or its chord's edge); the held states are kept every frame.
bool Pressed(Player& p,const Toggle& t) noexcept {
    const bool press=(t.key && !p.keyHeld) || (t.pad && !p.padHeld);
    p.keyHeld=t.key;p.padHeld=t.pad;
    return press;
}
bool SeatPressed(Player& p,const Toggle& t) noexcept {
    const bool pad=p.pad.load(std::memory_order_relaxed);
    p.keyHeld=t.key;p.padHeld=t.pad;
    if(!t.key && !t.pad)p.seatConsumed=false;
    // Device ownership can follow the hardware edge by a few ticks. Wait
    // for an eligible sample and re-arm only after the whole gesture ends.
    if(p.seatConsumed || !(pad ? t.pad : t.key))return false;
    p.seatConsumed=true;
    return true;
}
bool SetModeOf(Player& p,Mode mode) noexcept {
    if(mode!=Mode::optical && mode!=Mode::whiteHot && mode!=Mode::blackHot)return false;
    // A request needs the equipped seat only; whether it can be drawn now (in the sight, hooks installed) is the
    // reason the HUD reports, never a press silently dropped.
    if(mode!=Mode::optical && !p.eligible.load(std::memory_order_acquire))return false;
    p.requested.store(mode,std::memory_order_release);p.effective.store(Mode::optical,std::memory_order_release);
    const Reason why=mode==Mode::optical ? Reason::optical : !installed.load(std::memory_order_acquire) ? Reason::hooksUnavailable :
        !p.inSight.load(std::memory_order_acquire) ? Reason::notInSight : Reason::waitingFrame;
    p.reason.store(why,std::memory_order_release);return true;
}
Mode CycleModeOf(Player& p) noexcept {
    const Mode was=p.requested.load(std::memory_order_acquire);
    const Mode next=was==Mode::optical ? Mode::whiteHot : was==Mode::whiteHot ? Mode::blackHot : Mode::optical;
    return SetModeOf(p,next) ? next : was;
}
// Night vision's whole decision for one frame (thermal_runtime_test drives it): on foot the press switches it; it is drawn
// while on foot, switched on, and the player's own view is up (not the map's). Off in the ini: never on.
bool FootNight(Player& p,bool onFoot,bool allowed,bool press,bool admitted) noexcept {
    p.nightEligible.store(onFoot && allowed,std::memory_order_release);
    if(!allowed){p.night.store(false,std::memory_order_release);return false;}
    if(onFoot && press && admitted)p.night.store(!p.night.load(std::memory_order_acquire),std::memory_order_release);
    return onFoot && p.night.load(std::memory_order_acquire) && !MapOwnsView();
}
void TickPlayer(Player& p,unsigned char* human,bool enabled,unsigned toggleKey) noexcept {
    Snapshot shot{};shot.at=stepfresh::Now();shot.enabled=enabled;shot.nightGain=Cfg().nightVisionGain;
    unsigned char* vehicle=nullptr;unsigned seat=0;
    const bool seated=enabled && Seat(human,&vehicle,&seat);
    p.pad.store(seated && At<unsigned char>(SeatAt(vehicle,seat),edf::kSeatPad)!=0,std::memory_order_release);
    // The toggle gives way to the map and the pause, and it chooses a mode only on a seat with the equipment
    // (VehicleHasThermal: the seat's actual optic or sensor display); elsewhere the press is answered on the HUD.
    const bool admitted=!GamePaused() && !MapHoldsKeys();
    const bool equipped=seated && VehicleHasThermal(vehicle,seat);
    // On foot (alive, every class): the same toggle is the night vision's.
    const bool onFoot=enabled && !seated && Readable(human,kHumanVehicleCtrl+8) && !human[kDead] && HumanOnFoot(human);
    shot.night=FootNight(p,onFoot,enabled && Cfg().nightVision,onFoot && Pressed(p,FootDown(human,toggleKey)),admitted);
    // The chord is the night vision's wherever it switches it: kept out of the game's own pad read (native_pad.h), else
    // the stock soldier takes the same L3 / R3 as its own presses (2026-11-26: the Ranger dashed with every switch).
    if(FirstLocal(human))
        nativepad::OwnChord(onFoot && enabled && Cfg().nightVision && admitted ? static_cast<std::uint16_t>(Cfg().nightVisionButton) : 0);
    if(!equipped) {
        // A seat without the equipment: the press is answered on the HUD (rejectedAt), never turned into a request.
        // On foot the press was the night vision's (FootDown above); held states otherwise as a held key.
        if(!onFoot) {
            const Toggle t=seated ? Down(vehicle,seat,toggleKey) : Toggle{true,true};
            if(SeatPressed(p,t) && admitted && seated)p.rejectedAt.store(GetTickCount64(),std::memory_order_release);
        }
        p.owner={};p.requested.store(Mode::optical,std::memory_order_release);
        p.effective.store(Mode::optical,std::memory_order_release);
        p.reason.store(seated ? Reason::unsupportedSeat : Reason::optical,std::memory_order_release);Publish(p,shot);return;
    }
    if(!p.owner.Is(vehicle) || p.ownerSeat!=seat) {
        p.owner=ObjRef::Of(vehicle);p.ownerSeat=seat;p.keyHeld=p.padHeld=p.seatConsumed=true;
        p.requested.store(Mode::optical,std::memory_order_release);p.effective.store(Mode::optical,std::memory_order_release);
    }
    p.rejectedAt.store(0,std::memory_order_release);
    shot.eligible=true;
    // Looking through the seat's sight: the gunship gunner's sensor display, the model-authored optic (SightZoomMounted),
    // or this seat's own first-person view (the only view a lens-less eligible seat, an AA gun or an attack heli, has).
    shot.inSight=!MapOwnsView() && ((GunshipCrewSeats(vehicle) && seat==kGunnerSeat) || SightZoomMounted(vehicle) ||
                                    FirstPersonVehicleView(vehicle,seat));
    // Admit input now but never publish a transient empty model list mid-frame.
    p.eligible.store(true,std::memory_order_release);
    p.inSight.store(shot.inSight,std::memory_order_release);
    // The toggle chooses the mode on the equipped seat at any time (2026-10-19: 「切换成像没反应」: an edge outside the
    // sight view was dropped with no change on screen). The image itself is drawn only through the sight; until then the
    // HUD shows the chosen mode and that it waits for the sight.
    const bool press=SeatPressed(p,Down(vehicle,seat,toggleKey));
    if(press) {
        if(admitted)CycleModeOf(p);
        Log("THERMAL input seat=%u pad=%d admitted=%d sight=%d requested=%u",seat,int(p.pad.load()),
            int(admitted),int(shot.inSight),static_cast<unsigned>(p.requested.load()));
    }
    const Mode want=p.requested.load(std::memory_order_acquire);
    if(!shot.inSight) {
        p.effective.store(Mode::optical,std::memory_order_release);p.reason.store(Reason::notInSight,std::memory_order_release);
    } else if(want==Mode::optical) {
        p.effective.store(Mode::optical,std::memory_order_release);p.reason.store(Reason::optical,std::memory_order_release);
    } else if(!installed.load(std::memory_order_acquire)) {
        p.effective.store(Mode::optical,std::memory_order_release);p.reason.store(Reason::hooksUnavailable,std::memory_order_release);
    } else {
        // Into the sight with a mode already chosen: waiting for the GPU's first composite (EndHook: active), or its
        // failure (unsupportedSurface) as the render reported it; not the reason left from outside the sight.
        const Reason was=p.reason.load(std::memory_order_acquire);
        if(was==Reason::notInSight || was==Reason::optical || was==Reason::hooksUnavailable)
            p.reason.store(Reason::waitingFrame,std::memory_order_release);
        VisitEnemies(vehicle,&Gather,&shot);GatherWorld(shot,human,vehicle);
        shot.sampledMode=want;
    }
    Publish(p,shot);
}
void TickNative(bool enabled,unsigned toggleKey) noexcept {
    // This machine's players: each local camera's (firstperson.cpp LocalPlayers), else the one PlayerHuman finds.
    unsigned char* humans[kPlayers]{};
    int n=LocalPlayers(humans,kPlayers);
    if(n==0 && (humans[0]=PlayerHuman())!=nullptr)n=1;
    const ULONGLONG now=GetTickCount64();
    for(int i=0;i<n;++i)if(Player* p=PlayerFor(humans[i],now))TickPlayer(*p,humans[i],enabled,toggleKey);
    // A player gone (out of the split screen, the mission over): their slot back to optical, nothing drawn for it.
    for(auto& p:players)if(p.human && now-p.seen>kForgetMs){Clear(p);p.human={};}
}
} // namespace

bool Hooked() noexcept { return installed.load(std::memory_order_acquire); }
bool Install() noexcept {
    if(installed.load(std::memory_order_acquire))return true;
    __try {
        if(!Matches(0x11E222B,kBeginGuard,sizeof(kBeginGuard)) || !Matches(0x11E3AD4,kEndGuard,sizeof(kEndGuard)) ||
           !Matches(0x11E2550,kSubmitGuard,sizeof(kSubmitGuard)) || !Matches(kViewBegin,kStageCode,sizeof(kStageCode)) ||
           !Matches(kViewEnd,kStageCode,sizeof(kStageCode))) {Log("THERMAL native render profile mismatch; optical retained");return false;}
        bool changed=false;
        const bool ok=RedirectCall(image+kViewBeginCall,image+kViewBegin,reinterpret_cast<void*>(&BeginHook),changed) &&
            RedirectCall(image+kViewEndCall,image+kViewEnd,reinterpret_cast<void*>(&EndHook),changed) &&
            RedirectCall(image+kSubmitCall,image+kSubmit,reinterpret_cast<void*>(&SubmitHook),changed);
        installed.store(ok,std::memory_order_release);Log("THERMAL native world begin/end and individual opaque submission=%d",ok);return ok;
    } __except(EXCEPTION_EXECUTE_HANDLER) {Log("THERMAL profile fault; optical retained");return false;}
}
void Tick(bool enabled,unsigned toggleKey) noexcept {
    const ULONGLONG now=GameFrame();if(ticked==now)return;ticked=now;
    __try {TickNative(enabled,toggleKey);}
    __except(EXCEPTION_EXECUTE_HANDLER) {Reset();}
}
bool SetNightVision(bool on,const void* human) noexcept {
    Player* p=Find(human ? human : PlayerHuman());
    if(!p || (on && !p->nightEligible.load(std::memory_order_acquire)))return false;
    p->night.store(on,std::memory_order_release);return true;
}
bool SetMode(Mode mode,const void* human) noexcept {
    Player* p=Find(human ? human : PlayerHuman());
    return p && SetModeOf(*p,mode);
}
Mode CycleMode(const void* human) noexcept {
    Player* p=Find(human ? human : PlayerHuman());
    return p ? CycleModeOf(*p) : Mode::optical;
}
Status GetStatus(const void* human) noexcept {
    const Player* p=Find(human ? human : PlayerHuman());
    Status s{};s.installed=installed.load(std::memory_order_acquire);
    if(!p)return s;
    const ULONGLONG at=p->rejectedAt.load(std::memory_order_acquire);
    s.requested=p->requested.load(std::memory_order_acquire);s.effective=p->effective.load(std::memory_order_acquire);
    s.reason=p->reason.load(std::memory_order_acquire);s.eligible=p->eligible.load(std::memory_order_acquire);
    s.models=p->modelCount.load(std::memory_order_acquire);s.rejected=at && GetTickCount64()-at<kRejectMs;
    s.pad=p->pad.load(std::memory_order_acquire);
    s.nightEligible=p->nightEligible.load(std::memory_order_acquire);s.nightVision=p->night.load(std::memory_order_acquire);
    s.nightShown=p->nightShown.load(std::memory_order_acquire);
    return s;
}
void Reset() noexcept {
    for(auto& b:bodies)b={};
    nativepad::OwnChord(0);
    for(auto& p:players){Clear(p);p.human={};p.seen=0;}
    ticked=~ULONGLONG(0);nightLogged.store(false,std::memory_order_release);
}
bool WantsCapture() noexcept {return frame.active && frame.target && !frame.failed;}
void ObserveSurface(ID3D11DeviceContext* context,int pass) noexcept {
    if(frame.active && !frame.failed && pass==1 && !frame.gpu.ObserveSurface(context))Failed(context,"observe");
}
void CaptureIndexed(ID3D11DeviceContext* context,unsigned count,unsigned first,int base) noexcept {
    if(!WantsCapture())return;
    if(!frame.gpu.CaptureIndexed(context,count,first,base,frame.band))Failed(context,"mesh");
    else ++frame.captured;
}
} // namespace crew::thermal
