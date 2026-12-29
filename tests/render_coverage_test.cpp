// CPU-only tests. No D3D object, GPU queue, game DLL or swap chain is
// created. The receiver below is just a typed, private forwarding mock.
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <thread>
#include <string>
#include <vector>
#include "../src/render_coverage.cpp"
#include "../src/render_transfer11.h"

namespace {
std::vector<std::string> lines;
int checks=0;
#define REQUIRE(x) do {++checks;if(!(x)){std::printf("failed line %d: %s\n",__LINE__,#x);return false;}}while(0)
}
namespace crew {
unsigned char* image=nullptr;
void Log(const char* format,...) noexcept {
    char data[1024]{};
    va_list args;va_start(args,format);
    std::vsnprintf(data,sizeof(data),format,args);va_end(args);
    lines.emplace_back(data);
}
}
namespace crew::coverage {
using namespace logic;
static bool Intervals() {
    REQUIRE(!FrameGoal(nullptr,0));
    REQUIRE(!FrameGoal(L"-1",2) && !FrameGoal(L"001",3) && !FrameGoal(L"0",1));
    REQUIRE(FrameGoal(L"1",1)==1 && FrameGoal(L"600",3)==600);
    REQUIRE(!FrameGoal(L"601",3) && !FrameGoal(L"1s",2));
    REQUIRE(kSiteCount==53 && !Bit(Find(0xAABBCC)));
    REQUIRE(Delay(L"0",1)==0 && Delay(L"5000",4)==5000 && Delay(L"600000",6)==600000);
    REQUIRE(Delay(L"090",3)==kInvalidDelay && Delay(L"-10",3)==kInvalidDelay);
    REQUIRE(Delay(L"600001",6)==kInvalidDelay && Delay(L"9999999",7)==kInvalidDelay);
    Warmup warm;
    REQUIRE(!warm.Ready(1000,5000) && !warm.Ready(5999,5000));
    REQUIRE(warm.Ready(6000,5000) && warm.elapsed==5000);
    warm.Reset();
    REQUIRE(!warm.Ready(8000,5000) && warm.start==8000);
    REQUIRE(!warm.Ready(100,5000) && warm.start==100);
    REQUIRE(warm.Ready(5200,5000) && warm.elapsed==5100);
    unsigned count[kOps]{};
    for(unsigned i=0;i<kSiteCount;++i) {
        REQUIRE(Find(kSites[i].rva)==i);
        ++count[unsigned(kSites[i].op)];
    }
    REQUIRE(count[unsigned(Op::Draw)]==2 && count[unsigned(Op::DrawIndexed)]==16 &&
            count[unsigned(Op::DrawIndexedInstanced)]==10 && count[unsigned(Op::Dispatch)]==24 &&
            count[unsigned(Op::CommandList)]==1);
    Frame<4> f;
    for(unsigned i=0;i<kOps;++i)f.Add(i+1,Op(i),Path(i%kPaths),3);
    U64 n=0,unassigned=0;
    f.Each([&](const Row& r){n+=r.count;if(!r.source)unassigned+=r.count;});
    REQUIRE(f.calls==kOps*3 && n==f.calls && f.overflow==unassigned && f.used==4);
    f.Clear();
    REQUIRE(!f.calls && !f.overflow && !f.used);
    f.Add(1,Op::DrawAuto,Path::Game11,0);
    f.Add(7,Op::Dispatch,Path::Game11,0xFFFFFFFFu);
    f.Add(7,Op::Dispatch,Path::Game11,1);
    REQUIRE(f.calls==0x100000000ull && f.used==1);
    f.Add(9,Op(255),Path(255));
    REQUIRE(f.rows[1].op==Op::Unknown && f.rows[1].path==Path::Unknown);

    Frame<2> replacements;
    const auto hud=kSites[Find(0x113EE08)].rva;
    const auto cmd=Op::ExecuteIndirect;
    replacements.Credit(hud,cmd,20,1);  // no issued command
    replacements.Add(hud,cmd,Path::Proof12,2);
    replacements.Credit(hud,cmd,20,2);  // proof never qualifies
    replacements.Add(hud,cmd,Path::Native12,2);
    replacements.Credit(hud,cmd,20,2);  // two commands for twenty inputs
    replacements.Credit(hud,cmd,20,2);  // duplicate receipt
    replacements.Add(hud,cmd,Path::Native12,9);
    replacements.Credit(hud,cmd,1,9);   // a nine-tile split is one input
    replacements.Credit(0,cmd,1,1);
    replacements.Credit(hud,cmd,1,0);
    replacements.Credit(hud,cmd,0,1);
    replacements.Credit(hud,Op::DrawInstanced,1,1);
    REQUIRE(replacements.badCredit==7 && replacements.calls==13);
    REQUIRE(replacements.rows[1].inputs==21 && replacements.rows[1].issued==11);
    REQUIRE(!replacements.rows[0].inputs && !replacements.rows[0].issued);
    replacements.Clear();
    replacements.Add(hud,cmd,Path::Native12,1);
    REQUIRE(!replacements.badCredit && !replacements.rows[0].inputs && !replacements.rows[0].issued);
    replacements.Credit(hud,cmd,500,1);
    replacements.Add(kSites[0].rva,Op::Draw,Path::Native12);
    replacements.Add(kSites[1].rva,Op::Draw,Path::Native12);
    replacements.Credit(kSites[1].rva,Op::Draw,3,1); // attribution spilled
    REQUIRE(replacements.badCredit==1 && replacements.overflow==1 && replacements.calls==3);
    Interval block;
    int a=1,b=2,ctx=3,ctx2=4;
    unsigned emitted=0;
    U64 calls=0,uncertain=0,overlap=0;
    auto send=[&](unsigned frame,const Frame<>& row) {
        emitted=frame;calls=row.calls;uncertain=row.untrusted;overlap=row.conflict;
    };
    block.Mark(&ctx);
    block.Raw(kSites[1],&ctx);
    REQUIRE(block.End(&a,true,send)==Boundary::Seed && !emitted);
    block.Resolved(0,0x100,Op::Draw,Path::Game11,42);
    REQUIRE(block.End(&a,true,send)==Boundary::NoWorld && !emitted);
    block.Mark(&ctx);
    REQUIRE(block.End(&b,true,send)==Boundary::Switch && !emitted);
    block.Mark(&ctx2);
    REQUIRE(block.End(&b,true,send)==Boundary::Switch && !emitted);
    block.Mark(&ctx2);
    REQUIRE(block.End(&b,false,send)==Boundary::Failed && !emitted);
    REQUIRE(block.End(&b,true,send)==Boundary::Seed && !emitted);
    block.Mark(&ctx2);
    block.Raw(kSites[1],&ctx2);
    block.Resolved(Bit(1),kSites[1].rva,kSites[1].op,Path::Game11,1);
    block.Raw(kSites[1],&ctx);
    block.Resolved(Bit(1),kSites[1].rva,Op::DrawIndexedInstanced,Path::Native12,10);
    block.Resolved(Bit(1),kSites[1].rva,Op::DrawIndexedInstanced,Path::Native12,10);
    REQUIRE(block.End(&b,true,send)==Boundary::Complete && emitted==1 && calls==22);
    REQUIRE(uncertain==1 && overlap==1 && block.losses==3 && block.menu==1);
    block.Mark(&ctx2);
    REQUIRE(block.End(&b,true,send)==Boundary::Complete && emitted==2 && !calls);
    block.Mark(&ctx2);
    const auto& list=kSites[Find(0x113D569)];
    block.Raw(list,&ctx2);
    block.Raw(list,&ctx2,false);
    block.Raw(list,&ctx);
    REQUIRE(block.frame.used==2 && block.frame.rows[0].path==Path::Game11 &&
            block.frame.rows[0].op==Op::CommandList && block.frame.rows[0].count==1);
    REQUIRE(block.frame.rows[1].path==Path::Unknown && block.frame.rows[1].count==2);
    REQUIRE(block.End(&b,true,send)==Boundary::Complete && emitted==3 && calls==3 && uncertain==2);
    return true;
}

struct Fake {
    void** methods;
    unsigned hits=0;
    UINT a=0,b=0,c=0,d=0,e=0;
    static void STDMETHODCALLTYPE Draw(ID3D11DeviceContext* context,UINT x,UINT y) {auto* f=reinterpret_cast<Fake*>(context);++f->hits;f->a=x;f->b=y;}
    static void STDMETHODCALLTYPE Index(ID3D11DeviceContext* context,UINT x,UINT y,INT z) {
        auto* f=reinterpret_cast<Fake*>(context);++f->hits;f->a=x;f->b=y;f->c=UINT(z);
    }
    static void STDMETHODCALLTYPE Dispatch(ID3D11DeviceContext* context,UINT x,UINT y,UINT z) {
        auto* f=reinterpret_cast<Fake*>(context);++f->hits;f->a=x;f->b=y;f->c=z;
    }
    ID3D11CommandList* list=nullptr;
    BOOL restore=FALSE;
    static void STDMETHODCALLTYPE Command(ID3D11DeviceContext* context,ID3D11CommandList* input,BOOL flag) {
        auto* f=reinterpret_cast<Fake*>(context);++f->hits;f->list=input;f->restore=flag;
    }
    static void STDMETHODCALLTYPE Instances(ID3D11DeviceContext* context,UINT x,UINT y,UINT z,INT w,UINT u) {
        auto* f=reinterpret_cast<Fake*>(context);++f->hits;f->a=x;f->b=y;f->c=z;f->d=UINT(w);f->e=u;
    }
};
static bool Forward() {
    void* functions[kSiteCount]{};
    Relays(functions,std::make_integer_sequence<unsigned,kSiteCount>{});
    void* methods[42]{};
    methods[12]=reinterpret_cast<void*>(&Fake::Index);
    methods[13]=reinterpret_cast<void*>(&Fake::Draw);
    methods[20]=reinterpret_cast<void*>(&Fake::Instances);
    methods[41]=reinterpret_cast<void*>(&Fake::Dispatch);
    Fake mock{methods};
    auto* receiver=reinterpret_cast<ID3D11DeviceContext*>(&mock);
    for(unsigned i=0;i<kSiteCount;++i) {
        const auto& s=kSites[i];
        Byte leaf[kStride]{};
        Patch local{};
        REQUIRE(Leaf(leaf,local,s,functions[i]));
        const bool tail=s.shape==Shape::TailBP || s.shape==Shape::TailStack || s.shape==Shape::TailR13;
        if(tail) {
            const auto slot=s.op==Op::Dispatch ? 41 : s.op==Op::Draw ? 13 : 12;
            REQUIRE(local.leaf[slot]==functions[i]);
            REQUIRE(s.patch+s.length<s.rva);
        } else REQUIRE(s.patch+s.length==s.guard+s.extent);
        switch(s.op) {
        case Op::CommandList: {
            using Forwarder=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11CommandList*,BOOL,ExecuteFn);
            auto* item=reinterpret_cast<ID3D11CommandList*>(&methods);
            REQUIRE(leaf[0]==0x48 && leaf[1]==0x8B && leaf[2]==0x10);
            // No ExecuteCommandList entry is in the mock table. The relay
            // must call the precise original binding supplied in R9.
            reinterpret_cast<Forwarder>(functions[i])(receiver,item,17,&Fake::Command);
            REQUIRE(mock.hits==i+1 && mock.list==item && mock.restore==17);
            continue;
        }
        case Op::Draw:
            reinterpret_cast<decltype(&Fake::Draw)>(functions[i])(receiver,23,19);break;
        case Op::DrawIndexed:
            reinterpret_cast<decltype(&Fake::Index)>(functions[i])(receiver,23,19,-17);
            REQUIRE(mock.c==UINT(-17));break;
        case Op::Dispatch:
            reinterpret_cast<decltype(&Fake::Dispatch)>(functions[i])(receiver,23,19,21);
            REQUIRE(mock.c==21);break;
        case Op::DrawIndexedInstanced:
            reinterpret_cast<decltype(&Fake::Instances)>(functions[i])(receiver,23,19,17,-29,23);
            REQUIRE(mock.c==17 && mock.d==UINT(-29) && mock.e==23);break;
        default:return false;
        }
        REQUIRE(mock.hits==i+1 && mock.a==23 && mock.b==19);
    }
    return true;
}
struct HostMock {
    unsigned called=0;
    bool preserved=true;
    void CopyResource(unsigned* target,unsigned source) {
        preserved&=called==0 && current.frame.transfers==0;
        ++called;*target=source;
    }
    void UpdateSubresource(unsigned expected,const void* unused) {
        preserved&=called==1 && current.frame.transfers==1 && expected==64 && !unused;
        ++called;
    }
    HRESULT Signal(unsigned* target,UINT64 n) {
        preserved&=called==2 && current.frame.transfers==2 && *target==64 && n==0x100000007ull;
        ++called;return E_ABORT;
    }
    HRESULT Wait(unsigned* target,UINT64 n) {
        preserved&=called==3 && current.frame.transfers==3 && *target==64 && n==19;
        ++called;return S_FALSE;
    }
    void Flush(){++called;}
};
static bool Session(bool abort) {
    REQUIRE(!Install(false) && !Enabled() && !Requested());
    constexpr unsigned size=36495360;
    image=static_cast<Byte*>(VirtualAlloc(nullptr,size,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    REQUIRE(image);
    auto* dos=reinterpret_cast<IMAGE_DOS_HEADER*>(image);
    dos->e_magic=IMAGE_DOS_SIGNATURE;dos->e_lfanew=256;
    auto* nt=reinterpret_cast<IMAGE_NT_HEADERS64*>(image+256);
    nt->Signature=IMAGE_NT_SIGNATURE;nt->FileHeader.Machine=IMAGE_FILE_MACHINE_AMD64;
    nt->OptionalHeader.SizeOfImage=size;
    REQUIRE(SetEnvironmentVariableW(L"EDF6_RENDER_COVERAGE",L"2"));
    REQUIRE(!Install(true)); // wrong PE date
    nt->FileHeader.TimeDateStamp=0x678CCB46;
    REQUIRE(SetEnvironmentVariableW(L"EDF6_RENDER_COVERAGE_DELAY_MS",L"600001"));
    REQUIRE(!Install(true) && !Enabled() && !Requested() && !hooks.base);
    REQUIRE(SetEnvironmentVariableW(L"EDF6_RENDER_COVERAGE_DELAY_MS",abort ? L"600000" : nullptr));
    Owner(kSites[0].rva);
    REQUIRE(Install(true)); // all other sites are zeroed, so no code can be patched
    REQUIRE(Requested() && !Enabled());
    REQUIRE(hooks.owned==1 && hooks.installed==0 && hooks.changed==kKnown-1 && !hooks.page);
    HostMock c{};int chain=1;
    World(&c,true);Present(&chain,true);
    REQUIRE(!Enabled() && lines.empty());
    if(abort) {
        Tick(true);World(&c,true);Count(0,Op::Draw,Path::Game11);
        REQUIRE(Requested() && !Enabled() && lines.empty() && warmup.waiting);
        Tick(false);
        REQUIRE(!warmup.waiting && !permitted);
        delayMs=0; // Resume this fixture immediately after testing revocation.
    }
    Tick(true);World(nullptr,true);
    REQUIRE(!Enabled() && lines.empty());
    World(&c,false);World(&c,true);
    REQUIRE(!Enabled() && lines.empty());
    Tick(true);World(&c,true);
    REQUIRE(Enabled() && lines.size()==1);
    Count(0,Op::Draw,Path::Unknown,198);
    HostMock inactive{};
    Host11(HostStage::hud,&inactive).Flush();
    REQUIRE(inactive.called==1 && !current.frame.transfers && !current.frame.otherHost);
    Present(&chain,true);
    REQUIRE(reported==0);
    World(&c,true);
    Count(kSites[0].rva,Op::DrawIndexed,Path::Game11,2);
    Count(kSites[0].rva,Op::DrawIndexedInstanced,Path::Native12,3);
    Published(kSites[0].rva,Op::DrawIndexedInstanced,12,3);
    Count(kSites[0].rva,Op::DrawIndexedInstanced,Path::Proof12,11);
    Count(kSites[0].rva,Op::Dispatch,Path::Bridge11,1);
    Count(Channel::particle_indirect,Op::DrawIndexedInstancedIndirect,Path::Extra11,3);
    Count(0,Op::DrawIndexedInstancedIndirect,Path::Extra11);
    REQUIRE(!Tag(Channel(255)) && !Tag(Channel::unknown) && Tag(Channel::particle_indirect)==0xFF000018u);
    auto commands=Host11(HostStage::hud,&c);
    unsigned value=0;
    commands.CopyResource(&value,64u);
    commands.UpdateSubresource(value,nullptr);
    REQUIRE(commands.Signal(&value,0x100000007ull)==E_ABORT && value==64);
    REQUIRE(commands.Wait(&value,19)==S_FALSE);
    struct Handle { HostMock* value;HostMock* Get() const {return value;} };
    Host11(HostStage::model,Handle{&c}).Flush();
    REQUIRE(c.preserved && c.called==5 && value==64 && current.frame.transfers==5);
    Host11(HostStage::flip,&inactive).Flush();
    std::thread worker([](){
        Count(0,Op::DispatchRays,Path::Extra12,7);
        HostMock local{};Host11(HostStage::flip,&local).Flush();
    });
    worker.join();
    Present(&chain,true);
    REQUIRE(reported==1);
    REQUIRE(lines.size()==5 && lines[2]=="RCOV published frame=1 part=1 data=10F8CE.3.12.3,");
    REQUIRE(lines[3]=="RCOV host11 frame=1 part=1 data=7.8.1,11.0.1,11.5.1,11.6.1,11.7.1,");
    REQUIRE(lines[4].find("credits=1 creditParts=1 badCredit=0 transfers=5 hostRows=5 hostParts=1 "
                          "failedSync=1 otherHost=2")!=std::string::npos);
    REQUIRE(!current.frame.transfers && !current.frame.failedSync && !current.frame.otherHost);
    REQUIRE(!current.frame.host[unsigned(HostStage::model)][unsigned(HostOp::Flush)]);
    World(&c,true);
    if(abort) {
        Tick(false);
        REQUIRE(!Enabled());
        Count(7,Op::Dispatch,Path::Game11);
        World(&c,true);Present(&chain,true);
        REQUIRE(reported==1);
    } else {
        for(unsigned i=0;i<140;++i)Count(i+1,Op::DrawInstanced,Path::Extra11);
        Count(0,Op::ExecuteIndirect,Path::Unknown);
        Present(&chain,true);
        REQUIRE(reported==2 && !Enabled());
    }
    REQUIRE(Requested() && !Enabled());
    const auto before=lines.size();
    Stop();Present(&chain,true);
    REQUIRE(lines.size()==before && RestoreStopped() && Requested());
    VirtualFree(image,0,MEM_RELEASE);
    image=nullptr;
    return true;
}
} // namespace crew::coverage

int main(int argc,char** argv) {
    using namespace crew::coverage;
    const bool abort=argc>1 && !std::strcmp(argv[1],"--abort");
    if(!Intervals() || !Forward() || !Session(abort))return 1;
    if(argc>1)for(const auto& line:lines)std::puts(line.c_str());
    std::printf("render coverage CPU: %d checks passed\n",checks);
    return 0;
}
