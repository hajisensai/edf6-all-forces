#include "hd_stream_logic.h"
#include "hd_stream_layout.h"
#include "hd_stream_pool.h"
#include "hd_stream_scratch.h"
#include <thread>
#include <Windows.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <vector>

using namespace crew::hdstream;
namespace {
int tests=0;
void Check(bool condition,const char* message) {
    if(!condition) {std::fprintf(stderr,"FAIL: %s\n",message);std::exit(1);}
    ++tests;
}
void Names() {
    Check(!PollDelay(false,1,0) && !PollDelay(true,0,1) && !PollDelay(true,16,1),"ordinary waits and paused worker untouched");
    Check(PollDelay(true,1,0)==2000 && PollDelay(true,1,4)==10000,"bounded active poll with slow storage backoff");
    Check(Priority(L"APP:\\OBJECT\\EDF41_P_WINGDIVER.MRAB",L"head-df.dds")==Class::actor,"battle outfit");
    Check(Priority(L"app:/OBJECT/P605_RANGER.MRAB",L"")==Class::actor,"base ranger");
    Check(Priority(L"app:/object/P508_AIRRADER.MRAB",L"")==Class::actor,"EDF5 air raider");
    Check(Priority(L"app:/weapon/ABC/WING_GUN.rab",L"")==Class::weapon,"equipped weapon");
    Check(Priority(L"app:/Map/STREAM/FIELD.RAB",L"afswtex_normal.dds")==Class::ground,"private terrain");
    Check(Priority(L"MAP/IG_HEIGEN601.RAB",L"ig_heigen601_color.dds")==Class::ground,"native terrain");
    Check(Priority(L"MAP/IG_HEIGEN601.RAB",L"prop_normal.dds")==Class::other,"normal not part of the terrain array");
    Check(Priority(L"MAP/NW_DANTI01.RAB",L"nw_fld_SyadouHakusenMK03_NT.dds")==Class::ground,"native road marking mask");
    Check(Priority(L"MAP/NW_DANTI01.RAB",L"nw_fld_SyadouAsphaltNM03_NT.dds")==Class::ground,"native street normal");
    Check(Priority(L"MAP/NW_DANTI01.RAB",L"nw_hou_WallNM04.dds")==Class::front,"residential facade normal");
    Check(Priority(L"MAP/NW_DANTI01.RAB",L"ym_NDanchi_Panel02_DF.dds")==Class::front,"residential panel");
    Check(Priority(L"MAP/NW_DANTI01.RAB",L"sk_Win005-df.dds")==Class::front,"window detail");
    Check(Priority(L"MAP/NW_DANTI01.RAB",L"dan_nw_koujinfo_df01.dds")==Class::front,"near apartment");
    Check(Priority(L"MAP/NW_DANTI01.RAB",L"com_nw_dirtconcdf01.dds")==Class::front,"concrete");
    Check(Priority(L"MAP/NW_DANTI01.RAB",L"ig_farcity_wall_df.dds")==Class::other,"distant skyline");
    Check(Priority(L"MAP/NW_DANTI01.RAB",L"dan_nw_olddanti_lod_df01.dds")==Class::other,"building lod");
    Check(Priority(L"app:/OBJECT/EDF6VC_AIRCRAFT.MRAB",L"bomber501_df.dds")==Class::other,"unoccupied aircraft");
    Check(Priority(L"",L"")==Class::other,"zero length");
}
void Trial(const std::vector<Class>& tags,Workspace& w) {
    std::vector<Node> cells(tags.size());
    Node head{};
    head.prev=head.next=&head;
    Queue q{&head,tags.size()};
    std::vector<Node*> expected;
    for(auto& p:cells) {
        p={&head,head.prev,&p,&p};
        head.prev->next=&p;head.prev=&p;
        expected.push_back(&p);
    }
    const auto rank=[&](const Node& n){return tags[&n-cells.data()];};
    for(auto it=expected.begin();it!=expected.end();) {
        auto barrier=std::find_if(it,expected.end(),[&](auto* p){return rank(*p)==Class::barrier;});
        std::stable_sort(it,barrier,[&](auto* a,auto* b){return rank(*a)<rank(*b);});
        if(barrier==expected.end())break;
        it=barrier+1;
    }
    const auto before=cells;
    Report r{};
    Check(Prepare(q,w,r,rank),"complete run");
    Check(std::memcmp(cells.data(),before.data(),before.size()*sizeof(Node))==0,"inspection is read-only");
    Apply(q,w);
    Node* prev=q.head;
    for(auto* got:expected) {
        Check(prev->next==got && got->prev==prev && got->control==got && got->request==got,"stable order, both links and identity");
        prev=got;
    }
    Check(prev->next==q.head && q.head->prev==prev && q.count==tags.size(),"full cycle");
    Report next{};
    Check(Prepare(q,w,next,rank) && !next.changed,"repeat is a no-op");
}
void QueueChecks() {
    auto w=std::make_unique<Workspace>();
    std::mt19937 rng{203};
    for(unsigned n=1;n<=311;n+=3) {
        std::vector<Class> ranks(n);
        for(auto& r:ranks)r=static_cast<Class>(rng()%6);
        Trial(ranks,*w);
    }
    Trial(std::vector<Class>(kMax,Class::other),*w);
    Node head{},one{},two{};
    head={&one,&two};one={&two,&head};two={&head,&one};
    Queue q{&head,2};
    Report r;
    const auto actor=[](const Node&){return Class::actor;};
    q.count=kMax+1;Check(!Prepare(q,*w,r,actor),"skip oversized batches without mutation");
    q.count=3;Check(!Prepare(q,*w,r,actor),"premature sentinel");
    q.count=2;two.prev=&head;Check(!Prepare(q,*w,r,actor),"inconsistent reverse link");
    two.prev=&one;head.prev=&one;Check(!Prepare(q,*w,r,actor),"inconsistent tail");
    Gate gate;
    q.count=4;
    Check(gate.Begin(q,1),"start a cohort");
    for(unsigned n=1;n<=3;++n) {
        ++q.count;Check(!gate.Begin(q,1),"inflight arrivals cannot starve existing jobs");
    }
    Check(gate.Begin(q,1),"admit the appended suffix");
    Check(gate.Begin(q,2),"new mission after cancellation");
    q.count=0;Check(!gate.Begin(q,2),"empty queue");
    q.count=1;Check(gate.Begin(q,2),"new work after drain");
}
void ScratchChecks() {
    using namespace crew::hdstream::scratch;
    alignas(32) unsigned char header[104]{},first[kSmall]{},second[kSmall]{};
    const auto put=[&](unsigned off,unsigned value){std::memcpy(header+off,&value,4);};
    put(0,0x415353);put(4,0x110);put(12,kSmall);put(20,2);put(24,40);put(44,512);put(76,1024);
    int io=0;
    Archive a{};a.file=&io;a.directory={nullptr,header,sizeof header,sizeof header};a.header=header;
    Check(MayDefer(a,&a.buffer,kSmall) && !MayDefer(a,&a.directory,kSmall),"defer only the native scratch vector");
    Check(Need(a,1)==kSmall && !Need(a,2),"exact archive size and bounded member index");
    put(76,kSmall+1);Check(!Need(a,1),"oversized record cannot overwrite a loan");
    put(76,1024);put(24,0xfffffff0);Check(!Need(a,1),"truncated member table");
    put(24,40);put(20,3);Check(!Need(a,1),"count must fit the archive directory");
    put(20,2);put(0,0);Check(!MayDefer(a,&a.buffer,kSmall),"unknown archive uses stock allocation");
    put(0,0x415353);
    Bank bank;
    Lease loan{};
    bank.Take(loan,a);
    Check(loan.view.header==a.header && loan.view.file==a.file && !loan.view.buffer.data,"native reader kept its own file and directory");
    loan.view.buffer={nullptr,first,sizeof first,sizeof first};
    first[42]=25;
    Lease nested{};
    bank.Take(nested,a);
    Check(!nested.view.buffer.data && Deferred(a),"nested read never borrows active storage");
    nested.view.buffer={nullptr,second,sizeof second,sizeof second};
    second[42]=76;
    bank.Return(nested,a,true);
    Check(first[42]==25 && Deferred(a) && !nested.view.buffer.data && bank.idle.data==second,"nested allocations have distinct ownership");
    Vector retired{};
    std::thread crossing([&]{bank.Reset(retired);});crossing.join();
    Check(retired.data==second && loan.view.buffer.data==first && !bank.idle.data,"scene release detaches idle only");
    bank.Return(loan,a,true);
    Check(!bank.idle.data && loan.view.buffer.data==first,"stale return cannot reseed the next scene");
    Lease fresh{};bank.Take(fresh,a);
    fresh.view.buffer=std::exchange(retired,{});
    bank.Return(fresh,a,true);
    Lease reuse{};bank.Take(reuse,a);
    Check(reuse.view.buffer.data==second && !reuse.view.buffer.used && reuse.view.buffer.capacity==sizeof second,
          "reused storage without exposing old bytes");
    bank.Return(reuse,a,false);
    Check(!reuse.view.buffer.data && !bank.idle.data && a.buffer.data==second &&
          !MayDefer(a,&a.buffer,kSmall),"failed IO remains attached until the original archive closes");
}
void ScratchPressure() {
    using namespace crew::hdstream::scratch;
    alignas(32) unsigned char header[104]{};
    auto mem=std::make_unique<unsigned char[]>(kSmall);
    auto spare=std::make_unique<unsigned char[]>(kSmall);
    const auto put=[&](unsigned off,unsigned value){std::memcpy(header+off,&value,4);};
    put(0,0x415353);put(4,0x110);put(12,kSmall);put(20,2);put(24,40);put(44,512);put(76,1024);
    Archive a{};a.file=header;a.directory={nullptr,header,sizeof header,sizeof header};a.header=header;
    unsigned wanted=0;
    Check(Need(a,0,&wanted)==kSmall && wanted==512 && Need(a,1,&wanted)==kSmall && wanted==1024,
          "the compressed member extent is independent of the archive capacity");
    enum class Case {grow,twice,decode,shortIo,early,foreign,unknownGrow,decodeTwice,nativeDecode,booleanFailure,fit,scene};
    for(const auto mode:{Case::grow,Case::twice,Case::decode,Case::shortIo,Case::early,Case::foreign,
                         Case::unknownGrow,Case::decodeTwice,Case::nativeDecode,Case::booleanFailure,Case::fit,Case::scene}) {
        Bank bank;
        a.buffer={};
        unsigned allocations=0,reads=0,releases=0,produced=99;
        unsigned char decoded[16]{};
        if(mode==Case::nativeDecode)a.buffer={nullptr,mem.get(),kSmall,kSmall};
        if(mode==Case::fit)bank.idle={nullptr,mem.get(),kSmall,kSmall};
        const auto drop=[&](Vector& v) noexcept {
            if(!v.data)return;
            Check(TryAcquireSRWLockExclusive(&bank.lock)!=0,"scratch release is outside the bank lock");
            ReleaseSRWLockExclusive(&bank.lock);
            ++releases;v={};
        };
        const auto grow=[&](Vector* v,std::size_t n) {
            Check(TryAcquireSRWLockExclusive(&bank.lock)!=0,"allocator runs outside the bank lock");
            ReleaseSRWLockExclusive(&bank.lock);
            ++allocations;
            Check(allocations<=2 && n==(allocations==1 ? kSmall : 512u),"only one exact-size recovery allocation");
            if(mode==Case::unknownGrow)throw 1;
            if(mode==Case::scene && allocations==1) {
                Vector retired{};bank.Reset(retired);drop(retired);
                bank.idle={nullptr,spare.get(),kSmall,kSmall};
                throw std::bad_alloc();
            }
            if(mode==Case::twice || ((mode==Case::grow || mode==Case::shortIo) && allocations==1))throw std::bad_alloc();
            if(mode==Case::booleanFailure && allocations==1)return false;
            *v={nullptr,mem.get(),n,0};
            return true;
        };
        const auto read=[&](Archive* source,void* target,unsigned* size,unsigned index)->std::uintptr_t {
            ++reads;
            Check(reads<=2 && source->file==a.file && source->header==a.header && target==decoded && !index,
                  "retry preserves source, member, and destination");
            Check(source->buffer.data && source->buffer.capacity>=512 && source->buffer.used>=512,"only read to valid storage");
            if(mode==Case::early)throw std::bad_alloc();
            if(mode==Case::shortIo)return 0;
            *size=sizeof decoded;
            if(mode==Case::foreign)throw 42;
            if(mode==Case::decodeTwice || ((mode==Case::decode || mode==Case::nativeDecode) && reads==1))
                throw std::bad_alloc();
            decoded[0]=77;return 0x8101;
        };
        auto r=Run(bank,true,&a,decoded,&produced,0,grow,read,drop);
        Check(allocations<=2 && reads<=2,"bounded recovery");
        if(mode==Case::twice || mode==Case::decodeTwice) {
            Check(!r.Success() && r.allocations==2 && r.retried && produced==99 && Deferred(a) &&
                  !bank.idle.data && !decoded[0],"second allocation failure stops without publishing");
        } else if(mode==Case::early || mode==Case::shortIo) {
            Check(!r.Success() && r.held && reads==1 && produced==99 && a.buffer.data && !releases,
                  "uncertain IO retains private storage and is not reissued");
            if(mode==Case::shortIo) {
                Check(a.buffer.capacity==512,"failed recovery retains only the shortened input");
                put(76,kSmall+1);
                Check(!Run(bank,true,&a,decoded,&produced,1,grow,read,drop).Success() && reads==1 && !releases,
                      "retained storage never bypasses validation");
                put(76,1024);
                auto later=Run(bank,true,&a,decoded,&produced,1,
                    [&](Vector* v,std::size_t n){*v={nullptr,spare.get(),n,0};return true;},
                    [&](Archive* source,void*,unsigned* length,unsigned i) {
                        Check(source!=&a && i==1 && source->buffer.capacity>=1024 && source->buffer.data==spare.get(),
                              "larger follow-up cannot overwrite the shorter retained buffer");
                        *length=64;return 1;
                    },drop);
                Check(later.Success() && produced==64 && a.buffer.data==mem.get(),"archive retains failed IO until close");
            }
        } else if(mode==Case::foreign || mode==Case::unknownGrow) {
            Check(r.unexpected && !r.retried && !r.Success() && produced==99 && !r.allocations,
                  "foreign C++ exceptions stay within the worker boundary without a blind retry");
        } else {
            Check(r.result==0x8101 && produced==sizeof decoded && decoded[0]==77,"native return and all output ownership preserved");
            if(mode==Case::nativeDecode)Check(!r.borrowed && !allocations && reads==2 && a.buffer.data==mem.get(),
                                             "ordinary archive storage survives a decoder exception");
            else if(mode==Case::fit)Check(r.reused && !r.retried && reads==1 && !allocations,"success remains a single native read");
            else if(mode==Case::scene)Check(r.retried && bank.idle.data==spare.get() && releases==1,
                                            "old retry neither drains nor reseeds the next scene");
            else Check(r.retried && r.capacity==512 && bank.idle.capacity==512 && Deferred(a),
                       "exact fallback stays private to the reader and returns to the lease");
        }
        Vector idle{};bank.Trim(r.generation,idle);
        if(mode==Case::scene)Check(!idle.data && bank.idle.data==spare.get(),"drain from an old scene cannot trim a new one");
        drop(idle);bank.Reset(idle);drop(idle);drop(a.buffer);
    }
}
void SharingChecks() {
    using namespace crew::hdstream::pool;
    Check(Archive(L"APP:\\OBJECT\\tank.MRAB",L"aa.DDS") && Archive(L"WEAPON/a.MRAB",L"aa.dds"),
          "only object and weapon MRAB streams");
    Check(!Archive(L"APP:/MAP/STREAM/FIELD.RAB",L"base.dds") &&
          !Archive(L"OBJECT/robot.mrab",L"base.Lod.dds") && !Archive(L"OTHER/a.mrab",L"color.dds"),
          "atlas, preliminary LOD, and unknown paths are excluded");
    auto hints=std::make_unique<Hints>();
    hints->Add(1234);hints->Add(0);Check(!hints->Check(1234) && !hints->Check(0),"do not hash a lone size");
    hints->Add(1234);Check(hints->Check(1234) && hints->Take(1234)==1 && !hints->Take(1234),"last size releases donor");
    D3D11_TEXTURE2D_DESC d{};d.Width=256;d.Height=256;d.Format=DXGI_FORMAT_BC1_UNORM;
    d.SampleDesc.Count=1;d.MipLevels=1;d.ArraySize=1;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    Check(Eligible(d),"BC1 material");
    auto invalid=d;invalid.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
    Check(!Eligible(invalid),"generated mipmaps excluded");
    invalid=d;invalid.ArraySize=2;
    Check(!Eligible(invalid),"array textures excluded");
    invalid=d;invalid.BindFlags|=D3D11_BIND_RENDER_TARGET;
    Check(!Eligible(invalid),"render targets excluded");
    invalid=d;invalid.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
    Check(!Eligible(invalid),"writable textures excluded");
    invalid=d;invalid.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    Check(!Eligible(invalid),"uncompressed surfaces excluded");
    invalid=d;invalid.Usage=D3D11_USAGE_DYNAMIC;
    Check(!Eligible(invalid),"dynamic textures excluded");
    const HashFn hash=LoadHash();
    if(!hash){std::puts("no Win10 hash provider; sharing disabled");return;}
    std::vector<unsigned char> pixels(128+32768);
    std::memcpy(pixels.data(),"DDS ",4);pixels[4]=124;pixels[76]=32;
    Key a,b;
    auto* const fake=reinterpret_cast<ID3D11Device*>(pixels.data());
    Check(a.Set(hash,fake,pixels.data(),pixels.size()) && b.Set(hash,fake,pixels.data(),pixels.size()) && a==b,
          "identical decoded DDS has one key");
    pixels.back()=1;
    Check(b.Set(hash,fake,pixels.data(),pixels.size()) && !(a==b),"last mip byte changes identity");
    pixels.back()=0;
    Check(b.Set(hash,reinterpret_cast<ID3D11Device*>(pixels.data()+16),pixels.data(),pixels.size()) &&
          !(a==b),"unrelated devices isolated");
    Check(!b.Set(hash,fake,nullptr,pixels.size()) && !b.Set(hash,fake,pixels.data(),100),"short or absent data refused");

    // Exercise real COM ownership using the Windows software adapter. No
    // rendering, desktop surface, game process or external file is needed.
    auto lib=LoadLibraryExW(L"d3d11.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!lib){std::puts("no D3D11, WARP test unavailable");return;}
    const auto proc=GetProcAddress(lib,"D3D11CreateDevice");
    decltype(&D3D11CreateDevice) create=nullptr;
    static_assert(sizeof(proc)==sizeof(create));
    std::memcpy(&create,&proc,sizeof(proc));
    ComPtr<ID3D11Device> device;
    if(!create || FAILED(create(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,nullptr))) {
        std::puts("no software adapter, WARP test unavailable");return;
    }
    D3D11_SUBRESOURCE_DATA init{pixels.data()+128,512,32768};
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11ShaderResourceView> srv;
    Check(SUCCEEDED(device->CreateTexture2D(&d,&init,&tex)) &&
          SUCCEEDED(device->CreateShaderResourceView(tex.Get(),nullptr,&srv)),"real BC1 material");
    Check(a.Set(hash,device.Get(),pixels.data(),pixels.size()),"actual device key");
    Batch batch;
    batch.Save(a,tex.Get(),srv.Get());
    Check(batch.stats.inserted==1 && batch.stats.peak==pixels.size(),"one independent cache pin");
    tex.Reset();srv.Reset();
    ComPtr<ID3D11Resource> resource;
    ComPtr<ID3D11ShaderResourceView> view;
    Check(!batch.Get(b,false,&resource,&view),"a distinct key cannot alias");
    Check(batch.Get(a,true,&resource,&view),"consumer survives release of first material");
    Check(!batch.Get(a,true,resource.GetAddressOf(),view.GetAddressOf()) && batch.stats.reused==1,"last candidate dropped cache pin");
    ComPtr<ID3D11Resource> source;
    view->GetResource(&source);
    Check(source.Get()==resource.Get(),"native SRV retained its matching texture");
    std::puts("WARP BC1 texture and independent COM holder lifetime passed");
}

void Game(const char* path) {
    using namespace crew::hdstream::layout;
    HMODULE lib=LoadLibraryExA(path,nullptr,DONT_RESOLVE_DLL_REFERENCES);
    Check(lib!=nullptr,"map the supplied game image for reading");
    const auto* image=reinterpret_cast<const unsigned char*>(lib);
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
    Check(Supported([&](unsigned at,const unsigned char* expected,std::size_t n){
        if(at+n<=nt->OptionalHeader.SizeOfImage && !std::memcmp(image+at,expected,n))return true;
        std::printf("native mismatch %#x\n",at);return false;
    }),"owned worker queue and post-replacement callbacks");
    Check(PollSupported([&](unsigned at,const unsigned char* expected,std::size_t n){
        return at+n<=nt->OptionalHeader.SizeOfImage && !std::memcmp(image+at,expected,n);
    }),"DDS-local file status wait only");
    Check(ScratchSupported([&](unsigned at,const unsigned char* expected,std::size_t n){
        if(at+n<=nt->OptionalHeader.SizeOfImage && !std::memcmp(image+at,expected,n))return true;
        std::printf("HD scratch mismatch %#x\n",at);return false;
    }),"HD scratch grow, original close, single reader and terminal decode match");
    Check(ShareSupported([&](unsigned at,const unsigned char* expected,std::size_t n){
        if(at+n<=nt->OptionalHeader.SizeOfImage && !std::memcmp(image+at,expected,n))return true;
        std::printf("DDS sharing mismatch %#x\n",at);return false;
    }),"only the high-resolution job and native DDS creation sites");
    const auto* slots=reinterpret_cast<const std::uint64_t*>(image+kDDS);
    Check(slots[1]-nt->OptionalHeader.ImageBase==kRead && slots[2]-nt->OptionalHeader.ImageBase==kReplace,
          "supported DDS vtable");
    FreeLibrary(lib);
}
} // namespace

int main(int argc,char** argv) {
    Names();QueueChecks();ScratchChecks();ScratchPressure();SharingChecks();
    if(argc>1 && argv[1][0])Game(argv[1]);
    std::printf("hd stream: %d checks passed\n",tests);
}
