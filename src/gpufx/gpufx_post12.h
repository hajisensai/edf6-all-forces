// The original full and simple post command, after the render ring has
// handed the executing thread its own parameters. No game assets are baked.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>

struct ID3D11DeviceContext;
struct ID3D11SamplerState;
struct ID3D11ShaderResourceView;
struct ID3D11Texture2D;
struct ID3D11UnorderedAccessView;

namespace crew::post12 {

enum class Kernel : unsigned { reduce,halve,highPass,blur,adapt,plain,crop,combine,count };
enum class Image : unsigned { scene,a,b,bloom0,bloom1,exposure,result,none };
constexpr unsigned kKernels=unsigned(Kernel::count),kImages=unsigned(Image::none),kMaxSteps=18;

// Steam 17055427. Initializers at 0x1175250 and the renderer's
// 0x11614D0 calls. The data stay in the user's loaded EDF.dll.
struct Location {unsigned rva,length,signature;};
inline constexpr Location locations[kKernels]={
    {0x1FE0880,0x5C8,0x7B207984},{0x1FE0E50,0x7E0,0x486E7488},
    {0x1FE1630,0x6F0,0xB1DE5F04},{0x1FE1D20,0x1988,0xDC180686},
    {0x1FE36B0,0x628,0xE5135085},{0x1FE4230,0x318,0x4C77E12F},
    {0x1FE4550,0x588,0x51C7CC10},{0x1FD6D30,0x7A0,0x27CBFC79}
};
struct Programs {
    const unsigned char* bytes[kKernels]{};
    bool Valid() const noexcept;
};
struct Bloom {float border,fade,maximum,brightness;};
struct Settings {
    Bloom bloom[2]{};
    float maximum=0;
    float tone[4]{};
};
struct Step {
    Kernel kernel=Kernel::plain;
    Image src[4]{Image::none,Image::none,Image::none,Image::none};
    Image dst=Image::none;
    unsigned x=0,y=0;
    alignas(16) unsigned char b2[256]{};
};
struct Plan {
    Step steps[kMaxSteps];
    unsigned count=0;
    bool Build(unsigned width,unsigned height,unsigned scratchWidth,unsigned scratchHeight,
               const Settings* settings) noexcept;
};

struct Frame {
    ID3D11ShaderResourceView* scene=nullptr;
    ID3D11UnorderedAccessView* result=nullptr;
    // Null settings select the unfiltered 0x1175A50 path.
    const Settings* settings=nullptr;
    ID3D11ShaderResourceView* exposureIn=nullptr;
    ID3D11UnorderedAccessView* exposureOut=nullptr;
    ID3D11SamplerState* sampler=nullptr;
    unsigned scratchWidth=0,scratchHeight=0;
    ID3D11Texture2D* scratch[4]{};
    bool useShared=false;
};
// Offer an NT-shared host texture after the ordinary game factory has
// created its views. The imported object follows the original COM lifetime.
bool AttachShared(ID3D11Texture2D* texture) noexcept;
struct Stats {
    const char* failure=nullptr;
    long error=0;
    unsigned dispatches=0;
    unsigned directInputs=0,directOutputs=0,directScratch=0;
    unsigned char finalConstants[64]{}; // b2 left bound by 0x1131660
};
class Renderer final {
public:
    Renderer() noexcept;
    ~Renderer() noexcept;
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;
    // Unsupported layouts, unavailable resources and a full ring return
    // before submission. The caller can execute the original command.
    bool Run(ID3D11DeviceContext* context,const Programs& code,const Frame& frame,Stats& stats) noexcept;
    void Reset() noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> state_;
};
} // namespace crew::post12

namespace crew {
bool InstallNativePost12(bool enabled,bool share=false) noexcept;
void ResetNativePost12() noexcept; // render thread, when retiring the mission
}
