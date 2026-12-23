// The custom Q mark (qmark.h): the aim's ray, this machine's point mark, the teammates' marks, the HUD's snapshot, the cues.
// Game thread but QMarkViews (the HUD's draw thread: a snapshot under its lock). All addresses are EDF.dll's through the
// helpers it calls (TimeDateStamp 0x678CCB46).
#define _CRT_RAND_S
#include <cstdlib>
#include "step_fresh.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "heli.h"
#include "hud.h"
#include "playerjet.h"
#include "sound.h"
#include "npcai.h"
#include "support_call.h"
#include "transport.h"
#include "qmark.h"
#include "qmark_protocol.h"
#include "qmark_ray.h"
#include "command_identity.h"
#include "jetaudio.h"
#include "memory.h"
#include "npc_mark.h"
#include "origin_shift.h"
#include "player_name.h"
#include "support_net.h"
#include "support_soldier.h"
#include <cmath>
#include <cstring>

namespace crew {
namespace {
using qmark_net::kMaxPeers;
constexpr ULONGLONG kResolveMs=500;     // a teammate's mark whose enemy is not found here: looked for again after this
// The views are the HUD's while published within stepfresh::kEveryStep steps (QMarkFrame runs once a step from the
// player's frame, step_fresh.h); a player frame no longer run (out of the mission) leaves them stale.

// This machine's point mark (wall clock: shown as long while the game is paused, as the old ring was).
struct OwnPoint { bool on; float at[3]; ULONGLONG until; };
OwnPoint ownPoint{};

// A teammate's (peer's) marks as this machine sees them.
struct Tracked {
    char puid[65];
    unsigned char marker[32],target[32];
    bool looked;                // the IDs above resolved once (or tried: kResolveMs)
    ULONGLONG lookedAt;
    int slot;                   // its player's mission slot, -1: not known (not found, or not the authenticated sender)
    wchar_t name[kQMarkName];   // ...and its name (the name tag's), empty: not read
    ObjRef enemy;               // the enemy found here (pinned weak reference), empty: not found
    float enemyAt[3];
};
Tracked tracked[kMaxPeers+1]{};
qmark_net::Link link;                 // the room's sender and receiver (qmark_protocol.h; tests/netbus_test.cpp runs it too)
const qmark_net::Inbox& inbox=link.Received();
// The room's origin moved: this machine's point and the teammates' marks with it (origin_shift.h).
OriginShiftHook originShift([](const float* off) noexcept {
    if(ownPoint.on)AddOffset(ownPoint.at,off);
    for(auto& t:tracked)if(t.enemy)AddOffset(t.enemyAt,off);
    link.MoveOrigin(off);
});
std::uint32_t runOrigin=1;             // the next run's (ResetQMarkNetwork)

// The HUD's copy.
SRWLOCK viewLock=SRWLOCK_INIT;
QMarkView views[kQMarkViews]{};
int viewCount=0;
stepfresh::Step viewStep=0;

// The cues asked for since the last frame (bit per QMarkCue); this run's let-goes (the teammates' off cue).
unsigned cues=0;
std::uint32_t letGoes=0;
ULONGLONG frameDone=~0ULL;

bool Zero(const unsigned char* id) noexcept { for(int i=0;i<32;++i)if(id[i])return false;return true; }

void Drop(Tracked& t) noexcept { npcmark::Assign(t.enemy,{});t=Tracked{};t.slot=-1; }

// The teammate's marker and target found in this world (one native walk), its slot told only when the marker is the
// player of the machine that sent it (its native PUID that sender's: a peer cannot speak for another).
void Look(Tracked& t,ULONGLONG now) noexcept {
    t.looked=true;t.lookedAt=now;t.slot=-1;t.name[0]=0;
    npcmark::Assign(t.enemy,{});
    // One walk: the marker (its player, fallen too: its marks come cleared then) and the target (a player by its slot, the
    // rest by its NetId: net_object_ref.h), live.
    const unsigned char* refs[2]={Zero(t.marker) ? nullptr : t.marker,Zero(t.target) ? nullptr : t.target};
    const NetLife lives[2]={NetLife::present,NetLife::live};
    NetResolved found[2]{};
    if(!ResolveNetRefs(refs,lives,2,found))return;
    // Named only when it is its sender's own player (a peer cannot name another): the name tag's name.
    if(found[0].found && netref::IsPlayer(t.marker) && SenderIsPlayer(found[0].puid,t.puid)) {
        t.slot=found[0].slot;
        if(!ReadPlayerName(found[0].obj.obj,t.name,kQMarkName))t.name[0]=0;
    }
    if(found[1].found)npcmark::Assign(t.enemy,npcmark::Capture(found[1].obj.obj));
}

// Where each tracked enemy's lock point is now.
struct SeenAll { std::uint32_t n; };
void SeeTracked(void* ctx,const void* object,const float* aim) {
    const auto& s=*static_cast<const SeenAll*>(ctx);
    for(std::uint32_t p=1;p<=s.n;++p)if(tracked[p].enemy.obj==object)std::memcpy(tracked[p].enemyAt,aim,12);
}

void PlayCues() noexcept {
    const unsigned asked=cues;
    cues=0;
    const float v=Cfg().qmarkVolume;
    if(!asked || !(v>0.0f) || !Cfg().enabled)return;
    __try {
        if(!audio::ClipsReady())return;   // made on their own thread from the first call: the first cue may be missed
        audio::Beat(GameEffectVolume());
        // A UI cue, heard from nowhere: ahead, as loud in each front speaker as it was in each ear (sqrt 2 at the centre).
        const audio::Heard h{1.41421356f*v,0.0f,1.0f,0.0f,1.0f,audio::AirCutoff(0.0f),false};
        if(asked&(1u<<static_cast<int>(QMarkCue::own)))audio::PlayOnce(audio::kClipMarkOwn,h);
        else if(asked&(1u<<static_cast<int>(QMarkCue::off)))audio::PlayOnce(audio::kClipMarkOff,h);
        if(asked&(1u<<static_cast<int>(QMarkCue::team)))audio::PlayOnce(audio::kClipMarkTeam,h);
        else if(asked&(1u<<static_cast<int>(QMarkCue::teamOff)))audio::PlayOnce(audio::kClipMarkOff,h);
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}

// A point sent by a peer (it stands where it was put): its bits as what it is of.
std::uint64_t PointOf(const float* p) noexcept {
    std::uint32_t b[3];std::memcpy(b,p,12);
    return (static_cast<std::uint64_t>(b[0])<<32 ^ b[1]) ^ static_cast<std::uint64_t>(b[2])*0x9E3779B97F4A7C15ull;
}
void Publish(ULONGLONG now) noexcept {
    QMarkView v[kQMarkViews]{};
    int n=0;
    const void* enemy=nullptr;
    float at[3];
    if(NpcMarkOwn(&enemy,at))v[n++]=QMarkView{true,true,-1,{at[0],at[1],at[2]},{},reinterpret_cast<std::uintptr_t>(enemy)};
    if(ownPoint.on && now<ownPoint.until)
        v[n++]=QMarkView{true,false,-1,{ownPoint.at[0],ownPoint.at[1],ownPoint.at[2]},{},ownPoint.until};   // its making's time
    else ownPoint.on=false;
    for(std::uint32_t p=1;p<=link.Peers() && n<kQMarkViews;++p) {
        const Tracked& t=tracked[p];
        const auto& r=inbox.Peer(p);
        if(inbox.Enemy(p,now) && n<kQMarkViews) {
            // Found here: where it is here; found and gone (dead): not shown (its marker lets it go); not found: as sent.
            const bool found=static_cast<bool>(t.enemy);
            if(!found || npcmark::Alive(t.enemy)) {
                const float* e=found ? t.enemyAt : r.state.enemyAt;
                v[n]=QMarkView{false,true,t.slot,{e[0],e[1],e[2]},{},found ? reinterpret_cast<std::uintptr_t>(t.enemy.obj) : PointOf(e)};
                std::memcpy(v[n++].name,t.name,sizeof(t.name));
            }
        }
        if(inbox.Point(p,now) && n<kQMarkViews) {
            v[n]=QMarkView{false,false,t.slot,{r.state.pointAt[0],r.state.pointAt[1],r.state.pointAt[2]},{},PointOf(r.state.pointAt)};
            std::memcpy(v[n++].name,t.name,sizeof(t.name));
        }
    }
    AcquireSRWLockExclusive(&viewLock);
    std::memcpy(views,v,sizeof(views));viewCount=n;viewStep=stepfresh::Now();
    ReleaseSRWLockExclusive(&viewLock);
}

// This machine's state to send: its player's reference (net_object_ref.h: its mission slot), its enemy mark (by its
// reference: a player by its slot, the rest by NetId; else its position alone) and its point. A player that fell sends
// its marks cleared, by its slot still: the teammates drop them now, not kSilentMs on.
bool OwnState(qmark_net::State* s,ULONGLONG now) noexcept {
    *s=qmark_net::State{};
    const unsigned char* human=PlayerHuman();
    if(!human || !EncodeNetRef(human,s->marker) || !netref::IsPlayer(s->marker)) {   // no player in a world here: nothing to say
        std::memset(s->marker,0,32);
        return false;
    }
    s->letGo=letGoes;
    if(human[kDead])return true;
    const void* enemy=nullptr;
    if(NpcMarkOwn(&enemy,s->enemyAt)) {
        s->enemy=true;
        if(!EncodeNetRef(enemy,s->target))std::memset(s->target,0,32);
    }
    if(ownPoint.on && now<ownPoint.until) {
        s->point=true;std::memcpy(s->pointAt,ownPoint.at,12);
        const ULONGLONG left=ownPoint.until-now;
        s->pointLeftMs=static_cast<std::uint32_t>(left<qmark_net::kMaxPointMs ? left : qmark_net::kMaxPointMs);
    }
    return true;
}
}  // namespace

bool QMarkOn() noexcept { return npcmark::MarkOn(); }

bool QMarkRay(const unsigned char* human,float* eye,float* dir) noexcept {
    float centre[3];
    if(!CameraRayOf(human,eye,centre) && !CameraRay(eye,centre))return false;
    // The mouse's aim point: the primary player's alone (the flight readouts are its).
    float aimAt[3];
    const float* aim=nullptr;
    if(human && human==PlayerHuman()) {
        PlayerJetReadout j{};
        PlayerHeliReadout h{};
        if(PlayerJetHud(&j)) {
            if(j.rotor && j.heli.aiming){std::memcpy(aimAt,j.heli.aim,12);aim=aimAt;}
            else if(!j.rotor && j.aiming){std::memcpy(aimAt,j.aim,12);aim=aimAt;}
        } else if(PlayerHeliHud(&h) && h.f.aiming){std::memcpy(aimAt,h.f.aim,12);aim=aimAt;}
    }
    return qmark::AimRay(eye,centre,aim,dir);
}

void QMarkSetPoint(const float* at) noexcept {
    ownPoint=OwnPoint{true,{at[0],at[1],at[2]},GetTickCount64()+static_cast<ULONGLONG>(Cfg().qmarkPointSec*1000.0f)};
}

bool QMarkClearPoint(float* at) noexcept {
    const bool on=ownPoint.on && GetTickCount64()<ownPoint.until;
    if(on)std::memcpy(at,ownPoint.at,12);
    ownPoint=OwnPoint{};
    return on;
}

void QMarkPlay(QMarkCue cue) noexcept {
    cues|=1u<<static_cast<int>(cue);
    if(cue==QMarkCue::off)++letGoes;   // this machine's player let a mark go: the teammates hear it (kCapLetGo)
}

int QMarkTeamEnemies(const void** out,int max) noexcept {
    int n=0;
    const ULONGLONG now=GetTickCount64();
    for(std::uint32_t p=1;p<=link.Peers() && n<max;++p) {
        const Tracked& t=tracked[p];
        if(!inbox.Enemy(p,now) || !npcmark::Alive(t.enemy))continue;
        bool seen=false;
        for(int i=0;i<n;++i)seen=seen || out[i]==t.enemy.obj;
        if(!seen)out[n++]=t.enemy.obj;
    }
    return n;
}

void QMarkFrame() noexcept {
    const ULONGLONG frame=GameFrame();
    if(frame==frameDone)return;
    frameDone=frame;
    const ULONGLONG now=GetTickCount64();
    if(!QMarkOn()) {
        ownPoint.on=false;cues=0;
        AcquireSRWLockExclusive(&viewLock);viewCount=0;ReleaseSRWLockExclusive(&viewLock);
        return;
    }
    // The teammates' marks: the marker (its slot and name, for an enemy and a point mark alike) and the enemy found here,
    // looked for again while either is not; dead enemies let go of here (the pin only).
    bool any=false;
    for(std::uint32_t p=1;p<=link.Peers();++p) {
        Tracked& t=tracked[p];
        const bool enemy=inbox.Enemy(p,now);
        if(!enemy && t.enemy)npcmark::Assign(t.enemy,{});
        if(!enemy && !inbox.Point(p,now))continue;
        if(!t.looked || ((t.slot<0 || (enemy && !t.enemy)) && now-t.lookedAt>=kResolveMs))Look(t,now);
        any=any || static_cast<bool>(t.enemy);
    }
    if(any){SeenAll s{link.Peers()};VisitLockPoints(&SeeTracked,&s);}
    Publish(now);
    PlayCues();
}

void ResetQMarks() noexcept {
    ownPoint=OwnPoint{};cues=0;letGoes=0;
    ResetQMarkNetwork();
    AcquireSRWLockExclusive(&viewLock);viewCount=0;viewStep=0;ReleaseSRWLockExclusive(&viewLock);
}

void UpdateQMarkNetwork(bool ready,std::uint32_t peers,bool (*send)(std::uint32_t,const void*,std::size_t) noexcept,
                        std::uint64_t now) noexcept {
    const bool on=ready && send && QMarkOn() && peers && peers<=kMaxPeers;
    // A room gone, a new one, or a new roster (the peer indexes mean other machines now): the peers' marks go with it.
    if(link.Ready() ? !on || peers!=link.Peers() : on)ResetQMarkNetwork();
    if(!link.Room(on,peers,runOrigin))return;
    qmark_net::State s;
    unsigned char bytes[qmark_net::kWireSize];
    if(!OwnState(&s,now) || !link.Out(s,now,bytes))return;
    for(std::uint32_t p=1;p<=peers;++p)send(p,bytes,sizeof(bytes));
}

bool ReceiveQMarkNetwork(std::uint32_t peer,const char* puid,const void* bytes,std::size_t size,std::uint64_t now) noexcept {
    if(!qmark_net::Owned(bytes,size))return false;
    qmark_net::State s;
    qmark_net::Change change=qmark_net::Change::none;
    if(!QMarkOn() || !link.In(peer,puid,bytes,size,now,&s,&change))return true;   // ours, but nothing to take now
    Tracked& t=tracked[peer];
    if(std::strcmp(t.puid,puid) || std::memcmp(t.marker,s.marker,32) || std::memcmp(t.target,s.target,32)) {
        Drop(t);
        strcpy_s(t.puid,puid);std::memcpy(t.marker,s.marker,32);std::memcpy(t.target,s.target,32);
    }
    if(change==qmark_net::Change::letGo){QMarkPlay(QMarkCue::teamOff);Log("QMARK peer %u let its mark go",peer);}
    if(change==qmark_net::Change::marked) {
        QMarkPlay(QMarkCue::team);
        Log("QMARK peer %u marked %s at (%.0f,%.0f,%.0f)",peer,s.enemy ? "an enemy" : "a point",s.enemy ? s.enemyAt[0] : s.pointAt[0],
            s.enemy ? s.enemyAt[1] : s.pointAt[1],s.enemy ? s.enemyAt[2] : s.pointAt[2]);
    }
    return true;
}

void ResetQMarkNetwork() noexcept {
    for(auto& t:tracked)if(t.enemy || t.looked)Drop(t);
    if(rand_s(&runOrigin))runOrigin=static_cast<std::uint32_t>(GetTickCount64());
    runOrigin|=1u;
    link.Reset(runOrigin);
}

int QMarkViews(QMarkView* out,int max) noexcept {
    AcquireSRWLockShared(&viewLock);
    int n=0;
    if(stepfresh::Fresh(viewStep))for(;n<viewCount && n<max;++n)out[n]=views[n];
    ReleaseSRWLockShared(&viewLock);
    return n;
}
}  // namespace crew
