#include "gpufx_decal12_fixture.h"
using namespace decalfixture;
namespace {
using namespace crew::decal12;
using Microsoft::WRL::ComPtr;
#define REQUIRE(expr) do {if(!(expr)){std::printf("decal12 failed line %d: %s\n",__LINE__,#expr);return false;}}while(0)
#define HR(expr) do {const auto result_=(expr);if(FAILED(result_)){std::printf("decal12 failed line %d: %s %08lX\n",__LINE__,#expr,result_);return false;}}while(0)
bool Contracts() {
    Command c{};UINT w=0,h=0;
    REQUIRE(!c.Extent(w,h));
    const float size[]={641.f,359.f};std::memcpy(c.data,size,sizeof(size));
    c.x=81;c.y=45;c.z=1;REQUIRE(c.Extent(w,h) && w==641 && h==359);
    c.x=80;REQUIRE(!c.Extent(w,h));c.x=81;
    for(auto bad:{0.f,641.5f,std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity()}) {
        std::memcpy(c.data,&bad,4);REQUIRE(!c.Extent(w,h));
    }
    Renderer renderer;Stats s;
    REQUIRE(!renderer.Run(nullptr,c,s) && !s.executed);
    REQUIRE(!renderer.Published().Generation(nullptr));
    REQUIRE(!renderer.Published().Borrow(nullptr,1,0,nullptr,nullptr,nullptr));
    s.original=s.executed=true;s.failure=nullptr;s.w=3840;s.h=2160;s.compared=165888000;
    REQUIRE(!s.Exact());s.changed[2]=1;REQUIRE(s.Exact());s.different[0]=1;REQUIRE(!s.Exact());
    return true;
}
}
int main(int argc,char** argv) {
    if(!Contracts())return 1;
    if(argc==1){std::puts("decal12 contracts passed");return 0;}
    bool matrix=false,shared=false,fourK=false,debug=false,gbv=false;
    if(argc<3 || (std::strcmp(argv[1],"--warp") && std::strcmp(argv[1],"--hardware")))return 2;
    for(int i=3;i<argc;++i) {
        if(!std::strcmp(argv[i],"--matrix"))matrix=true;
        else if(!std::strcmp(argv[i],"--shared"))shared=true;
        else if(!std::strcmp(argv[i],"--4k"))fourK=true;
        else if(!std::strcmp(argv[i],"--sdk"))debug=true;
        else if(!std::strcmp(argv[i],"--gbv"))gbv=debug=true;
        else return 2;
    }
    Original original;
    if(!original.Load(argv[2]))return 3;
    Layers layers;
    if(debug && !layers.Enable(gbv))return 5;
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> dc;
    const auto driver=!std::strcmp(argv[1],"--warp") ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE;
    const D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
    if(FAILED(D3D11CreateDevice(nullptr,driver,nullptr,debug?D3D11_CREATE_DEVICE_DEBUG:0,
                                &level,1,D3D11_SDK_VERSION,&device,nullptr,&dc)))return debug?5:77;
    if(debug && !layers.Attach(device.Get()))return 5;
    bool ok=true;
    for(UINT role=0;role<3 && ok;++role) {
        if(!matrix && role!=(fourK?2u:0u))continue;
        Renderer engine;
        Fixture scene(original,device.Get(),dc.Get(),role==2?3840u:role==1?1920u:641u,
                      role==2?2160u:role==1?1080u:357u,shared && role!=1);
        ok=scene.Init() && scene.Test(engine);
        dc->ClearState();engine.Reset();
    }
    dc->Flush();
    if(debug && !layers.Finish(gbv))ok=false;
    std::printf("decal12 result=%s\n",ok?"ok":"failed");
    return ok?0:4;
}
