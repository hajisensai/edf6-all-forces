// The Sazabi's arms (sazabi.cpp includes this inside its anonymous namespace; docs/plans/gundam-plan.md 武器). The player's
// two fire buttons are taken from the 506 (its fire bytes 0x2020 / 0x2021 cleared each frame: stock, the primary fires
// holders 0 and 1 together, the beam rifle and the shield missiles) and routed here:
//  - primary: the beam rifle (holder 0 on sz_muzzle, pylib/vcobjects.py SAZABI_WEAPONS: its trigger latch held);
//  - secondary: the shield missiles (holder 1, the game's own lock, lockon.h);
//  - SazabiFunnelKey / Button: the funnels (all six launched one after another, each curving round to its own side of an
//    enemy and firing three beams there, then home: sazabi_funnels.h);
//  - SazabiCannonKey / Button: the belly's diffuse mega particle cannon (held: it charges, the glow at its muzzle
//    growing; let go: a fan of kMegaBeams beams for kMegaSec, steered with the chest);
//  every special on its own key, all usable together (the rifle too; a tomahawk swing holds the guns and the cannon);
//  - SazabiMeleeKey / Button: one pinned enemy, a swept blade and a buffered three-cut combo;
//  - SazabiGuardKey / Button held: the shield up, the damage taken from ahead SazabiGuardShare of itself.
// Beams are the plugin's rounds (bay_rounds.h EmcRound sz*: DemoIndirectFire objects of the Sazabi's team, jet_bay.cpp).
// Funnels fly in the world (sazabi_funnels.h, after the games' and the film's) and are drawn there by their bones
// (sazabi_pose.h Funnels).
// The thrusters' flames and the funnels' are Booster flames (booster.cpp FlareFlames). Every effect has its sound
// (sazabi_sound.h); the HUD reads SazabiCue.

// Its constants and the state it keeps: sazabi_arms.h.

// The buttons this frame, besides the sticks (Controls): the two fire bytes and the ini's keys / pad buttons.
struct ArmsInput { bool primary,secondary,funnels,cannon,melee,guard,dash; };
bool Pressed(const unsigned char* seat,int key,int button) noexcept {
    if(At<unsigned char>(seat,kSeatPad)==0)return KeyDown(key);
    return button && (At<std::uint16_t>(seat,kSeatButtons)&static_cast<std::uint16_t>(button))!=0;
}
ArmsInput TakeButtons(unsigned char* v,const unsigned char* seat) noexcept {
    ArmsInput a{};
    a.primary=v[kFireGun]!=0;a.secondary=v[kFireMissile]!=0;
    v[kFireGun]=0;v[kFireMissile]=0;   // the 506 fires nothing of its own
    a.funnels=Pressed(seat,Cfg().sazabiFunnelKey,Cfg().sazabiFunnelButton);
    a.cannon=Pressed(seat,Cfg().sazabiCannonKey,Cfg().sazabiCannonButton);
    a.melee=Pressed(seat,Cfg().sazabiMeleeKey,Cfg().sazabiMeleeButton);
    a.guard=Pressed(seat,Cfg().sazabiGuardKey,Cfg().sazabiGuardButton);
    return a;
}

// Seat 0's holder `i`'s weapon, or nullptr.
unsigned char* HolderWeapon(unsigned char* v,std::uint64_t i) noexcept {
    if(SeatCount(v)==0)return nullptr;
    const auto seat=SeatAt(v,0);
    const auto holders=At<unsigned char* const*>(seat,kSeatWeapons);
    const auto count=At<std::uint64_t>(seat,kSeatWeaponCount);
    if(i>=count || count>8 || !Readable(holders,count*8) || !Readable(holders[i],kHolderWeapon+8))return nullptr;
    unsigned char* const w=At<unsigned char*>(holders[i],kHolderWeapon);
    return Readable(w,kWeaponAmmo+4) ? w : nullptr;
}
void Trigger(unsigned char* w) noexcept {
    if(w && At<std::int32_t>(w,kWeaponAmmo)>0 && Readable(w+kWeaponTrigger,1,true))w[kWeaponTrigger]=1;
}
// Whether the weapon fired since the last frame (its rounds counted down against `last`); `since` the seconds since.
bool Watch(const unsigned char* w,std::int32_t* last,float* since,float dt) noexcept {
    const std::int32_t n=w ? At<std::int32_t>(w,kWeaponAmmo) : -1;
    *since+=dt;
    const bool fired=*last>=0 && n>=0 && n<*last;
    if(fired)*since=0.0f;
    *last=n;
    return fired;
}

// ------------------------------------------------------------------------------------------ frames
// sz_root's world this frame (its record's world is the frame before's: carried to the body's pose now, exhaust_pose.h).
void RootFrame(Mech& m,const unsigned char* v) noexcept {
    m.rootOk=false;
    if(!m.rigOk)return;
    exhaust::Observe(m.track,GameFrame(),reinterpret_cast<const float*>(v+kMatrix));
    exhaust::Carry(reinterpret_cast<const float*>(m.rec[sazabi::kRoot]+kBoneWorld506),m.track,m.root);
    m.rootOk=exhaust::Inverse(m.root,m.rootInv) && std::isfinite(m.root[12]+m.root[13]+m.root[14]);
}
void ToWorld(const Mech& m,const float* p,float* out) noexcept {
    for(int k=0;k<3;++k)out[k]=p[0]*m.root[k]+p[1]*m.root[4+k]+p[2]*m.root[8+k]+m.root[12+k];
}
void DirToWorld(const Mech& m,const float* d,float* out) noexcept {
    for(int k=0;k<3;++k)out[k]=d[0]*m.root[k]+d[1]*m.root[4+k]+d[2]*m.root[8+k];
    const float l=Len(out);
    if(l>1e-5f)for(int k=0;k<3;++k)out[k]/=l;
}
void ToRoot(const Mech& m,const float* p,float* out) noexcept {
    for(int k=0;k<3;++k)out[k]=p[0]*m.rootInv[k]+p[1]*m.rootInv[4+k]+p[2]*m.rootInv[8+k]+m.rootInv[12+k];
}
void DirToRoot(const Mech& m,const float* d,float* out) noexcept {
    for(int k=0;k<3;++k)out[k]=d[0]*m.rootInv[k]+d[1]*m.rootInv[4+k]+d[2]*m.rootInv[8+k];
    const float l=Len(out);
    if(l>1e-5f)for(int k=0;k<3;++k)out[k]/=l;
}
// Bone `b`'s joint in this mech's last pose, and a point `off` in its frame.
void BoneAt(const Mech& m,int b,const float* off,float* out) noexcept {
    float local[3]={0.0f,0.0f,0.0f};
    if(off)sazabi::Apply(off,m.posed.modelRot[b],local);
    const float p[3]={m.posed.modelPos[b][0]+local[0],m.posed.modelPos[b][1]+local[1],m.posed.modelPos[b][2]+local[2]};
    ToWorld(m,p,out);
}
// Where funnel `k` sits in its pack (its bind offset from the pack, as the pack is posed), in the world.
void DockPoint(const Mech& m,int k,float* out) noexcept {
    const int b=sazabi::kFunnels[k],pack=sazabi::kBones[b].parent;
    const float off[3]={m.rig.joint[b][0]-m.rig.joint[pack][0],m.rig.joint[b][1]-m.rig.joint[pack][1],m.rig.joint[b][2]-m.rig.joint[pack][2]};
    BoneAt(m,pack,off,out);
}
void Forward(const Mech& m,float* out) noexcept { out[0]=std::sin(m.heading);out[1]=0.0f;out[2]=std::cos(m.heading); }

// ------------------------------------------------------------------------------------------ the enemies
struct Enemies { const unsigned char* self; float from[3]; int n; const void* obj[kMostTargets]; float at[kMostTargets][3]; float d2[kMostTargets]; };
void SeeEnemy(void* ctx,const void* object,const float* aim) {
    Enemies* const e=static_cast<Enemies*>(ctx);
    if(!aim || !std::isfinite(aim[0]+aim[1]+aim[2]))return;
    const float d[3]={aim[0]-e->from[0],aim[1]-e->from[1],aim[2]-e->from[2]};
    const float d2=d[0]*d[0]+d[1]*d[1]+d[2]*d[2];
    if(d2>kFunnelRange*kFunnelRange)return;
    const bool full=e->n==kMostTargets;
    int at=full ? kMostTargets-1 : e->n++;   // kept nearest first; compare only an occupied tail slot
    if(full && d2>=e->d2[at])return;
    while(at>0 && e->d2[at-1]>d2){e->obj[at]=e->obj[at-1];e->d2[at]=e->d2[at-1];std::memcpy(e->at[at],e->at[at-1],12);--at;}
    e->obj[at]=object;e->d2[at]=d2;std::memcpy(e->at[at],aim,12);
}
void SeeEnemies(const unsigned char* v,const float* from,Enemies* e) noexcept {
    e->self=v;e->n=0;std::memcpy(e->from,from,12);
    VisitEnemies(v,SeeEnemy,e);
}

// ------------------------------------------------------------------------------------------ the arms each frame
// One-shots wherever it is (the player's or an NPC's); its loops are the player's alone (sazabi_sound.h: one of each).
void Sfx(Mech& m,SzSfx which,const float* at) noexcept {
    if(!m.driven)return;
    SazabiSfx(which,at);SazabiFlash(which,at);
    if(Cfg().debug && (which==SzSfx::beamShot || which==SzSfx::missileLaunch ||
       which==SzSfx::funnelShot || which==SzSfx::cannonShot || which==SzSfx::saberHit || which==SzSfx::shieldBlock))
        Log("SAZABI v=%p confirmed %s at %.1f %.1f %.1f",m.vehicle,
            which==SzSfx::beamShot ? "rifle" : which==SzSfx::missileLaunch ? "missile" :
            which==SzSfx::funnelShot ? "funnel" : which==SzSfx::cannonShot ? "cannon" :
            which==SzSfx::saberHit ? "axe" : "guard",at[0],at[1],at[2]);
    if(!m.net.networked || m.net.remote)return;
    if(++m.net.soundSerial==0)++m.net.soundSerial;
    const unsigned slot=m.net.soundSerial%4;
    auto& sound=m.net.state.sounds[slot];
    sound.sequence=m.net.soundSerial;sound.kind=static_cast<std::uint32_t>(which);std::memcpy(sound.at,at,12);
    m.net.soundAt[slot]=GameMs();m.net.dirty=true;
}

// Hold the weak control, not the enemy's lifetime. Same contract as jet.cpp HoldRef/DropRef and booster.cpp:
// uses +8, weaks +0xC; the final weak release deletes the control through vtable slot 1.
void AssignLockTarget(Arms& a,const ObjRef& next) noexcept {
    if(next.obj==a.lockOnTarget.obj && next.ctrl==a.lockOnTarget.ctrl)return;
    objref::Retain(next.ctrl);
    const ObjRef old=a.lockOnTarget;a.lockOnTarget=next;
    objref::Release(old.ctrl);
}
void ClearCut(Arms& a) noexcept {
    for(int i=0;i<a.contacted;++i)objref::Release(a.contacts[i].ctrl);
    a.contacted=0;a.cutLogged=a.cutLanded=a.bladeReady=false;
    a.hitStop=a.kickLeft=0;
}
void ReleaseAxe(Arms& a) noexcept {
    ClearCut(a);
    objref::Release(a.axeTarget.ctrl);
    a.axeTarget={};a.axeHeld=0;
    a.axeFocus=a.chargingAxe=a.heavy=a.lunging=a.queued=false;
}
void ResetPilotInput(Arms& a) noexcept {
    a.rifleAsk={};a.missileAsk={};
    a.meleeHeld=a.axeDashHeld=a.cannonHeld=a.secondaryHeld=a.funnelHeld=false;
    a.pressed=0;a.hasAim=a.hasLock=false;a.lockProgress=0;
    a.rifleAmmo=a.missileAmmo=-1;
    a.rifleSince=a.missileSince=1e3f;
}
void DropLocalAim(Arms& a) noexcept {
    ResetPilotInput(a);
    ReleaseAxe(a);
    AssignLockTarget(a,{});
    a.hasAssist=false;a.assistObj=nullptr;a.lockOn=false;a.flick=0.0f;a.lockHidden=0.0f;
    a.lockKeyHeld=false;a.flickCool=0.0f;
}
void DropArms(Mech& m) noexcept {
    Arms& a=m.arms;
    RoundDrop(a.glow);
    for(auto& r:a.mega)RoundDrop(r);
    for(auto& f:a.funnels)f=Funnel{};
    a.guard=a.brace=0;
    m.pose.guard=m.pose.cannon=m.pose.recoil=0;
    m.pose.swing=-1;m.pose.fire=m.pose.present=false;
    m.steeringLag=0;
    a.swing=-1.0f;a.charge=0.0f;a.megaLeft=0.0f;a.queued=false;a.funnelsOut=false;
    for(auto& slot:a.funnelSlot)slot.Reset();
    DropLocalAim(a);
}

// Steering locks one identity. Contacts are independent, including on free swings.
bool SeenFrom(const float* eye,const float* at) noexcept;
// Some insect locks lie below the terrain. Only correct a hidden point
// when a second ray actually meets that same enemy above it, before cover.
bool ExposedPart(const float* from,const void* enemy,float* at) noexcept {
    if(!enemy)return false;
    for(const float lift:{3.0f,6.0f,10.0f}) {
        const float probe[3]={at[0],at[1]+lift,at[2]};
        const auto contact=MeleeRay(from,probe);
        if(contact.owner!=enemy || !SeenFrom(from,contact.point))continue;
        std::memcpy(at,contact.point,12);return true;
    }
    return false;
}
struct AxeScan {
    const float* root;
    float forward[3];
    const void* only;
    bool air;
    struct Pick { const void* obj;float point[3],score; };
    Pick picks[12]{};
    int n=0;
};
void AxePoint(void* ctx,const void* obj,const float* at) {
    auto& s=*static_cast<AxeScan*>(ctx);
    if(!obj || !at || (s.only && obj!=s.only))return;
    const float x=at[0]-s.root[0],z=at[2]-s.root[2],y=at[1]-s.root[1]-9;
    const float along=x*s.forward[0]+z*s.forward[2],side=x*s.forward[2]-z*s.forward[0];
    const float d2=x*x+z*z+y*y;
    if(!(along>0.01f && std::fabs(side)<along*0.8f && d2<=95*95))return;
    const float score=d2+3*side*side;
    int i=s.n;
    if(i==12 && score>=s.picks[11].score)return;
    if(i<12)++s.n;else --i;
    while(i>0 && s.picks[i-1].score>score){s.picks[i]=s.picks[i-1];--i;}
    s.picks[i]={obj,{at[0],at[1],at[2]},score};
}
bool TrackAxe(Mech& m,unsigned char* v,bool acquire,float dt) noexcept {
    Arms& a=m.arms;
    a.axeFocus=false;
    if(!acquire && !objref::Alive(a.axeTarget))return false;
    const float* r=m.root+12;
    const float chest[3]={r[0],r[1]+9,r[2]};
    AxeScan s{r,{},acquire ? nullptr : a.axeTarget.obj,m.fl.air};
    Forward(m,s.forward);
    if(acquire && a.lockOn && objref::Alive(a.lockOnTarget))s.only=a.lockOnTarget.obj;
    const AxeScan::Pick* pick=nullptr;
    for(;;) {
        VisitEnemies(v,AxePoint,&s);
        for(int i=0;i<s.n;++i) {
            auto& candidate=s.picks[i];
            const MeleeSurface surface=MeleeRay(chest,candidate.point);
            if(surface.owner==candidate.obj)std::memcpy(candidate.point,surface.point,12);
            if(!SeenFrom(chest,candidate.point) && !ExposedPart(chest,candidate.obj,candidate.point))continue;
            const auto off=sazabi::Of(candidate.point)-sazabi::Of(chest);
            if((s.air || std::fabs(off.y)<12) && sazabi::VLen(off)<=65 &&
               off.x*off.x+off.z*off.z>0.0001f){pick=&candidate;break;}
        }
        if(pick || !acquire || !s.only)break;
        s.only=nullptr;s.n=0;
    }
    if(!pick)return false;
    const auto offset=sazabi::Of(pick->point)-sazabi::Of(chest);
    const float d=std::sqrt(offset.x*offset.x+offset.z*offset.z);
    if(acquire) {
        const ObjRef target=ObjRef::Of(pick->obj);
        if(!objref::Alive(target))return false;
        if(sazabi::VLen(offset)>35) {
            if(m.npc || !Cfg().sazabiUnlimitedFlight) {
                if(m.fl.overheat || m.fl.gauge<fl::kBurstCost)return false;
                fl::Burn(m.fl,fl::kBurstCost);
            }
            a.lunging=true;m.sinceBurst=0;Sfx(m,SzSfx::dash,r);
        }
        objref::Retain(target.ctrl);a.axeTarget=target;
    } else if(!a.axeTarget.Is(pick->obj))return false;
    a.axeFocus=true;std::memcpy(a.axePoint,pick->point,12);
    const float remain=(sazabi::WindEnd(a.combo)-a.swing)*sazabi::SwingSec(a.combo);
    const float t=std::fmax(0.016f,std::fmax(dt,remain));
    const float cap=a.lunging ? 150.0f : 78.0f;
    const float speed=d>kAxeAhead+0.2f ? Clamp((d-kAxeAhead)/t,0,cap) : 0;
    m.fl.vel[0]=offset.x*speed/d;m.fl.vel[2]=offset.z*speed/d;
    if(m.fl.air)m.fl.vel[1]=Clamp(offset.y/t,-cap,cap);
    namespace as=sazabi::assist;
    m.heading=as::WrapPi(m.heading+as::Pull(m.heading,std::atan2(offset.x,offset.z),13,2.45f,dt));
    return true;
}

// The main vertices of pylib/sazabi_arms.py's glowing prism and its centre.
// Clip each swept segment to the active interval, including a frame that crosses its end.
struct CutPath {
    sazabi::V3 start[kBladeSamples],step[kBladeSamples];
};
// Presentation only. Never query enemies, physics or damage on a replica.
bool SampleCut(Mech& m,CutPath& path) noexcept {
    Arms& a=m.arms;
    if(!m.rootOk || !m.rigOk || a.swing<0) {
        a.bladeReady=false;return false;
    }
    using namespace sazabi;
    const float wind=WindEnd(a.combo),end=StrikeEnd(a.combo);
    if(a.bladeCombo!=a.combo || a.swing<a.lastSwing)a.bladeReady=false;
    a.bladeCombo=a.combo;
    const bool advancing=a.bladeReady && a.swing>a.lastSwing && a.lastSwing<end;
    if(!a.bladeReady)a.lastSwing=a.swing;
    const float span=std::fmax(0.00001f,a.swing-a.lastSwing);
    const float lo=Clamp((wind-a.lastSwing)/span,0,1),hi=Clamp((end-a.lastSwing)/span,0,1);
    const V3 up=AxeUp(m.rig),edge=AxeEdge(m.rig);
    constexpr float shape[kBladeSamples][2]={{-2.15f,1.8f},{-1.15f,2.83f},{0,3.43f},{1.1f,3.65f},
        {2.25f,3.45f},{1.1f,2.61f},{3.1f,3.06f},{4.65f,1.85f}};
    auto& start=path.start;auto& step=path.step;
    for(int i=0;i<kBladeSamples;++i) {
        float off[3],point[3];
        Store(edge*shape[i][1]-up*shape[i][0],off);
        BoneAt(m,kAxeBlade,off,point);
        const V3 now=Of(point),prev=a.bladeReady ? Of(a.lastBlade[i]) : now;
        start[i]=VLerp(prev,now,lo);step[i]=VLerp(prev,now,hi)-start[i];
        Store(now,a.lastBlade[i]);
    }
    a.lastSwing=a.swing;a.bladeReady=true;
    if(a.swing<wind || a.hitStop>0)return false;
    // The lit outer lip leaves a short trail along the actual clipped sweep.
    const float travel2=VDot(step[3],step[3]);
    if(advancing && travel2>0.01f && travel2<30*30) {
        float from[3],to[3];Store(start[3],from);Store(start[3]+step[3],to);
        BladeTrace(from,to,a.combo==2);
    }
    return true;
}
void SweepAxe(Mech& m,unsigned char* v) noexcept {
    Arms& a=m.arms;
    if(m.net.remote || a.struck)return;
    CutPath path{};
    if(!SampleCut(m,path))return;
    using namespace sazabi;
    a.struck=a.swing>=StrikeEnd(a.combo);
    const auto& start=path.start;const auto& step=path.step;
    if(a.contacted>=kAxeMostHits)return;
    if(Cfg().debug && a.swing>=0.5f*(WindEnd(a.combo)+StrikeEnd(a.combo)) && !a.cutLogged) {
        a.cutLogged=true;
        const V3 hit=start[3]+step[3],toward=Of(a.axePoint)-hit;
        Log("SAZABI edge stage=%d focus=%d blade %.1f %.1f %.1f to aim %.1f %.1f %.1f",
            a.combo+1,a.axeFocus,hit.x,hit.y,hit.z,toward.x,toward.y,toward.z);
    }
    const float* r=m.root+12;
    const float chest[3]={r[0],r[1]+9,r[2]};
    float centre[3];Store(start[5]+step[5]*0.5f,centre);
    Enemies e{};SeeEnemies(v,centre,&e);
    const int kind=a.heavy ? 3 : a.combo;
    MeleeSurface surfaces[kBladeSamples]{};
    for(int i=0;i<kBladeSamples;++i)if(VDot(step[i],step[i])>0.0001f) {
        float from[3],to[3];Store(start[i],from);Store(start[i]+step[i],to);
        surfaces[i]=MeleeRay(from,to);
    }
    // Snapshot identities before any message can kill another member of the list.
    ObjRef targets[kMostTargets]{};
    for(int j=0;j<e.n;++j)targets[j]=ObjRef::Of(e.obj[j]);
    for(int j=0;j<e.n && a.contacted<kAxeMostHits;++j) {
        if(!objref::Alive(targets[j]))continue;
        V3 at=Of(e.at[j]);
        // Use the character segment between its body and its lock point,
        // not a remote point in space. Test both ends and the nearest height.
        const auto base=Of(reinterpret_cast<const float*>(static_cast<const unsigned char*>(e.obj[j])+kPosition));
        const V3 axis=at-base;
        const float axis2=VDot(axis,axis);
        std::uint32_t body=0xFFFFFFu;
        float best=2.25f*2.25f;
        int sample=-1;
        V3 nearPoint{};
        for(int i=0;i<kBladeSamples;++i) {
            if(surfaces[i].owner==e.obj[j]) {
                body=surfaces[i].body;nearPoint=at=Of(surfaces[i].point);sample=i;break;
            }
            const V3 d=step[i];
            const float t=Clamp(VDot(at-start[i],d)/std::fmax(VDot(d,d),0.00001f),0,1);
            const V3 p=start[i]+d*t;
            const V3 onBody=axis2>0.01f && axis2<144 ? base+axis*Clamp(VDot(p-base,axis)/axis2,0,1) : at;
            const float gap=VDot(onBody-p,onBody-p);
            if(gap<=best){best=gap;nearPoint=p;sample=i;}
        }
        if(sample<0)continue;
        const ObjRef target=targets[j];
        bool duplicate=false;
        for(int i=0;i<a.contacted;++i)if(a.contacts[i].obj==target.obj && a.contacts[i].ctrl==target.ctrl)duplicate=true;
        if(duplicate || !objref::Alive(target))continue;
        float point[3],dir[3];Store(nearPoint,point);Store(VUnit(step[sample],VUnit(at-Of(chest))),dir);
        float contact[3];
        if(body==0xFFFFFFu && axis2>0.01f && axis2<144)
            at=base+axis*Clamp(VDot(nearPoint-base,axis)/axis2,0,1);
        Store(at,contact);
        if(body==0xFFFFFFu && best>0.001f) {
            const MeleeSurface surface=MeleeRay(point,contact);
            if(surface.owner==target.obj) {
                body=surface.body;std::memcpy(contact,surface.point,12);
            }
        }
        if(!SeenFrom(chest,contact) || !SeenFrom(point,contact))continue;
        objref::Retain(target.ctrl);a.contacts[a.contacted++]=target;
        if(!MeleeContact(v,target,contact,dir,body,Cfg().sazabiAxeDamage*kCutDamage[kind]))continue;
        MeleeSparks(point,dir,kind>=2);
        if(!a.cutLanded) {
            a.cutLanded=true;
            Sfx(m,SzSfx::saberHit,point);
            a.hitStop=kCutPause[kind];a.kickLeft=a.hitStop+0.10f;
            m.fl.vel[0]=m.fl.vel[2]=0;
            if(m.fl.air)m.fl.vel[1]=0;
        }
    }
}

void Tomahawk(Mech& m,unsigned char* v,const ArmsInput& in,float dt) noexcept {
    Arms& a=m.arms;
    const bool press=in.melee && !a.meleeHeld;
    const bool dash=in.dash && !a.axeDashHeld && m.fl.boosting && !m.npc;
    a.meleeHeld=in.melee;a.axeDashHeld=in.dash;
    if(a.swing<0) {
        if(!press || a.charge>0 || a.megaLeft>0)return;
        ReleaseAxe(a);
        a.swing=0;a.struck=a.whooshed=false;a.combo=0;
        a.chargingAxe=!m.npc;TrackAxe(m,v,true,dt);
        float hand[3];BoneAt(m,sazabi::kHandR,nullptr,hand);
        Sfx(m,SzSfx::saberOn,hand);
        return;
    }
    float blade[3];BoneAt(m,sazabi::kAxeBlade,nullptr,blade);
    if(dash && (a.cutLanded || a.struck || a.swing>=sazabi::StrikeEnd(a.combo))) {
        ReleaseAxe(a);a.swing=-1;
        Sfx(m,SzSfx::saberOff,blade);
        return; // Fly already applied the player's burst, keep it.
    }
    if(press && a.combo<2)a.queued=true;
    a.kickLeft=std::fmax(0.0f,a.kickLeft-dt);
    if(a.hitStop>0) {
        const float pause=std::fmin(dt,a.hitStop);
        dt-=pause;a.hitStop-=pause;
        m.fl.vel[0]=m.fl.vel[2]=0;
        if(m.fl.air)m.fl.vel[1]=0;
    }
    if(m.driven && !m.npc)SazabiLoop(SzLoop::saberHum,blade,m.fl.vel,1.0f);
    const float frameDt=dt;
    if(a.chargingAxe) {
        if(!in.melee)a.chargingAxe=false;
        else {
            a.axeHeld+=dt;
            // Draw immediately. Hold the wind-up until release or full charge.
            if(a.axeHeld>=kAxeChargeSec) {
                a.chargingAxe=false;a.heavy=true;a.combo=2;a.bladeReady=false;
                a.swing=0.16f*sazabi::WindEnd(2);
                Sfx(m,SzSfx::dash,blade);
            } else dt=std::fmin(dt,std::fmax(0.0f,kAxeHoldAt-a.swing*sazabi::SwingSec(0)));
        }
    }
    a.swing+=dt/sazabi::SwingSec(a.combo);
    const float wind=sazabi::WindEnd(a.combo),strike=sazabi::StrikeEnd(a.combo);
    if(!a.whooshed && a.swing>=wind){a.whooshed=true;Sfx(m,SzSfx::whoosh,blade);}
    if(a.swing<wind && a.axeTarget.obj) {
        const bool following=a.axeFocus;
        if(!TrackAxe(m,v,false,frameDt) && following) {
            a.lunging=false;m.fl.vel[0]=m.fl.vel[2]=0;
            if(m.fl.air)m.fl.vel[1]=0;
        }
    } else {
        a.lunging=false;
        if(a.axeFocus && a.swing<=strike)m.fl.vel[0]=m.fl.vel[2]=0;
        if(m.fl.air && a.axeFocus && a.swing<=strike)m.fl.vel[1]=0;
    }
    if(a.swing<1)return;
    if(a.queued) {
        ClearCut(a);a.queued=a.struck=a.whooshed=false;
        a.swing=0;++a.combo;
        return;
    }
    ReleaseAxe(a);a.swing=-1;
    Sfx(m,SzSfx::saberOff,blade);
}

// The cannon's beam from `from` (its muzzle on the chest): at the aim point (sazabi_camera.inc Aim), turned `yaw` deg
// aside about the vertical (the fan); world, unit.
void CannonDir(const Mech& m,const float* from,float yaw,float* out) noexcept {
    float d[3]={m.arms.aim[0]-from[0],m.arms.aim[1]-from[1],m.arms.aim[2]-from[2]};
    float l=Len(d);
    if(l<1.0f){d[0]=std::sin(m.heading);d[1]=0.0f;d[2]=std::cos(m.heading);l=1.0f;}
    const float y=yaw*sazabi::kDeg,c=std::cos(y),s=std::sin(y);
    out[0]=(d[0]*c+d[2]*s)/l;out[1]=d[1]/l;out[2]=(-d[0]*s+d[2]*c)/l;
}
void BeamEnd(const float* from,const float* dir,float range,float* end) noexcept {
    float stop[3],hit[3];
    for(int k=0;k<3;++k)stop[k]=from[k]+dir[k]*range;
    if(MapRay(from,stop,hit)>=0.0f)std::memcpy(end,hit,12); else std::memcpy(end,stop,12);
}

// The five aperture offsets are mirrored about the central cannon bone.
void Port(const Mech& m,int i,float* from) noexcept {
    constexpr float dx[kMegaBeams]={-0.91f,-0.45f,0,0.45f,0.91f};
    const float offset[3]={dx[i],0,0};
    BoneAt(m,sazabi::kCannon,offset,from);
}
void Cannon(Mech& m,unsigned char* v,bool held,bool let,float dt) noexcept {
    Arms& a=m.arms;
    a.cannonCool=std::fmax(0.0f,a.cannonCool-dt);
    float from[3];
    BoneAt(m,sazabi::kCannon,nullptr,from);
    std::memcpy(m.net.state.arms.megaFrom,from,12);
    if(a.megaLeft>0.0f) {   // the fan, steered with the chest
        a.megaLeft-=dt;
        for(int b=0;b<kMegaBeams;++b) {
            float dir[3],end[3];
            float port[3];Port(m,b,port);
            const float fan=0.23f+0.77f*sazabi::Smooth((1-a.megaLeft/kMegaSec)*1.5f);
            CannonDir(m,from,a.megaYaw[b]*fan,dir);
            BeamEnd(port,dir,kMegaRange,end);
            std::memcpy(m.net.state.arms.megaEnd[b],end,12);
            if(a.megaLeft<=0.0f || !RoundSteer(a.mega[b],port,end))RoundDrop(a.mega[b]);
        }
        a.brace=1.0f;
        return;
    }
    if(held && a.swing<0.0f && a.cannonCool<=0.0f && EmcRoundReady(EmcRound::szMega)) {   // charging
        a.charge=std::fmin(1.0f,a.charge+dt/kChargeSec);
        float fwd[3],tip[3];
        CannonDir(m,from,0.0f,fwd);
        for(int k=0;k<3;++k)tip[k]=from[k]+fwd[k]*0.3f;
        std::memcpy(m.net.state.arms.megaEnd[0],tip,12);
        if(!a.glow.obj && EmcRoundReady(EmcRound::szCharge))a.glow=EmcFire(EmcRound::szCharge,v,from,tip,0.0f);
        RoundSteer(a.glow,from,tip);
        RoundSize(a.glow,kGlowThin+(kGlowThick-kGlowThin)*a.charge);
        if(m.driven && !m.npc)SazabiLoop(SzLoop::cannonCharge,from,m.fl.vel,a.charge);
        a.brace=a.charge;
        return;
    }
    RoundDrop(a.glow);
    if(let && a.charge>=kChargeLeast) {   // the fan of beams
        a.megaDamage=Cfg().sazabiCannonDamage*a.charge;
        m.net.state.arms.megaSize=kMegaSize*(0.5f+0.5f*a.charge);
        int fired=0;
        for(int b=0;b<kMegaBeams;++b) {
            float dir[3],end[3];
            a.megaYaw[b]=kMegaFan[b];
            float port[3];Port(m,b,port);
            CannonDir(m,from,a.megaYaw[b]*0.23f,dir);
            BeamEnd(port,dir,kMegaRange,end);
            std::memcpy(m.net.state.arms.megaEnd[b],end,12);
            a.mega[b]=EmcFire(EmcRound::szMega,v,port,end,a.megaDamage);
            if(a.mega[b].obj) {
                ++fired;
                RoundSize(a.mega[b],m.net.state.arms.megaSize);
            }
        }
        if(!fired){a.charge=a.brace=0;return;}
        a.megaLeft=kMegaSec;a.cannonCool=kCannonCool;
        Sfx(m,SzSfx::cannonShot,from);
        Log("SAZABI v=%p mega particle cannon: charge %.0f%%, %.0f a round, %d beams",v,a.charge*100.0f,a.megaDamage,fired);
    }
    a.charge=0.0f;
    a.brace=std::fmax(0.0f,a.brace-3.0f*dt);
}

// Whether every funnel is in its pack and charged (a launch sends them all), and how far the slowest is (0..1, the HUD).
bool FunnelsReady(const Arms& a) noexcept {
    for(const auto& f:a.funnels)if(f.phase!=FunnelPhase::docked || f.recharge>0.0f)return false;
    return true;
}
float FunnelReadiness(const Arms& a) noexcept {
    float most=0.0f;
    for(const auto& f:a.funnels) {
        if(f.phase!=FunnelPhase::docked)return 0.0f;
        most=std::fmax(most,f.recharge);
    }
    return 1.0f-most/sazabi::funnels::kRecharge;
}

// The funnels' flight (sazabi_funnels.h: the games' and the film's), its targets, its beams and sounds. The targets: the
// enemies within kFunnelRange of the mech, in slots an enemy keeps while it lives (an empty slot takes the nearest not in
// one; the slots kept in order, those after an empty one moving up).
void FlyFunnels(Mech& m,unsigned char* v,bool launch,float dt) noexcept {
    namespace fn=sazabi::funnels;
    Arms& a=m.arms;
    const float* r=m.root+12;
    const float body[3]={r[0],r[1]+13.0f,r[2]};
    // Docked weapons only cool down. A scan is needed on launch or in flight.
    const bool go=launch && FunnelsReady(a) && EmcRoundReady(EmcRound::szFunnel);
    bool active=go;
    for(const auto& f:a.funnels)active|=f.phase!=FunnelPhase::docked;
    if(!active) {
        for(auto& f:a.funnels)f.recharge=std::fmax(0.0f,f.recharge-dt);
        return;
    }
    Enemies e{};SeeEnemies(v,body,&e);
    int n=0;
    fn::Target ts[kFunnelSlots]{};
    ObjRef slots[kFunnelSlots]{};
    auto add=[&](int i) {
        if(n>=kFunnelSlots || !e.obj[i])return;
        for(int k=0;k<n;++k)if(slots[k].obj==e.obj[i])return; // one slot per enemy, even with several aim points
        const ObjRef next=ObjRef::Of(e.obj[i]);
        if(!objref::Alive(next))return;
        slots[n]=next;std::memcpy(ts[n].at,e.at[i],12);++n;
    };
    // Prefer the pilot's lock on a fresh launch, then retain live identities.
    if(go && a.lockOn && objref::Alive(a.lockOnTarget))
        for(int i=0;i<e.n;++i)if(a.lockOnTarget.Is(e.obj[i])){add(i);break;}
    for(const auto& held:a.funnelSlot)if(held)
        for(int i=0;i<e.n;++i)if(held.Is(e.obj[i])){add(i);break;}
    for(int i=0;i<e.n && n<kFunnelSlots;++i)add(i);
    for(auto& f:a.funnels) {
        const int previous=f.target;f.target=-1;
        if(previous<0 || previous>=kFunnelSlots)continue;
        const auto& held=a.funnelSlot[previous];
        for(int k=0;k<n;++k)if(held.obj==slots[k].obj && held.ctrl==slots[k].ctrl){f.target=k;break;}
    }
    for(int k=0;k<kFunnelSlots;++k) {
        auto& held=a.funnelSlot[k];
        if(held.obj!=slots[k].obj || held.ctrl!=slots[k].ctrl)held=slots[k];
    }
    float docks[kFunnelCount][3],fwd[3];
    for(int k=0;k<kFunnelCount;++k)DockPoint(m,k,docks[k]);
    Forward(m,fwd);
    fn::Events ev=fn::Step(a.funnels,docks,body,fwd,ts,n,go,dt);
    // The target's height alone cannot account for slopes or a roof under
    // the station. Use the same corrected point for pose, network and muzzle.
    for(auto& f:a.funnels) {
        if(f.phase!=FunnelPhase::station && f.phase!=FunnelPhase::hop && f.phase!=FunnelPhase::transit)continue;
        const float clear=GroundClearance(f.at);
        if(clear==kNoGround || !(clear<3.0f))continue;
        const float rise=3.0f-clear;
        f.at[1]+=rise;f.vel[1]=std::fmax(0.0f,f.vel[1]);
        if(f.phase==FunnelPhase::station && f.target>=0 && f.target<n) {
            f.offset[1]+=rise;
            const float* t=ts[f.target].at;
            const float dir[3]={t[0]-f.at[0],t[1]-f.at[1],t[2]-f.at[2]};
            fn::Look(f,dir);
        }
    }
    if(go)Log("SAZABI v=%p funnels launched at %d enemies",v,n);
    if(ev.launched)Sfx(m,SzSfx::funnelLaunch,docks[0]);
    for(int i=0;i<ev.shots;++i) {
        auto& s=ev.shot[i];
        std::memcpy(s.from,a.funnels[s.funnel].at,12);
        // A ground enemy's lock point may be at its feet. Stop the visibility
        // test at the actual skin; the ray to the centre can run into the floor.
        const int slot=a.funnels[s.funnel].target;
        if(slot<0 || slot>=n)continue;
        const MeleeSurface face=MeleeRay(s.from,s.at);
        if(face.owner==slots[slot].obj)std::memcpy(s.at,face.point,12);
        float wall[3];
        const float obstruction=MapFixedRay(s.from,s.at,wall);
        const float distance=sazabi::VLen(sazabi::Of(s.from)-sazabi::Of(s.at));
        if(!sazabi::assist::Visible(distance,obstruction) && !ExposedPart(s.from,slots[slot].obj,s.at)) {
            fn::Retask(a.funnels[s.funnel],s.funnel,body,ts,n);
            if(Cfg().debug)Log("SAZABI funnel %d blocked %.1f/%.1f m, muzzle y %.1f target y %.1f",
                               s.funnel,obstruction,distance,s.from[1],s.at[1]);
            continue;
        }
        if(!EmcFire(EmcRound::szFunnel,v,s.from,s.at,Cfg().sazabiFunnelDamage).obj) {
            fn::Retask(a.funnels[s.funnel],s.funnel,body,ts,n);
            if(Cfg().debug)Log("SAZABI funnel %d beam creation failed",s.funnel);
            continue;
        }
        Sfx(m,SzSfx::funnelShot,s.from);
        auto& shot=m.net.state.shots[s.funnel];
        if(++shot.sequence==0)++shot.sequence;
        std::memcpy(shot.from,s.from,12);std::memcpy(shot.at,s.at,12);
        m.net.shotAt[s.funnel]=GameMs();m.net.dirty=true;
    }
    if(ev.docked)Sfx(m,SzSfx::funnelDock,docks[0]);
    bool out=false;
    for(const auto& f:a.funnels)out=out || f.phase!=FunnelPhase::docked;
    if(a.funnelsOut && !out)Log("SAZABI v=%p funnels home",v);
    if(!out)for(auto& slot:a.funnelSlot)slot.Reset();
    a.funnelsOut=out;
}

// A nozzle's flame matrix: rows unit, +z `dir` (the way the flame leaves), at `at` (world).
void NozzleMatrix(const float* at,const float* dir,float* out) noexcept {
    const sazabi::M3 r=sazabi::Facing(dir);
    for(int i=0;i<3;++i){for(int k=0;k<3;++k)out[i*4+k]=r.m[i*3+k];out[i*4+3]=0.0f;}
    for(int k=0;k<3;++k)out[12+k]=at[k];
    out[15]=1.0f;
}

// The flames (the user, 2026-10-07: 「飞行时喷气明显不对」, then 「尾焰也没有根据实际喷气孔来」): a Booster flame out of
// each of the model's own nozzles (sazabi_pose.h kNozzles: the legs' big bells, the backpack's, the calves', the rear
// binders', the waist's), carried with its bone as posed, as long and wide as its bell makes it, burning as
// sazabi_flames.h has it (out on its feet, a hover's quarter in the air, a burst at a dash's start, a soft flicker,
// the waist's attitude jets in a fast turn); each flying funnel's small fire behind it.
// Every frame (0 when idle: the flames burn down and their boosters wait for the next burst).
void Flames(Mech& m,const unsigned char* v,float thrust,bool extinguish=false) noexcept {
    alignas(16) float mats[sazabi::kNozzleCount][16];
    float sizes[sazabi::kNozzleCount][2],levels[sazabi::kNozzleCount];
    sazabi::flames::State fs;
    fs.air=m.fl.air;fs.boosting=m.fl.boosting || m.fl.climbing || m.arms.lunging;fs.sinceBurst=m.sinceBurst;fs.yawRate=m.yawRate;fs.t=m.pose.t;
    float main[3]{};
    for(int i=0;i<sazabi::kNozzleCount;++i) {
        const sazabi::Nozzle& z=sazabi::kNozzles[i];
        float at[3],local[3],dir[3];
        BoneAt(m,z.bone,z.at,at);
        sazabi::Apply(z.dir,m.posed.modelRot[z.bone],local);
        DirToWorld(m,local,dir);
        // Gimbal towards aft thrust. At rest the bells follow their limb,
        // but their exhaust should not split sideways with the stance.
        const bool pack=z.bone==sazabi::kBackpack;
        const bool waistJet=z.bone==sazabi::kPelvis;
        if(!waistJet) {
            const float aft[3]={0,fs.boosting ? -0.14f : -0.72f,-1};
            float axis[3];DirToWorld(m,aft,axis);
            sazabi::Store(sazabi::VUnit(sazabi::VLerp(sazabi::Of(dir),sazabi::Of(axis),pack ? 0.64f : 0.88f)),dir);
        }
        NozzleMatrix(at,dir,mats[i]);
        sizes[i][0]=z.flame[0]*(pack ? 1.18f : 0.48f);sizes[i][1]=z.flame[1]*(pack ? 1.12f : 0.84f);
        const int waist=z.bone==sazabi::kPelvis ? (z.at[0]>0.0f ? 1 : -1) : 0;   // the waist's: attitude jets
        levels[i]=extinguish ? 0.0f : sazabi::flames::Level(fs,i,z.burst,waist);
        if(!pack)levels[i]*=z.burst ? 0.50f : 0.72f;
        if(!z.burst) {
            if(levels[i]>0)SazabiExhaust(at,dir,sizes[i][1],levels[i]);
            for(int k=0;k<3;++k)main[k]+=at[k]*0.25f;
        }
    }
    NozzleFlames(v,mats,sazabi::kNozzleCount,sizes,levels,GameMs());
    // the funnels
    float at[8][3],vel[8][3];
    int n=0;
    for(const auto& f:m.arms.funnels) {
        if(extinguish || f.phase==FunnelPhase::docked || f.phase==FunnelPhase::launching || n>=8)continue;
        for(int k=0;k<3;++k){at[n][k]=f.at[k]-f.dir[k]*1.74f;vel[n][k]=f.vel[k];}
        if(Len(f.vel)<1.0f)for(int k=0;k<3;++k)vel[n][k]=f.dir[k];
        ++n;
    }
    FlareFlames(v,at,vel,n,GameMs());
    if(m.driven && !m.npc && thrust>0.05f)SazabiLoop(SzLoop::thrusters,main,m.fl.vel,thrust);
}

// The pose's share: the swing, the guard, the brace, the funnels where they fly (in sz_root's frame).
void ArmsPose(Mech& m,float dt) noexcept {
    sazabi::PoseInput& p=m.pose;
    const Arms& a=m.arms;
    p.swing=a.swing;p.guard=a.guard;p.cannon=a.brace;p.combo=a.combo;
    // Pitch the whole cut down to a low target. This pose channel is replicated.
    // Blend out through recovery so the next cut starts upright.
    std::memset(p.cutTarget,0,sizeof p.cutTarget);
    if(a.axeFocus && a.swing>=0) {
        ToRoot(m,a.axePoint,p.cutTarget);
        const float height=a.axePoint[1]-m.root[13];
        const float level=a.combo==1 ? 14.5f : 11.5f;
        const float blend=sazabi::Smooth(Clamp(a.swing/sazabi::WindEnd(a.combo),0,1))*
            sazabi::Smooth(Clamp((1-a.swing)/(1-sazabi::StrikeEnd(a.combo)),0,1));
        p.lean=Clamp((level-height)*0.048f,-0.31f,0.61f)*blend;
    }
    // the rifle's kick: up within kKickIn of a shot, eased off over kKickOut
    constexpr float kKickIn=0.045f,kKickOut=0.27f;
    const float s=a.rifleSince;
    p.recoil=s<kKickIn ? s/kKickIn : s<kKickIn+kKickOut ? sazabi::Smooth(1.0f-(s-kKickIn)/kKickOut) : 0.0f;
    // the boost dash's pose (a horizontal boost, not a climb), eased in and out
    p.boost+=((m.fl.boosting || a.lunging ? 1.0f : 0.0f)-p.boost)*std::fmin(1.0f,6.0f*dt);
    p.crouch=std::fmax(p.crouch,0.55f*a.brace);
    if(a.axeFocus && a.swing>=0 && !m.fl.air) {
        const float bend=Clamp((10-p.cutTarget[1])/8,0,1);
        const float lower=sazabi::Smooth(a.swing/sazabi::WindEnd(a.combo))*
            sazabi::Smooth((1-a.swing)/(1-sazabi::StrikeEnd(a.combo)));
        p.crouch=std::fmax(p.crouch,bend*lower);
    }
    for(int k=0;k<kFunnelCount;++k) {
        const Funnel& f=a.funnels[k];
        p.funnelOut[k]=m.rootOk && f.phase!=FunnelPhase::docked && f.phase!=FunnelPhase::launching;
        if(!p.funnelOut[k])continue;
        ToRoot(m,f.at,p.funnelAt[k]);
        DirToRoot(m,f.dir,p.funnelDir[k]);
    }
}

// Each action's press, in the log (the user's reports say what was pressed and what came of it: 2026-10-09, no dash,
// no melee, and nothing in the log to tell an unbound key from a dead action).
// The player's only (an NPC pilot's presses are its own logic's, logged by what they do). Its own edges: the features'
// held flags step only when they run (Tomahawk's meleeHeld not without the rig), and a press must be logged once.
void LogPresses(Mech& m,const unsigned char* v,const ArmsInput& in) noexcept {
    const bool now[6]={in.secondary,in.funnels,in.cannon,in.melee,in.guard,in.dash};
    static const char* const kNames[6]={"missiles","funnels","cannon","melee","guard","dash"};
    unsigned char held=0;
    for(int i=0;i<6;++i) {
        const unsigned char bit=static_cast<unsigned char>(1u<<i);
        if(now[i])held|=bit;
        if(now[i] && !(m.arms.pressed&bit) && !m.npc)Log("SAZABI v=%p pressed %s",v,kNames[i]);
    }
    m.arms.pressed=held;
}

// Before the pose: the buttons, the timers, the swing, the guard, the funnels' flight.
void ArmsStep(Mech& m,unsigned char* v,const ArmsInput& in,float dt) noexcept {
    Arms& a=m.arms;
    LogPresses(m,v,in);
    // the special used last (the HUD's readout, the animator's glance at it)
    if(in.secondary && !a.secondaryHeld)a.special=Special::missiles;
    if(in.funnels && !a.funnelHeld)a.special=Special::funnels;
    if(in.cannon && !a.cannonHeld)a.special=Special::cannon;
    // what the animator needs of the buttons (sazabi_anim.h: the tomahawk put away for the rifle, the shield turned for
    // its missiles); this machine's own, never sent
    // a tap is kept until its round leaves: the tomahawk is put away and the rifle raised / the shield turned first
    m.pose.fire=a.rifleAsk.Step(in.primary,dt);
    m.pose.present=a.missileAsk.Step(in.secondary,dt);
    // a hit the shield stopped (SazabiMessage): its clang at the shield, one each kBlockSoundGap at most
    constexpr float kBlockSoundGap=0.12f;
    a.blockSince+=dt;
    if(m.pose.blocks!=a.blocksHeard) {
        a.blocksHeard=m.pose.blocks;
        if(a.blockSince>=kBlockSoundGap && m.rootOk) {
            float at[3];
            BoneAt(m,sazabi::kShield,nullptr,at);
            Sfx(m,SzSfx::shieldBlock,at);
            a.blockSince=0.0f;
        }
    }
    a.guard+=((in.guard ? 1.0f : 0.0f)-a.guard)*std::fmin(1.0f,(in.guard ? 6.0f : 4.0f)*dt);
    const bool launch=in.funnels && !a.funnelHeld;
    a.funnelHeld=in.funnels;
    if(m.rootOk)FlyFunnels(m,v,launch,dt);
    ArmsPose(m,dt);
}

// After the pose (its bones where they are this frame): the guns, the cannon, the flames, the HUD's cue.
void ArmsFire(Mech& m,unsigned char* v,const ArmsInput& in,float thrust,float dt) noexcept {
    Arms& a=m.arms;
    unsigned char* const rifle=HolderWeapon(v,kHolderRifle);
    unsigned char* const missile=HolderWeapon(v,kHolderMissile);
    // each round's sound as it leaves (the trigger is only a request: the weapon keeps its own interval)
    const bool rifleLeft=Watch(rifle,&a.rifleAmmo,&a.rifleSince,dt);
    if(rifleLeft)a.rifleAsk.Shot();
    if(rifleLeft && m.rootOk) {
        float at[3];
        BoneAt(m,sazabi::kMuzzle,nullptr,at);
        Sfx(m,SzSfx::beamShot,at);
    }
    const bool missileLeft=Watch(missile,&a.missileAmmo,&a.missileSince,dt);
    if(missileLeft)a.missileAsk.Shot();
    if(missileLeft && m.rootOk) {
        float at[3];
        BoneAt(m,sazabi::kMissile,nullptr,at);
        Sfx(m,SzSfx::missileLaunch,at);
    }
    // the rifle fires along its barrel: only once the animator has it in hand and up on the aim (the tomahawk put away
    // first); the shield's missiles once it is turned onto the aim
    // (a model without the Sazabi's bones is never posed: nothing to wait for)
    if(a.rifleAsk.On() && a.swing<0.0f && (!m.rigOk || sazabi::RifleReady(m.anim)))Trigger(rifle);
    if(a.missileAsk.On() && a.swing<0.0f && (!m.rigOk || sazabi::ShieldReady(m.anim)))
        Trigger(missile);
    if(m.rootOk) {
        Cannon(m,v,in.cannon,a.cannonHeld && !in.cannon,dt);
        Flames(m,v,thrust);
    }
    a.secondaryHeld=in.secondary;
    a.cannonHeld=in.cannon;
    // the reticle's point: Aim (sazabi_camera.inc), before the pose
    float point[3],progress=0.0f;
    const int lock=missile ? WeaponLock(missile,point,&progress) : 0;
    a.hasLock=lock==2;
    a.lockProgress=lock==2 ? 1.0f : lock==1 ? progress : 0.0f;
    if(lock)std::memcpy(a.lock,point,12);
    a.missiles=missile ? At<std::int32_t>(missile,kWeaponAmmo) : 0;
}

// A footstep each time a foot comes down on its feet (the animator's step plants it), and the cue.
void Footsteps(Mech& m) noexcept {
    for(int side=0;side<2;++side) {
        const bool planted=m.anim.planted[side];
        const bool down=planted && !m.fl.air && m.posed.gaitW>0.2f;
        if(down && !m.arms.stance[side] && m.rootOk) {
            float at[3];
            BoneAt(m,side==0 ? sazabi::kFootL : sazabi::kFootR,nullptr,at);
            Sfx(m,SzSfx::footstep,at);
        }
        m.arms.stance[side]=planted || m.fl.air;
    }
}

SazabiCue cue{};
stepfresh::Step cueStep=0;   // the step PublishCue ran in (step_fresh.h): the player's Sazabi's input, every step
void PublishCue(const Mech& m) noexcept {
    const Arms& a=m.arms;
    SazabiCue c{};
    c.firstPerson=m.vehicle && FirstPersonVehicleView(m.vehicle,0);
    c.heading=m.heading;
    c.comboStep=a.swing>=0 ? a.combo+1 : 0;
    c.axeCharge=a.heavy ? 1.0f : a.chargingAxe && a.axeHeld>=kAxeHoldAt ? a.axeHeld/kAxeChargeSec : 0;
    c.unlimited=Cfg().sazabiUnlimitedFlight;
    c.thruster=m.fl.gauge;
    c.rifleReady=Clamp(a.rifleSince/kRifleInterval,0.0f,1.0f);
    c.missiles=a.missiles;
    c.missileReady=Clamp(a.missileSince/kMissileInterval,0.0f,1.0f);
    c.missileLock=a.lockProgress;
    c.cannonCharge=a.charge;
    c.cannonReady=1.0f-a.cannonCool/kCannonCool;
    int out=0;
    for(const auto& f:a.funnels)out+=f.phase!=FunnelPhase::docked;
    c.funnelsOut=out;
    c.funnelReady=FunnelReadiness(a);
    c.guard=a.guard>0.5f;c.swinging=a.swing>=0.0f;c.air=m.fl.air;
    c.hasAim=a.hasAim;std::memcpy(c.aim,a.aim,12);
    c.hasLock=a.hasLock;std::memcpy(c.lock,a.lock,12);
    c.altitude=m.fl.air && m.feetClear!=kNoGround ? std::fmax(0.0f,m.feetClear) : 0.0f;
    c.speed=std::sqrt(m.fl.vel[0]*m.fl.vel[0]+m.fl.vel[2]*m.fl.vel[2]);
    c.climb=m.fl.vel[1];
    c.boosting=m.fl.boosting || m.fl.climbing || a.lunging;
    c.overheat=m.fl.overheat;
    c.special=static_cast<int>(a.special);
    c.keys=m.vehicle && SeatCount(m.vehicle)>0 && At<unsigned char>(SeatAt(m.vehicle,0),kSeatPad)==0;
    c.aimRange=a.aimRange;c.aimHit=a.aimHit;c.centred=a.centred;
    c.hasAssist=a.hasAssist && (a.hasAim || a.lockOn);std::memcpy(c.assist,a.assist,12);
    c.lockOn=a.lockOn && a.hasAssist;
    c.impact=a.hitStop>0;
    c.axeFocus=a.axeFocus && (!a.struck || c.impact);
    if(c.axeFocus){c.hasAssist=true;std::memcpy(c.assist,a.axePoint,12);}
    cue=c;cueStep=stepfresh::Now();
}
