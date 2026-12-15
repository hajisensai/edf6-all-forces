// src/nan_watch_logic.h offline: the first non-finite sample of a channel is reported exactly once, a speed that goes bad
// before the place is its own report, an unread sample changes nothing, and the track table keeps one track per object and
// resets an address that holds another object.
#include "nan_watch_logic.h"
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace {
int checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL: %s\n",what);std::exit(1);}
}
}  // namespace

int main() {
    using namespace crew::nanwatch;
    const float nan=std::numeric_limits<float>::quiet_NaN(),inf=std::numeric_limits<float>::infinity();
    const float a[3]={1,2,3},b[3]={4,5,6},bad[3]={1,nan,3},big[3]={inf,0,0},negInf[3]={0,0,-inf};

    Channel c;
    Check(!Observe(c,a,1) && c.hadPrev && c.last[2]==3.0f,"finite: no report, last kept");
    Check(!Observe(c,nullptr,2) && c.last[0]==1.0f,"unread: no report, nothing changed");
    Check(Observe(c,bad,3) && c.reported && c.firstStep==3 && c.last[1]==2.0f,"finite -> NaN: first report, last finite kept");
    Check(!Observe(c,bad,4) && !Observe(c,big,5),"still bad: not again");
    Check(!Observe(c,b,6) && c.last[0]==4.0f,"back to finite: no report");
    Check(!Observe(c,bad,7),"bad again after a recovery: still once per channel");

    Channel d;
    Check(Observe(d,big,1) && !d.hadPrev,"first sample already bad: reported, no previous");
    Channel e;
    Check(!Observe(e,a,1) && Observe(e,negInf,2) && e.firstStep==2,"-inf is non-finite");

    // The speed goes bad before the place: two channels, two reports on two steps.
    Channel pos,vel;
    Check(!Observe(pos,a,1) && !Observe(vel,a,1),"both finite");
    Check(!Observe(pos,b,2) && Observe(vel,bad,2),"speed first: only the speed reports at step 2");
    Check(Observe(pos,bad,3) && !Observe(vel,bad,3),"place next: its own report at step 3, the speed not again");
    Check(vel.firstStep==2 && pos.firstStep==3,"first steps kept apart");

    // Tracks.
    Table<64> t;
    const std::uintptr_t o1=0x100000,o2=0x100010,c1=0xA0,c2=0xB0;
    Track* x=t.Touch(o1,c1,1,10);
    Check(x && x->key==o1 && x->prevStep==0 && x->lastStep==10,"new track");
    Observe(x->pos,a,10);
    Track* y=t.Touch(o1,c1,2,11);
    Check(y==x && y->prevStep==10 && y->lastStep==11 && y->pos.hadPrev,"same object: the same track, its history kept");
    Check(Observe(y->pos,bad,11),"reported on the track");
    Track* z=t.Touch(o1,c1,3,12);
    Check(z==x && z->pos.reported && !Observe(z->pos,bad,12),"object seen on: not reported twice");
    Track* w=t.Touch(o1,c2,4,13);
    Check(w==x && !w->pos.reported && !w->pos.hadPrev && w->prevStep==0,"another control block at the address: a new object");
    Check(Observe(w->pos,bad,13),"the new object reports for itself");
    Track* g=t.Touch(o1,c2,4+kStalePasses+1,99);
    Check(g==x && !g->pos.reported,"not seen for kStalePasses passes: the address is reused as new");
    Track* h=t.Touch(o2,c1,5,14);
    Check(h && h!=x && h->key==o2,"another object, another track");

    // A probe run full of live tracks gives null; stale tracks are reused.
    Table<16> small;
    unsigned got=0;
    for(unsigned i=0;i<64;++i)if(small.Touch(0x1000+i*16,1,1,1))++got;
    Check(got>0 && got<=16,"never more tracks than slots");
    Check(small.Touch(0x900000,1,1+kStalePasses+1,2)!=nullptr,"stale tracks make room");

    std::printf("nan_watch_test: %d checks passed\n",checks);
    return 0;
}
