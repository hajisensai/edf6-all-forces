// Verified CPU strip streams. Stock calls still manage their dynamic IA
// uploads and all state. Only their terminal Draw[Indexed] can be replaced.
#pragma once
#include "gpufx_ui12.h"

namespace crew::ui12 {
struct Trail {
    const void* vertices=nullptr;
    const UINT16* indices=nullptr;
    UINT count=0,stride=0,elements=0;
    bool Indexed() const noexcept {return indices!=nullptr;}
    bool Particle() const noexcept {return stride==40;}
    UINT Size() const noexcept {return count*stride+elements*2;}
    bool Valid() const noexcept;
};
struct TrailEvidence {
    const char* failure=nullptr;
    HRESULT hr=S_OK;
    UINT width=0,height=0,texture=0,mips=0,depth=0,src=0,dst=0,variant=0;
    UINT changed=0,different=0,pixels=0,checks=0,unpacked=0,decodeDispatches=0;
    bool proof=false,submitted=false,packed=false,direct=false,consumed=false,published=false,waiting=false;
    bool Exact() const noexcept {
        return proof && consumed && !failure && changed && !different && pixels && pixels==width*height;
    }
};
class Trails {
    struct State;
    std::unique_ptr<State> state_;
public:
    Trails() noexcept;
    ~Trails() noexcept;
    Trails(const Trails&)=delete;
    Trails& operator=(const Trails&)=delete;
    bool Reset() noexcept;
    bool Take(ID3D11DeviceContext*,const Pair&,const Trail&,bool allowCommit,TrailEvidence&,Permit permit={}) noexcept;
};
}
