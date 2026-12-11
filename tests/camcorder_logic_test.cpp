// The camcorder's pure part (src/camcorder_logic.h), offline: the modes' keys, the free flight in the camera's frame,
// follow mode's world offset and orientation, the picture-in-picture's rectangle in even pixels, the recording's pacing
// and bit rate. Not the game: whether the view, the hold and the picture-in-picture show as meant is for the game.
#include "camcorder_logic.h"
#include <cmath>
#include <cstdio>

namespace {
int failures=0,checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){++failures;std::printf("FAIL %s\n",what);}
}
bool Near(float a,float b,float eps=1e-4f) { return std::fabs(a-b)<=eps; }
}  // namespace

int main() {
    using namespace camcorder;
    // Keys: off -> free -> fixed -> free; follow -> fixed; any -> follow.
    Check(OnCameraKey(Mode::off)==Mode::free,"camera key: off -> free");
    Check(OnCameraKey(Mode::free)==Mode::fixed,"camera key: free -> fixed");
    Check(OnCameraKey(Mode::fixed)==Mode::free,"camera key: fixed -> free");
    Check(OnCameraKey(Mode::follow)==Mode::free,"camera key: follow -> free");
    Check(OnFollowKey(Mode::off)==Mode::follow && OnFollowKey(Mode::free)==Mode::follow && OnFollowKey(Mode::fixed)==Mode::follow,
          "follow key: -> follow");
    Check(OnFollowKey(Mode::follow)==Mode::fixed,"follow key: follow -> fixed");
    Check(HoldsSoldier(Mode::free) && !HoldsSoldier(Mode::fixed) && !HoldsSoldier(Mode::follow) && !HoldsSoldier(Mode::off),
          "only free flight holds the soldier");

    // The pose from a forward and back.
    Pose p{};
    const float eye[3]={1.0f,2.0f,3.0f};
    const float fwdZ[3]={0.0f,0.0f,5.0f};
    Check(PoseFrom(eye,fwdZ,&p) && Near(p.yaw,0.0f) && Near(p.pitch,0.0f) && p.eye[1]==2.0f,"pose along +z: yaw 0, pitch 0");
    const float fwdX[3]={1.0f,1.0f,0.0f};
    Check(PoseFrom(eye,fwdX,&p) && Near(p.yaw,kPi*0.5f) && Near(p.pitch,kPi*0.25f),"pose along +x, 45 degrees up");
    const float up[3]={0.0f,1.0f,0.0f};
    Check(PoseFrom(eye,up,&p) && Near(p.pitch,kMaxPitch),"straight up: the pitch clamped short of it");
    const float none[3]={0.0f,0.0f,0.0f};
    Check(!PoseFrom(eye,none,&p),"no direction: no pose");
    float look[3];
    Pose q{{0.0f,0.0f,0.0f},0.0f,0.0f};
    LookPoint(q,look);
    Check(Near(look[2],kLookAhead) && Near(look[0],0.0f),"the look point ahead of the eye");

    // Free flight: forward along the level heading at the speed, Shift faster, up along the world's up.
    Pose f{{0.0f,10.0f,0.0f},kPi*0.5f,0.8f};   // heading +x, looking up
    Move m{};m.forward=1.0f;
    Fly(f,m,10.0f,0.5f);
    Check(Near(f.eye[0],5.0f) && Near(f.eye[1],10.0f) && Near(f.eye[2],0.0f,1e-3f),"forward: along the level heading, height kept");
    Move r{};r.right=1.0f;
    Pose g{{0.0f,0.0f,0.0f},0.0f,0.0f};   // heading +z: right is -x
    Fly(g,r,10.0f,1.0f);
    Check(Near(g.eye[0],-10.0f) && Near(g.eye[2],0.0f),"right of +z is -x (the game's heading)");
    Move u{};u.up=1.0f;u.fast=true;
    Pose h{{0.0f,0.0f,0.0f},0.0f,0.0f};
    Fly(h,u,10.0f,1.0f);
    Check(Near(h.eye[1],10.0f*kFastFactor),"up, fast: the world's up at kFastFactor times");
    Pose still=h;
    Fly(h,u,10.0f,0.0f);
    Check(h.eye[1]==still.eye[1],"no time: no move");
    // The mouse: right / down turn right / down.
    Move t{};
    MouseTurn(100.0f,50.0f,1.0f,&t);
    Pose k{{0.0f,0.0f,0.0f},0.0f,0.0f};
    Turn(&k.yaw,&k.pitch,t,0.016f);
    Check(Near(k.yaw,-0.3f) && Near(k.pitch,-0.15f),"the mouse's right / down: yaw and pitch down");
    Move big{};big.pitchRad=10.0f;big.yawRad=4.0f;
    Turn(&k.yaw,&k.pitch,big,0.0f);
    Check(Near(k.pitch,kMaxPitch) && k.yaw<=kPi && k.yaw>=-kPi,"the pitch clamped, the yaw wrapped");
    Move rate{};rate.yawRate=1.0f;
    float yaw=0.0f,pitch=0.0f;
    Turn(&yaw,&pitch,rate,0.5f);
    Check(Near(yaw,kPadTurn*0.5f),"a full stick turns kPadTurn rad/s");

    // Follow: a world offset and orientation kept as the player moves; the step moves the offset.
    Pose cam{{10.0f,5.0f,0.0f},1.0f,-0.2f};
    const float player[3]={0.0f,0.0f,0.0f};
    Follow fo=FollowFrom(cam,player);
    const float moved[3]={100.0f,0.0f,-50.0f};
    Pose fp=FollowPose(fo,moved);
    Check(Near(fp.eye[0],110.0f) && Near(fp.eye[1],5.0f) && Near(fp.eye[2],-50.0f) && fp.yaw==1.0f && fp.pitch==-0.2f,
          "follow: the offset and orientation kept as the player moves");
    Move fm{};fm.forward=1.0f;
    Follow fs{{0.0f,0.0f,0.0f},0.0f,0.0f};
    FollowStep(fs,fm,2.0f,1.0f);
    Check(Near(fs.offset[2],2.0f),"follow's step moves the offset along its heading");
    Follow behind=FollowBehind(0.0f);
    Check(Near(behind.offset[2],-kFollowBack) && Near(behind.offset[1],kFollowUp) && behind.pitch<0.0f && behind.yaw==0.0f,
          "behind the player's heading, over it, looking down along it");

    // The picture-in-picture: its size clamped, its place inside the view, its pixels even and inside.
    Check(ShowInset(Mode::fixed,true,false) && ShowInset(Mode::follow,true,false),"fixed and follow own the inset");
    Check(!ShowInset(Mode::free,true,false) && !ShowInset(Mode::off,true,false),"free and off never reserve the inset");
    Check(!ShowInset(Mode::fixed,true,true) && !ShowInset(Mode::follow,true,true) && !ShowInset(Mode::fixed,false,false),
          "vehicle free look, the map or the user's toggle releases the inset");
    Share s=PipShare(0.28f,1.0f,0.35f);
    Check(Near(s.w,0.28f) && Near(s.h,0.28f) && Near(s.x,0.72f) && Near(s.y,0.72f*0.35f),"the default share: right, under the radar");
    Check(Near(PipShare(2.0f,0.0f,0.0f).w,0.5f) && Near(PipShare(0.0f,0.0f,0.0f).w,0.1f),"its size clamped to 0.1..0.5");
    int rc[4];
    Check(PixelRect(s,1920,1080,rc) && rc[2]%2==0 && rc[3]%2==0 && rc[0]+rc[2]<=1920 && rc[1]+rc[3]<=1080,
          "in pixels: even sides, inside the screen");
    Check(rc[2]==538 && rc[3]==302,"0.28 of 1920 x 1080: 538 x 302 (the screen's aspect)");
    Check(PixelRect(kWhole,1921,1081,rc) && rc[0]==0 && rc[1]==0 && rc[2]==1920 && rc[3]==1080,"the whole odd screen: even sides");
    Check(PixelRect(Share{0.9f,0.9f,0.5f,0.5f},100,100,rc) && rc[0]==50 && rc[1]==50,"a share past the edge: moved inside");
    Check(!PixelRect(kWhole,1,1,rc) && !PixelRect(Share{0,0,0.001f,0.001f},100,100,rc),"nothing left: none");

    // Pacing: a frame at most every period, a slow frame not bunching the next ones.
    std::int64_t next=0;
    Check(FrameDue(0,&next,10) && next==10,"the first frame at once");
    Check(!FrameDue(5,&next,10),"before the period: none");
    Check(FrameDue(12,&next,10) && next==20,"on time: the next a period on");
    Check(FrameDue(55,&next,10) && next==65,"late: the next a period after now, the missed ones dropped");
    Check(!FrameDue(100,&next,0),"no period: none");

    // The bit rate: 0.12 bit a pixel within 2..80 Mbit/s.
    Check(BitRate(1920,1080,30)==static_cast<std::uint32_t>(1920.0*1080.0*30.0*0.12),"1080p30: 0.12 bit a pixel");
    Check(BitRate(100,100,10)==2000000u && BitRate(7680,4320,60)==80000000u,"clamped to 2..80 Mbit/s");

    std::printf("camcorder logic: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
