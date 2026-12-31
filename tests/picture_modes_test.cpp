// Exercise the window used by the real record hook, including frames without a tick.
#include "picture_modes.h"
#include <cstdio>

namespace {
using namespace crew::picture;
unsigned checks=0,failed=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){++failed;std::printf("FAIL %s\n",what);}
}
detail::Windows state;
unsigned runs=0,order=0;
unsigned previous=0,current=0;
std::uint64_t seen[5]{};
std::uint32_t ids[5]{};
bool activity[5]{};
void Enter(bool fresh) noexcept {
    Check(order++==0 && runs<5,"start of window");
    if(runs>=5)return;
    activity[runs]=fresh;ids[runs]=state.Epoch();seen[runs]=state.Step();
    if(fresh){previous=current;++current;}
    Check(!state.Run() && !state.Add(&Enter),"recursive window and late registration rejected");
}
void Item(bool fresh) noexcept {
    Check(++order<=16 && runs<5 && activity[runs]==fresh && ids[runs]==state.Epoch(),"stable order and identity");
}
void Frame() {
    order=0;
    const auto before=state.Epoch();
    Check(state.Run() && state.Epoch()==before+1 && ids[runs]==state.Epoch() && order==16,"one new address epoch");
    ++runs;
}
detail::Windows stopping;
unsigned stopped=0;
void Revoke(bool) noexcept {++stopped;stopping.Reset();}
void Stale(bool) noexcept {++stopped;}
} // namespace

int main() {
    using namespace crew::picture;
    for(unsigned bits=0;bits<512;++bits) {
        const Modes m=Modes::From(bits),a=Close(m);
        Check(m.Bits()==bits && (a.Bits()&bits)==bits,"requested bits");
        Check(Close(a).Bits()==a.Bits() && Available(m,Modes::From(511)).Bits()==a.Bits(),"closure");
        Check(!a.thread || a.Bits()==511,"thread needs all features");
        Check(!a.app || (a.Bits()&255)==255,"both halves need all recorders");
        Check(!(a.rounds || a.effects) || a.camera,"effect times need camera");
        Check(!a.camera || a.poses,"camera needs poses");
        Check(!(a.poses || a.ui || a.ring) || a.record,"all consumers need a record");
        Check(Available(m,Modes{true}).Bits()==(bits&1),"only record implemented");
        // Test a discontinuous capability set as well, e.g. a prerequisite
        // refused during installation cannot leave its consumer enabled.
        for(unsigned support=0;support<512;++support) {
            const auto subset=Available(m,Modes::From(support));
            if((subset.Bits()&~support) || subset.Bits()!=Close(subset).Bits()) {
                Check(false,"prerequisites available");return 1;
            }
        }
    }
    Check(!Close({}).Bits() && Close(Modes::From(16)).Bits()==23,"effects need no rounds");
    Check(!state.Add(nullptr) && state.Add(&Enter),"registration");
    for(int n=1;n<16;++n)Check(state.Add(&Item),"slot available");
    Check(!state.Add(&Item) && state.Epoch()==1,"full registry");
    Frame();Frame();Frame();
    Check(current==1 && !previous && activity[0] && !activity[1] && !activity[2],"no extra sample rotation");
    state.Complete(1);Frame();state.Complete(2);Frame();
    Check(current==3 && previous==2 && seen[0]==0 && seen[1]==0 && seen[2]==0 &&
          seen[3]==1 && seen[4]==3 && activity[3] && activity[4],"catch-up retains the actual number of steps");
    const auto last=state.Epoch();
    state.Reset();runs=0;Frame();
    Check(state.Epoch()!=last && activity[0] && !seen[0],"new mission");
    Check(stopping.Add(&Revoke) && stopping.Add(&Stale) && !stopping.Run() && stopped==1,"revoked mid-window");
    std::printf("picture modes: %u checks, %u failures\n",checks,failed);
    return failed ? 1 : 0;
}
