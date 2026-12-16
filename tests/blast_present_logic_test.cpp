// src/blast_present_logic.h offline: the front radius is the arrival table's inverse, the ring's steps cover it without
// gaps or repeats, the shake grows with the charge and fades with range, cover muffles the sound.
#include "../src/blast_present_logic.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
int checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL: %s\n",what);std::exit(1);}
}
}  // namespace

int main() {
    using namespace crew::blast;
    using namespace crew::blast::present;
    // The front: the inverse of the arrival table, rising, never past the table; far out it goes about as fast as sound.
    for(const double R:{5.0,10.0,40.0,100.0}) {
        for(const double range:{3.0,20.0,80.0,300.0}) {
            const double ta=FreeField(range,R).ta;
            if(!(ta>0.0) || range/CubeRootYield(R)<kLeastZ*1.2)continue;   // under the table's first Z the arrival is flat
            Check(std::fabs(FrontRadius(ta,R)-range)<=0.002*range+0.01,"the front radius inverts the arrival time");
        }
        double last=0.0;
        for(double t=0.001;t<4.0;t*=1.3) {
            const double r=FrontRadius(t,R);
            Check(r>=last,"the front only goes out");
            last=r;
        }
        Check(FrontRadius(0.0,R)==0.0 && FrontRadius(-1.0,R)==0.0,"no front before the burst");
        Check(FrontRadius(1.0e6,R)==kMostRange,"the front stops at the table's end");
        Check(FrontSpeed(2.0*R,R)>kC0 && FrontSpeed(2000.0,R)<1.05*kC0,"a strong front is supersonic, a far one is sound's");
    }
    Check(FrontRadius(1.0,100.0)>FrontRadius(1.0,10.0),"a bigger charge's front is farther at the same time");
    Check(FrontRadius(1.0,0.0)==0.0,"no charge no front");

    // The ring: only a big charge's, out to its reach; the steps are ordered, inside (from, to], at least a step apart.
    Check(!RingWanted(3.0) && RingWanted(8.0) && RingWanted(100.0) && !RingWanted(std::nan("")),"a big charge's ring only");
    Check(RingReach(10.0)==60.0 && RingReach(1000.0)==kRingMostRange,"the ring's reach");
    Check(PuffScale(0.0)==1.0f && PuffScale(1.0e6)==14.0f && PuffScale(50.0)>PuffScale(10.0),"puffs grow with the ring");
    for(const double r:{0.5,5.0,40.0,300.0,2000.0}) {
        const int n=PuffCount(r);
        Check(n>=10 && n<=64,"puff count within its bounds");
        Check(RingStep(r)>=3.0,"ring step at least 3 m");
    }
    {
        double out[16];
        const int n=RingRadii(0.0,200.0,120.0,out,16);
        Check(n>0 && n<=16,"a ring or more over 200 m of front");
        for(int i=0;i<n;++i) {
            Check(out[i]<=120.0 && out[i]>0.0,"rings within the reach");
            if(i)Check(out[i]-out[i-1]>=3.0-1e-9,"rings a step apart");
        }
        Check(RingRadii(50.0,50.0,120.0,out,16)==0 && RingRadii(60.0,50.0,120.0,out,16)==0,"no front motion no ring");
        Check(RingRadii(0.0,10.0,120.0,out,0)==0,"no room, no ring");
        // Splitting a frame's advance in two gives the same rings as one go from the last ring's radius.
        double a[64],b[64];
        const int whole=RingRadii(0.0,100.0,120.0,a,64);
        Check(whole>0 && whole<64,"the whole advance fits");
        const int first=RingRadii(0.0,40.0,120.0,b,64);
        Check(first>0 && first<whole,"the first part has some");
        const int second=RingRadii(b[first-1],100.0,120.0,b+first,64-first);
        Check(first+second==whole,"in two parts: the same rings");
        for(int i=0;i<whole;++i)Check(std::fabs(a[i]-b[i])<1e-9,"the same radii");
        Check(RingRadii(0.0,1000.0,500.0,out,4)==4 && out[3]<=500.0,"too many: the latest kept");
    }
    Check(NearGround(2.0,10.0) && !NearGround(30.0,10.0) && NearGround(20.0,60.0) && !NearGround(40.0,60.0),"dust ring near the ground only");

    // The shake: more from a bigger charge at the same range, less far out, none when the wave is gone; the shell of
    // stock radius 10 m is about the stock's 0.3 at the point.
    {
        const Wave near10=FieldAt(10.0,10.0);
        const float s10=ShakeStrength(near10);
        Check(s10>0.2f && s10<0.5f,"a 10 m shell at 10 m: about the stock's 0.3");
        Check(ShakeStrength(FieldAt(10.0,100.0))>ShakeStrength(near10),"a bigger charge shakes harder at the same range");
        Check(ShakeStrength(FieldAt(60.0,10.0))<ShakeStrength(FieldAt(20.0,10.0)),"less further out");
        Check(ShakeStrength(FieldAt(3000.0,10.0))==0.0f,"nothing far out");
        Check(ShakeStrength(Wave{})==0.0f,"no wave no shake");
        Check(ShakeStrength(FieldAt(0.5,500.0))<=static_cast<float>(kShakeMost),"capped");
        // A wave that lost to cover shakes less (both scales).
        const Wave shadow=Apply(FieldAt(30.0,20.0),PropagationSample{0.1f,0.3f,0.3f,{}});
        Check(ShakeStrength(shadow)<ShakeStrength(FieldAt(30.0,20.0)),"cover shakes less");
    }
    Check(std::fabs(StockRadiusOfShake(0.3,false)-10.0)<1e-9,"stock shake 0.3 is a 10 m charge");
    Check(std::fabs(StockRadiusOfShake(1.0,true)-70.0)<1e-9 && StockRadiusOfShake(0.0,false)==0.0 && StockRadiusOfShake(std::nan(""),true)==0.0,"big shake and bad values");

    // The sound: open air untouched, cover quieter and duller, more cover more so, bounded.
    {
        const Muffle open=MuffleOf(1.0f),over=MuffleOf(2.0f),shadow=MuffleOf(0.3f),deep=MuffleOf(0.05f),none=MuffleOf(0.0f);
        Check(open.gain==1.0f && open.cutoffHz==kOpenHz && over.gain==1.0f,"open air is untouched");
        Check(shadow.gain<1.0f && shadow.gain>0.3f && shadow.cutoffHz<4000.0f && shadow.cutoffHz>1000.0f,"a shadow's sound");
        Check(deep.gain<shadow.gain && deep.cutoffHz<shadow.cutoffHz,"more cover, quieter and duller");
        Check(none.gain==0.0f && none.cutoffHz==kMuffledLeastHz,"none gets through: the floor");
        Check(MuffleOf(std::nanf("")).gain==1.0f,"a bad scale leaves it");
    }
    // The slots: one moment at one place is one burst; when full the least felt goes, never a near one for a far one.
    {
        Check(SameBurst(0.0,0.0,5.0,5.0) && SameBurst(1.5,16.0,1.0,1.0),"the same frame, the same place: one");
        Check(SameBurst(9.0,50.0,20.0,4.0) && !SameBurst(11.0,50.0,20.0,4.0),"within half the larger radius");
        Check(!SameBurst(0.0,150.0,5.0,5.0),"a moment apart: two");
        Check(!SameBurst(std::nan(""),0.0,5.0,5.0),"a bad distance: not merged");
        Check(KeepPriority(3.0,10.0,false)>KeepPriority(30.0,2000.0,false),"a grenade at 10 m over a bomb at 2 km");
        Check(KeepPriority(3.0,2000.0,false)>KeepPriority(30.0,10.0,true),"still to shake over a ring left");
        Check(KeepPriority(5.0,0.0,false)==KeepPriority(5.0,1.0,false),"at the camera: as at 1 m");
    }
    std::printf("blast_present_logic: %d checks passed\n",checks);
    return 0;
}
