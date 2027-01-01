// Isolated one-world experiment only. Run the actual EDF.dll 0x678CCB46
// motion-to-capsule bounds, seven layer assignment and masks, SIMD
// tree queries, capsule ray intersection, pair scheduler, overlap traversal and pair collector.
// We supply the query filter and velocity. 0xE531F0 integrates the
// physical motion and orientation in the private image. No live step,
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

// Keep the game's collision policy separate from the island number.
// The original queries, actor groups and excluded subsystems retain
// all of their bits; none are commandeered as a partition key.
alignas(16) Byte groupTable[0x100]{};
U FilterInfo(U layer,U group,U sub,U avoid) {
    return reinterpret_cast<U(__fastcall*)(U,U,U,U)>(image+0xD929F0)(layer,group,sub,avoid);
}
U AreaLayer() {return reinterpret_cast<U(__fastcall*)()>(image+0x106070)();}
U MapLayer() {return reinterpret_cast<U(__fastcall*)()>(image+0x106100)();}
void Initialize() {
    reinterpret_cast<void(__fastcall*)(void*)>(image+0xD9E510)(shapeTable+0x18);
    CHECK(At<Byte*>(shapeTable,0x218)==image+0xD98A80 && At<Byte*>(shapeTable,0x2C0)==image+0xD98CD0);
    auto* world=pool.world;
    At<Byte*>(groupTable,0)=image+0x18BBFC0;
    std::memcpy(groupTable+0x24,crew::edf41layer::kEdf6Table.row,sizeof crew::edf41layer::kEdf6Table.row);
    At<Byte*>(world,0x4D8)=groupTable;
    CHECK(AreaLayer()==13u && MapLayer()==22u);
    for(unsigned i=1;i<=kLast;++i) {
        pool.Body(systemData+0x10,Identifier(i));
        active[i]=Identifier(i);
        cell[i]=(i-1)%2;
        auto* body=bodies[i];
        At<U>(body,0x54)=i==3 || i==4 ? 1u : 0x2008Au;
        At<U>(body,0x80)=i==3 || i==4 ? 0u : i;
        body[0x88]=1;
        At<U>(body,0x8C)=FilterInfo(i==kLast ? 6u : i<=2 ? 7u : 15u,0,0,0);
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
        CHECK(crew::streamworld::islands::Mask(i,mask,mask));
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
bool __fastcall AllowTree(Filter* f,int kind,Byte index,void* data) {
    CHECK((kind==1 || kind==6) && index<kRows);
    using Accept=bool(__fastcall*)(void*,int,Byte,void*);
    return index/kPerCell==f->selected &&
           reinterpret_cast<Accept>(image+0xD93770)(groupTable,kind,static_cast<Byte>(index%kPerCell),data);
}
bool __fastcall AllowBody(Filter* f,int kind,const void* query,Byte* body) {
    CHECK(kind==6 || kind==1);
    const auto slot=At<U>(body,0x50)&0xFFFFFFu;
    using Accept=bool(__fastcall*)(void*,int,const void*,void*);
    return Known(slot) && body==bodies[slot] && cell[slot]==f->selected &&
           reinterpret_cast<Accept>(image+0xD93700)(groupTable,kind,query,body);
}
Hits Query(int region,float x,float radius,U info=AreaLayer()) {
    const void* receiver[]={nullptr,nullptr,nullptr,reinterpret_cast<void*>(&Hit)};
    const void* gate[]={nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,
                       reinterpret_cast<void*>(&AllowBody),reinterpret_cast<void*>(&AllowTree)};
    Filter filter{gate,static_cast<unsigned>(region)};
    Hits result{receiver};
    alignas(16) Byte q[0x80]{};
    At<void*>(q,8)=region<0 ? nullptr : &filter;
    At<U>(q,0x14)=info;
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
void Publish(const Byte* assigned=nullptr) {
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
        const unsigned layer=assigned ? assigned[i] : cell[i]*kPerCell+base;
        if(layer>=kRows || (assigned && layer%kPerCell!=base)){CHECK(false);return;}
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
        const auto raw=At<U>(out,0xF10);
        if(raw>16){CHECK(false);return pairs;}
        // Stock 0x1605676 filters the native buffered candidates here.
        using Refine=U(__fastcall*)(void*,void*,void*,U);
        const auto count=reinterpret_cast<Refine>(image+0xD93250)(groupTable,pool.world,out+0x30,raw);
        if(count>raw){CHECK(false);return pairs;}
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


// Original broadphase + capsule ray. Caller chooses the participating
// tree group and sees native first-hit position, normal and full body ID.
struct RayResult {
    U id=0;
    float fraction=2.f,at=0.f,normal=0.f,p[3]{},n[3]{};
    unsigned calls=0;
};
struct RayCollector {
    const void* slots;
    std::uint64_t flags=0;
    float limit[4]={1.f,1.f,1.f,1.f};
    unsigned done=0;
    RayResult result{};
};
static_assert(offsetof(RayCollector,limit)==0x10 && offsetof(RayCollector,done)==0x20);
void __fastcall RayHit(RayCollector* collector,Byte* hit) {
    auto& r=collector->result;
    ++r.calls;
    const auto f=At<float>(hit,0x20);
    CHECK(f>=0.f && f<=1.f);
    if(f>=r.fraction)return;
    r.fraction=f;r.id=At<U>(hit,0x48);r.at=At<float>(hit,0);r.normal=At<float>(hit,0x10);
    for(unsigned i=0;i<3;++i){r.p[i]=At<float>(hit,4*i);r.n[i]=At<float>(hit,0x10+4*i);}
    for(auto& value:collector->limit)value=f;
}
RayResult DirectedRay(unsigned region,const float* from,const float* to,U info) {
    const void* receiver[]={nullptr,nullptr,nullptr,nullptr,reinterpret_cast<void*>(&RayHit)};
    const void* gate[]={nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,
                       reinterpret_cast<void*>(&AllowBody),reinterpret_cast<void*>(&AllowTree)};
    Filter filter{gate,region};
    RayCollector out{receiver};
    alignas(16) Byte q[0x80]{},scratch[0x100]{};
    At<void*>(q,8)=&filter;
    At<std::uint16_t>(q,0x10)=0xffff;
    At<U>(q,0x14)=info;
    q[0x20]=1;q[0x22]=0xfb;
    for(int i=0;i<3;++i) {
        const float delta=to[i]-from[i];
        At<float>(q,0x30+4*i)=from[i];
        At<float>(q,0x40+4*i)=delta;
        At<float>(q,0x50+4*i)=delta ? 1.f/delta : 1.e28f;
    }
    At<float>(q,0x4C)=1.f;
    using Ray=void(__fastcall*)(void*,void*,void*,void*);
    reinterpret_cast<Ray>(image+0x16020B0)(phase,q,&out,scratch);
    return out.result;
}

RayResult Cast(unsigned region,float from,float to,float z,U info=AreaLayer()) {
    const float a[]={from,32.25f,z},b[]={to,32.25f,z};
    return DirectedRay(region,a,b,info);
}
// Clip a global segment to the occupied interval of each cell before
// projecting into floats. All hits below are native capsule contacts;
// only distance ordering and the coordinate conversion are ours.
struct Strike {U id=0;double x=0.,metres=0.;float normal=0.f;};
Strike WorldRay(double from,double to,float z=0.f) {
    Strike first;
    const bool positive=from<to;
    for(unsigned group=0;group<kCells;++group) {
        const double anchor=origins[group];
        double low=INFINITY,high=-INFINITY;
        for(unsigned i=1;i<=kLast;++i)if(Known(i) && cell[i]==group) {
            low=std::fmin(low,anchor+At<float>(bodies[i],0x70)-1.);
            high=std::fmax(high,anchor+At<float>(bodies[i],0x60)+1.);
        }
        const double a=std::fmax(std::fmin(from,to),low),b=std::fmin(std::fmax(from,to),high);
        if(!(a<b))continue;
        const float p=static_cast<float>((positive ? a : b)-anchor),q=static_cast<float>((positive ? b : a)-anchor);
        if(p==q)continue;
        CHECK(std::abs(p)<65536.f && std::abs(q)<65536.f);
        const auto contact=Cast(group,p,q,z);
        if(!contact.id)continue;
        const unsigned slot=contact.id&0xFFFFFFu;
        CHECK(Owner(slot) && active[slot]==contact.id && cell[slot]==group);
        const double world=anchor+contact.at,length=std::abs(world-from);
        CHECK(world>=a-.003 && world<=b+.003 && length<=std::abs(to-from)+.003);
        if(!first.id || length<first.metres)first={contact.id,world,length,contact.normal};
    }
    return first;
}
void StrikeChecks() {
    for(unsigned group=0;group<2;++group) {
        const auto a=Cast(group,16.f,-16.f,0.f);
        const auto b=Cast(group,-16.f,16.f,0.f);
        const auto c=Cast(group,-16.f,16.f,.24f);
        CHECK(a.id==Identifier(group+1) && b.id==Identifier(group+3) && !c.id);
        CHECK(std::abs(a.at-5.345f)<1.e-4f && std::abs(b.at-4.53f)<1.e-4f);
        CHECK(std::abs(16.f-32.f*a.fraction-a.at)<1.e-4f && std::abs(-16.f+32.f*b.fraction-b.at)<1.e-4f);
        CHECK(a.normal>.999f && b.normal<-.999f);
    }
    // Original map query misses actors but still hits the static
    // layer. A self-excluding subsystem must also pass through its
    // own capsule, even when its layer allows an ordinary attack.
    CHECK(Cast(0,16.f,-16.f,0.f,MapLayer()).id==Identifier(3));
    CHECK(Query(0,5.f,1.f,MapLayer()).size==1 && Query(0,5.f,1.f,MapLayer()).Has(3));
    auto& first=At<U>(bodies[1],0x8C);
    auto& fixed=At<U>(bodies[3],0x8C);
    const U oldFirst=first,oldFixed=fixed;
    first=FilterInfo(7,123,1,1);
    const U self=FilterInfo(13,123,1,1);
    CHECK(Cast(0,16.f,-16.f,0.f,self).id==Identifier(3));
    CHECK(Cast(1,16.f,-16.f,0.f,self).id==Identifier(2));
    CHECK(!Query(0,5.f,1.f,self).Has(1) && Query(1,5.f,1.f,self).Has(2));
    fixed=FilterInfo(15,123,1,1);
    CHECK(!Cast(0,16.f,-16.f,0.f,self).id && Collide().total==1);
    first=oldFirst;fixed=oldFixed;
    const auto advance=WorldRay(64.,kDistance+16.);
    CHECK(advance.id==Identifier(4) && std::abs(advance.x-kDistance-4.53)<.001);
    CHECK(!WorldRay(64.,kDistance+16.,.24f).id);
    const auto reverse=WorldRay(kDistance-64.,-16.);
    CHECK(reverse.id==Identifier(kLast) && std::abs(reverse.x-kBase-32.-.22)<.001);
    CHECK(!WorldRay(kDistance-64.,-16.,.24f).id);
}
namespace plan=crew::streamworld::islands;
plan::Directory published;
void Directed(const std::vector<plan::Body>& input,const plan::Directory& snapshot) {
    namespace line=plan::cast;
    const auto project=[](unsigned group,const plan::Area&,line::Chart& chart) {
        if(group>=kCells)return false;
        chart={origins[group],0.,true};
        return true;
    };
    const auto native=[](const line::Request& part,const U* ids,unsigned length,line::Hit& hit) {
        for(unsigned i=0;i<length;++i) {
            const U slot=ids[i]&0xFFFFFFu;
            if(!Owner(slot) || cell[slot]!=part.group || active[slot]!=ids[i])return false;
        }
        const auto found=DirectedRay(part.group,part.start,part.finish,part.filter);
        if(found.id) {
            hit.id=found.id;hit.fraction=found.fraction;
            for(unsigned i=0;i<3;++i){hit.point[i]=found.p[i];hit.normal[i]=found.n[i];}
        }
        return true;
    };
    line::Scratch scratch;
    const auto run=[&](line::Path ray){
        return line::Nearest(snapshot,snapshot.frame,input.data(),input.size(),ray,scratch,project,native);
    };
    const line::Path path{{-16.,32.25,0.},{kDistance+16.,32.25,0.},AreaLayer()};
    auto ray=path;
    for(int travel:{1,-1}) {
        const auto a=run(ray);
        CHECK(a.complete && a.searched==snapshot.count && a.hits==snapshot.count && a.offered==kLast);
        // A returning body can coincide with the right-hand actor.
        // Keep the native first contact, including that exact tie.
        CHECK(a.id==Identifier(travel>0 ? 3 : 2));
        CHECK(WorldRay(ray.start[0],ray.finish[0]).id==a.id);
        CHECK(std::abs(a.point[0]-(ray.start[0]+a.fraction*(ray.finish[0]-ray.start[0])))<.002);
        CHECK(a.normal[0]*travel<-.999f);
        auto diagonal=ray;
        diagonal.start[2]=-.1;diagonal.finish[2]=.1;
        const auto oblique=run(diagonal);
        CHECK(oblique.complete && oblique.id==a.id && oblique.hits==snapshot.count);
        auto surface=ray;
        surface.filter=MapLayer();
        const auto fixed=run(surface);
        CHECK(fixed.complete && fixed.hits==2 && fixed.id==Identifier(travel>0 ? 3 : 4));
        for(unsigned i=0;i<3;++i)std::swap(ray.start[i],ray.finish[i]);
    }
    ray.start[2]=ray.finish[2]=.24;
    const auto miss=run(ray);
    CHECK(miss.complete && !miss.hits && miss.id==crew::streamworld::kNoBodyId);
    ray.start[2]=ray.finish[2]=3.;
    const auto clear=run(ray);
    CHECK(clear.complete && !clear.offered && !clear.hits);
    if(snapshot.count==3) {
        ray=path;ray.start[0]=64.;
        const auto middle=run(ray);
        CHECK(middle.complete && middle.searched==2 && middle.hits==2 && middle.id==Identifier(kLast));
        CHECK(std::abs(middle.point[0]-Absolute(kLast)+.22)<.003);
    }
    const auto wrong=[&](line::Hit invalid){
        return line::Nearest(snapshot,snapshot.frame,input.data(),input.size(),path,scratch,project,
            [&](const line::Request&,const U*,unsigned,line::Hit& hit){hit=invalid;return true;});
    };
    line::Hit bad;
    bad.id=Identifier(1)^0x01000000u;bad.fraction=.5f;
    CHECK(!wrong(bad).complete);
    bad.id=Identifier(1);
    CHECK(!wrong(bad).complete);
    auto stale=input;stale.back().id^=1u<<24;
    CHECK(!line::Nearest(snapshot,snapshot.frame,stale.data(),stale.size(),path,scratch,project,native).complete);
    auto wrongFrame=snapshot.frame;++wrongFrame.step;
    CHECK(!line::Nearest(snapshot,wrongFrame,input.data(),input.size(),path,scratch,project,native).complete);
}
void AssignRows(unsigned groups) {
    std::vector<plan::Body> input;
    Byte stock[kLast+1]{},planned[kLast+1]{};
    using Classify=void(__fastcall*)(void*,U*,int,void*,Byte*);
    reinterpret_cast<Classify>(image+0x106370)(nullptr,active+1,kLast,bodies,stock+1);
    for(unsigned i=1;i<=kLast;++i) {
        const auto* const body=bodies[i];
        plan::Body value{active[i],i,At<U>(bodies[i],0x80),stock[i],{}};
        const auto* raw=reinterpret_cast<const float*>(body+0x60);
        const double anchor=origins[cell[i]];
        value.bounds.Add(anchor+raw[4],raw[3]);
        value.bounds.Add(anchor+raw[0],raw[2]);
        value.bounds.Add(Absolute(i),0.);
        input.push_back(value);
    }
    plan::Directory made;
    const plan::Frame frame{17,published.frame.step+1,0};
    CHECK(plan::Build(frame,input,published,made)==plan::Status::Ready);
    CHECK(made.count==groups && made.entries.size()==kLast);
    CHECK(made.Rows(frame,active+1,stock+1,kLast,planned+1));
    for(unsigned i=1;i<=kLast;++i) {
        const auto* found=made.Find(frame,active[i]);
        CHECK(found && found->island==cell[i] && planned[i]==stock[i]+kPerCell*cell[i]);
        CHECK(!made.Find(frame,active[i]^0x01000000u));
        CHECK(!made.Find({18,frame.step,0},active[i]));
        CHECK(!made.Find({17,frame.step,1},active[i]));
        CHECK(!made.Find({17,frame.step+1,0},active[i]));
    }
    if(failed)return;
    if(published.count)CHECK(made.retained==kLast-1 && made.moved==1);
    for(const auto& area:made.areas)if(area.size) {
        CHECK(area.bounds.Reach(area.x,area.z)<=plan::kReach);
        CHECK(!std::fmod(area.x,1024.) && !std::fmod(area.z,1024.));
    }
    // The planner's rows feed the same native scheduler, overlap and
    // filtered queries as the hand-computed control trajectory.
    Publish(planned);
    Directed(input,made);
    CHECK(Collide().foreign==0);
    planned[1]=255;
    stock[kLast]=static_cast<Byte>((stock[kLast]+1)%kPerCell);
    CHECK(!made.Rows(frame,active+1,stock+1,kLast,planned+1) && planned[1]==255);
    published=std::move(made);
}
void Projection() {
    namespace q=plan::cast;
    q::Request ray{};
    ray.start[0]=-257120.f;ray.finish[0]=257952.f;ray.filter=12;
    q::Hit first;
    first.id=0xBA000003u;first.key=1201;first.material=77;first.tag=15;first.flags=2;
    first.normal[0]=-1.f;first.fraction=.9375f;
    q::Hit second=first;
    second.fraction=std::nextafter(first.fraction,1.f);
    const auto project=[&](float fraction){return ray.start[0]+(ray.finish[0]-ray.start[0])*fraction;};
    first.point[0]=project(first.fraction);second.point[0]=project(second.fraction);
    const float base[3]={225280.,0.,0.};
    const auto verdict=q::CompareRay(ray,first,second,base,true,{});
    CHECK(verdict.accepted && verdict.adjacent && !verdict.legacy && verdict.clear &&
          verdict.error==.03125 && verdict.error<=verdict.limit);
    CHECK(!q::CompareRay(ray,first,second,base,false,{}).accepted);
    float turned[12]={0,0,-1,0, 0,1,0,0, 1,0,0,0};
    CHECK(q::CompareRay(ray,first,second,base,true,{},turned).accepted);
    turned[2]=1.f;CHECK(!q::CompareRay(ray,first,second,base,true,{},turned).accepted);
    turned[2]=-.95f;CHECK(!q::CompareRay(ray,first,second,base,true,{},turned).accepted);
    auto invalid=second;
    invalid.id^=1u<<24;CHECK(!q::CompareRay(ray,first,invalid,base,true,{}).accepted);
    invalid=second;++invalid.key;CHECK(!q::CompareRay(ray,first,invalid,base,true,{}).accepted);
    invalid=second;invalid.normal[0]=1.f;CHECK(!q::CompareRay(ray,first,invalid,base,true,{}).accepted);
    invalid=second;++invalid.material;CHECK(!q::CompareRay(ray,first,invalid,base,true,{}).accepted);
    invalid=second;++invalid.tag;CHECK(!q::CompareRay(ray,first,invalid,base,true,{}).accepted);
    invalid=second;++invalid.flags;CHECK(!q::CompareRay(ray,first,invalid,base,true,{}).accepted);
    invalid=second;invalid.fraction=std::nextafter(second.fraction,1.f);
    CHECK(!q::CompareRay(ray,first,invalid,base,true,{}).accepted);
    invalid=second;invalid.point[2]=.004f;CHECK(!q::CompareRay(ray,first,invalid,base,true,{}).accepted);
    invalid=second;invalid.point[0]+=1.f;CHECK(!q::CompareRay(ray,first,invalid,base,true,{}).accepted);
    // An intervening thin face, a face tied with the nearer hit and a
    // second body just outside it by one tick are all ambiguous here.
    auto blocker=first;
    ++blocker.id;
    for(float t:{.5f,first.fraction,second.fraction,std::nextafter(second.fraction,1.f)}) {
        blocker.fraction=t;
        CHECK(!q::CompareRay(ray,first,second,base,true,blocker).accepted);
    }
    blocker.fraction=.99f;
    CHECK(q::CompareRay(ray,first,second,base,true,blocker).accepted);
    ray.start[0]=-4.f;ray.finish[0]=4.f;
    first.point[0]=project(first.fraction);second=first;second.point[0]+=.004f;
    const float zero[3]{};
    CHECK(!q::CompareRay(ray,first,second,zero,true,{}).accepted);
    // Small fraction near the start, identical f32 world position.
    ray.start[0]=-45600.f;ray.finish[0]=45540.f;
    first.fraction=.005f;first.point[0]=project(first.fraction);second=first;
    second.fraction=std::nextafter(std::nextafter(first.fraction,1.f),1.f);
    CHECK(q::CompareRay(ray,first,second,zero,true,{}).accepted);
    invalid=second;invalid.fraction=std::nextafter(second.fraction,1.f);
    CHECK(!q::CompareRay(ray,first,invalid,zero,true,{}).accepted);
    invalid=second;invalid.point[0]=std::nextafter(second.point[0],0.f);
    CHECK(!q::CompareRay(ray,first,invalid,zero,true,{}).accepted);
    blocker.fraction=first.fraction;
    CHECK(!q::CompareRay(ray,first,second,zero,true,blocker).accepted);
    std::printf("projection: 515072m adjacent f32 fractions differ by %.4fmm (bound %.4fmm); earlier faces refused\n",
                verdict.error*1000.,verdict.limit*1000.);
}
void DirectoryLimits() {
    using State=plan::Status;
    const auto make=[](unsigned index,double x,double z) {
        plan::Body b{0xA0000000u+index,0,0,index%kPerCell,{}};
        b.bounds.Add(x-1.,z-1.);b.bounds.Add(x+1.,z+1.);
        return b;
    };
    plan::Directory empty,made;
    std::vector<plan::Body> pressure;
    const plan::Frame frame{19,1,0};
    const auto build=[&](){return plan::Build(frame,pressure,empty,made);};
    CHECK(build()==State::Invalid);
    for(unsigned i=0;i<8192;++i)
        pressure.push_back(make(i+1,1024000.*double(i%2)-512000.+double(i/4),1024000.*double((i/2)%2)-512000.));
    CHECK(build()==State::Ready && made.count==4 && made.entries.size()==8192);
    for(const auto& area:made.areas)CHECK(area.size==2048);
    plan::Directory priorSet=std::move(made);
    std::reverse(pressure.begin(),pressure.end());
    pressure[0].id^=1u<<24;
    CHECK(plan::Build({19,2,0},pressure,priorSet,made)==State::Ready && made.retained==8191 && made.moved==0);
    CHECK(plan::Build({19,1,0},pressure,priorSet,made)==State::Invalid && !made.count);
    pressure.push_back(make(8193,2048000.,2048000.));
    CHECK(build()==State::NoRoom && !made.count && made.entries.empty());
    pressure={make(1,0.,0.),make(2,1024000.,0.)};
    pressure[1].id=pressure[0].id^(1u<<24);
    CHECK(build()==State::Duplicate);
    pressure[1]=make(2,1024000.,0.);
    pressure[1].owner=pressure[0].owner=31;
    CHECK(build()==State::JoinedTooWide);
    pressure[1].owner=pressure[0].owner=0;
    pressure[1].motion=pressure[0].motion=19;
    CHECK(build()==State::JoinedTooWide);
    // One bridge through the apparently empty space forbids a split.
    pressure[1].motion=pressure[0].motion=0;
    pressure.push_back(make(3,0.,0.));
    pressure.back().bounds.Add(1024000.,0.);
    CHECK(build()==State::JoinedTooWide);
    pressure.back().bounds.hi[0]=NAN;
    CHECK(build()==State::Invalid);
    pressure={make(1,0.,0.),make(2,1024000.,0.),make(3,512000.,0.)};
    pressure[2].bounds.Add(4097.,0.);
    pressure[2].bounds.Add(1024000.-4097.,0.);
    CHECK(build()==State::JoinedTooWide);
    U mask=0;
    CHECK(plan::Mask(27,127,mask) && mask==(127u<<21));
    CHECK(!plan::Mask(28,1,mask) && !plan::Mask(0,128,mask));
    std::printf("single-world directory: 8192 bodies, 4 islands; refused fifth island, generation and seam controls\n");
}
void TreePressure() {
    namespace tree=plan::tree;
    namespace scan=plan::cast;
    static constexpr unsigned n=8192;
    std::vector<Byte> poolBytes((n+1)*0xB0);
    std::vector<plan::Body> input;
    for(unsigned i=0;i<n;++i) {
        const double x=1024000.*double(i%2)-512000.+double((i/4)%64)*7.25;
        const double z=1024000.*double((i/2)%2)-512000.+double(i/256)*6.125;
        plan::Body part{(0xBAu<<24)|(i+1),0,0,(i/4)%7,{}};
        part.bounds.Add(x-1.25,z-1.5);part.bounds.Add(x+1.25,z+1.5);
        input.push_back(part);
        At<U>(poolBytes.data()+(i+1)*0xB0,0x50)=part.id;
    }
    const auto unchanged=poolBytes;
    plan::Directory dir,blank;
    const plan::Frame frame{274,19,0};
    CHECK(plan::Build(frame,input,blank,dir)==plan::Status::Ready && dir.count==4);
    tree::Index index;
    CHECK(index.Build(dir,input.data(),input.size()) && index.roots==28 && index.nodes>1000);
    const auto visit=[](const void* ref,const void* box,const void* args,unsigned root) {
        using Query=void(__fastcall*)(const void*,const void*,const void*,unsigned);
        reinterpret_cast<Query>(image+0x15FB510)(ref,box,args,root);return true;
    };
    std::vector<U> actual,wanted;
    auto seed=817220u;
    const auto random=[&](){seed=1664525u*seed+1013904223u;return double(seed)/4294967296.;};
    unsigned runs=0,contacts=0;
    for(unsigned pass=0;pass<2;++pass) {
        int regs[4]{};
        __cpuid(regs,1);
        if(pass && !(regs[2]&(1<<9)))break;
        At<U>(cpuData,0x20)=pass ? 0x820000u : 0u;
        for(unsigned sample=0;sample<64;++sample)for(unsigned g=0;g<plan::kLimit;++g) {
            const auto& area=dir.areas[g].bounds;
            const auto x=area.lo[0],z=area.lo[1];
            const double p[]={x+random()*512.,32.,z+random()*255.};
            scan::Path ray{{p[0],p[1],p[2]},{x+random()*512.,31.,z+random()*255.},12,random()};
            if(sample==0)ray={{x-1.,10.,z-1.},{area.hi[0]+1.,10.,area.hi[1]+1.},22};
            if(sample==1)ray={{x,0.,z-1.},{x,40.,z-1.},12};
            if(sample==2)ray={{-900000.,0.,-900000.},{900000.,0.,900000.},11};
            if(sample==3)ray={{area.hi[0]+1.,3.,area.hi[1]+1.},{x-1.,0.,area.hi[1]+1.},11};
            if(sample==4)ray={{x-4096.,10.,z-4096.},{x-512.,10.,z-512.},13};
            wanted.clear();
            for(unsigned j=0;j<n;++j)if(dir.entries[j].island==g) {
                scan::Interval span;
                if(scan::Clip(ray,input[j].bounds,span))wanted.push_back(input[j].id);
            }
            CHECK(index.Visit(dir,frame,input.data(),poolBytes.data(),n+1,g,ray,actual,visit));
            CHECK(actual==wanted);
            if(failed)return;
            ++runs;contacts+=static_cast<unsigned>(wanted.size());
        }
    }
    At<U>(cpuData,0x20)=0;
    CHECK(poolBytes==unchanged);
    const auto g=dir.entries[0].island;
    const scan::Path test{{-512000.,32.,-512000.},{-512000.,-32.,-512000.},22};
    CHECK(index.Visit(dir,frame,input.data(),poolBytes.data(),n+1,g,test,actual,visit) && actual.size()==1);
    At<U>(poolBytes.data()+0xB0,0x50)^=1u<<24;
    CHECK(!index.Visit(dir,frame,input.data(),poolBytes.data(),n+1,g,test,actual,visit));
    CHECK(!index.Visit(dir,{274,20,0},input.data(),poolBytes.data(),n+1,g,test,actual,visit));
    CHECK(!index.Visit(dir,frame,input.data(),poolBytes.data(),n,g,test,actual,visit));
    std::printf("native SIMD tree lookup: %u rows, %u nodes, %u queries, %u matches, no pool writes\n",
                index.roots,index.nodes,runs,contacts);
}
void Advance(Byte* moving) {
    // 0xDF737F uses this integration kernel on ordered linear and
    // angular rates with four copies of the same interval. Advance the
    // physical centre and orientation, with no substitute for a solver.
    alignas(16) const float dt[]={1.f/60.f,1.f/60.f,1.f/60.f,1.f/60.f};
    using Integrate=void(__fastcall*)(const void*,const void*,const void*,void*);
    reinterpret_cast<Integrate>(image+0xE531F0)(moving+0x60,moving+0x70,dt,moving);
}
// The mission trigger 0x1FE080 reads both actor +0x90 matrices live.
// Its mode-0 target is a named mission point. Only horizontal XZ take
// part in the comparison. Never feed it mixed local charts unchanged.
namespace trigger {
struct alignas(16) Item {
    Byte object[0xA0]{},control[0x10]{};
    double east=0,north=0;
    void Set(float x,float z,bool folded) {
        east=folded ? std::round(x/1024.)*1024. : 0.;
        north=folded ? std::round(z/1024.)*1024. : 0.;
        At<float>(object,0x90)=float(x-east);At<float>(object,0x98)=float(z-north);
        At<float>(object,0x9C)=1.f;
        At<U>(control,8)=6;At<U>(control,12)=3;
    }
    double X(){return east+At<float>(object,0x90);}
    double Z(){return north+At<float>(object,0x98);}
    bool Active(){return At<U>(control,8)!=0;}
};
struct Weak {Byte* body;Byte* control;};
using Evaluate=unsigned(__fastcall*)(const void*);
unsigned Stock(Item& target,Item* list,unsigned n,unsigned mode,float radius) {
    alignas(16) Byte factor[0x70]{};
    Weak references[2]{};
    for(unsigned i=0;i<n;++i)references[i]={list[i].object,list[i].control};
    At<U>(factor,0x10)=mode;At<void*>(factor,0x20)=references;
    At<std::uint64_t>(factor,0x30)=n;At<Byte*>(factor,0x38)=target.object;At<Byte*>(factor,0x40)=target.control;
    std::memcpy(factor+0x50,target.object+0x90,16);At<float>(factor,0x60)=radius;
    return reinterpret_cast<Evaluate>(image+0x1FE080)(factor);
}
unsigned World(Item& target,Item* list,unsigned n,unsigned mode,float radius) {
    if(mode==1 && !target.Active())return 3;
    bool any=false;
    for(unsigned i=0;i<n;++i)if(list[i].Active()) {
        any=true;
        const auto dx=float(target.X()-list[i].X()),dz=float(target.Z()-list[i].Z());
        volatile const float x2=dx*dx,z2=dz*dz,r2=radius*radius;
        if(r2>=x2+z2)return 1;
    }
    return any ? 0 : 3;
}
void Run() {
    Item target,probes[2];
    At<float>(target.object,0x94)=20480.f;
    At<float>(probes[0].object,0x94)=-10000.f;
    U seed=17055427;
    const auto coordinate=[&](){seed=seed*1664525u+1013904223u;return float(int(seed>>8)-8388608)*.125f;};
    unsigned queries=0,foreign=0;
    for(unsigned k=0;k<4096;++k) {
        const float x=coordinate(),z=coordinate(),ox=coordinate(),oz=coordinate();
        const float distance=static_cast<float>(std::hypot(double(x)-ox,double(z)-oz));
        for(float radius:{std::nextafter(distance,0.f),distance,std::nextafter(distance,INFINITY)})for(unsigned mode:{0u,1u}) {
            target.Set(x,z,false);probes[0].Set(ox,oz,false);
            const auto expected=Stock(target,probes,1,mode,radius);
            CHECK(At<U>(target.control,8)==6 && At<U>(probes[0].control,8)==6);
            target.Set(x,z,true);probes[0].Set(ox,oz,true);
            CHECK(World(target,probes,1,mode,radius)==expected);
            foreign+=Stock(target,probes,1,mode,radius)!=expected;++queries;
        }
        if(failed)return;
    }
    target.Set(512000.5f,20.f,true);probes[0].Set(-512000.5f,20.f,true);
    CHECK(Stock(target,probes,1,1,2.f)==1);
    CHECK(World(target,probes,1,1,2.f)==0);
    probes[1].Set(512001.f,20.f,true);
    CHECK(World(target,probes,2,1,2.f)==1);
    At<U>(probes[1].control,8)=0;
    CHECK(World(target,probes,2,1,2.f)==0);
    At<U>(probes[0].control,8)=0;
    CHECK(Stock(target,probes,2,1,2.f)==3 && World(target,probes,2,1,2.f)==3);
    probes[0].Set(512000.f,20.f,true);
    At<U>(target.control,8)=0;
    CHECK(Stock(target,probes,2,1,2.f)==3 && World(target,probes,2,1,2.f)==3);
    CHECK(Stock(target,probes,2,0,2.f)==1 && World(target,probes,2,0,2.f)==1);
    CHECK(queries==24576 && foreign>5000);
    std::printf("actual mission threshold: %u world comparisons, %u wrong under naive chart folding, expired references checked\n",
                queries,foreign);
}
} // namespace trigger
void Attitude() {
    auto* moving=moves[kLast];
    At<double>(moving,0x10)=.125;
    At<double>(moving,0x18)=32.25;
    At<double>(moving,0x20)=-.375;
    At<float>(moving,0x60)=120.f;
    At<float>(moving,0x64)=-30.f;
    At<float>(moving,0x68)=180.f;
    At<float>(moving,0x74)=.5f;
    alignas(16) Byte same[0x80]{};
    std::memcpy(same,moving,sizeof same);
    double east=0.,north=0.;
    Update(kLast);
    for(unsigned step=1;step<=240;++step) {
        Advance(same);Advance(moving);Update(kLast);
        if(step%30==0) {
            alignas(16) float by[]={east ? 65536.f : -65536.f,0.f,north ? -32768.f : 32768.f,0.f};
            const auto was=PoseOf(kLast);
            ShiftRange(pool.world,by,kLast,kLast+1,kLast,kLast+1);
            CHECK(was.NativeTranslation(PoseOf(kLast),by));
            east-=by[0];north-=by[2];
        }
        CHECK(Owner(kLast) && At<double>(moving,0x10)+east==.125+step*2. &&
              At<double>(moving,0x18)==32.25-step*.5 && At<double>(moving,0x20)+north==-.375+step*double(180.f*(1.f/60.f)));
        CHECK(At<double>(moving,0x10)+east==At<double>(same,0x10) &&
              At<double>(moving,0x18)==At<double>(same,0x18) && At<double>(moving,0x20)+north==At<double>(same,0x20));
        CHECK(!std::memcmp(same,moving,16) && !std::memcmp(same+0x60,moving+0x60,32));
    }
    CHECK(!east && !north && std::abs(At<float>(moving,4)-std::sin(1.))<.0001 &&
          std::abs(At<float>(moving,12)-std::cos(1.))<.0001);
    std::printf("native integration: 240 oblique travel samples, 8 orthogonal shifts, yaw quaternion %.6f/%.6f\n",
                At<float>(moving,4),At<float>(moving,12));
    std::memset(moving,0,16);At<float>(moving,0x0C)=1.f;
    std::memset(moving+0x60,0,32);
    At<double>(moving,0x18)=32.25;At<double>(moving,0x20)=0.;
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
    AssignRows(2);
    if(failed)return;
    StrikeChecks();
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
                const auto priorHit=WorldRay(start-2.,start+2.);
                CHECK(priorHit.id==id);
                CHECK(Transfer(id,next,anchor));
                if(failed)return;
                Publish();
                const auto nextHit=WorldRay(start-2.,start+2.);
                CHECK(nextHit.id==id && std::abs(priorHit.x-nextHit.x)<.003 && nextHit.normal<-.999f);
                const float local=float(start-anchor);
                for(unsigned c=0;c<kCells;++c)CHECK(Query(int(c),local,1.f).Has(kLast)==(c==next));
            }
            // Prescribe the linear rate. The native kernel integrates
            // the same double motion that the real bounds task reads.
            Advance(moves[kLast]);
            Update(kLast);Publish();
            const auto candidate=Collide();
            CHECK(!candidate.foreign && candidate.total==candidate.travel[target]);
            arrivals[0]+=candidate.travel[0];arrivals[1]+=candidate.travel[1];
            CHECK(Owner(kLast) && Absolute(kLast)==start+16.*sign);
            CHECK(std::abs(At<float>(bodies[kLast],0x30))<=kHandoff+32.);
            if(std::abs(Absolute(kLast)-kDistance*.5)<8.) {
                AssignRows(3);
                if(failed)return;
                // A nearer moving body in a third island must block
                // both shots. The destination is visited before the
                // transit island on purpose, so order matters here.
                const auto a=WorldRay(64.,kDistance+16.);
                const auto b=WorldRay(kDistance-64.,-16.);
                CHECK(a.id==id && b.id==id);
                CHECK(std::abs(a.x-Absolute(kLast)+.22)<.003 && std::abs(b.x-Absolute(kLast)-.22)<.003);
                CHECK(a.normal<-.999f && b.normal>.999f);
                CHECK(!WorldRay(64.,kDistance+16.,.24f).id);
                std::printf("native rays: %.3f / %.3f m, first contact %08X\n",a.x,b.x,id);
            }
            CommitBounds();
            ++steps;
            if(failed)return;
        }
        CHECK(Absolute(kLast)==end && arrivals[target]==2 && arrivals[1-target]==0);
        AssignRows(2);
        if(failed)return;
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
    if(!failed)TreePressure();
    if(!failed)trigger::Run();
    if(!failed)Attitude();
    if(!failed)Track();
    if(!failed)exchangetest::Run();
    shapes=nullptr;systemSlot=nullptr;cpu=nullptr;
}
} // namespace islands
