#include "gpufx/gpufx_lights.h"
#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

namespace {
int checks=0,failed=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){++failed;std::printf("FAIL: %s\n",what);}
}
}  // namespace

int main() {
    using namespace crew::gpufx::lights;
    Pool pool;
    const float cam[3]={0,0,0};
    std::vector<Packed> snap;

    // Invalid inputs rejected.
    const float nanP[3]={std::numeric_limits<float>::quiet_NaN(),0,0};
    const float okP[3]={10,2,0};
    const float col[3]={3.0f,1.5f,0.5f};
    pool.Push(nanP,10.0f,col,0.5f,Curve::flash);
    pool.Push(okP,0.01f,col,0.5f,Curve::flash);
    pool.Push(okP,10.0f,col,0.0f,Curve::flash);
    Check(pool.Size()==0,"invalid lights rejected");

    // HDR clamp & radius clamp.
    const float hugeCol[3]={99.0f,-5.0f,1.0f};
    pool.Push(okP,500.0f,hugeCol,1.0f,Curve::linear,101);
    Check(pool.Size()==1,"valid light accepted");
    pool.BuildSnapshot(cam,1000.0f,16,snap);
    Check(snap.size()==1 && snap[0].radius<=kMaxRadius && snap[0].color[0]<=kMaxChannel && snap[0].color[1]==0.0f,
          "radius and HDR color clamped");

    // Same tag overwrites instead of stacking.
    const float okP2[3]={20,2,0};
    pool.Push(okP2,30.0f,col,1.0f,Curve::linear,101);
    Check(pool.Size()==1,"matching tag updates in place");
    pool.BuildSnapshot(cam,1000.0f,16,snap);
    Check(snap.size()==1 && snap[0].pos[0]==20.0f,"updated position reflected");

    // Decay and expiry (Step clamps dt to 0.25s per tick).
    for(int i=0;i<5;++i)pool.Step(0.1f);
    pool.BuildSnapshot(cam,1000.0f,16,snap);
    Check(snap.size()==1 && std::fabs(snap[0].color[0]-1.5f)<0.05f,"linear decay at half TTL");
    for(int i=0;i<6;++i)pool.Step(0.1f);
    Check(pool.Size()==0,"expired light removed");

    // Distance culling & budget ranking.
    const float farP[3]={2000.0f,0,0};
    pool.Push(farP,10.0f,col,1.0f,Curve::instant,1);
    for(int i=0;i<10;++i) {
        const float p[3]={static_cast<float>(5+i*20),0,0};
        pool.Push(p,15.0f,col,1.0f,Curve::instant,static_cast<std::uint64_t>(10+i));
    }
    pool.BuildSnapshot(cam,500.0f,4,snap);
    Check(snap.size()==4,"budget caps output to maxOut and drops out-of-range");
    bool hasNearest=false;
    for(const auto& l:snap)if(l.pos[0]<10.0f)hasNearest=true;
    Check(hasNearest,"nearest highest-importance light kept");

    // Flicker curve stays positive and bounded.
    pool.Clear();
    pool.Push(okP,20.0f,col,2.0f,Curve::flicker,42);
    for(int step=0;step<8;++step) {
        pool.Step(0.2f);
        pool.BuildSnapshot(cam,500.0f,16,snap);
        Check(snap.size()==1 && snap[0].color[0]>0.0f && snap[0].color[0]<=col[0]+0.01f,"flicker bounded");
    }

    std::printf("gpufx_lights_test: %d/%d checks passed\n",checks-failed,checks);
    return failed ? 1 : 0;
}
