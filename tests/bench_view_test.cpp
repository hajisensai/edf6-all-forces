// Offline check of the render bench's view, the pure half (src/bench_view_logic.h): its command line, the player put back
// after a blast but not for a crater under him, the picture's camera measured against the one asked for.
#include "bench_view_logic.h"
#include <cstdio>
#include <initializer_list>

using namespace crew::benchview;
static int failures=0;
#define CHECK(c) do { if(!(c)) { std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++failures; } } while(0)

static void Commands() {
    Command c;
    CHECK(Parse("on eye=-420,80,-760 look=-180,0,60 stand=-450,-420",&c) && c.on);
    CHECK(c.eye[0]==-420.0f && c.eye[1]==80.0f && c.eye[2]==-760.0f && c.look[0]==-180.0f && c.look[2]==60.0f);
    CHECK(c.stand[0]==-450.0f && c.stand[1]==-420.0f);
    CHECK(Parse("  on  stand=1.5,2 look=0,0,9  eye=0,30,0 ",&c) && c.stand[0]==1.5f && c.eye[1]==30.0f);
    CHECK(Parse("off",&c) && !c.on);CHECK(Parse(" off ",&c) && !c.on);
    c.on=true;c.eye[0]=7.0f;
    for(const char* bad:{"","on","offs","off now","on eye=0,30,0 look=0,0,9","on eye=0,30,0 stand=1,2","on look=0,0,9 stand=1,2",
                         "on eye=0,30 look=0,0,9 stand=1,2","on eye=0,30,0,4 look=0,0,9 stand=1,2","on eye=0,30,0 look=0,0,9 stand=1,2,3",
                         "on eye=0,nan,0 look=0,0,9 stand=1,2","on eye=0,30,99999 look=0,0,9 stand=1,2","on eye=0,x,0 look=0,0,9 stand=1,2",
                         "on eye=0,30,0 look=0,0,0 stand=1,2","on eye=0,30,0 look=0,0,9 stand=1,2 fov=3",
                         "on eye=0,30,0 eye=0,30,0 look=0,0,9 stand=1,2"})
        if(Parse(bad,&c)){std::printf("FAIL taken: %s\n",bad);++failures;}
    CHECK(c.on && c.eye[0]==7.0f);   // a refused line leaves the last one
    CHECK(!Parse(nullptr,&c));
}
static void Post() {
    const float post[3]={-450.0f,-1.4f,-420.0f};
    const auto at=[&](float x,float y,float z){const float p[3]={x,y,z};return PutBack(p,post);};
    CHECK(!at(-450,-1.4f,-420));
    CHECK(!at(-448,-1.4f,-418.5f));
    CHECK(at(-446,-1.4f,-420));
    CHECK(!at(-450,-25,-420));      // down a crater: the ground went, not he
    CHECK(!at(-450,40,-420));       // straight up: he falls back
    CHECK(at(-450,-70,-420));       // through the map
    CHECK(at(NAN,-1.4f,-420));
}
static void Camera() {
    const float eye[3]={-420,80,-760},look[3]={-180,0,60},ahead[3]={60,-80,880};
    CHECK(Apart(eye,eye)==0.0f && Turn(eye,look,eye,look)<0.05f);
    CHECK(Turn(eye,ahead,eye,look)<0.05f);   // farther along the same line
    const float o[3]={0,0,0},x[3]={5,0,0},z[3]={0,0,2},back[3]={-1,0,0};
    CHECK(std::fabs(Turn(o,x,o,z)-90.0f)<0.01f && std::fabs(Turn(o,x,o,back)-180.0f)<0.01f);
    CHECK(std::fabs(Apart(x,back)-6.0f)<1e-5f);
}
int main() {
    Commands();Post();Camera();
    std::printf(failures ? "%d FAILED\n" : "bench view: all ok\n",failures);
    return failures ? 1 : 0;
}
