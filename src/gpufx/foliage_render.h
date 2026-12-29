#pragma once
// Decorate a single validated triangle-strip draw. Never change the
// native buffers. A device that cannot isolate the two bindings, a
// pre-existing GS or any unknown layout keeps its original draw.
#include "gpufx_foliage.h"
#include "gpufx_wind_texture.h"
#include "gpufx_plant12_game.h"
#include "foliage_shader.h"
#include <Windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstring>

namespace crew::gpufx::foliage {
using Microsoft::WRL::ComPtr;
struct Shaders {
    ComPtr<ID3DBlob> code[3];
    bool Build() noexcept {
        using Compile=decltype(&D3DCompile);
        // System compiler lives as long as any render thread that uses the
        // blobs. No FreeLibrary under the host's DLL detach lock.
        static const HMODULE lib=LoadLibraryExW(L"d3dcompiler_47.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!lib)return false;
        const auto entry=GetProcAddress(lib,"D3DCompile");
        Compile compile=nullptr;
        static_assert(sizeof(entry)==sizeof(compile));
        std::memcpy(&compile,&entry,sizeof(entry));
        bool ok=compile!=nullptr;
        const D3D_SHADER_MACRO forward[]={{"FORWARD_PASS","1"},{nullptr,nullptr}};
        const D3D_SHADER_MACRO canopy[]={{"CANOPY_PASS","1"},{nullptr,nullptr}};
        for(int i=0;ok && i<3;++i) {
            ComPtr<ID3DBlob> error;
            ok=SUCCEEDED(compile(kGrassGeometry,sizeof(kGrassGeometry)-1,"grass_wind",i==2 ? canopy : i==1 ? forward : nullptr,
                nullptr,"Main","gs_5_0",D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_WARNINGS_ARE_ERRORS|D3DCOMPILE_OPTIMIZATION_LEVEL3,
                0,code[i].ReleaseAndGetAddressOf(),&error));
        }
        if(!ok)for(auto& blob:code)blob.Reset();
        return ok;
    }
    Shaders()=default;
    Shaders(const Shaders&)=delete;
    Shaders& operator=(const Shaders&)=delete;
};
class Renderer {
    ComPtr<ID3D11Device> owner_;
    // QueryInterface may return a different address for Context1. Cache
    // the actual DrawIndexed receiver to avoid rebuilding once per draw.
    ComPtr<ID3D11DeviceContext> source_;
    ComPtr<ID3D11DeviceContext1> context_;
    ComPtr<ID3D11GeometryShader> active_[3];
    ComPtr<ID3D11Buffer> constants_;
    std::uint64_t loaded_=0,gridSerial_=0,gridEpoch_=0;
    windtexture::Parameters uploaded_{};
    bool attempted_=false;
    bool Open(ID3D11DeviceContext* c,const Shaders& s) noexcept {
        if(!s.code[0] || !s.code[1] || !s.code[2] || !c || c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        if(source_.Get()!=c) {
            *this=Renderer{};
            source_=c;
        }
        if(attempted_)return constants_!=nullptr;
        attempted_=true;
        if(FAILED(source_.As(&context_)))return false;
        c->GetDevice(&owner_);
        if(!owner_ || owner_->GetFeatureLevel()<D3D_FEATURE_LEVEL_11_0)return false;
        for(int i=0;i<3;++i)
            if(FAILED(owner_->CreateGeometryShader(s.code[i]->GetBufferPointer(),s.code[i]->GetBufferSize(),nullptr,&active_[i])))
                return false;
        D3D11_BUFFER_DESC d{};
        static_assert(sizeof(Frame)+sizeof(windtexture::Parameters)<=65536);
        d.ByteWidth=sizeof(Frame)+sizeof(windtexture::Parameters);d.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        d.Usage=D3D11_USAGE_DYNAMIC;d.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        return SUCCEEDED(owner_->CreateBuffer(&d,nullptr,&constants_));
    }
    static bool GridMatches(ID3D11DeviceContext* c) noexcept {
        D3D11_PRIMITIVE_TOPOLOGY primitive{};
        c->IAGetPrimitiveTopology(&primitive);
        if(primitive!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP)return false;
        ComPtr<ID3D11GeometryShader> gs;
        c->GSGetShader(&gs,nullptr,nullptr);
        if(gs)return false;
        // No overwriting a borrowed slot. Empty slots are restored to null.
        ID3D11Buffer* previous[2]{};
        c->GSGetConstantBuffers(12,2,previous);
        const bool empty=!previous[0] && !previous[1];
        for(auto* p:previous)if(p)p->Release();
        return empty;
    }
public:
    // 'false' means no draw was issued and stock must draw once instead.
    bool Draw(ID3D11DeviceContext* c,UINT indices,UINT start,INT base,unsigned pass,
              const Shaders& shaders,const Frame& frame,std::uint64_t generation,bool canopy=false,
              plant12::Receiver* receiver=nullptr) noexcept {
        if(!c || !indices || pass>2 || (canopy && pass==1) || !generation || !frame.active ||
           !GridMatches(c) || !Open(c,shaders))return false;
        ComPtr<ID3D11Buffer> system;
        UINT offset=0,n=0;
        context_->VSGetConstantBuffers1(0,1,&system,&offset,&n);
        if(!system || n<12)return false;
        D3D11_BUFFER_DESC desc{};system->GetDesc(&desc);
        if(desc.ByteWidth<12*16u || offset>(desc.ByteWidth-12*16u)/16u)return false;
        const auto grid=windtexture::Read(c,frame.time);
        const auto serial=grid ? grid->serial : 0;
        const auto epoch=grid ? grid->epoch : 0;
        if(loaded_!=generation || serial!=gridSerial_ || epoch!=gridEpoch_) {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if(FAILED(c->Map(constants_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped)))return false;
            std::memcpy(mapped.pData,&frame,sizeof(Frame));
            const auto parameters=grid ? grid->parameters : windtexture::Parameters{};
            std::memcpy(static_cast<unsigned char*>(mapped.pData)+sizeof(Frame),&parameters,sizeof(parameters));
            c->Unmap(constants_.Get(),0);
            uploaded_=parameters;
            loaded_=generation;gridSerial_=serial;gridEpoch_=epoch;
        }
        ComPtr<ID3D11ShaderResourceView> previousView;
        ComPtr<ID3D11SamplerState> previousFilter;
        if(grid) {
            c->GSGetShaderResources(7,1,&previousView);
            c->GSGetSamplers(7,1,&previousFilter);
            c->GSSetShaderResources(7,1,grid->view.GetAddressOf());
            c->GSSetSamplers(7,1,grid->sampler.GetAddressOf());
        }
        if(offset || n<desc.ByteWidth/16u)context_->GSSetConstantBuffers1(12,1,system.GetAddressOf(),&offset,&n);
        else c->GSSetConstantBuffers(12,1,system.GetAddressOf());
        c->GSSetConstantBuffers(13,1,constants_.GetAddressOf());
        const auto variant=canopy ? 2 : pass==1 ? 1 : 0;
        c->GSSetShader(active_[variant].Get(),nullptr,0);
        // This is the only point with the exact geometry, parameter slice
        // and same-context volume bound, before restoration for the caller.
        const bool handled=receiver && receiver->take && receiver->take(receiver->kind,
            {c,indices,start,base,pass,active_[variant].Get(),shaders.code[variant].Get(),
             constants_.Get(),uploaded_,grid.get(),frame.time,generation});
        if(receiver)receiver->handled=handled;
        if(!handled)c->DrawIndexed(indices,start,base);
        c->GSSetShader(nullptr,nullptr,0);
        if(grid) {
            c->GSSetShaderResources(7,1,previousView.GetAddressOf());
            c->GSSetSamplers(7,1,previousFilter.GetAddressOf());
        }
        ID3D11Buffer* clear[2]{};
        c->GSSetConstantBuffers(12,2,clear);
        return true;
    }
};
} // namespace crew::gpufx::foliage
