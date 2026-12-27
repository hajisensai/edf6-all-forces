#pragma once
#include "gpufx_field_color12.h"
#include <memory>
namespace crew::fieldcolor {
struct Stats {
    const char* reason=nullptr;
    HRESULT status=S_OK;
    UINT indices=0,program=0,transferBytes=0,differentMask=0;
    UINT64 compared=0,differentBytes=0,coverage=0;
    bool original=false;
};
// Run uses exactly the current draw's inputs. A refusal leaves the
// immediate context and all seven destination textures untouched.
class Renderer final {
    struct State;
    std::unique_ptr<State> state_;
public:
    Renderer() noexcept;
    ~Renderer() noexcept;
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;
    bool Run(ID3D11DeviceContext*,UINT count,Stats&,bool verify=false) noexcept;
    void Reset() noexcept;
};
// Return true only when the original D3D11 draw has already run. The
// diagnostic always renders its comparison into private destinations.
bool OriginalCompared(ID3D11DeviceContext*,UINT count) noexcept;
}
