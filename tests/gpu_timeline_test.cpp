// The GPU timer (src/gpu_timeline.h) on WARP: the ring read back late, queries that are not ready, another device, and
// nothing done while it is off. The "not ready" case holds the GPU on an unsignalled shared fence, so no result can come
// however fast the machine is.
#include "../src/gpu_timeline.h"
#include <d3d11_4.h>
#include <cmath>
#include <cstdio>

using Microsoft::WRL::ComPtr;
using namespace crew::gputime;
namespace {
int failed=0,checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok) {++failed;std::printf("FAILED %s\n",what);}
}
struct Host {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11RenderTargetView> target;
    bool Make() {
        if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context)))return false;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=desc.Height=256;desc.MipLevels=desc.ArraySize=1;desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;
        desc.BindFlags=D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> texture;
        return SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&texture)) &&
               SUCCEEDED(device->CreateRenderTargetView(texture.Get(),nullptr,&target));
    }
    void Work() {const float colour[4]={1,0,0,1};context->ClearRenderTargetView(target.Get(),colour);}
    // The test may wait; the timer must not.
    void Finish() {
        ComPtr<ID3D11Query> query;
        D3D11_QUERY_DESC desc{D3D11_QUERY_EVENT,0};
        if(FAILED(device->CreateQuery(&desc,&query)))return;
        context->End(query.Get());
        BOOL done=FALSE;
        while(context->GetData(query.Get(),&done,sizeof(done),0)==S_FALSE)SwitchToThread();
    }
};
void OneFrame(Timeline& timeline,Host& host,bool coarse=false) {
    if(!timeline.Begin(host.context.Get(),coarse))return;
    timeline.Enter(Phase::other);host.Work();
    timeline.Enter(Phase::shadow);host.Work();
    timeline.BeforeFlush();host.context->Flush();timeline.AfterFlush();
    timeline.Enter(Phase::shadow);
    timeline.Enter(Phase::map);host.Work();
    timeline.Enter(Phase::present);host.Work();
    timeline.End();
}
double Sum(const Frame& frame) {double n=0;for(double v:frame.ms)n+=v;return n;}

void Ring(Host& host) {
    Timeline timeline;
    Frame frames[Timeline::kSlots];
    unsigned got=0;
    std::uint64_t last=0;
    bool order=true,sums=true,coarse=true;
    for(unsigned i=0;i<100;++i) {
        OneFrame(timeline,host,i%4==3);
        if(i%5==4)host.Finish();
        const unsigned n=timeline.Collect(frames,Timeline::kSlots);
        for(unsigned k=0;k<n;++k) {
            order&=frames[k].id>last;last=frames[k].id;
            sums&=std::fabs(Sum(frames[k])-frames[k].whole)<1e-6;
            coarse&=frames[k].stamps==(frames[k].coarse ? 6u : 8u);
        }
        got+=n;
    }
    host.Finish();
    got+=timeline.Collect(frames,Timeline::kSlots);
    const auto c=timeline.Take();
    Check(got+c.disjoint+c.backwards+c.skipped==100,"every frame comes back or is accounted for");
    Check(got>=80 && c.skipped==0,"a ring read every frame keeps up");
    Check(order,"oldest first");
    Check(sums,"the phases add up to the frame");
    Check(coarse,"a coarse frame has no phase stamps");
    Check(c.created<=Timeline::kSlots*9,"the queries are used again");
    Check(c.rebuilds==0 && c.failures==0,"nothing made anew");
    Check(timeline.Drained(),"the GPU is through with a finished frame");
}

// A frame with too many switches: only the whole is told.
void Overflow(Host& host) {
    Timeline timeline;
    Check(timeline.Begin(host.context.Get(),false),"a frame opens");
    for(unsigned i=0;i<Timeline::kStamps+50;++i)timeline.Enter(i%2 ? Phase::map : Phase::mesh);
    timeline.End();
    host.Finish();
    Frame frame{};
    const unsigned n=timeline.Collect(&frame,1);
    const auto c=timeline.Take();
    Check(c.truncated==1 && (n==1 ? frame.truncated && frame.stamps==Timeline::kStamps : c.disjoint+c.backwards==1),
          "too many switches are told, not lost");
}

bool NotReady(Host& host) {
    ComPtr<ID3D11Device5> device;
    ComPtr<ID3D11DeviceContext4> context;
    ComPtr<ID3D11Fence> fence;
    if(FAILED(host.device.As(&device)) || FAILED(host.context.As(&context)) ||
       FAILED(device->CreateFence(0,D3D11_FENCE_FLAG_SHARED,IID_PPV_ARGS(&fence))))return false;
    HANDLE shared=nullptr;
    if(FAILED(fence->CreateSharedHandle(nullptr,GENERIC_ALL,nullptr,&shared)))return false;
    // The device that lets go again.
    Host other;
    ComPtr<ID3D11Device5> otherDevice;
    ComPtr<ID3D11DeviceContext4> otherContext;
    ComPtr<ID3D11Fence> opened;
    const bool ok=other.Make() && SUCCEEDED(other.device.As(&otherDevice)) && SUCCEEDED(other.context.As(&otherContext)) &&
                  SUCCEEDED(otherDevice->OpenSharedFence(shared,IID_PPV_ARGS(&opened)));
    CloseHandle(shared);
    if(!ok)return false;
    Timeline timeline;
    Frame frames[Timeline::kSlots];
    if(FAILED(context->Wait(fence.Get(),1)))return false;
    LARGE_INTEGER from,to,rate;
    QueryPerformanceFrequency(&rate);
    QueryPerformanceCounter(&from);
    unsigned early=0;
    for(unsigned i=0;i<Timeline::kSlots+4;++i) {
        OneFrame(timeline,host);
        early+=timeline.Collect(frames,Timeline::kSlots);
    }
    const bool drained=timeline.Drained();
    QueryPerformanceCounter(&to);
    const auto held=timeline.Take();
    const unsigned pending=timeline.Pending();
    otherContext->Signal(opened.Get(),1);
    otherContext->Flush();
    host.Finish();
    const unsigned late=timeline.Collect(frames,Timeline::kSlots);
    const auto after=timeline.Take();
    Check(early==0 && held.notReady>0,"a frame the GPU has not reached is not read");
    Check(!drained,"the GPU still has the last submission");
    Check(pending==Timeline::kSlots && held.skipped==4,"with every slot out a frame is left out, not waited for");
    Check(static_cast<double>(to.QuadPart-from.QuadPart)/static_cast<double>(rate.QuadPart)<5.0,"no wait on the held GPU");
    Check(late+after.disjoint+after.backwards==Timeline::kSlots,"all of them come once the GPU goes on");
    OneFrame(timeline,host);
    Check(timeline.Pending()==1,"and the ring goes on");
    return true;
}

void Rebuild(Host& first) {
    Timeline timeline;
    OneFrame(timeline,first);
    Host second;
    Check(second.Make(),"a second device");
    Check(timeline.Begin(first.context.Get(),false),"a frame opens on the first");
    timeline.End();
    OneFrame(timeline,second);
    Check(timeline.Context()==second.context.Get() && timeline.Pending()==1,"the old device's frames are dropped");
    second.Finish();
    Frame frame{};
    const unsigned n=timeline.Collect(&frame,1);
    auto c=timeline.Take();
    Check(n+c.disjoint+c.backwards==1 && c.rebuilds==1 && c.failures==0,"the new device's frame is read");
    // The open frame's own device goes: Release, then a frame on the other one.
    Check(timeline.Begin(second.context.Get(),false),"open");
    timeline.Release();
    Check(!timeline.Open() && !timeline.Context() && timeline.Enter(Phase::map)==Phase::gap,"let go with a frame open");
    timeline.BeforeFlush();timeline.AfterFlush();timeline.End();
    OneFrame(timeline,first);
    Check(timeline.Pending()==1,"and measures again");
}

ULONG Refs(IUnknown* object) {object->AddRef();return object->Release();}
unsigned marks=0;
Phase CountMark(Phase) noexcept {++marks;return Phase::light;}
void Off(Host& host) {
    const ULONG device=Refs(host.device.Get()),context=Refs(host.context.Get());
    {
        Timeline timeline;
        Frame frame{};
        for(unsigned i=0;i<10;++i) {
            const Scope scope(Phase::rays);
            timeline.Enter(Phase::map);
            timeline.BeforeFlush();timeline.AfterFlush();timeline.End();
            Check(timeline.Collect(&frame,1)==0 && !timeline.Drained(),"nothing to read");
        }
        const auto c=timeline.Take();
        Check(c.created==0 && c.stamps==0 && c.cycles==0,"no query, no stamp, no time without a frame");
        Check(Refs(host.device.Get())==device && Refs(host.context.Get())==context,"the device is not touched");
        Check(!timeline.Begin(nullptr,false),"no context, no frame");
    }
    Check(marks==0,"a scope calls nobody");
    markFn.store(&CountMark);
    {const Scope scope(Phase::rays);}
    markFn.store(nullptr);
    Check(marks==2,"with the timer it enters and goes back");
}
}  // namespace

int main() {
    Host host;
    if(!host.Make()) {std::printf("SKIP: no WARP device\n");return 77;}
    Off(host);
    Ring(host);
    Overflow(host);
    Rebuild(host);
    if(!NotReady(host))Check(false,"WARP gives shared fences");
    std::printf("gpu timeline: %d checks, %d failed\n",checks,failed);
    return failed ? 1 : 0;
}
