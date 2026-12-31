#include "submit11.h"
#include "../render_coverage.h"
#include <new>

namespace crew::draw {
namespace {
constexpr BufferId kRing{1};
constexpr DXGI_FORMAT kFormats[]={DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R32G32_FLOAT,DXGI_FORMAT_R32G32B32_FLOAT,
                                  DXGI_FORMAT_R32G32B32A32_FLOAT,DXGI_FORMAT_R8G8B8A8_UNORM};
constexpr D3D11_PRIMITIVE_TOPOLOGY kTopologies[]={D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST,D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP,
                                                  D3D11_PRIMITIVE_TOPOLOGY_LINELIST};
template<class T> void Drop(T*& object) noexcept { if(object){object->Release();object=nullptr;} }
}

bool Submit11::Open(ID3D11DeviceContext* context) noexcept {
    Close();
    if(!context)return false;
    context_=context;
    context->GetDevice(&device_);
    D3D11_BUFFER_DESC d{};
    d.ByteWidth=kRingBytes;d.Usage=D3D11_USAGE_DYNAMIC;
    d.BindFlags=D3D11_BIND_VERTEX_BUFFER;d.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
    if(FAILED(device_->CreateBuffer(&d,nullptr,&ring_))){Close();return false;}
    return true;
}
void Submit11::Close() noexcept {
    if(open_)End();
    pipelines_.clear();
    ring_.Reset();device_.Reset();context_.Reset();
    cursor_=kRingBytes;
}
PipelineId Submit11::CreatePipeline(const PipelineDesc& desc) noexcept {
    if(!device_ || desc.elementCount>kMostElements)return PipelineId::none;
    Pipeline p{};
    D3D11_INPUT_ELEMENT_DESC elements[kMostElements]{};
    for(std::uint32_t i=0;i<desc.elementCount;++i) {
        const Element& e=desc.elements[i];
        elements[i]={e.semantic,e.index,kFormats[unsigned(e.format)],e.slot,e.offset,
                     e.perInstance?D3D11_INPUT_PER_INSTANCE_DATA:D3D11_INPUT_PER_VERTEX_DATA,e.perInstance?1u:0u};
    }
    if(FAILED(device_->CreateVertexShader(desc.vertex.data,desc.vertex.size,nullptr,&p.vertex)) ||
       FAILED(device_->CreatePixelShader(desc.pixel.data,desc.pixel.size,nullptr,&p.pixel)) ||
       FAILED(device_->CreateInputLayout(elements,desc.elementCount,desc.vertex.data,desc.vertex.size,&p.layout)))
        return PipelineId::none;
    p.topology=kTopologies[unsigned(desc.topology)];
    p.stride[0]=desc.stride[0];p.stride[1]=desc.stride[1];
    try { pipelines_.push_back(p); } catch(const std::bad_alloc&) { return PipelineId::none; }
    return static_cast<PipelineId>(pipelines_.size());
}
void* Submit11::Allocate(std::uint32_t bytes,std::uint32_t align,Slice& out) noexcept {
    out={};
    if(!open_ || !bytes || bytes>kRingBytes)return nullptr;
    std::uint32_t at=(cursor_+align-1)/align*align;
    const bool wrap=at>kRingBytes || kRingBytes-at<bytes;
    if(wrap){
        if(pending_)return nullptr;   // a discard would drop memory no draw has read yet
        Unmap();at=0;
    }
    if(!mapped_) {
        D3D11_MAPPED_SUBRESOURCE m{};
        if(FAILED(context_->Map(ring_.Get(),0,wrap?D3D11_MAP_WRITE_DISCARD:D3D11_MAP_WRITE_NO_OVERWRITE,0,&m)))return nullptr;
        mapped_=static_cast<unsigned char*>(m.pData);
    }
    cursor_=at+bytes;
    pending_=true;
    out={kRing,at,bytes};
    return mapped_+at;
}
void Submit11::Unmap() noexcept {
    if(!mapped_)return;
    context_->Unmap(ring_.Get(),0);
    mapped_=nullptr;
}
void Submit11::Begin(const PassTargets& targets) noexcept {
    if(open_ || !ring_)return;
    Saved& s=saved_;
    context_->VSGetShader(&s.vertex,nullptr,nullptr);   // no shader here has class linkage
    context_->PSGetShader(&s.pixel,nullptr,nullptr);
    context_->IAGetInputLayout(&s.layout);
    context_->IAGetPrimitiveTopology(&s.topology);
    context_->IAGetVertexBuffers(0,2,s.buffers,s.strides,s.offsets);
    bound_=PipelineId::none;
    channel_=targets.channel;
    open_=true;
}
void Submit11::Draw(const Packet* packets,std::size_t count) noexcept {
    if(!open_)return;
    Unmap();
    pending_=false;
    for(std::size_t i=0;i<count;++i) {
        const Packet& k=packets[i];
        if(k.pipeline==PipelineId::none || unsigned(k.pipeline)>pipelines_.size())continue;
        const Pipeline& p=pipelines_[unsigned(k.pipeline)-1];
        if(bound_!=k.pipeline) {
            context_->VSSetShader(p.vertex.Get(),nullptr,0);
            context_->PSSetShader(p.pixel.Get(),nullptr,0);
            context_->IASetInputLayout(p.layout.Get());
            context_->IASetPrimitiveTopology(p.topology);
            bound_=k.pipeline;
        }
        ID3D11Buffer* buffers[2]{};
        UINT offsets[2]{};
        for(unsigned v=0;v<2;++v)if(k.vertices[v].buffer==kRing){buffers[v]=ring_.Get();offsets[v]=k.vertices[v].offset;}
        context_->IASetVertexBuffers(0,2,buffers,p.stride,offsets);
        context_->DrawInstanced(k.count,k.instances,k.first,k.firstInstance);
        coverage::Count(static_cast<coverage::Channel>(channel_),coverage::Op::DrawInstanced,coverage::Path::Extra11);
        ++drawn_;
    }
}
void Submit11::End() noexcept {
    if(!open_)return;
    Unmap();
    pending_=false;
    Saved& s=saved_;
    context_->VSSetShader(s.vertex,nullptr,0);
    context_->PSSetShader(s.pixel,nullptr,0);
    context_->IASetInputLayout(s.layout);
    context_->IASetPrimitiveTopology(s.topology);
    context_->IASetVertexBuffers(0,2,s.buffers,s.strides,s.offsets);
    Drop(s.vertex);Drop(s.pixel);Drop(s.layout);Drop(s.buffers[0]);Drop(s.buffers[1]);
    open_=false;
}
}  // namespace crew::draw
