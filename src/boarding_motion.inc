// Included in allclass.cpp. Ride entry and the human's model upload run in scene order.
// Keep no owning pointers. Never follow a cached participant after the callback returns.
namespace access {
using Show=void(__fastcall*)(void*,bool);
using Upload=void(__fastcall*)(void*,const float*);
using Rings=void(__fastcall*)(void*,void*);
constexpr unsigned kShow=0x6C04B0,kUpload=0x1100B90,kRings=0xF8EF0;
struct Transit {
    const void* seat=nullptr;
    const void* vehicle=nullptr;
    const void* control=nullptr;
    ULONGLONG start=0;
    accessmotion::Move path{};
    bool hidden=false,leaving=false,enclosed=false;
    float origin[3]{};
    bool pending=true;
};
std::unordered_map<unsigned char*,Transit> moves;
bool active=false;

void __fastcall Enter(void* model,bool visible) {
    auto* human=static_cast<unsigned char*>(model)-0x860;
    moves.erase(human);
    if(auto* c=accessmotion::For(human);c && c->committing && c->seat==At<const void*>(human,kRiderSeat)){
        reinterpret_cast<Show>(image+kShow)(model,visible);
        return;
    }
    if(active && Cfg().enabled && At<const void*>(human,kRiderSeat) && At<const void*>(human,kRiderVehicle)){
        const auto* v=At<const void*>(human,0x1548);
        auto& m=moves[human];
        m.start=GameMs();
        m.seat=At<const void*>(human,kRiderSeat);m.vehicle=v;
        m.control=At<const void*>(human,kRiderVehicle);
        m.enclosed=m.hidden=!visible;
        m.path.profile=accessmotion::Choose(VehicleClassName(v),At<std::uint32_t>(human,kRiderClass));
        std::memcpy(m.origin,human+0x90,sizeof(m.origin));
        visible=true;
    }
    reinterpret_cast<Show>(image+kShow)(model,visible);
}

void __fastcall Exit(void* model,bool visible) {
    auto* human=static_cast<unsigned char*>(model)-0x860;
    moves.erase(human);
    if(active && Cfg().enabled && !human[0x2E8]) {
        auto& m=moves[human];
        m.start=GameMs();
        m.leaving=true;
        const auto* vehicle=At<const void*>(human,0x1548);
        const auto* seat=At<const unsigned char*>(human,kRiderSeat);
        m.vehicle=vehicle;m.seat=seat;m.control=At<const void*>(human,kRiderVehicle);
        m.enclosed=seat && Readable(seat+0x254,1) && !seat[0x254];
        m.path.profile=accessmotion::Choose(vehicle && Readable(vehicle,8) ? VehicleClassName(vehicle) : nullptr,
                                            At<std::uint32_t>(human,kRiderClass));
        m.path.profile.seconds*=0.68f;
        std::memcpy(m.origin,human+0x610,sizeof(m.origin));
    }
    reinterpret_cast<Show>(image+kShow)(model,visible);
}

// SetWorld composes the owning local records into their children synchronously.
// Restore the locals before the next CAS evaluation so no offset accumulates.
struct Articulation {
    struct Edit { unsigned char* rec; float local[16]; std::int32_t dirty; };
    Edit edits[8]{};
    int used=0;
    static void Turn(float* local,int a,int b,float angle) noexcept {
        const float c=std::cos(angle),s=std::sin(angle);
        for(int i=0;i<3;++i){
            float& x=local[a*4+i];float& y=local[b*4+i];
            const float keep=x;
            x=x*c+y*s;y=y*c-keep*s;
        }
    }
    void Bend(const unsigned char* inst,const wchar_t* name,float angle,bool leg,float swing=0.f) noexcept {
        auto* rec=BoneRecord506(inst,name);
        if(!rec || used>=8)return;
        auto& edit=edits[used++];
        edit.rec=rec;edit.dirty=At<std::int32_t>(rec,8);
        auto* local=reinterpret_cast<float*>(rec+kBoneLocal506);
        std::memcpy(edit.local,local,64);
        Turn(local,leg ? 0 : 1,leg ? 1 : 2,angle);
        if(swing!=0.f)Turn(local,1,2,swing);
        Put<std::int32_t>(rec,8,1);
    }
    void Apply(const unsigned char* inst,const Transit& m,float phase) noexcept {
        for(int i=0;i<2;++i){
            const bool left=i==0;
            wrists[i]=BoneRecord506(inst,left ? L"te_l" : L"te_r");
            const auto a=accessmotion::Pose(m.path.profile.action,left,m.leaving ? 1.f-phase : phase);
            Bend(inst,left ? L"momo_l" : L"momo_r",a.thigh,true,a.swing);
            Bend(inst,left ? L"sune_l" : L"sune_r",a.knee,true);
            Bend(inst,left ? L"jowan0_l" : L"jowan0_r",a.shoulder,false);
            Bend(inst,left ? L"kawan0_l" : L"kawan0_r",a.elbow,false);
        }
    }
    static fpview::M4 World(const unsigned char* rec) noexcept {
        fpview::M4 m{};
        std::memcpy(m.m,rec+kBoneWorld506,64);
        return m;
    }
    static void LocalRotation(unsigned char* rec,const fpview::M4& m) noexcept {
        // Preserve each class's actual bone lengths and all translation channels.
        for(unsigned i=0;i<3;++i)std::memcpy(rec+kBoneLocal506+i*16,m.m+i*4,12);
    }
    bool Hands(const float* base,const float* target,const float* grips,float phase,
               accessmotion::Action action) noexcept {
        if(used!=8 || phase<=0.f || phase>=1.f)return false;
        bool changed=false;
        for(int side=0;side<2;++side){
            const bool left=side==0;
            const float sign=left ? 1.f : -1.f;
            const float amount=action==accessmotion::Action::mount ?
                accessmotion::Smooth(phase*3.f) : accessmotion::Pulse(phase,left ? 0.f : 0.12f,
                                                                      left ? 0.31f : 0.52f,0.96f);
            if(amount<=0.f)continue;
            auto* upper=edits[side*4+2].rec;
            auto* fore=edits[side*4+3].rec;
            const auto shoulder=World(upper),elbow=World(fore);
            auto* hand=wrists[side];
            if(!hand)continue;
            const auto wrist=World(hand);
            float aim[3],pole[3];
            for(int j=0;j<3;++j){
                // Contact relative to the moving entrance, with native grip positions on bikes.
                const float extent=shoulder.m[12+j]+base[8+j]*0.34f+base[j]*(sign*0.10f);
                const float rung=extent+base[4+j]*(0.14f-0.34f*phase);
                const float point=grips ? grips[3*side+j] : rung+(target[12+j]-base[12+j])*0.075f;
                aim[j]=wrist.m[12+j]+(point-wrist.m[12+j])*amount;
                pole[j]=base[j]*sign*0.64f-base[4+j];
            }
            fpview::M4 foreDelta{},upperDelta{},inverse{},parentInv{};
            // Reverse the chain: the shoulder stays fixed and only the requested wrist is clamped.
            if(!fpview::ArmChainTo(wrist.m+12,elbow.m+12,shoulder.m+12,shoulder.m+12,aim,pole,
                                   &foreDelta,&upperDelta))continue;
            fpview::M4 local{};
            std::memcpy(local.m,upper+kBoneLocal506,64);
            if(!fpview::InverseAffine(shoulder,&inverse))continue;
            parentInv=fpview::Mul(inverse,local);
            const auto newUpper=fpview::Mul(shoulder,upperDelta);
            const auto newFore=fpview::Mul(elbow,foreDelta);
            if(!fpview::InverseAffine(newUpper,&inverse))continue;
            const auto a=fpview::Mul(newUpper,parentInv),b=fpview::Mul(newFore,inverse);
            if(!fpview::Finite(a) || !fpview::Finite(b))continue;
            LocalRotation(upper,a);
            LocalRotation(fore,b);
            changed=true;
        }
        return changed;
    }
    const unsigned char* wrists[2]{};
    ~Articulation(){
        while(used){
            const auto& edit=edits[--used];
            std::memcpy(edit.rec+kBoneLocal506,edit.local,64);
            Put<std::int32_t>(edit.rec,8,edit.dirty);
        }
    }
};

void PublishEnergy(unsigned char* human,unsigned char* inst) noexcept {
    if(!Cfg().enabled || !Cfg().gpuFx || At<unsigned>(human,kRiderClass)!=2 || human[0x2E8])return;
    const auto* l=BoneRecord506(inst,L"e41_arc_l");
    if(!l)return;
    const auto* r=BoneRecord506(inst,L"e41_arc_r");
    if(!r)return;
    float pulse=0;
    if(const auto* c=accessmotion::For(human)){
        const float t=static_cast<float>(GameMs()-c->start)/(1000.f*c->profile.seconds);
        pulse=accessmotion::Pulse(t,0.f,0.2f,0.78f);
    }
    const auto* booster=pulse>0.f ? BoneRecord506(inst,L"booster_center") : nullptr;
    const bool thrust=human[0xD77] || pulse>0.05f;
    wingenergy::Update(human,At<const void*>(inst,kInstBones506),
        reinterpret_cast<const float*>(l+kBoneWorld506),reinterpret_cast<const float*>(r+kBoneWorld506),thrust,
        booster ? reinterpret_cast<const float*>(booster+kBoneWorld506) : nullptr,pulse);
}

void __fastcall Model(void* model,const float* world) {
    auto* human=static_cast<unsigned char*>(model)-0x900;
    const auto set=[&](void* instance,const float* pose){
        reinterpret_cast<Upload>(image+kUpload)(instance,pose);
        if(At<unsigned>(human,kRiderClass)!=2)return;
        const auto* seat=At<const unsigned char*>(human,kRiderSeat);
        if(!seat || moves.find(human)!=moves.end() || (Readable(seat+0x254,1) && seat[0x254]))
            PublishEnergy(human,static_cast<unsigned char*>(instance));
    };
    const auto climb=[&](const Transit& m,const float* base,const float* target,float t,const float* grips){
        Articulation joints;
        joints.Apply(static_cast<const unsigned char*>(model),m,t);
        reinterpret_cast<Upload>(image+kUpload)(model,base);
        if(joints.Hands(base,target,grips,m.leaving ? 1.f-t : t,m.path.profile.action))
            reinterpret_cast<Upload>(image+kUpload)(model,base);
        PublishEnergy(human,static_cast<unsigned char*>(model));
    };
    if(const auto* c=accessmotion::For(human);c && !c->committing && !human[0x2E8]){
        Transit approach{};
        const float t=static_cast<float>(GameMs()-c->start)/(1000.f*c->profile.seconds);
        approach.path=c->approach;
        alignas(16) float poseWorld[16];
        approach.path.Draw(poseWorld,c->destination,t,c->enclosed);
        climb(approach,poseWorld,c->destination,t,c->hasGrips ? c->grips : nullptr);
        return;
    }
    auto it=moves.find(human);
    if(it==moves.end()){set(model,world);return;}
    auto& m=it->second;
    const bool riding=At<const void*>(human,kRiderSeat)==m.seat &&
                      At<const void*>(human,kRiderVehicle)==m.control;
    const auto now=GameMs();
    const float phase=static_cast<float>(now-m.start)/(1000.f*m.path.profile.seconds);
    if((m.leaving ? !At<const void*>(human,kRiderSeat) : riding) && !human[0x2E8] &&
       Cfg().enabled && phase<1.f && (!m.pending || m.path.Start(m.origin,world,m.path.profile))){
        m.pending=false;
        alignas(16) float animated[16];
        m.path.Draw(animated,world,phase,m.enclosed,m.leaving);
        climb(m,animated,world,phase,nullptr);
        return;
    }
    if(m.hidden && riding)reinterpret_cast<Show>(image+kShow)(human+0x860,false);
    moves.erase(it);
    set(model,world);
}

// V512 and V513: the driver enters from negative model X (door_r).
// Passengers use the open bed. The missile covers on V614 are not cab doors.
void __fastcall CarWorld(void* inst,const float* world){
    auto build=reinterpret_cast<Upload>(image+kUpload);
    auto* v=static_cast<unsigned char*>(inst)-kModelInst506;
    if(!active || !Cfg().enabled || !SeatCount(v)){build(inst,world);return;}
    const auto* driver=SeatAt(v,0);
    float phase=-1.f;
    for(const auto& c:accessmotion::claims)if(c.rider && c.vehicle==v && c.seat==driver){
        phase=static_cast<float>(GameMs()-c.start)/(1000.f*c.profile.seconds);
        break;
    }
    if(phase<0.f)for(const auto& item:moves){
        const auto& m=item.second;
        if(m.vehicle!=v || m.seat!=driver || m.control!=At<const void*>(v,kSelfCtrl))continue;
        phase=static_cast<float>(GameMs()-m.start)/(1000.f*m.path.profile.seconds);
        break;
    }
    if(!(phase>=0.f && phase<1.f)){build(inst,world);return;}
    auto* door=BoneRecord506(static_cast<const unsigned char*>(inst),L"door_r");
    if(!door){build(inst,world);return;}
    auto* local=reinterpret_cast<float*>(door+kBoneLocal506);
    float rest[16];
    std::memcpy(rest,local,64);
    const auto flag=At<std::int32_t>(door,8);
    const float open=accessmotion::Smooth(phase/0.24f)*accessmotion::Smooth((1.f-phase)/0.26f);
    Articulation::Turn(local,2,0,1.25f*open);
    if(Cfg().debug && open>0.98f){
        static ULONGLONG logged=0;
        const auto now=GameMs();
        if(now-logged>850){
            Log("BOARDING cab door_r v=%p open=%.2f phase=%.2f",v,open,phase);
            logged=now;
        }
    }
    Put<std::int32_t>(door,8,1);
    build(inst,world);
    std::memcpy(local,rest,64);
    Put<std::int32_t>(door,8,flag);
}

void __fastcall Draw(void* rings,void* ctx) {
    if(!active || !Cfg().enabled || !EntranceHudReady())
        reinterpret_cast<Rings>(image+kRings)(rings,ctx);
}

bool Install() noexcept {
    const unsigned char upload[]={0x48,0x8D,0x8E,0,9,0,0,0x48,0x8D,0x96,0xE0,5,0,0,0xE8,0x6B,0xB3,0xB8,0};
    const unsigned char rings[]={0x48,0x8D,0x8B,0x60,6,0,0,0x49,0x8B,0xD6,0xE8,0x49,0x15,0,0};
    const unsigned char hide[]={0x33,0xD2,0xE8,0x0C,0x56,0x14,0};
    const unsigned char exitPose[]={0x48,0x8D,0x8F,0x60,8,0,0,0xB2,1,0xE8,0xC3,0x52,0x14,0};
    if(!Matches(0x575812,upload,sizeof(upload)) || !Matches(0xF7998,rings,sizeof(rings)) ||
       !Matches(0x57AE9D,hide,sizeof(hide)) || !Matches(0x57B1DF,exitPose,sizeof(exitPose)))return false;
    const auto hook=[](unsigned at,unsigned target,void* fn){
        bool changed=false;
        return RedirectCall(image+at,image+target,fn,changed);
    };
    active=hook(0x575820,kUpload,reinterpret_cast<void*>(&Model)) &&
           hook(0x57AE75,kShow,reinterpret_cast<void*>(&Enter)) &&
           hook(0x57AE9F,kShow,reinterpret_cast<void*>(&Enter)) &&
           hook(0x57B1E8,kShow,reinterpret_cast<void*>(&Exit)) &&
           hook(0xF79A2,kRings,reinterpret_cast<void*>(&Draw));
    constexpr unsigned char car[]={0x48,0x8D,0x53,0x60,0x48,0x8D,0x8B,0xE0,0x0E,0,0,0xE8,0x87,0x64,0xAA,0};
    const bool doors=active && Matches(0x65A6F9,car,sizeof(car)) &&
                     hook(0x65A704,kUpload,reinterpret_cast<void*>(&CarWorld));
    Log("BOARDING carriage door=%d",doors);
    accessmotion::installed=active;
    return active;
}
}
