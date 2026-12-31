#include "../src/sim_lod.cpp"
#include "../src/perf_census.cpp"
#include <cstdlib>
#include <cstdarg>
#include <limits>
#include <thread>

namespace crew {
namespace fixture {
Config config{};
SceneStep tick{nullptr,1,1};
bool zoom=false,paused=false,heat=false,network=false,bones=true,hook=false;
int locals=1;
alignas(16) unsigned char localActor[0x3000]{};
ObjRef aimed[3]{};
unsigned scans=0;
bool completeScan=true;
const void* listedJet=nullptr;
unsigned censusLines=0,teamScans=0,reportedTeams=0;
char censusLog[6][256]{};
unsigned span=1;
const void* authorityObject=nullptr;
stepab::Note note=nullptr;
ObjectUpdateFilter filter=nullptr;
}
unsigned char* image=nullptr;
const Config& Cfg() noexcept {return fixture::config;}
void Log(const char* format,...) noexcept {
    if(std::strstr(format,"PERF CENSUS TEAM")){
        va_list args;
        va_start(args,format);
        const int team=va_arg(args,int);
        va_end(args);
        if(team_native::TeamRow(team))fixture::reportedTeams|=1u<<team;
    }
    if(!std::strstr(format,"PERF SIMLOD census"))return;
    va_list args;
    va_start(args,format);
    std::vsnprintf(fixture::censusLog[fixture::censusLines++%6],256,format,args);
    va_end(args);
}
jet::Jet* jet::FindJet(const unsigned char* v) noexcept {
    static Jet fake{};
    return v==fixture::listedJet?&fake:nullptr;
}
int GameContentId() noexcept {return 0;}
const wchar_t* WeaponFile(const unsigned char*,std::size_t*) noexcept {return nullptr;}
const wchar_t* DiagnosticWeaponFile(const unsigned char*,std::size_t*) noexcept {return nullptr;}
int NativeTeamRows() noexcept {
    ++fixture::teamScans;
    const auto* manager=At<const unsigned char*>(image,team_native::kManager);
    return At<int>(manager,team_native::kRowCount);
}
int LocalPlayers(unsigned char** out,int) noexcept {out[0]=fixture::localActor;return fixture::locals;}
bool VisitPlayerLocks(const unsigned char* human,LockVisitor visit,unsigned) noexcept {
    if(human!=fixture::localActor)return false;
    ++fixture::scans;
    for(auto ref:fixture::aimed)if(ref)visit(ref.obj,ref.ctrl);
    return fixture::completeScan;
}
bool InfantryScopeNow(InfantryScopeCue*) noexcept {return fixture::zoom;}
bool GamePaused() noexcept {return fixture::paused;}
SceneStep SceneStepNow() noexcept {return fixture::tick;}
thermal::Status thermal::GetStatus(const void*) noexcept {
    Status s{};
    if(fixture::heat)s.requested=Mode::whiteHot;
    return s;
}
bool edf41net::Online() noexcept {return fixture::network;}
bool OnlineRunsHere(const void* o) noexcept {return o==fixture::authorityObject;}
ObjectPoseSites sites{true,true};
ObjectPoseSites ReadyObjectPoseSites() noexcept {return fixture::bones?sites:ObjectPoseSites{};}
void SetObjectUpdateSpan(unsigned n) noexcept {fixture::span=n;}
bool SetObjectUpdateFilter(ObjectUpdateFilter f) noexcept {
    if(!fixture::hook)return false;
    fixture::filter=f;
    return true;
}
void stepab::AddNote(stepab::Note f) noexcept {fixture::note=f;}
bool IsSoldierClass(const void* o) noexcept {
    return simlod::KindOf(At<const unsigned char*>(o,0))==simlod::Kind::soldier;
}
bool KnownVehicle(const void* o) noexcept {
    const auto k=simlod::KindOf(At<const unsigned char*>(o,0));
    return k==simlod::Kind::ground || k==simlod::Kind::air;
}
const char* VehicleClassName(const void* o) noexcept {
    if(!KnownVehicle(o))return "vehicle";
    return At<const void*>(o,0)==image+kVt506?"506_Helicopter":"402_Rocket";
}
}
namespace {
using namespace crew;
using namespace crew::simlod;
using namespace crew::fixture;
unsigned checks=0;
void Check(bool ok,const char* condition,int line){
    ++checks;
    if(!ok){std::printf("FAIL line %d step %u: %s\n",line,tick.count-1,condition);std::exit(1);}
}
#define CHECK(c) Check((c),#c,__LINE__)
constexpr unsigned soldier=0x17CDF28,human=0x17C0BD0,ground=0x17D8B50,air=0x17DB238;
constexpr unsigned bit=1u<<static_cast<unsigned>(stepab::Item::distant);
struct Actor {
    alignas(16) unsigned char o[0x3000]{};
    alignas(16) int ctrl[4]{0,0,1,1},other[4]{0,0,1,1};
    explicit Actor(unsigned type=soldier,float x=650.f){
        Put<void*>(o,0,image+type);
        Put<void*>(o,kSelf,o);
        Put<void*>(o,kSelfCtrl,ctrl);
        Put<float>(o,kHp,200.f);
        Put<float>(o,kPosition,x);
        o[0x711]=2;
        if(type==soldier)o[0x12D4]=1;
    }
    ~Actor(){Reset();CHECK(ctrl[3]==1 && other[3]==1);}
};
unsigned Used(){
    unsigned count=0;
    for(unsigned i=0;i<kRows;++i)if(rows[i].owner)++count;
    return count;
}
float camera[16]{};
StepArg arg{};
void Start(bool see=true){
    ++tick.count;
    arg={.016f,0,1,tick.count-1};
    if(see)SeeView(camera,1.2f);
}
struct Seen {bool original;int flag;unsigned steps;StepArg value;};
Seen seen{};
void __fastcall Capture(void* o,void* a){
    seen={a==&arg,At<int>(o,0x9CC),span,*static_cast<StepArg*>(a)};
    if(a!=&arg)CHECK((reinterpret_cast<std::uintptr_t>(a)&15)==0);
}
std::uintptr_t __fastcall Update(void* o,void* a){Capture(o,a);return 0x12345678;}
struct Pair {Seen pre,post;};
Pair Both(Actor& actor){
    const auto original=arg;
    Pre(actor.o,&arg,&Capture);
    Pair p{seen,{}};
    CHECK(filter(actor.o,&arg,&Update)==0x12345678);
    p.post=seen;
    CHECK(!std::memcmp(&original,&arg,sizeof arg) && span==1);
    for(auto s:{p.pre,p.post}){
        auto expected=arg;
        if(!s.original)expected.remaining=arg.remaining?0:1;
        CHECK(!std::memcmp(&s.value,&expected,sizeof arg));
    }
    CHECK(p.pre.steps==1);
    return p;
}
bool Stock(Pair p){return p.pre.original && p.post.original && p.post.steps==1;}
void Warm(Actor& a,unsigned n=3){
    for(unsigned i=0;i<12;++i){Start();CHECK(Stock(Both(a)) && Period(a.o)==1);}
    Start();Both(a);CHECK(Period(a.o)==n);
}
void Timing(){
    Actor a(human,300);
    for(unsigned i=0;i<32;++i){Start();CHECK(Stock(Both(a)) && Period(a.o)==1);}
    Put<float>(a.o,kPosition,650);
    Warm(a);
    unsigned last=0,expected=0,skips=0;
    for(unsigned i=1;i<=1000;++i){
        Start();
        const auto p=Both(a);
        CHECK(p.pre.original==p.post.original);
        CHECK(At<int>(a.o,0x9CC)==0);
        if(p.pre.original){
            if(last)CHECK(i-last==expected && i-last<=3);
            last=i;expected=p.post.steps;
        }else{
            ++skips;
            CHECK(p.pre.flag==2 && p.post.flag==2 && p.post.steps==1);
        }
    }
    CHECK(skips>600 && stats.gap==3);
    Put<int>(a.o,0x9CC,1);
    bool observed=false;
    for(int i=0;i<3;++i){
        Start();const auto p=Both(a);
        if(!p.pre.original){observed=true;CHECK(p.pre.flag==1 && p.post.flag==1);}
        CHECK(At<int>(a.o,0x9CC)==1);
    }
    CHECK(observed);
    Put<int>(a.o,0x9CC,0);
    bool caught=false,fullThrow=false;
    for(int i=0;i<4;++i){
        Start();Pre(a.o,&arg,&Capture);
        try {
            filter(a.o,&arg,+[](void* o,void* data)->std::uintptr_t{
                Capture(o,data);
                throw 7;
            });
            CHECK(false);
        }catch(int value){
            CHECK(value==7 && At<int>(a.o,0x9CC)==0 && span==1);
            if(!seen.original){CHECK(seen.flag==2);caught=true;}
            if(seen.steps==3)fullThrow=true;
        }
    }
    CHECK(caught && fullThrow);
    char buffer[256]{};
    Report(1);
    CHECK(note(buffer,sizeof buffer)>0 && std::strstr(buffer,"gap=3 faults=0"));
    CHECK(note(buffer,sizeof buffer)>0 && std::strstr(buffer,"tracked=0 two=0 three=0 skip4=0 skip5=0 gap=0 faults=0"));
}

void Holds(){
    Actor playerActor;
    playerActor.o[kHumanPlayer]=1;
    Put<void*>(playerActor.o,kHumanPad,playerActor.o);
    for(unsigned reason=0;reason<7;++reason){
        Actor a;
        Warm(a);
        Start();
        if(reason==0)Put<float>(a.o,kHp,195);
        if(reason==1)a.o[0x1180]=1;
        if(reason==2)Put<float>(a.o,kPosition,650.31f);
        if(reason==3){camera[10]=0;camera[8]=1;SeeView(camera,1.2f);}
        if(reason==4)NoteDamage(playerActor.o,a.o);
        if(reason==5)NoteDamage(a.o,playerActor.o);
        if(reason==6)NoteDamage(nullptr,a.o);
        const unsigned duration=reason==3?30u:reason==4 || reason==5?300u:12u;
        for(unsigned i=0;i<duration;++i){
            if(i)Start();
            CHECK(Stock(Both(a)) && Period(a.o)==1);
            camera[8]=0;camera[10]=1;
            a.o[0x1180]=0;
        }
        Start();Both(a);CHECK(Period(a.o)==3);
    }
    for(unsigned reason=0;reason<6;++reason){
        Actor a;
        Warm(a);
        if(reason==0)Put<float>(a.o,kPosition,249);
        if(reason==1)a.o[kDead]=1;
        if(reason==2)Put<void*>(a.o,kSelf,nullptr);
        if(reason==3)Put<float>(a.o,kHp,0);
        if(reason==4)Put<float>(a.o,kHp,std::numeric_limits<float>::quiet_NaN());
        if(reason==5)Put<float>(a.o,kPosition,std::numeric_limits<float>::infinity());
        for(int i=0;i<14;++i){Start();CHECK(Stock(Both(a)) && Period(a.o)==1);}
    }
}

void Combat(){
    Actor playerActor,unknown(0x1000);
    const auto base=reinterpret_cast<std::uintptr_t>(image);
    soldier_identity::checkedBase=base;
    std::uintptr_t clones[2][2]={{base+soldier_identity::kAssultSoldierCol,0},{base+soldier_identity::kAssultSoldierCol,0}};
    playerActor.o[kHumanPlayer]=1;
    Put<void*>(playerActor.o,kHumanPad,playerActor.o);
    unsigned char seat[kSeatStride]{};
    Put<void*>(seat,kSeatRider,playerActor.o);
    Put<void*>(seat,kSeatRiderCtrl,playerActor.ctrl);
    Put<void*>(unknown.o,kSeats,seat);
    Put<std::uint64_t>(unknown.o,kSeatCount,1);
    CHECK(!IsPlayers(unknown.o));
    for(auto& clone:clones){
        Put<void*>(playerActor.o,0,clone+1);
        CHECK(IsPlayers(playerActor.o));
        Actor a(human);
        Warm(a);
        Start();NoteDamage(playerActor.o,a.o);
        CHECK(Stock(Both(a)) && Lookup(a.o)->hold.until==arg.step+300);
    }
    soldier_identity::checkedBase=0;
    Put<void*>(playerActor.o,0,image+soldier);
    for(unsigned reason=0;reason<4;++reason){
        Actor a(human),v(ground);
        Warm(a);
        Start();
        if(reason==0)NoteFire(a.o);
        if(reason==1)NoteDamage(a.o,v.o);
        if(reason==2)NoteDamage(unknown.o,a.o);
        if(reason==3)NoteDamage(a.o,playerActor.o);
        const unsigned duration=reason==3?300u:12u;
        for(unsigned i=0;i<duration;++i){
            if(i)Start();
            CHECK(Stock(Both(a)) && Period(a.o)==1);
        }
        Start();Both(a);CHECK(Period(a.o)==3);
    }
    for(unsigned reason=0;reason<3;++reason){
        Actor a,b(human),v(ground);
        for(int i=0;i<20;++i){Start();Both(a);Both(v);}
        Start();NoteDamage(playerActor.o,a.o);
        zoom=reason==0;heat=reason==1;
        for(unsigned i=0;i<20;++i){
            Start(reason!=2);
            if(reason==2)SeeView(nullptr,0);
            CHECK(Stock(Both(a)) && Stock(Both(v)) && !Lookup(v.o)->cadence.reduced);
            if(!i)NoteDamage(playerActor.o,b.o); // before b's first decision
            NoteFire(v.o);
            CHECK(Stock(Both(b)));
        }
        zoom=heat=false;
        for(unsigned i=1;i<=13;++i){
            Start();Both(a);Both(b);Both(v);
            CHECK(Period(a.o)==1 && Period(b.o)==1 && Period(v.o)==(i<12?1u:2u));
        }
    }
}
void Globals(){
    for(unsigned reason=0;reason<6;++reason){
        Actor a;
        Warm(a);
        locals=reason==0?2:1;zoom=reason==1;heat=reason==2;paused=reason==3;config.simLod=reason!=4;
        if(reason==5)for(unsigned i=0;i<3;++i){Start(false);Both(a);CHECK(Period(a.o)==3);}
        Start(reason!=5);
        CHECK(Stock(Both(a)) && Period(a.o)==1);
        if(reason==4)CHECK(Used()==0 && a.ctrl[3]==1);
        else CHECK(Used()==1 && a.ctrl[3]==2 && !Lookup(a.o)->cadence.reduced);
        locals=1;zoom=heat=paused=false;config.simLod=true;
    }
    Actor s,h(human),g(ground),f(air);
    bones=false;
    bool wheel=false;
    for(unsigned i=0;i<24;++i){
        Start();
        CHECK(Stock(Both(s)) && Stock(Both(h)));
        auto p=Both(g);
        CHECK(p.post.original);
        if(!p.pre.original)wheel=true;
        CHECK(Stock(Both(f)));
    }
    CHECK(wheel && Period(g.o)==2 && Period(f.o)==3);
    bones=true;
    for(unsigned mask=0;mask<8;++mask){
        Reset();
        sites=ObjectPoseSites::From((mask&1)!=0,(mask&2)!=0,(mask&4)!=0);
        for(unsigned i=0;i<18;++i){
            Start();
            const auto ps=Both(s),ph=Both(h);
            if(!(mask&1))CHECK(Stock(ps));
            if((mask&6)!=6)CHECK(Stock(ph));
        }
        CHECK(Period(s.o)==((mask&1)?3u:1u) && Period(h.o)==((mask&6)==6?3u:1u));
    }
    Reset();
    for(unsigned phase=0;phase<2;++phase){
        for(unsigned i=0;i<18;++i){
            Start();
            for(auto* a:{&s,&h,&g,&f}){
                const auto p=Both(*a);
                if(i<12)CHECK(Stock(p) && Period(a->o)==1);
                else CHECK(Period(a->o)>1);
            }
        }
        CHECK(Used()==4);
        stepab::meter.held.store(bit);
        Start();
        for(auto* a:{&s,&h,&g,&f})CHECK(Stock(Both(*a)) && a->ctrl[3]==1);
        CHECK(Used()==0);
        stepab::meter.held.store(0);
    }
}

void ViewProtection(){
    Actor a,b,c;
    for(int i=0;i<18;++i){Start();Both(a);Both(b);Both(c);}
    CHECK(Period(a.o)==3 && Period(b.o)==3 && Period(c.o)==3);
    aimed[0]=ObjRef::Of(a.o);aimed[1]=ObjRef::Of(b.o);aimed[2]={c.o,c.other};
    const unsigned before=scans;
    Start();Both(a);Both(b);Both(c);
    CHECK(Period(a.o)==1 && Period(b.o)==1 && Period(c.o)==3 && scans==before+1);
    for(auto& ref:aimed)ref={};
    completeScan=false;
    Start();CHECK(Stock(Both(a)) && Period(a.o)==1);
    completeScan=true;
    Start();Both(a);CHECK(Period(a.o)==3);
    Put<float>(localActor,kPosition,645);
    camera[13]=700;
    Start();Both(a);CHECK(Period(a.o)==1);
    Put<float>(localActor,kPosition,0);
    camera[13]=0;camera[12]=640;
    Start();Both(a);CHECK(Period(a.o)==1);
    camera[12]=0;
    camera[8]=1;camera[10]=0;
    for(unsigned i=0;i<45;++i){Start();Both(a);CHECK(Period(a.o)==1);}
    camera[8]=0;camera[10]=1;
    for(unsigned i=1;i<=30;++i){Start();Both(a);CHECK(Period(a.o)==(i<30?1u:3u));}
}
void Census(){
    // Exercise the production collector against one-node sets and real locks.
    auto* saved=image;
    image=static_cast<unsigned char*>(VirtualAlloc(nullptr,team_native::kManager+8,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));
    CHECK(image);
    Put<void*>(localActor,0,image+soldier);
    alignas(16) unsigned char manager[0x50]{},systemData[0x400]{};
    alignas(16) unsigned char table[team_native::kTeamCapacity][team_native::kRowStride]{};
    alignas(16) unsigned char heads[team_native::kTeamCapacity][0x20]{},nodes[team_native::kTeamCapacity][0x30]{};
    Put<void*>(image,team_native::kManager,manager);
    Put<void*>(image,perfcensus::kSystem,systemData);
    Put<void*>(manager,team_native::kRows,table);
    Put<std::uint64_t>(manager,team_native::kRowCount,7);
    auto* teamLock=reinterpret_cast<CRITICAL_SECTION*>(manager+team_native::kLock);
    auto* sceneLock=reinterpret_cast<CRITICAL_SECTION*>(systemData+perfcensus::kSystemLock);
    InitializeCriticalSection(teamLock);InitializeCriticalSection(sceneLock);
    const auto member=[&](int team,const unsigned char* o){
        auto* head=heads[team];
        auto* node=nodes[team];
        Put<void*>(table[team],0,head);
        head[perfcensus::kNodeIsNil]=1;
        Put<void*>(head,perfcensus::kNodeLeft,node);
        Put<void*>(node,perfcensus::kNodeRight,head);
        Put<void*>(node,perfcensus::kNodeParent,head);
        Put<const void*>(node,perfcensus::kNodeObject,o);
    };
    Actor s(soldier,1100),h(human,150),g(ground,400),f(air,800),j(air,500),other(0x1000,50),gone;
    gone.o[kDead]=1;
    int n=0;
    for(const auto* a:{&s,&h,&g,&f,&j,&other,&gone})member(n++,a->o);
    listedJet=j.o;
    Put<float>(localActor,kPosition,1105);
    for(unsigned i=0;i<8;++i){Start();Both(g);}
    Report(8);CHECK(!teamScans && !censusLines);
    config.simLod=false;config.perfProbe=1;
    tick.count=(tick.count+8)&~7u;
    for(unsigned i=0;i<16;++i){
        Start();
        if(!i){NoteFire(h.o);NoteDamage(nullptr,j.o);NoteRound(s.o,s.ctrl);}
        if(i==8){Put<float>(g.o,kHp,175);member(6,nullptr);}
        CHECK(Stock(Both(g)) && Stock(Both(f)) && !Used());
    }
    CHECK(teamScans==2 && census::samples==2 && census::sums[2].engaged==1);
    for(const auto& t:census::sums)CHECK(t.n==2);
    CHECK(census::sums[0].engaged==2 && census::sums[4].engaged==2);
    Report(16);
    CHECK(censusLines==6 && census::samples==0);
    CHECK(!std::strcmp(censusLog[0],"PERF SIMLOD census kind=soldier n=1 near150=1 d150_400=0 d400_800=0 far800=0 engaged=1"));
    CHECK(std::strstr(censusLog[1],"kind=humanoid n=1 near150=0 d150_400=1 d400_800=0 far800=0 engaged=1"));
    CHECK(std::strstr(censusLog[2],"kind=ground n=1 near150=0 d150_400=0 d400_800=1"));
    CHECK(std::strstr(censusLog[3],"kind=air n=1 near150=0 d150_400=1"));
    CHECK(std::strstr(censusLog[4],"kind=jet n=1 near150=0 d150_400=0 d400_800=1 far800=0 engaged=1"));
    CHECK(std::strstr(censusLog[5],"kind=other n=1 near150=1"));
    Put<float>(localActor,kPosition,0);
    Put<void*>(s.o,kSelfCtrl,s.other);
    Start();Both(g);
    CHECK(census::sums[0].engaged==0 && census::sums[3].bins[3]==1 && census::sums[1].engaged==1);
    Report(1);
    tick.count+=287;Start();Both(g);
    CHECK(census::samples==1 && census::sums[1].engaged==0 && census::sums[2].engaged==1);
    Report(1);
    tick.count+=7;Start();
    camera[12]=1095;SeeView(camera,.4f);Both(g);
    CHECK(!view.valid && census::sums[0].bins[0]==1);
    camera[12]=0;Report(1);
    Actor seven(soldier,70),ten(human,500),eleven(ground,900);
    member(7,seven.o);member(10,ten.o);member(11,eleven.o);
    const unsigned char* out=nullptr;
    CHECK(!perfcensus::CollectTeamObjects(7,&out,1));
    Put<std::uint64_t>(manager,team_native::kRowCount,team_native::kTeamCapacity);
    CHECK(perfcensus::CollectTeamObjects(7,&out,1)==1 && out==seven.o);
    CHECK(perfcensus::CollectTeamObjects(10,&out,1)==1 && out==ten.o);
    CHECK(perfcensus::CollectTeamObjects(11,&out,1)==1 && out==eleven.o);
    CHECK(!perfcensus::CollectTeamObjects(-1,&out,1) && !perfcensus::CollectTeamObjects(16,&out,1));
    tick.count+=7;Start();NoteFire(seven.o);NoteFire(ten.o);NoteFire(eleven.o);Both(g);
    CHECK(census::sums[0].n==2 && census::sums[0].bins[0]==1 && census::sums[0].engaged==1);
    CHECK(census::sums[1].n==2 && census::sums[1].bins[2]==1 && census::sums[1].engaged==1);
    // The original ground vehicle's damage is now over 300 steps old.
    CHECK(census::sums[2].n==2 && census::sums[2].bins[3]==1 && census::sums[2].engaged==1);
    Report(1);
    config.debug=true;
    perfcensus::Sample();
    Put<std::uint64_t>(manager,team_native::kRowCount,7);
    perfcensus::Report();
    CHECK(reportedTeams==(0x3fu|(1u<<7)|(1u<<10)|(1u<<11)));
    config.debug=false;
    config.simLod=true;
    Warm(g,2);
    Start();NoteRound(g.o,g.ctrl);Both(g);CHECK(Period(g.o)==2);
    config.perfProbe=0;
    listedJet=nullptr;
    DeleteCriticalSection(teamLock);DeleteCriticalSection(sceneLock);
    VirtualFree(image,0,MEM_RELEASE);image=saved;
    Put<void*>(localActor,0,image+soldier);
}
void Network(){
    Actor s,h(human),g(ground),f(air,300);
    network=true;authorityObject=s.o;
    bool reduced=false;
    for(unsigned i=0;i<30;++i){
        Start();
        CHECK(Stock(Both(s)) && Period(s.o)==1);
        CHECK(Stock(Both(g)) && Period(g.o)==1);
        if(!Both(h).post.original)reduced=true;
        CHECK(Stock(Both(f)));
    }
    CHECK(reduced && Period(f.o)==2);
    authorityObject=nullptr;
    reduced=false;
    for(int i=0;i<6;++i){Start();if(!Both(s).post.original)reduced=true;}
    CHECK(reduced && Period(s.o)==3);
    network=false;
}

void Occupied(){
    Actor vehicle(ground),rider,target;
    unsigned char seat[kSeatStride]{};
    Warm(vehicle,2);
    rider.o[kHumanPlayer]=1;
    Put<void*>(rider.o,kHumanPad,rider.o);
    Put<void*>(seat,kSeatRider,rider.o);
    Put<void*>(seat,kSeatRiderCtrl,rider.ctrl);
    Put<void*>(vehicle.o,kSeats,seat);
    Put<std::uint64_t>(vehicle.o,kSeatCount,1);
    for(unsigned i=0;i<15;++i){
        Start();
        CHECK(Stock(Both(vehicle)) && Period(vehicle.o)==1);
        Both(target);
    }
    CHECK(Period(target.o)==3);
    Start();
    NoteDamage(vehicle.o,target.o);
    CHECK(Stock(Both(target)) && Period(target.o)==1);
    CHECK(Lookup(vehicle.o)->hold.until==arg.step+300 && Lookup(target.o)->hold.until==arg.step+300);
}
void CatchUp(){
    Actor a;
    Warm(a);
    Start();CHECK(Both(a).post.steps==3);
    Start();CHECK(!Both(a).post.original);
    Start();
    arg.count=3;arg.remaining=2;
    CHECK(Stock(Both(a)));
    Start();arg.count=3;arg.remaining=1;
    const auto due=Both(a);
    CHECK(!due.pre.original && !due.post.original && due.post.steps==1);
    Start();arg.count=3;
    CHECK(Stock(Both(a)));
    {
        Reset();
        Actor scoped(soldier,350);
        Warm(scoped,2);
        Start();CHECK(Both(scoped).post.steps==2);
        zoom=true;
        Start();arg.count=3;arg.remaining=2;
        CHECK(Stock(Both(scoped)) && !Lookup(scoped.o)->cadence.reduced);
        Start();arg.count=3;arg.remaining=1;
        CHECK(!Both(scoped).post.original && Period(scoped.o)==1);
        Start();arg.count=3;CHECK(Stock(Both(scoped)));
        zoom=false;
    }
    for(unsigned type:{soldier,human,ground})for(int mode:{0,1,2}){
        Reset(); // first reduced write has phase zero
        Actor b(type,350);
        if(type==soldier)b.o[0x12D4]=static_cast<unsigned char>(mode);
        else Put<int>(b.o,0x9CC,mode);
        Warm(b,2);
        Start();
        const bool scaled=type==soldier?mode!=0:type==human && mode!=1;
        CHECK(Both(b).post.steps==(scaled?2u:1u));
        Start();CHECK(!Both(b).pre.original);
        Start();arg.count=3;arg.remaining=2;
        const auto promoted=Both(b);
        CHECK(!promoted.pre.original && promoted.post.original==(type==ground));
        CHECK(promoted.post.steps==(scaled && (type!=human || mode==2)?2u:1u));
        for(int i=1;i>=0;--i){
            Start();arg.count=3;arg.remaining=i;
            CHECK(Stock(Both(b)));
        }
    }
}

void Interrupted(){
    unsigned intervals[3]{},promises[3]{};
    for(unsigned reason=0;reason<3;++reason){
        Actor a(soldier,350);
        Warm(a,2);
        Start();
        const auto promised=Both(a).post.steps;
        CHECK(promised==2);
        promises[reason]=promised;
        unsigned elapsed=0;
        if(reason==0)config.simLod=false;
        if(reason==1)stepab::meter.held.store(bit);
        if(reason==2){
            Start();CHECK(Both(a).post.value.remaining==1);
            ++elapsed;
            tick.count+=37; // paused scene counters are not simulation steps
        }
        const int count=reason==2?2:3;
        for(int left=count-1;left>=0;--left){
            Start();arg.count=count;arg.remaining=left;
            const auto p=Both(a);
            ++elapsed;
            if(!p.post.value.remaining && !intervals[reason])intervals[reason]=elapsed;
            if(left==count-1 && !p.post.value.remaining){
                CHECK(!p.pre.value.remaining && p.post.steps==static_cast<unsigned>(left));
                CHECK(!Lookup(a.o) && a.ctrl[3]==1);
            }else CHECK(Stock(p));
            if(reason!=2)CHECK(!Used());
        }
        config.simLod=true;stepab::meter.held.store(0);
    }
    std::printf("first writes after ini/StepAb/pause: %u/%u/%u actual steps\n",intervals[0],intervals[1],intervals[2]);
    for(unsigned i=0;i<3;++i){
        CHECK(intervals[i] && intervals[i]<=promises[i]);
        CHECK(intervals[i]==(i==2?2u:1u));
    }
    for(int reason=0;reason<7;++reason){
        Actor a(soldier,350);
        if(reason==0)a.o[0x12D4]=0; // phase two, but the actual write wasn't scaled
        Warm(a,2);
        Start();CHECK(Both(a).post.steps==(reason==0?1u:2u));
        if(reason==1)Put<void*>(a.o,kSelfCtrl,a.other);
        if(reason==2)Put<void*>(a.o,0,image+human);
        if(reason==3)Put<void*>(a.o,8,image);
        if(reason==4)a.o[0x18]|=4;
        if(reason==5)Reset();
        if(reason==6){
            Start();arg.count=2;CHECK(Stock(Both(a))); // already settled
        }
        config.simLod=false;
        Start();arg.count=3;arg.remaining=2;
        CHECK(Stock(Both(a)) && !Used() && !retiring && a.ctrl[3]==1 && a.other[3]==1);
        config.simLod=true;
    }
    for(unsigned type:{soldier,human}){
        Actor a(type,350);
        if(type==human)Put<int>(a.o,0x9CC,2);
        Warm(a,2);
        Start();CHECK(Both(a).post.steps==2);
        // The native mode now writes even on a non-final step.
        if(type==soldier)a.o[0x12D4]=0;
        else Put<int>(a.o,0x9CC,0);
        Start();arg.count=3;arg.remaining=2;
        CHECK(Stock(Both(a)) && !Lookup(a.o)->owesWrite);
        config.simLod=false;
        Start();arg.count=3;arg.remaining=1;
        CHECK(Stock(Both(a)) && !Used());
        config.simLod=true;
    }
    Actor h(human,350),other;
    Put<int>(h.o,0x9CC,2);
    Warm(h,2);
    Start();CHECK(Both(h).post.steps==2);
    config.simLod=false;
    Start();arg.count=3;arg.remaining=2;
    CHECK(Stock(Both(other)) && Used()==1 && retiring==1);
    Pre(h.o,&arg,&Capture);
    CHECK(!seen.value.remaining && h.ctrl[3]==2);
    filter(h.o,&arg,+[](void* o,void* data)->std::uintptr_t{
        CHECK(Lookup(o) && Lookup(o)->retiring && span==2 && !static_cast<StepArg*>(data)->remaining);
        return 0;
    });
    CHECK(!Used() && !retiring && h.ctrl[3]==1 && span==1);
    CHECK(Stock(Both(other)) && !Used());
    config.simLod=true;
}
void Identity(){
    Actor a;
    Warm(a);
    CHECK(a.ctrl[3]==2);
    Put<void*>(a.o,kSelfCtrl,a.other);
    Warm(a);
    CHECK(a.ctrl[3]==1 && a.other[3]==2);
    Put<void*>(a.o,0,image+human);
    Warm(a);
    CHECK(a.other[3]==2);
    Put<void*>(a.o,8,image);
    Warm(a);
    CHECK(a.other[3]==2);
    Reset();
    CHECK(!Used() && a.other[3]==1);
    unsigned char clone[128]{};
    std::memcpy(clone,image+human,sizeof clone);
    for(void* vt:{static_cast<void*>(clone),static_cast<void*>(image+0x17C0BD8)}){
        Put<void*>(a.o,0,vt);
        for(unsigned i=0;i<20;++i){Start();CHECK(Stock(Both(a)));}
        CHECK(!Used() && a.other[3]==1);
    }
    Put<void*>(a.o,0,image+human);
    Warm(a);
    Actor b;
    a.o[0x18]|=4;
    for(unsigned i=0;i<40;++i){
        Start();Both(b);
        if(i>=2)CHECK(Period(a.o)==1);
    }
    CHECK(a.other[3]==1 && Used()==1);
    CHECK(Lookup(b.o)->owesWrite && b.ctrl[3]==2);
    tick.count+=9;Start();CHECK(Stock(Both(b)) && !Used() && b.ctrl[3]==1 && view.valid);
}
void Foreign(){
    Actor a;
    Warm(a);
    const auto* e=Lookup(a.o);
    CHECK(e);
    const auto until=e->hold.until,last=e->seen;
    Start();
    std::thread otherThread([&]{
        NoteDamage(nullptr,a.o);
        SeeView(nullptr,0.f);
        CHECK(Period(a.o)==1);
        CHECK(Stock(Both(a)));
    });
    otherThread.join();
    CHECK(Used()==1 && view.valid && e->hold.until==until && e->seen==last && foreign.load()==2);
}
struct Probe {
    void* object;
    void* before;
    void* expected;
    void* after;
    void* bx;
    void* di;
    void* r14;
    StepArg argument;
};
static_assert(offsetof(Probe,argument)==56);
void* calledObject=nullptr;
void* calledArg=nullptr;
StepArg calledStep{};
void __fastcall LoopUpdate(void* object,void* data){
    calledObject=object;
    calledArg=data;
    calledStep=*static_cast<StepArg*>(data);
}

void Loop(){
    void* vt[5]{};
    vt[4]=reinterpret_cast<void*>(&LoopUpdate);
    Actor actor;
    Put<void*>(actor.o,0,vt);
    Probe p{};
    p.object=actor.o;
    p.argument={.016f,0,1,123};
    // The private loop returns at its exit. Its own call site needs a 16-byte aligned stack.
    auto* const loop=image+kLoop;
    auto* const end=loop+sizeof(kExpected);
    const unsigned char saved=*end,ret=0xc3;
    CHECK(edf::PatchCode(end,&saved,&ret,1));
    const unsigned char wrapper[]={
        0x53,0x57,0x41,0x56,0x56,0x48,0x83,0xec,0x60,
        0x48,0x89,0xce,0x48,0x89,0xcb,0x48,0x8d,0x79,8,0x49,0x89,0xce,
        0x48,0x89,0x66,8,0x48,0x8d,0x44,0x24,0x30,0x48,0x89,0x46,16,
        0x0f,0x10,0x46,56,0x0f,0x11,0x44,0x24,0x30,0xff,0xd2,
        0x48,0x89,0x66,24,0x48,0x89,0x5e,32,0x48,0x89,0x7e,40,0x4c,0x89,0x76,48,
        0x48,0x83,0xc4,0x60,0x5e,0x41,0x5e,0x5f,0x5b,0xc3};
    auto* code=edf::AllocateNearCode(loop,wrapper,sizeof wrapper);
    CHECK(code!=nullptr);
    using Run=void(__fastcall*)(Probe*,void*);
    reinterpret_cast<Run>(code)(&p,loop);
    CHECK(calledObject==actor.o && calledArg==p.expected);
    CHECK(!std::memcmp(&calledStep,&p.argument,sizeof calledStep));
    CHECK(p.after==p.before && p.r14==&p && p.bx==&p.before && p.di==&p.before);
    CHECK(edf::PatchCode(end,&ret,&saved,1));
    VirtualFree(code,0,MEM_RELEASE);
}

void Origin(){
    Actor a;
    Warm(a);
    CHECK(Used()==1 && view.valid && a.ctrl[3]==2);
    const float offset[]={100,0,-50};
    const auto until=Lookup(a.o)->hold.until;
    TellOriginShifted(offset);
    CHECK(Used()==1 && !view.valid && a.ctrl[3]==2 && Period(a.o)==1);
    CHECK(Lookup(a.o)->position[0]==750 && Lookup(a.o)->position[2]==-50 && Lookup(a.o)->hold.until==until);
    Reset();CHECK(!Used() && a.ctrl[3]==1);
    Warm(a);
}
void Native(){
    const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+dos->e_lfanew);
    CHECK(nt->FileHeader.TimeDateStamp==0x678CCB46);
    const auto* sections=IMAGE_FIRST_SECTION(nt);
    for(const auto& c:classes){
        CHECK(KindOf(image+c.rva)==c.kind);
        auto address=At<std::uintptr_t>(image,c.rva);
        const auto offset=address-reinterpret_cast<std::uintptr_t>(image);
        const auto rva=offset<nt->OptionalHeader.SizeOfImage?offset:address-nt->OptionalHeader.ImageBase;
        bool executable=false;
        for(unsigned i=0;i<nt->FileHeader.NumberOfSections;++i){
            const auto& s=sections[i];
            if(rva-s.VirtualAddress<s.Misc.VirtualSize && (s.Characteristics&IMAGE_SCN_CNT_CODE))executable=true;
        }
        CHECK(executable);
    }
    auto* site=image+kSite;
    const unsigned char original=*site,changed=0x90;
    CHECK(edf::PatchCode(site,&original,&changed,1));
    unsigned char saved[sizeof kExpected];
    std::memcpy(saved,image+kLoop,sizeof saved);
    CHECK(!Install() && !std::memcmp(saved,image+kLoop,sizeof saved));
    CHECK(edf::PatchCode(site,&changed,&original,1));
    CHECK(!Install() && !std::memcmp(kExpected,image+kLoop,sizeof kExpected));
    CHECK(!filter && !note && !(stepab::ready.load()&bit));
    hook=true;
    CHECK(Install() && filter && note && (stepab::ready.load()&bit));
    CHECK(stepab::switches[static_cast<unsigned>(stepab::Item::distant)].flag==&Config::simLod);
    CHECK(*site==0xe8 && site[5]==0x90 && site[6]==0x90 && site[7]==0x90 && site[8]==0x48);
    Loop();
}
}
int main(int argc,char** argv){
    const bool native=argc>=2 && argv[1][0] && GetFileAttributesA(argv[1])!=INVALID_FILE_ATTRIBUTES;
    if(native){
        image=reinterpret_cast<unsigned char*>(LoadLibraryExA(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES));
        CHECK(image);
        Native();
    }else{
        image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x1800000,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));
        CHECK(image);
        rows=new Entry[kRows]{};
        installed=true;filter=&Object;note=&Note;
        gameThread.store(GetCurrentThreadId());
    }
    config.enabled=config.simLod=config.objectUpdateMT=true;
    Put<void*>(localActor,0,image+soldier);
    Put<void*>(localActor,kHumanPad,localActor);
    localActor[kHumanPlayer]=1;
    camera[10]=1.f;
    Timing();Holds();Combat();Globals();ViewProtection();Network();Interrupted();Identity();Foreign();Occupied();CatchUp();Origin();Census();
    CHECK(!Used() && !stats.faults);
    delete[] rows;
    rows=nullptr;
    std::printf("sim_lod_runtime checks=%u native=%d\n",checks,native);
    return native?0:77;
}
