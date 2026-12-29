#include "render_transfer11.h"
#include "render_coverage.h"
#include "scope_pip_gpu.h"
#include "scope_pip.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <array>
#include <cstring>
#include <new>
#include <utility>

namespace crew::scopepip {
namespace {

using Microsoft::WRL::ComPtr;
constexpr UINT kTargets = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;

// The lens: scope_pip.h LensSample() on the GPU. A pixel outside the circle is discarded (the scissor keeps the pass to
// the circle's square); inside, the lens view's own texture (it spans the lens's diameter) is sampled bilinearly.
// Alpha comes from the same sample: whatever the native target keeps there stays consistent.
constexpr char kShaders[] = R"hlsl(
cbuffer LensBlock : register(b0) {
    float2 Centre;
    float Radius;
    float Inset;
};

Texture2D<float4> LensView : register(t0);
SamplerState Linear : register(s0);

float4 Fullscreen(uint vertex : SV_VertexID) : SV_Position {
    float2 p = float2((vertex << 1) & 2, vertex & 2);
    return float4(p * 2.0 - 1.0, 0.0, 1.0);
}

float4 Lens(float4 position : SV_Position) : SV_Target0 {
    if (Inset > 0.0)
        return LensView.Load(int3(int2(position.xy), 0));
    float2 offset = position.xy - Centre;
    if (dot(offset, offset) > Radius * Radius)
        discard;
    return LensView.SampleLevel(Linear, 0.5 + offset / (2.0 * Radius), 0.0);
}
)hlsl";

struct LensBlock {
    float centre[2];
    float radius;
    float inset;
};
static_assert(sizeof(LensBlock) == 16, "a constant buffer is a multiple of 16 bytes");

using CompileFunction = HRESULT (WINAPI*)(LPCVOID, SIZE_T, LPCSTR,
    const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT,
    ID3DBlob**, ID3DBlob**);

bool SimpleTexture(const D3D11_TEXTURE2D_DESC& desc) noexcept {
    return desc.Width != 0 && desc.Height != 0 && desc.MipLevels == 1 &&
        desc.ArraySize == 1 && desc.SampleDesc.Count == 1 &&
        desc.SampleDesc.Quality == 0;
}

// Formats a world colour target can have that a Texture2D<float4> samples with a linear filter.
bool ColorFormat(DXGI_FORMAT format) noexcept {
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_UNORM:
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R11G11B10_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_UNORM:
    case DXGI_FORMAT_R32G32B32A32_FLOAT:
        return true;
    default:
        return false;
    }
}

bool FullViewport(ID3D11DeviceContext* context, UINT width, UINT height) noexcept {
    std::array<D3D11_VIEWPORT, D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE> views{};
    UINT count = static_cast<UINT>(views.size());
    context->RSGetViewports(&count, views.data());
    return count == 1 && views[0].TopLeftX == 0.0f && views[0].TopLeftY == 0.0f &&
        views[0].Width == static_cast<float>(width) &&
        views[0].Height == static_cast<float>(height);
}

struct ScopedContextState final {
    ID3D11DeviceContext1* context;
    ComPtr<ID3DDeviceContextState> previous;
    ScopedContextState(ID3D11DeviceContext1* value, ID3DDeviceContextState* state) noexcept
        : context(value) {
        context->SwapDeviceContextState(state, &previous);
    }
    ~ScopedContextState() noexcept {
        context->SwapDeviceContextState(previous.Get(), nullptr);
    }
    ScopedContextState(const ScopedContextState&) = delete;
    ScopedContextState& operator=(const ScopedContextState&) = delete;
};

// The bound colour target: RTV0 alone, a single-sample single-mip 2D texture of a samplable format, under one
// full-size viewport. False when not.
struct BoundColor {
    ComPtr<ID3D11RenderTargetView> view;
    ComPtr<ID3D11Texture2D> texture;
    D3D11_TEXTURE2D_DESC desc{};
    DXGI_FORMAT viewFormat = DXGI_FORMAT_UNKNOWN;
};
bool Bound(ID3D11DeviceContext* context, BoundColor* out) noexcept {
    std::array<ComPtr<ID3D11RenderTargetView>, kTargets> targets;
    std::array<ID3D11RenderTargetView*, kTargets> rawTargets{};
    ComPtr<ID3D11DepthStencilView> boundDepth;
    context->OMGetRenderTargets(kTargets, rawTargets.data(), &boundDepth);
    for (UINT i = 0; i < kTargets; ++i) targets[i].Attach(rawTargets[i]);
    if (!targets[0]) return false;
    for (UINT i = 1; i < kTargets; ++i) if (targets[i]) return false;
    D3D11_RENDER_TARGET_VIEW_DESC targetDesc{};
    targets[0]->GetDesc(&targetDesc);
    if (targetDesc.ViewDimension != D3D11_RTV_DIMENSION_TEXTURE2D ||
        targetDesc.Texture2D.MipSlice != 0 || !ColorFormat(targetDesc.Format)) return false;
    ComPtr<ID3D11Resource> resource;
    targets[0]->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(resource.As(&texture))) return false;
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    if (!SimpleTexture(desc) || !FullViewport(context, desc.Width, desc.Height)) return false;
    out->view = targets[0];
    out->texture = std::move(texture);
    out->desc = desc;
    out->viewFormat = targetDesc.Format;
    return true;
}

bool UsableScale(float y) noexcept { return y > 0.05f && y < 1.0e4f; }

} // namespace

struct LensCompositor::Impl final {
    HMODULE compilerModule = nullptr;
    CompileFunction compile = nullptr;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext1> context1;
    ComPtr<ID3DDeviceContextState> isolatedState;
    ComPtr<ID3D11VertexShader> fullscreenShader;
    ComPtr<ID3D11PixelShader> lensShader;
    ComPtr<ID3D11Buffer> lensBlock;
    ComPtr<ID3D11SamplerState> linearSampler;
    ComPtr<ID3D11BlendState> overwriteBlend;
    ComPtr<ID3D11DepthStencilState> noDepthState;
    ComPtr<ID3D11RasterizerState> scissorRasterizer;
    // The view the lens samples: of the lens view's own texture (docs/re/scope-pip-re.md §5.4: the engine creates its colour
    // targets with D3D11_BIND_SHADER_RESOURCE), through its RTV's format (a typeless target's typed view). Kept for that
    // texture: the same pointer, description and format next frame reuse it; another texture (a rebuilt target, a
    // resolution change) replaces it; Reset drops it. The view holds its texture, so the pointer cannot be reused while
    // it is cached.
    ComPtr<ID3D11Texture2D> viewTexture;
    ComPtr<ID3D11ShaderResourceView> lensResource;
    D3D11_TEXTURE2D_DESC viewDesc{};
    DXGI_FORMAT viewFormat = DXGI_FORMAT_UNKNOWN;
    LensSource source{};
    // This frame's held targets.
    ComPtr<ID3D11RenderTargetView> mainView;
    ComPtr<ID3D11Resource> mainTexture;
    UINT mainWidth = 0, mainHeight = 0;
    float mainYScale = 0.0f;
    ComPtr<ID3D11Texture2D> lensTexture;
    D3D11_TEXTURE2D_DESC lensDesc{};
    DXGI_FORMAT lensViewFormat = DXGI_FORMAT_UNKNOWN;
    float lensYScale = 0.0f;

    ~Impl() noexcept {
        if (compilerModule) FreeLibrary(compilerModule);
    }

    bool Compile(const char* entry, const char* profile, ComPtr<ID3DBlob>& blob) noexcept {
        ComPtr<ID3DBlob> errors;
        return SUCCEEDED(compile(kShaders, sizeof(kShaders) - 1, "scope_pip_gpu",
            nullptr, nullptr, entry, profile,
            D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_WARNINGS_ARE_ERRORS |
                D3DCOMPILE_OPTIMIZATION_LEVEL3,
            0, &blob, &errors));
    }

    bool Initialize(ID3D11DeviceContext* value) noexcept {
        if (!value || value->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return false;
        value->GetDevice(&device);
        if (!device || device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0 ||
            FAILED(device->GetDeviceRemovedReason()) ||
            FAILED(value->QueryInterface(IID_PPV_ARGS(&context1)))) return false;
        ComPtr<ID3D11Device1> device1;
        if (FAILED(device.As(&device1))) return false;
        const D3D_FEATURE_LEVEL level = device->GetFeatureLevel();
        const UINT flags = (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
            ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
        if (FAILED(device1->CreateDeviceContextState(flags, &level, 1,
            D3D11_SDK_VERSION, __uuidof(ID3D11Device1), nullptr, &isolatedState))) return false;

        compilerModule = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!compilerModule) return false;
        const FARPROC address = GetProcAddress(compilerModule, "D3DCompile");
        static_assert(sizeof(address) == sizeof(compile), "Windows function pointer size");
        std::memcpy(&compile, &address, sizeof(compile));
        if (!compile) return false;
        ComPtr<ID3DBlob> fullscreenCode, lensCode;
        if (!Compile("Fullscreen", "vs_5_0", fullscreenCode) || !Compile("Lens", "ps_5_0", lensCode)) return false;
        if (FAILED(device->CreateVertexShader(fullscreenCode->GetBufferPointer(),
                fullscreenCode->GetBufferSize(), nullptr, &fullscreenShader)) ||
            FAILED(device->CreatePixelShader(lensCode->GetBufferPointer(),
                lensCode->GetBufferSize(), nullptr, &lensShader))) return false;

        D3D11_BUFFER_DESC blockDesc{};
        blockDesc.ByteWidth = sizeof(LensBlock);
        blockDesc.Usage = D3D11_USAGE_DEFAULT;
        blockDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SAMPLER_DESC samplerDesc{};
        samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
        samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
        D3D11_BLEND_DESC blendDesc{};
        blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        D3D11_DEPTH_STENCIL_DESC depthDesc{};
        depthDesc.DepthEnable = FALSE;
        depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        depthDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
        D3D11_RASTERIZER_DESC rasterDesc{};
        rasterDesc.FillMode = D3D11_FILL_SOLID;
        rasterDesc.CullMode = D3D11_CULL_NONE;
        rasterDesc.DepthClipEnable = TRUE;
        rasterDesc.ScissorEnable = TRUE;
        return SUCCEEDED(device->CreateBuffer(&blockDesc, nullptr, &lensBlock)) &&
            SUCCEEDED(device->CreateSamplerState(&samplerDesc, &linearSampler)) &&
            SUCCEEDED(device->CreateBlendState(&blendDesc, &overwriteBlend)) &&
            SUCCEEDED(device->CreateDepthStencilState(&depthDesc, &noDepthState)) &&
            SUCCEEDED(device->CreateRasterizerState(&rasterDesc, &scissorRasterizer));
    }

    static bool SameDesc(const D3D11_TEXTURE2D_DESC& a, const D3D11_TEXTURE2D_DESC& b) noexcept {
        return a.Width == b.Width && a.Height == b.Height && a.MipLevels == b.MipLevels && a.ArraySize == b.ArraySize &&
            a.Format == b.Format && a.SampleDesc.Count == b.SampleDesc.Count &&
            a.SampleDesc.Quality == b.SampleDesc.Quality && a.Usage == b.Usage && a.BindFlags == b.BindFlags &&
            a.CPUAccessFlags == b.CPUAccessFlags && a.MiscFlags == b.MiscFlags;
    }

    // The held lens texture's view: the cached one when it is of this very texture, else a new one (the old dropped).
    bool PrepareView() noexcept {
        if (lensResource && viewTexture.Get() == lensTexture.Get() && SameDesc(viewDesc, lensDesc) &&
            viewFormat == lensViewFormat) return true;
        DropView();
        D3D11_SHADER_RESOURCE_VIEW_DESC resourceDesc{};
        resourceDesc.Format = lensViewFormat;
        resourceDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        resourceDesc.Texture2D.MipLevels = 1;
        ComPtr<ID3D11ShaderResourceView> next;
        const HRESULT hr = device->CreateShaderResourceView(lensTexture.Get(), &resourceDesc, &next);
        if (FAILED(hr)) {
            source.viewError = hr;   // infantryscope.cpp logs it once a mission
            return false;
        }
        source.viewError = 0;
        lensResource = std::move(next);
        viewTexture = lensTexture;
        viewDesc = lensDesc;
        viewFormat = lensViewFormat;
        ++source.views;
        return true;
    }

    void Draw(ID3D11DeviceContext* context, ID3D11RenderTargetView* target, const LensBlock& block,
              float w, float h, const D3D11_RECT& scissor) noexcept
    {
        // Isolate every pipeline binding (shader constants, predication, UAVs, stream output) behind the private
        // state; the native one comes back whole when `restore` goes.
        ScopedContextState restore(context1.Get(), isolatedState.Get());
        context->ClearState();
        crew::coverage::Host11(crew::coverage::HostStage::pip,context).UpdateSubresource(lensBlock.Get(), 0, nullptr, &block, 0, 0);
        context->OMSetRenderTargets(1, &target, nullptr);
        context->OMSetBlendState(overwriteBlend.Get(), nullptr, 0xFFFFFFFFu);
        context->OMSetDepthStencilState(noDepthState.Get(), 0);
        context->RSSetState(scissorRasterizer.Get());
        const D3D11_VIEWPORT viewport{0.0f, 0.0f, w, h, 0.0f, 1.0f};
        context->RSSetViewports(1, &viewport);
        context->RSSetScissorRects(1, &scissor);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(fullscreenShader.Get(), nullptr, 0);
        context->PSSetShader(lensShader.Get(), nullptr, 0);
        ID3D11Buffer* blocks[] = {lensBlock.Get()};
        context->PSSetConstantBuffers(0, 1, blocks);
        ID3D11SamplerState* samplers[] = {linearSampler.Get()};
        context->PSSetSamplers(0, 1, samplers);
        ID3D11ShaderResourceView* inputs[] = {lensResource.Get()};
        context->PSSetShaderResources(0, 1, inputs);
        context->Draw(3, 0);
        crew::coverage::Count(crew::coverage::Channel::scope_pip,crew::coverage::Op::Draw,crew::coverage::Path::Extra11);
        // No native resource stays referenced by the private state.
        context->ClearState();
    }

    void DropView() noexcept {
        lensResource.Reset();
        viewTexture.Reset();
        viewDesc = D3D11_TEXTURE2D_DESC{};
        viewFormat = DXGI_FORMAT_UNKNOWN;
    }

    void ReleaseMain() noexcept {
        mainView.Reset();
        mainTexture.Reset();
        mainWidth = mainHeight = 0;
        mainYScale = 0.0f;
    }

    void Release() noexcept {
        ReleaseMain();
        ReleaseLens();
    }

    void ReleaseLens() noexcept {
        lensTexture.Reset();
        lensDesc = D3D11_TEXTURE2D_DESC{};
        lensViewFormat = DXGI_FORMAT_UNKNOWN;
        lensYScale = 0.0f;
    }
};

LensCompositor::LensCompositor() noexcept = default;
LensCompositor::~LensCompositor() noexcept = default;

bool LensCompositor::Ready(ID3D11DeviceContext* context) noexcept {
    ComPtr<ID3D11Device> device;
    context->GetDevice(&device);
    if (impl_ && impl_->device.Get() == device.Get() && SUCCEEDED(impl_->device->GetDeviceRemovedReason())) return true;
    auto next = std::unique_ptr<Impl>(new (std::nothrow) Impl());
    if (!next || !next->Initialize(context)) {impl_.reset();return false;}
    impl_ = std::move(next);
    return true;
}

bool LensCompositor::CaptureMain(ID3D11DeviceContext* context, float yScale) noexcept {
    if (impl_) impl_->ReleaseMain();
    if (!context || !UsableScale(yScale) || !Ready(context)) return false;
    BoundColor bound;
    if (!Bound(context, &bound)) return false;
    impl_->mainView = std::move(bound.view);
    impl_->mainTexture = bound.texture;
    impl_->mainWidth = bound.desc.Width;
    impl_->mainHeight = bound.desc.Height;
    impl_->mainYScale = yScale;
    return true;
}

bool LensCompositor::CaptureLens(ID3D11DeviceContext* context, int side, float yScale) noexcept {
    if (impl_) impl_->ReleaseLens();
    if (!context || side <= 0 || !UsableScale(yScale) || !Ready(context)) return false;
    BoundColor bound;
    if (!Bound(context, &bound) || bound.desc.Width != static_cast<UINT>(side) ||
        bound.desc.Height != static_cast<UINT>(side) || !(bound.desc.BindFlags & D3D11_BIND_SHADER_RESOURCE)) return false;
    impl_->lensTexture = std::move(bound.texture);
    impl_->lensDesc = bound.desc;
    impl_->lensViewFormat = bound.viewFormat;
    impl_->lensYScale = yScale;
    return true;
}

bool LensCompositor::HoldsMain() const noexcept { return impl_ && impl_->mainView; }
bool LensCompositor::HoldsLens() const noexcept { return impl_ && impl_->lensTexture; }
void LensCompositor::Release() noexcept { if (impl_) impl_->Release(); }
bool LensCompositor::HoldsLensView() const noexcept { return impl_ && impl_->lensResource; }
LensSource LensCompositor::Source() const noexcept { return impl_ ? impl_->source : LensSource{}; }

bool LensCompositor::Composite(ID3D11DeviceContext* context, float* mainHeight, float* radius,
                               float* lensYScale) noexcept {
    if (!impl_) return false;
    // This call's reasons only (the caller logs them when it returns false).
    impl_->source.lensBoundAsTarget = false;
    impl_->source.viewError = 0;
    if (!context || !impl_->mainView || !impl_->lensTexture || !Ready(context) ||
        !impl_->mainView || !impl_->lensTexture) {
        if (impl_) impl_->Release();
        return false;
    }
    Impl& state = *impl_;
    struct Drop {
        Impl& state;
        ~Drop() { state.Release(); }
    } drop{state};
    const float w = static_cast<float>(state.mainWidth), h = static_cast<float>(state.mainHeight);
    const Lens lens = LensFor(w, h);
    if (!(LensPower(h, lens.r, state.mainYScale, state.lensYScale) >= kLeast)) return false;
    long left = 0, top = 0, right = 0, bottom = 0;
    Scissor(lens, w, h, &left, &top, &right, &bottom);
    if (right <= left || bottom <= top) return false;
    // The native output merger at the command: the lens view's texture must not be one of its render targets (it is
    // sampled while the main view's target is written). Defensive only: the engine gives each viewport its own targets
    // (§4.1, tests/scope_lens_native_audit.py §7) and binds the main view's at its lens command; this scan is not what
    // keeps the two apart, it turns a future engine change into a skipped frame and a log line instead of a read-write
    // hazard (D3D11 would unbind the view and the lens would sample nothing).
    {
        std::array<ID3D11RenderTargetView*, kTargets> raw{};
        context->OMGetRenderTargets(kTargets, raw.data(), nullptr);
        state.source.nativeTargets = 0;
        state.source.lensBoundAsTarget = false;
        for (ID3D11RenderTargetView* target : raw) {
            if (!target) continue;
            ++state.source.nativeTargets;
            ComPtr<ID3D11Resource> resource;
            target->GetResource(&resource);
            if (resource.Get() == state.lensTexture.Get()) state.source.lensBoundAsTarget = true;
            target->Release();
        }
    }
    LensSource& source = state.source;
    source.texture = state.lensTexture.Get();
    source.width = state.lensDesc.Width;
    source.height = state.lensDesc.Height;
    source.format = static_cast<unsigned>(state.lensDesc.Format);
    source.viewFormat = static_cast<unsigned>(state.lensViewFormat);
    source.bindFlags = state.lensDesc.BindFlags;
    source.mainTexture = state.mainTexture.Get();
    source.mainWidth = state.mainWidth;
    source.mainHeight = state.mainHeight;
    if (source.lensBoundAsTarget || state.mainTexture.Get() == state.lensTexture.Get() || !state.PrepareView()) return false;
    const LensBlock block{{lens.cx, lens.cy}, lens.r, 0.0f};
    state.Draw(context, state.mainView.Get(), block, w, h, {left, top, right, bottom});
    if (mainHeight) *mainHeight = h;
    if (radius) *radius = lens.r;
    if (lensYScale) *lensYScale = state.lensYScale;
    return true;
}

bool LensCompositor::RestoreInset(ID3D11DeviceContext* context, ID3D11Texture2D* back,
                                  ID3D11Texture2D* resolved, const int* rect) noexcept {
    if (!context || !back || !resolved || !rect || !Ready(context)) return false;
    D3D11_TEXTURE2D_DESC dst{}, src{};
    back->GetDesc(&dst);
    resolved->GetDesc(&src);
    if (dst.SampleDesc.Count <= 1 || !SimpleTexture(src) || !ColorFormat(src.Format) ||
        src.Width != dst.Width || src.Height != dst.Height || src.Format != dst.Format ||
        rect[0] < 0 || rect[1] < 0 || rect[2] <= 0 || rect[3] <= 0 ||
        rect[0] > static_cast<int>(dst.Width) - rect[2] ||
        rect[1] > static_cast<int>(dst.Height) - rect[3]) return false;
    Impl& state = *impl_;
    ComPtr<ID3D11RenderTargetView> target;
    if (FAILED(state.device->CreateRenderTargetView(back, nullptr, &target))) return false;
    state.lensTexture = resolved;
    state.lensDesc = src;
    state.lensViewFormat = src.Format;
    const bool ready = state.PrepareView();
    state.ReleaseLens();
    if (!ready) return false;
    const LensBlock block{{0.0f, 0.0f}, 1.0f, 1.0f};
    state.Draw(context, target.Get(), block, static_cast<float>(dst.Width), static_cast<float>(dst.Height),
               {rect[0], rect[1], rect[0] + rect[2], rect[1] + rect[3]});
    return true;
}

void LensCompositor::DiscardInset() noexcept {
    if (impl_) impl_->DropView();
}

void LensCompositor::Reset() noexcept {
    impl_.reset();
}

} // namespace crew::scopepip
