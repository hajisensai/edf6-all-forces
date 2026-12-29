// Offline observation only. The stock task 0xE84620 walks motions,
// previous bounds and bodies even for allocated shapes which have not
// joined the broadphase. Inspect both sides of the native shift. No
// setters, activation, rebinding or pointer lifetime across frames.
namespace dormant {
constexpr std::size_t kNextBody=0x84,kMotionCount=0x180,kPrevious=0x80,kHighestSlot=0x5C;
// AssultSoldier -> HumanBase +D90 -> the part table used by
// 0x56CCA0 -> 0x6E40B0. The actor, its currently held wrapper and
// the world's 0x8001 property are compared only, never activated.
struct Part {
    int index=-1,mode=-1,enabled=-1;
    bool property=false;
};
struct Parts {
    const unsigned char* rows=nullptr;
    unsigned count=0;
    int fallen=-1;
    explicit Parts(const unsigned char* human) noexcept {
        if(!human || !Readable(human,0x1181) || At<const void*>(human,0)!=image+0x17CDF28)return;
        const auto* table=human+0xD90;
        const auto* list=At<const unsigned char*>(table,0x78);
        const auto n=At<std::uint64_t>(table,0x88);
        if(!list || !n || n>512 || !Readable(list,static_cast<std::size_t>(n)*0xC0))return;
        rows=list;count=static_cast<unsigned>(n);fallen=int(human[0x1180]);
    }
    Part Find(const unsigned char* world,std::uint32_t id,bool canRead) const noexcept {
        Part result;
        for(unsigned i=0;i<count;++i) {
            const auto* row=rows+std::size_t{i}*0xC0;
            const auto* wrapper=At<const unsigned char*>(row,0x50);
            if(!wrapper || !Readable(wrapper,kWrapperOwner+8) || At<std::uint32_t>(wrapper,kWrapperId)!=id)continue;
            const auto* owner=At<const unsigned char*>(wrapper,kWrapperOwner);
            if(!owner || !Readable(owner+kOwnerWorld,8) || At<const void*>(owner,kOwnerWorld)!=world)continue;
            if(result.index!=-1)return {-2,-1,-1,false};
            result.index=static_cast<int>(i);
            result.mode=At<int>(row,0x9C);result.enabled=int(row[0xA4]);
            if(canRead) {
                __try {
                    const auto read=reinterpret_cast<Property>(image+kBodyProperty);
                    const auto* slot=read(world+kWorldIface,id,0x8001,8);
                    result.property=slot && Readable(slot,8) && At<const void*>(slot,0)==wrapper;
                } __except(EXCEPTION_EXECUTE_HANDLER) {result.property=false;}
            }
        }
        return result;
    }
};
struct Sample {
    std::uint32_t id,motion,next;
    std::uintptr_t shape;
    double centre[3]{},pose[3]{};
    float bounds[6]{},previous[6]{};
    bool hasMotion=false,hasPrevious=false;
};

const unsigned char* MotionOf(const unsigned char* world,std::uint32_t id) noexcept {
    const auto* table=At<const unsigned char*>(world,kMotions);
    const auto size=At<std::uint32_t>(world,kMotionCount);
    if(!table || !id || id>=size || size>kMostBodies)return nullptr;
    const auto* entry=table+std::size_t{id}*kMotionSize;
    return Readable(entry,kMotionSize) ? entry : nullptr;
}
const float* PreviousOf(const unsigned char* world,std::uint32_t slot) noexcept {
    const auto* table=At<const unsigned char*>(world,kPrevious);
    if(!table || slot>At<std::uint32_t>(world,kHighestSlot) || slot>=kMostBodies)return nullptr;
    const auto* box=table+std::size_t{slot}*24;
    return Readable(box,24) ? reinterpret_cast<const float*>(box) : nullptr;
}

void Before(const unsigned char* world,int w,const float* by,std::uint32_t epoch,
            std::vector<Sample>& saved) {
    const auto n=BodyCount(world);
    if(!n)return;
    const auto range=BoundsOf(world);
    const auto size=At<std::uint32_t>(world,kMotionCount);
    const auto* human=PlayerHuman();
    const Parts parts(human);
    unsigned members=0,verified=0,projected=0,partOut=0;
    std::vector<std::uintptr_t> roots;
    const bool owners=MotionRoots(roots);
    struct Users {unsigned all=0,joined=0;};
    std::vector<Users> uses(size<=kMostBodies ? size : 0);
    for(std::uint32_t i=0;i<n;++i)if(const auto* body=BodyAt(world,i)) {
        const auto m=At<std::uint32_t>(body,kBodyMotion);
        if(m && m<uses.size()){++uses[m].all;uses[m].joined+=body[0x88]!=0;}
    }
    unsigned fixed=0,inactiveCount=0,linked=0,exclusive=0,joined=0,out=0,heroes=0,unowned=0,aliases=0;
    for(std::uint32_t i=0;i<n;++i) {
        const auto* b=BodyAt(world,i);
        if(!b || b[0x88])continue;
        const auto flags=At<std::uint32_t>(b,kBodyFlags);
        if(flags&1u){++fixed;continue;}
        const auto id=At<std::uint32_t>(b,kBodyId),mid=At<std::uint32_t>(b,kBodyMotion);
        const auto next=At<std::uint32_t>(b,kNextBody);
        const auto* shape=At<const unsigned char*>(b,kBodyShape);
        const int type=shape && Readable(shape,0x19) ? int(shape[0x18]) : -1;
        const auto* motion=MotionOf(world,mid);
        const auto* previous=PreviousOf(world,i);
        const auto users=mid<uses.size() ? uses[mid] : Users{};
        const void* owner=nullptr;
        const auto link=owners ? ObserveLink(world,b,id,roots,false,&owner) : MotionLink::Unknown;
        const bool hero=owner && owner==human;
        const auto part=parts.Find(world,id,owners);
        members+=part.index>=0;verified+=part.property;
        Sample row{id,mid,next,reinterpret_cast<std::uintptr_t>(shape)};
        row.hasMotion=motion!=nullptr;row.hasPrevious=previous!=nullptr;
        if(previous)std::memcpy(row.previous,previous,24);
        std::memcpy(row.bounds,b+kBodyAabb,24);
        for(int a=0;a<3;++a) {
            row.pose[a]=double(At<float>(b,kBodyPos+a*4))+At<float>(b,kBodyShift+a*4);
            if(motion)row.centre[a]=At<double>(motion,0x10+a*8);
        }
        float lo[3],hi[3];
        swshift::AabbOf(row.bounds,lo,hi);
        const bool empty=swshift::Empty(lo,hi);
        for(int a=0;a<3;++a){lo[a]+=by[a];hi[a]+=by[a];}
        const bool exits=!empty && !swshift::Inside(lo,hi,range.lo,range.hi);
        const double speed=motion ? std::hypot(double(At<float>(motion,kMotionVel)),double(At<float>(motion,kMotionVel+4)),
                                             double(At<float>(motion,kMotionVel+8))) : -1.;
        ++inactiveCount;linked+=next==id;exclusive+=users.all==1;joined+=users.joined!=0;
        heroes+=hero;unowned+=link==MotionLink::NoOwner;out+=exits;aliases+=users.all>1;
        projected+=exits && part.index>=0;
        partOut+=exits && part.property;
        if(epoch<=3 || (exits && saved.size()<2)) {
            Log("SWDORM item epoch=%u world=%d slot=%u id=%u flags=0x%X filter=0x%X shape=%d link=%u hero=%d motion=%u "
                "part=%d mode=%d enabled=%d wrapper=%d users=%u joined=%u next=%u status=%d speed=%.6f pose=(%.5f,%.5f,%.5f) centre=(%.5f,%.5f,%.5f) "
                "box=(%.5f,%.5f,%.5f,%.5f,%.5f,%.5f) previous=%d empty=%d exits=%d",
                epoch,w,i,id,flags,At<std::uint32_t>(b,0x8C),type,static_cast<unsigned>(link),hero ? 1 : 0,mid,
                part.index,part.mode,part.enabled,part.property ? 1 : 0,users.all,users.joined,next,motion ? int(motion[0x5F]) : -1,speed,row.pose[0],row.pose[1],row.pose[2],
                row.centre[0],row.centre[1],row.centre[2],double(row.bounds[0]),double(row.bounds[1]),double(row.bounds[2]),
                double(row.bounds[3]),double(row.bounds[4]),double(row.bounds[5]),previous ? 1 : 0,empty ? 1 : 0,exits ? 1 : 0);
        }
        saved.push_back(row);
    }
    Log("SWDORM before epoch=%u world=%d slots=%u motions=%u fixed=%u inactive=%u self=%u single=%u shared=%u "
        "active_motion=%u hero=%u no_owner=%u predicted_out=%u parts=%u matched=%u verified=%u "
        "part_out=%u verified_out=%u fallen=%d",
        epoch,w,n,size,fixed,inactiveCount,linked,exclusive,aliases,joined,heroes,unowned,out,parts.count,members,
        verified,projected,partOut,parts.fallen);
}

void After(const unsigned char* world,int w,const float* by,std::uint32_t epoch,const std::vector<Sample>& saved) noexcept {
    if(saved.empty())return;
    const auto n=BodyCount(world);
    const auto range=BoundsOf(world);
    unsigned same=0,reused=0,activated=0,changed=0,out=0,boxChanged=0,priorChanged=0,motionChanged=0;
    double positionError=0.,motionError=0.;
    for(const auto& old:saved) {
        const auto i=old.id&0xFFFFFFu;
        const auto* b=i<n ? BodyAt(world,i) : nullptr;
        if(!b || At<std::uint32_t>(b,kBodyId)!=old.id ||
           At<std::uintptr_t>(b,kBodyShape)!=old.shape){++reused;continue;}
        if(b[0x88]){++activated;continue;}
        if(At<std::uint32_t>(b,kBodyMotion)!=old.motion || At<std::uint32_t>(b,kNextBody)!=old.next){++changed;continue;}
        ++same;
        const auto* m=MotionOf(world,old.motion);
        const auto* prior=PreviousOf(world,i);
        const auto* raw=reinterpret_cast<const float*>(b+kBodyAabb);
        float lo[3],hi[3];swshift::AabbOf(raw,lo,hi);
        out+=!swshift::Empty(lo,hi) && !swshift::Inside(lo,hi,range.lo,range.hi);
        bool lost=false,miss=false,other=false;
        for(int a=0;a<3;++a) {
            const double pose=double(At<float>(b,kBodyPos+a*4))+At<float>(b,kBodyShift+a*4);
            positionError=(std::max)(positionError,std::abs(pose-(old.pose[a]+by[a])));
            if(m && old.hasMotion) {
                const double err=std::abs(At<double>(m,0x10+a*8)-(old.centre[a]+by[a]));
                lost=lost || err>.00001;
                motionError=(std::max)(motionError,err);
            }
        }
        for(int j=0;j<6;++j) {
            const int axis=j<3 ? j : j==3 ? 2 : j-4;
            miss=miss || raw[j]!=old.bounds[j]+by[axis];
            other=other || (prior && old.hasPrevious && prior[j]!=old.previous[j]+by[axis]);
        }
        motionChanged+=lost || old.hasMotion!=(m!=nullptr);
        boxChanged+=miss;priorChanged+=other || old.hasPrevious!=(prior!=nullptr);
    }
    Log("SWDORM after epoch=%u world=%d same=%u reused=%u activated=%u changed=%u actual_out=%u "
        "motion_changed=%u box_changed=%u previous_changed=%u pose_mm=%.6f motion_mm=%.6f",
        epoch,w,same,reused,activated,changed,out,motionChanged,boxChanged,priorChanged,positionError*1000.,motionError*1000.);
}
} // namespace dormant
