// The PlasmaBullet01 hit-light probe (test only, part of EDF6Autopilot): asked by the autopilot command "probe plasma".
//
// Slot 5 of PlasmaBullet01's vtable (0x17A0BC0, the frame 0x25CCD0; nothing else in the repository hooks it) is swapped
// for a wrapper. The frame (EDF.dll TimeDateStamp 0x678CCB46) calls the hit 0x25C8B0 once, at its start, when +0xF06 is 0
// and either (+0x818 and +0xF05) or (+0xC34 bit 1 and +0xF04) (0x25CD0E..0x25CD65); the wrapper checks the same before
// calling the original, so it knows the hit is this frame's. The hit draws an effect sized blast / 5 x scale and a
// PointLight (0x2E50C0, vtable 0x17A1080) of radius 10 x blast x scale for (int)(42 x blast / 5 x scale) frames, both
// coloured by the bullet's +0xB80..+0xB8C; blast +0xB60, scale +0xF28 (explosion_effect_scale). EDF41.exe's hit 0x18CB50
// is the same code.
// For a mode other than 0 the wrapper writes the mode's colour to +0xB80 just before such a hit (so the effect and the
// light take it; the bullet's flight is left alone); the row logs the bullet's own colour. Mode 4 also blanks the flight:
// the constructor (0x25B6xx) copies +0xB80 into its two trail emitters' parameter blocks (+0xF50 and +0x1190, each a copy
// made by 0x301EC0: rgba at +0xE0, the end colour at +0x100) and the frame emits from them (0x301600, up to 120 particles a
// frame); mode 4 writes (0, 0, 0, 0) to both colours of both every frame before the original, so what it emits from then
// on is invisible. Every PlasmaBullet01 is affected, not only Hectors'.
#include "plasma_probe.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace autopilot {
namespace {
constexpr std::size_t kVtable=0x17A0BC0,kFrame=0x25CCD0,kFrameSlot=5;
constexpr std::size_t kExploded=0xF06,kTarget=0x818,kTargetHit=0xF05,kFlags=0xC34,kGroundHit=0xF04,kBlast=0xB60,
                      kColor=0xB80,kScale=0xF28,kTrail[2]={0xF50,0x1190},kTrailColour=0xE0,kTrailColours=0x30,
                      kSize=0xB70,kSizeCopy=0xF20,kTrailSizes=0xB8;
constexpr std::size_t kMaxHitRows=400;   // the run's cap on per-hit rows (the per-second rows are not capped)
// Mode 5: 4.1's Hector colour (mode 1) scaled to a largest component of 1 (EDF6's own plasma colours stay within 1: the
// Grand Mother's cannon 0.25, 0.25, 1), hit only.
constexpr int kModeCount=6;
constexpr float kModes[kModeCount][4]={{0.0f,0.0f,0.0f,0.0f},{0.8f,0.2f,3.0f,1.0f},{2.0f,0.5f,5.0f,1.0f},{0.0f,0.0f,0.0f,1.0f},
                                       {0.0f,0.0f,0.0f,1.0f},{0.8f/3.0f,0.2f/3.0f,1.0f,1.0f}};
constexpr int kCycle[4]={0,3,1,2};

using FrameFn=void(__fastcall*)(void*,void*);

unsigned char* image=nullptr;
LogFn say=nullptr;
FrameFn realFrame=nullptr;
bool installed=false;
volatile LONG mode=0;
volatile LONG frames=0;                  // plasma frames since the install (the cycle starts at the first)
SRWLOCK lock=SRWLOCK_INIT;
std::vector<std::string> pending;
std::size_t hitRows=0;
unsigned long hits=0,hitsSecond=0;
float blastMax=0.0f,lightMax=0.0f;
ULONGLONG cycleEvery=0,cycleAt=0,secondAt=0;
int cycleStep=0;

template<class T> T At(const unsigned char* p,std::size_t off) noexcept { T v{}; std::memcpy(&v,p+off,sizeof(T)); return v; }

bool HitsThisFrame(const unsigned char* s) noexcept {
    if(At<std::uint8_t>(s,kExploded))return false;
    if(At<const void*>(s,kTarget) && At<std::uint8_t>(s,kTargetHit))return true;
    return (At<std::uint8_t>(s,kFlags)&2) && At<std::uint8_t>(s,kGroundHit);
}

// Reads (and in a mode, writes) the bullet before its frame; true when this frame is its hit.
bool BeforeFrame(unsigned char* s,LONG m,float& blast,float& scale,float* color,float* size) noexcept {
    __try {
        if(m==4)
            for(std::size_t t:kTrail)std::memset(s+t+kTrailColour,0,kTrailColours);
        if(!HitsThisFrame(s))return false;
        blast=At<float>(s,kBlast);
        scale=At<float>(s,kScale);
        std::memcpy(color,s+kColor,4*sizeof(float));
        // the SGO size (+0xB70), its copy the trails are made from (+0xF20), trail 0's particle count (+0) and sizes (+0xB8..)
        size[0]=At<float>(s,kSize); size[1]=At<float>(s,kSizeCopy);
        size[2]=static_cast<float>(At<int>(s,kTrail[0]));
        std::memcpy(size+3,s+kTrail[0]+kTrailSizes,4*sizeof(float));
        if(m>0 && m<kModeCount)std::memcpy(s+kColor,kModes[m],4*sizeof(float));
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void __fastcall Frame(void* self,void* arg) noexcept {
    InterlockedIncrement(&frames);
    float blast=0.0f,scale=0.0f,color[4]{},size[7]{};
    const LONG m=mode;
    const bool hit=BeforeFrame(static_cast<unsigned char*>(self),m,blast,scale,color,size);
    realFrame(self,arg);
    if(!hit)return;
    const float light=10.0f*blast*scale;
    const int life=static_cast<int>(42.0f*blast/5.0f*scale);
    char line[448];
    std::snprintf(line,sizeof(line),"PLASMA hit mode=%ld blast=%.2f scale=%.2f color=%.3f,%.3f,%.3f,%.3f light_radius=%.1f "
                  "light_frames=%d size=%.2f size_copy=%.2f trail_count=%.0f trail_sizes=%.2f,%.2f,%.2f,%.2f",static_cast<long>(m),
                  blast,scale,color[0],color[1],color[2],color[3],light,life,size[0],size[1],size[2],size[3],size[4],size[5],size[6]);
    AcquireSRWLockExclusive(&lock);
    ++hits; ++hitsSecond;
    if(blast>blastMax)blastMax=blast;
    if(light>lightMax)lightMax=light;
    if(hitRows<kMaxHitRows) { pending.emplace_back(line); ++hitRows; }
    ReleaseSRWLockExclusive(&lock);
}

bool Swap(std::size_t slot,std::size_t expect,void* with) noexcept {
    auto** const entry=reinterpret_cast<void**>(image+kVtable+slot*8);
    if(*entry!=image+expect)return false;
    DWORD old=0;
    if(!VirtualProtect(entry,8,PAGE_READWRITE,&old))return false;
    // Publish only after the original and the image are set; the interlocked exchange is the publication barrier and
    // leaves another hook alone if it replaced the slot meanwhile.
    const bool done=InterlockedCompareExchangePointer(entry,with,image+expect)==image+expect;
    VirtualProtect(entry,8,old,&old);
    return done;
}

void SetMode(int m,const char* why) noexcept {
    InterlockedExchange(&mode,m);
    say("PLASMA mode=%d (%s) color=%.2f,%.2f,%.2f,%.2f",m,why,kModes[m][0],kModes[m][1],kModes[m][2],kModes[m][3]);
}
}  // namespace

bool PlasmaProbeCommand(unsigned char* img,LogFn log,const char* args) noexcept {
    if(!installed) {
        image=img; say=log;
        realFrame=reinterpret_cast<FrameFn>(img+kFrame);
        installed=Swap(kFrameSlot,kFrame,reinterpret_cast<void*>(&Frame));
        if(!installed)return false;
    }
    char word[16]{};
    unsigned value=0;
    const int got=args ? sscanf_s(args,"%15s %u",word,static_cast<unsigned>(sizeof(word)),&value) : 0;
    if(got>=1 && !std::strcmp(word,"cycle")) {
        cycleEvery=static_cast<ULONGLONG>(value ? value : 20)*1000;
        cycleAt=0; cycleStep=0;
        SetMode(kCycle[0],"cycle start");
    } else {
        const int m=got>=1 ? std::atoi(word) : 0;
        cycleEvery=0;
        SetMode(m>=0 && m<kModeCount ? m : 0,"set");
    }
    return true;
}

void PlasmaProbeTick() noexcept {
    if(!installed)return;
    std::vector<std::string> out;
    unsigned long second=0,total=0;
    float blast=0.0f,light=0.0f;
    const ULONGLONG now=GetTickCount64();
    const bool report=now>=secondAt;
    AcquireSRWLockExclusive(&lock);
    out.swap(pending);
    if(report) {
        second=hitsSecond; total=hits; blast=blastMax; light=lightMax;
        hitsSecond=0;
    }
    ReleaseSRWLockExclusive(&lock);
    for(const std::string& line:out)say("%s",line.c_str());
    if(report) {
        if(second)say("PLASMA second hits=%lu total=%lu mode=%ld blast_max=%.2f light_radius_max=%.1f",second,total,
                      static_cast<long>(mode),blast,light);
        secondAt=now+1000;
    }
    if(cycleEvery && frames>0) {
        if(!cycleAt)cycleAt=now+cycleEvery;
        else if(now>=cycleAt) {
            cycleStep=(cycleStep+1)%4;
            cycleAt=now+cycleEvery;
            SetMode(kCycle[cycleStep],"cycle");
        }
    }
}
}  // namespace autopilot
