// Included inside fieldshare.cpp. Intercept only the weight-array call
// in FieldRender::PolygonChunk. Layer maps (the adjacent 0x10DBE8 call),
// movable streaming blocks and the renderer's general factory stay native.
namespace splats {
using terrain_splat::Bank;
using terrain_splat::Native;
using MakeFn=bool(__fastcall*)(Native*,void*,unsigned,unsigned,const void*);
constexpr unsigned kSite=0x10DBBF,kCreate=0x1116820,kDestroy=0x11167E0,kRenderer=0x2136FF0;
constexpr unsigned char kSiteSig[]={
    0x48,0x8D,0x4B,0x50,0x49,0x03,0xCC,0x48,0x63,0x47,0x34,0x48,0x03,0xC7,0x48,0x89,0x44,0x24,0x20,
    0x44,0x8B,0x4F,0x2C,0x41,0xB8,0x50,0,0,0,0x48,0x8D,0x15,0x31,0x94,0x02,0x02,
    0xE8,0x5C,0x8C,0,1,0x48,0x8D,0x4B,0x78};
constexpr unsigned char kCreateSig[]={0x40,0x53,0x55,0x56,0x57,0x41,0x56,0x48,0x83,0xEC,0x60};
constexpr unsigned char kAliasSig[]={0x48,0x8B,0x47,0x08,0x48,0x85,0xC0,0x74,0x08,0x48,0x89,0x47,0x20,0xB0,0x01};
constexpr unsigned char kDestroySig[]={0x48,0x8D,0x05,0xF9,0x2D,0x65,0x00,0x48,0x89,0x01,0xE9,0x31,0x99,0x04,0x00};
constexpr unsigned char kRetainSig[]={0xF0,0xFF,0x41,0x08};
bool installed=false;
thread_local Bank* building=nullptr;

bool Compatible() noexcept {
    return !GetModuleHandleW(L"EfsBufferPool.dll") && Matches(kCreate,kCreateSig,sizeof kCreateSig) &&
           Matches(0x1116953,kAliasSig,sizeof kAliasSig) && Matches(kDestroy,kDestroySig,sizeof kDestroySig) &&
           Matches(0x15E657,kRetainSig,sizeof kRetainSig);
}
bool __fastcall Make(Native* dst,void* renderer,unsigned stride,unsigned count,const void* data) {
    const auto stock=reinterpret_cast<MakeFn>(image+kCreate);
    auto* const bank=building;
    if(!bank || !dst || dst->ctrl || dst->resource || dst->alias || dst->renderer || renderer!=image+kRenderer)
        return stock(dst,renderer,stride,count,data);
    terrain_splat::Key key;
    if(!key.Set(At<void*>(renderer,0x80),stride,count,data) || At<void*>(renderer,0x80)!=key.device)
        return stock(dst,renderer,stride,count,data);
    if(bank->Borrow(key,*dst))return true;
    const bool ok=stock(dst,renderer,stride,count,data);
    if(ok && dst->ctrl && dst->resource && dst->resource==dst->alias && dst->renderer==renderer &&
       At<void*>(dst->ctrl,0x10)==dst->resource && At<void*>(dst->resource,8) && At<void*>(dst->resource,16)) {
        auto* const buffer=At<ID3D11Buffer*>(dst->resource,0);
        if(buffer && gpufx::efspool::MatchesBuffer(buffer,stride,count)) {
            ID3D11Device* actual=nullptr;
            buffer->GetDevice(&actual);
            const bool same=actual==key.device && At<void*>(renderer,0x80)==actual;
            if(actual)actual->Release();
            if(same) {
                auto unused=bank->Keep(key,*dst);
                if(unused.ctrl) {
                    // No registry locks and no current batch for a
                    // destructor that re-enters a native loading path.
                    building=nullptr;
                    __try {reinterpret_cast<terrain_splat::DestroyFn>(image+kDestroy)(&unused);}
                    __finally {building=bank;}
                }
            }
        }
    }
    return ok;
}

bool Install() noexcept {
    if(!Compatible() || !Matches(0x10DB9B,kSiteSig,sizeof kSiteSig) || !content::LoadHash())return false;
    bool changed=false;
    installed=edf::RedirectCall(image+kSite,image+kCreate,reinterpret_cast<void*>(&Make),changed) && changed;
    return installed;
}

void** Task(Bank* bank,void** cap,void** out,int index) {
    auto* const previous=building;
    if(!bank && !previous)return realTask(cap,out,index);
    building=previous ? nullptr : bank;
    void** result=nullptr;
    __try {result=realTask(cap,out,index);}
    __finally {building=previous;}
    return result;
}
} // namespace splats
