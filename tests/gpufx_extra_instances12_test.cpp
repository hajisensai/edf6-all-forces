// No device or game process. Optional --programs reads just the verified
// image regions, the indirect owner slot and the two call instructions.
#include "gpufx/gpufx_instance12.h"
#include "gpufx/gpufx_extra_instances12_logic.h"
#include "gpufx/gpufx_extra_instances12_transport.h"
#include "gpufx/gpufx_extra_instances12_effect.h"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>
#include <iterator>

namespace {
using namespace crew::extra_instances12;
namespace backend=crew::instance12;
unsigned checks=0;
#define CHECK(x) do {++checks;if(!(x)){std::printf("failed line %u: %s\n",__LINE__,#x);return false;}}while(0)

bool PageLayout() {
    using namespace crew::extra_instances12::transport;
    CHECK(!Layout(0).tiles && !Layout(limit+1).tiles && !Layout(UINT_MAX).tiles);
    for(UINT tiles=1;tiles<=limit/tile;++tiles)for(UINT delta:{0u,1u,4u,tile-1}) {
        const UINT bytes=tiles*tile-delta;
        const Layout layout(bytes);
        CHECK(layout.tiles==tiles && layout.Bytes()>=bytes && layout.Bytes()-bytes<tile);
        CHECK(layout.Pages() && layout.Pages()<=maxPages);
        UINT expected=0;
        for(UINT i=0;i<layout.Pages();++i) {
            const auto chunk=layout.Part(i);
            CHECK(chunk.offset==expected && !(chunk.offset%tile));
            CHECK(chunk.Bytes()==chunk.Height()*pitch && chunk.Height() &&
                  chunk.Height()<=D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION);
            CHECK(i+1==layout.Pages() || chunk.Bytes()==page);
            expected+=chunk.Bytes();
        }
        CHECK(expected==layout.Bytes() && !layout.Part(layout.Pages()).tiles && !layout.Part(UINT_MAX).tiles);
    }
    return true;
}

bool BudgetContracts() {
    constexpr std::uint64_t large=100712448;
    CHECK(FitImage(0,large)==BudgetFit::fits);
    CHECK(FitImage(large,large)==BudgetFit::evict);
    CHECK(FitImage(0,imageBudget)==BudgetFit::fits);
    CHECK(FitImage(1,imageBudget)==BudgetFit::evict);
    CHECK(FitImage(0,imageBudget+1)==BudgetFit::never);
    CHECK(FitImage(imageBudget+1,1)==BudgetFit::evict);

    std::uint64_t used=large,sizes[]{1024,large};
    unsigned estimates=0,evictions=0;
    std::vector<unsigned> calls;
    const std::vector<unsigned> once{0,1};
    const std::vector<unsigned> expected{0,1,0,1};
    const auto prepare=[&](unsigned i) {
        calls.push_back(i);
        const auto fit=FitImage(used,sizes[i]);
        if(fit==BudgetFit::never)return Prepared::failed;
        if(fit==BudgetFit::evict)return Prepared::full;
        used+=sizes[i];return Prepared::ready;
    };
    const auto fits=[&]{++estimates;return sizes[0]+sizes[1]<=imageBudget;};
    const auto evict=[&]{++evictions;used=0;};
    CHECK(PrepareAll(2,prepare,fits,evict));
    CHECK(estimates==1 && evictions==1 && calls==expected && used==large+1024);
    used=0;sizes[0]=large;estimates=evictions=0;calls.clear();
    CHECK(!PrepareAll(2,prepare,fits,evict));
    CHECK(estimates==1 && !evictions && calls==once);
    used=0;estimates=0;calls.clear();
    const auto optimistic=[&]{++estimates;return true;};
    CHECK(!PrepareAll(2,prepare,optimistic,evict));
    CHECK(estimates==1 && evictions==1 && calls==expected);
    estimates=evictions=0;calls.clear();
    const auto fail=[&](unsigned i){calls.push_back(i);return Prepared::failed;};
    CHECK(!PrepareAll(2,fail,fits,evict));
    CHECK(!estimates && !evictions && calls.size()==1 && calls[0]==0);
    calls.clear();
    CHECK(PrepareAll(0,fail,fits,evict));
    CHECK(!estimates && !evictions && calls.empty());
    return true;
}
bool QuadContracts() {
    namespace q=crew::instance12::effect;
    CHECK(q::Request(6,2,0,0,0) && !q::Request(6,0,0,0,0));
    CHECK(!q::Request(6,1,1,0,0) && !q::Request(6,1,0,-1,0) && !q::Request(6,1,0,0,1));
    CHECK(!q::Request(0,2,0,0,0) && !q::Request(2,2,0,0,0));
    CHECK(!q::Recognize(nullptr,0) && !q::Recognize(&q::profiles,0));
    for(const auto& p:q::profiles) {
        CHECK(q::Pair(p.vs.id,p.ps.id)==&p);
        CHECK(p.Textures()==UINT(1+2*p.lit+p.soft) && p.Samplers()==UINT(1+p.lit));
        CHECK(p.Constants(0)==576 && p.Constants(1)==160 && p.Constants(2)==608);
        CHECK(p.Constants(3)==(p.lit?192u:p.soft?160u:0u) && p.Constants(4)==(p.lit?400u:0u));
        for(const auto& m:q::profiles)if(m.lit!=p.lit)CHECK(!q::Pair(p.vs.id,m.ps.id));
        auto altered=p.vs.id;altered.bytes+=4;CHECK(!q::Pair(altered,p.ps.id));
        altered=p.ps.id;altered.stamp^=1;CHECK(!q::Pair(p.vs.id,altered));
    }
    constexpr UINT strides[]={16,48,64,16};
    for(UINT i=0;i<4;++i) {
        const auto step=strides[i];
        CHECK(q::VertexRange(i,step,1,2,3*step,2));
        CHECK(!q::VertexRange(i,step,1,2,3*step-1,2));
        CHECK(!q::VertexRange(i,step,UINT_MAX,1000,UINT_MAX,2));
        CHECK(!q::VertexRange(i,step+4,0,2,4*step,2));
        CHECK(!q::VertexRange(i,step,0,0,4*step,2));
        CHECK(q::VertexRange(i,step,0,1,step,2)==(i==0 || i==3));
    }
    return true;
}

bool Contracts() {
    CHECK(Stage(0)==0 && Stage(1)==1 && Stage(2)==5 && Stage(3)==3);
    CHECK(Stage(4)==invalid && Stage(5)==invalid && Stage(invalid)==invalid);
    CHECK(Targets(31) && Targets(127) && !Targets(63) && !Targets(111) && !Targets(255));
    int one=1,two=2;
    Range shadow{};
    CHECK(shadow.Start(&one,3) && !shadow.Enter(&one,3,1) && shadow.Enter(&one,0,1));
    CHECK(shadow.pass==3 && shadow.Allows(&one,uncached,42,1,0,0,0));
    Range set{};
    CHECK(!set.Start(nullptr,1) && !set.Start(&one,9));
    CHECK(!set.Enter(&one,1,3) && set.Start(&one,1) && !set.Start(&one,0));
    CHECK(!set.Enter(&two,1,3) && !set.Enter(&one,0,3));
    CHECK(!set.Enter(&one,1,0) && !set.Enter(&one,1,invalid));
    for(unsigned i=1;i<=256;++i) {
        CHECK(set.Enter(&one,1,i) && set.upload==i);
        CHECK(!set.Enter(&one,1,i) && set.upload==i);
        CHECK(set.Allows(&one,cached,42,i,0,0,0));
        CHECK(set.Allows(&one,uncached,42,i,0,0,0));
        CHECK(!set.Allows(&one,backend::kMaterial,42,i,0,0,0));
        CHECK(!set.Allows(&one,backend::kCached,42,i,0,0,0));
        CHECK(!set.Allows(&two,cached,42,i,0,0,0));
        CHECK(!set.Allows(&one,cached,42,i,0,-1,0) && !set.Allows(&one,cached,42,i,1,0,0));
        CHECK(!set.Allows(&one,cached,42,i,0,0,7) && !set.Allows(&one,cached,42,i+1,0,0,0));
        CHECK(!set.Allows(&one,cached,52,i,0,0,0) && !set.Allows(&one,cached,0,i,0,0,0));
        CHECK(Reusable(uncached,i,true,i,32*i,42,1344,32,0));
        CHECK(!Reusable(uncached,i,true,i,32*i+32,42,1344,32,0));
        CHECK(!Reusable(uncached,i,true,i,32*i,42,1343,32,0));
        CHECK(!Reusable(uncached,i,false,i,32*i,42,1344,32,0));
        CHECK(!Reusable(uncached,i,true,i,32*i,42,1344,32,1));
        CHECK(!Reusable(uncached,i,true,i,32*i,42,1344,64,0));
        CHECK(!Reusable(uncached,0,true,i,32*i,42,1344,32,0));
        set.Leave();CHECK(!set.Allows(&one,cached,42,i,0,0,0));
    }
    set.upload=invalid;CHECK(!set.Enter(&one,1,1));
    CHECK(!Copies(invalid,32,invalid-31) && !Copies(0,32,0));
    for(const auto& p:backend::rigidPrograms) {
        CHECK(p.debris && p.ps.bytes<=backend::maxPixelBytes);
        CHECK(backend::Match(p.vs,p.ps,true)==&p && !backend::Match(p.vs,p.ps));
        auto wrong=p.vs;wrong.stamp^=1;
        CHECK(!backend::Match(wrong,p.ps,true));
        wrong=p.ps;wrong.bytes+=1;
        CHECK(!backend::Match(p.vs,wrong,true));
        backend::Evidence e{};
        e.pass=p.lighting?forwardStage:p.colour?1:0;
        CHECK(!e.Accepts(p));e.debris=true;CHECK(e.Accepts(p));
        CHECK(!e.Accepts(backend::kForward));
        for(const auto& standard:backend::supported)CHECK(!e.Accepts(standard));
        e.proof=true;e.draws=e.submitted=2;e.width=96;e.height=48;
        e.changed=1;e.originalZ=e.candidateZ=1;e.lightBytes=230912;e.cubeFaces=6;e.shadowSlices=2;
        for(unsigned slots:{5u,7u}) {
            e.rigidTargets=slots;
            unsigned n=0,visited=0;
            for(unsigned i=e.First();i<8;i=e.Next(i)) {
                CHECK(++visited<=8);
                n+=i==2 || i==4 || (i==0 && p.lighting)?8:4;
            }
            CHECK(visited==e.Colours()+1 && n==e.PixelBytes());
            e.bytes=UINT64(n)*e.width*e.height;
            CHECK(e.Exact());++e.alphaChanged;CHECK(!e.Exact());e.alphaChanged=0;
            ++e.delta.visibilityChanges;CHECK(!e.Compatible());e.delta.visibilityChanges=0;
        }
    }
    return true;
}

Hint Id(unsigned n) {return {n,4,uncached,3};}
bool Planner() {
    Plan plan;using A=Plan::Action;
    {
        History history;Plan alternating;
        for(unsigned epoch=1;epoch<8;++epoch)for(unsigned managerId=1;managerId<6;++managerId) {
            history.Begin(alternating,managerId,epoch);
            CHECK(alternating.prior==(epoch==1?0u:2u));
            if(epoch>1)CHECK(alternating.previous[0]==Id(managerId));
            alternating.Observe(Id(managerId));alternating.Observe(Id(managerId+20));
            alternating.Learn(false);history.End(alternating);
        }
        CHECK(alternating.size==2);
        alternating.Open();CHECK(alternating.Observe(Id(10))==A::Stock);
        CHECK(alternating.Preserve(false,false,11,9));
        CHECK(!alternating.Preserve(false,true,11,9));
        CHECK(!alternating.Preserve(false,false,70,9));
        CHECK(alternating.Preserve(true,false,100,12));
        history.Begin(alternating,3,122);CHECK(!alternating.prior);
    }
    auto warm=[&](unsigned left,unsigned right) {
        plan.Open();
        plan.Observe(Id(left));
        for(unsigned i=7;i<14;++i)plan.Observe(Id(i));
        plan.Observe(Id(right));plan.Learn(false);
    };
    warm(5,4);CHECK(!plan.size);
    warm(4,6);CHECK(plan.size==7 && plan.peak==7);
    plan.Open();CHECK(plan.Observe(Id(14))==A::Stock && !plan.attempted);
    CHECK(plan.Observe(Id(7))==A::Begin && plan.attempted);
    for(unsigned i=8;i<14;++i)CHECK(plan.Observe(Id(i))==A::Continue);
    CHECK(plan.Complete() && plan.Observe(Id(7))==A::Stock);
    plan.Learn(true);
    plan.Open();CHECK(plan.Observe(Id(7))==A::Begin);
    CHECK(plan.Observe(Id(9))==A::Cancel && !plan.Complete());
    CHECK(plan.Observe(Id(8))==A::Stock);
    plan.Open();CHECK(plan.Observe(Id(7))==A::Begin);
    plan.Stop();CHECK(!plan.Complete() && plan.Observe(Id(8))==A::Stock);
    for(UINT k=0;k<2;++k) {
        plan.Open();
        for(UINT i=1;i<=2*Plan::capacity;++i)plan.Observe(Id(i));
        CHECK(plan.used==Plan::capacity);plan.Learn(false);
    }
    CHECK(plan.size==Plan::capacity);
    plan.Open();
    for(UINT i=1;i<=Plan::capacity;++i)CHECK(plan.Observe(Id(i))==(i==1?A::Begin:A::Continue));
    CHECK(plan.Complete());
    return true;
}

struct Original {
    std::ifstream file;
    IMAGE_NT_HEADERS64 nt{};
    std::vector<IMAGE_SECTION_HEADER> sections;
    bool File(UINT64 at,void* ptr,std::size_t bytes) {
        return bool(file.seekg(std::streamoff(at)).read(static_cast<char*>(ptr),std::streamsize(bytes)));
    }
    bool Read(UINT rva,void* ptr,std::size_t bytes) {
        for(const auto& s:sections)if(rva>=s.VirtualAddress &&
            UINT64(rva)+bytes<=UINT64(s.VirtualAddress)+s.SizeOfRawData)
            return File(UINT64(s.PointerToRawData)+rva-s.VirtualAddress,ptr,bytes);
        return false;
    }
    bool Match(const Region& r) {
        std::vector<unsigned char> data(r.bytes);
        CHECK(Read(r.start,data.data(),data.size()));
        CHECK(backend::Stamp(data.data(),data.size())==r.identity);
        for(auto& byte:data) {
            byte^=1;
            CHECK(backend::Stamp(data.data(),data.size())!=r.identity);
            byte^=1;
        }
        return true;
    }
    bool CheckImage(const char* path) {
        file.open(path,std::ios::binary);IMAGE_DOS_HEADER dos{};
        CHECK(File(0,&dos,sizeof(dos)) && dos.e_magic==IMAGE_DOS_SIGNATURE && dos.e_lfanew>0);
        CHECK(File(dos.e_lfanew,&nt,sizeof(nt)) && nt.Signature==IMAGE_NT_SIGNATURE &&
              nt.FileHeader.TimeDateStamp==0x678CCB46 && nt.OptionalHeader.Magic==IMAGE_NT_OPTIONAL_HDR64_MAGIC);
        CHECK(nt.FileHeader.NumberOfSections && nt.FileHeader.NumberOfSections<=96);
        sections.resize(nt.FileHeader.NumberOfSections);
        CHECK(File(UINT64(dos.e_lfanew)+sizeof(nt),sections.data(),sections.size()*sizeof(IMAGE_SECTION_HEADER)));
        for(const auto& r:regions)CHECK(Match(r));
        namespace q=crew::instance12::effect;
        for(const auto& r:q::control)CHECK(Match(r));
        UINT64 quad=0;
        CHECK(Read(q::table,&quad,8) && quad==nt.OptionalHeader.ImageBase+q::draw);
        for(const auto& profile:q::profiles)for(const auto* p:{&profile.vs,&profile.ps}) {
            std::vector<BYTE> bytes(p->id.bytes);
            CHECK(Read(p->rva,bytes.data(),bytes.size()));
            const auto* identity=q::Recognize(bytes.data(),bytes.size());
            CHECK(identity && identity->id==p->id);
            bytes[4]^=1;CHECK(!q::Recognize(bytes.data(),bytes.size()));
        }
        CHECK(Match(dispatch));
        UINT64 value=0;
        CHECK(Read(table,&value,8) && value==nt.OptionalHeader.ImageBase+manager);
        for(unsigned rva:{cached,uncached}) {
            unsigned char signature[6]{};
            constexpr unsigned char expected[]={0xff,0x90,0xa0,0,0,0};
            CHECK(Read(rva,signature,6) && !std::memcmp(signature,expected,6));
        }
        for(unsigned rva:{producer,materialCall}) {
            unsigned char call[5]{};int delta=0;
            CHECK(Read(rva,call,5) && call[0]==0xe8);std::memcpy(&delta,call+1,sizeof(delta));
            CHECK(std::int64_t(rva)+5+delta==std::int64_t(rva==producer?drawList:drawMaterial));
        }
        return true;
    }
};
}
int main(int argc,char** argv) {
    if(!Contracts() || !Planner() || !PageLayout() || !QuadContracts() || !BudgetContracts())return 1;
    if(argc!=1) {
        if(argc!=3 || std::strcmp(argv[1],"--programs"))return 2;
        Original game;
        if(!game.CheckImage(argv[2]))return 3;
    }
    std::printf("debris ordered native contract: %u checks passed\n",checks);
    return 0;
}
