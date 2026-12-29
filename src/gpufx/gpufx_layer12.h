#pragma once
#include "gpufx_shared12.h"
#include <cstdint>
#include <memory>

namespace crew::layer12 {
enum class Role : unsigned {alpha,history};
struct Location {unsigned rva,size,hash;};
inline constexpr Location programs[]={{0x1FE4ED0,0x384,0x947DA781},{0x1FE4230,0x318,0x4C77E12F}};
bool Matches(const void* data,const Location& expected) noexcept;

struct Command {
    Role role=Role::alpha;
    const void* program=nullptr; // fixed DXBC in the caller's verified EDF.dll
    ID3D11ComputeShader* shader=nullptr;
    ID3D11ShaderResourceView* source=nullptr;
    ID3D11UnorderedAccessView* target=nullptr;
    UINT x=0,y=0,z=0;
    bool (*allowed)(UINT64) noexcept=nullptr;
    UINT64 session=0;
    bool Current() const noexcept {return !allowed || allowed(session);}
    constexpr bool Covers(UINT w,UINT h) const noexcept {
        return unsigned(role)<2 && w && h && w<=16384 && h<=16384 &&
               x==(w+15)/16 && y==(h+15)/16 && z==1;
    }
};
struct Stats {
    UINT w=0,h=0;
    bool sourceDirect=false,priorDirect=false,reused=false;
    bool issued=false,original=false,committed=false,approved=false;
    unsigned copies11=0,copies12=0;
    std::uint64_t compared=0,changed=0,different=0;
    const char* failure=nullptr;
    HRESULT hr=S_OK;
    constexpr bool Exact() const noexcept {
        return w && h && original && compared==std::uint64_t(w)*h*8 && changed && !different && !failure;
    }
};
class Renderer final {
public:
    Renderer() noexcept;
    ~Renderer() noexcept;
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;
    // true means exactly one operation reached the host: a stock proof
    // or a previously approved native result. false leaves it untouched.
    bool Run(ID3D11DeviceContext* dc,const Command& command,Stats& stats) noexcept;
    bool TryRetire(ID3D11DeviceContext* context) noexcept;
    void Reset() noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> state_;
};
}

namespace crew {
bool InstallNativeLayer12(bool enabled) noexcept;
void SetNativeLayer12Offline(bool offline) noexcept; // simulation thread
void ResetNativeLayer12() noexcept;                 // render thread
}
