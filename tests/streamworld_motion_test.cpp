// Optional log paths replay the real straight probe's recorded warp
// positions. The step time is inferred from the recorded speed and
// warp length, not the buffered wall-clock timestamp of a log write.
#include "streamworld_motion.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace sw=crew::streamworld;
int checks=0,failures=0;
#define CHECK(c) do{++checks;if(!(c)){++failures;std::printf("FAIL %d %s\n",__LINE__,#c);}}while(0)
void Cases() {
    CHECK(sw::motion::Ordinary(8.,.016,false));
    CHECK(!sw::motion::Ordinary(96.,.016,false));
    CHECK(!sw::motion::Ordinary(8.,.016,true));
    sw::motion::Trail t;
    double a=0.,b=0.;
    CHECK(!t.Push(800.,0.,.016,a,b) && !a && !b);
    CHECK(!t.Push(120.,0.,.015,a,b));
    CHECK(!t.Push(128.,0.,.016,a,b));
    CHECK(t.Push(248.,0.,.031,a,b) && std::abs(a-8000.)<1e-6);
    CHECK(!t.Push(0.,-128.,.016,a,b) && !a && !b);
    for(int n=0;n<4;++n)t.Push(0.,-128.,.016,a,b);
    CHECK(t.confirmed && b<0.);
    CHECK(!t.Push(0.,128.,.016,a,b));
    CHECK(!t.Push(24576.,0.,.016,a,b));
    CHECK(!t.Push(0.,0.,.016,a,b));
    CHECK(!t.Push(128.,0.,1.,a,b));
    CHECK(!t.Push(NAN,0.,.016,a,b));
    // An origin rebase has no net displacement in the observed frame.
    for(int n=0;n<4;++n)t.Push(128.,0.,.016,a,b);
    CHECK(t.confirmed);
    const double now=12.,previous=24460.,newOrigin=24576.;
    CHECK(t.Push(newOrigin+now-previous,0.,.016,a,b) && a==8000.);
    CHECK(!t.Push(0.,0.,.016,a,b));
    CHECK(!t.Push(128.,0.,.016,a,b));
    CHECK(!t.Push(128.,0.,.016,a,b));
    CHECK(t.Push(128.,0.,.016,a,b));
    for(int sign:{-1,1}) {
        std::vector<sw::BlockKey> keys;
        const sw::Window w{{0.,0.,0.},65636.,100.};
        auto add=[&](sw::BlockKey key,unsigned rank){
            CHECK(rank==keys.size() && sw::InWindow(w,key));keys.push_back(key);
        };
        const auto n=sw::motion::Lead(sign*12.,sign*28.,sign*8000.,sign*8000.,w,add);
        CHECK(n==12 && keys.size()==12);
        for(int i=0;i<6;++i) {
            const int start=sign==1 ? 0 : -1;
            CHECK((keys[2*i]==sw::BlockKey{start+sign*i,start+sign*(i+1)}));
            CHECK((keys[2*i+1]==sw::BlockKey{start+sign*(i+1),start+sign*(i+1)}));
        }
        keys.clear();
        CHECK(sw::motion::Lead(0.,0.,8000.,8000.,w,add)==6);
        keys.clear();
        CHECK(sw::motion::Lead(sign*65000.,0.,sign*8000.,0.,w,add)==0);
        CHECK(sw::motion::Lead(0.,0.,400.,0.,w,add)==0);
    }
}

void Replay(const char* path) {
    std::ifstream in(path);
    std::string line;
    double speed=0.,px=0.,pz=0.,vx=0.,vz=0.;
    sw::motion::Trail trail;
    std::vector<sw::BlockKey> future;
    unsigned moves=0,confirmed=0,crossed=0,ready=0;
    const sw::Window window{{0.,0.,0.},65536.+100.,100.};
    while(std::getline(in,line)) {
        auto start=line.find("SWRUN straight start");
        if(start!=std::string::npos) {
            double dist=0.,alt=0.,limit=0.;
            CHECK(sscanf_s(line.c_str()+start,"SWRUN straight start dist=%lf speed=%lf alt=%lf shiftat=%lf x=%lf z=%lf",
                           &dist,&speed,&alt,&limit,&px,&pz)==6);
            continue;
        }
        start=line.find("STREAMWORLD a focus jumped ");
        if(start==std::string::npos || speed<1000.)continue;
        double distance=0.,x=0.,z=0.;
        if(sscanf_s(line.c_str()+start,"STREAMWORLD a focus jumped %lf m to (%lf, %lf)",&distance,&x,&z)!=3)continue;
        ++moves;
        const auto key=sw::BlockOf(x,z);
        if(confirmed && !(key==sw::BlockOf(px,pz))) {
            ++crossed;
            if(std::find(future.begin(),future.end(),key)!=future.end())++ready;
        }
        future.clear();
        const auto dt=std::round(1000.*std::hypot(x-px,z-pz)/speed)*.001;
        if(trail.Push(x-px,z-pz,dt,vx,vz)) {
            ++confirmed;
            sw::motion::Lead(x,z,vx,vz,window,[&](sw::BlockKey k,unsigned){future.push_back(k);});
        }
        px=x;pz=z;
    }
    std::printf("%s: observed steps=%u confirmed=%u next-cell forecasts=%u/%u\n",path,moves,confirmed,ready,crossed);
    CHECK(moves>=8 && confirmed>=moves-4 && crossed && ready==crossed);
}
int main(int argc,char** argv) {
    Cases();
    for(int i=1;i<argc;++i)Replay(argv[i]);
    std::printf("streamworld_motion: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
