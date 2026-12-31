#include "radar_dots_draw.h"
#include "radar_dots_shader.h"
#include "render_coverage.h"
#include <cmath>

namespace crew::radar {
namespace {
// The shader draws a height line as two triangles on the pixels the aliased
// line rule lights. MultisampleEnable's wide lines cannot be matched: a GPU does
// not light the same samples for them twice. Triangles, unlike lines, are
// culled, biased and hollow.
bool SameLines(const D3D11_RASTERIZER_DESC& r) noexcept {
    const D3D11_CULL_MODE clockwise=r.FrontCounterClockwise ? D3D11_CULL_BACK : D3D11_CULL_FRONT;
    return !r.MultisampleEnable && !r.AntialiasedLineEnable && r.FillMode==D3D11_FILL_SOLID && r.CullMode!=clockwise &&
           r.DepthBias==0 && r.SlopeScaledDepthBias==0.0f;
}
}
bool Batch::Ready(ID3D11DeviceContext* context) noexcept {
    if(context && context_.Get()==context)return pipeline_!=draw::PipelineId::none;
    // The engine also records on deferred contexts: not a new device, and no reason to drop what this one has.
    if(!context || context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
    context_=context;
    pipeline_=draw::PipelineId::none;
    dxbc::Code vertex,pixel;
    if(!submit_.Open(context) || !Shaders(vertex,pixel))return false;
    draw::PipelineDesc d{};
    d.vertex={vertex->GetBufferPointer(),vertex->GetBufferSize()};
    d.pixel={pixel->GetBufferPointer(),pixel->GetBufferSize()};
    for(std::uint8_t i=0;i<3;++i)d.elements[i]={"ROW",i,0,std::uint8_t(i*16),draw::Format::float4,true};
    d.elements[3]={"EXTRA",0,0,48,draw::Format::float4,true};
    d.elementCount=4;
    d.stride[0]=sizeof(Instance);
    d.topology=draw::Topology::triangles;
    pipeline_=submit_.CreatePipeline(d);
    return pipeline_!=draw::PipelineId::none;
}
std::uint32_t Batch::Draw(Frame frame,const Trig& trig,const float* positions,std::uint32_t count) noexcept {
    if(pipeline_==draw::PipelineId::none)return 0;
    UINT views=1;
    D3D11_VIEWPORT view{};
    context_->RSGetViewports(&views,&view);
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> state;
    context_->RSGetState(&state);
    if(!views || !state)return 0;
    D3D11_RASTERIZER_DESC raster{};
    state->GetDesc(&raster);
    // The shader finds a line's pixels from the viewport's own corner, so that corner is on a pixel's.
    if(!SameLines(raster) || view.TopLeftX!=std::floor(view.TopLeftX) || view.TopLeftY!=std::floor(view.TopLeftY))return 0;
    frame.width=view.Width;
    frame.height=view.Height;
    submit_.Begin({draw::Targets::bound,static_cast<std::uint8_t>(coverage::Channel::radar)});
    constexpr std::uint32_t most=draw::Submit11::kRingBytes/sizeof(Instance);
    std::uint32_t done=0;
    while(done<count) {
        const std::uint32_t n=count-done<most ? count-done : most;
        draw::Packet packet{};
        void* out=submit_.Allocate(n*sizeof(Instance),alignof(Instance),packet.vertices[0]);
        if(!out)break;
        Build(frame,trig,positions,n,static_cast<Instance*>(out));
        packet.pipeline=pipeline_;
        packet.count=12;
        packet.instances=n;
        submit_.Draw(&packet,1);
        positions+=4*n;
        done+=n;
    }
    submit_.End();
    return done;
}
}  // namespace crew::radar
