// The real and reimplemented subtree traversal, using private native DLL mapping and independent skeleton copies.
#include "../src/native_bone_update.cpp"
#include "../src/native_material.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <random>
#include <vector>
#include <d3d11.h>
#include <wrl/client.h>

namespace crew { unsigned char* image=nullptr; }

namespace {
using namespace crew;
using namespace crew::native_bones;
struct Record { unsigned char bytes[kStride]{}; };
struct Skeleton {
    unsigned char raw[0x28]{};
    explicit Skeleton(std::vector<Record>& bones) noexcept {
        edf::Put<unsigned char*>(raw,kRecords,bones.front().bytes);
        edf::Put<std::uint64_t>(raw,kCount,bones.size());
    }
};

std::vector<Record> MakeBones(int count,std::mt19937& rng) {
    std::vector<Record> result(static_cast<std::size_t>(count));
    std::uniform_real_distribution<float> number(-1.25f,1.25f);
    for(int i=0;i<count;++i) {
        auto* const bone=result[static_cast<std::size_t>(i)].bytes;
        bone[kOwnedLocally]=static_cast<unsigned char>((i%7==0) ? 2 : (i%5==0) ? 0 : 1);
        edf::Put<int>(bone,kParent,i==0 ? -1 : (i-1)/3);
        for(unsigned element=0;element<16;++element) {
            const float value=element%7==0 ? -0.0f : number(rng);
            edf::Put<float>(bone,kLocal+element*4,value);
            edf::Put<float>(bone,kWorld+element*4,number(rng));
        }
    }
    return result;
}

bool SameBranch(UpdateFn stock,UpdateFn candidate,std::vector<Record> fixture,int root,int first,int end) {
    auto* const node=fixture[static_cast<std::size_t>(root)].bytes;
    edf::Put<int>(node,kFirstChild,first);
    edf::Put<int>(node,kAfterBranch,end);
    auto changed=fixture;
    Skeleton a(fixture),b(changed);
    stock(a.raw,root);
    candidate(b.raw,root);
    return std::memcmp(fixture.data(),changed.data(),fixture.size()*sizeof(Record))==0;
}

// Compare the complete native material walk and the optimized one.
// Only the final D3D calls are replaced. Every slot update remains
// observable, including repeats separated by a different handler.
struct BindCapture {
    void** vtable;
    std::vector<std::array<std::uintptr_t,3>> events;
    template<unsigned Slot> static void Set(BindCapture* self,unsigned first,unsigned count,void** values) {
        if(count!=1)std::abort();
        self->events.push_back({Slot,first,reinterpret_cast<std::uintptr_t>(*values)});
    }
    template<unsigned Slot> static void Shader(BindCapture* self,void* value,void* classes,unsigned count) {
        if(classes || count)std::abort();
        self->events.push_back({Slot,reinterpret_cast<std::uintptr_t>(value),0});
    }
    static void Upload(BindCapture* self,void* resource,unsigned subresource,void* box,const void* src,
                       unsigned pitch,unsigned slice) {
        if(subresource || box || pitch || slice)std::abort();
        self->events.push_back({48,reinterpret_cast<std::uintptr_t>(resource),reinterpret_cast<std::uintptr_t>(src)});
    }
    static void Alter(unsigned char*,unsigned char* ctx,unsigned char* mat) {
        auto* self=edf::At<BindCapture*>(ctx,8);
        self->events.push_back({0,0,0});
        std::memset(ctx+0x990,0,5*8);
        std::memset(ctx+0xCC8,0,6*14*8);
        // An unknown handler can dirty an already bound buffer again.
        edf::At<unsigned char*>(edf::At<unsigned char*>(mat,0x38),0)[0x48]=1;
    }
    static void Other(unsigned char*,unsigned char* ctx,unsigned char*) {
        auto* self=edf::At<BindCapture*>(ctx,8);
        self->events.push_back({0,0,0});
        std::memset(ctx+0x9C8,0,6*16*8);
        std::memset(ctx+0xF68,0,6*128*8);
    }
};
bool CompareMaterials() {
    using namespace crew::material;
    if(!Matches(image))return false;
    void* methods[80]{};
    auto mock=[&](auto... slots) {
        ((methods[slots]=reinterpret_cast<void*>(&BindCapture::Set<decltype(slots)::value>)),...);
    };
    // VS, HS, DS, GS, PS, CS samplers and resource views, then CS UAV.
    mock(std::integral_constant<unsigned,26>{},std::integral_constant<unsigned,61>{},
         std::integral_constant<unsigned,65>{},std::integral_constant<unsigned,32>{},
         std::integral_constant<unsigned,10>{},std::integral_constant<unsigned,70>{},
         std::integral_constant<unsigned,25>{},std::integral_constant<unsigned,59>{},
         std::integral_constant<unsigned,63>{},std::integral_constant<unsigned,31>{},
         std::integral_constant<unsigned,8>{},std::integral_constant<unsigned,67>{},
         std::integral_constant<unsigned,68>{});
    BindCapture trace{methods,{}};
    void* other[]={nullptr,reinterpret_cast<void*>(&BindCapture::Other)};
    Byte ctx[0x3000]{},ref[sizeof(ctx)]{},mat[0x120]{},table[16]{},tech[96]{},passes[128]{};
    void* buffer[]={nullptr,image+kBuffer};
    Byte group[6][32]{},items[6][160]{},values[4][32]{};
    void* groups[]={group[0],group[1],group[2],group[3],group[4],group[5]};
    edf::Put(mat,0x78,groups);edf::Put(mat,0xB8,groups);edf::Put(mat,0xF8,groups);edf::Put(mat,0x110,table);
    edf::Put(table,8,tech);edf::Put(tech,2*32+8,passes);
    for(unsigned i=0;i<6;++i) {
        edf::Put(group[i],8,items[i]);edf::Put(group[i],16,items[i]);
        if(i==2 || i==5)edf::Put(group[i],0,1);
        for(unsigned j=0;j<4;++j) {
            edf::Put(items[i],(i>=4 ? 32+40*j : i ? 16+32*j : 8+24*j),j==1 ? nullptr : values[j]);
            for(unsigned k:{0u,8u,16u,24u})edf::Put(values[j],k,values[j]+k);
        }
    }
    std::mt19937 rng(1151330);
    for(int round=0;round<8192;++round) {
        Byte cmd[48][40]{},list[48*16]{};
        unsigned n=rng()%49;
        for(unsigned i=0;i<n;++i) {
            const unsigned kind=rng()%(round<4096 ? 4u : 6u);
            const bool writable=kind==2 || kind==5;
            const unsigned length=rng()%4==0 ? rng()%5 : 1;
            const unsigned first=rng()%((kind==0 ? 16 : writable ? 8 : 128)-length+1);
            void* vt=kind>=4 ? static_cast<void*>(buffer) : kind==3 ? static_cast<void*>(other) : image+(kind==0 ? 0x1A3C830 : 0x1A3C848);
            edf::Put(cmd[i],0,vt);edf::Put(cmd[i],8,writable ? 5u : rng()%6);
            edf::Put(cmd[i],16,kind);edf::Put(cmd[i],24,first);edf::Put(cmd[i],32,length);
            edf::Put(list,16*i,i && rng()%3==0 ? cmd[i-1] : cmd[i]);
        }
        edf::Put(passes,3*32+8,list);edf::Put(passes,3*32+24,n);
        edf::Put(ctx,8,&trace);
        std::memcpy(ref,ctx,sizeof(ctx));
        trace.events.clear();
        reinterpret_cast<MaterialFn>(image+kMaterials)(ref,mat,2,3);
        auto events=trace.events;
        trace.events.clear();
        Apply(image,ctx,mat,2,3);
        if(std::memcmp(ctx,ref,sizeof(ctx)) || events!=trace.events)return false;
    }
    return true;
}

// Compare dirty uploads, unbinds, rebinding order, forced resets and
// pointer identity with the verified handlers, including null resources.
bool CompareConstantShaderBindings() {
    using namespace crew::material;
    void* methods[80]{};
    auto constants=[&](auto... slots) {
        ((methods[slots]=reinterpret_cast<void*>(&BindCapture::Set<decltype(slots)::value>)),...);
    };
    auto shaders=[&](auto... slots) {
        ((methods[slots]=reinterpret_cast<void*>(&BindCapture::Shader<decltype(slots)::value>)),...);
    };
    constants(std::integral_constant<unsigned,7>{},std::integral_constant<unsigned,62>{},
              std::integral_constant<unsigned,66>{},std::integral_constant<unsigned,22>{},
              std::integral_constant<unsigned,16>{},std::integral_constant<unsigned,71>{});
    shaders(std::integral_constant<unsigned,60>{},std::integral_constant<unsigned,64>{},
            std::integral_constant<unsigned,23>{},std::integral_constant<unsigned,11>{},
            std::integral_constant<unsigned,9>{});
    methods[48]=reinterpret_cast<void*>(&BindCapture::Upload);
    BindCapture trace{methods,{}};
    void* other[]={nullptr,reinterpret_cast<void*>(&BindCapture::Alter)};
    Byte ctx[0x3000]{},ref[sizeof(ctx)]{},mat[0x120]{},table[16]{},tech[96]{},passes[128]{};
    Byte group[4][80]{},values[4][16]{},shader[4][16]{},models[4*0xB8]{},master[0xC0]{};
    void* groups[]={group[0],group[1],group[2],group[3]};
    edf::Put(mat,0x38,groups);edf::Put(mat,0x110,table);
    edf::Put(table,8,tech);edf::Put(tech,2*32+8,passes);
    edf::Put(mat,0,master);edf::Put(master,0xB8,models);
    for(unsigned i=0;i<4;++i) {
        edf::Put(values[i],0,values[i]+8);
        edf::Put(group[i],8,values[i]);edf::Put(group[i],0x30,group[i]+0x38);
        edf::Put(group[i],0x20,i==3 ? nullptr : values[i]);
        edf::Put(models,0x10+0xB8*i,shader[i]);
        edf::Put(shader[i],8,i==3 ? nullptr : values[i]);
    }
    edf::Put(ctx,8,&trace);
    std::mt19937 rng(1144);
    for(unsigned round=0;round<8192;++round) {
        Byte cmd[32][40]{},list[32*16]{};
        for(unsigned i=0;i<32;++i) {
            const unsigned type=rng()%8;
            void* const vt=type==0 ? static_cast<void*>(other) : image+(type<4 ? 0x1A3C7E8 : 0x1A3C818);
            edf::Put(cmd[i],0,vt);
            edf::Put<std::uint64_t>(cmd[i],8,rng()%(type<4 ? 4 : 6));
            edf::Put<std::uint64_t>(cmd[i],16,rng()%4);
            edf::Put<std::uint64_t>(cmd[i],24,rng()%14);
            edf::Put(list,i*16,i && rng()%3 ? cmd[i-1] : cmd[i]);
        }
        edf::Put(passes,3*32+8,list);edf::Put<std::uint64_t>(passes,3*32+24,32);
        for(unsigned i=0;i<3;++i)edf::Put(ctx,0x998+i*8,(rng()&1) ? nullptr : values[i]);
        unsigned char dirty[4]{},after[4]{};
        for(unsigned i=0;i<4;++i)group[i][0x48]=dirty[i]=static_cast<unsigned char>(rng()&1);
        std::memcpy(ref,ctx,sizeof(ctx));
        trace.events.clear();
        reinterpret_cast<MaterialFn>(image+kMaterials)(ref,mat,2,3);
        const auto events=trace.events;
        for(unsigned i=0;i<4;++i){after[i]=group[i][0x48];group[i][0x48]=dirty[i];}
        trace.events.clear();
        Apply(image,ctx,mat,2,3);
        for(unsigned i=0;i<4;++i)if(after[i]!=group[i][0x48])return false;
        if(std::memcmp(ctx,ref,sizeof(ctx)) || events!=trace.events)return false;
    }
    return true;
}

// Stand in for just the terminal UpdateSubresource call. The privately
// mapped game still runs its own palette kernel and upload wrappers.
struct Capture {
    void** methods;
    float* output;
    unsigned bytes;
    int calls;
    const void* input=nullptr;
    void* nested=nullptr;
    void (*during)(void*)=nullptr;
    static void __fastcall Write(Capture* self,void* resource,unsigned subresource,void* box,
                                 const void* source,unsigned pitch,unsigned slice) {
        if(self!=resource || subresource || box || pitch || slice)std::abort();
        ++self->calls;
        self->input=source;
        if(self->during) {
            const auto enter=self->during;
            self->during=nullptr;
            enter(self->nested);
        }
        if(self->output)std::memcpy(self->output,source,self->bytes);
    }
};

bool CompareUploadHistory(PaletteFn candidate,PaletteFn stock,std::mt19937& rng) {
    // Real writer and native buffer wrapper; the device call alone is
    // recorded. Compare every consumed byte, including a changed middle
    // joint that leaves the root and both ends of the palette undisturbed.
    constexpr int n=79;
    auto bones=MakeBones(n,rng);
    for(auto& bone:bones)for(unsigned i=0;i<4;++i)edf::Put<float>(bone.bytes,0x30+i*20,1.f);
    std::array<float,n*16> pose{};
    for(auto& value:pose)value=static_cast<float>(rng()%1000)/997.f;
    void* poses[]={nullptr,pose.data()};
    void* methods[49]{};
    methods[48]=reinterpret_cast<void*>(&Capture::Write);
    std::array<float,n*12> observed{},expected{};
    Capture capture{methods,observed.data(),n*48,0};
    void* context[]={nullptr,&capture};
    void* secondContext[]={nullptr,&capture};
    unsigned char skeleton[0xB8]{},holder[0x28]{};
    edf::Put<void*>(skeleton,0x50,holder);
    edf::Put<void*>(holder,0,&capture);
    edf::Put<unsigned>(holder,0x18,n*48);
    edf::Put<void*>(skeleton,kRecords,bones.data());
    edf::Put<int>(skeleton,kCount,n);
    const auto draw=[&](int calls,void* ctx) {
        candidate(skeleton,ctx,reinterpret_cast<unsigned char*>(poses),nullptr);
        PaletteAvx(bones.front().bytes,pose.data(),expected.data(),n);
        return capture.calls==calls && observed==expected;
    };
    if(!BeginPaletteView() || !draw(1,context) || !draw(1,context))return false;
    if(capture.input!=viewHistory->arena || viewHistory->used!=n*48)return false;
    pose[40*16+3]+=1.f;
    // Not every transform element affects the stored 3x4 coefficients.
    pose[40*16]+=1.f;
    if(!draw(2,context) || !draw(2,context))return false;
    edf::Put<float>(bones[37].bytes,0x30,10.f);
    if(!draw(3,context) || !draw(3,context))return false;
    stock(skeleton,context,reinterpret_cast<unsigned char*>(poses),nullptr);
    if(!draw(5,context) || !draw(5,context))return false;
    if(!draw(6,secondContext) || !draw(7,context))return false;
    edf::Put<unsigned>(holder,0x18,(n+1)*48);
    if(!draw(8,context) || !draw(9,context))return false;
    edf::Put<unsigned>(holder,0x18,n*48);
    if(!draw(10,context) || !draw(10,context))return false;
    if(BeginPaletteView() || !draw(11,context) || !draw(12,context))return false;
    EndPaletteView(false);
    if(!draw(13,context) || !BeginPaletteView() || !draw(14,context) || !draw(14,context))return false;
    if(viewHistory->stats.attempts!=2 || viewHistory->stats.duplicates!=1 || viewHistory->stats.saved!=n*48)return false;
    EndPaletteView(false);
    // The arena's capacity is a performance limit only.
    if(!BeginPaletteView())return false;
    viewHistory->used=UploadHistory::kArena;
    if(!draw(15,context) || !draw(16,context) || viewHistory->stats.full!=2)return false;
    EndPaletteView(false);
    // A nested driver call must use different storage. Its write
    // invalidates the outer cache entry before either call returns.
    if(!BeginPaletteView())return false;
    struct Nested {
        PaletteFn fn;
        unsigned char* instance;
        void* context;
        unsigned char* list;
        float* joint;
    } nested{candidate,skeleton,context,reinterpret_cast<unsigned char*>(poses),pose.data()+40*16};
    capture.nested=&nested;
    capture.during=[](void* opaque) {
        auto& state=*static_cast<Nested*>(opaque);
        const float prev=*state.joint;
        *state.joint+=9.f;
        state.fn(state.instance,state.context,state.list,nullptr);
        *state.joint=prev;
    };
    if(!draw(18,context) || viewHistory->used || viewHistory->updating || viewHistory->assembling)return false;
    if(!draw(19,context) || !draw(19,context))return false;
    EndPaletteView(false);
    // Enough space for a small live palette but not the entire native
    // staging extent: write privately, then retain only consumed bytes.
    if(!BeginPaletteView())return false;
    viewHistory->used=UploadHistory::kArena-n*48;
    if(!draw(20,context) || !draw(20,context) || viewHistory->used!=UploadHistory::kArena ||
       capture.input==viewHistory->arena+UploadHistory::kArena-n*48)return false;
    EndPaletteView(false);
    return true;
}

UploadFn RigidSite(unsigned i) {
    const auto* site=image+kRigidSites[i];
    return reinterpret_cast<UploadFn>(site+5+edf::At<std::int32_t>(site,1));
}
bool CompareRigidUploads() {
    void* methods[49]{};
    methods[48]=reinterpret_cast<void*>(&Capture::Write);
    std::array<float,16> matrix{},observed{};
    Capture capture{methods,observed.data(),64,0};
    void* ctx[]={nullptr,&capture};
    unsigned char holder[32]{},wrapper[0x28]{};
    edf::Put<void*>(wrapper,8,holder);
    edf::Put<void*>(holder,0,&capture);
    edf::Put<unsigned>(holder,0x18,64);
    if(!BeginPaletteView())return false;
    auto first=RigidSite(0),second=RigidSite(1);
    first(wrapper,ctx,matrix.data());second(wrapper,ctx,matrix.data());
    if(capture.calls!=1)return false;
    matrix[15]=-0.f;  // numeric equality is insufficient for an exact upload
    second(wrapper,ctx,matrix.data());
    if(capture.calls!=2 || std::memcmp(matrix.data(),observed.data(),64))return false;
    first(wrapper,ctx,matrix.data());
    if(capture.calls!=2)return false;
    auto alt=matrix;
    alt[7]=20.f;
    reinterpret_cast<UploadFn>(image+kUpload)(wrapper,ctx,alt.data());
    first(wrapper,ctx,matrix.data());
    if(capture.calls!=4 || std::memcmp(matrix.data(),observed.data(),64))return false;
    edf::Put<unsigned>(holder,0x18,60);
    second(wrapper,ctx,matrix.data());second(wrapper,ctx,matrix.data());
    if(capture.calls!=6 || viewHistory->rigid.duplicates!=2 || viewHistory->stats.attempts)return false;
    EndPaletteView(false);
    first(wrapper,ctx,matrix.data());
    return capture.calls==7;
}
// Exercise the native dirty check and the actual redirected call. A real
// bind is tested on WARP below. Here the binding starts and stays null.
bool CompareConstantWrites() {
    const auto apply=reinterpret_cast<material::BindFn>(image+material::kConstant);
    void* methods[49]{};
    methods[48]=reinterpret_cast<void*>(&Capture::Write);
    std::vector<float> source(16388),observed(16388);
    Capture capture{methods,observed.data(),0,0};
    unsigned char ctx[0x3000]{},effect[0x40]{},holder[32]{},group[80]{},cmd[40]{};
    void* groups[]={group};
    edf::Put(ctx,8,&capture);
    edf::Put(effect,0x38,groups);
    edf::Put(holder,0,&capture);
    edf::Put(group,8,holder);
    edf::Put(group,0x30,source.data());
    for(unsigned width:{0u,15u,16u,64u,80u,4096u,65536u,65552u}) {
        capture.bytes=width;
        capture.calls=0;
        edf::Put(holder,0x18,width);
        if(!BeginPaletteView())return false;
        const bool eligible=width && width<=65536 && !(width&15);
        unsigned expected=0;
        for(unsigned i=0;i<40;++i) {
            if(i%4==0)source[(width/8)]+=1.f;
            if(!eligible || i%4==0)++expected;
            group[0x48]=1;
            apply(cmd,ctx,effect);
            apply(cmd,ctx,effect); // clean re-application does not upload
            if(group[0x48] || capture.calls!=static_cast<int>(expected) ||
               std::memcmp(source.data(),observed.data(),width))return false;
        }
        const auto& stats=viewHistory->constants;
        if(viewHistory->used!=(eligible ? width : 0u))return false;
        if(stats.attempts!=40 || stats.eligible!=(eligible ? 40u : 0u) ||
           stats.duplicates!=40-expected || stats.saved!=(40-expected)*width)return false;
        if(eligible) {
            // A changed constant can reuse the previously committed span
            // even at capacity. Another writer retires it immediately.
            viewHistory->used=UploadHistory::kArena;
            source[0]+=3.f;
            group[0x48]=1;
            apply(cmd,ctx,effect);
            ++expected;
            if(stats.full || capture.calls!=static_cast<int>(expected) ||
               std::memcmp(source.data(),observed.data(),width))return false;
            reinterpret_cast<UploadFn>(image+kUpload)(group,ctx,source.data());
            group[0x48]=1;
            apply(cmd,ctx,effect);
            expected+=2;
            if(stats.full!=1 || capture.calls!=static_cast<int>(expected))return false;
        }
        EndPaletteView(false);
        group[0x48]=1;
        apply(cmd,ctx,effect);
        if(capture.calls!=static_cast<int>(expected)+1)return false;
    }
    std::puts("native constant writer: dirty, clean, exact bytes, changing middle, size and view boundaries");
    return true;
}
PaletteFn SkinSite(unsigned offset) {
    const auto* site=image+offset;
    if(site[0]!=0xE8 || site+5+edf::At<std::int32_t>(site,1)==image+kPalette)return nullptr;
    return reinterpret_cast<PaletteFn>(site+5+edf::At<std::int32_t>(site,1));
}
bool ComparePalettes(std::mt19937& rng) {
    if(!InstallNativePalette() || InstallNativePalette())return false;
    const auto stock=reinterpret_cast<PaletteFn>(image+kPalette);
    const PaletteFn sites[]={SkinSite(kDrawPalette),SkinSite(kOwnPalette),SkinSite(kQueuePalette)};
    for(auto fn:sites)if(!fn || !CompareUploadHistory(fn,stock,rng))return false;
    std::puts("3 skinning sites: identical bytes, alternate writer, nested write, context, nested view, overflow");
    if(!CompareRigidUploads() || !CompareConstantWrites())return false;
    const auto candidate=sites[0];
    void* methods[49]{};
    methods[48]=reinterpret_cast<void*>(&Capture::Write);
    Capture capture{methods,nullptr,0,0};
    void* context[]={nullptr,&capture};
    unsigned char skeleton[0x58]{},holder[0x28]{};
    edf::Put<void*>(skeleton,0x50,holder);
    edf::Put<void*>(holder,0,&capture);
    std::uniform_real_distribution<float> number(-2.f,2.f);
    for(int count: {-1,0,1,2,3,7,32,79,128,192,255,1024}) {
        const auto n=static_cast<std::size_t>((std::max)(1,count));
        auto bones=MakeBones(static_cast<int>(n),rng);
        std::vector<float> pose(n*16+1),original(n*12),updated(n*12);
        edf::Put<void*>(skeleton,kRecords,bones.data());
        edf::Put<int>(skeleton,kCount,count);
        void* poses[]={nullptr,pose.data()+1};
        for(int pass=0;pass<30;++pass) {
            for(auto& v:pose)v=number(rng);
            for(auto& bone:bones)for(unsigned i=0;i<16;++i)
                edf::Put<float>(bone.bytes,0x30+i*4,i%7 ? number(rng) : -0.f);
            capture.bytes=static_cast<unsigned>(n*48);
            capture.calls=0;
            capture.output=original.data();
            stock(skeleton,context,reinterpret_cast<unsigned char*>(poses),nullptr);
            if(capture.calls!=(count>0))return false;
            capture.output=updated.data();
            for(auto fn:sites) {
                capture.calls=0;
                std::fill(updated.begin(),updated.end(),123.f);
                fn(skeleton,context,reinterpret_cast<unsigned char*>(poses),nullptr);
                if(capture.calls!=(count>0) ||
                   (count>0 && std::memcmp(original.data(),updated.data(),capture.bytes)))return false;
            }
        }
        if(count!=32 && count!=192)continue;
        capture.output=nullptr;
        const auto bench=[&](PaletteFn fn) {
            const auto start=std::chrono::steady_clock::now();
            for(int i=0;i<50000;++i)fn(skeleton,context,reinterpret_cast<unsigned char*>(poses),nullptr);
            return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        };
        std::array<double,5> a{},b{};
        for(int i=0;i<5;++i) {
            if(i%2) { b[i]=bench(candidate); a[i]=bench(stock); }
            else { a[i]=bench(stock); b[i]=bench(candidate); }
        }
        std::sort(a.begin(),a.end());
        std::sort(b.begin(),b.end());
        std::printf("50,000 palettes of %d bones: %.2f -> %.2f ms (median, mock upload)\n",count,a[2],b[2]);
        edf::Put<unsigned>(holder,0x18,capture.bytes);
        auto frameBench=[&](decltype(&DrawExact) run) {
            const auto start=std::chrono::steady_clock::now();
            capture.calls=0;
            for(unsigned view=0;view<96;++view) {
                if(!BeginPaletteView())return -1.;
                for(unsigned draw=0;draw<192;++draw) {
                    pose[1]=static_cast<float>((draw+1)/2);
                    run(skeleton,context,bones.front().bytes,pose.data()+1,count);
                }
                EndPaletteView(false);
            }
            if(capture.calls!=96*97)return -1.;
            return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        };
        for(int i=0;i<5;++i) {
            if(i%2){a[i]=frameBench(DrawLive);b[i]=frameBench(DrawExact);}
            else {b[i]=frameBench(DrawExact);a[i]=frameBench(DrawLive);}
            if(a[i]<0 || b[i]<0)return false;
        }
        std::sort(a.begin(),a.end());std::sort(b.begin(),b.end());
        std::printf("18,432 world palettes x %d bones: private %.3f -> direct %.3f ms\n",count,a[2],b[2]);
    }
    return true;
}

// Additional command-line gate: native_bone_update_test EDF.dll --warp.
// Drive the actual UpdateSubresource wrapper into D3D11 and compare full
// GPU readbacks, including a native writer between two identical draws.
int WarpUploads() {
    using Microsoft::WRL::ComPtr;
    const PaletteFn draws[]={SkinSite(kDrawPalette),SkinSite(kOwnPalette),SkinSite(kQueuePalette)};
    auto stock=reinterpret_cast<PaletteFn>(image+kPalette);
    ComPtr<ID3D11Device> d;
    ComPtr<ID3D11DeviceContext> c;
    // Keep the default native-only fixture independent of D3D11 imports.
    const auto module=LoadLibraryExW(L"d3d11.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!module)return 77;
    const auto proc=GetProcAddress(module,"D3D11CreateDevice");
    decltype(&D3D11CreateDevice) create=nullptr;
    static_assert(sizeof(proc)==sizeof(create));
    std::memcpy(&create,&proc,sizeof(create));
    if(!create || FAILED(create(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,
                                &d,nullptr,&c)))return 77;
    std::mt19937 rng(773);
    unsigned compares=0,reused=0;
    for(int count:{1,4,48,79,192,1024}) {
        auto bones=MakeBones(count,rng);
        for(auto& b:bones)for(int i=0;i<4;++i)edf::Put<float>(b.bytes,0x30+i*20,1.f);
        std::vector<float> pose(16*count),expected(12*count);
        for(auto& n:pose)n=static_cast<float>(rng()%1000)/1000.f;
        D3D11_BUFFER_DESC cb{};cb.ByteWidth=count*48;cb.Usage=D3D11_USAGE_DEFAULT;cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        ComPtr<ID3D11Buffer> dest,read;
        if(FAILED(d->CreateBuffer(&cb,nullptr,&dest)))return 5;
        cb.Usage=D3D11_USAGE_STAGING;cb.CPUAccessFlags=D3D11_CPU_ACCESS_READ;cb.BindFlags=0;
        if(FAILED(d->CreateBuffer(&cb,nullptr,&read)))return 6;
        unsigned char skeleton[0xB8]{},holder[0x28]{};
        edf::Put<void*>(skeleton,0x50,holder);edf::Put<void*>(holder,0,dest.Get());edf::Put(holder,0x18,cb.ByteWidth);
        edf::Put<void*>(skeleton,kRecords,bones.data());edf::Put<int>(skeleton,kCount,count);
        void* poses[]={nullptr,pose.data()};void* context[]={nullptr,c.Get()};
        if(!BeginPaletteView())return 7;
        // Always release view ownership, including on a failed map or byte mismatch.
        struct FinishView {~FinishView(){EndPaletteView(false);}} finish;
        for(int i=0;i<50;++i) {
            if(i%5==1) {
                const float before=pose[(count/2)*16];
                pose[(count/2)*16]=before+8.f;
                stock(skeleton,context,reinterpret_cast<unsigned char*>(poses),nullptr);
                pose[(count/2)*16]=before;
            }
            if(i%5==2)pose[(count/2)*16+5]+=1.f;
            edf::Put<float*>(skeleton,0x30,pose.data());
            draws[i%3](skeleton,context,skeleton+0x28,nullptr);
            PaletteAvx(bones.front().bytes,pose.data(),expected.data(),count);
            c->CopyResource(read.Get(),dest.Get());
            D3D11_MAPPED_SUBRESOURCE bytes{};
            if(FAILED(c->Map(read.Get(),0,D3D11_MAP_READ,0,&bytes)))return 8;
            const bool ok=!std::memcmp(bytes.pData,expected.data(),cb.ByteWidth);
            c->Unmap(read.Get(),0);
            if(!ok)return 9;
            ++compares;
        }
        reused+=viewHistory->stats.duplicates;
    }
    std::printf("WARP verified %u complete palette readbacks; %u unchanged writes suppressed\n",compares,reused);
    if(compares!=300 || reused!=174)return 10;
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth=64;desc.Usage=D3D11_USAGE_DEFAULT;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> matrix,check;
    if(FAILED(d->CreateBuffer(&desc,nullptr,&matrix)))return 11;
    desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;desc.BindFlags=0;
    if(FAILED(d->CreateBuffer(&desc,nullptr,&check)))return 12;
    unsigned char wrapper[0x28]{},holder[32]{};
    edf::Put<void*>(wrapper,8,holder);
    edf::Put<void*>(holder,0,matrix.Get());
    edf::Put<unsigned>(holder,0x18,64);
    unsigned char ctx[0x3000]{};
    edf::Put(ctx,8,c.Get());
    std::array<float,16> transform{};
    if(!BeginPaletteView())return 13;
    struct EndView {~EndView(){EndPaletteView(false);}} finish;
    for(unsigned i=0;i<100;++i) {
        if(!(i%5))transform[i%16]+=1.f;
        RigidSite(i&1)(wrapper,ctx,transform.data());
        c->CopyResource(check.Get(),matrix.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if(FAILED(c->Map(check.Get(),0,D3D11_MAP_READ,0,&mapped)))return 14;
        const bool ok=std::memcmp(mapped.pData,transform.data(),64)==0;
        c->Unmap(check.Get(),0);
        if(!ok)return 15;
    }
    std::printf("WARP verified 100 rigid matrices; %u duplicate writes suppressed\n",viewHistory->rigid.duplicates);
    if(viewHistory->rigid.duplicates!=80)return 16;
    // Use the same GPU buffer for a material and a different writer.
    // A suppressed upload still has to clear dirty and bind/unbind VS
    // constants in the original slot, including a newly selected slot.
    unsigned char group[80]{},cmd[40]{},effect[0x40]{};
    void* groups[]={group};
    edf::Put(effect,0x38,groups);
    edf::Put(group,8,holder);
    edf::Put(group,0x30,transform.data());
    const auto apply=reinterpret_cast<material::BindFn>(image+material::kConstant);
    for(unsigned i=0;i<120;++i) {
        const unsigned slot=i%14;
        const bool bind=i%6!=5;
        if(i%6==0)transform[(i/6)%16]+=1.f;
        if(i%6==3) {
            auto other=transform;
            other[7]+=100.f;
            RigidSite(0)(wrapper,ctx,other.data());
        }
        edf::Put<std::uint64_t>(cmd,24,slot);
        edf::Put<void*>(group,0x20,bind ? holder : nullptr);
        group[0x48]=1;
        apply(cmd,ctx,effect);
        ComPtr<ID3D11Buffer> bound;
        c->VSGetConstantBuffers(slot,1,&bound);
        if(group[0x48] || bound.Get()!=(bind ? matrix.Get() : nullptr))return 17;
        c->CopyResource(check.Get(),matrix.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if(FAILED(c->Map(check.Get(),0,D3D11_MAP_READ,0,&mapped)))return 18;
        const bool ok=!std::memcmp(mapped.pData,transform.data(),64);
        c->Unmap(check.Get(),0);
        if(!ok)return 19;
    }
    std::printf("WARP verified 120 material constants and bindings; %u duplicate writes suppressed\n",
                viewHistory->constants.duplicates);
    return viewHistory->constants.duplicates==80 ? 0 : 20;
}

struct PoseScene {
    alignas(16) unsigned char model[0x100]{},skeleton[0xC0]{};
    std::vector<Record> bones;
    std::vector<float> pose;
    PoseScene(int n,std::mt19937& random):bones(MakeBones(n,random)),pose(16*n+4,-9.f) {
        auto range=std::uniform_real_distribution<float>(-9.f,9.f);
        for(auto& b:bones) {
            b.bytes[9]=random()%3 ? 1 : 0;
            for(unsigned j=0;j<8;++j)edf::Put<float>(b.bytes,0xF0+j*4,range(random));
        }
        edf::Put<void*>(skeleton,0,model);
        edf::Put<void*>(skeleton,kRecords,bones.data());
        edf::Put<std::uint64_t>(skeleton,kCount,n);
        edf::Put<float*>(skeleton,0x30,pose.data());
        for(unsigned i=0;i<16;++i)edf::Put<float>(skeleton,0x70+i*4,range(random));
        skeleton[0xB0]=1;
    }
};


// Execute both forms of System_RecordDraw's slot-3 loop in isolation. The
// prelude supplies the two nonvolatile cursors and the same empty-range
// branch. Neither the stock loop nor its replacement has RIP dependencies.
namespace scene {
using Slot=unsigned char*;
using Walk=void(*)(Slot const*,Slot const*);
using Visit=void(*)(Slot);
Walk CopyLoop() {
    constexpr unsigned char before[]={0x53,0x56,0x48,0x83,0xEC,0x28,0x48,0x8B,0xD9,0x48,0x8B,0xF2,
                                      0x48,0x3B,0xDE,0x74,0x12};
    constexpr unsigned char after[]={0x48,0x83,0xC4,0x28,0x5E,0x5B,0xC3};
    static_assert(sizeof(record::kLoop)==18);
    unsigned char code[sizeof before+sizeof(record::kLoop)+sizeof after];
    std::memcpy(code,before,sizeof before);
    std::memcpy(code+sizeof before,image+record::kSite,sizeof(record::kLoop));
    std::memcpy(code+sizeof before+sizeof(record::kLoop),after,sizeof after);
    return reinterpret_cast<Walk>(edf::AllocateNearCode(image,code,sizeof code));
}

struct Actor;
struct Trace {
    Walk walk;
    std::vector<Slot> order;
    std::vector<unsigned> seen;
    bool nested=false;
};
struct Actor {
    const Visit* vtable;
    Trace* trace;
    unsigned id;
};
void Alternate(Slot slot) {
    auto& a=*reinterpret_cast<Actor*>(slot);
    a.trace->seen.push_back(0x80000000u|a.id);
}
void VisitActor(Slot slot) {
    const auto& actor=*reinterpret_cast<Actor*>(slot);
    auto& t=*actor.trace;
    t.seen.push_back(actor.id);
    if(t.nested)return;
    if(actor.id==35 && t.order.size()>40)t.order[39]=t.order[40];
    // Change a future pointer, a future vtable, and a slot that was empty
    // during lookahead. All reads that decide what runs must still be live.
    if(actor.id==0 && t.order.size()>40) {
        t.order[17]=t.order[27];
        std::swap(t.order[12],t.order[37]);
        static const Visit alternate[]={nullptr,nullptr,nullptr,&Alternate};
        reinterpret_cast<Actor*>(t.order[29])->vtable=alternate;
        t.order[34]=slot;
        t.nested=true;
        t.walk(t.order.data()+5,t.order.data()+11);
        t.nested=false;
    }
}
std::vector<unsigned> Run(Walk walk,unsigned count) {
    Trace t{walk,{},{},false};
    static const Visit table[]={nullptr,nullptr,nullptr,&VisitActor};
    std::vector<Actor> actors(count);
    for(unsigned i=0;i<count;++i) {
        actors[i]={table,&t,i};
        t.order.push_back(reinterpret_cast<Slot>(&actors[i]));
    }
    if(count>40)t.order[34]=nullptr;
    t.order.push_back(nullptr);
    walk(t.order.data(),t.order.data()+count);
    return t.seen;
}

void Fail(Slot) {RaiseException(0xE1238001,0,0,nullptr);}
bool Unwind(Walk walk) {
    static const Visit table[]={nullptr,nullptr,nullptr,&Fail};
    Actor actor{table,nullptr,42};
    Slot order[128]{};
    for(auto& item:order)item=reinterpret_cast<Slot>(&actor);
    __try {walk(order,order+128);}
    __except(GetExceptionCode()==0xE1238001 ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        if(record::active || record::busy.test_and_set())return false;
        record::busy.clear();
        return true;
    }
    return false;
}
struct StreamActor {
    const Visit* vtable;
    PoseScene* scene;
    std::uint64_t visits=0;
    std::array<unsigned char,768> padding{};
};
void Sync(Slot slot) {
    auto& a=*reinterpret_cast<StreamActor*>(slot);
    ++a.visits;
    if(a.scene) {
        auto* skeleton=a.scene->skeleton;
        skeleton[0xB0]=1;
        SyncPose(skeleton);
    }
}
bool CompareStream(Walk stock,Walk candidate) {
    static const Visit table[]={nullptr,nullptr,nullptr,&Sync};
    std::mt19937 rng(1599);
    std::vector<PoseScene> poses;
    std::vector<StreamActor> actors(3072);
    std::vector<Slot> order;
    poses.reserve(768);
    for(unsigned i=0;i<actors.size();++i) {
        auto& actor=actors[i];
        actor.vtable=table;
        actor.scene=nullptr;
        if(i%4==0) {
            poses.emplace_back(8+static_cast<int>(rng()%80),rng);
            actor.scene=&poses.back();
        }
        order.push_back(reinterpret_cast<Slot>(&actor));
    }
    std::shuffle(order.begin(),order.end(),rng);
    auto run=[&](Walk fn){fn(order.data(),order.data()+order.size());};
    run(stock);
    std::vector<float> reference;
    for(auto& p:poses) {
        reference.insert(reference.end(),p.pose.begin(),p.pose.end());
        std::fill(p.pose.begin(),p.pose.end()-4,17.f);
    }
    run(candidate);
    auto ref=reference.begin();
    for(const auto& p:poses) {
        if(std::memcmp(&*ref,p.pose.data(),p.pose.size()*sizeof(float)))return false;
        ref+=p.pose.size();
    }
    auto sample=[&](Walk fn) {
        const auto begin=std::chrono::steady_clock::now();
        for(unsigned pass=0;pass<12;++pass)run(fn);
        return std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count()/12.;
    };
    std::array<double,9> a{},b{};
    for(unsigned i=0;i<a.size();++i) {
        if(i%2){a[i]=sample(stock);b[i]=sample(candidate);}
        else {b[i]=sample(candidate);a[i]=sample(stock);}
    }
    for(const auto& actor:actors)if(actor.visits!=2+12*2*a.size())return false;
    std::sort(a.begin(),a.end());std::sort(b.begin(),b.end());
    std::printf("scene slot 3: 3072 actors / 768 active poses, %.2f -> %.2f us per traversal\n",a[4],b[4]);
    return true;
}
bool CompareTrial() {
    for(unsigned scenario=0;scenario<6;++scenario) {
        record::Trial trial{};
        if(trial.Next(32).warm || !trial.Next(512).warm)return false;
        for(unsigned i=0;i<32;++i) {
            const std::size_t size=scenario==2 && i%2 ? 640 : 512;
            const auto plan=trial.Next(size);
            if(!plan.measure || plan.warm!=(i%4==1 || i%4==2))return false;
            LONGLONG ticks=10000;
            if(plan.warm) {
                if(scenario==0)ticks=i==1 ? 60000 : 9000;
                else if(scenario==1)ticks=10100;
                else if(scenario==2 || scenario==5)ticks=7000;
                else if(scenario==3)ticks=9900;
                else ticks=i%4==1 ? 8500 : 10100;
            }
            trial.Report(plan.warm,size,scenario==5 ? 1u+i : 1u,ticks);
        }
        const auto selected=trial.Next(512);
        if(selected.measure || selected.warm!=(scenario==0))return false;
        if(!trial.Next(1024).warm || !trial.Next(1024).measure)return false;
    }
    return true;
}
bool Compare(Walk stock) {
    if(!CompareTrial())return false;
    auto* const site=image+record::kSite;
    if(!stock || site[0]!=0x48 || site[1]!=0x8B || site[2]!=0xCB || site[16]!=0xFF || site[17]!=0xD0)return false;
    const auto candidate=CopyLoop();
    if(!candidate || !Unwind(&record::Walk))return false;
    for(unsigned n:{0u,1u,2u,7u,8u,9u,15u,16u,17u,31u,32u,33u,63u,64u,71u,512u,4096u,8193u}) {
        const auto a=Run(stock,n),b=Run(candidate,n);
        if(a!=b || a.size()!=n+(n>40 ? 12u : 0u))return false;
    }
    std::puts("scene slot 3: 18 native order comparisons, including nested visits and live pointer/vtable changes");
    // Time the two actual traversal paths without switching in the middle
    // of the fixture. Production chooses between them using live samples.
    auto& trial=record::history->trial;
    trial={};
    trial.enabled=true;
    trial.cooldown=512;
    trial.scale=3072;
    return CompareStream(stock,candidate);
}
} // namespace scene

bool ComparePoseSync(std::mt19937& rng) {
    const auto stockWalk=scene::CopyLoop();
    if(!InstallNativePoseSync() || InstallNativePoseSync() || !scene::Compare(stockWalk))return false;
    const auto* site=image+kSyncPose;
    if(site[0]!=0xE8 || site[sizeof(kSyncPoseCode)-1]!=0x90)return false;
    const auto updated=reinterpret_cast<SyncFn>(site+5+edf::At<std::int32_t>(site,1));
    unsigned checks=0;
    for(int n:{1,2,5,11,12,13,17,32,128,241,512,1024,1025})for(int i=0;i<100;++i) {
        PoseScene s(n,rng);
        s.model[0xF0]=i%3==1 ? 1 : 0;
        edf::Put<int>(s.model,0xF4,static_cast<int>(rng()%static_cast<unsigned>(n)));
        s.model[0x48]=i%2;
        s.skeleton[0xB0]=i%3==0 ? 0 : 1;
        if(i%7==0)for(auto& b:s.bones)b.bytes[9]=0;
        if(i%13==0)s.bones.back().bytes[9]=2;
        if(i>=70 && i<94) {
            auto* b=s.bones.back().bytes;
            b[9]=1;
            const std::uint32_t bits[]={0x80000000u,0x7F800000u,0x7FC01556u,0x00000001u};
            edf::Put<std::uint32_t>(b,kWorld+(i-70)*4,bits[i%4]);
        }
        alignas(16) unsigned char reference[sizeof(s.skeleton)];
        std::memcpy(reference,s.skeleton,sizeof(reference));
        auto pose=s.pose;
        edf::Put<float*>(reference,0x30,pose.data());
        StockSync(reference);
        updated(s.skeleton);
        edf::Put<float*>(reference,0x30,s.pose.data());
        if(std::memcmp(reference,s.skeleton,sizeof(reference)) ||
           std::memcmp(pose.data(),s.pose.data(),pose.size()*sizeof(float))) {
            std::printf("pose mismatch n=%d i=%d\n",n,i);
            return false;
        }
        ++checks;
    }
    // The native copy reads its pointers again for each record. A target
    // inside the same record or over the dirty byte must use that loop.
    for(bool header:{false,true}) {
        PoseScene s(header ? 1 : 5,rng);
        s.skeleton[0xB0]=0;
        edf::Put<unsigned char*>(s.skeleton,0x30,
            header ? s.skeleton+0x80 : s.bones.front().bytes+kWorld+16);
        alignas(16) unsigned char before[sizeof(s.skeleton)],after[sizeof(s.skeleton)];
        const auto source=s.bones;
        std::memcpy(before,s.skeleton,sizeof(before));
        StockSync(s.skeleton);
        const auto expected=s.bones;
        std::memcpy(after,s.skeleton,sizeof(after));
        std::memcpy(s.bones.data(),source.data(),source.size()*sizeof(Record));
        std::memcpy(s.skeleton,before,sizeof(before));
        updated(s.skeleton);
        if(std::memcmp(s.skeleton,after,sizeof(after)) ||
           std::memcmp(s.bones.data(),expected.data(),expected.size()*sizeof(Record)))return false;
        ++checks;
    }
    std::printf("bounds & pose: %u complete byte comparisons\n",checks);
    for(int n:{8,64,192})for(bool dirty:{true,false}) {
        std::vector<PoseScene> scenes;
        scenes.reserve(512);
        for(int i=0;i<512;++i)scenes.emplace_back(n,rng);
        auto bench=[&](SyncFn fn) {
            const auto start=std::chrono::steady_clock::now();
            for(int pass=0;pass<48;++pass)for(auto& s:scenes){s.skeleton[0xB0]=dirty ? 1 : 0;fn(s.skeleton);}
            return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        };
        std::array<double,5> original{},fast{};
        for(int i=0;i<5;++i) {
            if(i%2) {original[i]=bench(StockSync);fast[i]=bench(updated);}
            else {fast[i]=bench(updated);original[i]=bench(StockSync);}
        }
        std::sort(original.begin(),original.end());std::sort(fast.begin(),fast.end());
        std::printf("24576 pose syncs x %d bones (%s): %.3f -> %.3f ms\n",n,dirty ? "dirty" : "clean",original[2],fast[2]);
    }
    return true;
}

double Bench(UpdateFn update,std::vector<Record>& fixture) {
    Skeleton skeleton(fixture);
    const auto first=std::chrono::steady_clock::now();
    for(int i=0;i<100000;++i)update(skeleton.raw,0);
    return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-first).count();
}
}

int main(int argc,char** argv) {
    const bool warp=argc==3 && (!std::strcmp(argv[2],"--warp") || !std::strcmp(argv[1],"--warp"));
    if(warp && !std::strcmp(argv[1],"--warp"))std::swap(argv[1],argv[2]);
    if(!AvxAvailable()) {
        std::puts("SKIP: the optimized path requires OS-enabled AVX");
        return 77;
    }
    if(argc<2 || !argv[1][0] || GetFileAttributesA(argv[1])==INVALID_FILE_ATTRIBUTES) {
        std::puts("SKIP: the native comparison requires the Steam EDF.dll");
        return 77;
    }
    image=reinterpret_cast<unsigned char*>(LoadLibraryExA(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES));
    if(!image)return 1;
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
    if(nt->FileHeader.TimeDateStamp!=0x678CCB46 || InstallNativeBoneUpdate()!=std::size(kSites)) {
        std::puts("FAIL: native kernel or one of its three call sites does not match");
        return 1;
    }
    if(!CompareMaterials()){std::puts("FAIL: material pass or binding order");return 1;}
    std::puts("material pass: 8192 native comparisons ok");
    if(!CompareConstantShaderBindings()){std::puts("FAIL: constant-buffer or shader binding side effects");return 1;}
    std::puts("constants and shader pairs: 8192 native comparisons ok");
    const auto stock=reinterpret_cast<UpdateFn>(image+kUpdateBranch);
    std::array<UpdateFn,std::size(kSites)> redirects{};
    for(std::size_t i=0;i<redirects.size();++i) {
        const auto* site=image+kSites[i];
        if(site[0]!=(i==0 ? 0xE8 : 0xE9))return 1;
        redirects[i]=reinterpret_cast<UpdateFn>(site+5+edf::At<std::int32_t>(site,1));
    }
    std::mt19937 rng(20261126);
    if(!ComparePalettes(rng)) {
        std::puts("FAIL: native skin palette signatures, upload count or contents");
        return 1;
    }
    if(warp) {
        const int code=WarpUploads();
        if(code==77)std::puts("SKIP: D3D11 WARP device unavailable");
        else if(code)std::printf("FAIL: WARP palette round-trip stage %d\n",code);
        if(code)return code;
    }
    if(!ComparePoseSync(rng)) {
        std::puts("FAIL: sync call sequence, bounds or draw pose");
        return 1;
    }
    int compared=0;
    for(const auto update:redirects) {
        for(int i=0;i<300;++i) {
            const int count=3+static_cast<int>(rng()%253);
            const auto bones=MakeBones(count,rng);
            const int start=2+static_cast<int>(rng()%static_cast<unsigned>(count-2));
            if(!SameBranch(stock,update,bones,0,1,-1) || !SameBranch(stock,update,bones,1,start,count-1) ||
               !SameBranch(stock,update,bones,0,-1,-1) || !SameBranch(stock,update,bones,0,start,start)) {
                std::printf("FAIL: subtree comparison (case %d, %d bones)\n",i,count);
                return 1;
            }
            compared+=4;
        }
    }
    auto fixture=MakeBones(192,rng);
    edf::Put<int>(fixture[0].bytes,kFirstChild,1);
    edf::Put<int>(fixture[0].bytes,kAfterBranch,-1);
    auto packed=fixture;
    std::array<double,5> original{},updated{};
    for(std::size_t i=0;i<original.size();++i) {
        if(i%2) {
            updated[i]=Bench(redirects[0],packed);
            original[i]=Bench(stock,fixture);
        } else {
            original[i]=Bench(stock,fixture);
            updated[i]=Bench(redirects[0],packed);
        }
    }
    if(std::memcmp(fixture.data(),packed.data(),fixture.size()*sizeof(Record))!=0)return 1;
    std::sort(original.begin(),original.end());
    std::sort(updated.begin(),updated.end());
    std::printf("native bone update: %d byte-identical subtrees across three native call sites\n",compared);
    std::printf("100,000 updates of a 192-bone tree: %.2f -> %.2f ms (median of five runs)\n",original[2],updated[2]);
    return 0;
}
