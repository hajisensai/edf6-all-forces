    static UINT Gap(UINT a,UINT b) noexcept {
        if(a==b)return 0;
        if(((a|b)&0x80000000u) && ((a^b)&0x80000000u))
            return (a&0x7fffffffu)+(b&0x7fffffffu)+1u;
        return a>b?a-b:b-a;
    }
    // Numeric hypotheses are evaluated on the sampled operands only.
    // A bit records a representation that matched exactly. A zero mask
    // means no explanation from this family. Never use it for approval.
    static float Value(UINT bits) noexcept {float v;std::memcpy(&v,&bits,4);return v;}
    static UINT Word(float value) noexcept {UINT v;std::memcpy(&v,&value,4);return v;}
    static float Product(float a,float b) noexcept {volatile float v=a*b;return v;}
    static float Sum(float a,float b) noexcept {volatile float v=a+b;return v;}
    static void Classify(const UINT* words,Algebra& result) noexcept {
        if(words[1]==1){
            result.camera=true;
            const auto* position=words+8;
            const auto* translation=words+12;
            const auto* direction=words+16;
            for(UINT i=0;i<3;++i)
                if(Word(Sum(Value(position[i]),-Value(translation[i])))!=direction[i])
                    result.relativeMask|=1u<<i;
            constexpr unsigned permutations[][3]={{0,1,2},{0,2,1},{1,0,2},{1,2,0},{2,0,1},{2,1,0}};
            for(UINT i=0;i<6;++i) {
                const auto& p=permutations[i];
                const auto x=Value(direction[p[0]]),y=Value(direction[p[1]]),z=Value(direction[p[2]]);
                for(UINT j=0;j<4;++j){
                    const auto xx=Product(x,x);
                    const auto xy=(j&1)?std::fma(y,y,xx):Sum(Product(y,y),xx);
                    const auto xyz=(j&2)?std::fma(z,z,xy):Sum(Product(z,z),xy);
                    if(Word(xyz)==words[20])result.squareOrders|=1u<<(4*i+j);
                }
            }
        }
        result.lights=words[0];
        // Low bits: which pair is multiplied first, with fused add.
        // High bits: same pairs with independent final multiply and add.
        for(UINT i=0;i<result.lights;++i)for(UINT lane=0;lane<3;++lane) {
            const auto* p=words+24+20*i+lane;
            const auto angle=Value(p[0]),colour=Value(p[4]),weight=Value(p[8]),base=Value(p[12]);
            const float pair[]={Product(angle,colour),Product(angle,weight),Product(colour,weight)};
            const float remaining[]={weight,colour,angle};
            unsigned matches=0;
            for(UINT n=0;n<3;++n) {
                if(Word(std::fma(pair[n],remaining[n],base))==p[16])matches|=1u<<n;
                if(Word(Sum(Product(pair[n],remaining[n]),base))==p[16])matches|=1u<<(n+3);
            }
            result.diffuseOrders[lane]=i?result.diffuseOrders[lane]&matches:matches;
        }
    }
    static void CompareTerms(const UINT* a,const UINT* b,Difference& item) noexcept {
        if(a[0]>256 || b[0]>256)return;
        auto& e=item.trace[2];
        e.hostError=Gap(a[4+item.channel],item.float11);
        e.nativeError=Gap(b[4+item.channel],item.float12);
        e.complete=true;e.control=a[0]!=b[0] || a[1]!=b[1];
        if(!e.Locked())return;
        Classify(a,item.algebra[0]);Classify(b,item.algebra[1]);
        if(a[1] && b[1])for(UINT i=0;i<3;++i) {
            item.positionGap=(std::max)(item.positionGap,Gap(a[8+i],b[8+i]));
            item.directionGap=(std::max)(item.directionGap,Gap(a[16+i],b[16+i]));
        }
    }
    static void CompareSteps(const UINT* a,const UINT* b,const Difference& item,StepEvidence& e) noexcept {
        if(a[0]>4096 || b[0]>4096)return;
        e.hostError=Gap(a[4+item.channel],item.float11);
        e.nativeError=Gap(b[4+item.channel],item.float12);
        e.events=(std::min)(a[0],b[0]);
        e.complete=true;
        for(UINT event=0;event<e.events;++event) {
            const UINT i=8+event*8;
            if(a[i]!=b[i] || a[i+1]!=b[i+1] || a[i+2]!=b[i+2]) {
                e.index=a[i];e.control=true;return;
            }
            for(UINT j=0;j<4;++j) {
                const UINT lane=(item.channel+j)&3u;
                if(!(a[i+1]&(1u<<lane)) || a[i+4+lane]==b[i+4+lane])continue;
                e.index=a[i];e.op=a[i+2];e.component=lane;
                e.ulp=Gap(a[i+4+lane],b[i+4+lane]);return;
            }
        }
        e.control=a[0]!=b[0];
    }
    bool PrepareObserver(Observer& observer,const Command& c,UINT mode,Stats& s) noexcept {
        if(observer.host && observer.gpu)return true;
        const auto type=mode==2?material::Trace::terms:mode?material::Trace::lighting:material::Trace::projection;
        const D3D12_SHADER_BYTECODE code{c.program,programs[unsigned(Program::shadow)].size};
        ComPtr<ID3DBlob> original,ordered;
        if(!material::BuildProbe(code,type,false,original,s))return false;
        if(orderMaterial) {
            if(!material::BuildProbe(code,type,true,ordered,s))return false;
        } else ordered=original;
        if(!c.Current())return Fail(s,"world changed",E_ABORT);
        Observer next;
        LIGHT_HR(graphics->CreateComputeShader(original->GetBufferPointer(),original->GetBufferSize(),nullptr,
                 &next.host),"observation host program");
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};pd.pRootSignature=root.Get();
        pd.CS={ordered->GetBufferPointer(),ordered->GetBufferSize()};
        LIGHT_HR(device->CreateComputePipelineState(&pd,IID_PPV_ARGS(&next.gpu)),"observation pipeline");
        observer=std::move(next);
        return true;
    }
    // The original inputs are read without alteration. A private lookup
    // at the program's unused t7 selects only pixels that already failed.
    // Each lane owns one bounded event stream. No register contents are
    // retained after the private readback, or used to change an approval.
    bool Inspect(const Packet& p,const Bound& b,const Command& c,Diagnosis& d,Stats& s) noexcept {
        constexpr UINT width=8194,height=Diagnosis::limit,pitch=(width*16+255u)&~255u;
        constexpr auto format=DXGI_FORMAT_R32G32B32A32_UINT;
        const auto n=(std::min)(height,d.halves);
        if(!n || !c.Current())return Fail(s,"observation inactive",E_ABORT);
        if(!Budget(UInt64(pitch)*height*4+(2u<<20),s))return false;
        struct Pixel {UINT x=UINT_MAX,y=UINT_MAX;};
        Pixel coords[height]{};
        for(UINT i=0;i<n;++i) {
            const auto& v=d.samples[i];
            if(v.x>=w || v.y>=h || v.channel>=4 || v.reference==v.candidate)return Fail(s,"observation sample");
            coords[i]={v.x,v.y};
        }
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof coords;
        bd.BindFlags=D3D11_BIND_SHADER_RESOURCE;bd.Usage=D3D11_USAGE_IMMUTABLE;
        D3D11_SUBRESOURCE_DATA init{coords,0,0};
        ComPtr<ID3D11Buffer> points11;
        ComPtr<ID3D11ShaderResourceView> selected,prior;
        LIGHT_HR(graphics->CreateBuffer(&bd,&init,&points11),"observation coordinates");
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};sd.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
        sd.Format=DXGI_FORMAT_R32G32_UINT;sd.Buffer.NumElements=height;
        LIGHT_HR(graphics->CreateShaderResourceView(points11.Get(),&sd,&selected),"observation lookup");
        D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_UPLOAD;
        heap.CreationNodeMask=heap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC desc{};desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;desc.Width=sizeof coords;
        desc.Height=desc.SampleDesc.Count=1;desc.DepthOrArraySize=desc.MipLevels=1;
        ComPtr<ID3D12Resource> points;
        LIGHT_HR(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,
                 D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&points)),"observation upload");
        void* upload=nullptr;
        const D3D12_RANGE empty{0,0};
        LIGHT_HR(points->Map(0,&empty,&upload),"observation upload map");
        std::memcpy(upload,coords,sizeof coords);
        points->Unmap(0,nullptr);
        D3D11_TEXTURE2D_DESC t{};t.Format=format;t.Width=width;t.Height=height;
        t.MipLevels=t.ArraySize=t.SampleDesc.Count=1;t.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
        ComPtr<ID3D11Texture2D> target11,host;
        ComPtr<ID3D11UnorderedAccessView> view;
        LIGHT_HR(graphics->CreateTexture2D(&t,nullptr,&target11),"observation host surface");
        LIGHT_HR(graphics->CreateUnorderedAccessView(target11.Get(),nullptr,&view),"observation host UAV");
        t.Usage=D3D11_USAGE_STAGING;t.BindFlags=0;t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        LIGHT_HR(graphics->CreateTexture2D(&t,nullptr,&host),"observation staging");
        const auto shape=[](UINT columns,UINT rows,DXGI_FORMAT f){
            auto a=Description(columns,rows,f);a.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;return a;
        }(width,height,format);
        ComPtr<ID3D12Resource> target;
        if(!Allocate(shape,false,&target,s))return false;
        ID3D12Resource* reads[16]{};
        for(auto i:slots)reads[i]=p.reads[i].Get();
        dc->CSGetShaderResources(7,1,&prior);
        Audit samples(*this);
        if(!samples.Init(pitch*height,s))return false;
        s.sharedMask=p.key.mask;
        for(UINT mode=0;mode<3;++mode) {
            auto& observer=observers[mode];
            if(!c.Current())return Fail(s,"world changed",E_ABORT);
            if(!PrepareObserver(observer,c,mode,s))return false;
            Packet privateList;
            if(!Record(privateList,b,c,reads,s,target.Get(),observer.gpu.Get(),points.Get()))return false;
            if(!c.Current())return Fail(s,"world changed",E_ABORT);
            dc->CSSetShader(observer.host.Get(),nullptr,0);
            dc->CSSetShaderResources(7,1,selected.GetAddressOf());
            dc->CSSetUnorderedAccessViews(0,1,view.GetAddressOf(),nullptr);
            dc->Dispatch(1,1,1);
            dc->CSSetUnorderedAccessViews(0,1,&c.target,nullptr);
            dc->CSSetShaderResources(7,1,prior.GetAddressOf());
            dc->CSSetShader(c.shader,nullptr,0);
            coverage::Count(0,coverage::Op::Dispatch,coverage::Path::Proof11);
            Isolation scope(dc.Get(),isolated.Get());
            dc->CopyResource(host.Get(),target11.Get());
            if(!c.Current())return Fail(s,"world changed",E_ABORT);
            if(!Drain(privateList,s))return false;
            coverage::Count(0,coverage::Op::Dispatch,coverage::Path::Proof12);
            if(!samples.Begin(target.Get(),s))return false;
            D3D12_TEXTURE_COPY_LOCATION from{},to{};
            from.pResource=target.Get();from.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            to.pResource=samples.readback.Get();to.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            to.PlacedFootprint.Footprint={format,width,height,1,pitch};
            samples.batch.list->CopyTextureRegion(&to,0,0,0,&from,nullptr);
            if(!samples.Finish(target.Get(),s))return false;
            D3D11_MAPPED_SUBRESOURCE data{};
            LIGHT_HR(dc->Map(host.Get(),0,D3D11_MAP_READ,0,&data),"observation host read");
            for(UINT i=0;i<n;++i) {
                auto& v=d.samples[i];
                const auto* hostRow=reinterpret_cast<const UINT*>(static_cast<const BYTE*>(data.pData)+i*data.RowPitch);
                const auto* nativeRow=reinterpret_cast<const UINT*>(samples.At(i*pitch));
                if(mode==2)CompareTerms(hostRow,nativeRow,v);
                else CompareSteps(hostRow,nativeRow,v,v.trace[mode]);
            }
            dc->Unmap(host.Get(),0);
            d.observations[mode]=true;
        }
        return true;
    }
