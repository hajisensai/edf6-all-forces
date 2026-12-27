// Same-frame native raster pass. All methods are render-thread-only.
#pragma once
#include <cstddef>
#include <memory>

struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;
struct ID3D11Texture2D;

namespace crew::gpufx {

class Cloud12 final {
public:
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
    bool Submit(const void* frame,const char*& failure) noexcept;
    ID3D11ShaderResourceView* Acquire(const char*& failure) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    const char* fault_=nullptr;
};
}
