// What a module keeps over a frame when the room's origin moves (common/edf/origin_shift.h, src/blast_shift.h), without the game:
//  - every hook is told, however many there are (the list used to hold 32 and drop the rest without a word);
//  - a blast still travelling lands where it would have without the shift: its range to each target, the point it hits it at and
//    the places in the damage it hands over, all off the same world place; nothing but places changed.
#include "blast_shift.h"
#include <cmath>
#include <cstdio>
#include <vector>

namespace {
int checks=0,failures=0;
#define CHECK(c) do{++checks;if(!(c)){++failures;std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c);}}while(0)

int told=0;
float sum=0.0f;
template<int N> struct Many {
    Many<N-1> rest;
    crew::OriginShiftHook hook{[](const float* off) noexcept { ++told;sum+=off[0]; }};
};
template<> struct Many<0> {};
Many<100> many;

struct Copy { unsigned char* p; };
struct Mover { float lastAt[3]; };
struct Group { float point[3];Mover mover;std::vector<Copy> gdis; };
struct Wave { float centre[3];std::vector<Group> groups; };

float Range(const float* a,const float* b) { return std::hypot(a[0]-b[0],a[1]-b[1],a[2]-b[2]); }

void Travelling() {
    using namespace crew::blastshift;
    alignas(16) unsigned char gdi[0x90];
    alignas(16) unsigned char hits[2*kHitSize];
    std::memset(gdi,0x11,sizeof gdi);std::memset(hits,0x22,sizeof hits);
    const float centre[4]={40000.0f,12.5f,-300.0f,1.0f},hit[2][4]={{40060.0f,14.0f,-280.0f,1.0f},{40061.0f,15.0f,-281.0f,1.0f}};
    std::memcpy(gdi+kCentre,centre,16);
    for(int i=0;i<2;++i)std::memcpy(hits+i*kHitSize,hit[i],16);
    unsigned char* const data=hits;const std::uint64_t count=2;
    std::memcpy(gdi+kHitData,&data,8);std::memcpy(gdi+kHitCount,&count,8);
    Wave w{{centre[0],centre[1],centre[2]},{Group{{hit[0][0],hit[0][1],hit[0][2]},{{1.0f,2.0f,3.0f}},{Copy{gdi},Copy{nullptr}}}}};
    unsigned char gdiWas[0x90],hitsWas[2*kHitSize];
    std::memcpy(gdiWas,gdi,sizeof gdi);std::memcpy(hitsWas,hits,sizeof hits);
    const float before=Range(w.centre,w.groups[0].point);

    const float off[4]={-39936.0f,0.0f,1024.0f,0.0f};   // a real shift: whole blocks
    MoveWave(w,off);
    // the target went with the world (StreamWorldMoveLocal): the wave still reaches it at the same range, at the same place on it
    const float target[3]={hit[0][0]+off[0],hit[0][1],hit[0][2]+off[2]};
    CHECK(Range(w.centre,w.groups[0].point)==before);
    CHECK(Range(w.groups[0].point,target)==0.0f);
    CHECK(w.centre[0]==64.0f && w.centre[1]==12.5f && w.centre[2]==724.0f);
    CHECK(w.groups[0].mover.lastAt[0]==1.0f+off[0] && w.groups[0].mover.lastAt[2]==3.0f+off[2]);
    // what is handed to the stock settle: the centre and each hit record's place, no other byte
    for(std::size_t i=0;i<sizeof gdi;++i)if(i<kCentre || i>=kCentre+12)CHECK(gdi[i]==gdiWas[i]);
    float c[3];std::memcpy(c,gdi+kCentre,12);
    CHECK(c[0]==64.0f && c[1]==12.5f && c[2]==724.0f);
    for(int k=0;k<2;++k) {
        float p[3];std::memcpy(p,hits+k*kHitSize,12);
        CHECK(p[0]==hit[k][0]+off[0] && p[1]==hit[k][1] && p[2]==hit[k][2]+off[2]);
        for(std::size_t i=12;i<kHitSize;++i)CHECK(hits[k*kHitSize+i]==hitsWas[k*kHitSize+i]);
    }
}
}  // namespace

int main() {
    const float off[3]={2.0f,0.0f,0.0f};
    crew::TellOriginShifted(off);
    CHECK(told==100 && sum==200.0f);
    Travelling();
    std::printf("origin_shift: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
