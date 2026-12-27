#include "outfit_motion.h"
#include <cstdio>
#include <limits>
using namespace crew::outfit;
int main() {
    int tests=0,fail=0;
    auto check=[&](bool ok){++tests;if(!ok){++fail;std::printf("outfit check %d failed\n",tests);}};
    const float p[]{-439.82f,4.5f,95.4f},q[]{4720,-21.35f,4720},walk[]{-439.f,4.52f,95.f};
    const float bad[]{std::numeric_limits<float>::quiet_NaN(),1,2};
    check(Jump(p,q) && Jump(q,p));
    check(!Jump(p,walk) && !Jump(nullptr,walk) && !Jump(p,bad));
    int model=0,bodies=0,second=1,other=2;
    Pending resets;
    resets.Moved(&model,&bodies,100);
    check(!resets.Hold(&second,&bodies,100));
    for(int i=0;i<9;++i)check(resets.Hold(&model,&bodies,100));
    check(resets.Hold(&model,&bodies,101));
    check(!resets.Hold(&model,&bodies,102));
    resets.Moved(&model,&bodies,140);
    check(resets.Awaiting(&model,&bodies,142) && !resets.Awaiting(&second,&bodies,142));
    check(resets.Hold(&model,&bodies,143));
    check(resets.Hold(&model,&bodies,144));
    check(!resets.Awaiting(&model,&bodies,145));
    check(!resets.Hold(&model,&bodies,145));
    resets.Moved(&model,&bodies,200);
    check(!resets.Hold(&model,&other,201));
    check(!resets.Hold(&model,&bodies,201));
    resets.Moved(&model,&bodies,400);
    check(!resets.Hold(&model,&bodies,400+Pending::kExpiry+1));
    resets.Moved(&model,&bodies,500);
    resets.Moved(&second,&other,500);
    check(resets.Hold(&model,&bodies,501) && resets.Hold(&second,&other,501));
    resets.Moved(&second,&other,502);
    check(!resets.Hold(&model,&bodies,503) && resets.Hold(&second,&other,503));
    check(!resets.Hold(&second,&other,505));
    resets.Moved(&model,&bodies,700);
    resets={};
    check(!resets.Hold(&model,&bodies,700));
    std::printf("outfit motion %d checks, %d failed\n",tests,fail);
    return fail ? 1 : 0;
}
