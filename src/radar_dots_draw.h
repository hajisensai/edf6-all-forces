// The radar's dots of one colour drawn on a D3D11 context, over the state one
// stock dot of the same colour has just left bound.
#pragma once
#include "draw/submit11.h"
#include "radar_dots.h"

namespace crew::radar {
class Batch {
public:
    // Its objects made for this context, once: a failure is remembered for the context, not tried again.
    bool Ready(ID3D11DeviceContext* context) noexcept;
    // frame.width and frame.height are read from the context here; the caller leaves them zero.
    void Draw(Frame frame,const Trig& trig,const float* positions,std::uint32_t count) noexcept;
    unsigned long long Drawn() const noexcept { return submit_.Drawn(); }
private:
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    draw::Submit11 submit_;
    draw::PipelineId pipeline_=draw::PipelineId::none;
};
}  // namespace crew::radar
