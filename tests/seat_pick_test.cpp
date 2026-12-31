#include "vehicle_target.h"
#include "config.h"
#include "edf_layout.h"
#include "scene.h"
#include "tactical.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>

namespace crew {
unsigned char* image=nullptr;
ULONGLONG GameFrame() noexcept { return 7; }
ULONGLONG GameMs() noexcept { return 100; }
const Config& Cfg() noexcept { static const Config cfg{};return cfg; }
void Log(const char*,...) noexcept { std::abort(); }
std::vector<unsigned char> SeatCacheBytes();
tactical::GunLay SeatLays(const unsigned char*,unsigned,const float*,bool) noexcept;
}
using namespace crew::seatpick;
namespace {
unsigned checks=0;
#define CHECK(x) do {++checks;if(!(x)){std::printf("failed line %d: %s\n",__LINE__,#x);std::exit(1);}} while(false)
struct Enemy { unsigned char bytes[edf::kDead+1]; unsigned id; float aim[3]; };
const Enemy& Of(const void* o) { return *static_cast<const Enemy*>(o); }
int Wasted(const void* o) { return Of(o).id%11==0; }
const float* Aim(const void* o) { return Of(o).aim; }
bool Friends(const Gun& g,const float* p) { return g.hurts && std::fabs(p[0])<g.blast; }
struct Ref { const void* obj; bool Is(const void* o) const { return obj==o; } };
struct Slot { Ref vehicle; unsigned seat; Ref target; unsigned step; };
void CheckLivePick() {
    alignas(16) unsigned char system[0x400]{},vehicle[0x100]{},enemy[edf::kDead+1]{},ctrl[16]{};
    const void* ptr=system;
    auto* lock=reinterpret_cast<CRITICAL_SECTION*>(system+stepobj::kLock);
    InitializeCriticalSection(lock);
    void* node[4]{};
    void* head=node;
    void* empty=&empty;
    node[0]=node[1]=&head;node[2]=enemy;node[3]=ctrl;
    edf::Put(system,stepobj::kObjects,&head);
    edf::Put(system,stepobj::kObjects+8,std::uint64_t{1});
    edf::Put(system,stepobj::kAdded,&empty);
    edf::Put(ctrl,stepobj::kCtrlUses,1);
    stepobj::Install(&ptr);
    stepobj::Released(true);
    const auto pos=[](const unsigned char* o){return reinterpret_cast<const float*>(o+edf::kPosition);};
    Asked a{enemy,{12,12,0},Lay::mounts};
    edf::Put(enemy,edf::kPosition,12.0f);
    CHECK(LivePick(enemy) && NeedsHelp(a,vehicle,pos));
    a.at[1]=0;
    edf::Put(enemy,edf::kPosition,16.0f);
    CHECK(!NeedsHelp(a,vehicle,pos));
    edf::Put(enemy,edf::kPosition,15.0f);
    CHECK(NeedsHelp(a,vehicle,pos));
    enemy[edf::kDead]=1;
    CHECK(!LivePick(enemy) && !NeedsHelp(a,vehicle,pos));
    enemy[edf::kDead]=0;
    enemy[stepobj::kObjectFlags]|=stepobj::kRemoved;
    CHECK(stepobj::Trusted(enemy) && !LivePick(enemy) && !NeedsHelp(a,vehicle,pos));
    a.object=nullptr;
    CHECK(!NeedsHelp(a,vehicle,pos));
    stepobj::Install(nullptr);
    DeleteCriticalSection(lock);
}
void CheckCache() {
    alignas(16) unsigned char v[0x700]{},seats[3*edf::kSeatStride]{};
    edf::Put(v,edf::kSeats,seats);
    edf::Put(v,edf::kSeatCount,std::uint64_t{3});
    edf::Put(v,edf::kMatrix,1.0f);
    const float aim[3]{};
    CHECK(crew::SeatLays(v,1,aim,true)==crew::tactical::GunLay::ok);
    const auto before=crew::SeatCacheBytes();
    for(unsigned i=0;i<5;++i) {
        const float axis=static_cast<float>(i+2);
        edf::Put(v,edf::kMatrix,axis);
        Guns out{};
        CHECK(crew::SeatGuns(v,2-i%2,out));
        CHECK(crew::SeatCacheBytes()==before);
        CHECK(out.right[0]==axis);
    }
}
void CheckIndex(const std::vector<Reply>& replies) {
    unsigned char vehicles[16]{},controls[17]{};
    SeatIndex index;
    for(unsigned count:{64u,5u,4u,1u}) {
        std::vector<Query> queries(count);
        for(unsigned i=0;i<count;++i) {
            auto& q=queries[i];
            q.vehicle=&vehicles[i/4];q.ctrl=&controls[i/4];q.seat=1+i%4;
        }
        index.Build(queries);
        for(unsigned i=count;i>0;--i) {
            const auto& key=queries[i-1];
            const Reply* expected=nullptr;
            for(unsigned j=0;j<count;++j) {
                const auto& q=queries[j];
                if(q.vehicle==key.vehicle && q.ctrl==key.ctrl && q.seat==key.seat) {
                    expected=&replies[j];break;
                }
            }
            const int row=index.Find(key.vehicle,key.ctrl,key.seat);
            CHECK(row>=0 && static_cast<unsigned>(row)<count && &replies[row]==expected);
            CHECK(index.Find(key.vehicle,&controls[16],key.seat)<0);
            CHECK(index.Find(key.vehicle,key.ctrl,5)<0);
        }
        if(count<64)CHECK(index.Find(&vehicles[15],&controls[15],4)<0);
        queries.push_back(queries.front());
        index.Build(queries);
        CHECK(index.Find(vehicles,controls,1)==0);
        index.Clear();
        CHECK(index.Find(vehicles,controls,1)<0);
    }
}
}
int main() {
    CheckLivePick();
    CheckCache();
    std::mt19937 rng(9714);
    auto coord=[&](){return static_cast<float>(int(rng()%401)-200);};
    std::vector<Enemy> enemies(2000);
    std::vector<enemypoints::Point> points;
    std::vector<enemypoints::Four> blocks;
    for(unsigned i=0;i<enemies.size();++i) {
        auto& e=enemies[i];
        e.id=i;e.bytes[edf::kDead]=i%23==0;
        e.aim[0]=coord();e.aim[1]=coord()/4;e.aim[2]=coord();
        points.push_back({&e,0,{e.aim[0],e.aim[1],e.aim[2]}});
    }
    enemypoints::Pack(points,blocks);
    std::vector<Query> jobs(400);
    std::vector<Reply> reference(jobs.size()),out(jobs.size());
    unsigned known=0,help=0;
    for(unsigned i=0;i<jobs.size();++i) {
        auto& q=jobs[i];
        q.from[0]=coord();q.from[2]=coord();q.reach=250;
        auto& guns=q.guns;
        guns.n=int(rng()%9);
        guns.right[0]=guns.up[1]=guns.ahead[2]=1;
        for(int j=0;j<guns.n;++j) {
            auto& g=guns.g[j];
            for(int k=0;k<3;++k)g.pivot[k]=g.muzzle[k]=q.from[k];
            g.mount={-0.45f,0.7f,bool(rng()%2),2,-1.2f,1.2f,bool(rng()%2)};
            g.speed=rng()%2 ? 20 : 0;g.drop=0.01;g.rounds=int(rng()%2);
            g.hurts=bool(rng()%2);g.blast=15;
        }
        // Confine fully limited seats to a sparse neighbourhood for the uncapped oracle.
        if(i%3==0)q.reach=23;
        else if(guns.n) {
            auto& freeGun=guns.g[guns.n-1];
            freeGun.rounds=1;freeGun.mount={};freeGun.hurts=false;
        }
        auto& r=reference[i];r.known=true;
        const auto best=enemypoints::NearestPacked(points,blocks,q.vehicle,q.from,q.reach,[&](const void* o) {
            CHECK(r.asked<kAsked);
            const auto* p=Aim(o);
            auto& a=r.list[r.asked++];
            a.object=o;
            if(Wasted(o)){a.lay=Lay::wasted;return false;}
            std::memcpy(a.at,p,12);
            const auto v=Judge<false>(guns,p,Friends);
            a.lay=v.ok ? Lay::ok : v.mountBlocked ? Lay::mounts : Lay::friends;
            help+=v.mountBlocked;
            return v.ok;
        });
        r.best=best.object;r.dist=best.dist;known+=r.known;
    }
    CHECK(known==400 && help>0);
    for(unsigned n:{1u,2u,4u,8u}) {
        std::vector<std::thread> threads;
        for(unsigned j=0;j<n;++j)threads.emplace_back([&,j] {
            for(unsigned i=j;i<jobs.size();i+=n)Pick(jobs[i],points,blocks,Wasted,Aim,Friends,out[i]);
        });
        for(auto& t:threads)t.join();
        for(unsigned i=0;i<jobs.size();++i) {
            const auto& a=out[i];const auto& b=reference[i];
            CHECK(a.known==b.known && a.asked==b.asked);
            CHECK(a.best==b.best && a.dist==b.dist);
            for(int j=0;j<a.asked;++j) {
                CHECK(a.list[j].object==b.list[j].object && a.list[j].lay==b.list[j].lay);
                if(a.list[j].lay==Lay::mounts)CHECK(!std::memcmp(a.list[j].at,b.list[j].at,12));
            }
        }
    }
    CheckIndex(out);
    Query q{};q.reach=1000;
    Reply r{};
    Pick(q,points,blocks,[](const void*){return -1;},Aim,Friends,r);CHECK(!r.known);
    Pick(q,points,blocks,Wasted,[](const void*)->const float*{return nullptr;},Friends,r);CHECK(!r.known);
    Pick(q,points,blocks,[](const void*){return 1;},Aim,Friends,r);CHECK(!r.known && r.asked==kAsked);
    Pick(q,points,blocks,Wasted,Aim,Friends,r);CHECK(r.known && r.best);
    q.guns.n=1;q.guns.g[0].mount.barrel=2000;
    Pick(q,points,blocks,Wasted,Aim,Friends,r);
    CHECK(!r.known && r.list[0].lay==Lay::mounts);
    for(unsigned cur=0;cur<=12;++cur)for(unsigned old=0;old<=12;++old)for(unsigned i=1;i<=3;++i)
        for(unsigned mask=0;mask<8;++mask) {
            Slot slot{{mask&1 ? &q : nullptr},mask&2 ? i : 0,{mask&4 ? &q : nullptr},old};
            const auto phase=((reinterpret_cast<std::uintptr_t>(&q)>>4)+i)%3;
            CHECK(SeatKeeps(slot,&q,i,cur)==(mask==7 && cur%3!=phase && cur>old && cur-old<3));
        }
    std::printf("seat_pick %u checks, %u known seats\n",checks,known);
}
