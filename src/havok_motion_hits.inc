// ProcessFullCasts may issue several synchronous AABB queries per
// motion. The list is consumed, cleared and released at 0xEC24E1
// before the next one. The native collector appends to caller storage
// and uses its own growth path if the inline capacity is exceeded.
namespace hitlists {
constexpr unsigned kMotionCall=0xE81F2D,kMotion=0xEC1480,kQueryCall=0xEC23F6,kQuery=0xE4D480;
using MotionFn=void(*)(void*,unsigned,void*);
using QueryFn=void(*)(void*,const void*,void*);
thread_local motionhits::Scratch* active=nullptr;
void Query(void* world,const void* input,void* output) {
    if(active && At<const void*>(world,0)==image+0x18BC9C0) {
        const auto* phase=At<const unsigned char*>(world,0x4C0);
        if(phase && At<const void*>(phase,0)==image+0x1C21450)active->Offer(output);
    }
    reinterpret_cast<QueryFn>(image+kQuery)(world,input,output);
}
void Motion(void* simulation,unsigned motion,void* work) {
    const auto native=reinterpret_cast<MotionFn>(image+kMotion);
    if(!solvepairs::mode.load(std::memory_order_acquire))return native(simulation,motion,work);
    auto* const previous=active;
    alignas(16) motionhits::Scratch scratch;
    active=&scratch;
    __try {native(simulation,motion,work);}
    __finally {active=previous;}
}
bool Supported() noexcept {
    // Input, output, traversal, collector, allocator growth and release
    // are all checked. A mismatch anywhere leaves the engine untouched.
    struct Range {unsigned start,end;std::uint64_t hash;};
    constexpr Range code[]={
        {0xE81D40,0xE82093,0x1504841AB129902Aull},
        {0xEC1480,0xEC544F,0x1DC1494A11E5A08Eull},
        {0xE4D480,0xE4D5CD,0xECF41063653B622Cull},
        {0x16060A0,0x16062F9,0xEBBD70C42BECB389ull},
        {0x15FBA80,0x15FBFE4,0x75B3413D9C41E746ull},
        {0x1605DC0,0x1605EAD,0x3B228A7C11065113ull},
        {0x107320,0x1073A2,0x71FC12B2E67413AAull},
        {0x97C890,0x97CA40,0xAF0C7232DB96B08Dull},
        {0x97B150,0x97B1F3,0xD2DED69D30D3B9Aull},
    };
    for(const auto& range:code)
        if(!solvepairs::MatchesBody(range.start,range.end,range.hash))return false;
    return At<const void*>(image,0x18C20D8+0x10)==image+0xE81D40 &&
           At<const void*>(image,0x1C21450+0x78)==image+0x16060A0;
}
void Install() noexcept {
    if(!solvepairs::installed)return;
    if(!Supported()){Log("HAVOKMT motion hit list: signature mismatch, original storage retained");return;}
    // Either hook alone leaves allocation to the original collector.
    bool motion=false,query=false;
    if(RedirectCall(image+kQueryCall,image+kQuery,reinterpret_cast<void*>(&Query),query))
        RedirectCall(image+kMotionCall,image+kMotion,reinterpret_cast<void*>(&Motion),motion);
    Log("HAVOKMT motion hit list motion=%d query=%d inline=%u",motion,query,motionhits::kLocalIds);
}
} // namespace hitlists
