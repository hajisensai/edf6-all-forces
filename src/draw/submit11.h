// The packets drawn on a native D3D11 immediate context (draw.h).
#pragma once
#include "draw.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <vector>

namespace crew::draw {
class Submit11 final : public Submitter {
public:
    static constexpr std::uint32_t kRingBytes=1u<<20;
    // False: a creation failed; the object then draws nothing.
    bool Open(ID3D11DeviceContext* context) noexcept;
    bool Owns(ID3D11DeviceContext* context) const noexcept { return context_.Get()==context; }
    void Close() noexcept;
    unsigned long long Drawn() const noexcept { return drawn_; }   // API draws issued so far

    PipelineId CreatePipeline(const PipelineDesc& desc) noexcept override;
    void* Allocate(std::uint32_t bytes,std::uint32_t align,Slice& out) noexcept override;
    void Begin(const PassTargets& targets) noexcept override;
    void Draw(const Packet* packets,std::size_t count) noexcept override;
    void End() noexcept override;
private:
    template<class T> using ComPtr=Microsoft::WRL::ComPtr<T>;
    struct Pipeline {
        ComPtr<ID3D11VertexShader> vertex;
        ComPtr<ID3D11PixelShader> pixel;
        ComPtr<ID3D11InputLayout> layout;
        D3D11_PRIMITIVE_TOPOLOGY topology;
        UINT stride[2];
    };
    // Exactly the state Draw writes. What is added to Draw is added here.
    struct Saved {
        ID3D11VertexShader* vertex;
        ID3D11PixelShader* pixel;
        ID3D11InputLayout* layout;
        D3D11_PRIMITIVE_TOPOLOGY topology;
        ID3D11Buffer* buffers[2];
        UINT strides[2],offsets[2];
    };
    void Unmap() noexcept;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11Buffer> ring_;
    std::vector<Pipeline> pipelines_;
    Saved saved_{};
    unsigned char* mapped_=nullptr;
    std::uint32_t cursor_=kRingBytes;   // full: the first map discards
    PipelineId bound_=PipelineId::none;
    bool open_=false,pending_=false;
    unsigned char channel_=0;
    unsigned long long drawn_=0;
};
}  // namespace crew::draw
