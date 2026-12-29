#include "hd_stream_logic.h"
#include "hd_stream_layout.h"
#include "hd_stream_pool.h"
#include "hd_stream_scratch.h"
#include "hd_stream_release.h"
#include <thread>
#include <Windows.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <memory>
#include <fstream>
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
struct MockGpuOwner {
    void** table=nullptr;
    unsigned refs=1;
    static unsigned __fastcall Add(MockGpuOwner* p) {return ++p->refs;}
    static unsigned __fastcall Drop(MockGpuOwner* p) {return --p->refs;}
};

void DecodedChecks(const unsigned char* image=nullptr) {
    using namespace crew::hdstream::decoded;
    struct alignas(32) Bytes {unsigned char prefix[32],dds[scratch::kSmall];};
    auto mem=std::make_unique<Bytes>();
    auto* pixels=mem->dds;
    auto base=reinterpret_cast<std::uintptr_t>(mem.get());
    std::memcpy(mem->prefix+24,&base,8);
    std::memcpy(pixels,"DDS ",4);pixels[4]=124;pixels[76]=32;pixels[scratch::kSmall-1]=11;
    void* table[]{nullptr,reinterpret_cast<void*>(&MockGpuOwner::Add),reinterpret_cast<void*>(&MockGpuOwner::Drop)};
    MockGpuOwner texture{table},view{table},oldTexture{table},oldView{table};
    Holder next{&texture,nullptr,&view,nullptr,256,512},target{&oldTexture,nullptr,&oldView,nullptr,1,2};
    Control control{&next,1,1,&next};
    int device=0,renderer=0,archive=0,stream=0,vt=0;
    Request r{};
    r.vt=&vt;r.archive=&archive;r.stream=&stream;r.member=82;r.destination.held=&target;
    const auto fresh=r;
    const auto read=[&](Receipt& ticket) {
        r.raw={nullptr,pixels,sizeof mem->dds,sizeof mem->dds};
        ticket.Read(&archive,&r.raw,scratch::kSmall,82,37,true);
    };
    Receipt good;
    good.Begin(&r,&vt,37);
    read(good);
    const Upload captured{&device,&texture,&view,1};
    r.loaded={&vt,&renderer,&next,&control};
    const auto ready=r;
    Check(good.Matches(&r.loaded,pixels,scratch::kSmall,37),"fresh request matched its own decoded byte vector");
    Check(!good.Matches(&r.destination,pixels,scratch::kSmall,37) &&
          !good.Matches(&r.loaded,pixels+32,scratch::kSmall,37) &&
          !good.Matches(&r.loaded,pixels,scratch::kSmall-1,37),"wrong holder, pointer or length");
    auto rejected=[&](const Receipt& ticket,Upload uploaded,const char* what) {
        const Request original=r;
        scratch::Vector unused{};
        Check(!ticket.Detach(&r.loaded,&renderer,&device,uploaded,37,unused) && !unused.data &&
              !std::memcmp(&original,&r,sizeof r),what);
        r=ready;
    };
    auto wrong=captured;wrong.calls=0;rejected(good,wrong,"cache-only path does not prove a synchronous upload");
    wrong=captured;wrong.calls=2;rejected(good,wrong,"nested uploads keep native lifetime");
    wrong=captured;wrong.device=&archive;rejected(good,wrong,"a different device keeps ownership");
    wrong=captured;wrong.view=&oldView;rejected(good,wrong,"a different native view");
    wrong=captured;wrong.texture=&oldTexture;rejected(good,wrong,"a different native texture");
    auto stale=good;++stale.generation;rejected(stale,captured,"scene transition");
    r.stream=nullptr;rejected(good,captured,"cancelled stream");
    r.vt=nullptr;rejected(good,captured,"foreign request type");
    ++r.member;rejected(good,captured,"changed member");
    r.archive=&renderer;rejected(good,captured,"another archive");
    --r.raw.capacity;rejected(good,captured,"capacity changed");
    --r.raw.used;rejected(good,captured,"used bytes changed");
    r.loaded.control=nullptr;rejected(good,captured,"native resource not published");
    control.held=&target;rejected(good,captured,"control block identity");control.held=&next;
    control.uses=0;rejected(good,captured,"expired ownership");control.uses=1;
    mem->prefix[24]^=128;rejected(good,captured,"allocator prefix mismatch");mem->prefix[24]^=128;
    Receipt none;
    none.Begin(&r,&vt,37);Check(!none.request,"a populated vector is never taken over");
    r=fresh;none.Begin(&r,&vt,37);pixels[0]=0;read(none);Check(!none.request,"require a decoded DDS");pixels[0]='D';
    r=fresh;none.Begin(&r,&vt,37);none.Read(&archive,&r.raw,0,82,37,false);
    Check(!none.request,"a failed native decoder cannot authorize a release");
    r=fresh;none.Begin(&r,&vt,37);read(none);read(none);Check(!none.request,"an intervening decode cancels proof");
    r=ready;
    scratch::Vector owned{};
    Check(good.Detach(&r.loaded,&renderer,&device,captured,37,owned) && owned.data==pixels &&
          owned.used==scratch::kSmall && owned.capacity==owned.used && !r.raw.data && !r.raw.capacity && !r.raw.used,
          "only raw CPU bytes change hands");
    scratch::Vector again{};
    Check(!good.Detach(&r.loaded,&renderer,&device,captured,37,again),"reentrant or repeated release refused");
    Check(r.loaded.held==&next && r.destination.held==&target && r.archive==&archive &&
          r.stream==&stream && pixels[scratch::kSmall-1]==11,"all native holders and all decoded bytes remain intact");
    if(image) {
        // No D3D calls. These four CPU objects only count the AddRefs and
        // Releases made by the real post-queue replacement function.
        mem.reset();
        const auto drop=reinterpret_cast<void(__fastcall*)(scratch::Vector*)>(image+layout::kVectorDestructor);
        const auto apply=reinterpret_cast<bool(__fastcall*)(Request*)>(image+layout::kReplace);
        Check(apply(&r) && texture.refs==2 && view.refs==2 && !oldTexture.refs && !oldView.refs &&
              !std::memcmp(&target,&next,sizeof target),"native replacement after releasing the only copy of source bytes");
        drop(&r.raw);
        Check(!r.raw.data && !r.raw.used && !r.raw.capacity,"native vector destructor accepts an empty request");
    }
}
void ModelArchiveChecks() {
    using pool::Archive;
    Check(Archive(L"APP:\\WEAPON\\gun505.rab",L"gun.dds") && Archive(L"OBJECT/tank.RAB",L"tank.DDS") &&
          Archive(L"app:/object/transport.rab",L"armor.dds"),"known model archive roots and full-resolution members");
    for(const auto* other:{L"MAP/field.rab",L"app:/MAP/cloudy.rab",L"EFFECTS/OBJECT/tank.rab",
                           L"APPEX:/WEAPON/gun.rab",L"OBJECT/sub/tank.rab",L"WEAPON/../ui.rab",
                           L"APP:/OBJECT/.RAB",L"app:/object/x.efarc"})
        Check(!Archive(other,L"color.dds"),"foreign directory or archive extension");
    for(const auto* other:{L"tex.lod.dds",L"model.mdb",L"alt/tex.dds",L"_pool_01_A.dds"})
        Check(!Archive(L"WEAPON/gun.RAB",other),"foreign or LOD member");

    alignas(8) unsigned char raw[320]{};
    const auto put=[&](unsigned off,unsigned v){std::memcpy(raw+off,&v,sizeof v);};
    put(0,0x415353);put(4,0x110);put(8,sizeof raw);put(12,123456);put(20,3);put(24,40);
    put(28,136);put(32,3);put(36,160);
    const auto label=[&](unsigned at,unsigned offset,const wchar_t* text) {
        put(at,offset-at);std::memcpy(raw+offset,text,(std::wcslen(text)+1)*sizeof(wchar_t));
    };
    label(160,172,L"TEXTURE");label(164,188,L"MODEL");label(168,200,L"HD-TEXTURE");
    label(40,222,L"gun.lod.dds");label(72,246,L"gun.mdb");label(104,262,L"gun.dds");
    put(44,100);put(76,1000);put(80,1);put(108,20000);put(112,2);put(116,1);
    scratch::Archive a{};a.file=raw;a.header=raw;a.directory={nullptr,raw,sizeof raw,sizeof raw};
    Check(pool::ModelRab(a,2) && !pool::ModelRab(a,0) && !pool::ModelRab(a,1) &&
          !pool::ModelRab(a,3),"only HD folder members");
    for(unsigned i=0;i<sizeof raw;++i) {
        a.directory.used=i;Check(!pool::ModelRab(a,2),"incomplete archive directory");
    }
    a.directory.used=sizeof raw;
    raw[188]='X';Check(!pool::ModelRab(a,2),"unknown model folder");raw[188]='M';
    put(116,3);Check(!pool::ModelRab(a,2),"unknown streaming flags");put(116,1);
    put(112,0);Check(!pool::ModelRab(a,2),"directory mismatch");put(112,2);
    put(160,0xffffffffu);Check(!pool::ModelRab(a,2),"folder name beyond directory");put(160,12);
    put(104,0xffffffffu);Check(!pool::ModelRab(a,2),"member name beyond directory");put(104,158);
    put(108,123457);Check(!pool::ModelRab(a,2),"member larger than archive maximum");put(108,20000);
    put(36,128);Check(!pool::ModelRab(a,2),"overlapping folder and file tables");
}

void InstalledModelArchive(const char* path) {
    std::ifstream f(path,std::ios::binary);
    unsigned char h[40]{};
    f.read(reinterpret_cast<char*>(h),sizeof h);
    const auto size=scratch::Word(h+8);
    Check(f.good() && size>=40 && size<=16u<<20,"native model archive header");
    std::vector<unsigned char> b(size);f.seekg(0);f.read(reinterpret_cast<char*>(b.data()),size);
    Check(f.good(),"complete model archive directory");
    scratch::Archive a{};a.file=&f;a.header=b.data();a.directory={nullptr,b.data(),size,size};
    Check(scratch::Maximum(a)!=0,"valid model table");
    unsigned hd=0;
    for(unsigned i=0;i<scratch::Word(h+20);++i) {
        const auto* entry=b.data()+scratch::Word(h+24)+std::size_t(i)*32;
        const bool wanted=scratch::Word(entry+8)==2 && scratch::Word(entry+12)==1;
        Check(pool::ModelRab(a,i)==wanted,"real loader flags and folder eligibility match");
        if(wanted)++hd;
    }
    Check(hd!=0,"native archive has a high-resolution material");
    std::printf("model archive: %u HD members validated\n",hd);
}

void SharingChecks(bool useDevice) {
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

    if(!useDevice)return;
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
    const auto signature=[&](unsigned at,unsigned count,unsigned expected) {
        if(at+count<=nt->OptionalHeader.SizeOfImage && Fingerprint(image+at,count)==expected)return true;
        std::printf("decoded release mismatch %#x\n",at);return false;
    };
    Check(ReleaseSupported(signature),"supported DDS owner, replacement, and destruction boundaries");
    Check(!ReleaseSupported([&](unsigned at,unsigned count,unsigned expected) {
        return at!=kReplace && signature(at,count,expected);
    }),"a mismatched replacement disables early release");
    const auto* slots=reinterpret_cast<const std::uint64_t*>(image+kDDS);
    Check(slots[0]-nt->OptionalHeader.ImageBase==kDdsDestroy && slots[1]-nt->OptionalHeader.ImageBase==kRead && slots[2]-nt->OptionalHeader.ImageBase==kReplace,
          "supported DDS vtable");
    DecodedChecks(image);
    FreeLibrary(lib);
}
} // namespace

int main(int argc,char** argv) {
    const bool cpuOnly=argc>1 && !std::strcmp(argv[1],"--cpu-only");
    const int path=cpuOnly ? 2 : 1;
    Names();QueueChecks();ScratchChecks();ScratchPressure();DecodedChecks();ModelArchiveChecks();SharingChecks(!cpuOnly);
    if(argc>path && argv[path][0])Game(argv[path]);
    for(int i=path+1;i<argc;++i)InstalledModelArchive(argv[i]);
    std::printf("hd stream: %d checks passed\n",tests);
}
