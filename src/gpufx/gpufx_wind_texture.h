#pragma once
// One render-thread lease on the compute pass's latest complete wind
// volume. The resource owner is ComputeSim. Consumers borrow only for
// one draw on the same immediate context. The optional immutable CPU
// grid is the source of that very texture upload, never a later frame.
#include "../wind_grid.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>

namespace crew::gpufx::windtexture {
struct Parameters {
    float corner[4]{},scale[4]{};
};
static_assert(sizeof(Parameters)==32);
struct Binding {
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler;
    Parameters parameters{};
    std::uint64_t serial=0,epoch=0;
    float at=0;
    std::shared_ptr<const windflow::Grid> volume;
};
inline thread_local std::weak_ptr<const Binding> latest;
inline std::atomic<std::uint64_t> epoch{1};
// The game thread only invalidates the coordinate system. It never
// touches graphics resources, including on mission end or origin shift.
inline void Invalidate() noexcept {epoch.fetch_add(1,std::memory_order_release);}
inline std::uint64_t Epoch() noexcept {return epoch.load(std::memory_order_acquire);}
inline std::shared_ptr<const Binding> Read(ID3D11DeviceContext* context,float now) noexcept {
    auto b=latest.lock();
    if(!b || b->epoch!=Epoch() || b->context.Get()!=context || !(now-b->at>=-.2f && now-b->at<.5f))return {};
    return b;
}
inline void Publish(std::shared_ptr<Binding>& owner,std::uint64_t before,ID3D11DeviceContext* c,
                    ID3D11ShaderResourceView* view,ID3D11SamplerState* sampler,
                    const float* corner,const float* scale,std::uint64_t serial,float now,
                    const std::shared_ptr<const windflow::Grid>& volume={}) noexcept {
    if(!c || !view || !sampler || !corner || !scale || !serial || before!=Epoch()){
        if(latest.lock()==owner)latest.reset();
        owner.reset();return;
    }
    // Same-thread consumers may still be checking the previous lease.
    // Never mutate their view, serial or data when a second eye publishes.
    if(!owner || owner.use_count()!=1) {
        try {owner=std::make_shared<Binding>();}
        catch(...) {if(latest.lock()==owner)latest.reset();owner.reset();return;}
    }
    auto& b=*owner;
    if(b.view.Get()!=view)b.view=view;
    if(b.sampler.Get()!=sampler)b.sampler=sampler;
    if(b.context.Get()!=c)b.context=c;
    std::memcpy(b.parameters.corner,corner,sizeof(b.parameters.corner));
    std::memcpy(b.parameters.scale,scale,sizeof(b.parameters.scale));
    b.serial=serial;b.epoch=before;b.at=now;
    b.volume=volume && volume->serial==serial && volume->Valid()?volume:nullptr;
    latest=owner;
}
} // namespace crew::gpufx::windtexture
