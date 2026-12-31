// The walks' hints and orders (common/edf/walk_trail.h, merge_runs.h, npc_grid.h FirstAround) leave every answer as it was:
// a walk with a trail visits what one without it does whatever the trail holds, merged runs are the sorted list, and the
// points a query keeps by marks are the scan's first ones, in its order.
#include "edf/enemy_points.h"
#include "edf/merge_runs.h"
#include <cstdio>
#include <memory>
#include <random>

namespace {
int failures=0;
void Check(bool ok,const char* what,int at) {
    if(!ok){++failures;std::printf("FAIL: %s (%d)\n",what,at);}
}
struct Node { alignas(16) unsigned char mem[0x400]{}; };
using Row=std::pair<const void*,float>;

void Trails(std::mt19937& rng) {
    using namespace enemypoints;
    Trail trail;
    std::vector<std::unique_ptr<Node>> objects,targets,nodes;
    unsigned char head[0x20]{};
    std::int32_t relation[kMaxTeam]{};
    for(int t=0;t<kMaxTeam;t+=2)relation[t]=kEnemyRelation;
    const auto add=[&] {
        auto o=std::make_unique<Node>(),t=std::make_unique<Node>(),n=std::make_unique<Node>();
        o->mem[edf::kDead]=rng()%9==0;
        edf::Put<std::int32_t>(o->mem,edf::kTeam,static_cast<std::int32_t>(rng()%70)-2);
        t->mem[0]=rng()%20==0;t->mem[kTargetValid]=rng()%8!=0;t->mem[kTargetLockable]=rng()%8!=0;
        edf::Put<const void*>(t->mem,kTargetObject,rng()%30 ? o->mem : nullptr);
        edf::Put<float>(t->mem,kTargetAim,static_cast<float>(rng()%1000));
        edf::Put<const void*>(n->mem,kNodeTarget,rng()%30 ? t->mem : nullptr);
        objects.push_back(std::move(o));targets.push_back(std::move(t));nodes.push_back(std::move(n));
    };
    for(int step=0;step<400;++step) {
        // The list grows, loses nodes anywhere (their memory with them: the trail then holds freed addresses), empties.
        for(int k=static_cast<int>(rng()%40);k>0;--k)add();
        for(int k=static_cast<int>(rng()%38);k>0 && !nodes.empty();--k)nodes.erase(nodes.begin()+static_cast<std::ptrdiff_t>(rng()%nodes.size()));
        if(step%97==96)nodes.clear();
        unsigned char* prev=head;
        for(auto& n:nodes){edf::Put<unsigned char*>(prev,0,n->mem);prev=n->mem;}
        edf::Put<unsigned char*>(prev,0,head);
        const std::int32_t* const side=step%3 ? relation : nullptr;
        const std::uint64_t most=step%5 ? ~0ull : rng()%(nodes.size()+1);
        std::vector<Row> plain,hinted;
        const auto a=WalkTeams(head,side,nullptr,[&](const void* o,std::int32_t,const float* at){plain.push_back({o,at[0]});},most);
        const auto b=WalkTeams(head,side,nullptr,[&](const void* o,std::int32_t,const float* at){hinted.push_back({o,at[0]});},most,nullptr,&trail);
        Check(a==b && plain==hinted,"a walk with a trail",step);
        std::vector<Point> copy;
        Collect(head,side,copy,most,&trail);
        bool same=copy.size()==plain.size();
        for(std::size_t i=0;same && i<copy.size();++i)same=copy[i].object==plain[i].first;
        Check(same,"a copy with a trail",step);
    }
    Check(trail.Size()>100,"the trail was filled",static_cast<int>(trail.Size()));
}

void Merges(std::mt19937& rng) {
    struct Item { unsigned key; int from; };
    const auto less=[](const Item& a,const Item& b) noexcept { return a.key<b.key; };
    for(int run=0;run<2000;++run) {
        const int n=static_cast<int>(rng()%300);
        const unsigned range=run%4 ? 100000u : 20u;   // equal keys too
        std::vector<Item> rows,spare(static_cast<std::size_t>(n)+1);
        while(static_cast<int>(rows.size())<n) {
            const auto begin=rows.size();
            const int length=run%7 ? 1+static_cast<int>(rng()%120) : 1;   // each its own run: the worst case
            for(int i=0;i<length && static_cast<int>(rows.size())<n;++i)rows.push_back({static_cast<unsigned>(rng()%range),static_cast<int>(rows.size())});
            std::stable_sort(rows.begin()+static_cast<std::ptrdiff_t>(begin),rows.end(),less);
            for(auto i=begin;i<rows.size();++i)rows[i].from=static_cast<int>(i);
        }
        auto want=rows;
        std::stable_sort(want.begin(),want.end(),less);
        rows.resize(static_cast<std::size_t>(n)+1);
        const Item* const got=edf::MergeRuns(rows.data(),spare.data(),n,less);
        bool same=true;
        for(int i=0;i<n;++i)same=same && got[i].key==want[static_cast<std::size_t>(i)].key && got[i].from==want[static_cast<std::size_t>(i)].from;
        Check(same,"merged runs",run);
    }
}

void Marks(std::mt19937& rng) {
    std::uniform_real_distribution<float> spread(-400.0f,400.0f);
    for(int run=0;run<400;++run) {
        const int n=run%40==39 ? 8191+run%3 : static_cast<int>(rng()%700);   // round the bound the marks end at
        std::vector<float> at(static_cast<std::size_t>(n)*3+3);
        for(auto& v:at)v=spread(rng);
        if(n && run%3==0)at[0]=std::numeric_limits<float>::quiet_NaN();
        if(n>9 && run%5==0)at[27]=5.0e6f;
        npc::grid::Grid grid;
        grid.Build(n,[&](int i) noexcept { return at.data()+static_cast<std::size_t>(i)*3; },16.0f);
        for(int ask=0;ask<20;++ask) {
            const float c[3]{spread(rng),0.0f,spread(rng)};
            const float r=ask%4 ? 5.0f+static_cast<float>(rng()%60) : 500.0f;
            const int most=ask%5 ? 64 : static_cast<int>(rng()%4);
            const auto keep=[&](int i) noexcept {
                const float x=at[static_cast<std::size_t>(i)*3]-c[0],z=at[static_cast<std::size_t>(i)*3+2]-c[2];
                return std::sqrt(x*x+z*z)<r;
            };
            std::vector<int> want,got;
            for(int i=0;i<n && static_cast<int>(want.size())<most;++i)if(keep(i))want.push_back(i);
            grid.FirstAround(c,r,most,keep,got);
            Check(want==got,"the first points round a place",run*100+ask);
        }
    }
}
}  // namespace

int main() {
    std::mt19937 rng(1231);
    Trails(rng);Merges(rng);Marks(rng);
    if(failures)return 1;
    std::puts("walk order: ok");
    return 0;
}
