#include "picture_modes.h"
#include "picture_shadow.h"
#include "picture_record.h"
#include "picture_poses.h"
#include "picture_camera.h"
#include "picture_rounds.h"
#include "picture_effects.h"
#include "snapshot_feed.h"
#include "frame_rate.h"
#include "config.h"
#include "plugin_log.h"

namespace crew::picture {
namespace {
detail::Windows windows;
Modes selected;
constexpr Modes off{};
bool installed=false,refused=false,skipped=false;
Modes ready{true}; // Only implemented and installed features may become active.

Modes Requested(const Config& c) noexcept {
    return {c.splitRecord!=0,c.snapshotPoses!=0,c.snapshotCamera!=0,c.snapshotRounds!=0,c.snapshotEffects!=0,
            c.uiLayer!=0,c.splitRing!=0,c.splitApp!=0,c.pictureThread!=0};
}
// A request can be unavailable even when the selected mask never changes.
// Report capability gaps once per request, separately from a process-wide
// refusal. "Active" is a latched mask, not proof a particular frame ran.
struct Notice {
    unsigned requested=0,active=0,missing=0;
    bool configured=false,probe=false;
} last;
void ReportMissing(Modes requested,Modes active,const Config& c) noexcept {
    const bool configured=c.enabled && c.frameRateCap;
    const bool probe=c.snapshotProbe!=0;
    auto supported=installed && configured ? ready : off;
    if(probe)supported.poses=false;
    const auto required=Close(requested).Bits();
    const auto missing=required & ~supported.Bits();
    if(!missing){last={};return;}
    if(last.requested==requested.Bits() && last.active==active.Bits() && last.missing==missing &&
       last.configured==configured && last.probe==probe)return;
    last={requested.Bits(),active.Bits(),missing,configured,probe};
    const char* reason=!installed?"not_installed":!configured?"disabled":
                       probe && (missing&2u)?"snapshot_probe":"unsupported";
    Log("PICTURE unavailable reason=%s requested=%03X required=%03X active=%03X missing=%03X",
        reason,last.requested,required,last.active,missing);
}
bool PrivateProjection() noexcept {return Now().camera;}
bool Enabled() noexcept {
    if(!selected.record || refused)return false;
    if(BoundariesValid())return true;
    Refuse("recording boundary changed");
    return false;
}
void* Open(void* system) noexcept {
    const auto state=system && system==RecordSystem() ? RefreshShadow(system) : Shadow::kUnavailable;
    skipped=state!=Shadow::kOk;
    if(skipped) {
        // Even an unsupported camera invalidates the previous frame's
        // addresses. It cannot consume bindings produced for a different view.
        windows.Skip();
        if(state==Shadow::kBroken)Refuse("shadow binding");
        return nullptr;
    }
    RunWindow();
    if(!Enabled()){AbortShadow();return nullptr;}
    return ShadowSystem();
}
} // namespace

bool Install() noexcept {
    if(installed)return !refused;
    const auto& c=Cfg();
    if(!c.enabled || !c.pictureSplit || !c.frameRateCap || refused)return false;
    // Probe D1/D2 already owns the snapshot reader and the step hook.
    if(c.snapshotProbe || !RecordDriverReady() || !InstallShadow() || !renderrecord::Install()) {
        Refuse("recording owner, frame gate, independent snapshot probe or fence");return false;
    }
    renderrecord::Halves pair{nullptr,nullptr,Enabled,Open,KeepShadow,CameraId,CopyProjectionInputs,PrivateProjection};
    if(!PrepareRecording(pair.front,pair.back) || !renderrecord::InstallSplit(pair)) {
        Refuse("recording boundaries");return false;
    }
    ready.poses=InstallPoses();
    if(!ready.poses)Log("PICTURE poses unavailable: no step or recording observer");
    ready.camera=ready.poses && InstallCameras();
    if(ready.poses && !ready.camera)Log("PICTURE camera unavailable: marker or environment binding");
    ready.rounds=ready.camera && InstallRounds();
    if(ready.rounds)InstallParticleWindow();
    if(ready.camera && !ready.rounds)Log("PICTURE rounds unavailable: receiver or input ownership");
    installed=true;
    Log("PICTURE installed capable=%03X",ready.Bits());
    return true;
}

bool Installed() noexcept {return installed && !refused;}
const Modes& Now() noexcept {return skipped ? off : selected;}
bool PosesLatched() noexcept {return Installed() && selected.poses;}
void Refuse(const char* why) noexcept {
    if(refused)return;
    refused=true;selected={};
    Log("PICTURE refused reason=%s",why?why:"unavailable");
    DropShadow();
}
void Latch() noexcept {
    if(installed)CollectShadow();
    if(refused)return;
    const auto& c=Cfg();
    const auto requested=Requested(c);
    if(!installed){ReportMissing(requested,off,c);return;}
    auto next=c.enabled && c.frameRateCap ? snapshot::feed::Resolve(requested,ready,c.snapshotProbe!=0) : off;
    if(ready.rounds)SelectParticleWindow(ParticleRequest(requested,next));
    if(next.Bits()==selected.Bits()){ReportMissing(requested,selected,c);return;}
    if(selected.rounds && !next.rounds)ResetRounds();
    if(selected.camera && !next.camera)ResetCameras();
    if(selected.poses && !next.poses)ResetPoses();
    if(selected.record && !next.record)DropShadow();
    if(refused)return;
    selected=next;skipped=false;
    ReportMissing(requested,selected,c);
    Log("PICTURE modes record=%d poses=%d camera=%d rounds=%d effects=%d ui=%d ring=%d app=%d thread=%d",
        next.record,next.poses,next.camera,next.rounds,next.effects,next.ui,next.ring,next.app,next.thread);
}
bool AtWindow(WindowFn callback) noexcept {
    if(windows.Add(callback))return true;
    Log("PICTURE cannot add recording listener");
    return false;
}
void NoteSteps(std::uint32_t n) noexcept {if(Installed())windows.Complete(n);}
std::uint64_t WindowStep() noexcept {return windows.Step();}
std::uint32_t Epoch() noexcept {return windows.Epoch();}
void RunWindow() noexcept {if(!windows.Run())Refuse("invalid recording window");}
void ResetWindow() noexcept {windows.Reset();skipped=false;last={};ResetParticles();ResetRounds();ResetCameras();ResetPoses();}
} // namespace crew::picture
