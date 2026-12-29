#pragma once
#include "gpufx_shared12.h"
#include <memory>

namespace crew::leaf12 {
enum class Kind : unsigned {billboard,leaf};
struct Program {UINT rva,size,hash;};
inline constexpr Program programs[]={{0x178EDB0,0xD7C,0x033E25E5},{0x178D070,0x1D38,0xFFE63A93}};
inline constexpr UINT sites[]={0x16B1D0,0x16B6D5};
inline constexpr UINT tile=D3D11_2_TILED_RESOURCE_TILE_SIZE_IN_BYTES;
inline constexpr UINT side=128,limit=128*tile;
static_assert(side*side*4==tile);
bool Matches(const void* data,Program program) noexcept;
struct Span {
    UINT src=0,dst=0,bytes=0,stride=0;
    UINT Count() const noexcept {return stride?bytes/stride:0;}
};
struct Plan {
    Kind kind=Kind::billboard;
    Span srv[5]{},output{};
    UINT used=0;
    UINT Tiles() const noexcept {return (used+tile-1)/tile;}
    bool Add(UINT slot,UINT stride,UINT first,UINT elements,UINT width) noexcept;
    bool Finish(UINT first,UINT elements,UINT width,UINT groups) noexcept;
};
struct Command {
    Kind kind=Kind::billboard;
    const void* code=nullptr;
    ID3D11ComputeShader* shader=nullptr;
    ID3D11Buffer* cb=nullptr;
    ID3D11UnorderedAccessView* target=nullptr;
    unsigned char constants[32]{};
    UINT x=0,y=0,z=0;
    bool (*allowed)(UINT64) noexcept=nullptr;
    UINT64 session=0;
    bool Current() const noexcept {return !allowed || allowed(session);}
};
struct Stats {
    bool original=false,executed=false,committed=false,approved=false,reused=false;
    UINT elements=0,vertices=0,bytes=0,tiles=0,copies11=0,copies12=0;
    UINT64 compared=0,different=0,changed=0;
    UINT first=0,reference=0,candidate=0;
    const char* failure=nullptr;
    HRESULT hr=S_OK;
    bool Exact() const noexcept {
        return executed && original && vertices && compared==UINT64(vertices)*80 &&
               changed && !different && !failure;
    }
};
class Renderer {
public:
    Renderer() noexcept;
    ~Renderer() noexcept;
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;
    bool Run(ID3D11DeviceContext* dc,const Command& cmd,Stats& s) noexcept;
    bool TryRetire(ID3D11DeviceContext* context) noexcept;
    void Reset() noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> state_;
};
}
namespace crew {
bool InstallNativeLeaf12(bool enabled) noexcept;
void SetNativeLeaf12Offline(bool offline) noexcept;
void ResetNativeLeaf12() noexcept;
}
