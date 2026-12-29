// The sample autocannons' pure parts: a vehicle's barrels as one gun (src/autocannon_burst.h), a recording cut to a
// round's time (src/shot_cut.h), the guns whose round's class tells them wrong (vehmix.h PowderBore).
#include "autocannon_burst.h"
#include "shot_cut.h"
#include "vehmix.h"
#include <cstdio>
#include <cstdlib>

namespace {
int failures=0;
void Check(bool ok,const char* what) {
    std::printf("%s  %s\n",ok ? "ok  " : "FAIL",what);
    if(!ok)++failures;
}
bool Near(float a,float b) { return std::fabs(a-b)<1e-3f; }
using namespace crew;

struct Run { int rounds=0,tails=0; float last=0.0f,db=0.0f,tailDb=-99.0f; };
// `frames` of a gun: `fires(f)` barrels in frame f.
template<class F> Run Play(autocannon::Burst& b,int frames,float interval,F fires) {
    Run r{};
    for(int f=0;f<frames;++f) {
        const autocannon::Step s=autocannon::Next(b,1.0f,fires(f),interval);
        if(s.round){++r.rounds;r.last=s.frames;r.db=s.db;}
        if(s.tail){++r.tails;r.tailDb=s.db;}
    }
    return r;
}
void Bursts() {
    autocannon::Burst gdf{};
    Run r=Play(gdf,60,6.0f,[](int f){ return f%6==0 ? 2 : 0; });
    Check(r.rounds==10 && Near(r.last,6.0f) && Near(r.db,3.0103f) && r.tails==0,"GDF-005: two barrels every 6 frames, one report 3 dB up, no echo in the burst");
    r=Play(gdf,60,6.0f,[](int){ return 0; });
    Check(r.rounds==0 && r.tails==1 && Near(r.tailDb,0.0f),"...and one echo once it stops, at its full");

    autocannon::Burst skew{};
    r=Play(skew,60,6.0f,[](int f){ return f%6==0 || f%6==2 ? 1 : 0; });
    Check(r.rounds==10 && Near(r.last,6.0f),"two barrels two frames apart: still one report a salvo");

    autocannon::Burst bmpt{};
    r=Play(bmpt,120,12.0f,[](int f){ return f%6==0 ? 1 : 0; });
    Check(r.rounds==20 && Near(r.last,6.0f) && r.tails==0,"BMPT: barrels of 12 frames in turn, each round cut to the 6 there are");

    autocannon::Burst one{};
    r=Play(one,40,12.0f,[](int f){ return f==0 ? 1 : 0; });
    Check(r.rounds==1 && Near(r.last,12.0f) && r.tails==1 && r.tailDb<-6.0f,"one round: its own interval long, a small echo");

    autocannon::Burst tap{};
    r=Play(tap,240,6.0f,[](int f){ return f%12==0 ? 1 : 0; });
    Check(r.rounds==20 && r.tails>=6 && r.tails<=8,"single shots tapped out: the echoes half a second apart at least");
    autocannon::Burst slow{};
    r=Play(slow,1,400.0f,[](int){ return 1; });
    Check(Near(r.last,autocannon::kLongest),"a slow gun's round no longer than kLongest");
}
void Cuts() {
    Check(shotcut::Frames(1000,0.0f,1.0f,48000.0f)==1000 && shotcut::Frames(1000,1.0f,1.0f,48000.0f)==1000,"no time given, or more than there is: all of it");
    Check(shotcut::Frames(96000,0.1f,1.5f,48000.0f)==7200 && shotcut::Frames(96000,0.1f,1.5f,44100.0f)==6615,"0.1 s heard at 1.5 times the rate: that much more of the recording");
    const std::vector<std::int16_t> pcm(2000,20000);
    std::vector<std::int16_t> out;
    shotcut::Cut(pcm,2,500,out);
    bool falling=true;
    for(std::size_t i=2;i<out.size();i+=2)falling=falling && out[i]<=out[i-2] && out[i]==out[i+1];
    Check(out.size()==1000 && out[0]==20000 && out[2*299]==20000 && falling && std::abs(out[998])<50,"a stereo cut: whole, then faded to nothing, both channels alike");
}
void Bores() {
    using vmix::Bore;
    Check(vmix::PowderBore(Bore::grenade)==Bore::autocannon && vmix::PowderBore(Bore::rail)==Bore::tank &&
          vmix::PowderBore(Bore::autocannon)==Bore::autocannon && vmix::PowderBore(Bore::tank)==Bore::tank,"a sample gun told by what it is");
}
}  // namespace

int main() {
    Bursts();
    Cuts();
    Bores();
    std::printf(failures ? "%d FAILED\n" : "all passed\n",failures);
    return failures ? 1 : 0;
}
