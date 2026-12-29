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

#if defined(EDF6VehicleCrew_EXPORTS)
// The stock dismount clears the seat pointer before restoring the character.
// Bind the vehicle while it still owns the seat. Never reuse a cached world
// transform after the vehicle has moved or been destroyed.
struct Driver {
    WeakRef vehicle;
    const void* owner=nullptr;
    accessmotion::Claim route{};
};
std::unordered_map<unsigned char*,Driver> drivers;
// Scene callbacks and the origin handoff run on the game thread. The
// approach path itself is seat-local. Move only its world-space inputs.
edf::OriginShiftHook boardingShift([](const float* off) noexcept {
    const auto moveClaim=[off](accessmotion::Claim& c) {
        edf::AddOffset(c.origin,off);
        edf::AddOffset(c.destination+12,off);
        if(c.hasGrips){edf::AddOffset(c.grips,off);edf::AddOffset(c.grips+3,off);}
    };
    for(auto& c:accessmotion::claims)if(c.rider)moveClaim(c);
    for(auto& pair:drivers)moveClaim(pair.second.route);
    for(auto& pair:moves)edf::AddOffset(pair.second.origin,off);
});
void RememberDriver(unsigned char* h){
    drivers.erase(h);
    auto* vehicle=At<const unsigned char*>(h,0x1548);
    if(!active || !Cfg().enabled || !vehicle)return;
    accessmotion::Claim c{};
    c.seat=At<const void*>(h,kRiderSeat);
    if(!ReadDriverEntrance(c,vehicle,h,true))return;
    auto& d=drivers[h];
    d.owner=At<const void*>(h,kSelfCtrl);
    d.vehicle=ObjRef::Of(vehicle);
    d.route=c;
}
#endif

void __fastcall Enter(void* model,bool visible) {
    auto* human=static_cast<unsigned char*>(model)-0x860;
    moves.erase(human);
#if defined(EDF6VehicleCrew_EXPORTS)
    RememberDriver(human);
#endif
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
#if defined(EDF6VehicleCrew_EXPORTS)
        if(const auto it=drivers.find(human);it!=drivers.end())m.path.profile=it->second.route.profile;
#endif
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
#if defined(EDF6VehicleCrew_EXPORTS)
        auto driver=drivers.find(human);
        if(driver!=drivers.end() && driver->second.owner==At<const void*>(human,kSelfCtrl) &&
           objref::Alive(driver->second.vehicle)){
            const auto& d=driver->second;
            m.vehicle=d.vehicle.obj;m.control=d.vehicle.ctrl;m.seat=d.route.seat;
            m.path.profile=d.route.profile;
            m.enclosed=m.path.profile.route!=accessmotion::Route::saddle;
        }
#endif
        m.path.profile.seconds*=0.78f;
        std::memcpy(m.origin,human+0x610,sizeof(m.origin));
    }
    reinterpret_cast<Show>(image+kShow)(model,visible);
}

struct Articulation {
    static void Turn(float* local,int a,int b,float angle) noexcept {
        const float c=std::cos(angle),s=std::sin(angle);
        for(int i=0;i<3;++i){
            float& x=local[a*4+i];float& y=local[b*4+i];
            const float keep=x;
            x=x*c+y*s;y=y*c-keep*s;
        }
    }
};

fpview::M4 Snapshot(unsigned char* human,unsigned char* inst,const float* base,const float* target,const Transit& m,float t,const float* grips) noexcept {
    boardrig::Sample s{};
    s.tick=stepfresh::Now();s.instance=inst;
    const auto* records=At<const unsigned char*>(inst,kInstBones506);
    if(!records)return fpview::Identity();
    s.records=records;s.phase=m.leaving ? 1.f-t : t;s.action=m.path.profile.action;s.hidden=m.enclosed;
    s.fromSide=m.path.local[0];s.route=m.path.profile.route;
    std::memcpy(s.frame.m,base,64);std::memcpy(s.fixture.m,target,64);
    if(grips){s.hasGrips=true;std::memcpy(s.grips,grips,24);}
    const auto index=[&](const wchar_t* name){
        auto* rec=BoneRecord506(inst,name);
        return rec ? static_cast<int>((rec-records)/0x110) : -1;
    };
    s.hip=index(L"koshi");
    s.leg[0]={index(L"momo_l"),index(L"sune_l"),index(L"ashi_l")};
    s.leg[1]={index(L"momo_r"),index(L"sune_r"),index(L"ashi_r")};
    s.arm[0]={index(L"jowan0_l"),index(L"kawan0_l"),index(L"te_l")};
    s.arm[1]={index(L"jowan0_r"),index(L"kawan0_r"),index(L"te_r")};
    const auto* list=At<const unsigned char* const*>(human,0x1950);
    const auto count=At<std::uint64_t>(human,0x1960);
    if(list && count<=32 && Readable(list,count*8))
        for(std::uint64_t i=0;i<count && i<12;++i)if(list[i])s.weapons[i]=list[i]+0xF30;
    boardrig::Publish(s);
    if(s.hip<0)return fpview::Identity();
    return boardrig::Chest(s,reinterpret_cast<const float*>(records+0x110*s.hip+kBoneWorld506+48));
}

#if defined(EDF6VehicleCrew_EXPORTS)
void LoadWingProfile() noexcept {
    wchar_t path[MAX_PATH]{};
    if(wcscpy_s(path,ConfigPath()))return;
    auto* dot=std::wcsrchr(path,L'.');
    if(!dot || wcscpy_s(dot,MAX_PATH-static_cast<std::size_t>(dot-path),L".wing41.ini"))return;
    const auto read=[&](const wchar_t* section,wingenergy::Profile& p){
        const auto num=[&](const wchar_t* key,float lo,float hi,float& out){
            wchar_t text[80]{};
            GetPrivateProfileStringW(section,key,L"",text,80,path);
            wchar_t* end=nullptr;
            out=std::wcstof(text,&end);
            return end!=text && !*end && out>=lo && out<=hi;
        };
        p.source=GetPrivateProfileIntW(section,L"ColorSource",0,path);
        p.iterations=GetPrivateProfileIntW(section,L"Iterations",0,path);
        wchar_t rgba[128]{};
        GetPrivateProfileStringW(section,L"RGBA",L"",rgba,128,path);
        if(swscanf_s(rgba,L"%f,%f,%f,%f",p.rgba,p.rgba+1,p.rgba+2,p.rgba+3)!=4)return false;
        for(float x:p.rgba)if(!(x>=0.f && x<=16.f))return false;
        return p.iterations>=1 && p.iterations<=32 && p.source>=0 && p.source<=2 &&
            num(L"LinkLength",.001f,.30f,p.length) && num(L"RootWidth",.001f,.5f,p.width) &&
            num(L"TipWidth",0.f,.5f,p.tip) && num(L"Pulse",0.f,8.f,p.pulse) &&
            num(L"Launch",0.f,1.f,p.launch) && num(L"Inertia",0.f,1.f,p.inertia) &&
            num(L"Gravity",0.f,.1f,p.gravity) && num(L"Drag",0.f,1.f,p.drag) &&
            num(L"Noise",0.f,1.f,p.noise) && num(L"Decay",0.f,1.f,p.decay) &&
            num(L"Carry",0.f,1.f,p.carry);
    };
    wingenergy::Profiles cfg{};
    cfg.loaded=read(L"Ground",cfg.ground) && read(L"Flight",cfg.flight);
    wingenergy::settings=cfg;
    if(!cfg.loaded)Log("WING41 missing or invalid .wing41.ini, emitter off");
    else if(Cfg().debug)Log("WING41 profile ground=%d flight=%d lengths=%.3f/%.3f",cfg.ground.source,
                           cfg.flight.source,cfg.ground.length,cfg.flight.length);
}
#endif

void PublishEnergy(unsigned char* human,unsigned char* inst,const fpview::M4* bend=nullptr) noexcept {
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
    if(!wingenergy::settings.loaded)return;
    auto style=thrust ? wingenergy::settings.flight : wingenergy::settings.ground;
#if defined(EDF6VehicleCrew_EXPORTS)
    if(style.source && IsPlayer(human)){
        float rgb[3]{};
        if(Outfit41WingChip(At<int>(human,enemy_control::kHumanLocalPad),style.source,rgb)){
            const float peak=std::fmax(.001f,std::fmax(style.rgba[0],std::fmax(style.rgba[1],style.rgba[2])));
            const float scale=peak/std::fmax(.01f,std::fmax(rgb[0],std::fmax(rgb[1],rgb[2])));
            for(int k=0;k<3;++k)style.rgba[k]=fpview::Clamp(rgb[k]*scale,0.f,16.f);
        }
    }
#endif
    const auto anchor=[&](const unsigned char* rec){
        fpview::M4 mat;
        std::memcpy(mat.m,rec+kBoneWorld506,64);
        return bend ? fpview::Mul(mat,*bend) : mat;
    };
    const auto a=anchor(l),b=anchor(r),unit=booster ? anchor(booster) : fpview::Identity();
    const auto* records=At<const unsigned char*>(inst,kInstBones506);
    const auto slot=[&](const unsigned char* rec){return rec ? static_cast<int>((rec-records)/0x110) : -1;};
    wingenergy::Update(human,records,a.m,b.m,thrust,booster ? unit.m : nullptr,pulse,slot(l),slot(r),slot(booster),&style);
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
        reinterpret_cast<Upload>(image+kUpload)(model,base);
        const auto bend=Snapshot(human,static_cast<unsigned char*>(model),base,target,m,t,grips);
        PublishEnergy(human,static_cast<unsigned char*>(model),&bend);
    };
    if(const auto* c=accessmotion::For(human);c && !c->committing && !human[0x2E8]){
        Transit approach{};
        const float t=static_cast<float>(GameMs()-c->start)/(1000.f*c->profile.seconds);
        approach.path=c->approach;approach.enclosed=c->enclosed;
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
#if defined(EDF6VehicleCrew_EXPORTS)
    auto driver=drivers.find(human);
    if(driver!=drivers.end() && phase<1.f && (m.leaving || riding) && Cfg().enabled && !human[0x2E8]){
        auto& d=driver->second;
        if(d.owner==At<const void*>(human,kSelfCtrl) && objref::Alive(d.vehicle) &&
           ReadDriverEntrance(d.route,d.vehicle.Obj(),human,false)){
            auto& c=d.route;
            if(m.pending){
                m.path.profile=c.profile;
                if(m.leaving)m.path.profile.seconds*=.78f;
                const float* origin=m.leaving ? world+12 : m.origin;
                m.pending=!m.path.Start(origin,c.destination,m.path.profile);
            }
            if(!m.pending){
                alignas(16) float actual[16];
                m.path.Draw(actual,c.destination,phase,m.enclosed,m.leaving);
                climb(m,actual,c.destination,phase,c.hasGrips ? c.grips : nullptr);
                return;
            }
        }
    }
    if(m.leaving && driver!=drivers.end())drivers.erase(driver);
#endif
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
    const float open=accessmotion::Open(phase);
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
#if defined(EDF6VehicleCrew_EXPORTS)
    LoadWingProfile();
#endif
    accessmotion::installed=active;
    return active;
}
}
