// Exercise a complete owner-thread window. The callbacks, lease, pose
// table, interpolation and restoration are the plugin's. The scene and
// input data are synthetic and no hook is installed in an actual process.
#include "picture_poses.h"
#include "picture_modes.h"
#include "snapshot_capture.h"
#include "snapshot_feed.h"
#include "render_record.h"
#include "frame_rate_view.h"
#include "config.h"
#include "layout.h"
#include "edf_layout.h"
#include "edf/memory.h"
#include "worker_pool.h"
#include <cstdio>
#include <cstring>

namespace {
using namespace crew;
namespace feed=crew::snapshot::feed;
constexpr unsigned actors=5;
unsigned char owner[actors][0x2100]{},controls[actors][16]{},instances[actors][0x60]{};
unsigned char seats[2*kSeatStride]{};
unsigned char* weapons[]={owner[3]};
unsigned char systemData[0xD00]{};
float output[actors][16]{};
unsigned recordings=0,updates=0,tick=0,step=0;
int failures=0,checks=0;
void Expect(bool ok,const char* why) {
    ++checks;
    if(!ok){std::printf("FAIL %s\n",why);++failures;}
}
Config config{};
picture::Modes modes{true,true};
picture::detail::Windows windows;
renderrecord::Before record=nullptr;
using Fn=void(__fastcall*)(void*,void*);
Fn complete=nullptr;
void __fastcall Original(void*,void*) {Put(systemData,0xCE0,++tick);}
float Position(unsigned id) {return float(tick*(id+1)+10*id);}
void Update() {complete(systemData,&step);windows.Complete(1);}
void Record() {
    record();
    for(unsigned i=0;i<actors;++i)output[i][12]=Position(i);
    Expect(windows.Run(),"finish original copy loop");
}
}

namespace edf {
bool Readable(const void* p,std::size_t n,bool) noexcept {return p && n<=sizeof owner;}
bool Matches(const unsigned char*,std::size_t,const unsigned char*,std::size_t) noexcept {return true;}
bool RedirectCall(unsigned char* at,void* expected,void* to,bool& changed,Claim,const char*) noexcept {
    if(at!=crew::image+0x11996B3 || expected!=reinterpret_cast<void*>(&Original) || complete)return false;
    complete=reinterpret_cast<Fn>(to);changed=true;return true;
}
}
namespace crew {
unsigned char* image=nullptr;
const Config& Cfg() noexcept {return config;}
void Log(const char*,...) noexcept {}
float FrameRateAlpha() noexcept {return .25f;}
namespace picture {
PosePlayer PoseSubject() noexcept {return {owner[1],controls[1],owner[0],controls[0],instances[0]};}
const Modes& Now() noexcept {return modes;}
bool PosesLatched() noexcept {return modes.poses;}
std::uint32_t Epoch() noexcept {return windows.Epoch();}
bool AtWindow(WindowFn callback) noexcept {return windows.Add(callback);}
void Refuse(const char* reason) noexcept {Expect(false,reason);}
}
namespace renderrecord {
void Set(Slot slot,Before before) noexcept {
    Expect(slot==Slot::kSnapshot && !record,"sole copy-loop observer");
    record=before;
}
}
namespace snapshot {
bool Listen(bool) noexcept {return true;}
void Forget() noexcept {Main().Clear();}
void BeginRecord() noexcept {++recordings;}
const unsigned char* CaptureSystem() noexcept {return systemData;}
bool Capture(std::int64_t time,Captured&) noexcept {
    ++updates;
    if(!Main().Begin())return false;
    SnapshotWriter w(Main());
    auto* roots=w.Reserve<RootRow>(Section::Roots,actors);
    auto* poses=w.Reserve<BoneRow>(Section::Poses,actors);
    if(!roots || !poses)return false;
    for(unsigned i=0;i<actors;++i) {
        roots[i]={};roots[i].id={i,1};roots[i].parts=1;roots[i].poseOffset=i;roots[i].poseCount=1;
        poses[i]={{1.f,0.f,0.f,0.f,1.f,0.f,0.f,0.f,1.f,Position(i),0.f,0.f}};
    }
    SnapshotHeader h;h.tick=tick;h.qpc=time;
    return Main().Publish(h);
}
bool RecordedPoses(const Snapshot& cur,RecordedPose* rows,std::size_t n) noexcept {
    if(n!=actors || cur.Header().tick!=tick)return false;
    for(unsigned i=0;i<n;++i)rows[i]={owner[i],controls[i],instances[i],output[i],{i,1},0,1};
    return true;
}
}
}

int main() {
    using namespace crew::picture;
    image=reinterpret_cast<unsigned char*>(reinterpret_cast<std::uintptr_t>(&Original)-0x1193D50);
    config.snapshotProbe=1;
    Expect(!InstallPoses() && !complete && !record,"probe and actual poses are exclusive");
    config.snapshotProbe=0;
    Expect(InstallPoses() && InstallPoses() && complete && record,"install once");
    if(!complete || !record)return 1;
    Put(owner[0],kSeats,seats);Put<std::uint64_t>(owner[0],kSeatCount,2);
    for(unsigned i=0;i<2;++i) {
        Put(seats+i*kSeatStride,kSeatRider,owner[i+1]);
        Put(seats+i*kSeatStride,kSeatRiderCtrl,controls[i+1]);
    }
    Put(owner[1],0x1950,weapons);Put<int>(owner[1],0x1960,1);
    for(auto& m:output)m[0]=m[5]=m[10]=m[15]=1.f;
    Record();
    Expect(!feed::View() && !TargetOf(output[0]),"no prehistory at start");
    RestorePoses();
    Update();Update();Record();
    Expect(updates==2 && recordings==2 && feed::View().prev && feed::View().prev->Header().tick==1,
           "both steps captured exactly once");
    const auto* actor=TargetOf(output[1]);
    Expect(actor && actor->id.slot==1 && actor->pose==output[1] && actor->count==1,"window-local lookup");
    DrawPoses(.25f);
    for(unsigned i=0;i<4;++i)Expect(output[i][12]==Position(i)-.75f,"one rigid delta for vehicle, riders and weapon");
    Expect(output[4][12]==Position(4)-3.75f,"other actor moves independently");
    float original[16]{};
    Expect(RecordedBone(instances[1],0,original) && original[12]==Position(1),"step reads only the unblended backup");
    Expect(!RecordedBone(instances[1],1,original),"bone bound respected");
    RestorePoses();
    for(unsigned i=0;i<actors;++i)Expect(output[i][12]==Position(i),"end of frame restoration");
    Expect(!feed::View() && !TargetOf(output[1]) && !RecordedBone(instances[1],0,original),"no escaped reference");
    const auto before=windows.Epoch();Record();
    Expect(windows.Epoch()!=before && windows.Step()==2 && updates==2 && recordings==3 &&
           TargetOf(output[0]),"the same tick rebinds without a second capture");
    DrawPoses(.5f);DrawPoses(1.f);
    Expect(output[0][12]==Position(0),"a fresh alpha of one restores before the fence");
    RestorePoses();
    Record();
    windows.Reset();
    Expect(!TargetOf(output[0]) && !RecordedBone(instances[1],0,original),"expired epoch has no destinations");
    DrawPoses(.1f);Expect(output[0][12]==Position(0),"no expired write");
    ResetPoses();modes.poses=false;
    Record();Update();
    Expect(updates==2 && !feed::View() && !TargetOf(output[0]),"mode off leaves only the native step");
    workers::Shutdown();
    std::printf("picture pose window: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
