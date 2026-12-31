// Draw packets: what a rewritten draw loop hands to the renderer. No D3D type
// appears here, so the same producer can feed a D3D11 context or a recorded
// stream. Only what the radar needs exists; later producers add members, they
// do not change the meaning of the present ones.
#pragma once
#include <cstddef>
#include <cstdint>

namespace crew::draw {
// Zero is "none": the draw keeps what the stock renderer has bound.
enum class BufferId : std::uint32_t { none };
enum class PipelineId : std::uint32_t { none };
enum class BindingId : std::uint32_t { none };

struct Slice { BufferId buffer; std::uint32_t offset,bytes; };

enum class Format : std::uint8_t { float1,float2,float3,float4,unorm8x4 };
enum class Topology : std::uint8_t { triangles,strip,lines };
struct Element {
    const char* semantic;
    std::uint8_t index,slot,offset;
    Format format;
    bool perInstance;
};
struct Bytecode { const void* data; std::size_t size; };
constexpr unsigned kMostElements=16;
// Blend, depth, raster and targets are the ones bound at Begin.
struct PipelineDesc {
    Bytecode vertex,pixel;
    Element elements[kMostElements];
    std::uint32_t elementCount;
    std::uint32_t stride[2];
    Topology topology;
};
struct Packet {
    PipelineId pipeline;
    BindingId bindings;      // none: textures and samplers as bound
    Slice vertices[2],indices;
    Slice view,object;       // none: constants as bound
    std::uint32_t count,first,instances,firstInstance;
    std::int32_t base;
};
enum class Targets : std::uint8_t { bound };
struct PassTargets {
    Targets kind;
    std::uint8_t channel;    // render_coverage.h Channel the pass's draws are credited to
};

// One thread at a time, the one that owns the context behind it. Begin..End
// must not enclose stock draws: End is what makes the stock renderer's record
// of its bindings true again.
class Submitter {
public:
    virtual ~Submitter()=default;
    virtual PipelineId CreatePipeline(const PipelineDesc& desc) noexcept=0;   // none: failed
    // Memory for this pass's data, valid until the next Draw or End. Null: larger than the ring, the device is lost, or
    // it does not fit beside what was allocated since the last Draw (draw that first, then ask again).
    virtual void* Allocate(std::uint32_t bytes,std::uint32_t align,Slice& out) noexcept=0;
    virtual void Begin(const PassTargets& targets) noexcept=0;
    virtual void Draw(const Packet* packets,std::size_t count) noexcept=0;
    virtual void End() noexcept=0;
};
}  // namespace crew::draw
