// Included inside Cloud12::Impl. Composite the current cloud texture,
// full-resolution depth and the actual completed DXR history directly into
// the shared HDR scene. No colour staging, readback, or host draw here.
    bool AirPipeline(const Atmosphere& a) noexcept {
        if(airPipeline)return true;
        if(!a.vs || !a.ps || !a.vsBytes || !a.psBytes)return false;
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(dx12::Runtime(),"D3D12SerializeRootSignature");
        if(!serialize)return false;
        // Slots t1,t2,t19,t20 in PsHaze. The static sampler matches
        // Renderer::Impl::sampler, including clamp and linear mip filtering.
        D3D12_DESCRIPTOR_RANGE srvs[]={
            {D3D12_DESCRIPTOR_RANGE_TYPE_SRV,2,1,0,0},
            {D3D12_DESCRIPTOR_RANGE_TYPE_SRV,2,19,0,2}};
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].Descriptor={0,0};
        params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable={2,srvs};
        params[1].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_STATIC_SAMPLER_DESC linear{};
        linear.Filter=D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        linear.AddressU=linear.AddressV=linear.AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        linear.MaxAnisotropy=1;
        linear.ComparisonFunc=D3D12_COMPARISON_FUNC_NEVER;
        linear.MaxLOD=D3D12_FLOAT32_MAX;
        linear.ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC root{};
        root.NumParameters=2;root.pParameters=params;
        root.NumStaticSamplers=1;root.pStaticSamplers=&linear;
        ComPtr<ID3DBlob> blob;
        ComPtr<ID3D12RootSignature> layout;
        if(FAILED(serialize(&root,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr)) ||
           FAILED(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),
                                              IID_PPV_ARGS(&layout))))return false;
        auto desc=groundState;
        desc.pRootSignature=layout.Get();
        desc.VS={a.vs,a.vsBytes};desc.PS={a.ps,a.psBytes};
        auto& blend=desc.BlendState.RenderTarget[0];
        blend.BlendEnable=TRUE;
        blend.SrcBlend=D3D12_BLEND_ONE;blend.DestBlend=D3D12_BLEND_INV_SRC_ALPHA;
        blend.SrcBlendAlpha=D3D12_BLEND_ZERO;blend.DestBlendAlpha=D3D12_BLEND_ONE;
        blend.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_RED|D3D12_COLOR_WRITE_ENABLE_GREEN|D3D12_COLOR_WRITE_ENABLE_BLUE;
        ComPtr<ID3D12DescriptorHeap> resources,outputs;
        ComPtr<ID3D12PipelineState> state;
        D3D12_DESCRIPTOR_HEAP_DESC heap{};
        heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        heap.NumDescriptors=kFrames*4;
        heap.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if(FAILED(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&resources))))return false;
        heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        heap.NumDescriptors=kFrames;heap.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        if(FAILED(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&outputs))) ||
           FAILED(device->CreateGraphicsPipelineState(&desc,IID_PPV_ARGS(&state))))return false;
        airSignature=std::move(layout);airPipeline=std::move(state);
        airViews=std::move(resources);airTargets=std::move(outputs);
        return true;
    }
    bool RayReadable(ID3D12Resource* resource) const noexcept {
        ComPtr<ID3D12Device> peer;
        if(!resource || FAILED(resource->GetDevice(IID_PPV_ARGS(&peer))) || peer.Get()!=device.Get())return false;
        const auto d=resource->GetDesc();
        return d.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D && d.Width==width && d.Height==height &&
            d.Format==kCloudFormat && d.MipLevels==1 && d.DepthOrArraySize==1 && d.SampleDesc.Count==1 &&
            !(d.Flags&D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE);
    }
    bool Composite(Atmosphere& a) noexcept {
        const auto reject=[&](const char* why){a.failure=why;return false;};
        if(!canCompose || fault || !a.viewport || !a.frame || a.clouds!=hasCloud ||
           recordingThread!=RecordingThread() || serial!=slots[last].submitted)return reject("inactive view");
        canCompose=false;
        const float* v=a.viewport;
        if(!(std::isfinite(v[0]+v[1]+v[2]+v[3]) && v[0]>=0 && v[1]>=0 && v[2]>0 && v[3]>0 &&
             v[0]+v[2]<=float(depthWidth) && v[1]+v[3]<=float(depthHeight)))return reject("viewport");
        ComPtr<ID3D12Resource> output;
        if(!post12::BorrowShared(a.colour,device.Get(),&output))return reject("HDR not shared");
        const auto desc=output->GetDesc();
        if(desc.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.Width!=depthWidth || desc.Height!=depthHeight ||
           desc.Format!=kCloudFormat || desc.SampleDesc.Count!=1 || desc.MipLevels!=1 || desc.DepthOrArraySize!=1 ||
           !(desc.Flags&D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) || output.Get()==cloud.texture.Get() ||
           output.Get()==depth.texture.Get())return reject("invalid HDR surface");
        if(a.useHistory) {
            ComPtr<ID3D12Device> peer;
            if(!a.rays.Complete() || !RayReadable(a.rays.input) || !RayReadable(a.rays.light) ||
               FAILED(a.rays.traced->GetDevice(IID_PPV_ARGS(&peer))) || peer.Get()!=device.Get() ||
               a.rays.input==output.Get() || a.rays.light==output.Get() ||
               a.rays.input==cloud.texture.Get() || a.rays.light==cloud.texture.Get())return reject("history mismatch");
        }
        if(!AirPipeline(a))return reject("atmosphere PSO");
        auto& slot=slots[last];
        // Submit admitted this slot after checking its last completion.
        // The pack and cloud lists own the first constant range and
        // different allocators. No in-flight descriptors are overwritten.
        constexpr auto type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        if(!slot.airAllocator && FAILED(device->CreateCommandAllocator(type,IID_PPV_ARGS(&slot.airAllocator))))
            return reject("atmosphere allocator");
        if(!slot.airList) {
            if(FAILED(device->CreateCommandList(0,type,slot.airAllocator.Get(),airPipeline.Get(),
                                                 IID_PPV_ARGS(&slot.airList))))return reject("atmosphere list");
        } else if(FAILED(slot.airAllocator->Reset()) ||
                  FAILED(slot.airList->Reset(slot.airAllocator.Get(),airPipeline.Get())))return reject("atmosphere reset");
        slot.destination=output;
        slot.historyInput=a.useHistory ? a.rays.input : nullptr;
        slot.historyLight=a.useHistory ? a.rays.light : nullptr;
        slot.historyFence=a.useHistory ? a.rays.traced : nullptr;
        const auto stride=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        auto cpu=airViews->GetCPUDescriptorHandleForHeapStart();
        auto gpu=airViews->GetGPUDescriptorHandleForHeapStart();
        cpu.ptr+=last*4*stride;gpu.ptr+=last*4*stride;
        auto target=airTargets->GetCPUDescriptorHandleForHeapStart();
        target.ptr+=last*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        device->CreateRenderTargetView(output.Get(),nullptr,target);
        D3D12_SHADER_RESOURCE_VIEW_DESC empty{};
        empty.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        empty.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
        empty.Format=kCloudFormat;empty.Texture2D.MipLevels=1;
        ID3D12Resource* inputs[]={hasCloud ? cloud.texture.Get() : nullptr,depth.texture.Get(),
                                  slot.historyInput.Get(),slot.historyLight.Get()};
        for(auto* input:inputs) {
            device->CreateShaderResourceView(input,input ? nullptr : &empty,cpu);
            cpu.ptr+=stride;
        }
        const auto offset=(kFrames+last)*frameBytes;
        std::memcpy(upload+offset,a.frame,frameBytes);
        const auto idle=D3D12_RESOURCE_STATE_COMMON,read=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                   write=D3D12_RESOURCE_STATE_RENDER_TARGET;
        auto* list=slot.airList.Get();
        dx12::BarrierBatch<5> barriers;
        for(auto* input:inputs)barriers.Transition(list,input,idle,read);
        barriers.Transition(list,output.Get(),idle,write);barriers.Flush(list);
        list->SetGraphicsRootSignature(airSignature.Get());
        list->SetDescriptorHeaps(1,airViews.GetAddressOf());
        list->SetGraphicsRootConstantBufferView(0,constants->GetGPUVirtualAddress()+offset);
        list->SetGraphicsRootDescriptorTable(1,gpu);
        const D3D12_VIEWPORT view{v[0],v[1],v[2],v[3],0,1};
        const D3D12_RECT clip{0,0,LONG(depthWidth),LONG(depthHeight)};
        list->RSSetViewports(1,&view);list->RSSetScissorRects(1,&clip);
        list->OMSetRenderTargets(1,&target,FALSE,nullptr);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->DrawInstanced(3,1,0,0);
        barriers.Transition(list,output.Get(),write,idle);
        for(auto* input:inputs)barriers.Transition(list,input,read,idle);
        barriers.Flush(list);
        if(FAILED(list->Close())){slot.airList.Reset();return reject("atmosphere close");}
        if(a.useHistory) {
            const UINT64 complete=slot.historyFence->GetCompletedValue();
            if(complete==UINT64_MAX || (complete<a.rays.value &&
               FAILED(queue->Wait(slot.historyFence.Get(),a.rays.value))))return reject("history fence");
        }
        ID3D12CommandList* commands[]={list};
        queue->ExecuteCommandLists(1,commands);
        retirement.unconfirmed=true;
        a.submitted=true;
        coverage::Count(coverage::Channel::haze,coverage::Op::DrawInstanced,coverage::Path::Extra12);
        if(!Check(queue->Signal(done.Get(),serial+1),"atmosphere signal"))return reject(fault);
        slot.submitted=++serial;
        retirement.unconfirmed=false;
        if(!Check(crew::coverage::Host11(crew::coverage::HostStage::cloud,context).Wait(wait11.Get(),serial),"atmosphere return")) {
            // Never replay an already submitted blend. A failed handoff
            // may only be recovered by observing actual GPU completion.
            if(FAILED(device->GetDeviceRemovedReason()))return reject(fault);
            const auto event=CreateEventW(nullptr,FALSE,FALSE,nullptr);
            if(!event)return reject(fault);
            const bool signalled=SUCCEEDED(done->SetEventOnCompletion(serial,event)) &&
                WaitForSingleObject(event,3000)==WAIT_OBJECT_0;
            CloseHandle(event);
            const UINT64 completed=done->GetCompletedValue();
            if(!signalled || completed==UINT64_MAX || completed<serial)return reject(fault);
        }
        a.returned=true;
        return true;
    }
