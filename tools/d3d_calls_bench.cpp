#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <d3d11.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include "d3d_calls/calls.h"

namespace {
using namespace crew::d3dcalls;
constexpr int rounds=9, iterations=1000000;
struct Object {
    void** table;
    void* slots[kMaxSlots];
};
HRESULT STDMETHODCALLTYPE Query(Object*,REFIID,void** out) {
    *out=nullptr;
    return E_NOINTERFACE;
}
void STDMETHODCALLTYPE Draw(Object*,UINT,UINT) {}

__declspec(noinline) __declspec(code_seg(".thin")) void Run(ID3D11DeviceContext* context) {
    for(int i=0;i<iterations;++i) context->Draw(3,0);
}

Options ThinOptions() {
    auto* base=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS*>(base+dos->e_lfanew);
    auto* section=IMAGE_FIRST_SECTION(nt);
    for(unsigned i=0;i<nt->FileHeader.NumberOfSections;++i,++section) {
        if(std::memcmp(section->Name,".thin",6)==0) {
            auto* start=base+section->VirtualAddress;
            return {Mode::count,start,start+section->Misc.VirtualSize};
        }
    }
    return {};
}
}  // namespace

int main() {
    DWORD_PTR mask{},systemMask{};
    if(!GetProcessAffinityMask(GetCurrentProcess(),&mask,&systemMask) || !mask ||
       !SetThreadAffinityMask(GetCurrentThread(),mask&(~mask+1))) return 1;
    LARGE_INTEGER freq{};
    if(!QueryPerformanceFrequency(&freq)) return 1;
    Object device{},context{};
    device.table=device.slots;
    context.table=context.slots;
    device.slots[0]=context.slots[0]=reinterpret_cast<void*>(&Query);
    context.slots[13]=reinterpret_cast<void*>(&Draw);
    auto* dev=reinterpret_cast<ID3D11Device*>(&device);
    auto* ctx=reinterpret_cast<ID3D11DeviceContext*>(&context);
    const Options options[]={{},{Mode::count},ThinOptions(),{Mode::time}};
    if(!options[2].wrappersBegin) return 1;
    double times[4][rounds]{};
    for(int round=0;round<rounds;++round) {
        for(int j=0;j<4;++j) {
            const int kind=(round+j)%4;
            if(kind && Attach(dev,ctx,options[kind])!=AttachResult::ok) return 1;
            LARGE_INTEGER begin{},end{};
            QueryPerformanceCounter(&begin);
            Run(ctx);
            QueryPerformanceCounter(&end);
            times[kind][round]=static_cast<double>(end.QuadPart-begin.QuadPart)*1e9/
                static_cast<double>(freq.QuadPart)/iterations;
            if(kind) {
                Sample row{};
                if(Snapshot(&row,1)!=1 || row.count!=iterations || (kind==2 && (!row.caller ||
                   ReadHealth().unresolvedFrames))) return 1;
                DetachForTest();
            }
        }
    }
    const char* names[]={"bare","count","count+thin","time"};
    const double limits[]={0,12,25,15};
    std::printf("D3D11 Draw, %d rounds x %d calls, single core\n",rounds,iterations);
    for(int i=0;i<4;++i) {
        std::sort(times[i],times[i]+rounds);
        const double ns=times[i][rounds/2],delta=ns-times[0][rounds/2];
        std::printf("%-10s median %7.3f ns  delta %+7.3f ns%s\n",names[i],ns,delta,
                    delta>limits[i] ? "  OVER" : "");
    }
    return 0;
}
