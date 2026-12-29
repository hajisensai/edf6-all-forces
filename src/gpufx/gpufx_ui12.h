#pragma once
#include "gpufx_shared12.h"
#include <cstddef>
#include <memory>

namespace crew::ui12 {
// This is the renderer's full-screen alpha mask, not the HUD, its
// original material selection or the subsequent colour composition.
struct Code {
    const void* data=nullptr;
    UINT bytes=0;
};
struct Pair {Code vs,ps;};
struct FullVertex {float x,y,z,u,v;};
using FullQuad=FullVertex[6];
static_assert(sizeof(FullVertex)==20);
// The post-AA draw uses the same vertex format with a separate R16
// index stream. Its stock draw and its proof must both remain indexed.
struct IndexedQuad {
    FullVertex vertices[4]{};
    UINT16 indices[6]{};
    bool (*allowed)(UINT64) noexcept=nullptr;
    UINT64 session=0;
    bool Current() const noexcept {return !allowed || allowed(session);}
};
struct Permit {
    bool (*allowed)(UINT64) noexcept=nullptr;
    UINT64 generation=0;
    bool Current() const noexcept {return !allowed || allowed(generation);}
};
struct Evidence {
    const char* failure=nullptr;
    HRESULT hr=S_OK;
    UINT width=0,height=0,samples=0;
    UINT colour=0,z=0,source=0;
    UINT64 bytes=0,different=0,changed=0,changedZ=0;
    bool directSource=false,revalidated=false;
    UINT key=0,comparisons=0;
    bool cached=false,saturated=false;
    bool proof=false,reused=false,consumed=false,committed=false,known=false,issued=false;
    bool Exact() const noexcept {
        return proof && consumed && !failure && hr==S_OK && bytes && !different && (changed || changedZ);
    }
};
// Only four full draw signatures can be active for one attachment set.
// Evidence belongs to one signature. A rejected key never poisons its siblings.
struct MaskHistory {
    UINT64 first=0,last=0,calls=0,proofs=0,submitted=0,reused=0,refused=0;
    UINT blend=0,source=0,destination=0,depth=0,empty=0;
    bool approved=false;
    void Record(UINT64 ordinal,bool taken,const Evidence& e) noexcept {
        if(!calls)first=ordinal;
        last=ordinal;++calls;refused+=!taken;
        if(e.proof && e.consumed) {
            ++proofs;approved=e.Exact();
            if(!approved && !e.failure)++empty;
        }
        if(e.committed){++submitted;reused+=e.reused;}
    }
};
// One immediate render thread. A false return means that the caller
// still owns the original Draw. True means that it has been consumed
// exactly once, by either the observed reference or the replacement.
class Compositor {
    struct State;
    static constexpr UINT capacity_=4;
    std::unique_ptr<State> slots_[capacity_];
    MaskHistory history_[capacity_]{};
    UINT used_=0,changes_=0;
    UINT64 ordinal_=0;
    bool Retire() noexcept;
    bool privateOnly_=false;
    bool Submit(ID3D11DeviceContext* dc,const Pair& code,const FullQuad& vertices,
                const IndexedQuad* indexed,bool allowCommit,Evidence& out,Permit permit) noexcept;
public:
    static constexpr UINT capacity=capacity_;
    UINT Keys() const noexcept {return used_;}
    UINT Changes() const noexcept {return changes_;}
    const MaskHistory* History(UINT key) const noexcept {return key && key<=used_?&history_[key-1]:nullptr;}
    Compositor() noexcept;
    ~Compositor() noexcept;
    Compositor(const Compositor&)=delete;
    Compositor& operator=(const Compositor&)=delete;
    bool Take(ID3D11DeviceContext* dc,const Pair& code,const FullQuad& vertices,
              bool allowCommit,Evidence& out,Permit permit={}) noexcept;
    bool TakeIndexed(ID3D11DeviceContext* dc,const Pair& code,const IndexedQuad& quad,
                     bool allowCommit,Evidence& out) noexcept;
    // False only while an already issued command still needs its private resources.
    bool CanRetire(ID3D11DeviceContext*) const noexcept;
    // Permanent retirement only. Poll the host's final use after the DX12 fence.
    bool TryRetire(ID3D11DeviceContext*) noexcept;
    bool Reset() noexcept;
};
}
