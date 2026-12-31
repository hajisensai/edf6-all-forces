#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <d3d11_4.h>
#include <wrl/client.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>
#include "d3d_calls/table.h"

namespace {
using namespace crew::d3dcalls;
using Microsoft::WRL::ComPtr;
unsigned checks{};
#define CHECK(expr) do { if(!(expr)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#expr); std::exit(1); } ++checks; } while(false)

void CheckOptions() {
    CHECK(Attach(nullptr,nullptr,{})==AttachResult::off);
    CHECK(Attach(nullptr,nullptr,{Mode::count})==AttachResult::nullArgument);
    CHECK(!FramePresented());
    CHECK(Snapshot(nullptr,0)==0);
    CHECK(std::strcmp(MethodName(kDevice,kDeviceSlots),"?")==0);
    CHECK(std::strcmp(MethodName(kContext,kContextSlots),"?")==0);
    CHECK(std::strcmp(MethodName(kIfaces,0),"?")==0);
}

using Samples=std::vector<Sample>;
Samples Read() {
    Samples data(Snapshot(nullptr,0));
    CHECK(Snapshot(data.data(),data.size())==data.size());
    return data;
}

std::uint64_t Total(const Samples& data,unsigned iface,const char* name) {
    std::uint64_t count=0;
    for(const auto& r:data) {
        if(r.iface==iface && !std::strcmp(MethodName(iface,r.slot),name)) count+=r.count;
    }
    return count;
}

const void* Vptr(const void* object) {
    const void* table;
    std::memcpy(&table,object,sizeof(table));
    return table;
}

using Pixels=std::vector<unsigned char>;
Pixels Sequence(ID3D11Device* device,ID3D11DeviceContext* context) {
    ComPtr<ID3D11Buffer> vertex,constant;
    D3D11_BUFFER_DESC buffer{};
    buffer.ByteWidth=64;
    buffer.BindFlags=D3D11_BIND_VERTEX_BUFFER;
    CHECK(SUCCEEDED(device->CreateBuffer(&buffer,nullptr,&vertex)));
    buffer.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    buffer.Usage=D3D11_USAGE_DYNAMIC;
    buffer.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
    CHECK(SUCCEEDED(device->CreateBuffer(&buffer,nullptr,&constant)));
    D3D11_TEXTURE2D_DESC texture{};
    texture.Width=texture.Height=256;
    texture.ArraySize=texture.MipLevels=texture.SampleDesc.Count=1;
    texture.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    texture.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target,staging;
    ComPtr<ID3D11RenderTargetView> view;
    CHECK(SUCCEEDED(device->CreateTexture2D(&texture,nullptr,&target)));
    CHECK(SUCCEEDED(device->CreateRenderTargetView(target.Get(),nullptr,&view)));
    texture.BindFlags=0;
    texture.Usage=D3D11_USAGE_STAGING;
    texture.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    CHECK(SUCCEEDED(device->CreateTexture2D(&texture,nullptr,&staging)));
    ComPtr<ID3D11Query> query;
    const D3D11_QUERY_DESC desc{D3D11_QUERY_OCCLUSION,0};
    CHECK(SUCCEEDED(device->CreateQuery(&desc,&query)));
    const float color[]={0.25f,0.5f,0.75f,1.f};
    for(int i=0;i<3;++i) context->ClearRenderTargetView(view.Get(),color);
    D3D11_MAPPED_SUBRESOURCE map{};
    for(int i=0;i<5;++i) {
        CHECK(SUCCEEDED(context->Map(constant.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map)));
        std::memset(map.pData,i,buffer.ByteWidth);
        context->Unmap(constant.Get(),0);
    }
    const D3D11_VIEWPORT viewport{0,0,256,256,0,1};
    for(int i=0;i<7;++i) context->RSSetViewports(1,&viewport);
    context->Begin(query.Get());
    for(int i=0;i<11;++i) context->Draw(3,0);
    context->End(query.Get());
    UINT64 value{};
    CHECK(SUCCEEDED(context->GetData(query.Get(),&value,sizeof(value),0)));
    context->CopyResource(staging.Get(),target.Get());
    context->Flush();
    context->ClearState();
    if(ReadHealth().deviceVersion>=0) {
        const auto data=Read();
        CHECK(Total(data,kDevice,"CreateBuffer")==2);
        CHECK(Total(data,kDevice,"CreateTexture2D")==2);
        CHECK(Total(data,kDevice,"CreateRenderTargetView")==1);
        CHECK(Total(data,kDevice,"CreateQuery")==1);
        CHECK(Total(data,kContext,"ClearRenderTargetView")==3);
        CHECK(Total(data,kContext,"Map")==5);
        CHECK(Total(data,kContext,"Unmap")==5);
        CHECK(Total(data,kContext,"RSSetViewports")==7);
        CHECK(Total(data,kContext,"Draw")==11);
        CHECK(Total(data,kContext,"Begin")==1);
        CHECK(Total(data,kContext,"End")==1);
        CHECK(Total(data,kContext,"GetData")==1);
        CHECK(Total(data,kContext,"CopyResource")==1);
        CHECK(Total(data,kContext,"Flush")==1);
        CHECK(Total(data,kContext,"ClearState")==1);
    }
    CHECK(SUCCEEDED(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&map)));
    Pixels pixels(256*256*4);
    for(unsigned y=0;y<256;++y) {
        std::memcpy(pixels.data()+y*1024,static_cast<unsigned char*>(map.pData)+y*map.RowPitch,1024);
    }
    context->Unmap(staging.Get(),0);
    return pixels;
}

void StateChanges(ID3D11Device* device,ID3D11DeviceContext* context) {
    ComPtr<ID3D11Device1> device1;
    ComPtr<ID3D11DeviceContext1> ctx;
    ComPtr<ID3D11Multithread> multi;
    CHECK(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&device1))));
    CHECK(SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&ctx))));
    CHECK(SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&multi))));
    const auto level=device->GetFeatureLevel();
    ComPtr<ID3DDeviceContextState> state;
    CHECK(SUCCEEDED(device1->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,
                                                     __uuidof(ID3D11Device),nullptr,&state)));
    const BOOL initial=multi->GetMultithreadProtected();
    for(unsigned round=1;round<=10;++round) {
        context->ClearState();
        multi->SetMultithreadProtected(round%2 ? !initial : initial);
        ComPtr<ID3DDeviceContextState> previous;
        ctx->SwapDeviceContextState(state.Get(),&previous);
        for(unsigned j=0;j<1000;++j) {
            context->IASetPrimitiveTopology(j%2 ? D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST :
                                                  D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
            context->Draw(3,0);
        }
        ctx->SwapDeviceContextState(previous.Get(),nullptr);
        CHECK(FramePresented());
        CHECK(ReadHealth().vptrLost==0);
        const auto data=Read();
        CHECK(Total(data,kContext,"Draw")==11+round*1000);
        CHECK(Total(data,kContext,"IASetPrimitiveTopology")==round*1000);
        CHECK(Total(data,kContext,"ClearState")==1+round);
        CHECK(Total(data,kContext,"SwapDeviceContextState")==2*round);
    }
    CHECK(ReadHealth().frames==10);
    CHECK(ReadHealth().presentThread==0);
}

template<class Interface> void CheckVersion(ID3D11DeviceContext* context,unsigned version) {
    ComPtr<Interface> other;
    const auto hr=context->QueryInterface(IID_PPV_ARGS(&other));
    if(version>static_cast<unsigned>(ReadHealth().contextVersion)) {
        CHECK(hr==E_NOINTERFACE);
        return;
    }
    CHECK(SUCCEEDED(hr));
    CHECK(other.Get()==context);
    other->Draw(3,0);
    CHECK(Total(Read(),kContext,"Draw")==10011+version);
}

void CheckWorkers(ID3D11Device* device) {
    auto worker=[device] {
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth=64;
        desc.BindFlags=D3D11_BIND_VERTEX_BUFFER;
        for(unsigned i=0;i<1000;++i) {
            ComPtr<ID3D11Buffer> buffer;
            if(FAILED(device->CreateBuffer(&desc,nullptr,&buffer))) {
                std::fprintf(stderr,"line %d: worker CreateBuffer failed\n",__LINE__);
                std::exit(1);
            }
        }
    };
    std::thread a(worker),b(worker);
    a.join();
    b.join();
    const auto data=Read();
    std::uint64_t counts[kThreads]{};
    for(const auto& r:data) {
        if(r.iface==kDevice && r.slot==3) counts[r.thread]+=r.count;
        CHECK(!r.samples && !r.ticks && !r.maxTicks);
    }
    // The second worker takes over the first one's table when they do not overlap.
    CHECK(counts[0]==2 && counts[1]+counts[2]==2000);
    CHECK(Total(data,kDevice,"CreateBuffer")==2002);
}

// Each mission load starts about ninety threads, in bursts, that create buffers and exit.
void ShortThreads(ID3D11Device* device) {
    constexpr unsigned missions=3,bursts=12,burst=8,buffers=20;
    const auto before=Total(Read(),kDevice,"CreateBuffer");
    for(unsigned mission=1;mission<=missions;++mission) {
        for(unsigned i=0;i<bursts;++i) {
            std::vector<std::thread> threads;
            for(unsigned j=0;j<burst;++j) threads.emplace_back([device] {
                D3D11_BUFFER_DESC desc{};
                desc.ByteWidth=64;
                desc.BindFlags=D3D11_BIND_VERTEX_BUFFER;
                for(unsigned k=0;k<buffers;++k) {
                    ComPtr<ID3D11Buffer> buffer;
                    if(FAILED(device->CreateBuffer(&desc,nullptr,&buffer))) std::abort();
                }
            });
            for(auto& thread:threads) thread.join();
        }
        CHECK(ReadHealth().lostThreads==0 && LostCalls(kDevice,3)==0);
        CHECK(Total(Read(),kDevice,"CreateBuffer")==before+mission*bursts*burst*buffers);
    }
    for(const auto& r:Read()) CHECK(r.thread<=burst);
}

void Warp() {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    CHECK(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,
                                     &device,nullptr,&context)));
    const auto reference=Sequence(device.Get(),context.Get());
    CHECK(reference[0]==64 && reference[1]==128 && reference[2]==191 && reference[3]==255);
    const auto* dv=Vptr(device.Get());
    const auto* cv=Vptr(context.Get());
    CHECK(Attach(device.Get(),context.Get(),{Mode::count})==AttachResult::ok);
    CHECK(ReadHealth().deviceVersion>=1);
    CHECK(ReadHealth().contextVersion>=1);
    CHECK(Vptr(device.Get())!=dv && Vptr(context.Get())!=cv);
    CHECK(Attach(device.Get(),context.Get(),{Mode::count})==AttachResult::alreadyAttached);
    CHECK(EmptyTicks()==0);
    CHECK(Sequence(device.Get(),context.Get())==reference);
    StateChanges(device.Get(),context.Get());
    CheckVersion<ID3D11DeviceContext1>(context.Get(),1);
    CheckVersion<ID3D11DeviceContext2>(context.Get(),2);
    CheckVersion<ID3D11DeviceContext3>(context.Get(),3);
    CheckVersion<ID3D11DeviceContext4>(context.Get(),4);
    CheckWorkers(device.Get());
    ShortThreads(device.Get());
    CHECK(ReadHealth().lostThreads==0 && ReadHealth().lostRows==0);
    DetachForTest();
    CHECK(Vptr(device.Get())==dv && Vptr(context.Get())==cv);
    CHECK(!FramePresented() && !ReadHealth().frames && Snapshot(nullptr,0)==0);
}

struct Fake {
    void** table;
    void* slots[kMaxSlots]{};
    unsigned last{};
    std::uintptr_t values[12]{};
    Fake* alternate{};
    unsigned releases{};

    Fake():table(slots) {
        slots[0]=reinterpret_cast<void*>(&Query);
        slots[2]=reinterpret_cast<void*>(&Release);
    }
    static HRESULT STDMETHODCALLTYPE Query(Fake* self,REFIID iid,void** out) {
        *out=(self->alternate && iid==__uuidof(ID3D11Device5)) ? self->alternate : self;
        return S_OK;
    }
    static ULONG STDMETHODCALLTYPE Release(Fake* self) {
        ++self->releases;
        return 1;
    }
    ID3D11Device* Device() { return reinterpret_cast<ID3D11Device*>(this); }
    ID3D11DeviceContext* Context() { return reinterpret_cast<ID3D11DeviceContext*>(this); }
};

struct Pair {
    Fake device,context;
    AttachResult Install(Options options={Mode::count}) {
        return Attach(device.Device(),context.Context(),options);
    }
};

const GUID token{23,0,0,{}};
template<class T> T Argument(unsigned index) {
    if constexpr(std::is_reference_v<T>) return token;
    else if constexpr(std::is_pointer_v<T>) return reinterpret_cast<T>(0x100000000ULL+index*16);
    else return static_cast<T>(index+1);
}

template<class T> std::uintptr_t Value(T value) {
    if constexpr(std::is_reference_v<T>) return reinterpret_cast<std::uintptr_t>(&value);
    else if constexpr(std::is_pointer_v<T>) return reinterpret_cast<std::uintptr_t>(value);
    else return static_cast<std::uintptr_t>(value);
}

// Member types keep FP registers, reference arguments and short arities honest.
template<unsigned S,class Method> struct Public;
template<unsigned S,class R,class C,class... A> struct Public<S,R(STDMETHODCALLTYPE C::*)(A...)> {
    static R STDMETHODCALLTYPE Record(Fake* self,A... args) {
        self->last=S;
        unsigned index=0;
        ((self->values[index++]=Value<A>(args)),...);
        if constexpr(!std::is_void_v<R>) return static_cast<R>(1);
    }
    template<std::size_t... J> static void Verify(Fake& object,std::index_sequence<J...>) {
        object.last=kMaxSlots;
        std::memset(object.values,0,sizeof(object.values));
        object.slots[S]=reinterpret_cast<void*>(&Record);
        const auto fn=reinterpret_cast<decltype(&Record)>(object.table[S]);
        if constexpr(std::is_void_v<R>) fn(&object,Argument<A>(J)...);
        else CHECK(fn(&object,Argument<A>(J)...)==static_cast<R>(1));
        CHECK(object.last==S);
        CHECK(((object.values[J]==Value<A>(Argument<A>(J))) && ...));
    }
    static void Test(Fake& object) { Verify(object,std::index_sequence_for<A...>{}); }
};

template<unsigned S,class T> void VerifyPublic(Fake& object,T) { Public<S,T>::Test(object); }
// IUnknown also supplies a convenience overload in C++.
template<unsigned S> void VerifyPublic(Fake& object,HRESULT (STDMETHODCALLTYPE IUnknown::*method)(REFIID,void**)) {
    Public<S,decltype(method)>::Test(object);
}

template<unsigned S> std::uintptr_t STDMETHODCALLTYPE Private(Fake* self,std::uintptr_t a,std::uintptr_t b,
    std::uintptr_t c,std::uintptr_t d,std::uintptr_t e,std::uintptr_t f) {
    self->last=S;
    const std::uintptr_t values[]={a,b,c,d,e,f};
    std::memcpy(self->values,values,sizeof(values));
    return 0x1234567800000000ULL+S;
}

template<unsigned Base,std::size_t... J> void Tail(Fake& object,std::index_sequence<J...>) {
    void* targets[]={reinterpret_cast<void*>(&Private<Base+J>)...};
    const std::uintptr_t args[]={11,22,33,44,0x100000005ULL,0x200000006ULL};
    for(unsigned i=0;i<kTailSlots;++i) {
        const unsigned s=Base+i;
        object.slots[s]=targets[i];
        const auto fn=reinterpret_cast<decltype(&Private<0>)>(object.table[s]);
        CHECK(fn(&object,args[0],args[1],args[2],args[3],args[4],args[5])==0x1234567800000000ULL+s);
        CHECK(object.last==s && !std::memcmp(object.values,args,sizeof(args)));
    }
    for(unsigned i=Base+kTailSlots;i<kMaxSlots;++i) CHECK(!object.table[i]);
}

void STDMETHODCALLTYPE DrawA(Fake* self,UINT,UINT) { self->last=1; }
void STDMETHODCALLTYPE DrawB(Fake* self,UINT,UINT) { self->last=2; }

void AllSlots() {
    Pair p;
    Fake alternate;
    p.device.alternate=&alternate;
    CHECK(p.Install()==AttachResult::otherPointer);
    CHECK(p.device.table==p.device.slots && p.context.table==p.context.slots);
    CHECK(alternate.releases==1 && !p.device.releases && !p.context.releases);
    p.device.alternate=nullptr;
    const unsigned char span[kWrapperSpan+1]{};
    CHECK(p.Install({Mode::count,span,span+sizeof(span)})==AttachResult::badOptions);
    CHECK(p.Install({Mode::count,span+1,span})==AttachResult::badOptions);
    CHECK(p.Install({Mode::count,span,span+kWrapperSpan})==AttachResult::ok);
    CHECK(p.device.releases==1 && p.context.releases==1);
    CHECK(ReadHealth().deviceVersion==5 && ReadHealth().contextVersion==4);
    p.context.slots[13]=reinterpret_cast<void*>(&DrawA);
    p.context.Context()->Draw(3,0);
    CHECK(p.context.last==1);
    p.context.slots[13]=reinterpret_cast<void*>(&DrawB);
    p.context.Context()->Draw(3,0);
    CHECK(p.context.last==2);
#define VERIFY_DEVICE(s,name) VerifyPublic<s>(p.device,&ID3D11Device5::name);
#define VERIFY_CONTEXT(s,name) VerifyPublic<s>(p.context,&ID3D11DeviceContext4::name);
    EDF6_D3D_DEVICE_METHODS(VERIFY_DEVICE)
    EDF6_D3D_CONTEXT_METHODS(VERIFY_CONTEXT)
#undef VERIFY_DEVICE
#undef VERIFY_CONTEXT
    Tail<kDeviceSlots>(p.device,std::make_index_sequence<kTailSlots>{});
    Tail<kContextSlots>(p.context,std::make_index_sequence<kTailSlots>{});
    const auto data=Read();
    std::uint64_t totals[kIfaces][kMaxSlots]{};
    for(const auto& r:data) {
        CHECK(r.samples==0 && r.ticks==0 && r.maxTicks==0);
        totals[r.iface][r.slot]+=r.count;
    }
    for(unsigned i=0;i<kMaxSlots;++i) {
        CHECK(totals[kDevice][i]==(i<kDeviceSlots ? 1u : 0u));
        CHECK(totals[kContext][i]==(i==13 ? 3u : i<kContextSlots ? 1u : 0u));
    }
    Sample first{};
    CHECK(Snapshot(&first,1)==data.size() && first.site==data.front().site);
    p.context.table=p.context.slots;
    CHECK(!FramePresented());
    CHECK(ReadHealth().vptrLost==1 && p.context.table==p.context.slots);
    DetachForTest();
    CHECK(!ReadHealth().vptrLost && p.device.table==p.device.slots);
}

volatile unsigned sink{};
using Wrapper=void (*)(ID3D11DeviceContext*);
#define THIN __declspec(noinline) __declspec(code_seg(".thin")) void
THIN Small(ID3D11DeviceContext* c) {
    c->Draw(3,0);
    sink=1;
}
__declspec(noinline) void Touch(volatile unsigned char* p,unsigned size) {
    p[0]=7;
    p[size-1]=9;
}
#define LOCAL_WRAPPER(name,size) THIN name(ID3D11DeviceContext* c) { \
    volatile unsigned char bytes[size]; \
    Touch(bytes,size); \
    c->Draw(3,0); \
    sink=bytes[0]+bytes[size-1]; \
}
LOCAL_WRAPPER(Medium,0x40)
LOCAL_WRAPPER(Large,0x400)
#undef LOCAL_WRAPPER

THIN Saved(ID3D11DeviceContext* c) {
    const unsigned a=sink,b=sink,d=sink,e=sink,f=sink;
    c->Draw(3,0);
    sink=a;
    sink=b;
    sink=d;
    sink=e;
    sink=f;
}
THIN Dynamic(ID3D11DeviceContext* c) {
    const unsigned n=64+(sink&127);
    auto* bytes=static_cast<volatile unsigned char*>(_alloca(n));
    Touch(bytes,n);
    c->Draw(3,0);
    sink=bytes[0];
}
THIN Layer2(ID3D11DeviceContext* c) { Small(c); sink=2; }
THIN Layer3(ID3D11DeviceContext* c) { Layer2(c); sink=3; }
THIN Layer4(ID3D11DeviceContext* c) { Layer3(c); sink=4; }
THIN Layer5(ID3D11DeviceContext* c) { Layer4(c); sink=5; }
#undef THIN

__declspec(noinline) void CallerA(Wrapper wrapper,ID3D11DeviceContext* c) { wrapper(c); sink=10; }
__declspec(noinline) void CallerB(Wrapper wrapper,ID3D11DeviceContext* c) { wrapper(c); sink=20; }

template<class F> bool Inside(const void* address,F fn) {
    DWORD64 base{};
    const auto* entry=RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(fn),&base,nullptr);
    const auto pc=reinterpret_cast<DWORD64>(address);
    return entry && pc>=base+entry->BeginAddress && pc<base+entry->EndAddress;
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

void Wrappers() {
    Pair p;
    p.context.slots[13]=reinterpret_cast<void*>(&DrawA);
    const auto options=ThinOptions();
    CHECK(options.wrappersBegin && p.Install(options)==AttachResult::ok);
    auto* c=p.context.Context();
    const Wrapper wrappers[]={Small,Medium,Large,Saved,Layer2};
    for(auto wrapper:wrappers) {
        CallerA(wrapper,c);
        CallerB(wrapper,c);
    }
    CallerA(Layer5,c);
    for(int i=0;i<3;++i) CallerB(Dynamic,c);
    c->Draw(3,0);
    const auto data=Read();
    unsigned a=0,b=0,capped=0,unknown=0,direct=0;
    for(const auto& r:data) {
        CHECK(r.slot==13 && r.iface==kContext);
        if(!r.caller) {
            CHECK(r.count==1 && (r.site<options.wrappersBegin || r.site>=options.wrappersEnd));
            ++direct;
            continue;
        }
        CHECK(r.site>=options.wrappersBegin && r.site<options.wrappersEnd);
        if(Inside(r.caller,&CallerA) || Inside(r.caller,&CallerB)) {
            CHECK(r.count==(Inside(r.site,&Small) ? 2u : 1u));
            if(Inside(r.caller,&CallerA)) ++a;
            else ++b;
        } else if(Inside(r.caller,&Layer5)) {
            CHECK(Inside(r.site,&Small) && r.count==1);
            ++capped;
        } else {
            CHECK(Inside(r.site,&Dynamic) && r.caller==reinterpret_cast<void*>(1) && r.count==3);
            ++unknown;
        }
    }
    CHECK(a==4 && b==4 && capped==1 && unknown==1 && direct==1);
    CHECK(ReadHealth().unresolvedFrames==1);
    DetachForTest();
    CHECK(ReadHealth().unresolvedFrames==0);
}

void STDMETHODCALLTYPE EmptyDraw(Fake*,UINT,UINT) {}
void STDMETHODCALLTYPE EmptyFlush(Fake*) {}

void Sampling() {
    Pair p;
    p.context.slots[13]=reinterpret_cast<void*>(&EmptyDraw);
    p.context.slots[111]=reinterpret_cast<void*>(&EmptyFlush);
    CHECK(p.Install({Mode::time})==AttachResult::ok);
    auto* c=p.context.Context();
    for(unsigned i=0;i<100000;++i) c->Draw(3,0);
    for(unsigned i=0;i<100;++i) c->Flush();
    const auto data=Read();
    CHECK(data.size()==2);
    for(const auto& r:data) {
        if(r.slot==13) CHECK(r.count==100000 && r.samples>=1200 && r.samples<=2100);
        else CHECK(r.slot==111 && r.count==100 && r.samples==r.count);
    }
    // The first call of a new thread is slow and must not be timed every time.
    const auto samples=[] {
        std::uint64_t sum=0;
        for(const auto& r:Read()) if(r.slot==13) sum+=r.samples;
        return sum;
    };
    const auto before=samples();
    for(unsigned i=0;i<640;++i) std::thread([c] { c->Draw(3,0); }).join();
    CHECK(samples()-before<60);
    DetachForTest();
    CHECK(EmptyTicks()==0);
}

void Overflow() {
    Pair p;
    CHECK(p.Install()==AttachResult::ok);
    for(unsigned i=0;i<5000;++i) Find(kContext,13,42,2+i);
    const auto lost=LostCalls(kContext,13);
    CHECK(lost>0 && ReadHealth().lostRows==lost);
    CHECK(Total(Read(),kContext,"Draw")+lost==5000);
    DetachForTest();
    CHECK(!LostCalls(kContext,13) && !ReadHealth().lostRows);
}

void ThreadLimit() {
    Pair p;
    p.context.slots[13]=reinterpret_cast<void*>(&EmptyDraw);
    CHECK(p.Install()==AttachResult::ok);
    // The main thread keeps its table, so four of these find none.
    constexpr unsigned workers=kThreads+3,perThread=100;
    auto* const c=p.context.Context();
    const auto draw=[c] { for(unsigned i=0;i<perThread;++i) c->Draw(3,0); };
    std::atomic<unsigned> drawn{};
    std::atomic<bool> release{},again{};
    std::vector<std::thread> threads;
    std::thread waiting;
    for(unsigned i=0;i<workers;++i) threads.emplace_back([&] {
        draw();
        ++drawn;
        while(!release) std::this_thread::yield();
    });
    while(drawn<workers) std::this_thread::yield();
    waiting=std::thread([&] {
        draw();
        ++drawn;
        while(!again) std::this_thread::yield();
        draw();
    });
    while(drawn<=workers) std::this_thread::yield();
    CHECK(ReadHealth().lostThreads==5 && ReadHealth().lostRows==0);
    CHECK(LostCalls(kContext,13)==5*perThread);
    release=true;
    for(auto& thread:threads) thread.join();
    // A thread that started without a table gets one once others have exited.
    again=true;
    waiting.join();
    for(unsigned i=0;i<3*kThreads;++i) std::thread(draw).join();
    CHECK(ReadHealth().lostThreads==5 && LostCalls(kContext,13)==5*perThread);
    CHECK(Total(Read(),kContext,"Draw")==(workers-4+1+3*kThreads)*perThread);
    DetachForTest();
}
}  // namespace

int main() {
    CheckOptions();
    AllSlots();
    Warp();
    Wrappers();
    Sampling();
    Overflow();
    ThreadLimit();
    std::printf("d3d_calls: %u checks\n",checks);
    return 0;
}
