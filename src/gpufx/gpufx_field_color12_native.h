#pragma once
#include "gpufx_retire12.h"
#include "gpufx_field_color12.h"
#include <cstddef>
#include <memory>
namespace crew::fieldcolor {
struct Stats {
    const char* reason=nullptr;
    HRESULT status=S_OK;
    UINT indices=0,program=0,transferBytes=0,differentMask=0;
    UINT64 compared=0,differentBytes=0,coverage=0,samples=0;
    UINT sharedTargets=0,sharedTextures=0,availableTargets=0;
    UINT depthCopies=0; // paired independent DSV or private copy bridge
    UINT privateMask=0,replayMask=0,inputs=0;
    UINT64 privateBytes=0,replayBytes=0,privateSamples=0,liveSamples=0;
    UINT64 sharedSamples=0;
    bool original=false,reusedCommands=false;
    bool Invalid() const noexcept {
        return differentMask || privateMask || replayMask || inputs ||
               (compared && (privateSamples!=liveSamples || samples!=liveSamples));
    }
};
// EDF6_FIELD_COLOR12_COMPARE accepts a one-based draw ordinal or
// "auto", "find614" or "sweep". Any other value leaves it off.
struct Selection {
    UINT target=0;
    bool scan=false,focus=false,sweep=false;
    static Selection Parse(const wchar_t* text,std::size_t length) noexcept {
        if(!text || !length || length>10)return {};
        if(length==5 && text[0]==L's' && text[1]==L'w' && text[2]==L'e' && text[3]==L'e' &&
           text[4]==L'p')return {0,true,false,true};
        if(length==7 && text[0]==L'f' && text[1]==L'i' && text[2]==L'n' && text[3]==L'd' &&
           text[4]==L'6' && text[5]==L'1' && text[6]==L'4')return {0,true,true};
        if(length==4 && text[0]==L'a' && text[1]==L'u' && text[2]==L't' && text[3]==L'o')return {0,true};
        UINT64 value=0;
        for(std::size_t i=0;i<length;++i) {
            if(text[i]<L'0' || text[i]>L'9')return {};
            value=value*10+UINT(text[i]-L'0');
            if(value>0xffffffffu)return {};
        }
        return {UINT(value),false};
    }
};
// Spread probes over mission entry as well as the initial fly-in. If
// time jumps, skip expired slots instead of probing a burst of objects.
struct Scan {
    struct Slot {unsigned millis,skip;};
    static constexpr Slot schedule[]={{500,1},{1000,5},{1500,11},{2000,3},{3000,6},{4000,13},
        {5000,2},{6500,5},{8000,9},{10000,7},{12000,12},{15000,1},{18000,4},{23000,8},{28000,2},{34000,6}};
    static constexpr unsigned size=sizeof(schedule)/sizeof(schedule[0]);
    unsigned next=0,skipped=0,confirmed=0;
    UINT signatures[3]{};
    bool Choose(UINT64 elapsed) noexcept {
        if(next>=size || confirmed>=3 || (confirmed==1 && elapsed<5000) || (confirmed==2 && elapsed<10000))return false;
        while(next+1<size && elapsed>=schedule[next+1].millis){++next;skipped=0;}
        if(elapsed<schedule[next].millis)return false;
        if(skipped<schedule[next].skip){++skipped;return false;}
        return true;
    }
    // Give another material variant eight draws to appear. A scene
    // using only one material still gets a later comparison.
    bool Accept(UINT signature) noexcept {
        if(next>=size)return false;
        if(skipped<schedule[next].skip+8)for(unsigned i=0;i<confirmed;++i) {
            if(signatures[i]==signature){++skipped;return false;}
        }
        ++next;skipped=0;
        return true;
    }
    bool Stop(bool complete,const Stats& result) noexcept {
        if(!complete || result.Invalid() || !result.original)return true;
        if(result.coverage && result.compared && confirmed<3)signatures[confirmed++]=result.program;
        return next>=size || confirmed>=3;
    }
};
// Run returns whether the requested operation finished. A completed
// comparison with any differing target is still reported in differentMask.
// A failed comparison may still have issued the original draw. Consult
// Stats::original before falling back. findCoverage is diagnostic only.
class Renderer final {
    friend class Batch;
    friend class LeafStream;
    struct State;
    retire12::ThreadOwner<State,6> state_{"terrain-color"};
public:
    Renderer() noexcept;
    ~Renderer() noexcept;
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;
    bool Run(ID3D11DeviceContext*,UINT count,Stats&,bool verify=false,bool findCoverage=false,UINT64 wanted=0) noexcept;
    void Reset() noexcept;
    static void Collect(ID3D11DeviceContext* context) noexcept;
};
// Return true only when the original D3D11 draw has already run. The
// diagnostic always renders its comparison into private destinations.
using DepthProbe=void(*)(ID3D11DeviceContext*,UINT,const unsigned char*) noexcept;
bool OriginalCompared(ID3D11DeviceContext*,UINT count,const unsigned char* self=nullptr,DepthProbe probe=nullptr) noexcept;
}
