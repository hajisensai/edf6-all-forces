// Exercise install and runtime switching separately: refusal is process-wide.
#include "picture_modes.h"
#include "picture_record.h"
#include "picture_poses.h"
#include "picture_shadow.h"
#include "frame_rate.h"
#include "config.h"
#include <cstdio>
#include <cstring>

namespace {
crew::Config config;
crew::renderrecord::Halves slots{};
bool timing=true,fence=true;
unsigned owners=0,patches=0,failed=0,checks=0,errors=0,windowCount=0;
int systemObject=0,pictureObject=1;
crew::picture::Shadow state=crew::picture::Shadow::kOk;
void Check(bool ok,const char* reason) {
    ++checks;
    if(!ok){++failed;std::printf("FAIL %s\n",reason);}
}
void* StandIn(void* system,std::uint64_t,std::uint64_t) {return system;}
void Bind(bool) noexcept {++windowCount;}
} // namespace
namespace crew {
const Config& Cfg() noexcept {return config;}
bool RecordDriverReady() noexcept {return timing;}
void Log(const char* message,...) noexcept {
    if(std::strstr(message,"PICTURE refused"))++errors;
}
namespace renderrecord {
bool Install() noexcept {++owners;return true;}
bool InstallSplit(Halves parts) noexcept {slots=parts;return true;}
}
namespace picture {
unsigned poseInstalls=0,poseResets=0;
unsigned cameraInstalls=0,cameraResets=0;
bool InstallCameras() noexcept {++cameraInstalls;return poseInstalls==1;}
void ResetCameras() noexcept {++cameraResets;}
bool InstallPoses() noexcept {++poseInstalls;return true;}
void ResetPoses() noexcept {++poseResets;}
bool InstallShadow() noexcept {return fence;}
void CollectShadow() noexcept {}
void AbortShadow() noexcept {}
void KeepShadow() noexcept {}
void DropShadow() noexcept {ResetWindow();}
Shadow RefreshShadow(void* p) noexcept {return p==&systemObject?state:Shadow::kBroken;}
void* ShadowSystem() noexcept {return &pictureObject;}
void* RecordSystem() noexcept {return &systemObject;}
const void* CameraId(const void* p) noexcept {return p;}
void CopyProjectionInputs(void*) noexcept {}
bool BoundariesValid() noexcept {return true;}
bool PrepareRecording(renderrecord::Draw& first,renderrecord::Draw& last) noexcept {
    ++patches;first=last=&StandIn;return true;
}
} // namespace picture
} // namespace crew

int main(int argc,char** argv) {
    using namespace crew::picture;
    config.enabled=true;
    Check(!config.pictureSplit && !config.splitRecord && !Install() && !patches && !owners,"off by default");
    config.pictureSplit=1;config.frameRateCap=0;
    Check(!Install() && !patches && !owners,"no frame gate");
    config.frameRateCap=170;
    if(argc>1) {
        if(!std::strcmp(argv[1],"owner"))timing=false;
        else if(!std::strcmp(argv[1],"fence"))fence=false;
        else if(!std::strcmp(argv[1],"reader"))config.snapshotProbe=1;
        else return 2;
        Check(!Install() && !patches && !owners && !Installed(),"foreign timing, reader or unavailable fence");
    } else {
        Check(Install() && Installed() && owners==1 && patches==1 && !Now().Bits(),"init alone is not activation");
        Check(Install() && owners==1 && patches==1,"single installation");
        config.splitRecord=1;
        Latch();
        Check(Now().record && slots.enabled() && AtWindow(Bind),"latch and register");
        Check(slots.window(&systemObject)==&pictureObject && !WindowStep() && windowCount==1,"bind first frame");
        const auto id=Epoch();
        NoteSteps(2);
        state=Shadow::kUnknownCamera;
        Check(!slots.window(&systemObject) && !Now().record && slots.enabled() && windowCount==1 &&
              Epoch()!=id,"unavailable invalidates addresses without callbacks");
        state=Shadow::kOk;
        Check(slots.window(&systemObject)==&pictureObject && Now().record && windowCount==2 &&
              WindowStep()==2,"new binding after unsupported frame");
        config.snapshotPoses=1;
        Latch();
        Check(poseInstalls==1 && Now().poses && PosesLatched(),"late pose activation");
        config.snapshotCamera=1;
        Latch();
        Check(cameraInstalls==1 && Now().camera && slots.privateProjection && slots.privateProjection(),
              "private camera selected only after the pose listener");
        config.snapshotProbe=1;
        Latch();
        Check(!Now().poses && !PosesLatched() && poseResets && Now().record,"probe owns the only reader");
        Check(!Now().camera && !slots.privateProjection() && cameraResets,"probe closes the camera window");
        config.snapshotCamera=0;
        config.snapshotProbe=0;
        config.snapshotPoses=0;
        config.splitRecord=0;
        Latch();
        Check(!slots.enabled() && !Now().Bits(),"hot disable");
        config.splitRecord=1;
        Latch();
        Check(slots.enabled(),"hot enable");
        state=Shadow::kBroken;
        Check(!slots.window(&systemObject) && !Now().Bits(),"permanent stop after binding failure");
    }
    Refuse("already stopped");Refuse("again");
    Latch();
    Check(errors==1 && !Installed() && !Now().Bits() && !Install(),"only first rejection recorded, never rearmed");
    std::printf("picture install: %u checks, %u failures\n",checks,failed);
    return failed ? 1 : 0;
}
