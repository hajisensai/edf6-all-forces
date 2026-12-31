// Exercise install and runtime switching separately: refusal is process-wide.
#include "picture_modes.h"
#include "picture_record.h"
#include "picture_poses.h"
#include "picture_shadow.h"
#include "frame_rate.h"
#include "config.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace {
crew::Config config;
crew::renderrecord::Halves slots{};
bool timing=true,fence=true;
unsigned owners=0,patches=0,failed=0,checks=0,errors=0,windowCount=0;
unsigned unsupported=0;
char notice[256]{};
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
    if(std::strstr(message,"PICTURE unavailable ")) {
        std::va_list args;
        va_start(args,message);
        std::vsnprintf(notice,sizeof(notice),message,args);
        va_end(args);
        ++unsupported;
    }
}
namespace renderrecord {
bool Install() noexcept {++owners;return true;}
bool InstallSplit(Halves parts) noexcept {slots=parts;return true;}
}
namespace picture {
unsigned poseInstalls=0,poseResets=0;
unsigned cameraInstalls=0,cameraResets=0;
unsigned roundInstalls=0,roundResets=0;
bool particleListener=false,particleActive=false;
void InstallParticleWindow() noexcept {particleListener=roundInstalls==1;}
void SelectParticleWindow(bool enabled) noexcept {particleActive=particleListener && enabled;}
void ResetParticles() noexcept {particleActive=false;}
bool InstallRounds() noexcept {++roundInstalls;return cameraInstalls==1 && poseInstalls==1;}
void ResetRounds() noexcept {++roundResets;}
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

namespace {
void TestUnavailable() {
    using namespace crew::picture;
    const auto saved=config;
    const auto first=unsupported;
    config.splitRecord=0;config.snapshotPoses=0;config.splitRing=1;
    Latch();Latch();
    Check(!Now().Bits() && !slots.enabled() && Installed(),"unavailable ring does not arm its prerequisites");
    Check(unsupported==first+1 && !std::strcmp(notice,
          "PICTURE unavailable reason=unsupported requested=040 required=041 active=000 missing=040"),
          "report a rejected request even without a mode transition, once");
    config.splitRecord=1;
    Latch();Latch();
    Check(Now().Bits()==1 && slots.enabled() && unsupported==first+2 &&
          std::strstr(notice,"requested=041 required=041 active=001 missing=040"),
          "a rejected ring leaves independently requested recording on");
    config.snapshotPoses=1;
    Latch();
    Check(Now().Bits()==3 && unsupported==first+3 && std::strstr(notice,"active=003 missing=040"),
          "a rejected ring preserves independent poses");
    config.splitRing=0;config.splitApp=1;
    Latch();
    Check(Now().Bits()==3 && unsupported==first+4 &&
          std::strstr(notice,"requested=083 required=0FF active=003"),"application halves need the ring");
    config.splitApp=0;config.pictureThread=1;
    Latch();
    Check(Now().Bits()==3 && unsupported==first+5 &&
          std::strstr(notice,"requested=103 required=1FF active=003"),"thread cannot be enabled independently");
    config.pictureThread=0;
    Latch();
    Check(unsupported==first+5 && Now().Bits()==3,"supported requests do not warn");
    config.pictureThread=1;
    Latch();
    Check(unsupported==first+6,"re-request after clearing must warn again");
    ResetWindow();
    Latch();
    Check(unsupported==first+7,"new scene gets an independent capability notice");
    config.pictureThread=0;config.snapshotProbe=1;
    Latch();
    Check(unsupported==first+8 && Now().Bits()==1 &&
          std::strstr(notice,"reason=snapshot_probe requested=003 required=003 active=001 missing=002"),
          "the snapshot probe must not imply pose publication");
    config=saved;
    Latch();
    Check(Installed() && slots.enabled(),"unavailable features do not permanently refuse the driver");
}
} // namespace

int main(int argc,char** argv) {
    using namespace crew::picture;
    config.enabled=true;
    Check(!config.pictureSplit && !config.splitRecord && !Install() && !patches && !owners,"off by default");
    Latch();
    Check(!unsupported,"off by default is silent");
    config.splitRing=1;
    Latch();Latch();
    Check(unsupported==1 && !std::strcmp(notice,
          "PICTURE unavailable reason=not_installed requested=040 required=041 active=000 missing=041") &&
          !patches && !owners,"late request without startup ownership");
    config.splitRing=0;
    Latch();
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
        config.snapshotRounds=1;
        Latch();
        Check(roundInstalls==1 && Now().rounds && Now().camera && Now().poses && Now().record,
              "rounds are downstream of camera and pose publication");
        Check(particleListener && !particleActive,"particle observation requires an explicit request");
        config.snapshotEffects=1;
        Latch();
        Check(particleActive && !Now().effects && Now().Bits()==15u,"partial does not set full effects capability");
        config.pictureThread=1;
        Latch();
        Check(!particleActive && !Now().effects,"a rejected thread request cannot arm partial effects");
        config.pictureThread=0;config.snapshotRounds=0;
        Latch();
        Check(!particleActive,"a missing round request cannot arm partial effects");
        config.snapshotRounds=1;config.snapshotEffects=0;
        Latch();
        Check(!particleActive,"disarm without another mode transition");
        config.snapshotProbe=1;
        Latch();
        Check(!Now().rounds && roundResets,"probe withdraws the private draw stage");
        config.snapshotRounds=0;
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
        TestUnavailable();
        state=Shadow::kBroken;
        Check(!slots.window(&systemObject) && !Now().Bits(),"permanent stop after binding failure");
    }
    Refuse("already stopped");Refuse("again");
    Latch();
    Check(errors==1 && !Installed() && !Now().Bits() && !Install(),"only first rejection recorded, never rearmed");
    std::printf("picture install: %u checks, %u failures\n",checks,failed);
    return failed ? 1 : 0;
}
