// GPU particle effects (src/gpufx): the particle simulation's Direct3D 11 half (gpufx_compute.cpp). Render thread only,
// owned by the Renderer (gpufx_gpu.cpp), which runs it inside its isolated context state: every compute shader and UAV
// is bound there and unbound before the state is swapped back (nothing of it reaches the native pipeline).
//
// Per frame (Simulate): the slots emptied (a pool's Clear) or moved with the local origin (CsShift), the game thread's records written (CsSpawn), every slot up
// to the high-water mark stepped to the frame's clock under the frame's moving air (CsSimulate: gpufx_gpusim.h
// StepParticle). Per view (Prepare): each live slot's instance and screen cover (CsCull, the covers counted into a log
// histogram), the fill budget's cap (CsCap), the thinning, the alpha raise and the depth key (MakeKey), a bitonic sort
// of the keys back to front (CsSortLocal / CsSortGlobal / CsSortMerge) and the sorted instances gathered with the
// indirect draw's arguments (CsGather): the Renderer draws them with its own VS / PsOurs (DrawInstancedIndirect).
#pragma once
#include "gpufx_disturb.h"
#include "gpufx_compute12.h"
#include "../embedded_dxbc.h"
#include "../wind_runtime.h"
#include "gpufx_gpusim.h"
#include "gpufx_wind_texture.h"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <vector>

namespace crew::gpufx {

class ComputeSim final {
public:
    using CompileFn=pD3DCompile;
    // Shaders and buffers on `device` (feature level 11_0: cs_5_0). False: Failure() says why (no GPU particles).
    // Built once a device: a call with another device rebuilds on it (the first Simulate then empties every slot).
    bool Init(ID3D11Device* device,CompileFn compile,compute12::Mode requested=compute12::Mode::Off) noexcept;
    const compute12::Stats& Status12() const noexcept {
        static const compute12::Stats off{};
        return native_?native_->Status():off;
    }
#ifndef EDF6VehicleCrew_EXPORTS
    bool OrderedDivergenceForTest() const noexcept {return previous_&&!previous_->divergence.empty();}
    void CorruptNextComparisonForTest(unsigned offset=73) noexcept {if(native_)native_->CorruptNextComparisonForTest(offset);}
    bool ReadControlForTest(ID3D11DeviceContext* dc,std::vector<unsigned char>& out) noexcept {
        return ReadBuffer(dc,controlCell_.Get(),16,out);
    }
    // Only the persistent Air and requested Transport cell are exported
    // after approval. All four buffers participate in each full proof.
    bool ReadFlowForTest(ID3D11DeviceContext* dc,unsigned index,unsigned domains,std::vector<unsigned char>& out) noexcept {
        return index<4 && domains>=1 && domains<=2 &&
            ReadBuffer(dc,flowBuffers_[index].Get(),compute12::kCells*domains*(index<2?16u:8u),out);
    }
#endif
    bool Ready() const noexcept { return ready_; }
    const char* Failure() const noexcept { return failure_; }
    void Reset() noexcept;
    // Call inside the isolated state; leaves no compute binding behind. True: the frame wholly applied (its records
    // written, the slots stepped to f.now), the caller drops its records; false (not ready, an upload refused): nothing
    // stepped and the clock unchanged, the caller keeps the records for the next call (applying them again is safe).
    bool Simulate(ID3D11DeviceContext* c,const SimFrame& f) noexcept;
    // This view's sorted instances (false: none live). `budget` the fill budget in screens (<= 0: none).
    bool Prepare(ID3D11DeviceContext* c,const float view[16],const float proj[16],bool lookNegZ,float budget) noexcept;
    ID3D11ShaderResourceView* Instances() const noexcept { return outSrv_.Get(); }
    ID3D11Buffer* Args() const noexcept { return args_.Get(); }
    const AirReading& Reading() const noexcept {return lastAir_;}
    std::uint64_t GridUploads() const noexcept {return gridUploads_;}
    int HighWater() const noexcept { return highWater_; }
    float Clock() const noexcept { return now_; }
    // Tests and probes: the slots and the last Prepare's drawn instances read back (a stall: never in the frame).
    bool ReadParticles(ID3D11DeviceContext* c,std::vector<GpuParticle>& out) noexcept;
    bool ReadDrawn(ID3D11DeviceContext* c,std::vector<Instance>& out) noexcept;

private:
    template<class T> using ComPtr=Microsoft::WRL::ComPtr<T>;
    bool Make(ID3D11Device* device,CompileFn compile) noexcept;
    // The INI may be reloaded after the first simulation or between
    // views on the same device. Keep only immutable code and the two
    // CPU inputs that are not supplied on every simulation/view.
    struct PreviousInputs {
        // Compiler DLLs can be released by the caller immediately
        // after Init. Never keep an ID3DBlob or a compiler entry point.
#ifdef EDF6_EMBED_DXBC
        dxbc::Code code[compute12::kKernels]{}; // immutable baked spans
#else
        std::vector<unsigned char> code[compute12::kKernels];
#endif
        std::vector<unsigned char> divergence;
        GpuDesc descriptions[kDescs]{};
        unsigned initialized=0;
        compute12::BoundaryConstants boundary{};
    };
    std::unique_ptr<PreviousInputs> previous_;
    compute12::Mode selected_=compute12::Mode::Off;
    void Select(compute12::Mode requested) noexcept;
    compute12::Solver* Compute12(ID3D11DeviceContext* dc,bool clear) noexcept;
    // Device recreation is a full Init, never an implicit switch
    // through a stale context passed to one isolated call.
    bool Owns(ID3D11DeviceContext* c) const noexcept;
    std::unique_ptr<compute12::Solver> native_;
    bool ReadBuffer(ID3D11DeviceContext* c,ID3D11Buffer* b,unsigned bytes,std::vector<unsigned char>& out) noexcept;
    void Unbind(ID3D11DeviceContext* c) noexcept;
    ComPtr<ID3D11Device> device_,triedOn_;   // triedOn_: the device Init last tried (held: its address not reused)
    ComPtr<ID3D11ComputeShader> clear_,shift_,spawn_,simulate_,cull_,cap_,sortLocal_,sortGlobal_,sortMerge_,gather_;
    ComPtr<ID3D11Buffer> particles_,inst_,cover_,keysBuf_,out_,hist_,misc_,args_,records_,descs_,disturbers_;
    ComPtr<ID3D11Buffer> simCb_,viewCb_,sortCb_;
    ComPtr<ID3D11UnorderedAccessView> particlesUav_,instUav_,coverUav_,keysUav_,outUav_,histUav_,miscUav_,argsUav_;
    ComPtr<ID3D11ShaderResourceView> outSrv_,recordsSrv_,descsSrv_,disturbersSrv_;
    ComPtr<ID3D11ComputeShader> advect_,diverge_,jacobi_,project_;
    // One trilinear sample for the ground and one for the velocity/heat.
    // Alternate textures on publication, never overwrite the last frame's.
    struct Volume {
        ComPtr<ID3D11Texture3D> texture;
        ComPtr<ID3D11ShaderResourceView> view;
        unsigned nx=0,nz=0;
    };
    struct WindField {
        Volume volumes[2];
        std::weak_ptr<const windflow::Grid> uploaded;
        std::uint64_t serial=0;
        unsigned active=0;
        ID3D11ShaderResourceView* View() const noexcept {return volumes[active].view.Get();}
    };
    WindField fields_[1+windflow::kWindRegions];
    std::shared_ptr<windtexture::Binding> publishedGrid_;
    ComPtr<ID3D11SamplerState> gridSampler_;
    std::uint64_t gridUploads_=0;
    bool EnsureGridSampler() noexcept;
    bool FillGrid(ID3D11DeviceContext* context,const std::shared_ptr<const windflow::Grid>& grid,WindField& field) noexcept;
    ComPtr<ID3D11Buffer> flowBuffers_[4];
    ComPtr<ID3D11UnorderedAccessView> flow_[4];
    float flowOrigin_[2][3]{},flowAt_=0,flowUntil_=0;
    unsigned domains_=0;
    ComPtr<ID3D11Buffer> walls_,openings_,controlCell_;
    ComPtr<ID3D11ShaderResourceView> openingsSrv_;
    // Ranges refer to the current frame's immutable jet array by index.
    // Keep only integer spans between bucketing and the contiguous upload.
    struct WindowRun {std::uint32_t first,count;};
    struct WindowTile {std::vector<WindowRun> runs;std::uint32_t size=0;};
    WindowTile bins_[2][128];
    static bool BinWindows(WindowTile (&bins)[128],const windflow::Ventilation& vents,const float* origin,UINT* accepted);
    UINT openingCapacity_=0;
    struct Observation {
        std::shared_ptr<const windflow::WindowProbe> target;
        UINT primary=0,unique=0,references=0;
        bool control=false,clean=true;
    };
    std::uint64_t probeSerial_=0;
    bool controlNext_=false;
    struct Readback {ComPtr<ID3D11Buffer> staging;AirReading reading;Observation test;bool extended=false;};
    Readback ears_[4];
    AirReading lastAir_;
    void ReadWind(ID3D11DeviceContext* c,bool stepped,const Observation& test) noexcept;

    bool flowLive_=false;
    unsigned descVersion_=~0u;
    float now_=0.0f;
    Advection sky_{};
    float moved_[3]{};   // SimFrame::moved as far as the slots have followed it
    int highWater_=0,sortN_=0;
    bool ready_=false,tried_=false,fresh_=false;
    const char* failure_=nullptr;
};

}  // namespace crew::gpufx
