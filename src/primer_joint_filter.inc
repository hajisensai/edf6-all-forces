// Steel Tide diagnostic only. A death is handled on the game thread by
// jet::Release. Never keep a body, group or world across calls or missions.
namespace jointtrial {
using namespace primerfilter;
struct Snapshot {
    const unsigned char* world=nullptr;
    void* wrappers[primerfilter::kBodies]{};
    Part parts[primerfilter::kBodies]{};
    unsigned group=0,index=0;
    const char* stage="identity";
};

bool MarkMatches(Role role,float mark) noexcept {
    return (role==Role::centipede && mark==7012.f) || (role==Role::dragonfly && mark==7013.f) ||
           (role==Role::hawkmoth && mark==7031.f) || (role==Role::emperor && mark==7032.f) ||
           (role==Role::butterfly && mark==7033.f);
}
bool Bound(const Snapshot& s,unsigned i) noexcept {
    const auto* wrapper=s.wrappers[i];
    if(!wrapper || At<unsigned>(wrapper,0xF0)!=s.parts[i].id)return false;
    const auto* system=At<const unsigned char*>(wrapper,0x100);
    if(!system || At<const void*>(system,0x58)!=s.world)return false;
    const auto id=s.parts[i].id;
    const auto index=id&0xFFFFFFu;
    if(!id || index==0xFFFFFFu || index>=At<unsigned>(s.world,0x40))return false;
    const auto* b=At<const unsigned char*>(s.world,0x38)+std::size_t{index}*0xB0;
    return At<unsigned>(b,0x50)==id && (At<unsigned>(b,0x54)&7u)==2u;
}
bool MatchesInfo(const Snapshot& s,unsigned i,unsigned info) noexcept {
    __try {return Bound(s,i) && collisiongroup::Info(s.wrappers[i])==info;}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool Set(const Snapshot& s,unsigned i,unsigned info) noexcept {
    __try {
        if(!Bound(s,i))return false;
        collisiongroup::SetInfo(s.wrappers[i],info);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool Inspect(const Jet& j,Snapshot& s) noexcept {
    __try {
        const auto* v=j.Vehicle();
        if(At<const void*>(v,0)!=image+kVt506 || v[kDead]!=1 || !MarkMatches(j.role,At<float>(v,0x162C)))return false;
        s.stage="mode";
        if(!SteelTideActive() || !ConfirmedOfflineSession())return false;
        s.stage="profile";
        if(!collisiongroup::NativeMatches())return false;
        const auto* global=At<const unsigned char*>(image,0x20B2958);
        const auto* world=global ? At<const unsigned char*>(global,0x68) : nullptr;
        const auto* filter=collisiongroup::Filter();
        if(!world || !filter || At<const void*>(world,0x20)!=image+0x18BC9C0 ||
           At<const void*>(world,0x18)!=image+0x18BC740 || At<const void*>(image,0x18BC740+35*8)!=image+0xE4F8D0 ||
           At<const void*>(world,0x4D8)!=filter || At<const void*>(filter,0)!=image+0x18BBFC0 ||
           At<const void*>(image,0x18BBFC0+3*8)!=image+0xD93250)return false;
        s.world=world;
        s.stage="topology";
        const auto* rig=v+0x1320;
        const auto* bodies=At<const unsigned char*>(rig,0x78);
        const auto* joints=At<const unsigned char*>(rig,0x98);
        if(!bodies || !joints || At<std::size_t>(rig,0x88)!=primerfilter::kBodies || At<std::size_t>(rig,0xA8)!=primerfilter::kBodies-1)return false;
        s.group=At<unsigned>(rig,0x1D0);
        unsigned linked=0;
        for(unsigned i=0;i<primerfilter::kBodies-1;++i) {
            s.index=i;
            const auto* link=joints+i*0x20;
            const auto* a=At<const unsigned char*>(link,0x10);
            const auto* b=At<const unsigned char*>(link,0x18);
            unsigned child=1;
            while(child<primerfilter::kBodies && a!=bodies+child*0xC0)++child;
            if(!At<const void*>(link,0) || child==primerfilter::kBodies || (linked&(1u<<child)) ||
               b!=bodies+kParent[child]*0xC0)return false;
            linked|=1u<<child;
            s.parts[child].parent=kParent[child];
        }
        if(linked!=0xFEu)return false;
        // The seven helpers must actually be in the corrected bind
        // pose. A legacy collapsed or mismatched installation stays stock.
        constexpr float rest[primerfilter::kBodies][3]={{0,0,0},{-.00054f,-1.34696f,-7.24678f},{0,1.5602f,0},
            {0,1.5602f,.51584f},{-.51584f,1.5602f,0},{0,1.5602f,-.51584f},{.51584f,1.5602f,0},
            {.4356f,1.64714f,-7.15004f}};
        float root[16]{};
        for(unsigned i=0;i<primerfilter::kBodies;++i) {
            s.index=i;s.stage="part";
            const auto* part=bodies+i*0xC0;
            // +0x9C is the current mode. +0xA0 is only a backup on
            // deactivation (0x6ED48A..0x6ED4B1).
            if(At<unsigned>(part,0x9C)!=4 || At<unsigned>(part,0x98)!=i+1 || At<const void*>(part,0x70))return false;
            auto* wrapper=At<void*>(part,0x50);
            if(!wrapper)return false;
            s.wrappers[i]=wrapper;
            auto& slot=s.parts[i];
            slot.id=At<unsigned>(wrapper,0xF0);
            s.stage="body";
            if(!Bound(s,i))return false;
            const auto* b=At<const unsigned char*>(world,0x38)+std::size_t{slot.id&0xFFFFFFu}*0xB0;
            const auto* shape=At<const unsigned char*>(b,0x78);
            if(!shape || shape[0x18]!=11 || b[0x89]!=13 || At<unsigned>(b,0x84)!=slot.id)return false;
            slot.filter=At<unsigned>(b,0x8C);
            if(!i){std::memcpy(root,b,sizeof root);continue;}
            s.stage="pose";
            float delta[3];std::memcpy(delta,b+0x30,sizeof delta);
            for(unsigned n=0;n<3;++n)delta[n]-=root[12+n];
            for(unsigned n=0;n<3;++n) {
                const float local=delta[0]*root[4*n]+delta[1]*root[4*n+1]+delta[2]*root[4*n+2];
                if(!(std::fabs(local-rest[i][n])<.025f))return false;
            }
        }
        s.stage="group";
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
void Run(const Jet& j) noexcept {
    if(!Cfg().primerJointFilter || !Cfg().debug || !Cfg().perfCombat || !Cfg().primer)return;
    Snapshot s{};
    Plan p{};
    Result outcome=Result::foreign;
    if(Inspect(j,s)) {
        outcome=Build(s.parts,s.group,p);
        if(outcome==Result::ready) {
            s.stage="commit";s.index=0;
            if(!SteelTideActive() || !ConfirmedOfflineSession())outcome=Result::foreign;
            else outcome=Commit(p,[&](unsigned i,unsigned value){s.index=i;return MatchesInfo(s,i,value);},
                                  [&](unsigned i,unsigned value){return Set(s,i,value);});
        }
    }
    const char* status=outcome==Result::applied ? "applied" : outcome==Result::already ? "already" :
        outcome==Result::restored ? "restored" : outcome==Result::failed ? "failed" : "rejected";
    Log("PERF PRIMERJOINT owner=%08X first_body=%X group=%u status=%s stage=%s index=%u "
        "before=%X,%X,%X,%X,%X,%X,%X,%X",
        static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(j.Vehicle())),s.parts[0].id,s.group,status,s.stage,s.index,
        s.parts[0].filter,s.parts[1].filter,s.parts[2].filter,s.parts[3].filter,
        s.parts[4].filter,s.parts[5].filter,s.parts[6].filter,s.parts[7].filter);
}
} // namespace jointtrial
