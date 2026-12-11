// The camcorder's pure part (src/camcorder.cpp; tests/camcorder_logic_test.cpp checks it offline). No game, no Windows.
// The user (2026-11-30): 「增加摄像功能，支持基础的录像、拍摄、指定摄像机之类的，摄像机在主视角有一个小窗显示 就鼠标WASD前后左右
// 空格和CTRL分别控制上下 SHIFT加速 并且设置为该模式下可以搞固定镜头 玩家可以在开摄像功能的情况下用键盘/手柄继续移动 摄像头位置不变
// 或者是跟随模式（那种跟随玩家的固定朝向的摄像头 摄像头此时由外接手柄和小键盘数字键控制）」, 「主视角带小窗这个可以关闭或者打开」.
//  - Modes: off; free (the main view is the camera, flown by mouse / WASD / Space / Ctrl / Shift, the soldier held);
//    fixed (the camera stays where free mode left it, the soldier played as usual, the camera in the picture-in-picture);
//    follow (the camera keeps a world offset from the player and its own world orientation, moved by the numpad and a
//    second pad, the soldier played as usual, the camera in the picture-in-picture).
//  - The heading convention is the game's (map_cam.h): yaw = atan2(x, z), forward (sin yaw, 0, cos yaw), the level right
//    (-cos yaw, 0, sin yaw); a larger yaw turns left. Pitch > 0 looks up.
#pragma once
#include <cmath>
#include <cstdint>

namespace camcorder {
constexpr float kPi=3.14159265f;
constexpr float kMaxPitch=1.45f;          // rad, up and down (short of straight, where the look-to has no level right)
constexpr float kMouseTurn=0.003f;        // rad a mouse unit (the game's own record, as the TV's: tvguide.cpp)
constexpr float kPadTurn=1.8f;            // rad/s at a full stick / a turn key held
constexpr float kFastFactor=4.0f;         // Shift held: this many times the speed
constexpr float kLookAhead=100.0f;        // m: the point the view looks at, ahead of the eye
constexpr float kPipFov=0.7853982f;       // the picture-in-picture's vertical field (the player camera's stock pi/4)
constexpr float kFollowBack=8.0f,kFollowUp=3.0f;   // m: follow mode's first offset with no camera to start from

enum class Mode : std::uint8_t { off,free,fixed,follow };

inline float Clamp(float v,float lo,float hi) noexcept { return v<lo ? lo : v>hi ? hi : v; }
inline float Wrap(float a) noexcept {
    while(a>kPi)a-=2.0f*kPi;
    while(a<-kPi)a+=2.0f*kPi;
    return a;
}

// Where the camera is and where it looks.
struct Pose { float eye[3]; float yaw,pitch; };

inline void Forward(float yaw,float pitch,float* f) noexcept {
    const float c=std::cos(pitch);
    f[0]=std::sin(yaw)*c;f[1]=std::sin(pitch);f[2]=std::cos(yaw)*c;
}
inline void LevelForward(float yaw,float* f) noexcept { f[0]=std::sin(yaw);f[1]=0.0f;f[2]=std::cos(yaw); }
inline void LevelRight(float yaw,float* r) noexcept { r[0]=-std::cos(yaw);r[1]=0.0f;r[2]=std::sin(yaw); }
inline void LookPoint(const Pose& p,float* look) noexcept {
    float f[3];Forward(p.yaw,p.pitch,f);
    for(int i=0;i<3;++i)look[i]=p.eye[i]+f[i]*kLookAhead;
}
// The pose looking along `forward` (any length) from `eye`; false: no direction.
inline bool PoseFrom(const float* eye,const float* forward,Pose* out) noexcept {
    const float h=std::sqrt(forward[0]*forward[0]+forward[2]*forward[2]);
    if(!std::isfinite(h) || !std::isfinite(forward[1]) || (h<1e-6f && std::fabs(forward[1])<1e-6f))return false;
    for(int i=0;i<3;++i)out->eye[i]=eye[i];
    out->yaw=h<1e-6f ? 0.0f : std::atan2(forward[0],forward[2]);
    out->pitch=Clamp(std::atan2(forward[1],h),-kMaxPitch,kMaxPitch);
    return true;
}

// One frame's input to a move: in the camera's frame. move: forward (+) / back, right (+) / left, up (+) / down, each
// -1..1; turn: yaw left (+) and pitch up (+) in rad already (mouse) plus a rate (-1..1, sticks / keys) times kPadTurn.
struct Move {
    float forward,right,up;
    float yawRad,pitchRad;     // the mouse's turn this frame
    float yawRate,pitchRate;   // -1..1: the sticks' / keys' turn
    bool fast;
};

// The mouse's delta (the game's units) as a turn: right / down turn right / down.
inline void MouseTurn(float dx,float dy,float sensitivity,Move* m) noexcept {
    m->yawRad-=dx*kMouseTurn*sensitivity;
    m->pitchRad-=dy*kMouseTurn*sensitivity;
}

// The orientation turned by `m` over `dt` seconds.
inline void Turn(float* yaw,float* pitch,const Move& m,float dt) noexcept {
    *yaw=Wrap(*yaw+m.yawRad+m.yawRate*kPadTurn*dt);
    *pitch=Clamp(*pitch+m.pitchRad+m.pitchRate*kPadTurn*dt,-kMaxPitch,kMaxPitch);
}
// The displacement `m` asks for over `dt` at `speed` m/s: forward along the view's level heading, up along the world's.
inline void Displace(float yaw,const Move& m,float speed,float dt,float* d) noexcept {
    float f[3],r[3];LevelForward(yaw,f);LevelRight(yaw,r);
    const float s=speed*(m.fast ? kFastFactor : 1.0f)*dt;
    for(int i=0;i<3;++i)d[i]=(f[i]*Clamp(m.forward,-1.0f,1.0f)+r[i]*Clamp(m.right,-1.0f,1.0f))*s;
    d[1]+=Clamp(m.up,-1.0f,1.0f)*s;
}

// Free flight: the pose turned, then moved in its new heading.
inline void Fly(Pose& p,const Move& m,float speed,float dt) noexcept {
    if(!(dt>0.0f))return;
    Turn(&p.yaw,&p.pitch,m,dt);
    float d[3];Displace(p.yaw,m,speed,dt,d);
    for(int i=0;i<3;++i)p.eye[i]+=d[i];
}

// Follow mode: a world offset from the player's position and a world orientation (the camera does not turn with the
// player: 「跟随玩家的固定朝向的摄像头」).
struct Follow { float offset[3]; float yaw,pitch; };
inline Follow FollowFrom(const Pose& p,const float* player) noexcept {
    Follow f{};
    for(int i=0;i<3;++i)f.offset[i]=p.eye[i]-player[i];
    f.yaw=p.yaw;f.pitch=p.pitch;
    return f;
}
// The first follow offset with nothing to start from: behind the player's heading `yaw`, over it, looking along it.
inline Follow FollowBehind(float yaw) noexcept {
    Follow f{};
    float fw[3];LevelForward(yaw,fw);
    f.offset[0]=-fw[0]*kFollowBack;f.offset[1]=kFollowUp;f.offset[2]=-fw[2]*kFollowBack;
    f.yaw=yaw;f.pitch=-std::atan2(kFollowUp,kFollowBack);
    return f;
}
inline void FollowStep(Follow& f,const Move& m,float speed,float dt) noexcept {
    if(!(dt>0.0f))return;
    Turn(&f.yaw,&f.pitch,m,dt);
    float d[3];Displace(f.yaw,m,speed,dt,d);
    for(int i=0;i<3;++i)f.offset[i]+=d[i];
}
inline Pose FollowPose(const Follow& f,const float* player) noexcept {
    Pose p{};
    for(int i=0;i<3;++i)p.eye[i]=player[i]+f.offset[i];
    p.yaw=f.yaw;p.pitch=f.pitch;
    return p;
}

// The camera key (ini CameraKey): off -> free; free -> fixed (the camera left where it is); fixed / follow -> free (from
// where the camera is). The follow key (CameraFollowKey): any mode but follow -> follow; follow -> fixed (left there).
// The off key (CameraOffKey): off.
inline Mode OnCameraKey(Mode m) noexcept { return m==Mode::free ? Mode::fixed : Mode::free; }
inline Mode OnFollowKey(Mode m) noexcept { return m==Mode::follow ? Mode::fixed : Mode::follow; }
// The soldier is held (no move, look, fire) only while flying free.
inline bool HoldsSoldier(Mode m) noexcept { return m==Mode::free; }

// A temporary change of view only suspends the inset. Keep the pose, mode and the Home toggle.
constexpr bool ShowInset(Mode m,bool enabled,bool otherView) noexcept {
    return enabled && !otherView && (m==Mode::fixed || m==Mode::follow);
}

// The picture-in-picture's rectangle as shares of the main view {x, y, w, h}: `size` the share of the view's width it is
// (its height keeps the view's aspect), placed at `px` / `py` across the room left (0 left / top, 1 right / bottom).
struct Share { float x,y,w,h; };
inline Share PipShare(float size,float px,float py) noexcept {
    const float w=Clamp(size,0.1f,0.5f);
    return Share{(1.0f-w)*Clamp(px,0.0f,1.0f),(1.0f-w)*Clamp(py,0.0f,1.0f),w,w};
}
// A share of a `width` x `height` area in whole pixels, its sides even (the H.264 encoder's 4:2:0 wants them even) and
// inside the area: {x, y, w, h}. False: nothing left.
inline bool PixelRect(const Share& s,int width,int height,int* r) noexcept {
    if(width<2 || height<2)return false;
    int w=static_cast<int>(s.w*static_cast<float>(width)+0.5f)&~1;
    int h=static_cast<int>(s.h*static_cast<float>(height)+0.5f)&~1;
    w=w>(width&~1) ? (width&~1) : w;h=h>(height&~1) ? (height&~1) : h;
    if(w<2 || h<2)return false;
    int x=static_cast<int>(s.x*static_cast<float>(width)+0.5f),y=static_cast<int>(s.y*static_cast<float>(height)+0.5f);
    x=x<0 ? 0 : (x+w>width ? width-w : x);
    y=y<0 ? 0 : (y+h>height ? height-h : y);
    r[0]=x;r[1]=y;r[2]=w;r[3]=h;
    return true;
}
constexpr Share kWhole{0.0f,0.0f,1.0f,1.0f};

// Recording's pacing: a frame is taken when its time `now` reached `next` (ticks); the next one a period on, not before
// now (a slow frame drops the frames it missed instead of bunching them).
inline bool FrameDue(std::int64_t now,std::int64_t* next,std::int64_t period) noexcept {
    if(period<=0 || now<*next)return false;
    *next+=period;
    if(*next<=now)*next=now+period;
    return true;
}
// The H.264 average bit rate for a w x h picture at fps: 0.12 bit a pixel, 2..80 Mbit/s.
inline std::uint32_t BitRate(int w,int h,int fps) noexcept {
    const double bits=static_cast<double>(w)*static_cast<double>(h)*static_cast<double>(fps)*0.12;
    return static_cast<std::uint32_t>(bits<2e6 ? 2e6 : bits>8e7 ? 8e7 : bits);
}
}  // namespace camcorder
