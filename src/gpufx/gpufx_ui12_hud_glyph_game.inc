// Font vertex batches in the HUD. The game retains text shaping, glyph
// generation, outline colour and layout. Only whole, typed triangle lists
// from the original producer can be borrowed by the current HUD scope.
namespace glyphgame {
struct Shader {
    UINT vs,vsBytes,vsStamp,ps,psBytes,psStamp;
    hud::Part part;
};
constexpr Shader profiles[]={
    {0x1FDDAA0,4144,0x383B40A2,0x1FDCE80,2636,0x0F63D7C4,hud::Part::Outline},
    {0x1FD8DE0,3756,0x328D7597,0x1FD8750,1208,0x53FD40C2,hud::Part::Text}
};
struct Ticket {
    const Byte* owner;
    UINT vertices;
    UINT64 version;
};
thread_local const Ticket* ticket=nullptr;
bool active=false;
std::atomic<UINT64> version{2};
std::atomic<unsigned> uploads{};
bool Recognize(const void* data,SIZE_T length) noexcept {
    if(active)for(const auto& p:profiles)
        if((length==p.vsBytes && !std::memcmp(data,image+p.vs,length)) ||
           (length==p.psBytes && !std::memcmp(data,image+p.ps,length)))return true;
    return false;
}
const Shader* MatchProgram(Id v,Id p) noexcept {
    for(const auto& shader:profiles)
        if(v.stamp==shader.vsStamp && p.stamp==shader.psStamp &&
           v.bytes==shader.vsBytes && p.bytes==shader.psBytes)return &shader;
    return nullptr;
}
void Upload(Byte* page,Byte* staging) {
    // This is the actual content update, inside the existing glyph lock.
    // No GPU work, pointer caching or draw replay while that lock is held.
    const auto upload=reinterpret_cast<void(*)(Byte*,Byte*)>(image+0x1121C20);
    uploads.fetch_add(1,std::memory_order_acq_rel);
    __try {upload(page,staging);}
    __finally {
        version.fetch_add(2,std::memory_order_release);
        uploads.fetch_sub(1,std::memory_order_release);
    }
}
void Strip(Byte* state,UINT n,const void* data,UINT stride) {
    using Draw=void(*)(Byte*,UINT,const void*,UINT);
    const auto draw=reinterpret_cast<Draw>(image+kStream);
    const Ticket current{state,n,version.load(std::memory_order_acquire)};
    const auto* saved=ticket;
    ticket=active && state && data && stride==28 && n && n%6==0 && current.version &&
           !uploads.load(std::memory_order_acquire)?&current:nullptr;
    __try {draw(state,n,data,stride);}
    __finally {ticket=saved;}
}
bool Applies(ID3D11DeviceContext* context,UINT n) noexcept {
    return ticket && ticket->vertices==n && version.load(std::memory_order_acquire)==ticket->version &&
           !uploads.load(std::memory_order_acquire) && At<ID3D11DeviceContext*>(ticket->owner,8)==context;
}
void Install() noexcept {
    wchar_t flag[3]{};
    if(!officialHud && (GetEnvironmentVariableW(L"EDF6_UI12_GLYPHS",flag,3)!=1 || flag[0]!=L'1'))return;
    // Both producer segments stop exactly at the pre-existing cache call
    // sites. The cache may own those calls and remains their only writer.
    bool verified=Match(0x11740B0,0x4B,0xA39E7B67) && Match(0x1121C20,0x2F,0xDC7D5F8C) &&
                  Match(0x113C082,0x36A,0xB3D01D27) && Match(0x113C3F1,0x5D,0x1CD47326);
    for(const auto& p:profiles)verified=verified && Match(p.vs,p.vsBytes,p.vsStamp) && Match(p.ps,p.psBytes,p.psStamp);
    bool changed=false;
    const bool watch=verified &&
        RedirectCall(image+0x11740E0,image+0x1121C20,reinterpret_cast<void*>(&Upload),changed) && changed;
    changed=false;
    active=watch && RedirectCall(image+0x113C449,image+kStream,reinterpret_cast<void*>(&Strip),changed) && changed;
    Log("UI12 glyph installed=%d verified=%d pages=%d offlineOnly=1 mode=%s",
        active,verified,watch,selected==Mode::Native?"native":"proof");
}
} // namespace glyphgame
