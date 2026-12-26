#pragma once

#include <cstdint>
#include <memory>
#include "surface_heat.h"

struct ID3D11DeviceContext;

namespace crew::thermal {

struct HeatView { float view[16]{},proj[16]{}; heatfield::Sources sources{}; };
enum class Polarity { whiteHot, blackHot };

// A soldier's night vision (thermal.h NightVision): the world colour's luminance amplified (gain, a soft knee that
// keeps the bright end from clipping), a green phosphor tint, frame-varying grain and a vignette round the viewport.
struct NightLook {
    float gain = 6.0f;      // the amplification of the dark scene (InfantryNightVisionGain)
    float seed = 0.0f;      // the grain's frame (any value; a new one every frame makes it move)
    float grain = 0.05f;    // the grain's amplitude, in output brightness
    float vignette = 0.35f; // the darkening at the viewport's corners (0 none)
};

// Render-thread only. The caller identifies opaque heat-source draws; this module never
// changes the native IA/VS/HS/DS/GS transforms, reads pixels on the CPU, or hooks COM.
// Capture and Composite submit extra draws. Their call sites must be outside
// native occlusion/pipeline-statistics query intervals whose results matter;
// D3D11 exposes neither discovery nor suspension of an active query interval.
class Renderer final {
public:
    Renderer() noexcept;
    ~Renderer() noexcept;
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    Renderer(Renderer&&) = delete;
    Renderer& operator=(Renderer&&) = delete;

    // Each call starts a new view and invalidates every older mask, even if the
    // token is reused. No native target needs to be bound yet. Only immediate
    // D3D11.1 contexts at feature level 11.0+ are supported.
    bool BeginView(ID3D11DeviceContext* context, std::uint64_t frameToken) noexcept;

    // Observe the active scene DSV without replaying geometry. The first valid
    // observation creates/clears this view's private mask. Call for ordinary
    // opaque meshes too so a view without enemies still receives grayscale.
    // After one authoritative observation this is a no-op. The draw hook
    // independently checks its actual depth, viewport and context.
    // A missing/unsupported DSV returns false without changing native resources.
    bool ObserveSurface(ID3D11DeviceContext* context) noexcept;

    // Call immediately BEFORE the enemy's native opaque DrawIndexed, while its
    // native transforms, viewport, render targets and DSV are still bound. MRTs
    // are supported. A replay preserves the native depth comparison and writes
    // only the private heat mask; MIN/MAX blending retains its nearest fragment.
    // Requires a single in-bounds viewport, RTV0, no SO targets and depth testing;
    // conditional stencil tests that also mutate stencil are unsupported.
    // Mixing LESS and GREATER depth conventions within one view is unsupported.
    // Unsupported draws invalidate the view so Composite preserves the image.
    bool CaptureIndexed(ID3D11DeviceContext* context, unsigned count,
                        unsigned first, int base, unsigned band=3) noexcept;

    // Call after scene rendering and before the HUD, with exactly one color RTV.
    // It may differ from the capture MRT. Its dimensions must match scene depth,
    // and its viewport must be the one used for the capture.
    // The original DSV need not remain bound. A view is consumed only once, and
    // a view with no successfully observed surface preserves the image. An
    // observed view with no enemy captures still receives grayscale.
    bool Composite(ID3D11DeviceContext* context, Polarity polarity,const HeatView* heat=nullptr) noexcept;
    const char* FailureStage() const noexcept { return failureStage_; }

    // Night vision on the bound world colour (one RTV, no other target; any viewport: a split screen's half or the scope
    // lens's own view), before the post stage and the HUD. It needs no BeginView, observation or capture and leaves the
    // thermal view state alone. Only the viewport's pixels are copied and rewritten; alpha is kept. False: the surface
    // is not one it draws on (the image untouched), or the device would not give its resources (then refused until
    // Reset, so a failing device is not rebuilt every frame).
    bool NightVision(ID3D11DeviceContext* context, const NightLook& look) noexcept;

    // End the current view without touching any resource (a view drawn optically).
    void Invalidate() noexcept;

    // Release device resources and invalidate the current view (resize/device loss).
    void Reset() noexcept;

private:
    struct Impl;
    bool Ready(ID3D11DeviceContext* context) noexcept;
    std::unique_ptr<Impl> impl_;
    bool refused_ = false;
    const char* failureStage_ = "begin";
};

} // namespace crew::thermal
