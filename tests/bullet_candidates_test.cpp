#include "bullet_candidates.h"
#include <atomic>
#include <cstdio>
#include <thread>

namespace {
int checks=0,failures=0;
std::atomic<int> shieldReads{0},sessionReads{0};
crew::ShieldRules supplied;
bool online=false;

void Check(bool pass,const char* what) {
    ++checks;
    if(!pass){++failures;std::printf("FAIL %s\n",what);}
}

bool Matches(const crew::bulletcandidates::Facts* f,const crew::ShieldRules& r,bool session) {
    if(!f || f->session!=session || f->shield.all!=r.all || f->shield.nativeBarriers!=r.nativeBarriers ||
       f->shield.count!=r.count)return false;
    for(int k=0;k<r.count;++k)if(f->shield.ids[k]!=r.ids[k])return false;
    return true;
}
}  // namespace

namespace crew {
void TakeShieldRules(ShieldRules& rules) noexcept { ++shieldReads;rules=supplied; }
bool InSession() noexcept { ++sessionReads;return online; }
}  // namespace crew

int main() {
    using namespace crew;
    using namespace crew::bulletcandidates;
    static_assert(kMaxLayerIds==64);
    ShieldRules rules;
    Check(MayBeLayer(rules,0) && MayBeLayer(rules,UINT32_MAX),"unknown layers accept every body");
    rules.all=false;
    Check(!MayBeLayer(rules,0) && !MayBeLayer(rules,1),"empty list rejects even zero");
    rules.ids[0]=1;
    rules.count=1;
    Check(MayBeLayer(rules,1) && !MayBeLayer(rules,0) && !MayBeLayer(rules,2),"one layer matches only its id");
    rules.count=kMaxLayerIds;
    for(int k=0;k<rules.count;++k)rules.ids[k]=2u*k+1u;
    for(unsigned id=0;id<=2u*kMaxLayerIds;++id)
        Check(MayBeLayer(rules,id)==(id%2u!=0),"full list matches every member and rejects intervening ids");

    Check(!Current(),"no facts before the sweep");
    rules.nativeBarriers=true;
    supplied=rules;
    online=true;
    {
        Scope outer;
        const Facts* first=Current();
        Check(shieldReads==1 && sessionReads==1,"one read per source");
        Check(Matches(first,rules,true),"published facts match both sources");
        supplied=ShieldRules{};
        online=false;
        {
            Scope inner;
            Check(Current()!=first && Matches(Current(),supplied,false),"nested sweep publishes its own facts");
        }
        Check(Current()==first && Matches(Current(),rules,true),"outer pointer and contents restored");
        Check(shieldReads==2 && sessionReads==2,"only the nested sweep read both sources again");

        constexpr int queries=100000;
        bool expected[queries];
        for(int i=0;i<queries;++i)expected[i]=MayBeLayer(rules,i%(2*kMaxLayerIds+1));
        std::thread workers[8];
        int mismatches[8]{};
        for(int k=0;k<8;++k)workers[k]=std::thread([&,k] {
            for(int i=0;i<queries;++i) {
                const Facts* f=Current();
                if(!f || f!=first || !f->session || !f->shield.nativeBarriers ||
                   MayBeLayer(f->shield,i%(2*kMaxLayerIds+1))!=expected[i])++mismatches[k];
            }
        });
        for(auto& worker:workers)worker.join();
        for(int n:mismatches)Check(n==0,"worker saw the same facts and matched all 100000 queries");
        Check(shieldReads==2 && sessionReads==2,"workers did not read either source");
    }
    Check(!Current(),"no facts after the sweep");
    std::printf("bullet_candidates: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
