// Same-frame native raster pass. All methods are render-thread-only.
#pragma once
#include "../terrain_scars.h"
#include "gpufx_retire12.h"
#include "gpufx_scene12.h"
#include <cstddef>
#include <memory>

struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;
struct ID3D11Texture2D;
struct ID3D12Resource;

namespace crew::gpufx {

class Cloud12 final {
public:
    struct Ground {
        ID3D11Texture2D* colour=nullptr;
        const scars::Visible* patches=nullptr;
        const float* viewport=nullptr;
        float minDepth=0,maxDepth=1;
        const void* vs=nullptr;
        const void* ps=nullptr;
        std::size_t vsBytes=0,psBytes=0;
        unsigned drawn=0;
        const char* failure=nullptr;
    };
    struct RayPack {
        ID3D11Texture2D* colour=nullptr;
        ID3D12Resource* destination=nullptr;
        const void* vs=nullptr;
        const void* ps=nullptr;
        std::size_t vsBytes=0,psBytes=0;
        bool drawn=false;
        const char* failure=nullptr;
        scene12::Packed completion;
    };
    struct Atmosphere {
        ID3D11Texture2D* colour=nullptr;
        const float* viewport=nullptr;
        const void* frame=nullptr;
        const void* vs=nullptr;
        const void* ps=nullptr;
        std::size_t vsBytes=0,psBytes=0;
        scene12::History rays;
        bool useHistory=false,clouds=false;
        // Once submitted the original blend must not run a second time.
        bool submitted=false,returned=false;
        const char* failure=nullptr;
    };
    static constexpr unsigned width=640,height=360;
    static constexpr std::size_t frameBytes=512;
    Cloud12() noexcept;
    ~Cloud12() noexcept;
    Cloud12(const Cloud12&)=delete;
    Cloud12& operator=(const Cloud12&)=delete;

    // The caller copies this view's depth into Depth() and uses DepthView()
    // everywhere the private DX11 depth copy would otherwise be sampled.
    bool Prepare(ID3D11DeviceContext* context,unsigned w,unsigned h,unsigned depthFormat,
                 const void* vs,std::size_t vsBytes,const void* ps,std::size_t psBytes,
                 const char*& failure) noexcept;
    ID3D11Texture2D* Depth() const noexcept;
    ID3D11ShaderResourceView* DepthView() const noexcept;
    // Submit as soon as depth is final, then queue the consumer wait only
    // when the haze composite actually needs this view's output.
    bool Submit(const void* frame,const char*& failure,Ground* ground=nullptr,RayPack* pack=nullptr,bool drawCloud=true) noexcept;
    bool Composite(Atmosphere& air) noexcept;
    ID3D11ShaderResourceView* Acquire(const char*& failure) noexcept;

    static void Collect(ID3D11DeviceContext* context) noexcept;
    void RetireScene(ID3D11DeviceContext* context) noexcept;
    void ReleaseDevice(ID3D11DeviceContext* context) noexcept;

private:
    struct Impl;
    retire12::ThreadOwner<Impl> impl_{"cloud"};
    std::uint64_t generation_=0;
    const char* fault_=nullptr;
};
}
