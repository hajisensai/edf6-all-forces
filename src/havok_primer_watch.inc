// Called only on the game thread after a completed graph, or when
// PrimerDied has just observed the vehicle's native death flag. No
// calls into physics, writes to motion, ray queries or worker logging.
namespace primerwatchdata {
using namespace primerwatch;
Track tracked[64]{};
unsigned count=0;
std::uintptr_t worldIdentity=0;

const unsigned char* Body(const unsigned char* world,unsigned id) noexcept {
    const auto i=id&0xFFFFFFu;
    if(!id || i==0xFFFFFFu || i>=At<unsigned>(world,0x40))return nullptr;
    const auto* const bodies=At<const unsigned char*>(world,0x38);
    if(!bodies)return nullptr;
    const auto* const b=bodies+std::size_t{i}*0xB0;
    return At<unsigned>(b,0x50)==id && (At<unsigned>(b,0x54)&3) ? b : nullptr;
}
float Magnitude2(const float* v) noexcept {return v[0]*v[0]+v[1]*v[1]+v[2]*v[2];}
bool Observe(const unsigned char* world,Track& track) noexcept {
    const auto* root=Body(world,track.ids[0]);
    // A killed vehicle can be reported in the same tick as its proxies
    // switch to dynamic. Allow late registration, never follow a new ID.
    if(!root)return track.age<6;
    const auto index=At<unsigned>(root,0x80);
    const auto* const motions=At<const unsigned char*>(world,0x178);
    if(!motions || index>=0x100000u)return track.age<6;
    const auto* const motion=motions+std::size_t{index}*0x80;
    float v[8];
    std::memcpy(v,motion+0x60,sizeof v);
    const auto speed=Magnitude2(v),spin=Magnitude2(v+4);
    unsigned events=0;
    if(!track.Observe(speed,spin,events))return true;
    float m[16],local[kBodies][3]{},extent2=0.f;
    std::memcpy(m,root,sizeof m);
    unsigned live=1;
    for(unsigned i=1;i<kBodies;++i) {
        const auto* part=Body(world,track.ids[i]);
        if(!part)continue;
        live|=1u<<i;
        float delta[3];
        std::memcpy(delta,part+0x30,12);
        for(int j=0;j<3;++j)delta[j]-=m[12+j];
        const auto range=Magnitude2(delta);
        if(range>extent2)extent2=range;
        for(int j=0;j<3;++j)
            local[i][j]=delta[0]*m[4*j]+delta[1]*m[4*j+1]+delta[2]*m[4*j+2];
    }
    Log("PERF PRIMERMOTION owner=%08X mark=%.0f first_body=%X age=%u events=%u quality=%u flags=%X "
        "xyz=%.3f,%.3f,%.3f velocity=%.2f,%.2f,%.2f speed=%.2f angular=%.2f live=%X span=%.3f",
        track.owner,track.mark,track.ids[0],track.age,events,unsigned(root[0x89]),At<unsigned>(root,0x54),
        m[12],m[13],m[14],v[0],v[1],v[2],std::sqrt(speed),std::sqrt(spin),live,std::sqrt(extent2));
    if(track.age<=1 || events)
        Log("PERF PRIMERPARTS owner=%08X first_body=%X age=%u local=%.3f,%.3f,%.3f/%.3f,%.3f,%.3f/"
            "%.3f,%.3f,%.3f/%.3f,%.3f,%.3f/%.3f,%.3f,%.3f/%.3f,%.3f,%.3f/%.3f,%.3f,%.3f",
            track.owner,track.ids[0],track.age,local[1][0],local[1][1],local[1][2],local[2][0],local[2][1],local[2][2],
            local[3][0],local[3][1],local[3][2],local[4][0],local[4][1],local[4][2],local[5][0],local[5][1],local[5][2],
            local[6][0],local[6][1],local[6][2],local[7][0],local[7][1],local[7][2]);
    return track.age<kLastStep;
}
bool SameWorld(const unsigned char* world) noexcept {
    return world && At<const void*>(world,0x20)==image+0x18BC9C0;
}
void Step(void* context) noexcept {
    __try {
        const auto* world=At<const unsigned char*>(context,0x58);
        if(!SameWorld(world) || worldIdentity!=reinterpret_cast<std::uintptr_t>(world)){count=0;return;}
        for(unsigned i=count;i-->0;) {
            ++tracked[i].age;
            if(!Observe(world,tracked[i]))tracked[i]=tracked[--count];
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){count=0;}
}
void Begin(unsigned owner,float mark,const unsigned (&ids)[kBodies]) noexcept {
    __try {
        const auto* system=At<const unsigned char*>(image,0x20B2958);
        const auto* world=system ? At<const unsigned char*>(system,0x68) : nullptr;
        if(!SameWorld(world))return;
        if(worldIdentity!=reinterpret_cast<std::uintptr_t>(world)) {
            count=0;worldIdentity=reinterpret_cast<std::uintptr_t>(world);
        }
        if(count>=std::size(tracked))return;
        auto& t=tracked[count];
        t={};t.owner=owner;t.mark=mark;
        std::memcpy(t.ids,ids,sizeof t.ids);
        if(Observe(world,t))++count;
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}
} // namespace primerwatchdata
