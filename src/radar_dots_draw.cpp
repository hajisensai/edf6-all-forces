#include "radar_dots_draw.h"
#include "radar_dots_shader.h"
#include "render_coverage.h"

namespace crew::radar {
bool Batch::Ready(ID3D11DeviceContext* context) noexcept {
    if(context_.Get()==context)return pipeline_!=draw::PipelineId::none;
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
void Batch::Draw(Frame frame,const Trig& trig,const float* positions,std::uint32_t count) noexcept {
    if(pipeline_==draw::PipelineId::none)return;
    UINT views=1;
    D3D11_VIEWPORT view{};
    context_->RSGetViewports(&views,&view);
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> state;
    context_->RSGetState(&state);
    D3D11_RASTERIZER_DESC raster{};
    if(state)state->GetDesc(&raster);
    frame.width=view.Width;
    frame.height=raster.MultisampleEnable ? -view.Height : view.Height;
    submit_.Begin({draw::Targets::bound,static_cast<std::uint8_t>(coverage::Channel::radar)});
    constexpr std::uint32_t most=draw::Submit11::kRingBytes/sizeof(Instance);
    while(count) {
        const std::uint32_t n=count<most ? count : most;
        draw::Packet packet{};
        void* out=submit_.Allocate(n*sizeof(Instance),alignof(Instance),packet.vertices[0]);
        if(!out)break;   // the device is lost
        Build(frame,trig,positions,n,static_cast<Instance*>(out));
        packet.pipeline=pipeline_;
        packet.count=12;
        packet.instances=n;
        submit_.Draw(&packet,1);
        positions+=4*n;
        count-=n;
    }
    submit_.End();
}
}  // namespace crew::radar
