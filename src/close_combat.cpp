#include "close_combat.h"
#include "close_combat_net.h"
#include "object_net_transport.h"
#include "plugin_net.h"
#include "origin_shift.h"
#include "netprobe.h"
#include "barga_aim.h"
#include "body506.h"
#include "config.h"
#include "edf/input_source.h"
#include "edf_layout.h"
#include "gpufx/gpufx_shapes.h"
#include "heli.h"
#include "map.h"
#include "melee_contact.h"
#include "memory.h"
#include "nix.h"
#include "native_bone_range.h"
#include "edf/weapon.h"
#include "layout.h"
#include "online_authority.h"
#include "plugin_log.h"
#include "scene.h"
#include <cstring>

namespace crew {
bool BargaLimbLive(const unsigned char*,int) noexcept;
const bargaaim::Attack* BargaActiveAttack(const unsigned char*) noexcept;
namespace closecombat {
namespace {
struct Scan {
    V origin;float yaw,range,height,cone;const void* only;
    struct Entry {const void* obj;V p;float score;};
    Entry e[12]{};int n=0;
};
void Candidate(void* ctx,const void* obj,const float* at) {
    auto& s=*static_cast<Scan*>(ctx);
    if(!obj || !at || (s.only && s.only!=obj))return;
    const V p=Read(at);
    const float score=Score(p-s.origin,s.yaw,s.range,s.height,s.cone);
    if(score<0)return;
    int i=s.n;
    if(i==12 && s.e[11].score<=score)return;
    if(i==12)--i;else ++s.n;
    while(i>0 && s.e[i-1].score>score){s.e[i]=s.e[i-1];--i;}
    s.e[i]={obj,p,score};
}
bool Clear(V a,V b) noexcept {
    float from[3],to[3],wall[3];Store(a,from);Store(b,to);
    const float dist=Length(b-a);
    if(dist<0.02f)return true;
    const float hit=MapFixedRay(from,to,wall);
    return hit<0 || hit>=dist-0.02f;
}
}
Aim Pick(const unsigned char* owner,V origin,float yaw,float range,float high,float cone,const void* only) noexcept {
    Scan scan{origin,yaw,range,high,cone,only};
    VisitEnemiesOf(At<std::int32_t>(owner,kTeam),Candidate,&scan);
    for(int i=0;i<scan.n;++i) {
        const auto& e=scan.e[i];
        if(e.obj==owner || !objref::Alive(ObjRef::Of(e.obj)))continue;
        float from[3],to[3];Store(origin,from);Store(e.p,to);
        const auto surface=MeleeRay(from,to);
        const V p=surface.owner==e.obj ? Read(surface.point) : e.p;
        if(Clear(origin,p))return {ObjRef::Of(e.obj),p};
    }
    return {};
}
void Impact(V at,V dir,bool heavy) noexcept {
    float p[3],d[3];Store(at,p);Store(dir,d);
    MeleeSparks(p,d,heavy);
    gpufx::shapes::GlowSphere g;
    std::memcpy(g.center,p,12);g.env={0.12f,0,0.12f};
    g.radius=heavy ? 3.6f : 1.5f;g.intensity=2.4f;g.hardness=0.15f;
    gpufx::shapes::Spawn(g);
}
namespace {
constexpr unsigned barga=0x17D98C8,nix=0x17DD440,begaruta=0x17DA960;
constexpr int throttle=0x2C4,steer=0x2C0,rightX=0x2D0;
unsigned Kind(const unsigned char* v) {
    const auto vt=At<const unsigned char*>(v,0);
    if(vt==image+barga)return barga;
    if(vt==image+nix || vt==image+begaruta)return nix;
    return 0;
}
bool Key(const unsigned char* seat) {
    if(MapHoldsKeys())return false;
    if(At<unsigned char>(seat,edf::kSeatPad))
        return (At<std::uint16_t>(seat,edf::kSeatButtons)&Cfg().nixMeleeButton)!=0;
    DWORD pid=0;GetWindowThreadProcessId(edf::ForegroundWindow(),&pid);
    return Cfg().nixMeleeKey && pid==GetCurrentProcessId() && (edf::AsyncKey(Cfg().nixMeleeKey)&0x8000);
}
V AtWorld(const unsigned char* bone) {
    return Read(reinterpret_cast<const float*>(bone+kBoneWorld506)+12);
}
bool Active(unsigned char* v,unsigned kind) {
    if(!kind || v[kDead] || !Cfg().enabled || !(kind==nix ? Cfg().nixMelee : Cfg().bargaMeleeAssist) || !SeatCount(v))return false;
    auto* seat=SeatAt(v,0);
    return SeatRider(seat)==Rider::player && At<const void*>(seat,kSeatRider)==PlayerHuman() &&
           OnlineShotCounts(v,online::Shooter::vehicle);
}
// Restore only our exact previous overlay before CAS samples the next pose.
// The game continues updating damage, pilot, legs and network throughout.
struct Layer {
    const wchar_t* name=nullptr;
    unsigned char* record=nullptr;
    float raw[16]{},shown[16]{},frozen[16]{};
    bool wrote=false,sampled=false;
    void Restore(unsigned char* v) {
        if(wrote && BoneRecord506(v+kModelInst506,name)==record &&
           !std::memcmp(record+kBoneLocal506,shown,64))std::memcpy(record+kBoneLocal506,raw,64);
        wrote=false;
    }
    void Pose(unsigned char* v,const wchar_t* bone,float angle,bool freeze,float yaw=0,bool zHinge=false,bool bodyFrame=false) {
        name=bone;
        auto* current=BoneRecord506(v+kModelInst506,bone);
        if(current!=record){record=current;sampled=false;}
        if(!record)return;
        std::memcpy(raw,record+kBoneLocal506,64);
        if(!freeze || !sampled) {
            std::memcpy(frozen,raw,64);
            const auto turn=[&](int a,int b,float radians) {
                const float c=std::cos(radians),s=std::sin(radians);
                for(int i=0;i<3;++i) {
                    const float x=frozen[a+i],y=frozen[b+i];
                    frozen[a+i]=x*c+y*s;frozen[b+i]=y*c-x*s;
                }
            };
            if(zHinge)turn(0,4,angle);else turn(4,8,angle);
            if(bodyFrame)turn(4,8,yaw);else turn(8,0,yaw);
            sampled=true;
        }
        std::memcpy(shown,frozen,64);
        std::memcpy(record+kBoneLocal506,shown,64);wrote=true;
    }
};
// CAS has already composed these rigs in slot 4. Update the modified
// branches now, before hit testing and the game's subsequent draw-pose copy.
// Never touch the renderer's buffer, or a detached/ragdoll child.
// The animation pass may refresh locals again between input and pose
// publication. Retain the selected joint matrices, never the render palette.
struct RigOverlay {
    unsigned char* skeleton=nullptr;
    const void* records=nullptr;
    const void* control=nullptr;
    ULONGLONG tick=0;
    Layer joints[4]{};
    int n=0;
};
RigOverlay overlays[17]{};
SRWLOCK overlayLock=SRWLOCK_INIT;
std::atomic<unsigned char*> activeSkeletons[17]{};
void PublishOverlay(unsigned char* v,const Layer* layers,int n) noexcept {
    const auto now=GameMs();
    auto* inst=v+kModelInst506;
    AcquireSRWLockExclusive(&overlayLock);
    RigOverlay* slot=nullptr;
    for(auto& e:overlays) {
        if(e.skeleton==inst){slot=&e;break;}
        if(!slot && (!e.skeleton || now-e.tick>100))slot=&e;
    }
    if(slot) {
        slot->skeleton=inst;slot->control=At<const void*>(v,kSelfCtrl);
        slot->records=At<const void*>(inst,kInstBones506);slot->tick=now;slot->n=n;
        for(int i=0;i<n;++i)slot->joints[i]=layers[i];
        activeSkeletons[slot-overlays].store(inst,std::memory_order_release);
    }
    ReleaseSRWLockExclusive(&overlayLock);
}
void Compose(unsigned char* v,const Layer* layers,int size,bool publish=true) noexcept {
    if(publish)PublishOverlay(v,layers,size);
    namespace nb=native_bones;
    const auto* inst=v+kModelInst506;
    auto* records=At<unsigned char*>(inst,kInstBones506);
    const int n=At<int>(inst,0x20);
    if(n<=0 || n>256 || !Readable(records,static_cast<std::size_t>(n)*nb::kStride,true))return;
    bool moved[256]{};
    for(int i=1;i<n;++i) {
        auto* rec=records+nb::kStride*i;
        const int parent=At<int>(rec,nb::kParent);
        if(parent<0 || parent>=i)continue;
        const float* local=nullptr;
        for(int k=0;k<size;++k)if(layers[k].wrote && layers[k].record==rec)local=layers[k].shown;
        if(!local) {
            if(!moved[parent] || At<unsigned char>(rec,nb::kOwnedLocally)!=1)continue;
            local=reinterpret_cast<const float*>(rec+nb::kLocal);
        }
        const auto* world=reinterpret_cast<const float*>(records+parent*nb::kStride+nb::kWorld);
        float out[16]{};
        for(int r=0;r<4;++r)for(int col=0;col<4;++col)
            for(int k=0;k<4;++k)out[4*r+col]+=local[4*r+k]*world[4*k+col];
        if(!std::isfinite(out[0]+out[5]+out[10]+out[12]+out[13]+out[14]))continue;
        std::memcpy(rec+nb::kWorld,out,sizeof out);moved[i]=true;
    }
}
struct Walker {
    WeakRef ref{},rider{};
    ULONGLONG ms=0;
    float dt=0,yaw=0,pitch=0;
    Aim aim{};
    Sequence seq{};
    bool held=false,have=false,seenHit=false,live=false;
    bool swung=false;                           // a swing began in this input pass: WalkerFrame tells the room once
    V wrist{},tip{},barrel{};
    WeakRef victims[6]{};
    int count=0;
    const bargaaim::Attack* attack=nullptr;
    float age=0,pause=0;
    Layer layer[4]{};
    bool diagnostic=false;
};
Walker w;
OriginShiftHook shift([](const float* offset) noexcept {
    const V d=Read(offset);
    if(w.aim.enemy)w.aim.at=w.aim.at+d;
    w.wrist=w.wrist+d;w.tip=w.tip+d;w.barrel=w.barrel+d;
});
float Heading(const unsigned char* v) {
    const auto m=reinterpret_cast<const float*>(v+kMatrix);return std::atan2(m[8],m[10]);
}
V Origin(const unsigned char* v) {return Read(reinterpret_cast<const float*>(v+kMatrix)+12);}
void PoseNix(unsigned char* v,Layer* layers,int stage,float t,float pitch,bool frozen) noexcept {
    const bool left=stage==1;
    // The 612 bind frames put the pitch hinge on local Z. 504 uses X.
    const bool z=At<const void*>(v,0)==image+nix;
    const ArmDrive drive=Punch(stage,t,pitch);
    layers[0].Pose(v,left ? L"jowan_l" : L"jowan_r",drive.shoulder,frozen,0,z);
    layers[1].Pose(v,left ? L"kawan_l" : L"kawan_r",drive.elbow,frozen,
                   drive.inward*(left && !z ? -1.f : 1.f),z);
    layers[2].Pose(v,L"body",z ? -drive.lean : drive.lean,frozen,drive.turn,z,z);
    Compose(v,layers,3);
}
void ContactFx(V at,V dir) {
    float p[3],d[3];Store(at,p);Store(dir,d);
    MeleeSparks(p,d,true);
}

bool netReady=false;
struct Remote {
    ObjRef owner{};
    Cue cue{};
    ULONGLONG since=0;
    bool pending=false;
    Layer pose[3]{};
};
Remote remotes[16]{};
object_net::StreamGates<16,32> watermarks;
std::uint32_t room=0;
void ClearRemote() noexcept {
    for(auto& r:remotes)r={};
    watermarks.Reset();room=plugin_net::RoomGeneration();
}
void Received(unsigned char* v,const void* data,std::size_t n) noexcept {
    Cue cue;
    if(!netReady || !Cfg().enabled || !InSession() || !DecodeCue(data,n,cue) || !Readable(v,kDead+1) || v[kDead])return;
    const auto kind=Kind(v);
    if(!kind || (kind==nix)!=(cue.stage<3) || (kind==nix ? !Cfg().nixMelee : !Cfg().bargaMeleeAssist))return;
    if(room!=plugin_net::RoomGeneration())ClearRemote();
    const auto ref=ObjRef::Of(v);
    auto* gate=watermarks.For({ref.obj,ref.ctrl,0},[](const void* obj,const void* ctrl){
        return Readable(obj,kSelfCtrl+8) && ObjRef{obj,ctrl}.Is(obj);
    });
    if(!gate || !gate->Admit(cue.head,true,IsOnlineAuthority(v),object_net::SeatController(v,0)))return;
    const auto now=GameMs();
    Remote* free=nullptr;
    for(auto& r:remotes) {
        if(r.owner.Is(v)){free=&r;break;}
        if(!r.owner || now-r.since>1200)free=&r;
    }
    if(free) {
        if(!free->owner.Is(v))*free={};
        free->owner=ref;free->cue=cue;free->since=now;free->pending=true;
    }
}
void SendPose(unsigned char* v,unsigned stage,bool impact) noexcept {
    if(!netReady || !InSession() || !object_net::Replicated(true,At<std::uint16_t>(v,0x128)))return;
    Cue cue;
    cue.stage=stage;cue.impact=impact ? 1u : 0u;
    cue.head.controller=object_net::SeatController(v,0);
    if(stage<3){cue.yaw=Wrap(w.yaw);cue.pitch=w.pitch;cue.elapsed=w.seq.elapsed;}
    if(cue.head.controller>=0 && object_net::Stamp(&cue,sizeof cue))object_net::Send(v,&cue,sizeof cue);
}
void Replay(unsigned char* v,unsigned kind) noexcept {
    if(!kind || !netReady || !InSession() || v[kDead] || !object_net::Replicated(true,At<std::uint16_t>(v,0x128)))return;
    object_net::ChainVehicle(v);
    if(room!=plugin_net::RoomGeneration())ClearRemote();
    for(auto& r:remotes)if(r.owner.Is(v)) {
        const Cue& c=r.cue;
        const float age=static_cast<float>(GameMs()-r.since)*0.001f;
        if(age>1.1f || IsOnlineAuthority(v) || object_net::SeatController(v,0)!=c.head.controller){r={};return;}
        const wchar_t* limbs[]={L"hand_l",L"hand_r",L"foot_l",L"foot_r"};
        const auto* rec=BoneRecord506(v+kModelInst506,c.stage<3 ? (c.stage==1 ? L"weapon_hand_l" : L"weapon_hand_r") : limbs[c.stage-3]);
        if(!rec)return;
        const V wrist=AtWorld(rec);
        if(c.stage<3) {
            const auto& cut=cuts[c.stage];
            const float t=c.elapsed+std::fmax(0.0f,age-(c.impact ? cut.stop : 0.0f));
            if(t>cut.wind+cut.live+cut.recover){r={};return;}
            PoseNix(v,r.pose,static_cast<int>(c.stage),t,c.pitch,false);
        }
        if(c.impact && r.pending)ContactFx(wrist,Forward(Heading(v)));
        r.pending=false;
        return;
    }
}

void NewBarga(unsigned char* v,const bargaaim::Attack* a) {
    w.attack=a;w.age=w.pause=0;w.seenHit=w.live=false;w.aim={};fists.Arm(nullptr,nullptr);
    if(!a)return;
    const V start=Origin(v)+V{0,a->reach[1],0};
    w.aim=Pick(v,start,Heading(v),a->reach[2]+45,a->radius+22,0.95f);
    if(w.aim.enemy)fists.Arm(v,w.aim.enemy.obj);
    if(Cfg().debug)Log("BRAWL Barga %s target=%d reach=%.1f",a->name,!!w.aim.enemy,a->reach[2]);
}
void BargaFrame(unsigned char* v) {
    const auto* a=BargaActiveAttack(v);
    if(a!=w.attack)NewBarga(v,a);
    if(!a)return;
    const bool foot=a->limb>=2;
    const wchar_t* hand=foot ? (a->limb==2 ? L"foot_l" : L"foot_r") : (a->limb==0 ? L"hand_l" : L"hand_r");
    const auto* rec=BoneRecord506(v+kModelInst506,hand);
    if(!rec)return;
    const V point=AtWorld(rec);
    const bool active=BargaLimbLive(v,a->limb);
    const bool hpLoss=fists.Take();
    if(hpLoss && Cfg().debug)Log("BRAWL Barga %s HP loss active=%d previous=%d",a->name,active,w.live);
    if(hpLoss && !w.seenHit && (active || w.live)) {
        w.seenHit=true;w.pause=a->frames>75 ? 0.13f : 0.085f;
        ContactFx(point,Forward(Heading(v)));
        SendPose(v,3u+static_cast<unsigned>(a->limb),true);
        if(Cfg().debug)Log("BRAWL Barga %s confirmed pause=%.3f",a->name,w.pause);
    }
    w.live=active;
    if(w.pause>0) {
        const bool left=(a->limb&1)==0;
        if(!foot) {
            w.layer[0].Pose(v,left ? L"jowan_l" : L"jowan_r",0,true);
            w.layer[1].Pose(v,left ? L"kawan_l" : L"kawan_r",0,true);
            w.layer[2].Pose(v,L"mune",0,true);
        }
        w.layer[3].Pose(v,hand,0,true);
        Compose(v,w.layer,4);
        w.pause=std::fmax(0.0f,w.pause-w.dt);
    } else {
        for(auto& layer:w.layer)layer.sampled=false;
        w.age+=w.dt;
    }
}
// Cast along the real forearm and along its world-space sweep. A lock
// point, the weapon bore extended forward, or proximity alone never deals damage.
struct Contacts {
    V elbow{},wrist{};
    MeleeSurface hits[10]{};
    ObjRef enemies[10]{};
    int n=0;
    void Cast(V a,V b) {
        if(Length(a-b)<0.01f || n>=10)return;
        float p[3],q[3];Store(a,p);Store(b,q);
        const auto hit=MeleeRay(p,q);
        if(!hit.owner)return;
        for(int i=0;i<n;++i)if(hits[i].owner==hit.owner)return;
        hits[n++]=hit;
    }
};
void MatchEnemy(void* ctx,const void* obj,const float* aim) {
    auto& c=*static_cast<Contacts*>(ctx);
    if(!obj || !aim)return;
    for(int i=0;i<c.n;++i)if(obj==c.hits[i].owner){c.enemies[i]=ObjRef::Of(obj);return;}
    if(c.n>=10)return;
    const V point=Read(aim);
    if(Length(point-c.wrist)>12)return;
    // A Havok ray starting inside a body returns no entry. Accept only an
    // enemy centreline actually inside the metal forearm, never a reach cone.
    const V base=Read(reinterpret_cast<const float*>(static_cast<const unsigned char*>(obj)+kPosition));
    for(int i=0;i<=6;++i) {
        const float t=i/6.0f;
        const V test=c.elbow+(c.wrist-c.elbow)*t;
        const V axis=base+(point-base)*Bound(Dot(test-base,point-base)/std::fmax(0.001f,Dot(point-base,point-base)),0,1);
        if(!(Length(test-axis)<=0.85f))continue;
        auto& hit=c.hits[c.n];hit.owner=obj;Store(axis,hit.point);c.enemies[c.n++]=ObjRef::Of(obj);return;
    }
}
// The actual attachment end of a held gun, never a projected firing ray.
// Ignore shoulder stores and unrecognised holders.
V GunEnd(unsigned char* v,const unsigned char* hand,V wrist) noexcept {
    __try {
        const auto* seat=SeatAt(v,0);
        const auto n=At<std::uint64_t>(seat,kSeatWeaponCount);
        const auto list=At<unsigned char* const*>(seat,kSeatWeapons);
        if(!n || n>16 || !Readable(list,n*8))return wrist;
        for(std::uint64_t i=0;i<n;++i) {
            if(!Readable(list[i],kHolderWeapon+8))continue;
            const auto* gun=At<const unsigned char*>(list[i],kHolderWeapon);
            if(!gun)continue;
            const auto* muzzle=edf::MuzzleAt(gun,0);
            if(!muzzle || At<const void*>(muzzle,0)!=hand)continue;
            float matrix[16];
            if(!edf::MuzzleWorld(muzzle,nullptr,matrix))continue;
            const V p=Read(matrix+12);
            if(Length(p-wrist)<6.0f)return p;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    return wrist;
}
void NixFrame(unsigned char* v) {
    auto& seq=w.seq;
    if(seq.stage<0)return;
    const auto& c=cuts[seq.stage];
    const bool left=seq.stage==1;
    auto* hand=BoneRecord506(v+kModelInst506,left ? L"weapon_hand_l" : L"weapon_hand_r");
    auto* arm=BoneRecord506(v+kModelInst506,left ? L"kawan_l" : L"kawan_r");
    if(!hand || !arm){ResetWalkers();return;}
    PoseNix(v,w.layer,seq.stage,seq.elapsed,w.pitch,seq.stop>0);
    const V wrist=AtWorld(hand),elbow=AtWorld(arm);
    if(!(Length(wrist-Origin(v))<16 && Length(elbow-wrist)>0.3f && Length(elbow-wrist)<4)){
        w.have=false;return;
    }
    const V barrel=GunEnd(v,hand,wrist);
    if(Cfg().debug && !w.diagnostic && seq.elapsed>=c.wind+c.live*0.66f) {
        const V d=w.aim.at-wrist;
        Log("BRAWL Nix stroke=%d elbow %.1f %.1f %.1f wrist %.1f %.1f %.1f to target %.1f %.1f %.1f",
            seq.stage+1,elbow.x,elbow.y,elbow.z,wrist.x,wrist.y,wrist.z,d.x,d.y,d.z);
        w.diagnostic=true;
    }
    if(ContactWindow(seq.stage,seq.elapsed) && seq.stop<=0 && w.have && Length(wrist-w.wrist)<4 && w.count<6) {
        Contacts candidates; candidates.elbow=elbow;candidates.wrist=wrist;
        candidates.Cast(elbow,wrist);
        if(Length(barrel-wrist)>0.1f) {
            candidates.Cast(barrel,wrist);candidates.Cast(wrist,barrel);
            candidates.Cast(w.barrel,barrel);
            candidates.Cast((w.barrel+w.wrist)*0.5f,(barrel+wrist)*0.5f);
        }
        // A cast starting inside the other collider can have no entry face.
        // Cast back into both ends of the metal cuff from outside as well.
        const V bore=(wrist-elbow)*(1.0f/Length(wrist-elbow));
        const V nose=wrist+bore*1.05f;
        candidates.Cast(nose,elbow);
        candidates.Cast(elbow,nose);
        for(int i=0;i<=4;++i) {
            const float u=i*0.25f;
            candidates.Cast(w.tip+(w.wrist-w.tip)*u,elbow+(wrist-elbow)*u);
        }
        // Across the actual cuff, including a target already touching the arm.
        for(V d:{Left(w.yaw)*0.85f,V{0,0.85f,0},Forward(w.yaw)*0.85f}) {
            candidates.Cast(wrist-d,wrist+d);candidates.Cast(wrist+d,wrist-d);
        }
        if(w.aim.enemy && objref::Alive(w.aim.enemy)) {
            const V front=w.aim.at-wrist;
            const float length=Length(front);
            if(length>0.1f && length<9) {
                const V outer=wrist+front*(1.0f/length);
                candidates.Cast(outer,wrist);candidates.Cast(wrist,outer);
            }
        }
        VisitEnemies(v,MatchEnemy,&candidates);
        for(int i=0;i<candidates.n && w.count<6;++i) {
            const ObjRef target=candidates.enemies[i];
            if(!objref::Alive(target))continue;
            bool prior=false;
            for(int k=0;k<w.count;++k)if(w.victims[k].Is(target.obj))prior=true;
            const auto& hit=candidates.hits[i];
            if(prior || !Clear(elbow,Read(hit.point)))continue;
            w.victims[w.count++]=target;
            const V travel=wrist-w.wrist;
            const V direction=Length(travel)>0.01f ? travel*(1/Length(travel)) : Forward(w.yaw);
            float dir[3];Store(direction,dir);
            if(!MeleeContact(v,target,hit.point,dir,hit.body,Cfg().nixMeleeDamage*c.mult))continue;
            ContactFx(Read(hit.point),direction);
            if(seq.Impact())SendPose(v,static_cast<unsigned>(seq.stage),true);
            if(Cfg().debug)Log("BRAWL Nix contact stage=%d part=%u from wrist=%.2f pause=%.3f",
                               seq.stage+1,hit.body,Length(Read(hit.point)-wrist),seq.stop);
        }
    }
    w.have=true;w.wrist=wrist;w.tip=elbow;w.barrel=barrel;
}
} // namespace

void ComposeForDraw(unsigned char* skeleton) noexcept {
    int index=0;
    while(index<17 && activeSkeletons[index].load(std::memory_order_acquire)!=skeleton)++index;
    if(index==17 || !skeleton)return;
    RigOverlay snapshot;
    AcquireSRWLockShared(&overlayLock);
    if(overlays[index].skeleton==skeleton)snapshot=overlays[index];
    ReleaseSRWLockShared(&overlayLock);
    if(!snapshot.n || snapshot.records!=At<const void*>(skeleton,kInstBones506) || GameMs()-snapshot.tick>38)return;
    auto* v=skeleton-kModelInst506;
    if(At<const void*>(v,kSelfCtrl)!=snapshot.control || v[kDead])return;
    Compose(v,snapshot.joints,snapshot.n,false);
}
void InstallWalkerCues() noexcept {
    netReady=object_net::Install() && object_net::Register(kSwingMagic,&Received);
    Log("BRAWL cosmetic replication=%d",netReady);
}
void ResetWalkers() noexcept {
    ClearRemote();fists.Arm(nullptr,nullptr);w=Walker{};
    AcquireSRWLockExclusive(&overlayLock);
    for(auto& e:overlays)e={};
    for(auto& inst:activeSkeletons)inst.store(nullptr);
    ReleaseSRWLockExclusive(&overlayLock);
}
WalkerInput::WalkerInput(unsigned char* v) noexcept {
    const unsigned kind=Kind(v);
    if(!kind)return;
    if(w.ref.Is(v))for(auto& layer:w.layer)layer.Restore(v);
    if(kind==nix)for(auto& r:remotes)if(r.owner.Is(v))for(auto& layer:r.pose)layer.Restore(v);
    if(!Active(v,kind)) {
        if(w.ref.Is(v))ResetWalkers();
        return;
    }
    const ULONGLONG now=GameMs();
    if(!w.ref.Is(v) || !w.rider.Is(PlayerHuman()) || now<w.ms || now-w.ms>300) {
        ResetWalkers();w.ref=ObjRef::Of(v);w.rider=ObjRef::Of(PlayerHuman());w.ms=now;
    }
    w.dt=Bound(static_cast<float>(now-w.ms)*0.001f,0,0.065f);w.ms=now;
    auto* input=SeatAt(v,0);
    const float heading=Heading(v);
    float yaw=heading,reach=0,offset=0;
    bool follow=false,brake=false;
    if(kind==nix) {
        NixTorso torso{};
        if(PlayerNixTorso(&torso) && torso.vehicle==v)yaw=torso.torsoYaw;
        const bool held=Key(input),press=held && !w.held;
        w.held=held;
        const auto* body=BoneRecord506(v+kModelInst506,L"body");
        if(!body){ResetWalkers();return;}
        const V origin=AtWorld(body);
        if(w.seq.Advance(press,w.dt)) {
            w.swung=true;
            w.diagnostic=false;w.have=false;w.count=0;for(auto& x:w.victims)x.Reset();
            w.yaw=yaw;w.pitch=-0.48f;for(auto& layer:w.layer)layer.sampled=false;
            w.aim=Pick(v,origin,yaw,10,7,1.15f);
            if(Cfg().debug)Log("BRAWL Nix swing stage=%d target=%d",w.seq.stage+1,!!w.aim.enemy);
        }
        if(w.seq.stage<0) {
            if(w.have || w.aim.enemy || w.count){w.aim={};w.have=false;w.count=0;for(auto& x:w.victims)x.Reset();}
            return;
        }
        const Cut& cut=cuts[w.seq.stage];
        brake=w.seq.stop>0;
        follow=w.seq.elapsed<cut.wind+0.5f*cut.live;reach=3.1f;
        if(follow && w.aim.enemy && objref::Alive(w.aim.enemy)) {
            w.aim=Pick(v,origin,yaw,11,8,1.3f,w.aim.enemy.obj);
            if(w.aim.enemy) {
                const V d=w.aim.at-origin;
                w.yaw=std::atan2(d.x,d.z);w.pitch=Bound(std::atan2(d.y,std::hypot(d.x,d.z)),-0.78f,0.55f);
            }
        }
    } else {
        const auto* a=BargaActiveAttack(v);
        if(a!=w.attack)NewBarga(v,a);
        if(!a)return;
        brake=w.pause>0;follow=!w.seenHit && !w.live && w.age<a->frame/24.0f;
        reach=a->reach[2];offset=a->reach[0];
        if(follow && w.aim.enemy && objref::Alive(w.aim.enemy)) {
            auto next=Pick(v,Origin(v)+V{0,a->reach[1],0},heading,reach+55,a->radius+24,1.2f,w.aim.enemy.obj);
            if(next.enemy)w.aim.at=next.at;else follow=false;
        }
    }
    if(!brake && (!follow || !objref::Alive(w.aim.enemy)))return;
    channel=kind==barga ? rightX : steer;
    turn=At<float>(input,channel);drive=At<float>(input,throttle);
    if(!std::isfinite(turn+drive) || std::fabs(turn)>0.5f || drive>0.25f || MapHoldsKeys())return;
    seat=input;
    const V d=w.aim.at-Origin(v);
    const float error=Wrap(std::atan2(d.x,d.z)-heading-std::atan2(offset,reach));
    const float speed=std::fabs(error)<0.45f ? Bound((std::hypot(d.x,d.z)-reach)*0.4f,0,1) : 0;
    Put<float>(input,channel,brake ? 0.0f : Bound(-error*3.0f,-1,1));
    Put<float>(input,throttle,brake ? 0.0f : std::fmin(drive,-speed));
}
void WalkerInput::Restore(unsigned char* v) noexcept {
    if(seat && w.ref.Is(v) && SeatCount(v) && seat==SeatAt(v,0)) {
        Put<float>(seat,throttle,drive);Put<float>(seat,channel,turn);
    }
}
void WalkerFrame(unsigned char* v) noexcept {
    const auto kind=Kind(v);
    if(!kind)return;
    Replay(v,kind);
    if(!w.ref.Is(v) || !w.rider.Is(PlayerHuman()) || !Active(v,kind))return;
    if(w.swung){w.swung=false;if(kind==nix && w.seq.stage>=0)SendPose(v,static_cast<unsigned>(w.seq.stage),false);}
    if(Kind(v)==barga)BargaFrame(v);else NixFrame(v);
}
} // namespace closecombat
} // namespace crew
