#pragma once
#include "gpufx_field_color12_native.h"

namespace crew::fieldcolor {
constexpr UINT kMaxMeshes=8;
// Zero denotes a whole leaf. A single-row proof is also bound to its
// exact place within a donor of a given length. No raw address arithmetic.
constexpr UINT MeshSection(UINT length,UINT index) noexcept {
    return length>=2 && length<=kMaxMeshes && index<length ? (length-1)*kMaxMeshes+index+1 : UINT_MAX;
}
constexpr bool ValidSection(UINT section,UINT count) noexcept {
    if(!section)return count && count<=kMaxMeshes;
    return count==1 && section<=kMaxMeshes*kMaxMeshes &&
        MeshSection(1+(section-1)/kMaxMeshes,(section-1)%kMaxMeshes)==section;
}

struct BatchStats {
    Stats gpu{};
    const char* reason=nullptr;
    UINT expected=0,recorded=0,held=0,replayed=0,programs=0,adapter=0,device=0,width=0,height=0;
    UINT visibleMask=0;
    bool proof=false,approved=false,submitted=false,complete=false,cancelled=false,screened=false;
};

// One complete field mesh loop, on the immediate render thread. The
// caller retains its normal draw when Take returns false. A held draw
// is either submitted once through DX12 or replayed before returning.
class Batch final {
    friend class LeafStream;
    struct Impl;
    retire12::ThreadOwner<Impl,4> state_{"terrain-batch"};
public:
    Batch() noexcept;
    ~Batch() noexcept;
    Batch(const Batch&)=delete;
    Batch& operator=(const Batch&)=delete;
    bool Open(ID3D11DeviceContext*,const void* owner,UINT meshes,bool certificateOnly=false) noexcept;
    bool Take(ID3D11DeviceContext*,UINT count) noexcept;
    void Finish(bool abort=false) noexcept;
    void CancelSession() noexcept;
    bool Active() const noexcept;
    bool Approved() const noexcept;
    bool Stopped() const noexcept;
    bool Retire() noexcept;
    static void Collect(ID3D11DeviceContext* context) noexcept;
    const BatchStats& Report() const noexcept;
};

struct LeafTotals {
    UINT64 groups=0,draws=0,indices=0,packed=0,leaves=0,merged=0,reused=0;
    UINT64 replayed=0,misses=0,busy=0,expired=0;
    UINT registered=0,peak=0;
    bool stopped=false;
};
// Trial owners only produce complete, independently validated snapshots.
// Compatible survivors can share one live queue, descriptor run and D32
// round trip. The proof engine never writes the live targets.
class LeafStream final {
    struct State;
    retire12::ThreadOwner<State,4> state_{"terrain-leaves"};
    LeafTotals totals_{};
public:
    LeafStream() noexcept;
    ~LeafStream() noexcept;
    LeafStream(const LeafStream&)=delete;
    LeafStream& operator=(const LeafStream&)=delete;
    static void Collect(ID3D11DeviceContext* context) noexcept;
    bool Retire() noexcept;
    bool Keep(Batch& trial,UINT64 ticket,UINT view,UINT section=0) noexcept;
    bool Known(const void* owner,UINT section=0) const noexcept;
    bool Open(ID3D11DeviceContext* dc,const void* owner,UINT count,UINT view,UINT section=0) noexcept;
    bool Take(ID3D11DeviceContext*,UINT count) noexcept;
    bool Close() noexcept;
    bool Flush(bool abort=false) noexcept;
    bool Active() const noexcept;
    UINT Recorded() const noexcept;
    void BeginView(UINT view,bool report) noexcept;
    const LeafTotals& Totals() const noexcept {return totals_;}
};
void AdvanceOpaque(const void* system,const unsigned char* object,bool ordered) noexcept;
bool InstallBatch(bool release=false) noexcept;
void RequestReset() noexcept;
void CancelSession() noexcept;
void BeginView() noexcept;
bool TakeDraw(ID3D11DeviceContext* dc,UINT indices,const unsigned char* owner) noexcept;
}
