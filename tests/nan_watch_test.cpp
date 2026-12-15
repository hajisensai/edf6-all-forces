// src/nan_watch_logic.h offline: the first non-finite sample of a channel is reported exactly once, a speed that goes bad
// before the place is its own report, an unread sample changes nothing, and the track table keeps one track per object and
// resets an address that holds another object.
#include "nan_watch_logic.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <limits>

namespace {
int checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL: %s\n",what);std::exit(1);}
}

// On the real EDF.dll (the path as argv[1], as object_update_mt_test): every site is E8 / E9 to 0x11B1A00 and no other
// rel32 call or jump in .text reaches it.
void CheckSites(const char* path) {
    using namespace crew::nanwatch;
    {
        auto* const image=reinterpret_cast<unsigned char*>(LoadLibraryExA(path,nullptr,DONT_RESOLVE_DLL_REFERENCES));
        if(image) {
            const auto* const dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
            const auto* const nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+dos->e_lfanew);
            if(nt->FileHeader.TimeDateStamp==0x678CCB46) {
                for(unsigned i=0;i<kBodyPlaceSiteCount;++i) {
                    const unsigned s=kBodyPlaceSites[i];
                    std::int32_t rel=0;
                    std::memcpy(&rel,image+s+1,4);
                    const bool op=image[s]==(s==kTailJumpSite ? 0xE9 : 0xE8);
                    Check(op && static_cast<unsigned>(static_cast<std::int64_t>(s)+5+rel)==kSetBodyPlace,"site reaches 0x11B1A00");
                }
                const auto* sec=IMAGE_FIRST_SECTION(nt);
                unsigned found=0;
                for(unsigned k=0;k<nt->FileHeader.NumberOfSections;++k,++sec) {
                    if(std::memcmp(sec->Name,".text",5)!=0)continue;
                    const unsigned b=sec->VirtualAddress,e=b+sec->Misc.VirtualSize-5;
                    for(unsigned s=b;s<e;++s) {
                        if(image[s]!=0xE8 && image[s]!=0xE9)continue;
                        std::int32_t rel=0;
                        std::memcpy(&rel,image+s+1,4);
                        if(static_cast<unsigned>(static_cast<std::int64_t>(s)+5+rel)!=kSetBodyPlace)continue;
                        bool listed=false;
                        for(const unsigned t:kBodyPlaceSites)listed=listed || t==s;
                        Check(listed,"an unlisted rel32 site reaches 0x11B1A00");
                        ++found;
                    }
                }
                Check(found==kBodyPlaceSiteCount,"every listed site found in .text");
                std::printf("nan_watch_test: EDF.dll sites checked\n");
            }
        }
    }

}
}  // namespace

int main(int argc,char** argv) {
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

    // NANWRITE's site table and rules.
    unsigned tails=0,cling=0;
    for(unsigned k=0;k<kBodyPlaceSiteCount;++k) {
        Check(k==0 || kBodyPlaceSites[k-1]<kBodyPlaceSites[k],"sites sorted, no repeats");
        tails+=kBodyPlaceSites[k]==kTailJumpSite;
        cling+=ClingSite(kBodyPlaceSites[k]);
    }
    Check(kBodyPlaceSiteCount==14 && tails==1,"14 sites, the tail jump among them");
    Check(cling==4 && ClingSite(0x6DB51C) && ClingSite(0x6DABF4) && !ClingSite(0x6CE833) && !ClingSite(0x6E4ECA),
          "the Cling controller's four writers (teleport, matrix, place, ground probe)");
    unsigned used=0,taken=0;
    for(unsigned k=0;k<100;++k)taken+=TakeWriteReport(used);
    Check(taken==kMostWriteReports && used==kMostWriteReports,"reports capped");

    if(argc>1)CheckSites(argv[1]);

    std::printf("nan_watch_test: %d checks passed\n",checks);
    return 0;
}
