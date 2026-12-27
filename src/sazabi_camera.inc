// The Sazabi's own camera and its aim (sazabi.cpp includes this inside its anonymous namespace, after sazabi_arms.inc).
// Riding, the stock camera follows the seat's MAB locators: fixed on the model, it neither pitches with the aim nor puts
// the aim anywhere in particular (the user, 2026-10-07: 「视角不对」, the HUD should have its reticle in the middle). So
// the plugin places the camera itself, through turretcam.cpp's look-at hook (LookHook -> SazabiCamera): a third-person
// rig over the mech's right shoulder, turning with its heading and pitching with its aim, and the screen's centre is
// the aim: every weapon fires at what the centre's ray meets (Aim). One ray, ViewRay, for both: the hook places the eye
// on it each time the game fetches the camera, the game thread aims along it each frame. Both place it off the model's
// origin (the soles), each where it is in its own context. In first person the raw monoeye position replaces the
// shoulder boom; its rotation is the same authoritative aim, not the head's decorative animation.
// The contexts (measured 2026-10-07): on the game thread the vehicle's
// position and matrix are the collision box's centre (y 14.0 standing) and the model's origin is sz_root's world;
// when the camera is fetched the engine has turned the vehicle's matrix (and its position field) into the model's
// origin (y 1.2: the box's centre less heli_rigid_body[0], as the frames log found `mdl`). A camera
// placed off the field in the hook with an offset measured on the game thread sat 12.8 m too low.
// Shoulder rig. Height is measured from the soles, not the physics centre.
// Length and shoulder separation ease separately from obstruction recovery.
constexpr float kViewUp=13.3f,kViewBack=54.0f,kViewSide=8.1f,kViewFloor=3.0f;
constexpr float kViewMargin=1.6f,kViewOut=4.2f;
constexpr ULONGLONG kViewFresh=250;   // ms: a published view older than this is no longer the Sazabi's (the stock camera)
constexpr ULONGLONG kCentredMs=200;   // ms: the hook placed the camera this recently: the HUD's reticle is the centre

// What the hook needs to place the camera, published by the game thread (another thread fetches the camera).
struct View {
    const unsigned char* vehicle=nullptr;
    const unsigned char* seat=nullptr;
    ObjRef vehicleRef{},riderRef{};   // the exact vehicle, seat and local pilot that published this aim
    bool cockpit=false;
    float eyeOffset[3]{};        // raw cockpit eye minus the game-thread root origin, in world axes
    float yaw=0.0f,pitch=0.0f;   // the mech's heading, the aim's pitch (rad; forward = (sin yaw, 0, cos yaw))
    float rise=kViewUp,side=kViewSide,back=kViewBack;   // the boom as the map leaves it (Boom)
    float floor=-1e9f;           // the lowest the eye may be (world y: kViewFloor over the ground under the eye)
    ULONGLONG ms=0;
};
SRWLOCK viewLock=SRWLOCK_INIT;
View views[kMaxMechs]{};
ULONGLONG placedMs[kMaxMechs]{};   // each local pilot's own last camera placement, under viewLock

int ViewSlot(const Mech& m) noexcept {
    for(int i=0;i<kMaxMechs;++i)if(&m==&mechs[i])return i;
    return -1;
}
// Validate the published identity before touching either reused object or its seat array.
bool ViewLive(const View& w) noexcept {
    const auto human=static_cast<const unsigned char*>(w.riderRef.obj);
    if(!w.vehicle || !w.seat || !human || !w.vehicleRef.ctrl || !w.riderRef.ctrl)return false;
    const ULONGLONG now=GameMs();
    if(now<w.ms || now-w.ms>kViewFresh || !Readable(w.vehicleRef.ctrl,12) || !Readable(w.riderRef.ctrl,12) ||
       At<std::int32_t>(w.vehicleRef.ctrl,8)<=0 || At<std::int32_t>(w.riderRef.ctrl,8)<=0 ||
       !Readable(w.vehicle,kSeatCount+8) || !Readable(human,kDead+1) || !Readable(human,0x1550) ||
       !w.vehicleRef.Is(w.vehicle) || !w.riderRef.Is(human) || w.vehicle[kDead] || human[kDead] ||
       (w.vehicle[0x18]&4) || (human[0x18]&4) || HumanOnFoot(human) || At<const void*>(human,0x1548)!=w.vehicle ||
       SeatCount(w.vehicle)==0 || SeatAt(const_cast<unsigned char*>(w.vehicle),0)!=w.seat ||
       !Readable(w.seat,kSeatStride) || At<const void*>(w.seat,kSeatRider)!=human ||
       At<const void*>(w.seat,edf::kSeatRiderCtrl)!=w.riderRef.ctrl || SeatRider(w.seat)!=Rider::player)return false;
    return std::isfinite(w.yaw+w.pitch) && Readable(w.vehicle+kMatrix,64);
}
bool ReadView(const unsigned char* vehicle,const unsigned char* seat,View* out) noexcept {
    AcquireSRWLockShared(&viewLock);
    bool found=false;
    for(const auto& w:views)if((!vehicle || w.vehicle==vehicle) && (!seat || w.seat==seat)) {
        if(w.vehicle){*out=w;found=true;break;}
    }
    ReleaseSRWLockShared(&viewLock);
    return found && ViewLive(*out);
}
void PlacedView(const View& w,ULONGLONG now) noexcept {
    AcquireSRWLockExclusive(&viewLock);
    for(int i=0;i<kMaxMechs;++i)if(views[i].vehicle==w.vehicle && views[i].vehicleRef.ctrl==w.vehicleRef.ctrl &&
        views[i].seat==w.seat && views[i].riderRef.obj==w.riderRef.obj && views[i].riderRef.ctrl==w.riderRef.ctrl) {
        placedMs[i]=now;break;
    }
    ReleaseSRWLockExclusive(&viewLock);
}
bool ViewCentred(const Mech& m) noexcept {
    const int slot=ViewSlot(m);
    if(slot<0)return false;
    AcquireSRWLockShared(&viewLock);
    const View w=views[slot];const ULONGLONG placed=placedMs[slot];
    ReleaseSRWLockShared(&viewLock);
    const ULONGLONG now=GameMs();
    return !VehicleLookActive(m.vehicle) && w.vehicle==m.vehicle && w.vehicleRef.ctrl==m.ref.ctrl && placed && now>=placed && now-placed<=kCentredMs && ViewLive(w);
}

// The model's origin as the camera hook sees it: the vehicle's matrix's position then (see the top).
const float* Where(const unsigned char* v) noexcept { return reinterpret_cast<const float*>(v+kMatrix)+12; }

// The camera's eye and its centre ray's unit direction for `w` with the model's origin (its soles) at `origin`.
void ViewRay(const View& w,const float* origin,float* eye,float* dir) noexcept {
    const auto aimed=fpview::HeadingFrame(w.yaw,w.pitch,origin);
    std::memcpy(dir,aimed.m+8,12);
    if(w.cockpit) {
        for(int k=0;k<3;++k)eye[k]=origin[k]+w.eyeOffset[k];
        return;
    }
    const float right[3]={-std::cos(w.yaw),0.0f,std::sin(w.yaw)};
    for(int k=0;k<3;++k)eye[k]=origin[k]+(k==1 ? w.rise : 0.0f)-dir[k]*w.back+right[k]*w.side;
    eye[1]=std::fmax(eye[1],w.floor);
}

// The stock collision solver works from look back towards eye. A point
// 100 m down the shot ray can lie under the floor and push the eye underground.
// Keep it on the same ray at the shoulder, even during a steep dive.
void CameraLook(const View& w,const float* eye,const float* dir,float* look) noexcept {
    const float length=w.cockpit ? 2.0f : std::fmax(0.25f,w.back);
    for(int k=0;k<3;++k)look[k]=eye[k]+dir[k]*length;
}

// Evaluate on the game thread. A second evaluation with dt=0 only retracts
// after a steering correction, never advancing the camera twice in one tick.
void Boom(Mech& m,float dt) noexcept {
    if(!m.rootOk)return;
    const float* o=m.root+12;
    const float yaw=m.heading-m.steeringLag,pitch=m.aimPitch,cp=std::cos(pitch);
    const float dir[3]={std::sin(yaw)*cp,std::sin(pitch),std::cos(yaw)*cp};
    const float right[3]={-std::cos(yaw),0,std::sin(yaw)};
    if(m.boomLength<=0 || m.viewBack<0) {
        m.viewBack=m.boomLength=kViewBack;m.viewSide=m.shoulder=kViewSide;
        m.pivotY=o[1];m.verticalLag=0;
    }
    const float travel=Clamp(std::hypot(m.fl.vel[0],m.fl.vel[2])/60.0f,0,1);
    const bool close=m.arms.swing>=0 || (m.anim.axeOut && m.anim.held<0.38f);
    if(dt>0) {
        const float desired=kViewBack+(close ? 4.0f : 6.5f*travel)+(m.fl.air ? 2.0f : 0);
        sazabi::Follow(m.boomLength,m.boomVelocity,desired,6.5f,dt);
        sazabi::Follow(m.shoulder,m.shoulderVelocity,close ? 12.6f : kViewSide,7.0f,dt);
        if(std::fabs(o[1]-m.pivotY)>9){m.pivotY=o[1];m.verticalLag=0;}
        sazabi::Follow(m.pivotY,m.verticalLag,o[1],m.fl.air ? 16.0f : 10.0f,dt);
    }
    const float rise=kViewUp+Clamp(m.pivotY-o[1],-1.6f,1.6f);
    const float pivot[3]={o[0],o[1]+rise,o[2]};
    float hit[3],to[3],from[3];
    const float recover=1-std::exp(-kViewOut*dt);
    auto limit=[&](float current,float desired,float wall){
        const float room=wall>=0 ? std::fmax(0.0f,wall-kViewMargin) : desired;
        const float maxDist=std::fmin(room,desired);
        return current>=maxDist ? maxDist : current+(maxDist-current)*recover;
    };
    for(int k=0;k<3;++k)to[k]=pivot[k]+right[k]*m.shoulder;
    m.viewSide=limit(m.viewSide,m.shoulder,MapRay(pivot,to,hit));
    // Probe the centre and the two sides of the camera's near plane.
    float wall=-1;
    for(float offset:{-0.7f,0.7f,0.0f}) {
        for(int k=0;k<3;++k) {
            from[k]=pivot[k]+right[k]*(m.viewSide+offset);
            to[k]=from[k]-dir[k]*m.boomLength;
        }
        const float d=MapRay(from,to,hit);
        if(d>=0 && (wall<0 || d<wall))wall=d;
    }
    m.viewBack=limit(m.viewBack,m.boomLength,wall);
    for(int k=0;k<3;++k)to[k]=from[k]-dir[k]*m.viewBack;
    const float ground=GroundClearance(to);
    m.viewFloor=(ground==kNoGround ? o[1]-(m.fl.air && m.feetClear!=kNoGround ? m.feetClear : 0) : to[1]-ground)+kViewFloor;
}

// The view of `m` now: its authoritative heading/pitch and either the raw cockpit eye or the third-person boom.
View ViewOf(const Mech& m) noexcept {
    View w;
    w.yaw=m.heading;w.pitch=m.aimPitch;
    if(!m.rootOk)return w;
    // Read the actual rider's raw marker, never a final camera matrix (which may be a map, optic, or another view).
    if(!m.npc && m.vehicle && FirstPersonVehicleView(m.vehicle,0) && SeatCount(m.vehicle)>0) {
        auto human=At<unsigned char*>(SeatAt(m.vehicle,0),kSeatRider);
        float eye[3];RideView ride{};
        if(human && VehicleEye(human,eye,&ride) && ride.vehicle==m.vehicle && ride.seat==0) {
            w.cockpit=true;
            for(int k=0;k<3;++k)w.eyeOffset[k]=eye[k]-m.root[12+k];
            return w;
        }
    }
    w.yaw=m.heading-m.steeringLag;
    if(m.boomLength>0)w.rise=kViewUp+Clamp(m.pivotY-m.root[13],-1.6f,1.6f);
    if(m.viewBack>=0.0f){w.back=m.viewBack;w.side=m.viewSide;w.floor=m.viewFloor;}
    else w.floor=m.root[13]-(m.fl.air && m.feetClear!=kNoGround ? m.feetClear : 0.0f)+kViewFloor;
    return w;
}

void PublishView(const Mech& m,unsigned char* v) noexcept {
    const int slot=ViewSlot(m);
    if(slot<0 || SeatCount(v)==0)return;
    View w=ViewOf(m);
    // A small compression along the same ray preserves the horizon and reticle.
    if(!w.cockpit && m.arms.hitStop>0) {
        const int kind=m.arms.heavy ? 3 : m.arms.combo;
        w.back*=1-0.014f*sazabi::Smooth(m.arms.hitStop/kCutPause[kind]);
    }
    w.vehicle=v;w.seat=SeatAt(v,0);w.ms=GameMs();w.vehicleRef=m.ref;
    w.riderRef=ObjRef::Of(At<const void*>(w.seat,kSeatRider));
    AcquireSRWLockExclusive(&viewLock);
    const View& old=views[slot];
    if(old.vehicleRef.obj!=w.vehicleRef.obj || old.vehicleRef.ctrl!=w.vehicleRef.ctrl || old.seat!=w.seat ||
       old.riderRef.obj!=w.riderRef.obj || old.riderRef.ctrl!=w.riderRef.ctrl)placedMs[slot]=0;
    views[slot]=w;
    ReleaseSRWLockExclusive(&viewLock);
}
void DropView(const unsigned char* vehicle) noexcept {
    AcquireSRWLockExclusive(&viewLock);
    for(int i=0;i<kMaxMechs;++i)if(!vehicle || views[i].vehicle==vehicle){views[i]=View{};placedMs[i]=0;}
    ReleaseSRWLockExclusive(&viewLock);
}

// The aim assist and the lock-on (sazabi_assist.h), the player's only.
//  - The lock-on (Sekiro's; ini SazabiLockKey / SazabiLockButton, the mouse's middle button / R3): pressed, the enemy
//    nearest the reticle within kLockCone, seen from the eye, is held; the camera (the heading and the aim's pitch) is
//    pulled hard onto it each frame, on the mouse as on a pad, the mech facing it. While locked the stick's and the
//    mouse's turn no longer turn the view: a flick (kFlick of turn, fading kFlickFade a second) switches to the next
//    enemy that way (Switch). It lets go pressed again, its enemy dead or past kLockLetGo x SazabiAssistRange, or out
//    of sight kLockHiddenSec on end. LockInput runs before the stick turns the view (it takes the stick), Assist after.
//  - The soft assist (ini SazabiAimAssist ...): not locked, the enemies' lock points within the cone the held one keeps
//    (SazabiAssistCone x kAssistKeep) are gathered, the one picked must be seen from the eye (no terrain or building
//    between: MapRay; those hidden are passed over for the next, at most kAssistRays tried). On a pad (or the mouse with
//    SazabiAssistMousePull) the view is eased toward it (a shooter's pad assist: on the mouse it would fight the hand).
//  Either way the point is the aim (Aim): every weapon fires at it, and the HUD marks it.
constexpr float kAssistKeep=1.6f;     // the held enemy kept this many times the cone
constexpr float kAssistMostPull=1.5f; // rad/s: the soft pull's fastest
constexpr int kAssistRays=4;
constexpr float kLockCone=25.0f*sazabi::kDeg,kLockLetGo=1.25f,kLockHiddenSec=1.5f;
constexpr float kLockPull=6.0f,kLockMostPull=1.5f;   // 1/s, rad/s: the lock's pull
constexpr float kFlick=12.0f*sazabi::kDeg,kFlickFade=4.0f,kFlickCool=0.35f;
constexpr float kSwitchMost=80.0f*sazabi::kDeg;      // the next enemy within this of the view's heading
struct AssistSeen : sazabi::assist::Candidates<kMostTargets> {
    float eye[3],dir[3],cone,keep,range;
    const void* held=nullptr;
    const float* switchFrom=nullptr;
    float switchYaw=0.0f,switchTurn=0.0f;
};
void SeeAssist(void* ctx,const void* obj,const float* at) {
    AssistSeen* const s=static_cast<AssistSeen*>(ctx);
    if(!at || !std::isfinite(at[0]+at[1]+at[2]))return;
    const sazabi::assist::Point point{obj,{at[0],at[1],at[2]}};
    if(s->switchFrom) {
        if(sazabi::assist::Switch(s->eye,s->switchYaw,s->switchFrom,&point,1,s->held,s->switchTurn,s->range,kSwitchMost)<0)return;
        const float fromYaw=std::atan2(s->switchFrom[0]-s->eye[0],s->switchFrom[2]-s->eye[2]);
        const float targetYaw=std::atan2(at[0]-s->eye[0],at[2]-s->eye[2]);
        s->Insert(point,std::fabs(sazabi::assist::WrapPi(targetYaw-fromYaw)),nullptr);
    } else s->Add(point,s->eye,s->dir,s->cone,s->keep,s->range,s->held);
}
// The enemies' lock points within `cone` of the centre's ray and `range` of the eye (the view as it is now).
void Gather(const Mech& m,const unsigned char* v,float cone,float range,AssistSeen* s,const void* held=nullptr,float keep=-1.0f) noexcept {
    s->n=0;s->cone=cone;s->keep=keep<0.0f ? cone : keep;s->range=range;s->held=held;
    ViewRay(ViewOf(m),m.root+12,s->eye,s->dir);
    VisitEnemies(v,SeeAssist,s);
}
bool SeenFrom(const float* eye,const float* at) noexcept {
    float hit[3];
    const float wall=MapRay(eye,at,hit);
    const float d[3]={at[0]-eye[0],at[1]-eye[1],at[2]-eye[2]};
    return sazabi::assist::Visible(Len(d),wall);
}
// Pick's point among those seen from the eye (the hidden passed over), or -1.
int PickSeen(AssistSeen& s,float cone,float keep,const void* held) noexcept {
    for(int tries=0;tries<kAssistRays && s.n>0;++tries) {
        const int i=sazabi::assist::Pick(s.eye,s.dir,s.pts,s.n,cone,keep,s.range,held);
        if(i<0)return -1;
        if(SeenFrom(s.eye,s.pts[i].at) || ExposedPart(s.eye,s.pts[i].obj,s.pts[i].at))return i;
        s.pts[i]=s.pts[--s.n];
    }
    return -1;
}
// The heading and the aim's pitch eased onto `at` (sazabi_assist.h Solve / Pull).
void PullOnto(Mech& m,const float* at,float gain,float most,float dt) noexcept {
    namespace as=sazabi::assist;
    const View base=ViewOf(m);
    const float dx=at[0]-m.root[12],dz=at[2]-m.root[14],flat=std::hypot(dx,dz);
    float wantYaw=m.heading,wantPitch=m.aimPitch;
    if(!base.cockpit && flat<48.0f) {
        // A point nearer than the shoulder offset cannot be centred by
        // orbiting. Track with the weapon; frame it beneath the horizon.
        const float bearing=std::atan2(dx,dz);
        const float offset=std::asin(Clamp(base.side/std::fmax(flat,1.0f),0,0.8f));
        const float weight=sazabi::Smooth((flat-5.0f)/13.0f);
        const float parallax=sazabi::Smooth((flat-18.0f)/30.0f);
        wantYaw=m.heading+weight*as::WrapPi(bearing+offset*parallax-m.heading);
        const float targetY=at[1]-m.root[13]-base.rise;
        const float angle=std::atan2(targetY,std::sqrt(std::fmax(1.0f,flat*flat-base.side*base.side)));
        wantPitch=Clamp(angle,-0.21f,0.23f)*(1-parallax)+angle*parallax;
        most*=0.55f+0.45f*parallax;
    } else {
        as::Solve(at,m.heading,m.aimPitch,[&](float yaw,float pitch,float* eye) noexcept {
            View w=base;w.yaw=yaw;w.pitch=pitch;
            float dir[3];ViewRay(w,m.root+12,eye,dir);
        },&wantYaw,&wantPitch);
    }
    m.heading=as::WrapPi(m.heading+as::Pull(m.heading,wantYaw,gain,most,dt));
    m.aimPitch=Clamp(m.aimPitch+as::Pull(m.aimPitch,Clamp(wantPitch,-kAimMost,kAimMost),gain,most,dt),-kAimMost,kAimMost);
}
bool LiveLockTarget(const ObjRef& ref) noexcept {
    // The held weak keeps this control readable after the enemy dies.
    return objref::Alive(ref);
}
void LetGo(Arms& a,const unsigned char* v,const char* why) noexcept {
    if(a.lockOn)Log("SAZABI v=%p lock-on let go: %s",v,why);
    AssignLockTarget(a,{});a.lockOn=false;a.flick=0.0f;a.lockHidden=0.0f;
}

// Before the stick turns the view: the lock key, and while locked the stick's turn taken (a flick switches).
void LockInput(Mech& m,unsigned char* v,Controls& c,float dt) noexcept {
    Arms& a=m.arms;
    const bool key=Pressed(SeatAt(v,0),Cfg().sazabiLockKey,Cfg().sazabiLockButton);
    const bool press=key && !a.lockKeyHeld;
    a.lockKeyHeld=key;
    if(!m.rootOk){LetGo(a,v,"no frame");return;}
    // Validate before a flick consumes the player's input or can transfer the old lock to another enemy.
    if(a.lockOn && !LiveLockTarget(a.lockOnTarget)){LetGo(a,v,"target identity expired");return;}
    const float range=Cfg().sazabiAssistRange;
    if(press && a.lockOn){LetGo(a,v,"released");return;}
    if(press) {
        AssistSeen s{};
        Gather(m,v,kLockCone,range,&s);
        const int i=PickSeen(s,kLockCone,kLockCone,nullptr);
        if(i<0){Log("SAZABI v=%p lock-on: no enemy within %.0f deg of the reticle",v,kLockCone/sazabi::kDeg);return;}
        const ObjRef target=ObjRef::Of(s.pts[i].obj);
        if(!LiveLockTarget(target)){LetGo(a,v,"target expired on acquisition");return;}
        AssignLockTarget(a,target);
        a.lockOn=true;a.lockHidden=0.0f;a.flick=0.0f;a.flickCool=kFlickCool;
        Log("SAZABI v=%p lock-on: enemy %p",v,a.lockOnTarget.obj);
    }
    if(!a.lockOn)return;
    a.flick=a.flick*std::exp(-kFlickFade*dt)+c.turn*dt;
    a.flickCool=std::fmax(0.0f,a.flickCool-dt);
    c.turn=0.0f;c.pitch=0.0f;   // the view is the lock's
    if(std::fabs(a.flick)<kFlick || a.flickCool>0.0f || !a.hasAssist)return;
    AssistSeen s{};
    s.switchFrom=a.assist;s.switchYaw=m.heading;s.switchTurn=a.flick;
    Gather(m,v,sazabi::kPi,range,&s,a.lockOnTarget.obj);
    for(int tries=0;tries<kAssistRays && s.n>0;++tries) {
        const int i=sazabi::assist::Switch(s.eye,m.heading,a.assist,s.pts,s.n,a.lockOnTarget.obj,a.flick,range,kSwitchMost);
        if(i<0)break;
        if(!SeenFrom(s.eye,s.pts[i].at)){s.pts[i]=s.pts[--s.n];continue;}
        const ObjRef next=ObjRef::Of(s.pts[i].obj);
        if(!LiveLockTarget(next)){s.pts[i]=s.pts[--s.n];continue;}
        AssignLockTarget(a,next);a.lockHidden=0.0f;
        Log("SAZABI v=%p lock-on switched %s: enemy %p",v,a.flick>0.0f ? "left" : "right",a.lockOnTarget.obj);
        break;
    }
    a.flick=0.0f;a.flickCool=kFlickCool;
}

// After the stick has turned the view: the locked enemy or the soft assist's, and the pull onto it.
void Assist(Mech& m,unsigned char* v,float dt) noexcept {
    Arms& a=m.arms;
    const void* const held=a.hasAssist ? a.assistObj : nullptr;
    a.hasAssist=false;a.assistObj=nullptr;
    if(!m.rootOk)return;
    const float range=Cfg().sazabiAssistRange;
    AssistSeen s{};
    if(a.lockOn) {
        if(!LiveLockTarget(a.lockOnTarget)){LetGo(a,v,"target identity expired");return;}
        Gather(m,v,-1.0f,range*kLockLetGo,&s,a.lockOnTarget.obj,sazabi::kPi);
        const int i=sazabi::assist::Pick(s.eye,s.dir,s.pts,s.n,-1.0f,sazabi::kPi,s.range,a.lockOnTarget.obj);   // its points alone
        if(i<0){LetGo(a,v,"its enemy is gone or out of range");return;}
        a.lockHidden=(SeenFrom(s.eye,s.pts[i].at) || ExposedPart(s.eye,s.pts[i].obj,s.pts[i].at)) ? 0.0f : a.lockHidden+dt;
        if(a.lockHidden>kLockHiddenSec){LetGo(a,v,"out of sight");return;}
        a.hasAssist=true;a.assistObj=a.lockOnTarget.obj;std::memcpy(a.assist,s.pts[i].at,12);
        if(a.swing<0 && std::fabs(m.steeringLag)<0.01f)PullOnto(m,a.assist,kLockPull,kLockMostPull,dt);
        return;
    }
    if(!Cfg().sazabiAimAssist || a.swing>=0.0f || std::fabs(m.steeringLag)>0.01f)return;
    const float cone=Cfg().sazabiAssistCone*sazabi::kDeg;
    Gather(m,v,cone,range,&s,held,cone*kAssistKeep);
    const int i=PickSeen(s,cone,cone*kAssistKeep,held);
    if(i<0)return;
    a.hasAssist=true;a.assistObj=s.pts[i].obj;std::memcpy(a.assist,s.pts[i].at,12);
    const bool pad=At<unsigned char>(SeatAt(v,0),kSeatPad)!=0;
    if(Cfg().sazabiAssistPull<=0.0f || (!pad && !Cfg().sazabiAssistMousePull))return;
    PullOnto(m,a.assist,Cfg().sazabiAssistPull,kAssistMostPull,dt);
}

// The aim this frame: the player's along the camera's centre ray (what it meets within kAimRange, else its far end);
// an NPC's from the muzzle along its heading and pitch. The rifle arm is then turned onto it (the pose's aim yaw and
// pitch from the right shoulder, sazabi_pose.h AimRifle), the cannon's beams and the HUD's reticle go to it.
void Aim(Mech& m) noexcept {
    Arms& a=m.arms;
    a.hasAim=false;a.aimHit=false;a.centred=false;
    if(!m.rootOk)return;
    float from[3],dir[3];
    if(!m.npc) {
        ViewRay(ViewOf(m),m.root+12,from,dir);   // the model's origin here: sz_root's world
        a.centred=ViewCentred(m);
    } else {
        BoneAt(m,sazabi::kMuzzle,nullptr,from);
        const float cp=std::cos(m.aimPitch);
        dir[0]=std::sin(m.heading)*cp;dir[1]=std::sin(m.aimPitch);dir[2]=std::cos(m.heading)*cp;
    }
    float stop[3],hit[3];
    for(int k=0;k<3;++k)stop[k]=from[k]+dir[k]*kAimRange;
    a.aimHit=MapRay(from,stop,hit)>=0.0f;
    std::memcpy(a.aim,a.aimHit ? hit : stop,12);
    if(!m.npc && a.hasAssist){std::memcpy(a.aim,a.assist,12);a.aimHit=true;}   // the assist's enemy (Assist)
    float muzzle[3];
    BoneAt(m,sazabi::kMuzzle,nullptr,muzzle);
    const float d[3]={a.aim[0]-muzzle[0],a.aim[1]-muzzle[1],a.aim[2]-muzzle[2]};
    a.aimRange=Len(d);
    a.hasAim=a.swing<0.0f;
    // the arm onto the aim point: its direction from the right shoulder, in sz_root's frame (x left, z ahead)
    float local[3],sh[3];
    ToRoot(m,a.aim,local);
    std::memcpy(sh,m.posed.modelPos[sazabi::kShoulderR],12);
    const float r[3]={local[0]-sh[0],local[1]-sh[1],local[2]-sh[2]};
    const float flat=std::sqrt(r[0]*r[0]+r[2]*r[2]);
    if(flat>1.0f) {
        m.pose.aimYaw=std::atan2(r[0],r[2]);
        m.pose.aimPitch=std::atan2(r[1],flat);
    }
}
