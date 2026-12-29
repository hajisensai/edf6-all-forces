// A back buffer's pixels as a PNG: what the development probes that keep pictures share (smokecap.cpp, gunpunch_bench.cpp).
#pragma once
#include <Windows.h>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <d3d11.h>
#include <wincodec.h>

namespace crew::framepng {
// The back buffer formats read, four bytes a pixel.
enum class Layout : unsigned char { none,bgra,rgba,rgb10a2 };
inline Layout LayoutOf(DXGI_FORMAT f) noexcept {
    switch(f) {
    case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8X8_UNORM: case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8X8_TYPELESS:
        return Layout::bgra;
    case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        return Layout::rgba;
    case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        return Layout::rgb10a2;
    default: return Layout::none;
    }
}
// `n` pixels at `p` in place.
inline void ToBgra(unsigned char* p,std::size_t n,Layout layout) noexcept {
    for(std::size_t i=0;i<n;++i) {
        unsigned char* const px=p+i*4;
        if(layout==Layout::rgba){const unsigned char r=px[0];px[0]=px[2];px[2]=r;}
        else if(layout==Layout::rgb10a2) {
            std::uint32_t v;std::memcpy(&v,px,4);
            px[2]=static_cast<unsigned char>((v&0x3FFu)>>2);
            px[1]=static_cast<unsigned char>(((v>>10)&0x3FFu)>>2);
            px[0]=static_cast<unsigned char>(((v>>20)&0x3FFu)>>2);
        }
        px[3]=0xFF;
    }
}
// The typed format a multisampled buffer of `f` is resolved in (ResolveSubresource refuses a typeless one).
inline DXGI_FORMAT ResolveFormat(DXGI_FORMAT f) noexcept {
    switch(f) {
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_B8G8R8X8_TYPELESS: return DXGI_FORMAT_B8G8R8X8_UNORM;
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
    default: return f;
    }
}
// `bgra`, rows packed, written to `path` (WIC; the calling thread has COM).
inline HRESULT Write(const wchar_t* path,UINT w,UINT h,unsigned char* bgra) noexcept {
    IWICImagingFactory* factory=nullptr;
    IWICStream* stream=nullptr;
    IWICBitmapEncoder* encoder=nullptr;
    IWICBitmapFrameEncode* frame=nullptr;
    HRESULT hr=CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory));
    if(SUCCEEDED(hr))hr=factory->CreateStream(&stream);
    if(SUCCEEDED(hr))hr=stream->InitializeFromFilename(path,GENERIC_WRITE);
    if(SUCCEEDED(hr))hr=factory->CreateEncoder(GUID_ContainerFormatPng,nullptr,&encoder);
    if(SUCCEEDED(hr))hr=encoder->Initialize(stream,WICBitmapEncoderNoCache);
    if(SUCCEEDED(hr))hr=encoder->CreateNewFrame(&frame,nullptr);
    if(SUCCEEDED(hr))hr=frame->Initialize(nullptr);
    if(SUCCEEDED(hr))hr=frame->SetSize(w,h);
    WICPixelFormatGUID format=GUID_WICPixelFormat32bppBGRA;
    if(SUCCEEDED(hr))hr=frame->SetPixelFormat(&format);
    if(SUCCEEDED(hr) && format!=GUID_WICPixelFormat32bppBGRA)hr=E_FAIL;
    const UINT stride=w*4u;
    if(SUCCEEDED(hr))hr=frame->WritePixels(h,stride,stride*h,bgra);
    if(SUCCEEDED(hr))hr=frame->Commit();
    if(SUCCEEDED(hr))hr=encoder->Commit();
    if(frame)frame->Release();
    if(encoder)encoder->Release();
    if(stream)stream->Release();
    if(factory)factory->Release();
    return hr;
}
}  // namespace crew::framepng
