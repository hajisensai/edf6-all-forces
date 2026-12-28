// Isolated one-world experiment only. Run the actual EDF.dll 0x678CCB46
// motion-to-capsule bounds, seven layer assignment and masks, SIMD
// tree queries, pair scheduler, overlap traversal and pair collector.
// We supply the small prebuilt leaves, query filter, a prescribed
// constant-speed track and the receiving query vector. No live step,
// AI, damage dispatch, solver or claim of a functioning world plug-in.
namespace islands {
constexpr unsigned kCells=3,kPerCell=7,kRows=kCells*kPerCell,kLast=5;
constexpr double kDistance=1024000.,kGuard=2048.,kHandoff=16384.;
static_assert(kRows<=32); // 0x16049EA rotates a 32-bit mask per layer.
constexpr U Identifier(unsigned slot) noexcept {return ((0xABu+slot)<<24)|slot;}
constexpr double kBase=5.125;

alignas(64) Byte systemData[0x300]{},cpuData[64]{},shapeTable[0x10040]{};
alignas(64) Byte phase[0x300]{},context[0x100]{},storage[0x100]{},layers[kRows][0x1D00]{};
alignas(64) Byte moves[kLast+1][0x80]{},capsule[0x80]{},quality[0x80]{};
alignas(64) float prior[kLast+1][6]{};
lookup::Compact<kLast> pool;
auto& bodies=pool.body;
Byte* rows[kRows]{};
unsigned members[kRows]{},cell[kLast+1]{};
U active[kLast+1]{};
double origins[kCells]={0.,kDistance,0.};

bool Known(unsigned slot) noexcept {
    return slot && slot<=kLast && cell[slot]<kCells && active[slot]==Identifier(slot) &&
           At<U>(bodies[slot],0x50)==active[slot] && bodies[slot][0x88] &&
           (At<U>(bodies[slot],0x54)&3u);
}
bool Owner(unsigned slot) noexcept {
    const auto resolve=reinterpret_cast<const void*(__fastcall*)(U)>(image+0x108260);
    return Known(slot) && resolve(Identifier(slot))==pool.actor[slot];
}

void Initialize() {
    reinterpret_cast<void(__fastcall*)(void*)>(image+0xD9E510)(shapeTable+0x18);
    CHECK(At<Byte*>(shapeTable,0x218)==image+0xD98A80);
    auto* world=pool.world;
    for(unsigned i=1;i<=kLast;++i) {
        pool.Body(systemData+0x10,Identifier(i));
        active[i]=Identifier(i);
        cell[i]=(i-1)%2;
        auto* body=bodies[i];
        At<U>(body,0x54)=i==3 || i==4 ? 1u : 0x2008Au;
        At<U>(body,0x80)=i==3 || i==4 ? 0u : i;
        body[0x88]=1;
        At<float>(body,0x3C)=.01f;
        At<float>(body,0xAC)=1.f;
        At<Byte*>(body,0x78)=capsule;
        At<float>(moves[i],0x0C)=1.f;
        moves[i][0x5F]=1;
        At<double>(moves[i],0x18)=32.25;
        for(int j=0;j<3;++j){prior[i][j]=-1.e25f;prior[i][j+3]=1.e25f;}
        CHECK(Owner(i));
    }
    // Native shape type 2, a vertical capsule with 22 cm radius.
    capsule[0x18]=2;
    At<float>(capsule,0x20)=.22f;At<int>(capsule,0x40)=16;
    At<float>(capsule,0x54)=-.5f;At<float>(capsule,0x60)=.5f;
    At<void*>(world,0x80)=prior;At<void*>(world,0x178)=moves;
    At<U>(world,0x180)=kLast+1;
    At<void*>(world,0x4E0)=phase;
    At<Byte*>(phase,0)=image+0x1C21450;
    At<Byte*>(phase,8)=context;At<Byte*>(context,8)=phase;
    At<Byte*>(context,0x10)=storage;At<void*>(storage,0x10)=bodies;
    At<void*>(phase,0x10)=rows;At<unsigned>(phase,0x18)=kRows;
    for(unsigned i=0;i<kRows;++i) {
        auto* page=layers[i];
        rows[i]=page;
        At<std::uint64_t>(page,8)=0x88; // first node = tree + 0x88
        using Read=void(__fastcall*)(void*,unsigned char,void*);
        reinterpret_cast<Read>(image+0x1062A0)(nullptr,static_cast<Byte>(i%kPerCell),page+0x1AE0);
        U& mask=At<U>(page,0x1AE4);
        CHECK(mask<128);
        mask<<=(i/kPerCell)*kPerCell;
    }
    alignas(64) Byte cinfo[0x200]{};
    reinterpret_cast<void(__fastcall*)(void*)>(image+0xDD2A80)(cinfo);
    auto* solver=world+0x540;
    reinterpret_cast<void(__fastcall*)(void*)>(image+0xE48C70)(solver);
    At<float>(solver,0xD0)=At<float>(cinfo,0xD0);
    for(unsigned i=0;i<4;++i)At<float>(solver,0xB0+i*4)=At<float>(cinfo,0xC8);
}
void Boundary(float half) {
    const float bounds[]={-half,-32768.f,-half,0.f,half,32768.f,half,0.f};
    std::memcpy(pool.world+0x4F0,bounds,sizeof bounds);
}
void Update(unsigned slot) {
    auto* world=pool.world;
    auto* b=bodies[slot];
    At<std::uint16_t>(b,0x58)=0; // the new dirty flag is produced by EDF
    using Build=void(__fastcall*)(void*,void*,void*,void*,void*);
    reinterpret_cast<Build>(image+0xE53330)(world+0x540,quality,world+0x4F0,b,moves[slot]);
    CHECK(Known(slot));
}
void Precision() {
    constexpr unsigned i=5;
    auto* b=bodies[i];
    auto* m=moves[i];
    // Nonzero slow velocities select 0xE53A54..0xE53ABB, where a
    // non-overlapping AABB does not receive the broadphase dirty bit.
    for(int a=0;a<3;++a)At<float>(m,0x60+4*a)=.2f;
    for(unsigned a:{0u,2u})for(int sign:{-1,1}) {
        auto& x=At<double>(m,0x10+8*a);
        for(const double p:{261224.0078125,262144.015625,513024.015625,900000.03125}) {
            x=p*sign;
            for(float half:{261220.f,262244.f,1000000.f}) {
                Boundary(half);
                std::memset(b+0x60,0,24);
                Update(i);
                const double h=At<float>(b,0x30+4*a),low=At<float>(b,0x40+4*a);
                CHECK(x==p*sign && h+low==x);
                CHECK(std::abs(low)==(p<262144. ? .0078125 : p<524288. ? .015625 : .03125));
                CHECK(bool(At<std::uint16_t>(b,0x58)&0x10)==(p<half));
            }
        }
        x=0.;
    }
    Boundary(261220.f);
    std::printf("native capsule projection: max error samples 7.8125/15.625/31.25 mm, residual preserved\n");
}

struct Hits {
    const void* table;
    unsigned char any=1,done=0;
    U size=0,id[kLast]{};
    bool Has(unsigned slot) const {
        for(unsigned i=0;i<size;++i)if(id[i]==Identifier(slot))return true;
        return false;
    }
};
void __fastcall Hit(Hits* out,U id,float distance) {
    CHECK(distance==0.f && out->size<kLast);
    if(out->size<kLast)out->id[out->size++]=id;
}
struct Filter {const void* table;unsigned selected;};
bool __fastcall AllowTree(Filter* f,int kind,Byte index,void*) {
    CHECK(kind==6 && index<kRows);
    return index/kPerCell==f->selected;
}
bool __fastcall AllowBody(Filter* f,int kind,const void*,Byte* body) {
    CHECK(kind==6);
    const auto slot=At<U>(body,0x50)&0xFFFFFFu;
    return Known(slot) && body==bodies[slot] && cell[slot]==f->selected;
}
Hits Query(int region,float x,float radius) {
    const void* receiver[]={nullptr,nullptr,nullptr,reinterpret_cast<void*>(&Hit)};
    const void* gate[]={nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,
                       reinterpret_cast<void*>(&AllowBody),reinterpret_cast<void*>(&AllowTree)};
    Filter filter{gate,static_cast<unsigned>(region)};
    Hits result{receiver};
    alignas(16) Byte q[0x80]{};
    At<void*>(q,8)=region<0 ? nullptr : &filter;
    q[0x22]=0xFF;
    const float at[]={x,32.25f,0.f};
    for(unsigned a=0;a<3;++a){At<float>(q,0x30+4*a)=at[a]-radius;At<float>(q,0x40+4*a)=at[a]+radius;}
    using Aabb=void(__fastcall*)(void*,void*,void*);
    reinterpret_cast<Aabb>(image+0x1606300)(phase,q,&result);
    result.table=nullptr;
    return result;
}

// The original query consumes the four-lane node layout. The bounds
// come from the same body's E53330; the node contains slot indices,
// while the collector resolves every full id from our one shared pool.
void Publish() {
    using Classify=void(__fastcall*)(void*,U*,int,void*,Byte*);
    const auto classify=reinterpret_cast<Classify>(image+0x106370);
    for(unsigned i=0;i<kRows;++i) {
        members[i]=0;layers[i][0x20]=0;At<U>(layers[i],0x50)=0;
    }
    for(unsigned i=1;i<=kLast;++i) {
        if(!Known(i)){CHECK(false);return;}
        auto* body=bodies[i];
        U id=active[i];
        Byte base=0;
        classify(nullptr,&id,1,bodies,&base);
        if(base>=kPerCell){CHECK(false);return;}
        const unsigned layer=cell[i]*kPerCell+base;
        auto* page=layers[layer];
        auto* root=page+0x110; // node 1, after the 128-byte sentinel
        const unsigned lane=members[layer]++;
        if(lane>=4){CHECK(false);return;}
        if(!lane) {
            page[0x20]=1;root[0x70]=1;root[0x71]=1;
            for(unsigned j=0;j<4;++j)for(unsigned a=0;a<3;++a) {
                At<float>(root,a*32+j*4)=1.e30f;At<float>(root,a*32+j*4+16)=-1.e30f;
            }
        }
        At<U>(page,0x50)=lane+1;
        for(unsigned a=0;a<3;++a) {
            At<float>(root,a*32+4*lane)=At<float>(body,0x60+(a==2 ? 3 : a+4)*4);
            At<float>(root,a*32+4*lane+16)=At<float>(body,0x60+a*4);
        }
        At<U>(root,0x60+4*lane)=i;
    }
}

struct Contacts {
    unsigned total=0,foreign=0,travel[2]{};
};
Contacts Collide() {
    struct Task {unsigned left,right;};
    Task tasks[kRows*(kRows+1)/2]{};
    struct Batch {Task* data;int size;unsigned capacity;};
    Batch batch{tasks,0,0x80000000u|unsigned(std::size(tasks))};
    using Schedule=void(__fastcall*)(void*,Byte,void*);
    reinterpret_cast<Schedule>(image+0x1604960)(context,0xFF,&batch);
    Contacts pairs;
    for(int i=0;i<batch.size;++i) {
        const auto left=tasks[i].left,right=tasks[i].right;
        if(left>=kRows || right>=kRows){CHECK(false);return pairs;}
        alignas(16) Byte out[0x1000]{};
        At<Byte*>(out,0)=image+0x1C21818;
        out[8]=1;
        At<void*>(out,0x10)=prior;At<void*>(out,0x18)=bodies;
        using Pair=void(__fastcall*)(void*,void*,void*,unsigned,unsigned);
        reinterpret_cast<Pair>(image+0x14CA680)(rows[left]+8,rows[right]+8,out,1,1);
        const auto count=At<U>(out,0xF10);
        if(count>16){CHECK(false);return pairs;}
        pairs.total+=count;
        for(unsigned j=0;j<count;++j) {
            const auto a=At<U>(out,0x30+8*j),b=At<U>(out,0x34+8*j);
            const auto u=a&0xFFFFFFu,v=b&0xFFFFFFu;
            if(!Known(u) || !Known(v)){CHECK(false);return pairs;}
            CHECK(active[u]==a && active[v]==b);
            pairs.foreign+=cell[u]!=cell[v];
            if(u==kLast || v==kLast) {
                const auto other=cell[u==kLast ? v : u];
                if(other<2)++pairs.travel[other];else CHECK(false);
            }
        }
    }
    return pairs;
}
rs::Pose PoseOf(unsigned i) {
    rs::Pose p;
    p.Read(bodies[i],moves[i],prior[i]);
    return p;
}
void CommitBounds() {
    for(unsigned i=1;i<=kLast;++i)std::memcpy(prior[i],bodies[i]+0x60,24);
}
double Absolute(unsigned i) {
    return origins[cell[i]]+At<double>(moves[i],0x10);
}
unsigned shifts=0,transfers=0;
bool Transfer(U id,unsigned destination,double anchor) {
    constexpr unsigned slot=kLast;
    if(id!=active[slot] || !Owner(slot) || destination>=kCells || !std::isfinite(anchor) ||
       std::fmod(anchor,1024.)!=0. || (destination!=2 && anchor!=origins[destination]) ||
       At<U>(bodies[slot],0x80)!=slot || moves[slot][0x5F]!=1)return false;
    const double world=Absolute(slot);
    if(std::abs(world-anchor)>kHandoff+32.)return false;
    std::array<rs::Pose,kLast+1> old{};
    for(unsigned i=1;i<=kLast;++i) {
        if(i!=slot && (!Owner(i) || std::abs(world-Absolute(i))<kGuard ||
                       At<U>(bodies[i],0x80)==slot))return false;
        old[i]=PoseOf(i);
    }
    // Only the moving slot, its own motion and its previous bounds,
    // using the original work iterator's [start,end) streams. This is
    // a private cut between the two prescribed simulation samples.
    alignas(16) float delta[4]={float(origins[cell[slot]]-anchor),0.f,0.f,0.f};
    Byte rates[32];std::memcpy(rates,moves[slot]+0x60,sizeof rates);
    ShiftRange(pool.world,delta,slot,slot+1,slot,slot+1);
    CHECK(Owner(slot) && old[slot].NativeTranslation(PoseOf(slot),delta));
    CHECK(!std::memcmp(rates,moves[slot]+0x60,sizeof rates));
    for(unsigned i=1;i<slot;++i) {
        const auto now=PoseOf(i);
        CHECK(Owner(i) && !std::memcmp(&now,&old[i],sizeof now));
    }
    ++shifts;
    transfers+=cell[slot]!=destination;
    cell[slot]=destination;
    origins[destination]=anchor;
    CHECK(Absolute(slot)==world);
    return true;
}

void Track() {
    // The actors at both ends have deliberately identical local poses.
    // Assigning the right cell must matter for queries and pair tests.
    for(unsigned i=1;i<=kLast;++i) {
        const double x=i==kLast ? kBase+32. : i<=2 ? kBase : kBase-.375;
        At<double>(moves[i],0x10)=x;
        for(unsigned j=0;j<3;++j)At<float>(moves[i],0x60+4*j)=0.f;
        Update(i);
    }
    Publish();
    auto first=Query(0,5.f,1.f),second=Query(1,5.f,1.f);
    CHECK(Query(-1,5.f,1.f).size==4); // deliberately unfiltered control
    CHECK(first.size==2 && first.Has(1) && first.Has(3));
    CHECK(second.size==2 && second.Has(2) && second.Has(4));
    CHECK(!Query(2,5.f,1.f).size);
    active[2]^=1u<<24;
    CHECK(!Query(1,5.f,1.f).Has(2)); // stale generation in the same cell
    active[2]^=1u<<24;
    CHECK(Query(1,5.f,1.f).Has(2));
    const auto isolated=Collide();
    CHECK(isolated.total==2 && isolated.foreign==0);
    U& mask=At<U>(layers[0],0x1AE4);
    const U oldMask=mask;
    mask|=1u<<(kPerCell+4); // one leaked layer pairs distant objects!
    const auto wrong=Collide();
    CHECK(wrong.total==3 && wrong.foreign==1);
    mask=oldMask;
    CommitBounds();
    CHECK(Collide().total==0); // already overlapping, not a new contact
    const auto id=Identifier(kLast);
    CHECK(!Transfer(id^0x01000000u,2,0.));
    CHECK(!Transfer(id,2,0.)); // inside the protected endpoint
    CHECK(!Transfer(id,1,kDistance)); // cannot teleport across an empty interval
    CHECK(!Transfer(id,kCells,0.) && transfers==0);
    unsigned steps=0;
    for(int sign:{1,-1}) {
        const unsigned target=sign>0 ? 1u : 0u;
        const double end=origins[target]+kBase;
        unsigned arrivals[2]{};
        At<float>(moves[kLast],0x60)=960.f*sign;
        while(Absolute(kLast)!=end && steps<128001) {
            const double start=Absolute(kLast);
            const unsigned next=start<=kHandoff ? 0u : start>=kDistance-kHandoff ? 1u : 2u;
            const double anchor=next<2 ? origins[next] : std::round(start/8192.)*8192.;
            if(next!=cell[kLast] || anchor!=origins[next]) {
                CHECK(Transfer(id,next,anchor));
                if(failed)return;
                Publish();
                const float local=float(start-anchor);
                for(unsigned c=0;c<kCells;++c)CHECK(Query(int(c),local,1.f).Has(kLast)==(c==next));
            }
            // One known 60 Hz segment. Position is prescribed; AABB,
            // candidate generation and prior-contact rejection are native.
            At<double>(moves[kLast],0x10)+=double(At<float>(moves[kLast],0x60))/60.;
            Update(kLast);Publish();
            const auto candidate=Collide();
            CHECK(!candidate.foreign && candidate.total==candidate.travel[target]);
            arrivals[0]+=candidate.travel[0];arrivals[1]+=candidate.travel[1];
            CHECK(Owner(kLast) && Absolute(kLast)==start+16.*sign);
            CHECK(std::abs(At<float>(bodies[kLast],0x30))<=kHandoff+32.);
            CommitBounds();
            ++steps;
            if(failed)return;
        }
        CHECK(Absolute(kLast)==end && arrivals[target]==2 && arrivals[1-target]==0);
        CHECK(Query(int(target),5.f,1.f).Has(kLast));
        CHECK(!Query(int(1-target),5.f,1.f).Has(kLast));
        CHECK(!Transfer(id,2,end-kBase));
        CHECK(!Collide().total);
        std::printf("cell %u: moving contact candidates local=%u other=%u, owner=%08X\n",
                    target,arrivals[target],arrivals[1-target],id);
    }
    CHECK(transfers==4 && shifts>transfers && steps==127998);
    for(unsigned i=1;i<=kLast;++i)CHECK(Owner(i));
    std::printf("one pool, %u layers, %.0f m between sites, %u steps, %u moves incl. %u transfers\n",
                kRows,kDistance,steps,shifts,transfers);
}
void Run() {
    auto& cpu=At<Byte*>(image,0x20B8470);
    auto& systemSlot=At<Byte*>(image,0x20B2958);
    auto& shapes=At<Byte*>(image,0x20F1930);
    CHECK(!systemSlot && !cpu && !shapes);
    if(failed)return;
    cpu=cpuData;systemSlot=systemData;shapes=shapeTable;
    Initialize();
    if(!failed)Precision();
    if(!failed)Track();
    shapes=nullptr;systemSlot=nullptr;cpu=nullptr;
}
} // namespace islands
