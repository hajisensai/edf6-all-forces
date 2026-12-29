// Included in terrain_destruct.cpp, inside namespace crew. The validated
// near and far queues both submit through the same DrawIndexed call.
namespace gpufx::foliage {
namespace {
constexpr std::size_t kDraw=0x15ec6a;
constexpr unsigned char kDrawBytes[]={0x48,0x8b,0x01,0xff,0x50,0x60};
constexpr unsigned char kSetArgs[]={0x48,0x8b,0x4b,0x08,0x45,0x33,0xc9,0x45,0x33,0xc0,0x8b,0xd5};
constexpr unsigned char kAfterDraw[]={0x45,0x03,0xbe,0x78,0x04,0,0};
constexpr unsigned char kPassLookup[]={0x49,0x63,0x86,0x4c,0x04,0,0,0x4d,0x8d,0xa6,0x28,0x03,0,0,0x48,0xc1,0xe0,0x05};
constexpr unsigned char kNear[]={0x48,0x8b,0x05,0xab,0x98,0xf4,0x01,0x4c,0x8d,0x44,0x24,0x30};
constexpr unsigned char kFar[]={0x48,0x8b,0x05,0xd4,0x8e,0xf4,0x01,0x4c,0x8d,0x44,0x24,0x40};
SRWLOCK windLock=SRWLOCK_INIT;
Field field;
Frame published;
std::atomic<std::uint64_t> version{0};
std::atomic<bool> installed{false};
Shaders programs;
void Publish() noexcept {
    AcquireSRWLockExclusive(&windLock);
    published=field.Data();version.fetch_add(1,std::memory_order_release);
    ReleaseSRWLockExclusive(&windLock);
}
bool ProgramAt(std::size_t rva,std::size_t size,std::uint32_t expected) noexcept {
    if(!Readable(image+rva,size) || std::memcmp(image+rva,"DXBC",4) || At<std::uint32_t>(image+rva,24)!=size)return false;
    std::uint32_t hash=0x811c9dc5u;
    for(std::size_t i=0;i<size;++i)hash=(hash^image[rva+i])*16777619u;
    return hash==expected;
}
bool MatchesGrass() noexcept {
    __try {
        return Matches(kDraw,kDrawBytes,sizeof(kDrawBytes)) && Matches(kDraw-sizeof(kSetArgs),kSetArgs,sizeof(kSetArgs)) &&
            Matches(kDraw+sizeof(kDrawBytes),kAfterDraw,sizeof(kAfterDraw)) &&
            Matches(0x15e9a0,kPassLookup,sizeof(kPassLookup)) && Matches(0x1690de,kNear,sizeof(kNear)) &&
            Matches(0x169ab5,kFar,sizeof(kFar)) &&
            ProgramAt(0x177d3e0,8260,0xc0b31c1eu) && ProgramAt(0x177f430,8832,0x6a376fa5u) &&
            ProgramAt(0x17816b0,8260,0xc0b31c1eu);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
unsigned GrassPass() noexcept {
    __try {
        const auto* world=At<const unsigned char*>(image,0x20b2990);
        const auto* drawing=world ? At<const unsigned char*>(world,0x38) : nullptr;
        const auto* material=drawing ? At<const unsigned char*>(drawing,0xa8) : nullptr;
        return material ? At<unsigned>(material,0x44c) : 3;
    } __except(EXCEPTION_EXECUTE_HANDLER){return 3;}
}
bool GrassBuffers(ID3D11DeviceContext* c,bool canopy) noexcept {
    constexpr unsigned stride[5]{8,48,16,16,48};
    for(UINT i=0;i<(canopy ? 1u : 5u);++i) {
        ComPtr<ID3D11ShaderResourceView> input;
        c->VSGetShaderResources(i,1,&input);
        if(!input)return false;
        ComPtr<ID3D11Resource> storage;
        input->GetResource(&storage);
        ComPtr<ID3D11Buffer> buffer;
        if(!storage || FAILED(storage.As(&buffer)))return false;
        D3D11_BUFFER_DESC desc{};buffer->GetDesc(&desc);
        if(desc.StructureByteStride!=(canopy ? 80u : stride[i]) || !(desc.MiscFlags&D3D11_RESOURCE_MISC_BUFFER_STRUCTURED))return false;
    }
    return true;
}
void DrawPlant(ID3D11DeviceContext* c,UINT indices,UINT first,INT base,plant12::Receiver& receiver) noexcept {
    const bool canopy=receiver.kind!=plant12::Kind::grass;
    const auto& options=Cfg();
    if(!options.enabled || !options.gpuFx || !options.gpuFxAir || !indices || first || base) {
        c->DrawIndexed(indices,first,base);return;
    }
    thread_local Renderer renderer;
    thread_local bool logged[2]{},reported[2]{},mapped[2]{};
    thread_local Frame local;
    thread_local std::uint64_t serial=0;
    const unsigned pass=GrassPass();
    if(serial!=version.load(std::memory_order_acquire)) {
        AcquireSRWLockShared(&windLock);
        serial=version.load(std::memory_order_relaxed);local=published;
        ReleaseSRWLockShared(&windLock);
    }
    // Near leaves declare FOG_FADE in Forward but their VS never writes
    // it. The billboard has no Forward program. Keep this pass native.
    const bool layout=local.active && pass<3 && !(canopy && pass==1) && GrassBuffers(c,canopy);
    const char* plant=canopy ? "canopy" : "grass";
    if(!local.active || !layout || !renderer.Draw(c,indices,first,base,pass,programs,local,serial,canopy,&receiver)) {
        if(options.debug && local.active && !reported[canopy]) {
            Log("FOLIAGE %s stock pass=%u layout=%d indices=%u (unsupported render state)",plant,pass,layout,indices);
            reported[canopy]=true;
        }
        c->DrawIndexed(indices,first,base);return;
    }
    if(options.debug && !logged[canopy]) {
        Log("FOLIAGE %s wind active pass=%u indices=%u wind=(%.2f, %.2f)",plant,pass,indices,
            static_cast<double>(local.windX),static_cast<double>(local.windZ));
        logged[canopy]=true;
    }
    // The first plant submission may precede the initial compute pass.
    if(options.debug && !mapped[canopy]) {
        if(auto grid=windtexture::Read(c,local.time)) {
            const auto& centre=local.local[0][8*kSide+8];
            Log("FOLIAGE %s map wind volume=%llu near=(%.2f, %.2f) views=%u",plant,
                static_cast<unsigned long long>(grid->serial),
                static_cast<double>(canopy ? centre.crownX : centre.grassX),
                static_cast<double>(canopy ? centre.crownZ : centre.grassZ),
                local.focus[1].valid ? 2u : 1u);
            mapped[canopy]=true;
        }
    }
}
using Indexed=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT,INT);
template<unsigned Address>
void STDMETHODCALLTYPE DrawAt(ID3D11DeviceContext* c,UINT n,UINT first,INT base) noexcept {
    constexpr auto kind=Address==kDraw?plant12::Kind::grass:
                        Address==0x15ef54?plant12::Kind::leaf:plant12::Kind::billboard;
    static_assert(plant12::sites[unsigned(kind)]==Address+3);
    plant12::Receiver receiver{kind,&plant12::Take};
    DrawPlant(c,n,first,base,receiver);
    if(!receiver.handled)coverage::Count(Address+3,coverage::Op::DrawIndexed,coverage::Path::Game11);
}
bool Hook(std::size_t site,Indexed routine) noexcept {
    unsigned char entry[]{0x48,0xb8,0,0,0,0,0,0,0,0,0xff,0xe0};
    const auto callback=reinterpret_cast<std::uintptr_t>(routine);
    std::memcpy(entry+2,&callback,sizeof(callback));
    const bool ok=edf::RedirectToCode(image+site,kDrawBytes,sizeof(kDrawBytes),entry,sizeof(entry))!=nullptr;
    if(ok)coverage::Owner(static_cast<unsigned>(site+3));
    return ok;
}
bool TreeProgram(std::size_t draw,std::size_t shader,std::size_t size,unsigned hash) noexcept {
    constexpr unsigned char args[]={0x48,0x8b,0x4f,0x08,0x8d,0x56,0xff,0x45,0x33,0xc9,0x45,0x33,0xc0};
    constexpr unsigned char tail[]={0x2b,0xee,0x0f,0x85,0x6e,0xff,0xff,0xff};
    __try {
        return ProgramAt(shader,size,hash) && Matches(draw-sizeof(args),args,sizeof(args)) &&
               Matches(draw+sizeof(kDrawBytes),tail,sizeof(tail)) && Matches(draw,kDrawBytes,sizeof(kDrawBytes));
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
} // namespace
bool Install() noexcept {
    if(!MatchesGrass() || !programs.Build())return false;
    // MapMgr utility programs 0 and 2, only the 80-byte leaf instances.
    // EDF4.1's matte replacement changes the pixel stage alone.
    const bool ok=Hook(kDraw,&DrawAt<kDraw>);
    const bool leaves=ok && TreeProgram(0x15ef54,0x1770100,5992,0x77945145u) && Hook(0x15ef54,&DrawAt<0x15ef54>);
    const bool farTrees=ok && TreeProgram(0x15f224,0x1775e00,6264,0x0ddfbb26u) && Hook(0x15f224,&DrawAt<0x15f224>);
    Log("FOLIAGE leaf render hook=%d billboard=%d",leaves,farTrees);
    installed.store(ok,std::memory_order_release);return ok;
}
void Step(float now,float dt,const float* breeze,const float* first,const float* second,const Disturber* air,int count,
          const Air& samples) noexcept {
    if(!installed.load(std::memory_order_acquire))return;
    Air local=samples;
    local.sample=&windflow::runtime::At;
    if(field.Advance(now,dt,breeze,first,second,air,count,local))Publish();
}
void Reset() noexcept {windtexture::Invalidate();field.Clear();Publish();}
void MoveOrigin(const float* off) noexcept {windtexture::Invalidate();field.MoveOrigin(off);Publish();}
} // namespace gpufx::foliage
