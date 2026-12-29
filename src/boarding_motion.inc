// Included in allclass.cpp. Ride entry and the human's model upload run in scene order.
// Keep no owning pointers. Never follow a cached participant after the callback returns.
namespace access {
using Show=void(__fastcall*)(void*,bool);
using Upload=void(__fastcall*)(void*,const float*);
using Rings=void(__fastcall*)(void*,void*);
constexpr unsigned kShow=0x6C04B0,kUpload=0x1100B90,kRings=0xF8EF0;
struct Transit {
    const void* seat=nullptr;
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
    if(active && Cfg().enabled && At<const void*>(human,kRiderSeat) && At<const void*>(human,kRiderVehicle)){
        const auto* v=At<const void*>(human,0x1548);
        auto& m=moves[human];
        m.start=GameMs();
        m.seat=At<const void*>(human,kRiderSeat);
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
            const auto a=accessmotion::Pose(m.path.profile.action,left,m.leaving ? 1.f-phase : phase);
            Bend(inst,left ? L"momo_l" : L"momo_r",a.thigh,true,a.swing);
            Bend(inst,left ? L"sune_l" : L"sune_r",a.knee,true);
            Bend(inst,left ? L"jowan0_l" : L"jowan0_r",a.shoulder,false);
            Bend(inst,left ? L"kawan0_l" : L"kawan0_r",a.elbow,false);
        }
    }
    ~Articulation(){
        while(used){
            const auto& edit=edits[--used];
            std::memcpy(edit.rec+kBoneLocal506,edit.local,64);
            Put<std::int32_t>(edit.rec,8,edit.dirty);
        }
    }
};

void __fastcall Model(void* model,const float* world) {
    auto* human=static_cast<unsigned char*>(model)-0x900;
    auto set=reinterpret_cast<Upload>(image+kUpload);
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
        Articulation pose;
        pose.Apply(static_cast<const unsigned char*>(model),m,phase);
        set(model,animated);
        return;
    }
    if(m.hidden && riding)reinterpret_cast<Show>(image+kShow)(human+0x860,false);
    moves.erase(it);
    set(model,world);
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
    return active;
}
}
