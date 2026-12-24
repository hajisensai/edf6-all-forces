// The camcorder (src/camcorder.h; camcorder_logic.h has the user's words and the modes). Game thread except the reads
// marked otherwise.
//  - Free: the main view is the camera (map.cpp Camera, the TV's way: one owner of the camera step), flown by the mouse
//    (the game's own delta, map.cpp MouseDelta), WASD, Space / Ctrl, Shift, and the camera's pad; the soldier held by
//    the map's hold (MapHumanFrame's return), so it stands where it is.
//  - Fixed: the camera stays; the soldier is the player's again; the camera shows in the picture-in-picture.
//  - Follow: the camera keeps a world offset from the soldier and its own world orientation, moved by the numpad and
//    the camera's pad (ini CameraPadIndex); the picture-in-picture shows it.
//  - The picture-in-picture is scope_lens.cpp's viewport 3 (WantPip), each step it is wanted; the scope's lens comes
//    first there.
// Local only: nothing goes online. The soldier held in free mode is the game's own soldier standing still, replicated
// as the game does.
#include "camcorder.h"
#include "camcorder_capture.h"
#include "config.h"
#include "edf/input_source.h"
#include "edf_layout.h"
#include "map.h"
#include "heli.h"
#include "turretcam_api.h"
#include "vehicle_look.h"
#include "memory.h"
#include "objref.h"
#include "origin_shift.h"
#include "plugin_log.h"
#include "scene.h"
#include "scope_lens.h"
#include "step_fresh.h"
#include <Windows.h>
#include <Xinput.h>
#include <atomic>
#include <cmath>
#include <cstring>

namespace crew {
namespace {
using camcorder::Mode;
using XInputGetStateFn=DWORD(WINAPI*)(DWORD,XINPUT_STATE*);
constexpr float kStickDead=0.2f;
constexpr float kTriggerDead=0.12f;
constexpr ULONGLONG kSavedShowMs=3000;   // the HUD's "saved" a moment after a capture

// The game thread's state.
struct Cam {
    Mode mode=Mode::off;
    camcorder::Pose pose{};        // free / fixed: the camera; follow: the last pose it made
    camcorder::Follow follow{};
    bool pip=true;                 // the picture-in-picture wanted (CameraPipKey; ini CameraPip at the mission's start)
    bool pipInit=false;
    bool suspended=false;           // the map, TV, or a seat's free look owns this step
    ObjRef owner{};
    LONGLONG lastQpc=0;
    bool keysKnown=false;
    bool was[6]={};                // the camera / follow / off / pip / photo / record keys last frame
    bool scripted=false;           // a probe's fixed view (CamcorderScript): free mode, no keys, no move
};
Cam cam;
LONGLONG qpcFreq=0;

// The free view (map.cpp Camera reads it from the camera step) and the hold, under viewLock.
struct View { bool on; const void* human; float eye[3],look[3]; stepfresh::Step at; };
View view{};
ObjRef holdOwner{};
SRWLOCK viewLock=SRWLOCK_INIT;
std::atomic<bool> holding{false};
// The streaming world moved the local origin (Follow's offset is from the player).
OriginShiftHook originShift([](const float* off) noexcept {
    AddOffset(cam.pose.eye,off);
    AcquireSRWLockExclusive(&viewLock);
    if(view.on){AddOffset(view.eye,off);AddOffset(view.look,off);}
    ReleaseSRWLockExclusive(&viewLock);
});

// --- XInput (the camera's own pad: ini CameraPadIndex) ---
XInputGetStateFn xinputGet=nullptr;
bool xinputTried=false;

bool PadState(XINPUT_STATE* s) noexcept {
    const int index=Cfg().cameraPadIndex;
    if(index<0 || index>=XUSER_MAX_COUNT)return false;
    if(!xinputTried) {
        xinputTried=true;
        HMODULE m=LoadLibraryW(L"xinput1_4.dll");
        if(!m)m=LoadLibraryW(L"xinput9_1_0.dll");
        if(m)xinputGet=reinterpret_cast<XInputGetStateFn>(GetProcAddress(m,"XInputGetState"));
        Log("CAMERA XInput %s",xinputGet ? "found" : "not found: no pad moves the camera");
    }
    // A background host's pad instead (edf/input_source.h).
    const auto get=edf::PadSource() ? reinterpret_cast<XInputGetStateFn>(edf::PadSource()) : xinputGet;
    return get && get(static_cast<DWORD>(index),s)==ERROR_SUCCESS;
}
float Stick(SHORT v) noexcept {
    const float f=static_cast<float>(v)/32767.0f;
    return std::fabs(f)<kStickDead ? 0.0f : (f-std::copysign(kStickDead,f))/(1.0f-kStickDead);
}
float Trigger(BYTE v) noexcept {
    const float f=static_cast<float>(v)/255.0f;
    return f<kTriggerDead ? 0.0f : (f-kTriggerDead)/(1.0f-kTriggerDead);
}
bool Down(int vk) noexcept { return vk>0 && (edf::AsyncKey(vk)&0x8000)!=0; }
float Axis(bool plus,bool minus) noexcept { return (plus ? 1.0f : 0.0f)-(minus ? 1.0f : 0.0f); }

// The camera's pad into `m`: left stick moves, right stick turns, RT up / LT down, A held: fast.
void AddPad(camcorder::Move* m) noexcept {
    XINPUT_STATE s{};
    if(!PadState(&s))return;
    m->right+=Stick(s.Gamepad.sThumbLX);
    m->forward+=Stick(s.Gamepad.sThumbLY);
    m->yawRate-=Stick(s.Gamepad.sThumbRX);
    m->pitchRate+=Stick(s.Gamepad.sThumbRY);
    m->up+=Trigger(s.Gamepad.bRightTrigger)-Trigger(s.Gamepad.bLeftTrigger);
    m->fast=m->fast || (s.Gamepad.wButtons&XINPUT_GAMEPAD_A)!=0;
}

float Seconds() noexcept {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if(!qpcFreq){LARGE_INTEGER f;QueryPerformanceFrequency(&f);qpcFreq=f.QuadPart;}
    const LONGLONG last=cam.lastQpc;
    cam.lastQpc=now.QuadPart;
    if(!last || qpcFreq<=0)return 0.0f;
    return camcorder::Clamp(static_cast<float>(static_cast<double>(now.QuadPart-last)/static_cast<double>(qpcFreq)),0.0f,0.1f);
}

const float* Position(const unsigned char* human) noexcept {
    return Readable(human,kPosition+12) ? reinterpret_cast<const float*>(human+kPosition) : nullptr;
}
// The soldier's level heading (its matrix's forward row, +0x80).
float Heading(const unsigned char* human) noexcept {
    if(!Readable(human,kMatrix+0x2C))return 0.0f;
    const float* f=reinterpret_cast<const float*>(human+kMatrix+0x20);
    return (std::fabs(f[0])+std::fabs(f[2])>1e-6f) ? std::atan2(f[0],f[2]) : 0.0f;
}

void Publish(const unsigned char* human) noexcept {
    const bool free=cam.mode==Mode::free;
    float look[3];
    camcorder::LookPoint(cam.pose,look);
    AcquireSRWLockExclusive(&viewLock);
    view.on=free;view.human=human;view.at=stepfresh::Now();
    std::memcpy(view.eye,cam.pose.eye,12);std::memcpy(view.look,look,12);
    holdOwner=cam.owner;
    ReleaseSRWLockExclusive(&viewLock);
    holding.store(camcorder::HoldsSoldier(cam.mode),std::memory_order_release);
}
void Unpublish() noexcept {
    AcquireSRWLockExclusive(&viewLock);
    view.on=false;
    ReleaseSRWLockExclusive(&viewLock);
    holding.store(false,std::memory_order_release);
    scopelens::WantPip(nullptr,0.0f,nullptr);
}

// The picture-in-picture's want this step (fixed / follow with it on), else none.
void FeedPip() noexcept {
    if(!camcorder::ShowInset(cam.mode,cam.pip,cam.suspended)){scopelens::WantPip(nullptr,0.0f,nullptr);return;}
    float look[3];
    camcorder::LookPoint(cam.pose,look);
    alignas(16) float m[16];
    if(!MapLookMatrix(cam.pose.eye,look,m)){scopelens::WantPip(nullptr,0.0f,nullptr);return;}
    const Config& c=Cfg();
    const camcorder::Share s=camcorder::PipShare(c.cameraPipSize,c.cameraPipX,c.cameraPipY);
    const float share[4]={s.x,s.y,s.w,s.h};
    scopelens::WantPip(m,camcorder::kPipFov,share);
}

void SetMode(Mode next,const unsigned char* human,const char* why) noexcept {
    if(next==cam.mode)return;
    const Mode was=cam.mode;
    if(next==Mode::free && was==Mode::off) {   // from the player's own view
        float eye[3],fwd[3];
        if(!MapStockView(human,eye,fwd) || !camcorder::PoseFrom(eye,fwd,&cam.pose)) {
            Log("CAMERA free: no view of the player's camera this step: stays off");
            return;
        }
    }
    if(next==Mode::follow) {
        const float* p=Position(human);
        if(!p){Log("CAMERA follow: the player's position cannot be read: stays %d",static_cast<int>(was));return;}
        cam.follow=was==Mode::off ? camcorder::FollowBehind(Heading(human)) : camcorder::FollowFrom(cam.pose,p);
        cam.pose=camcorder::FollowPose(cam.follow,p);
    }
    cam.mode=next;
    Log("CAMERA %s: mode %d -> %d, eye %.1f %.1f %.1f",why,static_cast<int>(was),static_cast<int>(next),cam.pose.eye[0],
        cam.pose.eye[1],cam.pose.eye[2]);
}

// Both vehicle camera paths publish their actual state, including the return to centre. Reading C
// directly would miss pad/remapped controls and suspend the inset on a seat where the key has another job.
bool OtherView(const unsigned char* human,bool mapOpen) noexcept {
    if(mapOpen || MapOwnsView() || GamePaused())return true;
    if(HumanOnFoot(human))return false;
    TurretCamReadout turret{};
    return VehicleLookActive(At<const void*>(human,0x1548)) || (PlayerTurretCam(&turret) && turret.freeLook);
}

// The keys' presses this frame (edge: a key held over the frames counts once).
void Keys(const unsigned char* human,bool front,bool mapOpen) noexcept {
    const Config& c=Cfg();
    const int keys[6]={c.cameraKey,c.cameraFollowKey,c.cameraOffKey,c.cameraPipKey,c.cameraPhotoKey,c.cameraRecordKey};
    bool now[6];
    for(int i=0;i<6;++i)now[i]=front && !mapOpen && Down(keys[i]);
    bool press[6];
    for(int i=0;i<6;++i)press[i]=cam.keysKnown && now[i] && !cam.was[i];
    std::memcpy(cam.was,now,sizeof(now));cam.keysKnown=true;
    if(press[2])SetMode(Mode::off,human,"off key");
    else if(press[0])SetMode(camcorder::OnCameraKey(cam.mode),human,"camera key");
    else if(press[1])SetMode(camcorder::OnFollowKey(cam.mode),human,"follow key");
    if(press[3]){cam.pip=!cam.pip;Log("CAMERA picture-in-picture %s",cam.pip ? "on" : "off");}
    if(mapOpen && cam.mode==Mode::free)SetMode(Mode::fixed,human,"the map opened");
    cam.suspended=camcorder::ShowInset(cam.mode,cam.pip,false) && OtherView(human,mapOpen);
    const bool show=camcorder::ShowInset(cam.mode,cam.pip,cam.suspended);
    if(press[4] || press[5]) {
        // The capture's region: the picture-in-picture while it shows, else the whole screen.
        const camcorder::Share region=show && scopelens::PipShown() ? camcorder::PipShare(c.cameraPipSize,c.cameraPipX,c.cameraPipY)
                                                             : camcorder::kWhole;
        if(press[4])camcap::Photo(region);
        if(press[5]) {
            if(camcap::Recording())camcap::Stop("record key");
            else camcap::Start(region,c.cameraRecordFps);
        }
    }
    // A recording of the picture-in-picture ends when the picture-in-picture does (the region is fixed at its start).
    if(camcap::Recording() && camcap::RecordingPip() && (!show || !scopelens::PipShown()))
        camcap::Stop("the picture-in-picture closed");
}

// The free camera's move from the keyboard and mouse (and the camera's pad).
camcorder::Move FreeMove(const CamInput& in) noexcept {
    camcorder::Move m{};
    if(in.front) {
        m.forward=Axis(Down('W'),Down('S'));
        m.right=Axis(Down('D'),Down('A'));
        m.up=Axis(Down(VK_SPACE),Down(VK_CONTROL));
        m.fast=Down(VK_SHIFT);
        camcorder::MouseTurn(in.dx,in.dy,Cfg().cameraMouseSpeed,&m);
    }
    AddPad(&m);
    return m;
}
// Follow mode's move from the numpad (NumLock on) and the camera's pad.
camcorder::Move FollowMove(bool front) noexcept {
    camcorder::Move m{};
    if(front) {
        m.forward=Axis(Down(VK_NUMPAD8),Down(VK_NUMPAD2));
        m.right=Axis(Down(VK_NUMPAD6),Down(VK_NUMPAD4));
        m.up=Axis(Down(VK_NUMPAD9),Down(VK_NUMPAD3));
        m.yawRate=Axis(Down(VK_DIVIDE),Down(VK_MULTIPLY));
        m.pitchRate=Axis(Down(VK_SUBTRACT),Down(VK_ADD));
        m.fast=Down(VK_NUMPAD0);
    }
    AddPad(&m);
    return m;
}
}  // namespace

bool CamcorderFrame(unsigned char* human,bool mapOpen,const CamInput& in) noexcept {
    const Config& c=Cfg();
    if(!cam.pipInit){cam.pip=c.cameraPip;cam.pipInit=true;}
    if(!c.enabled || (!c.camera && !cam.scripted) || !human) {
        if(cam.mode!=Mode::off){cam.mode=Mode::off;Unpublish();Log("CAMERA off: the setting is off");}
        if(camcap::Recording())camcap::Stop("the setting is off");
        return false;
    }
    if(!cam.owner.Is(human))cam.owner=ObjRef::Of(human);   // the player's soldier (a new one after a respawn)
    const float dt=Seconds();
    if(cam.scripted) {   // a probe's view: held where it was put, the keys and the pad left alone
        Publish(human);
        return camcorder::HoldsSoldier(cam.mode);
    }
    Keys(human,in.front,mapOpen);
    switch(cam.mode) {
    case Mode::off: Unpublish(); return false;
    case Mode::free: camcorder::Fly(cam.pose,FreeMove(in),c.cameraSpeed,dt); break;
    case Mode::fixed: break;
    case Mode::follow: {
        camcorder::Move m=FollowMove(in.front);
        const bool behind=in.front && Down(VK_NUMPAD5);
        if(behind)cam.follow=camcorder::FollowBehind(Heading(human));
        camcorder::FollowStep(cam.follow,m,c.cameraSpeed,dt);
        if(const float* p=Position(human))cam.pose=camcorder::FollowPose(cam.follow,p);
        break;
    }
    }
    Publish(human);
    FeedPip();
    return camcorder::HoldsSoldier(cam.mode);
}

bool CamcorderScript(const float* eye,const float* look) noexcept {
    const float f[3]={look[0]-eye[0],look[1]-eye[1],look[2]-eye[2]};
    camcorder::Pose p{};
    if(!camcorder::PoseFrom(eye,f,&p))return false;
    if(camcap::Recording())camcap::Stop("a probe's view");
    cam.pose=p;
    cam.mode=Mode::free;
    cam.scripted=true;
    return true;
}

void CamcorderScriptOff() noexcept {
    if(!cam.scripted)return;
    cam.scripted=false;
    cam.mode=Mode::off;
    Unpublish();
}

bool CamcorderView(const void** human,float* eye,float* look) noexcept {
    AcquireSRWLockShared(&viewLock);
    const View v=view;
    ReleaseSRWLockShared(&viewLock);
    if(!v.on || !stepfresh::Fresh(v.at))return false;
    *human=v.human;std::memcpy(eye,v.eye,12);std::memcpy(look,v.look,12);
    return true;
}

bool CamcorderHoldsKeys() noexcept { return holding.load(std::memory_order_acquire); }
bool CamcorderHoldsHumanKeys(const unsigned char* human) noexcept {
    if(!human)return false;
    AcquireSRWLockShared(&viewLock);
    const ObjRef owner=holdOwner;
    ReleaseSRWLockShared(&viewLock);
    __try {return holding.load(std::memory_order_acquire) && owner.Is(human);}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool PlayerCamcorder(CamcorderReadout* out) noexcept {
    const camcap::Status st=camcap::Read();
    const bool recent=st.savedAt && GetTickCount64()-st.savedAt<kSavedShowMs;
    if((cam.mode==Mode::off || cam.suspended) && !st.recording && !recent)return false;
    out->mode=cam.mode;
    out->pip=camcorder::ShowInset(cam.mode,cam.pip,cam.suspended) && scopelens::PipShown();
    out->recording=st.recording;
    out->seconds=st.seconds;
    out->saved=recent ? st.saved : 0;
    return true;
}

bool InstallCamcorder() noexcept {
    // Installed whatever the ini's Camera says: the hooks only pass through until the camera is wanted (viewport 3's
    // recording until WantPip, the Present's callback until a photo / recording is requested), and code patches are not
    // made later on the live render thread. CamcorderFrame reads Camera every frame, so Camera=0 -> 1 in the ini
    // (the hot reload, plugin.cpp ReloadConfigIfChanged) turns the camera on without a restart; 1 -> 0 turns it off
    // (a recording ended, the camera released).
    // Viewport 3's hooks (idempotent: the infantry scope installs them too when it is on).
    const bool pip=scopelens::Install();
    const bool capture=camcap::Install();
    Log("CAMERA installed (ini Camera=%d, hot-reloaded): picture-in-picture %d, photos / recordings %d",Cfg().camera ? 1 : 0,pip,capture);
    return true;
}

void ResetCamcorder() noexcept {
    if(camcap::Recording())camcap::Stop("a new mission");
    cam=Cam{};
    Unpublish();
    AcquireSRWLockExclusive(&viewLock);
    view=View{};holdOwner=ObjRef{};
    ReleaseSRWLockExclusive(&viewLock);
}
}  // namespace crew
